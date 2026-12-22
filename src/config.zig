const std = @import("std");

pub const Connection = struct {
    url: []const u8,
    client_key: []const u8,
    ca_file: ?[]const u8,
    update_project: []const u8 = "",

    pub fn identity(self: Connection) [32]u8 {
        return fingerprint(.{ self.url, self.client_key, self.ca_file orelse "", self.update_project });
    }

    pub fn authorization(self: Connection, allocator: std.mem.Allocator) !std.http.Client.Request.Headers.Value {
        if (self.client_key.len == 0) return .omit;
        return .{ .override = try std.fmt.allocPrint(allocator, "Bearer {s}", .{self.client_key}) };
    }
};

pub const Weather = struct {
    host: []const u8,
    key: []const u8,
    longitude: f64,
    latitude: f64,

    pub fn identity(self: Weather) [32]u8 {
        var buffer: [32]u8 = undefined;
        const location = std.fmt.bufPrint(&buffer, "{d:.2},{d:.2}", .{ self.longitude, self.latitude }) catch unreachable;
        // Keep direct requests separate from caches produced through City Lookup.
        return fingerprint(.{ self.host, self.key, "coordinates", location });
    }
};

fn fingerprint(fields: anytype) [32]u8 {
    var hash = std.crypto.hash.sha2.Sha256.init(.{});
    inline for (fields) |value| {
        hash.update(value);
        hash.update("\x00");
    }
    return hash.finalResult();
}

// Standalone parser tests exercise the optional fields without a generated build module.
const with_ota = @import("builtin").is_test or @import("build-config").ota;

const Config = struct {
    remote: ?Connection = null,
    weather: ?Weather = null,
    ota_enabled: if (with_ota) bool else void = if (with_ota) false else {},
    ota: if (with_ota) ?Connection else void = if (with_ota) null else {},
};

pub fn read(allocator: std.mem.Allocator) !Config {
    const file = try std.fs.cwd().openFile("calendar.conf", .{});
    defer file.close();
    return parse(try file.readToEndAlloc(allocator, 64 * 1024));
}

pub fn httpsUri(url: []const u8) !std.Uri {
    const uri = try std.Uri.parse(url);
    if (!std.mem.eql(u8, uri.scheme, "https") or uri.host == null or
        uri.user != null or uri.password != null)
        return error.HttpsUrlRequired;
    return uri;
}

fn validHost(host: []const u8) bool {
    if (host.len == 0 or host.len > std.Uri.host_name_max) return false;
    var labels = std.mem.splitScalar(u8, host, '.');
    while (labels.next()) |label| {
        if (label.len == 0 or label.len > 63 or label[0] == '-' or label[label.len - 1] == '-') return false;
        for (label) |c| if (!std.ascii.isAlphanumeric(c) and c != '-') return false;
    }
    return true;
}

fn connection(url: []const u8, key: []const u8, ca: []const u8, project: []const u8) ?Connection {
    if (key.len != 0 and key.len != 43) return null;
    for (key) |c| if (!std.ascii.isAlphanumeric(c) and c != '-' and c != '_') return null;
    if (std.mem.indexOfAny(u8, url, " %\\") != null) return null;
    const uri = httpsUri(url) catch return null;
    if (uri.query != null or uri.fragment != null or uri.port == 0) return null;
    var buf: [std.Uri.host_name_max]u8 = undefined;
    const host = uri.getHost(&buf) catch return null;
    if (host.len > 2 and host[0] == '[' and host[host.len - 1] == ']') {
        _ = std.net.Address.parseIp6(host[1 .. host.len - 1], 0) catch return null;
    } else if (!validHost(host)) return null;
    return .{ .url = url, .client_key = key, .ca_file = if (ca.len == 0) null else ca, .update_project = project };
}

fn validProject(slug: []const u8) bool {
    if (slug.len == 0 or slug.len > 36 or slug[0] == '-' or slug[slug.len - 1] == '-') return false;
    for (slug) |c| if (!std.ascii.isDigit(c) and !std.ascii.isLower(c) and c != '-') return false;
    return true;
}

const Field = if (with_ota) enum {
    url,
    client_key,
    ca_file,
    api_host,
    api_key,
    location,
    ota_enabled,
    update_url,
    update_client_key,
    update_project,
    update_ca_file,
} else enum { url, client_key, ca_file, api_host, api_key, location };

fn parseCoordinate(component: []const u8, limit: f64) ?f64 {
    const text = std.mem.trim(u8, component, " \t");
    if (text.len == 0) return null;
    const digits = if (text[0] == '-' or text[0] == '+') text[1..] else text;
    var decimal_point = false;
    for (digits) |c| {
        if (std.ascii.isDigit(c)) continue;
        if (c != '.' or decimal_point) return null;
        decimal_point = true;
    }
    const value = std.fmt.parseFloat(f64, text) catch return null;
    if (!std.math.isFinite(value) or @abs(value) > limit) return null;
    return value;
}

fn parse(bytes: []const u8) Config {
    var fields = std.EnumArray(Field, []const u8).initFill("");
    var seen = std.EnumSet(Field).initEmpty();
    var bad = std.EnumSet(Field).initEmpty();
    var lines = std.mem.splitScalar(u8, bytes, '\n');
    while (lines.next()) |line| {
        const trimmed = std.mem.trim(u8, line, " \t\r");
        if (trimmed.len == 0 or trimmed[0] == '#') continue;
        const sep = std.mem.indexOfScalar(u8, trimmed, '=') orelse trimmed.len;
        const name = std.mem.trim(u8, trimmed[0..sep], " \t");
        const field = std.meta.stringToEnum(Field, name) orelse continue;
        if (sep == trimmed.len or seen.contains(field)) {
            bad.insert(field);
            continue;
        }
        seen.insert(field);
        const value = std.mem.trim(u8, trimmed[sep + 1 ..], " \t");
        for (value) |c| if (std.ascii.isControl(c) and (field != .location or c != '\t')) {
            bad.insert(field);
            break;
        };
        fields.set(field, value);
    }

    // Invalid or repeated fields disable only the affected service.
    var result: Config = .{};
    if (!bad.contains(.url) and !bad.contains(.client_key) and !bad.contains(.ca_file))
        result.remote = connection(fields.get(.url), fields.get(.client_key), fields.get(.ca_file), "");
    if (with_ota) {
        result.ota_enabled = !bad.contains(.ota_enabled) and std.mem.eql(u8, fields.get(.ota_enabled), "true");
        if (result.ota_enabled and fields.get(.update_client_key).len != 0 and
            !bad.contains(.update_url) and !bad.contains(.update_client_key) and
            !bad.contains(.update_ca_file) and !bad.contains(.update_project) and validProject(fields.get(.update_project)))
            result.ota = connection(fields.get(.update_url), fields.get(.update_client_key), fields.get(.update_ca_file), fields.get(.update_project));
    }

    const host = fields.get(.api_host);
    const key = fields.get(.api_key);
    const location = fields.get(.location);
    if (!bad.contains(.api_host) and !bad.contains(.api_key) and !bad.contains(.location) and
        validHost(host) and key.len > 0 and key.len <= 256 and location.len <= 256)
    {
        for (key) |c| if (c <= ' ' or c >= 127) return result;
        const comma = std.mem.indexOfScalar(u8, location, ',') orelse return result;
        const longitude = parseCoordinate(location[0..comma], 180) orelse return result;
        const latitude = parseCoordinate(location[comma + 1 ..], 90) orelse return result;
        result.weather = .{ .host = host, .key = key, .longitude = longitude, .latitude = latitude };
    }
    return result;
}

test "independent services, no implicit OTA" {
    const expect = std.testing.expect;
    const empty = parse("");
    try expect(empty.remote == null and empty.weather == null and !empty.ota_enabled);
    const remote = "url=https://example.org\nclient_key=" ++ "x" ** 43 ++ "\nca_file=\n";
    const weather = "api_host=example.org\napi_key=example\nlocation=116.41,39.92\n";
    const ota = "update_url=https://example.org\nupdate_project=demo\nupdate_client_key=" ++ "y" ** 43 ++ "\n";
    const full = parse(remote ++ weather ++ ota);
    try expect(full.remote != null and full.weather != null and full.ota == null);
    const only_ota = parse(ota ++ "ota_enabled=true\n");
    try expect(only_ota.remote == null and only_ota.weather == null and only_ota.ota != null);
    const partial = parse(weather ++ "url=http://example.org\nclient_key=bad\nota_enabled=true\nota_enabled=false");
    try expect(partial.weather != null and partial.remote == null and !partial.ota_enabled);
    try expect(parse(remote ++ "api_host=bad\napi_key=\n").remote != null);
}

test "weather only accepts decimal longitude and latitude" {
    const prefix = "api_host=example.org\napi_key=example\nlocation=";
    const options = parse(prefix ++ "-123.4567,\t +45.6789\n").weather.?;
    try std.testing.expectEqual(@as(f64, -123.4567), options.longitude);
    try std.testing.expectEqual(@as(f64, 45.6789), options.latitude);
    const rounded = parse(prefix ++ "-123.46,45.68").weather.?;
    try std.testing.expectEqualSlices(u8, &options.identity(), &rounded.identity());
    const legacy = fingerprint(.{ rounded.host, rounded.key, "-123.46,45.68" });
    try std.testing.expect(!std.mem.eql(u8, &rounded.identity(), &legacy));

    try std.testing.expect(parse(prefix ++ "180,-90").weather != null);
    inline for ([_][]const u8{ "", "London", "101010100", "12,", "12,34,56", "180.001,0", "0,-90.001", "nan,1", "1e2,1" }) |invalid| {
        try std.testing.expect(parse(prefix ++ invalid).weather == null);
    }
}

test "only calendar requests can omit authorization" {
    const expect = std.testing.expect;
    const url = "url=https://example.org\n";
    const public = parse(url).remote.?;
    const blank = parse(url ++ "client_key= \n").remote.?;
    try expect(try public.authorization(std.testing.allocator) == .omit);
    try expect(std.mem.eql(u8, &public.identity(), &blank.identity()));
    const key = "x" ** 43;
    const private = parse(url ++ "client_key=" ++ key).remote.?;
    const header = try private.authorization(std.testing.allocator);
    defer std.testing.allocator.free(header.override);
    try expect(std.mem.eql(u8, header.override, "Bearer " ++ key));
    try expect(!std.mem.eql(u8, &public.identity(), &private.identity()));
    try expect(parse(url ++ "client_key=bad").remote == null);
    try expect(parse(url ++ "client_key=\nclient_key=").remote == null);
    const ota = "ota_enabled=true\nupdate_url=https://example.org\nupdate_project=demo\n";
    try expect(parse(ota).ota == null and parse(ota ++ "update_client_key=").ota == null);
}
