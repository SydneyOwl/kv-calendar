const std = @import("std");
const Allocator = std.mem.Allocator;
const config_file = @import("config.zig");
const Config = config_file.Connection;
const httpsUri = config_file.httpsUri;
const http = @import("download.zig");
const appendPath = http.appendPath;
const openGet = http.openGet;

pub const max_ota_size = 4 * 1024 * 1024;
const ota_config = @import("build-config");
const app_tag: [:0]const u8 = ota_config.tag;
const app_build: u32 = ota_config.build;
const ota_public_key = @embedFile("ota-public-key.bin");
// Release Dispatcher checks the embedded tag and signing key before publishing a release.
const release_id_prefix = "OWLKVOYAGE-OTA-V1\x00";
const release_id = release_id_prefix ++ app_tag ++ "\x00" ++ ota_public_key.*;
const release_tag_end = release_id_prefix.len + app_tag.len;
const candidate_path = ".kv-app.candidate";
const download_path = if (ota_config.desktop) "dist/.kv-app.download" else ".kv-app.download";
const latest_path = if (ota_config.desktop) ".ota.desktop.latest" else ".ota.latest";

fn receiveBody(allocator: Allocator, request: *std.http.Client.Request, maximum: usize) ![]u8 {
    var response = try request.receiveHead(&.{});
    if (response.head.status == .no_content) return error.OtaUnavailable;
    if (response.head.status == .unauthorized) return error.OtaUnauthorized;
    if (response.head.status != .ok) return error.OtaHttpStatus;
    return readResponseBody(allocator, &response, maximum);
}

fn readResponseBody(allocator: Allocator, response: *std.http.Client.Response, maximum: usize) ![]u8 {
    if (response.head.content_encoding != .identity) return error.UnsupportedCompressionMethod;
    if (response.head.content_length) |length| {
        if (length > maximum) return error.OtaBodyTooLarge;
    }
    const body = try allocator.alloc(u8, maximum + 1);
    var transfer_buffer: [64]u8 = undefined;
    const reader = response.reader(&transfer_buffer);
    const count = reader.readSliceShort(body) catch |err| return response.bodyErr() orelse err;
    if (count > maximum) return error.OtaBodyTooLarge;
    return body[0..count];
}

const OtaManifest = struct {
    build: u32,
    size: u32,
    sha256: [32]u8,
};

fn requireField(object: std.json.ObjectMap, name: []const u8) !std.json.Value {
    return object.get(name) orelse error.InvalidOtaManifest;
}

fn validateManifest(allocator: Allocator, manifest: []const u8, project: []const u8) !OtaManifest {
    var parsed = try std.json.parseFromSlice(std.json.Value, allocator, manifest, .{});
    defer parsed.deinit();
    const value = parsed.value;
    if (value != .object) return error.InvalidOtaManifest;
    const object = value.object;
    const schema = try requireField(object, "schema");
    if (schema != .integer or schema.integer != 1) return error.InvalidOtaManifest;
    const project_value = try requireField(object, "project");
    if (project_value != .string or !std.mem.eql(u8, project_value.string, project)) return error.InvalidOtaManifest;
    const target = try requireField(object, "target");
    if (target != .string or !std.mem.eql(u8, target.string, "kindle-voyage")) return error.InvalidOtaManifest;
    const tag_value = try requireField(object, "tag");
    if (tag_value != .string) return error.InvalidOtaManifest;
    const tag = tag_value.string;
    if (tag.len < 6 or tag[0] != 'v') return error.InvalidOtaManifest;
    var parts = std.mem.splitScalar(u8, tag[1..], '.');
    var build: u32 = 0;
    for (0..3) |_| {
        const part = parts.next() orelse return error.InvalidOtaManifest;
        if (part.len == 0 or part.len > 3 or (part.len > 1 and part[0] == '0')) return error.InvalidOtaManifest;
        for (part) |digit| if (!std.ascii.isDigit(digit)) return error.InvalidOtaManifest;
        build = build * 1000 + try std.fmt.parseInt(u32, part, 10);
    }
    if (parts.next() != null) return error.InvalidOtaManifest;
    const build_value = try requireField(object, "build");
    if (build_value != .integer or build_value.integer != build) return error.InvalidOtaManifest;
    const size_value = try requireField(object, "size");
    if (size_value != .integer or size_value.integer <= 0 or size_value.integer > max_ota_size) return error.InvalidOtaManifest;
    const digest_value = try requireField(object, "sha256");
    if (digest_value != .string or digest_value.string.len != 64) return error.InvalidOtaManifest;
    var digest: [32]u8 = undefined;
    _ = std.fmt.hexToBytes(&digest, digest_value.string) catch return error.InvalidOtaManifest;
    return .{ .build = build, .size = @intCast(size_value.integer), .sha256 = digest };
}

fn fetchLatest(allocator: Allocator, config: Config) !OtaManifest {
    const embedded_key = kv_ota_public_key();
    const path = try std.fmt.allocPrint(allocator, "api/v1/projects/{s}/latest", .{config.update_project});
    const uri = try httpsUri(try appendPath(allocator, config.url, path));
    var get = try openGet(allocator, config, uri);
    defer get.deinit();
    const body = try receiveBody(allocator, &get.request, 16 * 1024);

    var parsed = try std.json.parseFromSlice(std.json.Value, allocator, body, .{});
    defer parsed.deinit();
    if (parsed.value != .object) return error.InvalidOtaEnvelope;
    const object = parsed.value.object;
    const manifest_value = try requireField(object, "manifest");
    const signature_value = try requireField(object, "signature");
    if (manifest_value != .string or signature_value != .string) return error.InvalidOtaEnvelope;
    const manifest_base64 = manifest_value.string;
    const signature_base64 = signature_value.string;
    const manifest_size = try std.base64.standard.Decoder.calcSizeForSlice(manifest_base64);
    const manifest = try allocator.alloc(u8, manifest_size);
    defer allocator.free(manifest);
    try std.base64.standard.Decoder.decode(manifest, manifest_base64);
    const signature_size = try std.base64.standard.Decoder.calcSizeForSlice(signature_base64);
    if (signature_size != 64) return error.InvalidOtaSignature;
    var signature: [64]u8 = undefined;
    try std.base64.standard.Decoder.decode(&signature, signature_base64);
    const public_key = std.crypto.sign.Ed25519.PublicKey.fromBytes(embedded_key[0..32].*) catch return error.InvalidOtaPublicKey;
    std.crypto.sign.Ed25519.Signature.fromBytes(signature).verify(manifest, public_key) catch return error.InvalidOtaSignature;
    return validateManifest(allocator, manifest, config.update_project);
}

fn checkElf(file: std.fs.File, size: usize) !void {
    var header: [52]u8 = undefined;
    if (size < header.len or try file.preadAll(&header, 0) != header.len) return error.InvalidElf;
    if (!std.mem.eql(u8, header[0..7], "\x7fELF\x01\x01\x01") or
        std.mem.readInt(u16, header[16..18], .little) != 2 or
        std.mem.readInt(u16, header[18..20], .little) != 40 or
        std.mem.readInt(u32, header[20..24], .little) != 1 or
        std.mem.readInt(u16, header[40..42], .little) != header.len)
        return error.InvalidElf;
    const entry = std.mem.readInt(u32, header[24..28], .little) & ~@as(u32, 1);
    const phoff: u64 = std.mem.readInt(u32, header[28..32], .little);
    const phentsize: u64 = std.mem.readInt(u16, header[42..44], .little);
    const phnum: u64 = std.mem.readInt(u16, header[44..46], .little);
    if (phoff < header.len or phentsize != 32 or phnum == 0 or phnum > 64 or phoff + phnum * phentsize > size)
        return error.InvalidElf;
    var executable_entry = false;
    for (0..@intCast(phnum)) |index| {
        var segment: [32]u8 = undefined;
        if (try file.preadAll(&segment, phoff + index * phentsize) != segment.len) return error.InvalidElf;
        switch (std.mem.readInt(u32, segment[0..4], .little)) {
            2, 3 => return error.DynamicElf,
            1 => {
                const start: u64 = std.mem.readInt(u32, segment[4..8], .little);
                const address: u64 = std.mem.readInt(u32, segment[8..12], .little);
                const file_size: u64 = std.mem.readInt(u32, segment[16..20], .little);
                const memory_size = std.mem.readInt(u32, segment[20..24], .little);
                const flags = std.mem.readInt(u32, segment[24..28], .little);
                if (file_size > memory_size or start + file_size > size) return error.InvalidElf;
                if (flags & 1 != 0 and entry >= address and entry < address + file_size) executable_entry = true;
            },
            else => {},
        }
    }
    if (!executable_entry) return error.InvalidElf;
}

fn downloadOta(allocator: Allocator, config: Config, manifest: OtaManifest) !void {
    var path_buffer: [128]u8 = undefined;
    const path = try std.fmt.bufPrint(&path_buffer, "api/v1/projects/{s}/releases/{d}/artifact", .{ config.update_project, manifest.build });
    const uri = try httpsUri(try appendPath(allocator, config.url, path));
    var get = try openGet(allocator, config, uri);
    defer get.deinit();
    var response = try get.request.receiveHead(&.{});
    if (response.head.status == .unauthorized) return error.OtaUnauthorized;
    if (response.head.status != .ok) return error.OtaHttpStatus;
    if (response.head.content_encoding != .identity) return error.UnsupportedCompressionMethod;
    if (response.head.content_length) |length| {
        if (length != manifest.size) return error.OtaSizeMismatch;
    }
    const dir = std.fs.cwd();
    if (ota_config.desktop) try dir.makePath("dist");
    const file = try dir.createFile(download_path, .{ .read = true, .exclusive = true, .mode = if (ota_config.desktop) 0o644 else 0o755 });
    defer dir.deleteFile(download_path) catch {};
    {
        defer file.close();
        var transfer_buffer: [64]u8 = undefined;
        const reader = response.reader(&transfer_buffer);
        var digest_stream = std.crypto.hash.sha2.Sha256.init(.{});
        var total: usize = 0;
        var buffer: [8192]u8 = undefined;
        while (true) {
            const limit = @min(buffer.len, manifest.size - total + 1);
            const count = reader.readSliceShort(buffer[0..limit]) catch |err| return response.bodyErr() orelse err;
            if (count > manifest.size - total) return error.OtaSizeMismatch;
            try file.writeAll(buffer[0..count]);
            digest_stream.update(buffer[0..count]);
            total += count;
            if (count < limit) break;
        }
        if (total != manifest.size) return error.OtaSizeMismatch;
        var digest: [32]u8 = undefined;
        digest_stream.final(&digest);
        if (!std.mem.eql(u8, &digest, &manifest.sha256)) return error.OtaChecksumMismatch;
        try checkElf(file, total);
        try file.sync();
    }
    var destination_buffer: [40]u8 = undefined;
    const destination = if (ota_config.desktop)
        try std.fmt.bufPrint(&destination_buffer, "dist/kv-app-v{d}.{d}.{d}", .{
            manifest.build / 1000000, (manifest.build / 1000) % 1000, manifest.build % 1000,
        })
    else
        candidate_path;
    try dir.rename(download_path, destination);
}

export fn kv_check_ota(current_build: u32) c_int {
    checkOta(current_build) catch |err| {
        std.log.err("OTA check failed: {s}", .{@errorName(err)});
        return switch (err) {
            error.OtaUnavailable => 2,
            error.OtaUnauthorized => 3,
            error.OtaUpToDate => 4,
            error.UpdateNotConfigured, error.HttpsUrlRequired => 6,
            else => 1,
        };
    };
    return 0;
}

export fn kv_download_ota(current_build: u32) c_int {
    downloadCheckedOta(current_build) catch |err| {
        std.log.err("OTA download failed: {s}", .{@errorName(err)});
        return switch (err) {
            error.OtaUnauthorized => 3,
            error.OtaUpToDate => 4,
            error.UpdateNotConfigured, error.HttpsUrlRequired => 6,
            error.OtaStale => 5,
            else => 1,
        };
    };
    return 0;
}

pub fn version() [*:0]const u8 {
    return release_id[release_id_prefix.len..release_tag_end :0].ptr;
}

export fn kv_app_build() u32 {
    return app_build;
}

export fn kv_ota_public_key() [*]const u8 {
    return release_id[release_tag_end + 1 ..].ptr;
}

fn readLatestBuild() !u32 {
    const file = try std.fs.cwd().openFile(latest_path, .{});
    defer file.close();
    var buffer: [16]u8 = undefined;
    const size = try file.readAll(&buffer);
    const text = std.mem.trim(u8, buffer[0..size], " \t\r\n");
    return std.fmt.parseInt(u32, text, 10);
}

fn writeLatestBuild(build: u32) !void {
    const dir = std.fs.cwd();
    const temporary = latest_path ++ ".tmp";
    var buffer: [16]u8 = undefined;
    const text = try std.fmt.bufPrint(&buffer, "{d}\n", .{build});
    const file = try dir.createFile(temporary, .{ .exclusive = true });
    defer dir.deleteFile(temporary) catch {};
    {
        defer file.close();
        try file.writeAll(text);
        try file.sync();
    }
    try dir.rename(temporary, latest_path);
}

fn checkOta(current_build: u32) !void {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const allocator = arena.allocator();
    const config = try readOtaConfig(allocator);
    const manifest = try fetchLatest(allocator, config);
    if (manifest.build <= current_build) return error.OtaUpToDate;
    try writeLatestBuild(manifest.build);
}

fn downloadCheckedOta(current_build: u32) !void {
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    const allocator = arena.allocator();
    const config = try readOtaConfig(allocator);
    const manifest = try fetchLatest(allocator, config);
    if (manifest.build <= current_build) return error.OtaUpToDate;
    if (manifest.build != try readLatestBuild()) return error.OtaStale;
    try downloadOta(allocator, config, manifest);
}

fn readOtaConfig(allocator: Allocator) !Config {
    const cfg = config_file.read(allocator) catch return error.UpdateNotConfigured;
    return cfg.ota orelse error.UpdateNotConfigured;
}
