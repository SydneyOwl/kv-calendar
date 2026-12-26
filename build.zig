const std = @import("std");

pub fn build(b: *std.Build) !void {
    const desktop = b.option(bool, "desktop", "Build the native Linux X11 preview") orelse false;
    const optimize = b.option(std.builtin.OptimizeMode, "optimize", "optimization mode") orelse .ReleaseSmall;
    if (desktop and b.graph.host.result.os.tag != .linux) return error.UnsupportedDesktop;
    const target = if (desktop) b.graph.host else b.resolveTargetQuery(.{
        .cpu_arch = .arm,
        .cpu_model = .{ .explicit = &std.Target.arm.cpu.cortex_a9 },
        .os_tag = .linux,
        .os_version_min = .{ .semver = .{ .major = 3, .minor = 0, .patch = 35 } },
        .abi = .musleabi,
    });
    const ota = b.option(bool, "ota", "Compile the experimental updater") orelse false;
    const ota_tag = b.option([]const u8, "ota_tag", "Application version tag") orelse "v0.0.0";
    const ota_build = try buildNumber(ota_tag);
    if (b.option(u32, "ota_build", "Optional numeric build, must match ota_tag")) |supplied| {
        if (supplied != ota_build) return error.OtaBuildDoesNotMatchTag;
    }
    const key_base64 = b.option([]const u8, "ota_public_key", "Base64-encoded Ed25519 public key");
    const key_file = b.option([]const u8, "ota_public_key_file", "Raw 32-byte Ed25519 public key file");
    if (!ota and (key_base64 != null or key_file != null)) return error.OtaNotEnabled;

    const app_module = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
    });
    app_module.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &.{
            "kv.c",       "ui.c",                                   "paint.c", "calendar.c", "weather_icons.c", "settings.c", "tools.c", "qr.c",
            "terminal.c", if (desktop) "desktop.c" else "device.c",
        },
        .flags = &.{ "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror" },
    });
    if (desktop) {
        app_module.addCMacro("KV_DESKTOP", "1");
        app_module.linkSystemLibrary("x11", .{ .use_pkg_config = .force });
        app_module.linkSystemLibrary("libpng", .{ .use_pkg_config = .force });
    }
    app_module.addIncludePath(b.path("src"));
    const download = b.addObject(.{
        .name = "calendar-download",
        .root_module = b.createModule(.{
            .root_source_file = b.path("src/download.zig"),
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .single_threaded = true,
        }),
    });
    const generated_files = b.addWriteFiles();
    if (ota) {
        app_module.addCMacro("KV_OTA", "1");
        if (key_base64 != null and key_file != null) return error.ConflictingOtaPublicKeyOptions;
        const public_key: []const u8 = if (key_base64) |encoded| blk: {
            const decoder = std.base64.standard.Decoder;
            const len = decoder.calcSizeForSlice(encoded) catch return error.InvalidEd25519PublicKey;
            if (len != 32) return error.InvalidEd25519PublicKey;
            const bytes = try b.allocator.alloc(u8, len);
            decoder.decode(bytes, encoded) catch return error.InvalidEd25519PublicKey;
            break :blk bytes;
        } else if (key_file) |file|
            try std.fs.cwd().readFileAlloc(b.allocator, file, 32)
        else
            return error.MissingOtaPublicKey;
        if (public_key.len != 32 or std.mem.allEqual(u8, public_key, 0)) return error.InvalidEd25519PublicKey;
        const generated_public_key = generated_files.add("ota-public-key.bin", public_key);
        download.root_module.addAnonymousImport("ota-public-key.bin", .{ .root_source_file = generated_public_key });
    }
    const generated_config = generated_files.add("build-config.zig", try std.fmt.allocPrint(b.allocator,
        \\pub const tag: [:0]const u8 = "{s}";
        \\pub const build: u32 = {d};
        \\pub const ota = {any};
        \\pub const desktop = {any};
    , .{ ota_tag, ota_build, ota, desktop }));
    download.root_module.addAnonymousImport("build-config", .{ .root_source_file = generated_config });
    app_module.addObject(download);
    const app = b.addExecutable(.{
        .name = if (desktop) "kv-app-desktop" else "kv-app",
        .root_module = app_module,
        .linkage = if (desktop) .dynamic else .static,
    });
    b.installArtifact(app);
    addTests(b);
}

fn addTests(b: *std.Build) void {
    const target = b.resolveTargetQuery(.{ .os_tag = .linux, .abi = .musl });
    const tests = b.step("test", "Run offline tests on Linux");
    const bins = b.step("test-bins", "Cross-compile the Linux test binaries");
    const hooks = b.addWriteFiles();
    const unit = b.addTest(.{
        .name = "unit",
        .root_module = b.createModule(.{
            .root_source_file = b.path("src/download.zig"),
            .target = target,
            .optimize = .ReleaseSafe,
            .link_libc = true,
            .single_threaded = true,
        }),
    });
    unit.root_module.addAnonymousImport("build-config", .{ .root_source_file = hooks.add("test-config.zig",
        \\pub const tag: [:0]const u8 = "v0.0.0";
        \\pub const ota = false;
    ) });
    unit.root_module.addCSourceFiles(.{ .files = &.{ "src/settings.c", "tests/worker_hooks.c" } });
    tests.dependOn(&b.addRunArtifact(unit).step);
    bins.dependOn(&b.addInstallBinFile(unit.getEmittedBin(), unit.name).step);

    const drawing = [_][]const u8{ "src/paint.c", "src/calendar.c", "src/weather_icons.c", "src/tools.c", "src/qr.c", "src/terminal.c" };
    const cases = [_]struct { name: []const u8, files: []const []const u8 }{
        .{ .name = "app-state", .files = &.{"tests/app_state.c"} },
        .{ .name = "calendar-render", .files = &([_][]const u8{"tests/calendar_render.c"} ++ drawing) },
        .{ .name = "eips-timeout", .files = &([_][]const u8{ "tests/eips_timeout.c", "src/ui.c", "src/device.c" } ++ drawing) },
    };
    for (cases) |case| {
        const module = b.createModule(.{ .target = target, .optimize = .ReleaseSafe, .link_libc = true });
        module.addIncludePath(b.path("src"));
        module.addCSourceFiles(.{
            .files = case.files,
            .flags = &.{ "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-fdata-sections" },
        });
        module.addCSourceFile(.{ .file = b.path("src/settings.c") });
        const exe = b.addExecutable(.{ .name = case.name, .root_module = module });
        exe.link_gc_sections = true;
        tests.dependOn(&b.addRunArtifact(exe).step);
        bins.dependOn(&b.addInstallArtifact(exe, .{}).step);
    }
    tests.dependOn(&b.addSystemCommand(&.{ "sh", "tests/boot.sh" }).step);
}

fn buildNumber(tag: []const u8) !u32 {
    if (tag.len < 6 or tag[0] != 'v') return error.InvalidOtaTag;
    var parts = std.mem.splitScalar(u8, tag[1..], '.');
    var number: u32 = 0;
    for (0..3) |_| {
        const part = parts.next() orelse return error.InvalidOtaTag;
        if (part.len == 0 or part.len > 3 or (part.len > 1 and part[0] == '0')) return error.InvalidOtaTag;
        for (part) |digit| if (!std.ascii.isDigit(digit)) return error.InvalidOtaTag;
        number = number * 1000 + try std.fmt.parseInt(u32, part, 10);
    }
    if (parts.next() != null) return error.InvalidOtaTag;
    return number;
}
