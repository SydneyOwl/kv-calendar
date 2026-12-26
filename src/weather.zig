const std = @import("std");
const config = @import("config.zig");
const storage = @import("storage.zig");
const usage = @import("weather_usage.zig");
const Allocator = std.mem.Allocator;
const Text = []const u8;
const cache_path = "weather.dat";
const max_body = 256 * 1024;

extern fn kv_weather_log_start(endpoint: [*:0]const u8) void;
extern fn kv_weather_log_status(http: c_int) void;
extern fn kv_weather_log_end(reason: ?[*:0]const u8) void;

// Keep the C ABI in sync with weather.h. No pointers cross worker boundaries.
const Weather = extern struct {
    updated_at: i64,
    hourly_at: i64,
    air_at: i64,
    daily_at: i64,
    temp: c_int,
    feels: c_int,
    high: c_int,
    low: c_int,
    humidity: c_int,
    wind_speed: c_int,
    pop: c_int,
    aqi: c_int,
    sunrise: c_int,
    sunset: c_int,
    icon: c_int,
    condition: [64]u8,
    wind_dir: [32]u8,
    attribution: [512]u8,
    aqi_display: [32]u8,
    aqi_category: [64]u8,
    hourly_stale: bool,
    air_stale: bool,
    daily_stale: bool,
};

const Metadata = struct { attributions: []const Text = &.{} };
const Quantity = struct { value: f64 };
const Current = struct {
    metadata: Metadata,
    condition: struct { text: Text, code: i32 },
    temperature: Quantity,
    feelsLike: Quantity,
    humidity: f64,
    wind: struct { direction: struct { compass: Text }, speed: Quantity },
};
const Daily = struct {
    metadata: Metadata,
    days: []const struct {
        forecastStartTime: Text,
        forecastEndTime: Text,
        astro: struct { sunrise: ?Text = null, sunset: ?Text = null } = .{},
        temperatureMax: Quantity,
        temperatureMin: Quantity,
    },
};
const Hourly = struct {
    metadata: Metadata,
    hours: []const struct {
        forecastTime: Text,
        precipitation: struct { probability: ?f64 = null },
    },
};
const Air = struct {
    metadata: Metadata,
    indexes: []const struct {
        code: Text,
        aqi: f64,
        aqiDisplay: ?Text = null,
        category: ?Text = null,
    },
};

fn parse(comptime T: type, allocator: Allocator, body: Text) !T {
    return std.json.parseFromSliceLeaky(T, allocator, body, .{ .ignore_unknown_fields = true });
}

fn number(value: f64) !i32 {
    if (!(@abs(value) <= 100000)) return error.InvalidValue;
    return @intFromFloat(@round(value));
}

fn percent(value: f64) !i32 {
    if (value < 0 or value > 1) return error.InvalidValue;
    return number(value * 100);
}

fn digits(s: Text) !u16 {
    for (s) |c| if (!std.ascii.isDigit(c)) return error.InvalidTime;
    return std.fmt.parseInt(u16, s, 10);
}

// QWeather uses local RFC3339 timestamps with a numeric offset, or UTC.
// Compare instants directly, including the bounds of a 23/25-hour local day.
fn instant(s: Text) !i64 {
    const epoch = std.time.epoch;
    if (s.len < 17 or s[4] != '-' or s[7] != '-' or s[10] != 'T' or s[13] != ':') return error.InvalidTime;
    const year = try digits(s[0..4]);
    const month = try digits(s[5..7]);
    const day = try digits(s[8..10]);
    const hours = try digits(s[11..13]);
    const minutes = try digits(s[14..16]);
    if (year < 1970 or year > 9999 or month == 0 or month > 12 or day == 0 or
        day > epoch.getDaysInMonth(year, @enumFromInt(month)) or hours >= 24 or minutes >= 60) return error.InvalidTime;
    var days: i64 = day - 1;
    for (1970..year) |y| days += epoch.getDaysInYear(@intCast(y));
    for (1..month) |m| days += epoch.getDaysInMonth(year, @enumFromInt(m));
    var result = (days * 24 + hours) * 3600 + @as(i64, minutes) * 60;
    var zone = s[16..];
    if (zone[0] == ':' and zone.len >= 4) {
        const seconds = try digits(zone[1..3]);
        if (seconds >= 60) return error.InvalidTime;
        result += seconds;
        zone = zone[3..];
    }
    if (std.mem.eql(u8, zone, "Z")) return result;
    if (zone.len != 6 or (zone[0] != '-' and zone[0] != '+') or zone[3] != ':') return error.InvalidTime;
    const h = try digits(zone[1..3]);
    const m = try digits(zone[4..]);
    if (h > 14 or m >= 60) return error.InvalidTime;
    const offset = @as(i64, h * 60 + m) * 60;
    return if (zone[0] == '-') result + offset else result - offset;
}

fn sunMinutes(text: ?Text, start: i64) !i32 {
    const s = text orelse return -1;
    if (s.len == 0) return -1;
    const timestamp = try instant(s);
    // localTime=true returns wall time; convert UTC responses relative to local midnight.
    if (s[s.len - 1] == 'Z') return @intCast(@mod(@divFloor(timestamp - start, 60), 1440));
    return try digits(s[11..13]) * 60 + try digits(s[14..16]);
}

fn assign(dst: []u8, src: Text) !void {
    if (src.len == 0 or src.len >= dst.len) return error.InvalidString;
    for (src) |c| if (std.ascii.isControl(c)) return error.InvalidString;
    @memcpy(dst[0..src.len], src);
    dst[src.len] = 0;
}

// Discard unusable optional text before writing the cache.
fn airLabel(comptime field: Text, value: ?Text) Text {
    const text = value orelse return "";
    var scratch: @FieldType(Weather, field) = undefined;
    assign(&scratch, text) catch return "";
    return text;
}

const Product = enum { current, hourly, air, daily };
const hourly_period = 3600;
const air_period = 3600;
const daily_period = 6 * 3600;

fn due(last: i64, now: i64, period: i64) bool {
    return last <= 0 or last > now or now - last >= period;
}

const Rain = struct { at: i64, probability: i32 };

// Persist only the selected data, with separate ages and attribution lists.
const Cache = struct {
    source: [32]u8,
    current: ?Current = null,
    hourly: []const Rain = &.{},
    daily: ?Daily = null,
    aqi: i32 = -1,
    aqi_display: Text = "",
    aqi_category: Text = "",
    hourly_refs: Metadata = .{},
    air_refs: Metadata = .{},
    updated_at: i64 = 0,
    hourly_at: i64 = 0,
    air_at: i64 = 0,
    daily_at: i64 = 0,

    fn applyDaily(self: Cache, now: i64, out: *Weather) !bool {
        const daily = self.daily orelse return false;
        for (daily.days) |day| {
            const start = try instant(day.forecastStartTime);
            const end = try instant(day.forecastEndTime);
            if (start > now or now >= end or start > self.daily_at or self.daily_at >= end) continue;
            out.high = try number(day.temperatureMax.value);
            out.low = try number(day.temperatureMin.value);
            out.sunrise = try sunMinutes(day.astro.sunrise, start);
            out.sunset = try sunMinutes(day.astro.sunset, start);
            out.daily_at = self.daily_at;
            return true;
        }
        return false;
    }

    fn needs(self: Cache, product: Product, now: i64) bool {
        var scratch: Weather = undefined;
        return switch (product) {
            .current => true,
            .hourly => due(self.hourly_at, now, hourly_period),
            .air => due(self.air_at, now, air_period),
            .daily => due(self.daily_at, now, daily_period) or !(self.applyDaily(now, &scratch) catch false),
        };
    }

    fn apply(self: *Cache, allocator: Allocator, product: Product, body: Text, now: i64) !void {
        // Validate the whole product before replacing a previously usable value.
        var next = self.*;
        switch (product) {
            .current => {
                next.current = try parse(Current, allocator, body);
                next.updated_at = now;
            },
            .daily => {
                next.daily = try parse(Daily, allocator, body);
                next.daily_at = now;
                var scratch: Weather = undefined;
                if (!try next.applyDaily(now, &scratch)) return error.NoDaily;
            },
            .hourly => {
                const response = try parse(Hourly, allocator, body);
                var values: std.ArrayList(Rain) = .empty;
                for (response.hours) |hour| {
                    const p = hour.precipitation.probability orelse continue;
                    const at = try instant(hour.forecastTime);
                    if (at >= now and at < now + 86400)
                        try values.append(allocator, .{ .at = at, .probability = try percent(p) });
                }
                next.hourly = values.items;
                next.hourly_refs = response.metadata;
                next.hourly_at = now;
                if (next.rain(now) < 0) return error.NoHourly;
            },
            .air => {
                const response = try parse(Air, allocator, body);
                if (response.indexes.len == 0) return error.NoAir;
                var index = response.indexes[0];
                for (response.indexes) |item| {
                    if (std.mem.eql(u8, item.code, "cn-mee")) index = item;
                }
                next.aqi = try number(index.aqi);
                if (next.aqi < 0) return error.NoAir;
                next.aqi_display = airLabel("aqi_display", index.aqiDisplay);
                next.aqi_category = airLabel("aqi_category", index.category);
                next.air_refs = response.metadata;
                next.air_at = now;
            },
        }
        _ = try next.render(now);
        self.* = next;
    }

    fn rain(self: Cache, now: i64) i32 {
        var pop: i32 = -1;
        for (self.hourly) |h| {
            if (h.at >= now and h.at < now + 43200) pop = @max(pop, h.probability);
        }
        return pop;
    }

    fn render(self: Cache, now: i64) !Weather {
        var out = std.mem.zeroes(Weather);
        if (self.current) |cur| {
            out.updated_at = self.updated_at;
            out.temp = try number(cur.temperature.value);
            out.feels = try number(cur.feelsLike.value);
            out.humidity = try percent(cur.humidity);
            out.wind_speed = try number(cur.wind.speed.value * 3.6);
            out.icon = cur.condition.code;
            try assign(&out.condition, cur.condition.text);
            try assign(&out.wind_dir, cur.wind.direction.compass);
            _ = std.ascii.upperString(out.wind_dir[0..], cur.wind.direction.compass);
        }
        out.hourly_at = self.hourly_at;
        out.air_at = self.air_at;
        out.aqi = self.aqi;
        assign(&out.aqi_display, self.aqi_display) catch {};
        assign(&out.aqi_category, self.aqi_category) catch {};
        out.pop = self.rain(now);
        out.sunrise = -1;
        out.sunset = -1;
        _ = try self.applyDaily(now, &out);
        // Keep usable values visible. Missing data and yesterday's forecast
        // already have their own placeholders in the calendar.
        out.hourly_stale = out.pop >= 0 and self.needs(.hourly, now);
        out.air_stale = out.aqi >= 0 and self.needs(.air, now);
        out.daily_stale = out.daily_at != 0 and due(out.daily_at, now, daily_period);
        const sources = [_]Metadata{
            if (self.current) |cur| cur.metadata else .{},
            self.hourly_refs,
            self.air_refs,
            if (self.daily) |daily| daily.metadata else .{},
        };
        var writer = std.Io.Writer.fixed(out.attribution[0 .. out.attribution.len - 1]);
        try writer.writeAll("QWeather");
        for (sources) |meta| {
            next: for (meta.attributions) |reference| {
                if (reference.len == 0) continue;
                for (reference) |c| if (std.ascii.isControl(c)) return error.InvalidString;
                var listed = std.mem.splitSequence(u8, writer.buffered(), " | ");
                while (listed.next()) |existing| {
                    if (std.mem.eql(u8, existing, reference)) continue :next;
                }
                try writer.print(" | {s}", .{reference});
            }
        }
        return out;
    }
};

fn readCache(allocator: Allocator, source: [32]u8) !Cache {
    const file = try std.fs.cwd().openFile(cache_path, .{});
    defer file.close();
    const data = try file.readToEndAlloc(allocator, max_body);
    const cache = try parse(Cache, allocator, data);
    if (!std.mem.eql(u8, &cache.source, &source)) return error.OtherSource;
    return cache;
}

// The single UI process owns this snapshot. Workers exec a separate copy.
// Keep the parsed forecast, never the raw configuration or API key.
var forecast_arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
var forecast: ?Cache = null;

export fn kv_weather_clear() void {
    forecast = null;
    _ = forecast_arena.reset(.free_all);
}

fn loadForecast() !Cache {
    var temporary = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer temporary.deinit();
    const cfg = try config.read(temporary.allocator());
    const options = cfg.weather orelse return error.NotConfigured;
    errdefer kv_weather_clear();
    const cache = try readCache(forecast_arena.allocator(), options.identity());
    if (cache.current == null or cache.updated_at <= 0) return error.NoObservation;
    return cache;
}

export fn kv_weather_read(out: *Weather) bool {
    out.* = std.mem.zeroes(Weather);
    if (forecast == null) forecast = loadForecast() catch return false;
    // Time still advances between network updates, including local midnight.
    out.* = forecast.?.render(std.time.timestamp()) catch {
        kv_weather_clear();
        return false;
    };
    return true;
}

fn checkStatus(status: std.http.Status) !void {
    switch (status) {
        .ok => {},
        .unauthorized, .forbidden => return error.Unauthorized,
        .too_many_requests => return error.TooManyRequests,
        else => switch (status.class()) {
            .redirect => return error.UnexpectedRedirect,
            .server_error => return error.ServerError,
            else => return error.HttpStatus,
        },
    }
}

const Session = struct {
    allocator: Allocator,
    client: *std.http.Client,
    options: config.Weather,

    fn get(self: Session, uri: std.Uri) !Text {
        const headers = [_]std.http.Header{.{ .name = "X-QW-Api-Key", .value = self.options.key }};
        var req = try self.client.request(.GET, uri, .{
            // Return 3xx to us for logging. Never follow a redirect with the key.
            .redirect_behavior = .unhandled,
            .extra_headers = &headers,
            .headers = .{ .accept_encoding = .{ .override = "gzip" } },
        });
        defer req.deinit();
        try req.sendBodiless();
        var response = try req.receiveHead(&.{});
        kv_weather_log_status(@intFromEnum(response.head.status));
        try checkStatus(response.head.status);
        if (response.head.content_length) |len| if (len > max_body) return error.ResponseTooLong;
        var chunk: [64]u8 = undefined;
        var decompress: std.http.Decompress = undefined;
        const window: []u8 = switch (response.head.content_encoding) {
            .identity => &.{},
            .deflate, .gzip => try self.allocator.alloc(u8, std.compress.flate.max_window_len),
            else => return error.UnsupportedCompressionMethod,
        };
        const reader = response.readerDecompressing(&chunk, &decompress, window);
        const buf = try self.allocator.alloc(u8, max_body + 1);
        const n = reader.readSliceShort(buf) catch |err| return response.bodyErr() orelse err;
        if (n > max_body) return error.ResponseTooLong;
        return buf[0..n];
    }

    fn fetch(self: Session, product: Product, now: i64, cache: *Cache) !void {
        const endpoint: [:0]const u8 = switch (product) {
            .current => "weather/v1/current",
            .daily => "weather/v1/daily",
            .hourly => "weather/v1/hourly",
            .air => "airquality/v1/current",
        };
        const query: Text = switch (product) {
            .air => "",
            .daily => "&localTime=true&days=1",
            .hourly => "&localTime=true&hours=24",
            .current => "&localTime=true",
        };
        const url = try std.fmt.allocPrint(self.allocator, "https://{s}/{s}/{d:.2}/{d:.2}?lang=en{s}", .{
            self.options.host, endpoint, self.options.latitude, self.options.longitude, query,
        });
        const uri = try config.httpsUri(url);
        // Creating the request can already attempt DNS, TCP and TLS.
        if (!(usage.reserveAttempt() catch return error.WeatherUsageUnavailable))
            return error.MonthlyLimitReached;
        kv_weather_log_start(endpoint.ptr);
        errdefer |err| kv_weather_log_end(@errorName(err).ptr);
        try cache.apply(self.allocator, product, try self.get(uri), now);
        kv_weather_log_end(null);
    }
};

fn refresh(comptime loadCertificates: anytype) !c_int {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const allocator = arena.allocator();
    const options = (try config.read(allocator)).weather orelse return error.NotConfigured;
    var client: std.http.Client = .{ .allocator = allocator, .next_https_rescan_certs = false };
    defer client.deinit();
    try loadCertificates(&client.ca_bundle, allocator, null);
    const session = Session{ .allocator = allocator, .client = &client, .options = options };
    const source = options.identity();
    var cache = readCache(allocator, source) catch Cache{ .source = source };
    var failures: c_int = 0;
    var updated = false;
    for (std.enums.values(Product)) |product| {
        const now = std.time.timestamp();
        if (!cache.needs(product, now)) continue;
        session.fetch(product, now, &cache) catch |err| {
            if (err == error.MonthlyLimitReached) return if (updated or failures == 0) failures else 1;
            if (err == error.WeatherUsageUnavailable) return 5;
            if (err == error.Unauthorized) {
                failures = 3;
                break;
            }
            failures = 4;
            continue;
        };
        // A later endpoint can block until the parent kills this worker.
        // Publish each successful product before starting the next request.
        const body = try std.json.Stringify.valueAlloc(allocator, cache, .{});
        if (body.len > max_body) return error.ResponseTooLong;
        const current = (try config.read(allocator)).weather orelse return error.NotConfigured;
        if (!std.mem.eql(u8, &current.identity(), &source)) return error.OtherSource;
        try storage.replace(cache_path, ".weather.dat.tmp", body);
        updated = true;
    }
    if (!updated) return if (failures == 3) 3 else 1;
    return failures;
}

pub fn download(comptime loadCertificates: anytype) c_int {
    return refresh(loadCertificates) catch 1;
}

test "retained forecast is invalidated on source change and recovers from missing data" {
    var tmp = std.testing.tmpDir(.{});
    defer tmp.cleanup();
    var cwd = try std.fs.cwd().openDir(".", .{});
    defer cwd.close();
    try tmp.dir.setAsCwd();
    defer cwd.setAsCwd() catch unreachable;
    defer kv_weather_clear();

    var arena = std.heap.ArenaAllocator.init(std.testing.allocator);
    defer arena.deinit();
    const a = arena.allocator();
    try tmp.dir.writeFile(.{ .sub_path = "calendar.conf", .data = "api_host=example.org\napi_key=test\nlocation=0,0\n" });
    const source = (try config.read(a)).weather.?.identity();
    var cache: Cache = .{ .source = source };
    try cache.apply(a, .current,
        \\{"metadata":{},"temperature":{"value":22},"feelsLike":{"value":22},"condition":{"code":100,"text":"Sunny"},
        \\"humidity":0.4,"wind":{"direction":{"compass":"S"},"speed":{"value":2}}}
    , std.time.timestamp());
    const bytes = try std.json.Stringify.valueAlloc(a, cache, .{});
    var out: Weather = undefined;
    try std.testing.expect(!kv_weather_read(&out));
    try tmp.dir.writeFile(.{ .sub_path = cache_path, .data = bytes });
    try std.testing.expect(kv_weather_read(&out) and out.temp == 22);
    try tmp.dir.writeFile(.{ .sub_path = "calendar.conf", .data = "api_host=example.org\napi_key=test\nlocation=1,1\n" });
    try std.testing.expect(kv_weather_read(&out) and out.temp == 22);
    kv_weather_clear();
    try std.testing.expect(!kv_weather_read(&out) and out.updated_at == 0);
}

test "weather HTTP failures have specific reasons and preserve authentication handling" {
    try checkStatus(.ok);
    try std.testing.expectError(error.UnexpectedRedirect, checkStatus(.found));
    try std.testing.expectError(error.Unauthorized, checkStatus(.unauthorized));
    try std.testing.expectError(error.Unauthorized, checkStatus(.forbidden));
    try std.testing.expectError(error.TooManyRequests, checkStatus(.too_many_requests));
    try std.testing.expectError(error.ServerError, checkStatus(.bad_gateway));
    try std.testing.expectError(error.HttpStatus, checkStatus(.bad_request));
}

test "independent updates, local day and rolling rain window" {
    const expect = std.testing.expect;
    var arena = std.heap.ArenaAllocator.init(std.testing.allocator);
    defer arena.deinit();
    const a = arena.allocator();
    var cache: Cache = .{ .source = @splat(0) };
    const now = try instant("2026-09-16T10:00+08:00");
    try expect(now == try instant("2026-09-16T02:00:00Z"));
    try cache.apply(a, .current,
        \\{"metadata":{"attributions":["ref"]},"temperature":{"value":23.8},"feelsLike":{"value":25.0},
        \\"condition":{"code":"102","text":"Cloudy"},"humidity":0.69,"wind":{"direction":{"compass":"sw"},"speed":{"value":4.74}}}
    , now);
    try cache.apply(a, .daily,
        \\{"metadata":{},"days":[{"forecastStartTime":"2026-09-16T00:00+08:00","forecastEndTime":"2026-09-17T00:00+08:00",
        \\"temperatureMax":{"value":32},"temperatureMin":{"value":23},"astro":{"sunrise":"2026-09-16T06:05+08:00"}}]}
    , now);
    try cache.apply(a, .air,
        \\{"metadata":{"attributions":["ref","air"]},"indexes":[
        \\{"code":"us-epa","aqi":65,"aqiDisplay":"65","category":"Moderate"},
        \\{"code":"cn-mee","aqi":46,"aqiDisplay":"46","category":"Good"}]}
    , now);
    try cache.apply(a, .hourly,
        \\{"metadata":{},"hours":[{"forecastTime":"2026-09-16T01:00Z","precipitation":{"probability":0.99}},
        \\{"forecastTime":"2026-09-16T11:00+08:00","precipitation":{"probability":0.31}},
        \\{"forecastTime":"2026-09-16T22:00+08:00","precipitation":{"probability":0.8}}]}
    , now);
    try std.testing.expectError(error.NoAir, cache.apply(a, .air, "{\"metadata\":{},\"indexes\":[]}", now + 1));
    const body = try std.json.Stringify.valueAlloc(a, cache, .{});
    const restored = try parse(Cache, a, body);
    const out = try restored.render(now);
    try expect(out.temp == 24 and out.wind_speed == 17 and out.humidity == 69 and out.aqi == 46);
    try std.testing.expectEqualStrings("46", std.mem.sliceTo(&out.aqi_display, 0));
    try std.testing.expectEqualStrings("Good", std.mem.sliceTo(&out.aqi_category, 0));
    try cache.apply(a, .air,
        \\{"metadata":{},"indexes":[{"code":"us-epa","aqi":12,"aqiDisplay":"12345678901234567890123456789012"}]}
    , now + 2);
    const fallback = try cache.render(now + 2);
    try expect(fallback.aqi == 12 and fallback.aqi_display[0] == 0 and fallback.aqi_category[0] == 0);
    try expect(out.pop == 31 and out.sunrise == 365 and out.sunset == -1);
    try expect(std.mem.eql(u8, std.mem.sliceTo(&out.attribution, 0), "QWeather | ref | air"));
    try expect(!restored.needs(.hourly, now + 3599) and restored.needs(.air, now + 3600));
    try expect(!restored.needs(.daily, now + 21599) and restored.needs(.daily, now + 21600));
    try expect((try restored.render(now + 3600)).pop == 80);
    try expect((try restored.render(now + 14 * 3600)).daily_at == 0);
}

test "a failed AQI refresh does not age the observation, rain or daily forecast" {
    var arena = std.heap.ArenaAllocator.init(std.testing.allocator);
    defer arena.deinit();
    const a = arena.allocator();
    const expect = std.testing.expect;
    const now = try instant("2026-12-25T16:08+08:00");
    const daily =
        \\{"metadata":{},"days":[{"forecastStartTime":"2026-12-25T00:00+08:00","forecastEndTime":"2026-12-26T00:00+08:00",
        \\"temperatureMax":{"value":20},"temperatureMin":{"value":13}}]}
    ;
    var cache: Cache = .{
        .source = @splat(0),
        .hourly = &.{.{ .at = now + 4000, .probability = 0 }},
        .hourly_at = 1798185593,
        .air_at = 1798181985,
        .aqi = 61,
    };
    try cache.apply(a, .daily, daily, 1798162431);
    try cache.apply(a, .current,
        \\{"metadata":{},"temperature":{"value":15},"feelsLike":{"value":12},"condition":{"code":305,"text":"Light Rain"},
        \\"humidity":0.96,"wind":{"direction":{"compass":"NE"},"speed":{"value":5.8}}}
    , 1798185590);
    try std.testing.expectError(error.NoAir, cache.apply(a, .air, "{\"metadata\":{},\"indexes\":[]}", now));
    const partial = try cache.render(now);
    try expect(partial.updated_at == 1798185590 and partial.temp == 15);
    try expect(partial.air_stale and partial.aqi == 61 and partial.daily_stale and partial.high == 20);
    try expect(!partial.hourly_stale and partial.pop == 0);

    try cache.apply(a, .daily, daily, now);
    const only_air = try cache.render(now);
    try expect(only_air.air_stale and !only_air.daily_stale and !only_air.hourly_stale);
    try cache.apply(a, .air,
        \\{"metadata":{},"indexes":[{"code":"cn-mee","aqi":42}]}
    , now);
    const hourly_due = try cache.render(cache.hourly_at + 3600);
    try expect(hourly_due.hourly_stale and !hourly_due.air_stale and !hourly_due.daily_stale);
    const tomorrow = try cache.render(try instant("2026-12-26T00:00+08:00"));
    try expect(tomorrow.daily_at == 0 and !tomorrow.daily_stale);
    try expect(tomorrow.pop == -1 and !tomorrow.hourly_stale);
}
