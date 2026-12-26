#define _GNU_SOURCE

#include "device.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define POWERD "com.lab126.powerd"
#define DEVICED "com.lab126.deviced"
#define WARIO_BATTERY "/sys/devices/system/wario_battery/wario_battery0"
#define BATTERY_SUPPLY "/sys/class/power_supply/max77696-battery"
#define FIRMWARE "/etc/prettyversion.txt"
#define STORAGE_PATH "/mnt/us"
#define LIPC_TIMEOUT_MS 1500
#define EIPS_TIMEOUT_MS 10000
#define EIPS_REAP_MS 250

pid_t kv_start_power_command(bool reboot)
{
    const char *name = reboot ? "reboot" : "poweroff";
    char *const args[] = {(char *)name, NULL};
    const char *path = reboot ? "/sbin/reboot" : "/sbin/poweroff";
    pid_t child;
    int error = posix_spawn(&child, path, NULL, NULL, args, environ);
    if (error == ENOENT || error == ENOTDIR) {
        path = reboot ? "/usr/sbin/reboot" : "/usr/sbin/poweroff";
        error = posix_spawn(&child, path, NULL, NULL, args, environ);
    }
    if (error != 0) {
        fprintf(stderr, "kv-app: %s: %s\n", path, strerror(error));
        return -1;
    }
    return child;
}

static char *read_trimmed(const char *path, char *buffer, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd == -1)
        return NULL;
    ssize_t length;
    do {
        length = read(fd, buffer, size - 1);
    } while (length < 0 && errno == EINTR);
    close(fd);
    if (length <= 0)
        return NULL;
    buffer[length] = '\0';
    char *end = buffer + length;
    while (end > buffer && isspace((unsigned char)end[-1]))
        --end;
    *end = '\0';
    return buffer;
}

static int parse_number(const char *text, int maximum)
{
    char *end;
    long value = strtol(text, &end, 10);
    if (end == text || *end || value < 0 || value > maximum)
        return -1;
    return (int)value;
}

static int read_battery_file(const char *path)
{
    char text[32];
    return read_trimmed(path, text, sizeof(text)) ? parse_number(text, 100) : -1;
}

static int64_t monotonic_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) == -1)
        return -1;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

/* SIGCHLD normally interrupts poll. Recheck periodically in case the signal
 * arrived between waitpid and poll. Only reap our own display process. */
static pid_t wait_eips(pid_t child, int *status, int64_t deadline)
{
    for (;;) {
        pid_t result = waitpid(child, status, WNOHANG);
        if (result == child || (result < 0 && errno == ECHILD))
            return result;
        int64_t now = monotonic_ms();
        if (now < 0 || now >= deadline)
            return 0;
        int64_t remaining = deadline - now;
        (void)poll(NULL, 0, remaining > 20 ? 20 : (int)remaining);
    }
}

int kv_run_eips(char *const args[])
{
    /* A driver stuck in uninterruptible I/O can delay even SIGKILL. Don't
     * block the UI or stack more eips processes behind the same driver. */
    static pid_t pending;
    if (pending > 0) {
        pid_t result = waitpid(pending, NULL, WNOHANG);
        if (result == 0 || (result < 0 && errno != ECHILD))
            return -ETIMEDOUT;
        pending = 0;
    }

    int64_t start = monotonic_ms();
    if (start < 0)
        return -1;
    pid_t parent = getpid();
    pid_t child = fork();
    if (child == 0) {
        if (setpgid(0, 0) == -1 ||
            prctl(PR_SET_PDEATHSIG, (unsigned long)SIGKILL, 0UL, 0UL, 0UL) == -1 ||
            getppid() != parent)
            _exit(127);
        execvp("eips", args);
        _exit(127);
    }
    if (child < 0)
        return -1;

    int status;
    pid_t result = wait_eips(child, &status, start + EIPS_TIMEOUT_MS);
    if (result != 0)
        return result == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;

    if (kill(-child, SIGKILL) == -1)
        (void)kill(child, SIGKILL);
    if (wait_eips(child, NULL, monotonic_ms() + EIPS_REAP_MS) == 0)
        pending = child;
    fprintf(stderr, "kv-app: eips timed out after %d ms\n", EIPS_TIMEOUT_MS);
    return -ETIMEDOUT;
}

static bool run_tool(char *const argv[], char *buffer, size_t size)
{
    int output[2] = {-1, -1};
    int64_t now = monotonic_ms();
    if (now == -1 || (buffer && pipe2(output, O_CLOEXEC | O_NONBLOCK) == -1))
        return false;
    const int64_t deadline = now + LIPC_TIMEOUT_MS;
    pid_t child = fork();
    if (child == 0) {
        int quiet = open("/dev/null", O_WRONLY | O_CLOEXEC);
        int stdout_fd = buffer ? output[1] : quiet;
        if (quiet == -1 || dup2(stdout_fd, STDOUT_FILENO) == -1 ||
            dup2(quiet, STDERR_FILENO) == -1)
            _exit(127);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (output[1] != -1)
        close(output[1]);
    struct pollfd reader = {.fd = output[0], .events = POLLIN};
    size_t length = 0;
    int status = 0;
    bool reaped = child == -1;
    bool ok = false;
    while (child > 0) {
        if (reader.fd != -1) {
            char chunk[64];
            ssize_t count = read(reader.fd, chunk, sizeof(chunk));
            if (count > 0) {
                if ((size_t)count >= size - length)
                    break;
                memcpy(buffer + length, chunk, (size_t)count);
                length += (size_t)count;
            } else if (count == 0) {
                close(reader.fd);
                reader.fd = -1;
            } else if (errno != EAGAIN && errno != EINTR) {
                break;
            }
        }
        if (!reaped) {
            pid_t result = waitpid(child, &status, WNOHANG);
            if (result == child)
                reaped = true;
            else if (result == -1 && errno != EINTR)
                break;
        }
        if (reaped && reader.fd == -1) {
            ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            break;
        }
        now = monotonic_ms();
        if (now == -1 || now >= deadline)
            break;
        int remaining = (int)(deadline - now);
        int timeout = reader.fd == -1 && remaining > 10 ? 10 : remaining;
        if (poll(&reader, 1, timeout) == -1 && errno != EINTR)
            break;
    }
    if (reader.fd != -1)
        close(reader.fd);
    if (!reaped && child > 0) {
        (void)kill(child, SIGKILL);
        while (waitpid(child, NULL, 0) == -1 && errno == EINTR) {}
    }
    if (ok && buffer) {
        while (length && isspace((unsigned char)buffer[length - 1]))
            --length;
        buffer[length] = '\0';
    }
    return ok;
}

static bool lipc_get(const char *source, const char *property, char *buffer, size_t size)
{
    char *const args[] = {"lipc-get-prop", (char *)source, (char *)property, NULL};
    return run_tool(args, buffer, size);
}

static bool lipc_set(const char *source, const char *property, const char *value)
{
    char *const args[] = {"lipc-set-prop", (char *)source, (char *)property, (char *)value, NULL};
    return run_tool(args, NULL, 0);
}

static bool valid_setting(enum kv_setting setting, int value)
{
    if (setting == KV_SETTING_LIGHT)
        return value >= 0 && value <= KV_MAX_LIGHT;
    return setting == KV_SETTING_PRESSURE && value >= 0 && value <= KV_MAX_PRESSURE;
}

int kv_read_device_level(enum kv_setting setting)
{
    char value[32];
    const char *source = setting == KV_SETTING_LIGHT ? POWERD : DEVICED;
    const char *property = setting == KV_SETTING_LIGHT ? "flIntensity" :
                                                       "fsrkeypadPressure";
    if (!lipc_get(source, property, value, sizeof(value)))
        return -1;
    return parse_number(value, setting == KV_SETTING_LIGHT ? KV_MAX_LIGHT : KV_MAX_PRESSURE);
}

static bool write_lipc(enum kv_setting setting, int value)
{
    if (!valid_setting(setting, value))
        return false;
    char number[8];
    snprintf(number, sizeof(number), "%d", value);
    const char *source = setting == KV_SETTING_LIGHT ? POWERD : DEVICED;
    const char *property = setting == KV_SETTING_LIGHT ? "flIntensity" :
                                                       "fsrkeypadPressure";
    return lipc_set(source, property, number) && kv_read_device_level(setting) == value;
}

int kv_battery_level(void)
{
    int value = read_battery_file(WARIO_BATTERY "/battery_capacity");
    if (value == -1)
        value = read_battery_file(BATTERY_SUPPLY "/capacity");
    if (value != -1)
        return value;

    char text[32];
    if (lipc_get(POWERD, "battLevel", text, sizeof(text)))
        value = parse_number(text, 100);
    if (value != -1)
        return value;
    char *const args[] = {"gasgauge-info", "-s", NULL};
    if (run_tool(args, text, sizeof(text)) && text[0]) {
        size_t length = strlen(text);
        if (text[length - 1] == '%')
            text[length - 1] = '\0';
        return parse_number(text, 100);
    }
    return -1;
}

const char *kv_charge_state(void)
{
    static const char *const valid[] = {
        "Charging", "Discharging", "Full", "Not charging"
    };
    char value[64];
    if (read_trimmed(BATTERY_SUPPLY "/status", value, sizeof(value))) {
        for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); ++i)
            if (strcmp(value, valid[i]) == 0)
                return valid[i];
    }
    if (!lipc_get(POWERD, "isCharging", value, sizeof(value)))
        return NULL;
    if (strcmp(value, "1") == 0)
        return "Charging";
    if (value[0] == '0' && value[1] == '\0')
        return "Not charging";
    return NULL;
}

static void read_battery_temperature(char *buffer, size_t size)
{
    char text[32];
    if (!read_trimmed(WARIO_BATTERY "/battery_temperature", text, sizeof(text)))
        return;
    char *end;
    errno = 0;
    long fahrenheit = strtol(text, &end, 10);
    if (errno || end == text || *end)
        return;
    snprintf(buffer, size, "%.1f C", (fahrenheit - 32.0) * 5.0 / 9.0);
}

void kv_read_wifi(char *buffer, size_t size)
{
    char value[32];
    *buffer = '\0';
    if (!lipc_get("com.lab126.wifid", "cmState", value, sizeof(value)))
        return;
    if (strcmp(value, "CONNECTED") == 0)
        snprintf(buffer, size, "Connected");
    else if (strcmp(value, "CONNECTING") == 0)
        snprintf(buffer, size, "Connecting");
    else if (strcmp(value, "DISCONNECTED") == 0 || strcmp(value, "OFF") == 0 ||
             strcmp(value, "DISABLED") == 0 || strcmp(value, "NOT_CONNECTED") == 0)
        snprintf(buffer, size, "Not connected");
    else if (lipc_get("com.lab126.wifid", "enable", value, sizeof(value)) && !strcmp(value, "0"))
        snprintf(buffer, size, "Not connected");
}

static void read_firmware(char *buffer, size_t size)
{
    char text[512];
    if (!read_trimmed(FIRMWARE, text, sizeof(text)))
        return;
    regex_t expression;
    if (regcomp(&expression, "[0-9]+(\\.[0-9]+)+", REG_EXTENDED) != 0)
        return;
    regmatch_t match;
    if (regexec(&expression, text, 1, &match, 0) == 0) {
        size_t length = (size_t)(match.rm_eo - match.rm_so);
        if (length < size)
            snprintf(buffer, size, "%.*s", (int)length, text + match.rm_so);
    }
    regfree(&expression);
}

static void read_storage(char *buffer, size_t size)
{
    struct statvfs storage;
    if (statvfs(STORAGE_PATH, &storage) == -1 || storage.f_frsize == 0)
        return;
    uint64_t available = (uint64_t)storage.f_bavail * storage.f_frsize;
    if (available >= 1024ULL * 1024 * 1024)
        snprintf(buffer, size, "%.1f GB free", (double)available / (1024 * 1024 * 1024));
    else
        snprintf(buffer, size, "%.0f MB free", (double)available / (1024 * 1024));
}

void kv_read_device_info(struct kv_device_info *info)
{
    memset(info, 0, sizeof(*info));
    int battery = kv_battery_level();
    if (battery >= 0)
        snprintf(info->battery, sizeof(info->battery), "%d", battery);
    const char *charge = kv_charge_state();
    if (charge)
        snprintf(info->charging, sizeof(info->charging), "%s", charge);
    read_battery_temperature(info->battery_temperature, sizeof(info->battery_temperature));
    double load[3];
    if (getloadavg(load, 3) == 3)
        snprintf(info->load_average, sizeof(info->load_average), "%.2f/%.2f/%.2f", load[0], load[1], load[2]);
    kv_read_wifi(info->wifi, sizeof(info->wifi));
    read_firmware(info->firmware, sizeof(info->firmware));
    read_storage(info->storage, sizeof(info->storage));
}

static bool restore_setting(enum kv_setting setting, int value)
{
    return value < 0 || kv_read_device_level(setting) == value || write_lipc(setting, value);
}

bool kv_enable_device(const struct kv_settings *settings)
{
    bool enabled = lipc_set(DEVICED, "fsrkeypadEnable", "1");
    bool light_restored = restore_setting(KV_SETTING_LIGHT, settings->light);
    bool pressure_restored = restore_setting(KV_SETTING_PRESSURE, settings->pressure);
    return enabled && light_restored && pressure_restored;
}

bool kv_set_device_level(enum kv_setting setting, int value, struct kv_settings *settings,
                         int *current_level)
{
    if (!valid_setting(setting, value))
        return false;
    /* The settings page read the level on entry, so only an unknown level needs another read. */
    int previous = valid_setting(setting, *current_level) ? *current_level :
                                                            kv_read_device_level(setting);
    *current_level = previous;
    if (previous == -1)
        return false;
    struct kv_settings updated = *settings;
    int *stored = setting == KV_SETTING_LIGHT ? &updated.light : &updated.pressure;
    bool changed = *stored != value;
    *stored = value;
    if ((previous == value || write_lipc(setting, value)) &&
        (!changed || kv_save_settings(&updated))) {
        *settings = updated;
        *current_level = value;
        return true;
    }
    if (previous != value && !write_lipc(setting, previous)) {
        fprintf(stderr, "kv-app: could not restore previous device setting\n");
        *current_level = kv_read_device_level(setting);
    }
    return false;
}
