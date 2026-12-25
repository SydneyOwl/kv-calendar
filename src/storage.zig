const std = @import("std");

// Keep the previous good record until all bytes have reached disk. Do not
// follow a stale temporary file (a worker may have been killed mid-write).
pub fn replace(path: []const u8, temporary: []const u8, data: []const u8) !void {
    try replaceIn(std.fs.cwd(), path, temporary, data);
}

pub fn replaceIn(dir: std.fs.Dir, path: []const u8, temporary: []const u8, data: []const u8) !void {
    try removeIfPresent(dir, temporary);
    const file = try dir.createFile(temporary, .{ .exclusive = true, .mode = 0o600 });
    errdefer dir.deleteFile(temporary) catch {};
    {
        defer file.close();
        try file.writeAll(data);
        try file.sync();
    }
    try dir.rename(temporary, path);
}

pub fn removeIfPresent(dir: std.fs.Dir, path: []const u8) !void {
    dir.deleteFile(path) catch |err| if (err != error.FileNotFound) return err;
}
