const std = @import("std");
comptime {
    _ = @import("auth.zig");
}

export fn kv_download_weather() c_int {
    return @import("weather.zig").download(loadCertificates);
}

const build_config = @import("build-config");

export fn kv_app_version() [*:0]const u8 {
    if (build_config.ota) return @import("ota.zig").version();
    return build_config.tag.ptr;
}

const max_image_size = 8 * 1024 * 1024;
const chart_budget = 64 * 1024 * 1024;
const max_ca_file_size = 2 * 1024 * 1024;
pub const max_views = 64;
pub const view_id_size = 7 + 12;
const max_views_header_size = max_views * (view_id_size + 1);
const calendar_path = "calendar.png";
const views_path = "calendar.views";
const queue_path = "calendar.queue.png";
const queue_expiry_path = "calendar.queue.expires";
const Allocator = std.mem.Allocator;
const Bundle = std.crypto.Certificate.Bundle;

const View = struct {
    id: [view_id_size + 1]u8,

    fn idSlice(self: *const View) []const u8 {
        return std.mem.sliceTo(&self.id, 0);
    }
};

fn calendarViewSlice() []const u8 {
    return "calendar";
}

const GetRequest = struct {
    allocator: Allocator,
    client: *std.http.Client,
    request: std.http.Client.Request,

    pub fn deinit(self: *GetRequest) void {
        self.request.deinit();
        self.client.deinit();
        self.allocator.destroy(self.client);
    }
};

// Linux 3.0.35 predates getrandom(2). Seed Zig TLS from the kernel's random device.
pub const std_options: std.Options = .{ .cryptoRandomSeed = seedTls };

fn seedTls(buffer: []u8) void {
    const file = std.fs.openFileAbsolute("/dev/urandom", .{}) catch @panic("Could not open /dev/urandom");
    defer file.close();
    const count = file.readAll(buffer) catch @panic("Could not read /dev/urandom");
    if (count != buffer.len) @panic("Short read from /dev/urandom");
}

const config_file = @import("config.zig");
const storage = @import("storage.zig");
const Config = config_file.Connection;
const httpsUri = config_file.httpsUri;
const source_path = "calendar.source";

export fn kv_config_flags() c_uint {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const cfg = config_file.read(arena.allocator()) catch return 0;
    var flags: c_uint = 0;
    if (cfg.remote != null) flags |= 1;
    if (cfg.weather != null) flags |= 2;
    if (build_config.ota) {
        if (cfg.ota_enabled) flags |= 4;
        if (cfg.ota != null) flags |= 8;
    }
    return flags;
}

fn sourceMatches(config: Config) bool {
    var source: [33]u8 = undefined;
    const data = std.fs.cwd().readFile(source_path, &source) catch return false;
    return std.mem.eql(u8, data, &config.identity());
}

export fn kv_cache_current() bool {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const cfg = config_file.read(arena.allocator()) catch return false;
    return sourceMatches(cfg.remote orelse return false);
}

fn checkSource(config: Config) !void {
    if (!sourceMatches(config) or !kv_cache_current()) return error.SourceChanged;
}

const chart_name_len = "calendar.".len + view_id_size + ".png".len;

fn chartId(name: []const u8) ?[view_id_size]u8 {
    if (name.len != chart_name_len or !std.mem.startsWith(u8, name, "calendar.") or
        !std.mem.endsWith(u8, name, ".png")) return null;
    return normalizeViewId(name["calendar.".len..][0..view_id_size]);
}

// Keep the selected chart even when the server returns an unchanged image.
// Bound metadata too, including when upgrading from an unbounded cache.
fn trimCharts(base: std.fs.Dir, selected: ?[]const u8, budget: u64) !void {
    const Chart = struct { name: [chart_name_len]u8, size: u64, mtime: i128 };
    var entries: [max_views]Chart = undefined;
    var count: usize = 0;
    var bytes: u64 = 0;
    var dir = try base.openDir(".", .{ .iterate = true });
    defer dir.close();
    var it = dir.iterate();
    while (try it.next()) |entry| {
        const id = chartId(entry.name) orelse continue;
        // Use libc fstatat because the Voyage kernel predates statx.
        const st = try std.posix.fstatat(dir.fd, entry.name, std.posix.AT.SYMLINK_NOFOLLOW);
        const info = std.fs.File.Stat.fromPosix(st);
        if (info.kind != .file) continue;
        bytes += info.size;
        if (selected == null or !std.mem.eql(u8, selected.?, &id)) {
            entries[count] = .{ .name = entry.name[0..chart_name_len].*, .size = info.size, .mtime = info.mtime };
            count += 1;
        }
        while (count > 0 and (bytes > budget or count == entries.len)) {
            var oldest: usize = 0;
            for (entries[0..count], 0..) |item, i| {
                if (item.mtime < entries[oldest].mtime) oldest = i;
            }
            try storage.removeIfPresent(dir, &entries[oldest].name);
            bytes -= entries[oldest].size;
            count -= 1;
            entries[oldest] = entries[count];
        }
    }
}

// All these names are shared with the C renderer. Publish the new identity
// last, so interruption or an unreadable file cannot relabel an old image.
fn resetCache(config: Config) !void {
    var dir = try std.fs.cwd().openDir(".", .{ .iterate = true });
    defer dir.close();
    for ([_][]const u8{ source_path, calendar_path, views_path, queue_path, queue_expiry_path, "calendar.last-sync" }) |path|
        try storage.removeIfPresent(dir, path);
    var iterator = dir.iterate();
    while (try iterator.next()) |entry| {
        if (chartId(entry.name) != null) try storage.removeIfPresent(dir, entry.name);
    }
    try storage.replace(source_path, ".calendar.source.tmp", &config.identity());
}

export fn kv_prepare_cache() bool {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const cfg = config_file.read(arena.allocator()) catch return false;
    const remote = cfg.remote orelse return false;
    if (!sourceMatches(remote)) resetCache(remote) catch return false;
    trimCharts(std.fs.cwd(), null, chart_budget) catch |err|
        std.log.warn("chart cache cleanup failed: {s}", .{@errorName(err)});
    return true;
}

fn addCertificates(bundle: *Bundle, allocator: Allocator, file: std.fs.File, now: i64) !void {
    // Zig's Bundle.addCertsFromFile uses File.stat(), which needs statx on Linux.
    const pem = try file.readToEndAlloc(allocator, max_ca_file_size);
    defer allocator.free(pem);
    const begin = "-----BEGIN CERTIFICATE-----";
    const end = "-----END CERTIFICATE-----";
    const decoder = std.base64.standard.decoderWithIgnore(" \t\r\n");
    var offset: usize = 0;
    while (std.mem.indexOfPos(u8, pem, offset, begin)) |start| {
        const cert_start = start + begin.len;
        const cert_end = std.mem.indexOfPos(u8, pem, cert_start, end) orelse return error.MalformedCaFile;
        offset = cert_end + end.len;
        const encoded = pem[cert_start..cert_end];
        const decoded_start = bundle.bytes.items.len;
        try bundle.bytes.ensureUnusedCapacity(allocator, try decoder.calcSizeUpperBound(encoded.len));
        const decoded_len = try decoder.decode(bundle.bytes.allocatedSlice()[decoded_start..], encoded);
        if (decoded_len == 0) return error.MalformedCaFile;
        bundle.bytes.items.len += decoded_len;
        try bundle.parseCert(allocator, @intCast(decoded_start), now);
    }
}

fn loadCertificates(bundle: *Bundle, allocator: Allocator, custom: ?[]const u8) !void {
    const now = std.time.timestamp();
    if (custom) |path| {
        const file = try std.fs.cwd().openFile(path, .{});
        defer file.close();
        try addCertificates(bundle, allocator, file, now);
        if (bundle.map.count() == 0) return error.NoTrustedCertificates;
        return;
    }

    const paths = [_][]const u8{
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/ca-bundle.pem",
        "/etc/pki/tls/cacert.pem",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
        "/etc/ssl/cert.pem",
    };
    for (paths) |path| {
        const file = std.fs.openFileAbsolute(path, .{}) catch |err| switch (err) {
            error.FileNotFound => continue,
            else => return err,
        };
        defer file.close();
        try addCertificates(bundle, allocator, file, now);
        if (bundle.map.count() != 0) return;
    }

    for ([_][]const u8{ "/etc/ssl/certs", "/etc/pki/tls/certs" }) |path| {
        var dir = std.fs.openDirAbsolute(path, .{ .iterate = true }) catch |err| switch (err) {
            error.FileNotFound => continue,
            else => return err,
        };
        defer dir.close();
        var entries = dir.iterate();
        while (try entries.next()) |entry| {
            if (entry.kind != .file and entry.kind != .sym_link) continue;
            const file = dir.openFile(entry.name, .{}) catch |err| switch (err) {
                error.FileNotFound, error.IsDir, error.SymLinkLoop => continue,
                else => return err,
            };
            defer file.close();
            try addCertificates(bundle, allocator, file, now);
        }
        if (bundle.map.count() != 0) return;
    }
    return error.NoTrustedCertificates;
}

fn queryChar(char: u8) bool {
    return std.ascii.isAlphanumeric(char) or std.mem.indexOfScalar(u8, "-._~", char) != null;
}

fn normalizeViewId(text: []const u8) ?[view_id_size]u8 {
    if (std.mem.eql(u8, text, "calendar")) {
        var calendar: [view_id_size]u8 = [_]u8{0} ** view_id_size;
        @memcpy(calendar[0.."calendar".len], "calendar");
        return calendar;
    }
    if (text.len != view_id_size) return null;
    if (!std.mem.startsWith(u8, text, "sensor-")) return null;

    var normalized: [view_id_size]u8 = undefined;
    @memcpy(normalized[0..7], "sensor-");
    for (0..12) |index| {
        const digit = std.fmt.charToDigit(text[7 + index], 16) catch return null;
        if (digit > 15) return null;
        normalized[7 + index] = "0123456789ABCDEF"[digit];
    }
    return normalized;
}

fn viewIdFromBytes(id: [view_id_size]u8) View {
    var view: View = undefined;
    @memset(&view.id, 0);
    const id_len = if (std.mem.eql(u8, id[0.."calendar".len], "calendar")) "calendar".len else view_id_size;
    @memcpy(view.id[0..id_len], id[0..id_len]);
    return view;
}

const ViewList = struct {
    items: [max_views]View = undefined,
    count: usize = 0,

    fn append(self: *ViewList, id: [view_id_size]u8) !void {
        if (self.count == max_views) return error.TooManyViews;
        const view = viewIdFromBytes(id);
        for (self.items[0..self.count]) |*existing| {
            if (std.mem.eql(u8, existing.idSlice(), view.idSlice())) return error.DuplicateView;
        }
        self.items[self.count] = view;
        self.count += 1;
    }
};

fn parseViewsHeader(value: []const u8) !ViewList {
    var views = ViewList{};
    var ids = std.mem.splitScalar(u8, value, ',');
    while (ids.next()) |text| {
        const id = normalizeViewId(std.mem.trim(u8, text, " \t")) orelse return error.InvalidViewId;
        try views.append(id);
    }
    if (views.count == 0 or !std.mem.eql(u8, views.items[0].idSlice(), "calendar")) {
        return error.InvalidViews;
    }
    return views;
}

fn viewRequestUri(allocator: Allocator, url: []const u8, view: ?[]const u8, battery: []const u8, charge: []const u8) !std.Uri {
    const calendar_url = try appendPath(allocator, url, "api/display/v1/calendar");
    var uri = try httpsUri(calendar_url);
    var query = std.Io.Writer.Allocating.init(allocator);
    errdefer query.deinit();
    if (view) |requested_view| {
        if (std.mem.eql(u8, requested_view, calendarViewSlice())) return error.InvalidViewId;
        try query.writer.writeAll("view=");
        try std.Uri.Component.percentEncode(&query.writer, requested_view, queryChar);
        try query.writer.writeAll("&batt=");
    } else {
        try query.writer.writeAll("sensor_links=1&batt=");
    }
    try std.Uri.Component.percentEncode(&query.writer, battery, queryChar);
    try query.writer.writeAll("&charge=");
    try std.Uri.Component.percentEncode(&query.writer, charge, queryChar);
    uri.query = .{ .percent_encoded = try query.toOwnedSlice() };
    uri.fragment = null;
    return uri;
}

pub fn appendPath(allocator: Allocator, base: []const u8, suffix: []const u8) ![]const u8 {
    const separator: []const u8 = if (std.mem.endsWith(u8, base, "/")) "" else "/";
    return std.mem.concat(allocator, u8, &.{ base, separator, suffix });
}

pub fn openGet(allocator: Allocator, config: Config, uri: std.Uri) !GetRequest {
    const client = try allocator.create(std.http.Client);
    errdefer allocator.destroy(client);
    client.* = .{ .allocator = allocator, .next_https_rescan_certs = false };
    errdefer client.deinit();
    try loadCertificates(&client.ca_bundle, allocator, config.ca_file);
    const options: std.http.Client.RequestOptions = .{
        .redirect_behavior = .not_allowed,
        .keep_alive = false,
        .headers = .{
            .accept_encoding = .omit,
            .authorization = try config.authorization(allocator),
        },
    };
    var request = try client.request(.GET, uri, options);
    errdefer request.deinit();
    try request.sendBodiless();
    return .{ .allocator = allocator, .client = client, .request = request };
}

fn requestAndSave(allocator: Allocator, config: Config, uri: std.Uri, image: std.fs.File) !DownloadInfo {
    var get = try openGet(allocator, config, uri);
    defer get.deinit();
    var response = try get.request.receiveHead(&.{});
    if (response.head.status == .not_found or response.head.status == .method_not_allowed) return error.ViewNotFound;
    if (response.head.status == .unauthorized or response.head.status == .forbidden) return error.CalendarUnauthorized;
    if (response.head.status != .ok) return error.HttpStatus;
    var source: []const u8 = "cache";
    var expires_at: ?i64 = null;
    var views_header: ?[]const u8 = null;
    var headers = response.head.iterateHeaders();
    while (headers.next()) |header| {
        if (std.ascii.eqlIgnoreCase(header.name, "x-display-source") and
            std.ascii.eqlIgnoreCase(header.value, "error"))
            return error.ErrorDisplay;
        if (std.ascii.eqlIgnoreCase(header.name, "x-display-source"))
            source = try allocator.dupe(u8, header.value);
        if (std.ascii.eqlIgnoreCase(header.name, "x-display-expires-unix"))
            expires_at = headerUnixExpiry(header.value);
        if (std.ascii.eqlIgnoreCase(header.name, "x-display-views")) {
            // An invalid or repeated header still indicates support for an inline list.
            views_header = if (views_header == null and header.value.len <= max_views_header_size)
                try allocator.dupe(u8, header.value)
            else
                "";
        }
    }
    if (response.head.content_length) |length| {
        if (length > max_image_size) return error.ImageTooLarge;
    }

    var transfer_buffer: [64]u8 = undefined;
    var decompress: std.http.Decompress = undefined;
    const decompress_buffer: []u8 = switch (response.head.content_encoding) {
        .identity => &.{},
        .deflate, .gzip => try allocator.alloc(u8, std.compress.flate.max_window_len),
        .zstd => try allocator.alloc(u8, std.compress.zstd.default_window_len),
        .compress => return error.UnsupportedCompressionMethod,
    };
    defer if (decompress_buffer.len != 0) allocator.free(decompress_buffer);
    const reader = response.readerDecompressing(&transfer_buffer, &decompress, decompress_buffer);
    var total: usize = 0;
    var buffer: [8192]u8 = undefined;
    while (true) {
        // Read at most one byte beyond the limit so unbounded/chunked bodies are rejected.
        const limit = @min(buffer.len, max_image_size - total + 1);
        const count = reader.readSliceShort(buffer[0..limit]) catch |err| return response.bodyErr() orelse err;
        if (count > max_image_size - total) return error.ImageTooLarge;
        try image.writeAll(buffer[0..count]);
        total += count;
        if (count < limit) return .{
            .source = source,
            .expires_at = expires_at,
            .views_header = views_header,
            .size = total,
        };
    }
}

fn unixSeconds() !i64 {
    const now = std.time.timestamp();
    if (now <= 0) return error.InvalidClock;
    return now;
}

fn writeQueueExpiry(dir: std.fs.Dir, expires_at: i64) !void {
    var name_buffer: [48]u8 = undefined;
    const temporary = try std.fmt.bufPrint(&name_buffer, ".calendar.{d}.queue.expires", .{std.os.linux.getpid()});
    const file = try dir.createFile(temporary, .{ .exclusive = true, .mode = 0o600 });
    defer dir.deleteFile(temporary) catch {};
    {
        defer file.close();
        var buffer: [24]u8 = undefined;
        const text = try std.fmt.bufPrint(&buffer, "{d}\n", .{expires_at});
        try file.writeAll(text);
        try file.sync();
    }
    try dir.rename(temporary, queue_expiry_path);
}

fn clearQueueExpiry(dir: std.fs.Dir) void {
    dir.deleteFile(queue_expiry_path) catch {};
}

fn clearQueue(dir: std.fs.Dir) void {
    dir.deleteFile(queue_path) catch {};
    dir.deleteFile(queue_expiry_path) catch {};
}

fn printViews(allocator: Allocator, views: *const ViewList) ![]const u8 {
    var output = std.Io.Writer.Allocating.init(allocator);
    errdefer output.deinit();
    try output.writer.print("{d}\n", .{views.count});
    for (views.items[0..views.count]) |*view| {
        try output.writer.print("{s}\n", .{view.idSlice()});
    }
    return output.toOwnedSlice();
}

fn saveViews(dir: std.fs.Dir, views: *const ViewList, selected: ?[]const u8) !void {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const allocator = arena.allocator();
    const text = try printViews(allocator, views);
    // readFileAlloc asks statx for the size on Linux, so on the Voyage it
    // would fail this comparison and rewrite unchanged views on every sync.
    var buffer: [max_views_header_size + 1]u8 = undefined;
    var previous: ?ViewList = null;
    if (dir.readFile(views_path, &buffer)) |current| {
        if (std.mem.eql(u8, current, text)) return;
        previous = parseSavedViews(current) catch null;
    } else |_| {}

    var name_buffer: [48]u8 = undefined;
    const temporary = try std.fmt.bufPrint(&name_buffer, ".calendar.{d}.views", .{std.os.linux.getpid()});
    const file = try dir.createFile(temporary, .{ .read = true, .exclusive = true, .mode = 0o600 });
    defer dir.deleteFile(temporary) catch {};
    {
        defer file.close();
        try file.writeAll(text);
        try file.sync();
    }
    try dir.rename(temporary, views_path);
    // Only remove IDs explicitly retired by a valid replacement list.
    // PNG hit targets can reference charts outside either list.
    if (previous) |*old| {
        retired: for (old.items[1..old.count]) |*item| {
            const id = item.idSlice();
            if (selected != null and std.mem.eql(u8, selected.?, id)) continue;
            for (views.items[0..views.count]) |*current| {
                if (std.mem.eql(u8, current.idSlice(), id)) continue :retired;
            }
            try storage.removeIfPresent(dir, try viewCachePath(allocator, id));
        }
    }
}

fn updateImageViews(dir: std.fs.Dir, views_header: ?[]const u8, selected: ?[]const u8) !void {
    const value = views_header orelse return;
    if (std.mem.eql(u8, value, "unavailable")) return;
    const views = try parseViewsHeader(value);
    return saveViews(dir, &views, selected);
}

fn checkImage(file: std.fs.File, size: usize) !void {
    var signature: [8]u8 = undefined;
    if (try file.preadAll(&signature, 0) != signature.len or
        !std.mem.eql(u8, &signature, "\x89PNG\r\n\x1a\n"))
        return error.InvalidImage;

    var offset: usize = signature.len;
    var has_data = false;
    var scratch: [8192]u8 = undefined;
    while (size - offset >= 12) {
        var header: [8]u8 = undefined;
        if (try file.preadAll(&header, offset) != header.len) return error.InvalidImage;
        const length = std.mem.readInt(u32, header[0..4], .big);
        if (length > size - offset - 12) return error.InvalidImage;
        const kind = header[4..8];
        const first = offset == signature.len;
        if (first != std.mem.eql(u8, kind, "IHDR")) return error.InvalidImage;
        offset += header.len;
        if (first) {
            var ihdr: [13]u8 = undefined;
            if (length != ihdr.len or try file.preadAll(&ihdr, offset) != ihdr.len or
                std.mem.readInt(u32, ihdr[0..4], .big) != 1072 or
                std.mem.readInt(u32, ihdr[4..8], .big) != 1448)
                return error.InvalidImage;
        }
        var crc = std.hash.Crc32.init();
        crc.update(kind);
        var remaining = length;
        while (remaining != 0) {
            const count = @min(scratch.len, remaining);
            if (try file.preadAll(scratch[0..count], offset) != count) return error.InvalidImage;
            crc.update(scratch[0..count]);
            offset += count;
            remaining -= count;
        }
        var checksum: [4]u8 = undefined;
        if (try file.preadAll(&checksum, offset) != checksum.len or
            crc.final() != std.mem.readInt(u32, &checksum, .big))
            return error.InvalidImage;
        offset += checksum.len;
        if (std.mem.eql(u8, kind, "IDAT") and length != 0) has_data = true;
        if (std.mem.eql(u8, kind, "IEND")) {
            if (!has_data or length != 0 or offset != size) return error.InvalidImage;
            return;
        }
    }
    return error.InvalidImage;
}

fn matchesCachePath(dir: std.fs.Dir, path: []const u8, image: std.fs.File, size: usize) !bool {
    const cache = dir.openFile(path, .{}) catch |err| switch (err) {
        error.FileNotFound => return false,
        else => return err,
    };
    defer cache.close();
    var offset: usize = 0;
    var old: [8192]u8 = undefined;
    var new: [8192]u8 = undefined;
    while (offset < size) {
        const count = @min(old.len, size - offset);
        if (try cache.preadAll(old[0..count], offset) != count) return false;
        if (try image.preadAll(new[0..count], offset) != count) return error.InvalidImage;
        if (!std.mem.eql(u8, old[0..count], new[0..count])) return false;
        offset += count;
    }
    return try cache.pread(old[0..1], size) == 0;
}

fn parseSavedViews(body: []const u8) !ViewList {
    if (body.len == 0 or body[body.len - 1] != '\n') return error.InvalidSavedViews;
    var lines = std.mem.splitScalar(u8, body[0 .. body.len - 1], '\n');
    const first = lines.next() orelse return error.InvalidSavedViews;
    const count = std.fmt.parseInt(usize, first, 10) catch return error.InvalidSavedViews;
    if (count == 0 or count > max_views) return error.InvalidSavedViews;

    var views = ViewList{};
    for (0..count) |_| {
        const line = lines.next() orelse return error.InvalidSavedViews;
        const id = normalizeViewId(line) orelse return error.InvalidSavedViews;
        try views.append(id);
    }
    if (lines.next() != null) return error.InvalidSavedViews;
    if (!std.mem.eql(u8, views.items[0].idSlice(), "calendar")) return error.InvalidSavedViews;
    return views;
}

fn loadViewsFromDisk() !ViewList {
    const file = try std.fs.cwd().openFile(views_path, .{});
    defer file.close();
    const body = try file.readToEndAlloc(std.heap.page_allocator, 64 * 1024);
    defer std.heap.page_allocator.free(body);
    return parseSavedViews(body);
}

fn viewCachePath(allocator: Allocator, view: []const u8) ![]const u8 {
    if (std.mem.eql(u8, view, calendarViewSlice())) return calendar_path;
    if (normalizeViewId(view) == null) return error.InvalidViewId;
    return try std.fmt.allocPrint(allocator, "calendar.{s}.png", .{view});
}

export fn kv_download_calendar(view: [*:0]const u8, battery: [*:0]const u8, charge: [*:0]const u8) c_int {
    const fell_back = syncCalendar(std.mem.span(view), std.mem.span(battery), std.mem.span(charge)) catch |err| {
        std.log.err("calendar sync failed: {s}", .{@errorName(err)});
        if (err == error.CalendarUnauthorized) return 3;
        return 1;
    };
    // Exit codes shared with enum fetch_result in kv.c.
    return if (fell_back) 2 else 0;
}

export fn kv_load_views(output: [*][view_id_size + 1]u8, capacity: usize) usize {
    const views = loadViewsFromDisk() catch return 0;
    const count = @min(views.count, capacity);
    for (output[0..count], views.items[0..count]) |*id, view| id.* = view.id;
    return count;
}

const DownloadInfo = struct {
    source: []const u8,
    expires_at: ?i64,
    views_header: ?[]const u8,
    size: usize,
};

fn headerUnixExpiry(value: []const u8) ?i64 {
    const text = std.mem.trim(u8, value, " \t");
    for (text) |c| if (!std.ascii.isDigit(c)) return null;
    const seconds = std.fmt.parseInt(i64, text, 10) catch return null;
    return if (seconds > 0 and seconds <= 253402300799) seconds else null;
}

fn queueExpiry(response: DownloadInfo, now: i64) !?i64 {
    if (!std.ascii.eqlIgnoreCase(response.source, "queue")) return null;
    const expiry = response.expires_at orelse return error.QueueExpiryRequired;
    if (expiry <= now) return error.QueueExpired;
    return expiry;
}

test "queue images always need a valid future expiry before choosing a cache path" {
    var response: DownloadInfo = .{ .source = "queue", .expires_at = null, .views_header = null, .size = 1 };
    try std.testing.expectError(error.QueueExpiryRequired, queueExpiry(response, 100));
    for ([_][]const u8{ "", "0", "-1", "1_000", "9223372036854775807" }) |value|
        try std.testing.expect(headerUnixExpiry(value) == null);
    response.expires_at = headerUnixExpiry("100");
    try std.testing.expectError(error.QueueExpired, queueExpiry(response, 100));
    response.source = "QUEUE";
    try std.testing.expect((try queueExpiry(response, 99)).? == 100);
    response.source = "cache";
    try std.testing.expect(try queueExpiry(response, 99) == null);
}

fn downloadView(allocator: Allocator, config: Config, dir: std.fs.Dir, view: ?[]const u8, battery: []const u8, charge: []const u8) !void {
    const uri = try viewRequestUri(allocator, config.url, view, battery, charge);
    const temporary = try std.fmt.allocPrint(allocator, ".calendar.{d}.download", .{std.os.linux.getpid()});
    const image = try dir.createFile(temporary, .{ .read = true, .exclusive = true, .mode = 0o600 });
    defer dir.deleteFile(temporary) catch {};
    var queue_expiry: ?i64 = null;
    var final_path: []const u8 = undefined;
    const changed = blk: {
        defer image.close();
        const response = try requestAndSave(allocator, config, uri, image);
        try checkImage(image, response.size);
        queue_expiry = try queueExpiry(response, try unixSeconds());
        final_path = if (queue_expiry != null) queue_path else try viewCachePath(allocator, view orelse calendarViewSlice());
        const different = !try matchesCachePath(dir, final_path, image, response.size);
        if (different) try image.sync();
        try checkSource(config);
        updateImageViews(dir, response.views_header, view) catch |err|
            std.log.warn("calendar views refresh failed: {s}", .{@errorName(err)});
        break :blk different;
    };

    if (queue_expiry) |expires_at| {
        if (changed) {
            clearQueueExpiry(dir);
            try dir.rename(temporary, final_path);
        }
        try writeQueueExpiry(dir, expires_at);
    } else {
        if (changed) try dir.rename(temporary, final_path);
        clearQueue(dir);
        if (changed and view != null) trimCharts(dir, view, chart_budget) catch |err|
            std.log.warn("chart cache cleanup failed: {s}", .{@errorName(err)});
    }
}

fn syncCalendar(view: []const u8, battery: []const u8, charge: []const u8) !bool {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const allocator = arena.allocator();
    const dir = std.fs.cwd();
    const config = (try config_file.read(allocator)).remote orelse return error.InvalidConfig;
    if (!sourceMatches(config)) return error.SourceChanged;
    const requested_id = normalizeViewId(view) orelse return error.InvalidViewId;
    const requested_view = std.mem.sliceTo(&requested_id, 0);
    const effective_view: ?[]const u8 =
        if (std.mem.eql(u8, requested_view, calendarViewSlice())) null else requested_view;
    var fell_back = false;
    downloadView(allocator, config, dir, effective_view, battery, charge) catch |err| {
        if (effective_view == null or err != error.ViewNotFound) return err;
        try downloadView(allocator, config, dir, null, battery, charge);
        fell_back = true;
    };
    const synced_at = try unixSeconds();
    var marker_name: [48]u8 = undefined;
    const pending_marker = try std.fmt.bufPrint(&marker_name, ".calendar.{d}.sync", .{std.os.linux.getpid()});
    var timestamp_buffer: [32]u8 = undefined;
    const timestamp = try std.fmt.bufPrint(&timestamp_buffer, "{d}\n", .{synced_at});
    const marker = try dir.createFile(pending_marker, .{ .exclusive = true, .mode = 0o600 });
    defer dir.deleteFile(pending_marker) catch {};
    {
        defer marker.close();
        try marker.writeAll(timestamp);
    }
    try checkSource(config);
    try dir.rename(pending_marker, "calendar.last-sync");
    return fell_back;
}

test "chart budget protects selected chart and unrelated files" {
    var temp = std.testing.tmpDir(.{});
    defer temp.cleanup();
    const selected = "calendar.sensor-000000000001.png";
    const other = "calendar.sensor-000000000002.png";
    const unrelated = "calendar.sensor-ZZZZZZZZZZZZ.png";
    for ([_][]const u8{ selected, other, calendar_path, queue_path, unrelated }) |name|
        try temp.dir.writeFile(.{ .sub_path = name, .data = "1234" });
    try trimCharts(temp.dir, "sensor-000000000001", 4);
    for ([_][]const u8{ selected, calendar_path, queue_path, unrelated }) |name|
        try temp.dir.access(name, .{});
    try std.testing.expectError(error.FileNotFound, temp.dir.access(other, .{}));
}

test "inline view lists replace the cache only when valid and different" {
    var temp = std.testing.tmpDir(.{});
    defer temp.cleanup();
    const allocator = std.testing.allocator;
    const header = "calendar,sensor-aabbccddeeff,sensor-001122334455";
    try updateImageViews(temp.dir, header, null);
    const first = try temp.dir.statFile(views_path);

    try updateImageViews(temp.dir, header, null);
    try updateImageViews(temp.dir, "unavailable", null);
    try updateImageViews(temp.dir, null, null);
    try std.testing.expectError(error.DuplicateView, updateImageViews(temp.dir, "calendar,calendar", null));
    const retained = try temp.dir.statFile(views_path);
    try std.testing.expectEqual(first.inode, retained.inode);
    const cached = try temp.dir.readFileAlloc(allocator, views_path, max_views_header_size);
    defer allocator.free(cached);
    try std.testing.expectEqualStrings("3\ncalendar\nsensor-AABBCCDDEEFF\nsensor-001122334455\n", cached);

    const retired = "calendar.sensor-AABBCCDDEEFF.png";
    const selected = "calendar.sensor-001122334455.png";
    try temp.dir.writeFile(.{ .sub_path = retired, .data = "old" });
    try temp.dir.writeFile(.{ .sub_path = selected, .data = "current" });
    try updateImageViews(temp.dir, "calendar", "sensor-001122334455");
    try std.testing.expectError(error.FileNotFound, temp.dir.access(retired, .{}));
    try temp.dir.access(selected, .{});
    const home = try temp.dir.readFileAlloc(allocator, views_path, max_views_header_size);
    defer allocator.free(home);
    try std.testing.expectEqualStrings("1\ncalendar\n", home);
}
