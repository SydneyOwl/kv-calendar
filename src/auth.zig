const std = @import("std");
const storage = @import("storage.zig");

const path = "auth.dat";
const magic = "KV-A2id-1";
const Record = extern struct {
    version: [magic.len]u8 = magic.*,
    salt: [16]u8,
    verifier: [32]u8,
    checksum: [4]u8 = undefined,

    fn crc(self: *const Record) [4]u8 {
        const data = std.mem.asBytes(self)[0..@offsetOf(Record, "checksum")];
        return @bitCast(std.hash.Crc32.hash(data));
    }
};

fn load() !Record {
    const file: std.fs.File = .{ .handle = try std.posix.open(path, .{
        .CLOEXEC = true,
        .NOFOLLOW = true,
        .NONBLOCK = true,
    }, 0) };
    defer file.close();
    var record: Record = undefined;
    var extra: [1]u8 = undefined;
    if (try file.readAll(std.mem.asBytes(&record)) != @sizeOf(Record) or
        try file.read(&extra) != 0 or !std.mem.eql(u8, &record.version, magic) or
        !std.mem.eql(u8, &record.checksum, &record.crc())) return error.InvalidRecord;
    return record;
}

fn derive(password: []const u8, salt: *const [16]u8, out: *[32]u8) !void {
    if (password.len == 0 or password.len > 64) return error.InvalidPassword;
    const argon2 = std.crypto.pwhash.argon2;
    // Keep costs fixed. An untrusted file cannot request extra RAM or threads.
    try argon2.kdf(std.heap.page_allocator, out, password, salt, .owasp_2id, .argon2id);
}

export fn kv_auth_status() c_int {
    _ = load() catch |err| return if (err == error.FileNotFound) 0 else -1;
    return 1;
}

export fn kv_auth_verify(password: [*:0]const u8) c_int {
    const record = load() catch return -1;
    var candidate: [32]u8 = undefined;
    defer std.crypto.secureZero(u8, &candidate);
    derive(std.mem.span(password), &record.salt, &candidate) catch return -1;
    return @intFromBool(std.crypto.timing_safe.eql([32]u8, record.verifier, candidate));
}

export fn kv_auth_save(password: [*:0]const u8) bool {
    if (kv_auth_status() < 0) return false;
    var record: Record = .{ .salt = undefined, .verifier = undefined };
    defer std.crypto.secureZero(u8, std.mem.asBytes(&record));
    // Linux 3.0 lacks getrandom. Treat entropy failure as a failed save.
    const source = std.fs.openFileAbsolute("/dev/urandom", .{}) catch return false;
    defer source.close();
    if ((source.readAll(&record.salt) catch return false) != record.salt.len) return false;
    derive(std.mem.span(password), &record.salt, &record.verifier) catch return false;
    record.checksum = record.crc();
    storage.replace(path, ".auth.dat.tmp", std.mem.asBytes(&record)) catch return false;
    return true;
}

export fn kv_auth_remove() bool {
    if (kv_auth_status() != 1) return false;
    std.fs.cwd().deleteFile(path) catch return false;
    return true;
}

test "isolated password lifecycle and damaged record" {
    const expect = std.testing.expect;
    var tmp = std.testing.tmpDir(.{});
    defer tmp.cleanup();
    var cwd = try std.fs.cwd().openDir(".", .{});
    defer cwd.close();
    try tmp.dir.setAsCwd();
    defer cwd.setAsCwd() catch unreachable;
    try expect(kv_auth_status() == 0);
    try expect(kv_auth_save("first") and kv_auth_status() == 1);
    try expect(kv_auth_verify("other") == 0 and kv_auth_verify("first") == 1);
    try expect(kv_auth_save("second") and kv_auth_verify("second") == 1);
    try expect(kv_auth_remove() and kv_auth_status() == 0);
    try tmp.dir.writeFile(.{ .sub_path = path, .data = "damaged" });
    try expect(kv_auth_status() < 0 and kv_auth_verify("first") < 0);
}
