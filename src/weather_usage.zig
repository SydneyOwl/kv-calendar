const std = @import("std");
const storage = @import("storage.zig");
const Allocator = std.mem.Allocator;

const path = "weather-usage.dat";
const temporary = ".weather-usage.dat.tmp";
const max_size = 64 * 1024;
const Ledger = std.json.ArrayHashMap(u32);

extern fn kv_weather_month() u32;
extern fn kv_weather_monthly_limit() u32;

fn read(dir: std.fs.Dir, allocator: Allocator) !Ledger {
    const file = dir.openFile(path, .{}) catch |err| switch (err) {
        error.FileNotFound => return .{},
        else => return err,
    };
    defer file.close();
    const data = try file.readToEndAlloc(allocator, max_size);
    return std.json.parseFromSliceLeaky(Ledger, allocator, data, .{});
}

fn monthKey(month: u32) ![6]u8 {
    if (month == 0) return error.InvalidMonth;
    var key: [6]u8 = undefined;
    _ = try std.fmt.bufPrint(&key, "{d:0>6}", .{month});
    return key;
}

fn count(dir: std.fs.Dir, allocator: Allocator, month: u32) !u32 {
    const key = try monthKey(month);
    const ledger = try read(dir, allocator);
    return ledger.map.get(&key) orelse 0;
}

fn record(dir: std.fs.Dir, allocator: Allocator, month: u32, limit: u32) !bool {
    const key = try monthKey(month);
    var ledger = try read(dir, allocator);
    const used = ledger.map.get(&key) orelse 0;
    if (limit != 0 and used >= limit) return false;

    const next = try std.math.add(u32, used, 1);
    try ledger.map.put(allocator, &key, next);
    const data = try std.json.Stringify.valueAlloc(allocator, ledger, .{});
    if (data.len > max_size) return error.UsageTooLong;
    try storage.replaceIn(dir, path, temporary, data);
    return true;
}

// Serialize reservations across workers. Readers can use the last complete
// record while a worker is writing its replacement.
pub fn reserveAttempt() !bool {
    const dir = std.fs.cwd();
    const lock = try dir.createFile(".weather-usage.lock", .{
        .truncate = false,
        .lock = .exclusive,
        .mode = 0o600,
    });
    defer lock.close();
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    return record(dir, arena.allocator(), kv_weather_month(), kv_weather_monthly_limit());
}

export fn kv_weather_usage_read(month: u32, out: *u32) bool {
    out.* = 0;
    var arena = std.heap.ArenaAllocator.init(std.heap.page_allocator);
    defer arena.deinit();
    out.* = count(std.fs.cwd(), arena.allocator(), month) catch return false;
    return true;
}

test "last attempt, raised limit, unlimited, and local month rollover" {
    var temp = std.testing.tmpDir(.{});
    defer temp.cleanup();
    var arena = std.heap.ArenaAllocator.init(std.testing.allocator);
    defer arena.deinit();
    const allocator = arena.allocator();
    const december = 202612;
    const january = 202701;

    try std.testing.expectEqual(0, try count(temp.dir, allocator, december));
    try std.testing.expect(try record(temp.dir, allocator, december, 1));
    try std.testing.expect(!try record(temp.dir, allocator, december, 1));
    try std.testing.expectEqual(1, try count(temp.dir, allocator, december));
    try std.testing.expect(try record(temp.dir, allocator, december, 2));
    try std.testing.expect(try record(temp.dir, allocator, december, 0));
    try std.testing.expectEqual(0, try count(temp.dir, allocator, january));
    try std.testing.expect(try record(temp.dir, allocator, january, 1));
    try std.testing.expectEqual(1, try count(temp.dir, allocator, january));
    try std.testing.expectEqual(3, try count(temp.dir, allocator, december));
    try std.testing.expect(!try record(temp.dir, allocator, december, 1));
}

test "unreadable usage is not treated as zero" {
    var temp = std.testing.tmpDir(.{});
    defer temp.cleanup();
    var arena = std.heap.ArenaAllocator.init(std.testing.allocator);
    defer arena.deinit();
    try temp.dir.writeFile(.{ .sub_path = path, .data = "bad ledger" });
    try std.testing.expectError(error.SyntaxError, record(temp.dir, arena.allocator(), 202612, 10));
    var contents: [32]u8 = undefined;
    try std.testing.expectEqualStrings("bad ledger", try temp.dir.readFile(path, &contents));
}
