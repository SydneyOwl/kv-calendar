#define _GNU_SOURCE

#include "device.h"
#include "auth.h"
#include "services.h"
#include "terminal.h"
#include "ui.h"

#ifdef KV_DESKTOP
#include "desktop.h"
#endif

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CALENDAR_PATH "calendar.png"
#define LAST_SYNC_PATH "calendar.last-sync"
#define FETCH_TIMEOUT_MS 30000
#define FETCH_WORKER_ARG "--sync-worker"
#define WEATHER_WORKER_ARG "--weather-worker"
#ifndef WEATHER_LOG_PATH
#define WEATHER_LOG_PATH "/tmp/kindle-weather.log"
#endif
#define SESSION_TIMEOUT_MS 120000
#ifdef KV_DESKTOP
#define LOCK_PATH "/tmp/kv-app-desktop.lock"
#else
#define LOCK_PATH "/tmp/kv-app.lock"
#endif
#ifdef KV_OTA
#define CHECK_OTA_WORKER_ARG "--check-ota-worker"
#define DOWNLOAD_OTA_WORKER_ARG "--download-ota-worker"
#define TRIAL_WORKER_ARG "--trial-worker"
#define OTA_CANDIDATE ".kv-app.candidate"
#define OTA_BACKUP "kv-app.previous"
#define OTA_PENDING ".kv-app.pending"
#define OTA_CRASH_LIMIT 3
#ifdef KV_DESKTOP
#define OTA_LATEST ".ota.desktop.latest"
#else
#define OTA_LATEST ".ota.latest"
#endif
#define RESUME_LOCK_ENV "KV_APP_RESUME_LOCK"
#define ROLLBACK_ENV "KV_APP_ROLLBACK"
#endif
#define TOUCH_SLOTS 32
#define CLEAN_FRAME_MS 1000
#define ALERT_FRAME_MS 500
#define ALERT_FRAMES 5
#define DRAW_RETRY_MS 5000
#define DRAW_MAX_FAILURES 10
#define SYNC_BACKOFF_MAX_MS (30 * 60 * 1000LL)
#define SUPERVISED_ENV "KV_APP_SUPERVISED"
#define EXIT_ALREADY_RUNNING 3
#define WATCHDOG_MIN_DELAY 5
#define WATCHDOG_MAX_DELAY 300
#define WATCHDOG_STABLE_MS (10 * 60 * 1000LL)
#define QUEUE_PATH "calendar.queue.png"
#define QUEUE_EXPIRES_PATH "calendar.queue.expires"

struct view_state {
    char ids[KV_MAX_VIEWS][KV_VIEW_ID_SIZE];
    size_t count;
    char selected[KV_VIEW_ID_SIZE];
};

/* Worker exit codes shared with kv_download_calendar in download.zig. */
enum fetch_result { FETCH_OK = 0, FETCH_FAILED = 1, FETCH_FELL_BACK = 2, FETCH_AUTH = 3 };

/* Match the kernel's 32-bit evdev ABI independently of libc's time_t. */
#if defined(__arm__)
struct event {
    int32_t seconds, microseconds;
    uint16_t type, code;
    int32_t value;
};
_Static_assert(sizeof(struct event) == 16, "Expected the ARM evdev event layout");
typedef struct event InputEvent;
#else
typedef struct input_event InputEvent;
#endif

struct options {
    const char *directory;
    const char *keys;
    const char *touch;
    int interval;
    int rotation;
    bool flip_x, flip_y;
    bool trace_touch;
    bool no_watchdog;
};

struct touch_slot {
    int x, y;
    bool active, has_x, has_y;
};

struct touch_state {
    const struct options *options;
    struct input_absinfo x_range, y_range;
    struct touch_slot slots[TOUCH_SLOTS];
    int slot;
    bool dropping;
    bool down, canceled;
    int start_x, start_y;
};

#ifndef KV_DESKTOP
enum { PAGEPRESS_LOCK_COUNT = 5, PAGEPRESS_GAP_MS = 600 };

struct pagepress_state {
    int directions[PAGEPRESS_LOCK_COUNT - 1];
    int count;
    int64_t last_press_us, deadline;
    bool dropping;
};

static void clear_pagepress_sequence(struct pagepress_state *press)
{
    press->count = 0;
    press->deadline = 0;
}
#endif

struct app {
    struct kv_view view;
    struct kv_tools tools;
    unsigned tool_updates;
    unsigned partial_updates;
    struct view_state views;
    struct kv_calendar_links calendar_links;
    char calendar_cache_path[64];
    struct stat displayed_image;
    bool displayed_queue, displayed_available;
    char displayed_image_path[64];
    int64_t queue_expires;
    bool fetch_pending;
    struct kv_device_info device;
    struct kv_settings settings;
    struct kv_weather weather;
    struct stat weather_config, weather_data;
    struct kv_auth auth;
    struct kv_terminal terminal;
    enum kv_action pending;
    bool closing_input;
    int64_t idle_deadline, terminal_redraw;
    int64_t next_minute;
    char last_sync[32];
    const char *sync_message;
    struct stat calendar;
    bool has_calendar, dirty;
    pid_t fetcher;
    int weather_progress; /* Read end of the weather worker's status pipe, or -1. */
    int64_t weather_started;
    int64_t next_fetch;
    unsigned sync_failures;
    int64_t draw_retry;
    int draw_failures;
    int64_t next_full_refresh;
    bool ghosted; /* Something was drawn since the last full GC16 refresh. */
    int64_t fetch_deadline;
    int64_t clean_deadline;
    struct kv_clean_frames clean_frames;
    bool clean_black;
    int clean_frames_left; /* 0 cleans until a key press; otherwise a countdown alert. */
    enum kv_page clean_return_page;
#ifndef KV_DESKTOP
    pid_t power_worker;
    struct pagepress_state pagepress;
#endif
#ifdef KV_OTA
    char ota_version[40];
    pid_t ota_worker;
    int64_t ota_deadline;
    int64_t confirm_update;
    unsigned int trial_build;
    enum { OTA_CHECK, OTA_DOWNLOAD, OTA_TRIAL } ota_stage;
    int argc;
    char **argv;
#endif
};

static int wake_write = -1;
static int display_lock_fd = -1;
static volatile sig_atomic_t interrupted;

extern int kv_download_calendar(const char *view, const char *battery, const char *charge);
extern size_t kv_load_views(char (*ids)[KV_VIEW_ID_SIZE], size_t capacity);
extern const char *kv_app_version(void);
#ifdef KV_OTA
extern int kv_check_ota(unsigned int current_build);
extern int kv_download_ota(unsigned int current_build);
extern unsigned int kv_app_build(void);
extern const unsigned char *kv_ota_public_key(void);
#endif

static bool ota_running(const struct app *app)
{
#ifdef KV_OTA
    return app->ota_worker > 0;
#else
    (void)app;
    return false;
#endif
}

static bool trial_active(const struct app *app)
{
#ifdef KV_OTA
    return ota_running(app) && app->ota_stage == OTA_TRIAL;
#else
    (void)app;
    return false;
#endif
}

static int run_fetch_worker(const char *view_id)
{
    char battery[4] = "";
    int level = kv_battery_level();
    if (level >= 0 && level <= 100)
        snprintf(battery, sizeof(battery), "%d", level);
    const char *charge = kv_charge_state();
    return kv_download_calendar(view_id, battery, charge ? charge : "");
}

#ifdef KV_OTA
static int run_ota_worker(const char *worker_argument)
{
    if (strcmp(worker_argument, CHECK_OTA_WORKER_ARG) == 0)
        return kv_check_ota(kv_app_build());
    return kv_download_ota(kv_app_build());
}
#endif

static void wake_up(int sig)
{
    int saved_errno = errno;
    unsigned char byte = 0;
    if (sig != SIGCHLD)
        interrupted = 1;
    if (wake_write != -1)
        (void)write(wake_write, &byte, sizeof(byte));
    errno = saved_errno;
}

static int install_signals(int wake_pipe[2])
{
    if (pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) == -1)
        return -1;
    wake_write = wake_pipe[1];
    struct sigaction action = { .sa_handler = wake_up, .sa_flags = SA_NOCLDSTOP };
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGCHLD, &action, NULL) == -1 ||
        sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1 ||
        sigaction(SIGHUP, &action, NULL) == -1)
        return -1;
    return 0;
}

static int64_t now_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_BOOTTIME, &time) == -1 &&
        clock_gettime(CLOCK_MONOTONIC, &time) == -1)
        return 0;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

struct weather_request {
    int64_t started;
    int http;
    char endpoint[32];
};

/* The worker only supplies fixed endpoint names and Zig error names. Never
 * include the request URL, headers, or response body in the log. */
static void log_weather(const struct weather_request *request, const char *error)
{
    char stamp[40], status[12] = "-", line[256];
    time_t now = time(NULL);
    struct tm local;
    if (!localtime_r(&now, &local) || !strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%S%z", &local))
        return;
    if (request->http)
        snprintf(status, sizeof(status), "%d", request->http);
    int n = snprintf(line, sizeof(line), "%s endpoint=%s elapsed_ms=%lld http=%s error=%s\n",
                     stamp, request->endpoint, (long long)(now_ms() - request->started),
                     status, error ? error : "-");
    if (n <= 0 || (size_t)n >= sizeof(line))
        return;

    int flags = O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    int fd = open(WEATHER_LOG_PATH, flags, 0600);
    if (fd < 0)
        return;
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid()) {
        close(fd);
        return;
    }
    if (st.st_size + n > 64 * 1024) {
        close(fd);
        if (rename(WEATHER_LOG_PATH, WEATHER_LOG_PATH ".1") < 0)
            return;
        fd = open(WEATHER_LOG_PATH, flags | O_EXCL, 0600);
        if (fd < 0)
            return;
    }
    (void)write(fd, line, (size_t)n);
    close(fd);
}

/* Only the single-threaded weather worker sets these. At most three small
 * snapshots per endpoint fit in the pipe without needing a UI poll handler. */
static int progress_fd = -1;
static struct weather_request active_request;

static void send_weather_progress(void)
{
    if (progress_fd >= 0)
        (void)write(progress_fd, &active_request, sizeof(active_request));
}

void kv_weather_log_start(const char *endpoint)
{
    active_request = (struct weather_request){.started = now_ms()};
    snprintf(active_request.endpoint, sizeof(active_request.endpoint), "%s", endpoint);
    send_weather_progress();
}

void kv_weather_log_status(int http)
{
    active_request.http = http;
    send_weather_progress();
}

void kv_weather_log_end(const char *error)
{
    log_weather(&active_request, error);
    active_request = (struct weather_request){0};
    send_weather_progress();
}

/* SIGKILL bypasses worker cleanup. Recover the in-flight endpoint and any
 * HTTP response code received before the body stalled. */
static void close_weather_progress(struct app *app, const char *error)
{
    int fd = app->weather_progress;
    if (error) {
        struct weather_request last = {0}, next;
        while (fd >= 0 && read(fd, &next, sizeof(next)) == sizeof(next))
            last = next;
        if (last.endpoint[0])
            log_weather(&last, error);
        else if (!app->fetch_deadline)
            log_weather(&(struct weather_request){app->weather_started, 0, "worker"}, error);
    }
    if (fd >= 0)
        close(fd);
    app->weather_progress = -1;
}

static int64_t queue_deadline(int64_t expires)
{
    time_t now = time(NULL);
    if (expires <= 0 || expires > 253402300799LL || now < 0 || (int64_t)now >= expires)
        return 0;
    int64_t remaining = (expires - (int64_t)now) * 1000;
    if (remaining <= 0)
        return now_ms();
    return now_ms() + remaining;
}

static int64_t read_queue_expiry(void)
{
    int fd = open(QUEUE_EXPIRES_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd == -1)
        return 0;
    char buffer[32];
    ssize_t size;
    do {
        size = read(fd, buffer, sizeof(buffer) - 1);
    } while (size == -1 && errno == EINTR);
    close(fd);
    if (size <= 0)
        return 0;
    buffer[size] = '\0';
    char *end;
    errno = 0;
    long long seconds = strtoll(buffer, &end, 10);
    if (errno == ERANGE || end == buffer || seconds <= 0 ||
        (long long)(time_t)seconds != seconds)
        return 0;
    return queue_deadline((int64_t)seconds);
}

static void load_views(struct view_state *views)
{
    size_t count = kv_load_views(views->ids, KV_MAX_VIEWS);
    if (count == 0) {
        memcpy(views->ids[0], "calendar", sizeof("calendar"));
        count = 1;
    }
    views->count = count;
}

static int parse_number(const char *text, int minimum, int maximum)
{
    if (!text || *text < '0' || *text > '9')
        return -1;
    char *end;
    long number = strtol(text, &end, 10);
    if (*end || number < minimum || number > maximum)
        return -1;
    return (int)number;
}

static void usage(FILE *stream)
{
#ifdef KV_DESKTOP
    fprintf(stream, "Usage: kv-app-desktop [--interval SECONDS] [--trace-touch] DIRECTORY\n"
                    "Use the mouse or touch to tap. Left/Right or Page Up/Page Down turns pages.\n");
#else
    fprintf(stream, "Usage: kv-app [--keys EVENT] [--touch EVENT] [--interval SECONDS]\n"
                    "              [--touch-rotate 0|90|180|270] [--touch-flip-x]\n"
                    "              [--touch-flip-y] [--trace-touch] [--no-watchdog] DIRECTORY\n"
                    "Internal arguments: --sync-worker, --weather-worker"
#ifdef KV_OTA
                    ", --check-ota-worker, --download-ota-worker, --trial-worker"
#endif
                    "\n");
#endif
}

static bool parse_options(int argc, char **argv, struct options *options)
{
    options->interval = KV_DEFAULT_INTERVAL;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
#ifdef KV_DESKTOP
        if (arg[0] == '-' && strcmp(arg, "--interval") != 0 && strcmp(arg, "--trace-touch") != 0)
            return false;
#endif
        if (strcmp(arg, "--touch-flip-x") == 0) {
            options->flip_x = true;
        } else if (strcmp(arg, "--touch-flip-y") == 0) {
            options->flip_y = true;
        } else if (strcmp(arg, "--trace-touch") == 0) {
            options->trace_touch = true;
        } else if (strcmp(arg, "--no-watchdog") == 0) {
            options->no_watchdog = true;
        } else if (arg[0] != '-') {
            if (options->directory)
                return false;
            options->directory = arg;
        } else {
            if (++i == argc)
                return false;
            if (strcmp(arg, "--keys") == 0) {
                options->keys = argv[i];
            } else if (strcmp(arg, "--touch") == 0) {
                options->touch = argv[i];
            } else if (strcmp(arg, "--interval") == 0) {
                options->interval = parse_number(argv[i], KV_MIN_INTERVAL, KV_MAX_INTERVAL);
                if (options->interval == -1)
                    return false;
            } else if (strcmp(arg, "--touch-rotate") == 0) {
                options->rotation = parse_number(argv[i], 0, 270);
                if (options->rotation < 0 || options->rotation % 90 != 0)
                    return false;
            } else {
                return false;
            }
        }
    }
    /* chdir into the app directory must not change the meaning of input paths. */
    return options->directory && (!options->keys || options->keys[0] == '/') &&
           (!options->touch || options->touch[0] == '/');
}

#ifndef KV_DESKTOP
static int open_input(const char *override, const char *device_name)
{
    const int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC;
    if (override) {
        int fd = open(override, flags);
        if (fd == -1)
            fprintf(stderr, "kv-app: could not open %s: %s\n", device_name, strerror(errno));
        return fd;
    }

    DIR *devices = opendir("/dev/input");
    if (!devices) {
        perror("kv-app: /dev/input");
        return -1;
    }
    int match = -1;
    struct dirent *entry;
    while ((entry = readdir(devices))) {
        if (strncmp(entry->d_name, "event", 5) != 0 ||
            strspn(entry->d_name + 5, "0123456789") != strlen(entry->d_name + 5) ||
            entry->d_name[5] == '\0')
            continue;
        char path[sizeof("/dev/input/") + sizeof(entry->d_name)];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
        int fd = open(path, flags);
        if (fd == -1)
            continue;
        char name[128] = {0};
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 &&
            strcmp(name, device_name) == 0) {
            match = fd;
            break;
        }
        close(fd);
    }
    closedir(devices);
    if (match == -1)
        fprintf(stderr, "kv-app: input unavailable: %s\n", device_name);
    return match;
}

static bool touch_init(struct touch_state *touch, int fd)
{
    struct input_absinfo slots;
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &touch->x_range) == -1 ||
        ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &touch->y_range) == -1 ||
        ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &slots) == -1 ||
        touch->x_range.maximum <= touch->x_range.minimum ||
        touch->y_range.maximum <= touch->y_range.minimum ||
        slots.minimum != 0 || slots.maximum < 0 || slots.maximum >= TOUCH_SLOTS) {
        fprintf(stderr, "kv-app: unsupported touchscreen input axes or slot count\n");
        return false;
    }
    touch->slot = slots.value >= slots.minimum && slots.value <= slots.maximum ? slots.value : 0;
    return true;
}

static int scale_axis(int value, struct input_absinfo range, int extent)
{
    int64_t offset = (int64_t)value - range.minimum;
    int64_t span = (int64_t)range.maximum - range.minimum;
    return (int)(offset * (extent - 1) / span);
}

static void touch_position(const struct touch_state *touch, const struct touch_slot *contact,
                           int *x, int *y)
{
    int raw_x = contact->x;
    int raw_y = contact->y;
    switch (touch->options->rotation) {
    case 90:
        *x = KV_WIDTH - 1 - scale_axis(raw_y, touch->y_range, KV_WIDTH);
        *y = scale_axis(raw_x, touch->x_range, KV_HEIGHT);
        break;
    case 180:
        *x = KV_WIDTH - 1 - scale_axis(raw_x, touch->x_range, KV_WIDTH);
        *y = KV_HEIGHT - 1 - scale_axis(raw_y, touch->y_range, KV_HEIGHT);
        break;
    case 270:
        *x = scale_axis(raw_y, touch->y_range, KV_WIDTH);
        *y = KV_HEIGHT - 1 - scale_axis(raw_x, touch->x_range, KV_HEIGHT);
        break;
    default:
        *x = scale_axis(raw_x, touch->x_range, KV_WIDTH);
        *y = scale_axis(raw_y, touch->y_range, KV_HEIGHT);
        break;
    }
    if (touch->options->flip_x)
        *x = KV_WIDTH - 1 - *x;
    if (touch->options->flip_y)
        *y = KV_HEIGHT - 1 - *y;
}

static bool finish_touch_frame(struct touch_state *touch)
{
    const struct touch_slot *contact = NULL;
    for (int i = 0; i < TOUCH_SLOTS; ++i) {
        if (touch->slots[i].active) {
            if (contact) {
                touch->canceled = true;
                return false;
            }
            contact = &touch->slots[i];
        }
    }
    if (!contact) {
        bool tapped = touch->down && !touch->canceled;
        touch->down = false;
        touch->canceled = false;
        return tapped;
    }
    if (!contact->has_x || !contact->has_y)
        return false;
    if (contact->x < touch->x_range.minimum || contact->x > touch->x_range.maximum ||
        contact->y < touch->y_range.minimum || contact->y > touch->y_range.maximum) {
        touch->canceled = true;
        return false;
    }

    int x, y;
    touch_position(touch, contact, &x, &y);
    if (!touch->down) {
        touch->down = true;
        touch->start_x = x;
        touch->start_y = y;
    } else if (abs(x - touch->start_x) > KV_TAP_SLOP || abs(y - touch->start_y) > KV_TAP_SLOP) {
        touch->canceled = true;
    }
    return false;
}

static bool touch_event(struct touch_state *touch, const InputEvent *event)
{
    if (event->type == EV_SYN) {
        if (event->code == SYN_DROPPED) {
            touch->dropping = true;
            touch->down = false;
            memset(touch->slots, 0, sizeof(touch->slots));
        } else if (event->code == SYN_REPORT && touch->dropping) {
            touch->dropping = false;
        } else if (event->code == SYN_REPORT) {
            return finish_touch_frame(touch);
        }
    } else if (event->type == EV_ABS && !touch->dropping) {
        if (event->code == ABS_MT_SLOT) {
            touch->slot = event->value;
        } else if (touch->slot >= 0 && touch->slot < TOUCH_SLOTS) {
            struct touch_slot *slot = &touch->slots[touch->slot];
            switch (event->code) {
            case ABS_MT_TRACKING_ID:
                /* Coordinates can be suppressed by evdev when unchanged between contacts. */
                slot->active = event->value >= 0;
                break;
            case ABS_MT_POSITION_X:
                slot->x = event->value;
                slot->has_x = true;
                break;
            case ABS_MT_POSITION_Y:
                slot->y = event->value;
                slot->has_y = true;
                break;
            }
        }
    }
    return false;
}
#endif

static bool refresh_info(struct app *app)
{
    kv_read_device_info(&app->device);
    return *app->device.battery || *app->device.charging || *app->device.wifi ||
           *app->device.firmware || *app->device.storage || *app->device.battery_temperature ||
           *app->device.load_average;
}

static void cleanup_fetch(pid_t child)
{
    /* The downloader uses per-process scratch files in the cache directory. */
    char path[48];
    snprintf(path, sizeof(path), ".calendar.%ld.download", (long)child);
    (void)unlink(path);
    snprintf(path, sizeof(path), ".calendar.%ld.sync", (long)child);
    (void)unlink(path);
    snprintf(path, sizeof(path), ".calendar.%ld.views", (long)child);
    (void)unlink(path);
    snprintf(path, sizeof(path), ".calendar.%ld.queue.expires", (long)child);
    (void)unlink(path);
}

static bool update_calendar(struct app *app)
{
    struct stat image;
    bool available = stat(CALENDAR_PATH, &image) == 0 && S_ISREG(image.st_mode) &&
                     image.st_size > 0;
    bool changed = available != app->has_calendar ||
                   (available && (image.st_ino != app->calendar.st_ino ||
                                  image.st_size != app->calendar.st_size ||
                                  image.st_mtim.tv_sec != app->calendar.st_mtim.tv_sec ||
                                  image.st_mtim.tv_nsec != app->calendar.st_mtim.tv_nsec));
    app->has_calendar = available;
    if (available)
        app->calendar = image;
    return changed;
}

static bool read_sync_timestamp(time_t *timestamp)
{
    int fd = open(LAST_SYNC_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd == -1)
        return false;
    struct stat marker;
    if (fstat(fd, &marker) == -1 || !S_ISREG(marker.st_mode)) {
        close(fd);
        return false;
    }
    char buffer[32];
    ssize_t size;
    do {
        size = read(fd, buffer, sizeof(buffer) - 1);
    } while (size == -1 && errno == EINTR);
    close(fd);
    if (size <= 0 || (size_t)size == sizeof(buffer) - 1)
        return false;
    buffer[size] = '\0';
    char *end;
    errno = 0;
    long long seconds = strtoll(buffer, &end, 10);
    if (errno == ERANGE || end == buffer || seconds <= 0 ||
        end != buffer + size - 1 || *end != '\n' || (long long)(time_t)seconds != seconds)
        return false;
    *timestamp = (time_t)seconds;
    return true;
}

static void read_last_sync(struct app *app)
{
    time_t timestamp;
    if (!read_sync_timestamp(&timestamp)) {
        *app->last_sync = '\0';
        return;
    }
    struct tm local;
    if (!localtime_r(&timestamp, &local) ||
        !strftime(app->last_sync, sizeof(app->last_sync), "%m-%d %H:%M:%S", &local))
        *app->last_sync = '\0';
}

static bool remote_error(const struct kv_view *view)
{
    return view->calendar_offline || view->server_unavailable || view->auth_failed;
}

static void complete_fetch(struct app *app, bool ok, bool auth_failed, const char *message)
{
    bool had_error = remote_error(&app->view);
    char previous_sync[sizeof(app->last_sync)];
    memcpy(previous_sync, app->last_sync, sizeof(previous_sync));
    if (!ok)
        kv_read_wifi(app->device.wifi, sizeof(app->device.wifi));
    app->view.auth_failed = auth_failed;
    app->view.calendar_offline = !ok && !auth_failed && !strcmp(app->device.wifi, "Not connected");
    app->view.server_unavailable = !ok && !auth_failed && !app->view.calendar_offline;
    if (!ok)
        app->calendar_links.count = 0;
    app->view.syncing = false;
    app->sync_message = message;

    bool calendar_changed = false;
    if (ok) {
        calendar_changed = update_calendar(app);
        read_last_sync(app);
    }
    if (app->view.page == KV_DEVICE && !app->view.auth) {
        const struct kv_device_info previous = app->device;
        (void)refresh_info(app);
        app->view.message = message;
        if (strcmp(previous_sync, app->last_sync) != 0 ||
            memcmp(&previous, &app->device, sizeof(previous)) != 0) {
            app->dirty = true;
        } else {
            app->partial_updates |= KV_UPDATE_DEVICE_SYNC;
        }
    } else if (app->view.page == KV_SETTINGS && !app->view.auth && app->view.tab == KV_TAB_CALENDAR) {
        app->dirty = true;
    } else if (app->view.page == KV_CALENDAR &&
               (had_error || !ok || calendar_changed || !app->view.calendar_path)) {
        app->view.message = message;
        app->dirty = true;
    }
}

static void update_chart_loading(struct app *app)
{
    /* Keep a usable chart on screen during a background refresh. */
    bool loading = app->view.calendar_detail && !app->view.calendar_path &&
                   !app->displayed_queue && !remote_error(&app->view) &&
                   (app->fetcher > 0 || app->fetch_pending || app->next_fetch == 0);
    if (app->view.page == KV_CALENDAR && app->view.chart_loading != loading)
        app->dirty = true;
    app->view.chart_loading = loading;
}

static void refresh_calendar_display(struct app *app)
{
    if (!app->settings.remote || !app->view.remote_ready)
        return;
    bool detail = strcmp(app->views.selected, "calendar") != 0;
    bool layout_changed = detail != app->view.calendar_detail;
    app->view.calendar_detail = detail;
    struct stat image;
    bool image_available = false;
    if (detail)
        snprintf(app->calendar_cache_path, sizeof(app->calendar_cache_path),
                 "calendar.%s.png", app->views.selected);
    const char *cache_path = detail ? app->calendar_cache_path : CALENDAR_PATH;
    if (app->queue_expires > 0 && now_ms() >= app->queue_expires)
        app->queue_expires = 0;
    struct stat queue;
    bool queued = app->queue_expires > 0 && stat(QUEUE_PATH, &queue) == 0 &&
                  S_ISREG(queue.st_mode) && queue.st_size > 0;
    if (!queued)
        image_available = stat(cache_path, &image) == 0 && S_ISREG(image.st_mode) &&
                          image.st_size > 0;
    bool available = queued || image_available;
    if (queued) {
        cache_path = QUEUE_PATH;
        image = queue;
    }
    if (strcmp(cache_path, CALENDAR_PATH) == 0) {
        app->has_calendar = available;
        if (available)
            app->calendar = image;
    }
    bool same_path = app->displayed_available == available &&
                     ((available && app->displayed_queue == queued &&
                       strcmp(app->displayed_image_path, cache_path) == 0) ||
                      !available);
    bool same_image = same_path && available &&
                      app->displayed_image.st_ino == image.st_ino &&
                      app->displayed_image.st_size == image.st_size &&
                      app->displayed_image.st_mtim.tv_sec == image.st_mtim.tv_sec &&
                      app->displayed_image.st_mtim.tv_nsec == image.st_mtim.tv_nsec;
    bool changed = !same_path || (available && !same_image);
    app->displayed_available = available;
    app->displayed_queue = queued;
    if (available)
        app->displayed_image = image;
    snprintf(app->displayed_image_path, sizeof(app->displayed_image_path),
             "%s", available ? cache_path : "");
    app->view.calendar_path = available && !remote_error(&app->view) ? cache_path : NULL;
    if (app->view.page == KV_CALENDAR)
        app->dirty |= changed || layout_changed;
    update_chart_loading(app);
}

/* Each failed sync doubles the automatic interval, up to the longer of 30 minutes or the interval. */
static int64_t sync_delay_ms(const struct app *app)
{
    int64_t delay = 1000LL * app->settings.interval_seconds;
    int64_t limit = delay > SYNC_BACKOFF_MAX_MS ? delay : SYNC_BACKOFF_MAX_MS;
    for (unsigned i = 0; i < app->sync_failures && delay < limit; ++i)
        delay *= 2;
    return delay < limit ? delay : limit;
}

static bool can_fetch(const struct app *app)
{
    return app->settings.remote ? app->view.remote_ready :
           app->settings.weather && app->view.weather_ready;
}

static void cancel_fetch(struct app *app)
{
    if (app->fetcher > 0) {
        (void)kill(-app->fetcher, SIGKILL);
        while (waitpid(app->fetcher, NULL, 0) == -1 && errno == EINTR) {}
        if (!app->settings.remote)
            close_weather_progress(app, "Cancelled");
        cleanup_fetch(app->fetcher);
        app->fetcher = 0;
    }
    app->view.syncing = false;
    app->fetch_pending = false;
    app->fetch_deadline = 0;
    app->next_fetch = 0;
}

static bool same_file_version(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static void load_weather(struct app *app, bool force)
{
    struct stat config, data;
    if (app->settings.weather && app->view.weather_ready &&
        stat("calendar.conf", &config) == 0 && S_ISREG(config.st_mode) &&
        stat("weather.dat", &data) == 0 && S_ISREG(data.st_mode)) {
        if (force || !same_file_version(&config, &app->weather_config) ||
            !same_file_version(&data, &app->weather_data))
            kv_weather_clear();
        app->weather_config = config;
        app->weather_data = data;
        (void)kv_weather_read(&app->weather);
    } else {
        kv_weather_clear();
        app->weather = (struct kv_weather){0};
    }
    if (!app->weather.updated_at)
        app->view.sources_open = false;
}

static bool weather_usage_visible(const struct app *app)
{
    return app->view.page == KV_SETTINGS && app->view.tab == KV_TAB_CALENDAR &&
           !app->settings.remote && !app->view.auth;
}

static void load_weather_usage(struct app *app)
{
    struct kv_view *v = &app->view;
    uint32_t month = kv_weather_month(), attempts = 0;
    bool available = kv_weather_usage_read(month, &attempts);
    uint32_t limit = (uint32_t)app->settings.weather_monthly_limit;
    bool capped = available && limit > 0 && attempts >= limit;
    bool status_changed = available != v->weather_usage_available || capped != v->weather_limit_reached;

    if ((v->weather_limit_reached && !capped) || (!v->weather_usage_available && available))
        app->next_fetch = 0;
    if (weather_usage_visible(app) &&
        (status_changed || month != v->weather_usage_month || attempts != v->weather_attempts))
        app->dirty = true;
    if (status_changed && v->page == KV_CALENDAR && app->settings.weather && v->weather_ready)
        app->partial_updates |= KV_UPDATE_LOCAL;

    v->weather_usage_month = month;
    v->weather_attempts = attempts;
    v->weather_usage_available = available;
    v->weather_limit_reached = capped;
}

/* Only call with the previous worker stopped. Clear both on-screen and
 * interactive state before allowing a different source to provide data. */
static void activate_source(struct app *app, unsigned flags)
{
    app->view.remote_ready = flags & KV_REMOTE_READY;
    app->view.weather_ready = flags & KV_WEATHER_READY;
#ifdef KV_OTA
    app->view.ota_enabled = flags & KV_OTA_ENABLED;
    app->view.ota_ready = flags & KV_OTA_READY;
#endif
    app->queue_expires = 0;
    app->view.calendar_path = NULL;
    app->view.calendar_detail = app->view.chart_loading = false;
    app->view.server_unavailable = app->view.auth_failed = app->view.calendar_offline = false;
    app->view.weather_error = 0;
    app->view.sources_open = false;
    app->calendar_links.count = 0;
    app->displayed_available = app->displayed_queue = app->has_calendar = false;
    app->views = (struct view_state){.selected = "calendar"};
    app->sync_failures = 0;
    app->next_fetch = app->next_minute = 0;
    app->sync_message = NULL;
    app->last_sync[0] = '\0';
    app->dirty = true;
    if (!app->settings.remote) {
        load_weather(app, true);
        load_weather_usage(app);
    } else {
        kv_weather_clear();
        if (!app->view.remote_ready)
            return;
        app->view.remote_ready = kv_prepare_cache();
        if (app->view.remote_ready) {
            load_views(&app->views);
            app->queue_expires = read_queue_expiry();
            refresh_calendar_display(app);
            read_last_sync(app);
        }
    }
}

static void finish_weather(struct app *app, int result)
{
    bool usage_error_changed = (app->view.weather_error == KV_WEATHER_USAGE_ERROR) !=
                               (result == KV_WEATHER_USAGE_ERROR);
    app->view.weather_error = result;
    load_weather(app, true);
    if (app->next_fetch)
        app->next_fetch = now_ms() + app->settings.weather_minutes * 60000LL;
    load_weather_usage(app);
    if (app->view.page == KV_CALENDAR)
        app->partial_updates |= KV_UPDATE_LOCAL;
    else if ((app->view.page == KV_DEVICE && !app->view.auth) ||
             (usage_error_changed && weather_usage_visible(app)))
        app->dirty = true;
}

static void start_fetch(struct app *app)
{
    if (!can_fetch(app) || app->fetcher > 0 || ota_running(app))
        return;
    if (app->settings.remote && !kv_cache_current()) {
        activate_source(app, kv_config_flags());
        return;
    }
    if (!app->settings.remote) {
        load_weather_usage(app);
        if (app->view.weather_limit_reached || !app->view.weather_usage_available) {
            app->next_fetch = now_ms() + app->settings.weather_minutes * 60000LL;
            return;
        }
    }
    const int64_t now = now_ms();
    app->next_fetch = now + sync_delay_ms(app);
    int progress[2] = {-1, -1};
    if (!app->settings.remote) {
        app->weather_started = now;
        (void)pipe2(progress, O_NONBLOCK | O_CLOEXEC);
    }
    pid_t parent = getpid();
    pid_t child = fork();
    if (child == 0) {
        if (setpgid(0, 0) == -1 ||
            prctl(PR_SET_PDEATHSIG, (unsigned long)SIGKILL, 0UL, 0UL, 0UL) == -1 ||
            getppid() != parent)
            _exit(127);
        /* Re-exec the same program so the worker closes the UI's CLOEXEC descriptors. */
        if (app->settings.remote)
            execl("/proc/self/exe", "kv-app", FETCH_WORKER_ARG, app->views.selected, (char *)NULL);
        else {
            char descriptor[16];
            if (progress[1] >= 0 && fcntl(progress[1], F_SETFD, 0) == 0) {
                snprintf(descriptor, sizeof(descriptor), "%d", progress[1]);
                execl("/proc/self/exe", "kv-app", WEATHER_WORKER_ARG, descriptor, (char *)NULL);
            } else {
                execl("/proc/self/exe", "kv-app", WEATHER_WORKER_ARG, (char *)NULL);
            }
        }
        _exit(127);
    }
    if (progress[1] >= 0)
        close(progress[1]);
    if (child < 0) {
        if (progress[0] >= 0)
            close(progress[0]);
        if (!app->settings.remote) {
            finish_weather(app, FETCH_FAILED);
            return;
        }
        fprintf(stderr, "kv-app: could not start calendar sync\n");
        complete_fetch(app, false, false, "SYNC COULD NOT START");
        refresh_calendar_display(app);
        return;
    }
    (void)setpgid(child, child);
    app->fetcher = child;
    app->weather_progress = progress[0];
    app->fetch_deadline = now_ms() + FETCH_TIMEOUT_MS;
    if (!app->settings.remote)
        return;
    app->view.syncing = true;
    app->sync_message = NULL;
    update_chart_loading(app);
    if (app->view.page == KV_DEVICE && !app->view.auth) {
        app->view.message = NULL;
        app->partial_updates |= KV_UPDATE_DEVICE_SYNC;
    } else if (app->view.page == KV_SETTINGS && app->view.tab == KV_TAB_CALENDAR && !app->view.auth) {
        app->dirty = true;
    } else if (app->view.page == KV_CALENDAR && !app->view.calendar_path) {
        app->view.message = NULL;
        app->dirty = true;
    }
}

static void reap_fetch(struct app *app, int result)
{
    if (!app->settings.remote)
        close_weather_progress(app, app->fetch_deadline ? NULL : "WorkerTimeout");
    cleanup_fetch(app->fetcher);
    app->fetcher = 0;
    app->fetch_deadline = 0;
    if (!app->settings.remote) {
        finish_weather(app, result);
        return;
    }
    if (!kv_cache_current()) {
        cancel_fetch(app);
        activate_source(app, kv_config_flags());
        return;
    }
    bool ok = result == FETCH_OK || result == FETCH_FELL_BACK;
    if (ok)
        app->sync_failures = 0;
    else if (app->sync_failures < 16)
        ++app->sync_failures;
    if (result == FETCH_FELL_BACK && !app->fetch_pending)
        strcpy(app->views.selected, "calendar");
    complete_fetch(app, ok, result == FETCH_AUTH, ok ? "SYNC COMPLETE" : "SYNC FAILED");
    load_views(&app->views);
    if (ok)
        app->queue_expires = read_queue_expiry();
    refresh_calendar_display(app);
    if (app->fetch_pending) {
        app->fetch_pending = false;
        start_fetch(app);
    } else
        app->next_fetch = now_ms() + sync_delay_ms(app);
}

#ifdef KV_OTA
static void cleanup_ota(void)
{
#ifdef KV_DESKTOP
    (void)unlink("dist/.kv-app.download");
#else
    (void)unlink(".kv-app.download");
    (void)unlink(OTA_CANDIDATE);
    (void)unlink(".kv-app.previous.tmp");
#endif
    (void)unlink(OTA_LATEST);
    (void)unlink(OTA_LATEST ".tmp");
}

static pid_t fork_ota_worker(void)
{
    pid_t parent = getpid();
    pid_t child = fork();
    if (child == 0 && (setpgid(0, 0) == -1 ||
                      prctl(PR_SET_PDEATHSIG, (unsigned long)SIGKILL, 0UL, 0UL, 0UL) == -1 ||
                      getppid() != parent))
        _exit(127);
    if (child > 0)
        (void)setpgid(child, child);
    return child;
}

static void start_ota_worker(struct app *app, const char *argument)
{
    if (!app->view.ota_enabled || !app->view.ota_ready || app->ota_worker > 0)
        return;
    bool downloading = strcmp(argument, DOWNLOAD_OTA_WORKER_ARG) == 0;
    if (downloading && !app->view.ota_available)
        return;
#ifndef KV_DESKTOP
    if (access(OTA_PENDING, F_OK) == 0 || errno != ENOENT) {
        app->view.ota_message = "WAIT FOR UPDATE CONFIRMATION";
        app->dirty = true;
        return;
    }
#endif
    if (app->fetcher > 0) {
        app->view.ota_message = "WAIT FOR SYNC";
        app->dirty = true;
        return;
    }
    if (!downloading) {
        cleanup_ota();
        app->view.ota_available = false;
    }
    pid_t child = fork_ota_worker();
    if (child == 0) {
        execl("/proc/self/exe", "kv-app", argument, (char *)NULL);
        _exit(127);
    }
    app->ota_worker = child;
    app->ota_deadline = now_ms() + FETCH_TIMEOUT_MS;
    app->ota_stage = downloading ? OTA_DOWNLOAD : OTA_CHECK;
    app->view.ota_busy = child > 0;
    if (child == -1)
        app->view.ota_message = "OTA COULD NOT START";
    else
        app->view.ota_message = downloading ? "DOWNLOADING UPDATE..." : "CHECKING UPDATE...";
    app->dirty = true;
}

#ifndef KV_DESKTOP
static bool sync_directory(void)
{
    int fd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd == -1)
        return false;
    bool ok = fsync(fd) == 0;
    close(fd);
    return ok;
}

static bool save_previous(void)
{
    static const char temporary[] = ".kv-app.previous.tmp";
    int source = open("kv-app", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (source == -1)
        return false;
    (void)unlink(temporary);
    int backup = open(temporary, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0755);
    if (backup == -1) {
        close(source);
        return false;
    }

    bool copied = false;
    char buffer[16384];
    for (;;) {
        ssize_t count = read(source, buffer, sizeof(buffer));
        if (count == -1 && errno == EINTR)
            continue;
        if (count <= 0) {
            copied = count == 0 && fsync(backup) == 0;
            break;
        }
        ssize_t offset = 0;
        while (offset < count) {
            ssize_t written = write(backup, buffer + offset, (size_t)(count - offset));
            if (written == -1 && errno == EINTR)
                continue;
            if (written <= 0)
                break;
            offset += written;
        }
        if (offset != count)
            break;
    }
    close(source);
    if (close(backup) != 0)
        copied = false;
    bool saved = copied && rename(temporary, OTA_BACKUP) == 0 && sync_directory();
    (void)unlink(temporary);
    return saved;
}

static bool clear_pending_update(void)
{
    return (unlink(OTA_PENDING) == 0 || errno == ENOENT) && sync_directory();
}

static bool restore_previous(void)
{
    if (rename(OTA_BACKUP, "kv-app") != 0 || !sync_directory())
        return false;
    return clear_pending_update();
}

static void exec_installed(char **argv)
{
    char lock_text[16];
    snprintf(lock_text, sizeof(lock_text), "%d", display_lock_fd);
    if (display_lock_fd == -1 || setenv(RESUME_LOCK_ENV, lock_text, 1) != 0)
        return;
    if (fcntl(display_lock_fd, F_SETFD, 0) == 0) {
        execv("./kv-app", argv);
        perror("kv-app: exec installed version");
        (void)fcntl(display_lock_fd, F_SETFD, FD_CLOEXEC);
    }
    (void)unsetenv(RESUME_LOCK_ENV);
}

static const char *install_candidate(struct app *app)
{
    /* Keep the checked build number across exec, crashes and power loss.
     * Until confirmation a second update must not overwrite the backup. */
    if (!save_previous() || rename(OTA_LATEST, OTA_PENDING) != 0)
        return "UPDATE COULD NOT BE INSTALLED";
    if (!sync_directory() || rename(OTA_CANDIDATE, "kv-app") != 0) {
        (void)clear_pending_update();
        return "UPDATE COULD NOT BE INSTALLED";
    }
    /* The backup is durable before replacing the executable in one rename. */
    if (sync_directory()) {
        cleanup_ota();
        exec_installed(app->argv);
    }
    return restore_previous() ? "UPDATE ROLLED BACK" : "RESTORE KV-APP.PREVIOUS";
}
#endif

static bool read_build_file(const char *path, unsigned int *build)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd == -1)
        return false;
    char text[16];
    ssize_t length = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (length < 2 || text[length - 1] != '\n')
        return false;
    text[length - 1] = '\0';
    int value = parse_number(text, 1, 999999999);
    if (value < 0)
        return false;
    *build = (unsigned int)value;
    return true;
}

#ifndef KV_DESKTOP
static bool public_key_hex(char text[65])
{
    const unsigned char *key = kv_ota_public_key();
    if (!key)
        return false;
    for (size_t i = 0; i < 32; ++i)
        snprintf(text + i * 2, 3, "%02x", (unsigned int)key[i]);
    return true;
}

static pid_t launch_candidate(const struct app *app, unsigned int build)
{
    char key[65], version[16];
    if (!public_key_hex(key))
        return -1;
    snprintf(version, sizeof(version), "%u", build);
    char *arguments[app->argc + 4];
    arguments[0] = app->argv[0];
    arguments[1] = (char *)TRIAL_WORKER_ARG;
    arguments[2] = version;
    arguments[3] = key;
    memcpy(arguments + 4, app->argv + 1, (size_t)app->argc * sizeof(*arguments));
    pid_t child = fork_ota_worker();
    if (child == 0) {
        execv(OTA_CANDIDATE, arguments);
        _exit(127);
    }
    return child;
}
#endif

static void finish_ota_worker(struct app *app)
{
    if (app->ota_worker <= 0)
        return;
    int status;
    pid_t result = waitpid(app->ota_worker, &status, WNOHANG);
    if (result == 0) {
        if (app->ota_deadline && now_ms() >= app->ota_deadline) {
            (void)kill(-app->ota_worker, SIGKILL);
            app->ota_deadline = 0;
        }
        return;
    }
    if (result == -1 && errno == EINTR)
        return;

    bool timed_out = app->ota_deadline == 0;
    int code = result > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    app->ota_worker = 0;
    app->ota_deadline = 0;
    app->view.ota_busy = false;
    app->view.ota_available = false;
    app->dirty = true;
    unsigned int build;
#ifndef KV_DESKTOP
    if (app->ota_stage == OTA_TRIAL) {
        if (code == 0 && !interrupted && read_build_file(OTA_LATEST, &build) &&
            build == app->trial_build)
            app->view.ota_message = install_candidate(app);
        else
            app->view.ota_message = timed_out ? "UPDATE TRIAL TIMED OUT" : "UPDATE TRIAL FAILED";
    } else
#endif
    if (code == 0 && read_build_file(OTA_LATEST, &build)) {
        if (app->ota_stage == OTA_CHECK) {
            snprintf(app->ota_version, sizeof(app->ota_version), "UPDATE V%u.%u.%u AVAILABLE",
                     build / 1000000, (build / 1000) % 1000, build % 1000);
            app->view.ota_message = app->ota_version;
            app->view.ota_available = true;
            return;
        }
#ifdef KV_DESKTOP
        app->view.ota_message = "VERIFIED. SAVED IN DIST.";
#else
        app->trial_build = build;
        app->ota_worker = launch_candidate(app, build);
        if (app->ota_worker > 0) {
            app->ota_stage = OTA_TRIAL;
            app->ota_deadline = now_ms() + FETCH_TIMEOUT_MS;
            app->view.ota_busy = true;
            return;
        }
        app->view.ota_message = "UPDATE TRIAL COULD NOT START";
#endif
    } else {
        switch (code) {
        case 2: app->view.ota_message = "NO RELEASE AVAILABLE"; break;
        case 3: app->view.ota_message = "CLIENT KEY INVALID"; break;
        case 4: app->view.ota_message = "ALREADY UP TO DATE"; break;
        case 5: app->view.ota_message = "RELEASE CHANGED. CHECK AGAIN."; break;
        case 6: app->view.ota_message = "CHECK UPDATE CONFIG"; break;
        default: app->view.ota_message = timed_out ? "OTA TIMED OUT" : "OTA FAILED"; break;
        }
    }
    cleanup_ota();
}
#endif

static void finish_fetch(struct app *app)
{
    if (app->fetcher <= 0)
        return;
    int status;
    pid_t result = waitpid(app->fetcher, &status, WNOHANG);
    if (result == 0) {
        if (app->fetch_deadline && now_ms() >= app->fetch_deadline) {
            (void)kill(-app->fetcher, SIGKILL);
            app->fetch_deadline = 0; /* SIGCHLD will wake the poll loop. */
        }
    } else if (result > 0) {
        reap_fetch(app, WIFEXITED(status) ? WEXITSTATUS(status) : FETCH_FAILED);
    } else if (errno != EINTR) {
        reap_fetch(app, FETCH_FAILED);
    }
}

static void close_input(struct app *app)
{
    /* Do not reinterpret buffered keyboard touches against the underlying
     * controls (or log them) until the replacement page has been drawn. */
    if (app->view.auth || app->view.terminal)
        app->closing_input = true;
    if (app->view.auth) {
        explicit_bzero(&app->auth, sizeof(app->auth));
        app->pending = KV_NONE;
        app->view.auth = NULL;
    }
    if (app->view.terminal) {
        kv_terminal_close(&app->terminal);
        app->view.terminal = NULL;
        app->terminal_redraw = 0;
    }
    app->view.unlocked = false;
    app->idle_deadline = 0;
    app->dirty = true;
}

static bool idle_expired(struct app *app, int64_t now)
{
    if (!app->idle_deadline || now < app->idle_deadline)
        return false;
    close_input(app);
    app->view.message = "Session expired";
    return true;
}

static void change_page(struct app *app, enum kv_page page)
{
    if (app->view.sources_open) {
        app->view.sources_open = false;
        app->partial_updates |= KV_UPDATE_LOCAL;
    }
    if (page == app->view.page)
        return;
    if (app->view.page == KV_TOOLS)
        kv_tools_leave(&app->tools);
    close_input(app);
    app->view.page = page;
    app->view.tab = KV_TAB_CALENDAR;
    app->view.calendar_settings = KV_CALENDAR_SETTINGS_MAIN;
    app->view.message = page == KV_DEVICE ? app->sync_message : NULL;
    if (page == KV_SETTINGS) {
        app->view.light = kv_read_device_level(KV_SETTING_LIGHT);
        app->view.pressure = kv_read_device_level(KV_SETTING_PRESSURE);
        if (!app->settings.remote)
            load_weather_usage(app);
    } else if (page == KV_CALENDAR && !app->settings.remote) {
        app->next_minute = 0;
    } else if (page == KV_DEVICE) {
        if (!app->settings.remote)
            load_weather(app, false);
        if (!refresh_info(app))
            app->view.message = "DEVICE INFORMATION UNAVAILABLE";
    }
    app->dirty = true;
}

static void select_calendar_view(struct app *app, const char *id)
{
    if (!app->settings.remote || !app->view.remote_ready || strcmp(id, app->views.selected) == 0)
        return;
    strcpy(app->views.selected, id);
    if (app->fetcher > 0) {
        app->fetch_pending = true;
    } else {
        app->next_fetch = 0;
    }
    app->view.message = NULL;
    refresh_calendar_display(app);
    if (!app->view.calendar_path)
        app->dirty = true;
}

static void change_calendar_view(struct app *app, int direction)
{
    if (app->view.page != KV_CALENDAR || app->displayed_queue || !app->settings.remote ||
        !app->view.remote_ready || remote_error(&app->view))
        return;
    for (size_t i = 0; i < app->views.count; ++i) {
        if (strcmp(app->views.ids[i], app->views.selected) == 0) {
            size_t next = (i + app->views.count + direction) % app->views.count;
            select_calendar_view(app, app->views.ids[next]);
            return;
        }
    }
    select_calendar_view(app, "calendar");
}

static void set_property(struct app *app, enum kv_setting setting, int value)
{
    int *current_level = setting == KV_SETTING_LIGHT ? &app->view.light : &app->view.pressure;
    bool applied = kv_set_device_level(setting, value, &app->settings, current_level);
    app->view.message = applied ? "SETTING SAVED" : "COULD NOT SAVE SETTING";
    app->dirty = true;
}

static void adjust_interval(struct app *app, bool increase)
{
    static const int intervals[] = {
        KV_MIN_INTERVAL, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 21600, 43200, KV_MAX_INTERVAL,
    };
    int current = app->settings.interval_seconds;
    int next = current;
    for (size_t i = 0; i < sizeof(intervals) / sizeof(intervals[0]); ++i) {
        if (increase && intervals[i] > current) {
            next = intervals[i];
            break;
        }
        if (!increase && intervals[i] < current)
            next = intervals[i];
    }
    if (next == current)
        return;

    struct kv_settings updated = app->settings;
    updated.interval_seconds = next;
    if (kv_save_settings(&updated)) {
        int64_t old_delay = sync_delay_ms(app);
        app->settings = updated;
        app->view.sync_interval_seconds = next;
        if (app->next_fetch > 0)
            app->next_fetch += sync_delay_ms(app) - old_delay;
        app->view.message = "SETTING SAVED";
    } else {
        app->view.message = "COULD NOT SAVE SETTING";
    }
    app->dirty = true;
}

static int64_t next_full_refresh(const struct app *app)
{
    return now_ms() + app->settings.full_refresh_minutes * 60000LL;
}

static void adjust_full_refresh(struct app *app, bool increase)
{
    static const int presets[] = {0, 10, 30, 60, 120, 240, 720, KV_MAX_FULL_REFRESH};
    int current = app->settings.full_refresh_minutes;
    int next = current;
    for (size_t i = 0; i < sizeof(presets) / sizeof(presets[0]); ++i) {
        if (increase && presets[i] > current) {
            next = presets[i];
            break;
        }
        if (!increase && presets[i] < current)
            next = presets[i];
    }
    if (next == current)
        return;

    struct kv_settings updated = app->settings;
    updated.full_refresh_minutes = next;
    if (kv_save_settings(&updated)) {
        app->settings = updated;
        app->view.full_refresh_minutes = next;
        app->next_full_refresh = next_full_refresh(app);
        app->view.message = "SETTING SAVED";
    } else {
        app->view.message = "COULD NOT SAVE SETTING";
    }
    app->dirty = true;
}

static void set_refresh_mode(struct app *app, enum kv_refresh_mode mode)
{
    if (app->settings.refresh_mode == mode)
        return;

    struct kv_settings updated = app->settings;
    updated.refresh_mode = mode;
    if (kv_save_settings(&updated)) {
        app->settings = updated;
        app->view.refresh_mode = mode;
        app->view.message = "SETTING SAVED";
    } else {
        app->view.message = "COULD NOT SAVE SETTING";
    }
    app->dirty = true;
}

static void set_calendar_preference(struct app *app, enum kv_action action)
{
    struct kv_settings next = app->settings;
    switch (action) {
    case KV_SOURCE_LOCAL:
    case KV_SOURCE_REMOTE:
        next.remote = action == KV_SOURCE_REMOTE;
        next.source_selected = true;
        break;
    case KV_TIME_24:
    case KV_TIME_12:
        next.h12 = action == KV_TIME_12;
        break;
    case KV_ZONE_RESET:
        next.utc_offset_minutes = KV_ZONE_DEVICE;
        break;
    case KV_ZONE_DOWN:
    case KV_ZONE_UP: {
        int zone = next.utc_offset_minutes;
        if (zone == KV_ZONE_DEVICE) {
            time_t now = time(NULL);
            struct tm local;
            zone = localtime_r(&now, &local) ? (int)(local.tm_gmtoff / 900) * 15 : 0;
        }
        zone += action == KV_ZONE_UP ? 15 : -15;
        if (zone < KV_ZONE_MIN || zone > KV_ZONE_MAX)
            return;
        next.utc_offset_minutes = zone;
        break;
    }
    case KV_WEEK_MONDAY:
    case KV_WEEK_SUNDAY:
        next.sunday = action == KV_WEEK_SUNDAY;
        break;
    case KV_WEATHER_ON:
    case KV_WEATHER_OFF:
        next.weather = action == KV_WEATHER_ON;
        break;
    case KV_UNIT_C:
    case KV_UNIT_F:
        next.fahrenheit = action == KV_UNIT_F;
        break;
    case KV_WEATHER_15:
    case KV_WEATHER_30:
    case KV_WEATHER_60:
    case KV_WEATHER_120:
        next.weather_minutes = 15 << (action - KV_WEATHER_15);
        break;
    default:
        return;
    }
    /* Reselecting the current source also reloads an edited configuration. */
    bool restart = action == KV_SOURCE_LOCAL || action == KV_SOURCE_REMOTE ||
                   next.weather != app->settings.weather;
    if (restart)
        cancel_fetch(app);
    if (!kv_save_settings(&next)) {
        app->view.message = "COULD NOT SAVE SETTING";
    } else {
        if (next.weather_minutes != app->settings.weather_minutes && app->next_fetch > 0)
            app->next_fetch += (next.weather_minutes - app->settings.weather_minutes) * 60000LL;
        app->settings = next;
        if (restart)
            activate_source(app, kv_config_flags());
        app->view.message = "SETTING SAVED";
    }
    app->dirty = true;
}

static void set_weather_monthly_limit(struct app *app, int limit)
{
    struct kv_settings updated = app->settings;
    updated.weather_monthly_limit = limit;
    if (kv_save_settings(&updated)) {
        app->settings = updated;
        app->view.calendar_settings = KV_CALENDAR_SETTINGS_WEATHER_USAGE;
        app->view.message = "SETTING SAVED";
        load_weather_usage(app);
    } else {
        app->view.message = "COULD NOT SAVE SETTING";
    }
    app->dirty = true;
}

static void start_flashing(struct app *app, bool black, int frames)
{
#ifndef KV_DESKTOP
    clear_pagepress_sequence(&app->pagepress);
#endif
    app->clean_return_page = app->view.page;
    app->clean_black = black;
    app->clean_frames_left = frames;
    app->clean_deadline = now_ms();
}

/* A finished countdown flashes the screen unless it is already flashing or a trial owns it. */
static bool finish_countdown(struct app *app, int64_t now)
{
    if (!kv_tools_finish_countdown(&app->tools, now))
        return false;
    if (!app->clean_deadline && !trial_active(app))
        start_flashing(app, true, ALERT_FRAMES);
    return true;
}

static void handle_tool_input(struct app *app, struct kv_tool_input input)
{
    int64_t now = now_ms();
    if (finish_countdown(app, now)) {
        app->dirty = true;
        if (app->tools.page == KV_TOOL_COUNTDOWN && input.action == KV_TOOL_TIMER_TOGGLE)
            return;
    }
    enum kv_tool_update update = kv_tools_action(&app->tools, input, now);
    if (update == KV_TOOL_UPDATE_PAGE)
        app->dirty = true;
    else
        app->tool_updates |= update;
}

static void apply_action(struct app *app, enum kv_action action)
{
    switch (action) {
    case KV_NONE:
        break;
    case KV_GO_CALENDAR:
        change_page(app, KV_CALENDAR);
        select_calendar_view(app, "calendar");
        break;
    case KV_TOGGLE_SOURCES:
        app->view.sources_open = !app->view.sources_open;
        app->partial_updates |= KV_UPDATE_LOCAL;
        break;
    case KV_GO_DEVICE:
        change_page(app, KV_DEVICE);
        break;
    case KV_POWER_OFF:
    case KV_POWER_REBOOT:
        if (app->view.page == KV_DEVICE && !app->view.power_busy && !ota_running(app)) {
            app->view.power_prompt = action;
            app->view.power_message = NULL;
            app->dirty = true;
        }
        break;
    case KV_POWER_CANCEL:
        app->view.power_prompt = KV_NONE;
        app->dirty = true;
        break;
    case KV_POWER_CONFIRM:
        if (!app->view.power_prompt || app->dirty || app->view.power_busy || ota_running(app))
            break;
#ifdef KV_DESKTOP
        app->view.power_message = "Power controls are only available on Kindle";
#else
        bool reboot = app->view.power_prompt == KV_POWER_REBOOT;
        cancel_fetch(app);
        app->power_worker = kv_start_power_command(reboot);
        app->view.power_busy = app->power_worker > 0;
        app->view.power_message = app->view.power_busy ?
            (reboot ? "Rebooting..." : "Powering off...") : "Could not start power command";
#endif
        app->view.power_prompt = KV_NONE;
        app->dirty = true;
        break;
    case KV_GO_SETTINGS:
        change_page(app, KV_SETTINGS);
        break;
    case KV_GO_TOOLS:
        if (app->tools.countdown_done &&
            (app->view.page != KV_TOOLS || app->tools.page != KV_TOOL_COUNTDOWN)) {
            change_page(app, KV_TOOLS);
            handle_tool_input(app, (struct kv_tool_input){KV_TOOL_OPEN, KV_TOOL_COUNTDOWN});
        } else if (app->view.page == KV_TOOLS) {
            handle_tool_input(app, (struct kv_tool_input){KV_TOOL_OPEN, KV_TOOLS_MENU});
        } else {
            change_page(app, KV_TOOLS);
        }
        break;
    case KV_SYNC:
        if (app->settings.remote)
            start_fetch(app);
        break;
    case KV_CLEAN_SCREEN:
        if (!ota_running(app)) {
            start_flashing(app, false, 0);
            app->dirty = false;
        }
        break;
#ifdef KV_OTA
    case KV_CHECK_OTA:
        start_ota_worker(app, CHECK_OTA_WORKER_ARG);
        break;
    case KV_DOWNLOAD_OTA:
        start_ota_worker(app, DOWNLOAD_OTA_WORKER_ARG);
        break;
#endif
    case KV_LIGHT_DOWN:
        if (app->view.light > 0)
            set_property(app, KV_SETTING_LIGHT, app->view.light - 1);
        break;
    case KV_LIGHT_UP:
        if (app->view.light >= 0 && app->view.light < KV_MAX_LIGHT)
            set_property(app, KV_SETTING_LIGHT, app->view.light + 1);
        break;
    case KV_PRESSURE_LIGHT:
    case KV_PRESSURE_MEDIUM:
    case KV_PRESSURE_FIRM:
        set_property(app, KV_SETTING_PRESSURE, action - KV_PRESSURE_LIGHT);
        break;
    case KV_INTERVAL_DOWN:
    case KV_INTERVAL_UP:
        adjust_interval(app, action == KV_INTERVAL_UP);
        break;
    case KV_SET_REFRESH_GC16:
    case KV_SET_REFRESH_GL16:
    case KV_SET_REFRESH_DU:
        set_refresh_mode(app, action - KV_SET_REFRESH_GC16);
        break;
    case KV_SHOW_CALENDAR:
    case KV_SHOW_HARDWARE:
    case KV_SHOW_SECURITY:
        app->view.tab = action - KV_SHOW_CALENDAR;
        app->view.calendar_settings = KV_CALENDAR_SETTINGS_MAIN;
        app->view.message = NULL;
        if (weather_usage_visible(app))
            load_weather_usage(app);
        app->dirty = true;
        break;
    case KV_ZONE_OPEN:
    case KV_ZONE_CLOSE:
        app->view.calendar_settings = action == KV_ZONE_OPEN ? KV_CALENDAR_SETTINGS_ZONE : KV_CALENDAR_SETTINGS_MAIN;
        app->dirty = true;
        break;
    case KV_WEATHER_USAGE_OPEN:
    case KV_WEATHER_LIMIT_CANCEL:
        load_weather_usage(app);
        app->view.calendar_settings = KV_CALENDAR_SETTINGS_WEATHER_USAGE;
        app->view.message = NULL;
        app->dirty = true;
        break;
    case KV_WEATHER_USAGE_CLOSE:
        app->view.calendar_settings = KV_CALENDAR_SETTINGS_MAIN;
        app->view.message = NULL;
        app->dirty = true;
        break;
    case KV_WEATHER_LIMIT_EDIT:
        app->view.weather_limit_input = app->settings.weather_monthly_limit;
        app->view.calendar_settings = KV_CALENDAR_SETTINGS_WEATHER_LIMIT;
        app->view.message = NULL;
        app->dirty = true;
        break;
    case KV_WEATHER_LIMIT_SAVE:
        if (app->view.weather_limit_input > 0)
            set_weather_monthly_limit(app, app->view.weather_limit_input);
        break;
    case KV_WEATHER_LIMIT_UNLIMITED:
        set_weather_monthly_limit(app, 0);
        break;
    case KV_PASSWORD_LOCK:
        close_input(app);
        break;
    case KV_OPEN_TERMINAL:
#ifdef KV_OTA
        if (ota_running(app)) {
            app->view.message = "Wait for update";
            break;
        }
#endif
        if (kv_terminal_open(&app->terminal)) {
            app->view.terminal = &app->terminal;
            app->view.message = NULL;
            app->idle_deadline = now_ms() + SESSION_TIMEOUT_MS;
        } else {
            app->view.message = "Terminal unavailable";
        }
        app->dirty = true;
        break;
    case KV_FULL_REFRESH_DOWN:
    case KV_FULL_REFRESH_UP:
        adjust_full_refresh(app, action == KV_FULL_REFRESH_UP);
        break;
    default:
        set_calendar_preference(app, action);
        break;
    }
}

static void prompt_password(struct app *app, enum kv_action action, bool setup)
{
    close_input(app);
    app->pending = action;
    app->auth.prompt = setup ? KV_SETUP : KV_VERIFY;
    app->auth.title = setup ? "Set password" :
        action == KV_PASSWORD_REMOVE ? "Remove password" :
        action == KV_PASSWORD_SET ? "Change password" :
        action == KV_OPEN_TERMINAL ? "Local Terminal" :
#ifdef KV_OTA
        action == KV_CHECK_OTA ? "Check for updates" :
        action == KV_DOWNLOAD_OTA ? "Install update" :
#endif
        "Unlock settings";
    app->view.auth = &app->auth;
    app->idle_deadline = now_ms() + SESSION_TIMEOUT_MS;
}

static void handle_action(struct app *app, enum kv_action action)
{
    bool password = action == KV_PASSWORD_SET || action == KV_PASSWORD_REMOVE;
    bool independent = password || action == KV_OPEN_TERMINAL;
#ifdef KV_OTA
    independent = independent || action == KV_CHECK_OTA || action == KV_DOWNLOAD_OTA;
#endif
    bool setting = app->view.page == KV_SETTINGS &&
                   action != KV_ZONE_OPEN && action != KV_ZONE_CLOSE &&
                   action != KV_WEATHER_USAGE_OPEN && action != KV_WEATHER_USAGE_CLOSE &&
                   action != KV_WEATHER_LIMIT_CANCEL &&
                   action != KV_PASSWORD_LOCK && action != KV_SYNC && action > KV_GO_TOOLS &&
                   (action < KV_SHOW_CALENDAR || action > KV_SHOW_SECURITY);
    if (independent || (setting && !app->view.unlocked)) {
        if (action == KV_PASSWORD_REMOVE && !app->view.auth_status)
            return;
        if (app->view.auth_status < 0) {
            app->view.message = "Cannot read auth.dat";
            app->dirty = true;
            return;
        }
        if (app->view.auth_status || password) {
            prompt_password(app, action, !app->view.auth_status);
            return;
        }
    }
    apply_action(app, action);
}

static void submit_password(struct app *app)
{
    struct kv_auth *auth = &app->auth;
    enum kv_action action = app->pending;
    if (!auth->entry[0][0]) {
        auth->error = "Enter a password";
        auth->active = 0;
        return;
    }
    if (auth->prompt == KV_SETUP) {
        if (!auth->entry[1][0] && auth->active == 0) {
            auth->active = 1;
            return;
        }
        if (strcmp(auth->entry[0], auth->entry[1])) {
            auth->error = "Passwords do not match";
            return;
        }
        if (!kv_auth_save(auth->entry[0])) {
            auth->error = "Could not save password";
            return;
        }
        app->view.auth_status = 1;
        app->view.message = "Password saved";
        close_input(app);
        return;
    }

    int result = kv_auth_verify(auth->entry[0]);
    if (result != 1) {
        explicit_bzero(auth->entry, sizeof(auth->entry));
        auth->error = result == 0 ? "Incorrect password" : "Cannot read auth.dat";
        return;
    }
    close_input(app);
    if (action == KV_PASSWORD_SET) {
        prompt_password(app, action, true);
    } else if (action == KV_PASSWORD_REMOVE) {
        if (kv_auth_remove()) {
            app->view.auth_status = 0;
            app->view.message = "Password removed";
        } else {
            app->view.message = "Could not remove password";
        }
    } else {
        if (app->view.page == KV_SETTINGS) {
            app->view.unlocked = true;
            app->idle_deadline = now_ms() + SESSION_TIMEOUT_MS;
        }
        apply_action(app, action);
    }
}

static void keyboard_input(struct app *app, struct kv_tool_input key)
{
    if (key.action == KV_TOOL_NONE || idle_expired(app, now_ms()))
        return;
    app->idle_deadline = now_ms() + SESSION_TIMEOUT_MS;
    if (key.action == KV_KEY_EXIT) {
        close_input(app);
        return;
    }
    app->partial_updates |= KV_UPDATE_INPUT;
    if (app->view.terminal) {
        if (!kv_terminal_input(&app->terminal, key))
            close_input(app);
        return;
    }
    struct kv_auth *auth = &app->auth;
    char *line = auth->entry[auth->active];
    size_t n = strlen(line);
    auth->error = NULL;
    switch (key.action) {
    case KV_TOOL_CARD_TYPE:
        if (n < sizeof(auth->entry[0]) - 1 && key.value >= 32 && key.value <= 126) {
            line[n] = (char)key.value;
            line[n + 1] = '\0';
        } else {
            auth->error = "Use up to 64 ASCII characters";
        }
        break;
    case KV_TOOL_CARD_FOCUS:
        auth->active = auth->prompt == KV_SETUP && key.value == 1;
        break;
    case KV_TOOL_CARD_ERASE:
        if (n)
            line[n - 1] = '\0';
        break;
    case KV_TOOL_CARD_CLEAR:
        explicit_bzero(line, sizeof(auth->entry[0]));
        break;
    case KV_TOOL_CARD_CAPS: auth->caps = !auth->caps; break;
    case KV_TOOL_CARD_SYMBOLS: auth->symbols = !auth->symbols; break;
    case KV_KEY_ENTER: submit_password(app); break;
    default: break;
    }
}

static void handle_weather_limit_input(struct app *app, struct kv_tool_input input)
{
    if (input.action == KV_TOOL_NONE || idle_expired(app, now_ms()))
        return;
    if (app->view.unlocked)
        app->idle_deadline = now_ms() + SESSION_TIMEOUT_MS;
    int *value = &app->view.weather_limit_input;
    app->view.message = NULL;
    switch (input.action) {
    case KV_TOOL_COUNTDOWN_DIGIT:
        if (*value <= (KV_MAX_WEATHER_MONTHLY_LIMIT - input.value) / 10)
            *value = *value * 10 + input.value;
        else
            app->view.message = "Enter up to nine digits";
        break;
    case KV_TOOL_COUNTDOWN_CLEAR: *value = 0; break;
    case KV_TOOL_COUNTDOWN_ERASE: *value /= 10; break;
    case KV_TOOL_COUNTDOWN_SAVE:
        if (*value > 0)
            handle_action(app, KV_WEATHER_LIMIT_SAVE);
        break;
    default: return;
    }
    app->dirty = true;
}

static void handle_tap(struct app *app, int x, int y, bool trace_touch)
{
    if (app->view.calendar_locked || app->closing_input || app->view.power_busy ||
        idle_expired(app, now_ms()))
        return;
    if (app->view.unlocked)
        app->idle_deadline = now_ms() + SESSION_TIMEOUT_MS;
    if (app->view.auth || app->view.terminal) {
        if (y < KV_NAV_Y) {
            keyboard_input(app, kv_keyboard_hit(&app->view, x, y));
            return;
        }
        close_input(app);
    } else if (trace_touch && !(app->view.page == KV_TOOLS && app->tools.page == KV_TOOL_WIFI_EDIT))
        fprintf(stderr, "kv-app: tap at %d,%d\n", x, y);
    enum kv_action action = kv_hit(&app->view, x, y);
    if (action != KV_NONE) {
        handle_action(app, action);
    } else if (app->view.page == KV_TOOLS) {
        handle_tool_input(app, kv_tools_hit(&app->tools, x, y));
    } else if (app->view.page == KV_SETTINGS && app->view.calendar_settings == KV_CALENDAR_SETTINGS_WEATHER_LIMIT) {
        handle_weather_limit_input(app, kv_numeric_key(x, y));
    } else if (app->view.page == KV_CALENDAR && !app->dirty && app->settings.remote &&
               !remote_error(&app->view) && !app->view.calendar_detail) {
        const char *id = kv_calendar_link_at(&app->calendar_links, x, y);
        if (id)
            select_calendar_view(app, id);
    }
}

static void handle_pagepress(struct app *app, int direction)
{
    if (app->view.calendar_locked || app->view.auth || app->closing_input ||
        app->view.power_prompt || app->view.power_busy)
        return;
    if (app->view.terminal) {
        keyboard_input(app, (struct kv_tool_input){direction < 0 ? KV_KEY_PGUP : KV_KEY_PGDN, 0});
        return;
    }
    if (app->view.page == KV_TOOLS && kv_tools_active_timer(&app->tools)) {
        enum kv_tool_action action = direction > 0 ? KV_TOOL_TIMER_TOGGLE : KV_TOOL_TIMER_RESET;
        handle_tool_input(app, (struct kv_tool_input){action, 0});
    } else {
        change_calendar_view(app, direction);
    }
}

static void stop_cleaning(struct app *app)
{
    kv_clear_clean_frames(&app->clean_frames);
    app->clean_deadline = 0;
    app->clean_frames_left = 0;
    app->view.page = app->clean_return_page;
    app->dirty = true;
}

#ifdef KV_DESKTOP
static bool desktop_input_ready(struct app *app, bool trace_touch)
{
    while (!interrupted) {
        int x, y;
        struct kv_tool_input tool_input = {0};
        enum kv_desktop_action action = kv_desktop_next_event(&app->view, &x, &y, &tool_input);
        bool editing_duration = app->view.page == KV_TOOLS && app->tools.page == KV_TOOL_COUNTDOWN_EDIT;
        bool editing_weather_limit = app->view.page == KV_SETTINGS &&
                                    app->view.calendar_settings == KV_CALENDAR_SETTINGS_WEATHER_LIMIT;
        switch (action) {
        case KV_DESKTOP_NONE:
            return true;
        case KV_DESKTOP_CLOSE:
        case KV_DESKTOP_ESCAPE:
            if (action == KV_DESKTOP_ESCAPE && app->view.power_prompt) {
                apply_action(app, KV_POWER_CANCEL);
                break;
            }
            if (action == KV_DESKTOP_ESCAPE && (app->view.auth || app->view.terminal)) {
                close_input(app);
                break;
            }
            if (action == KV_DESKTOP_ESCAPE && editing_duration) {
                handle_tool_input(app, (struct kv_tool_input){KV_TOOL_OPEN, KV_TOOL_COUNTDOWN});
                break;
            }
            if (action == KV_DESKTOP_ESCAPE && editing_weather_limit) {
                apply_action(app, KV_WEATHER_LIMIT_CANCEL);
                break;
            }
            interrupted = 1;
            return true;
        case KV_DESKTOP_ERROR:
            return false;
        case KV_DESKTOP_TAP:
            if (!app->clean_deadline)
                handle_tap(app, x, y, trace_touch);
            break;
        case KV_DESKTOP_TOOL_INPUT:
            if (app->clean_deadline && (tool_input.action == KV_KEY_PGUP || tool_input.action == KV_KEY_PGDN))
                stop_cleaning(app);
            else if ((app->view.auth || app->view.terminal) && !app->clean_deadline)
                keyboard_input(app, tool_input);
            else if (editing_weather_limit && !app->clean_deadline)
                handle_weather_limit_input(app, tool_input);
            else if (editing_duration && !app->clean_deadline)
                handle_tool_input(app, tool_input);
            break;
        case KV_DESKTOP_PREVIOUS:
        case KV_DESKTOP_NEXT: {
            int direction = action == KV_DESKTOP_PREVIOUS ? -1 : 1;
            if (app->clean_deadline)
                stop_cleaning(app);
            else if (editing_duration)
                handle_tool_input(app, (struct kv_tool_input){KV_TOOL_COUNTDOWN_STEP_FIELD, direction});
            else
                handle_pagepress(app, direction);
            break;
        }
        }
        if (app->dirty && !app->clean_deadline)
            break;
    }
    return true;
}
#else
static bool calendar_home(const struct app *app)
{
    return app->view.page == KV_CALENDAR && !app->view.calendar_detail;
}

static void set_calendar_locked(struct app *app, bool locked)
{
    app->view.calendar_locked = locked;
    app->partial_updates |= KV_UPDATE_NAVIGATION;
}

static void finish_pagepress_sequence(struct app *app)
{
    struct pagepress_state *press = &app->pagepress;
    if (calendar_home(app) && !app->clean_deadline && !app->view.calendar_locked) {
        for (int i = 0; i < press->count; ++i)
            handle_pagepress(app, press->directions[i]);
    }
    clear_pagepress_sequence(press);
}

static int64_t pagepress_event_us(const InputEvent *event)
{
#if defined(__arm__)
    return (int64_t)event->seconds * 1000000 + event->microseconds;
#else
    return (int64_t)event->input_event_sec * 1000000 + event->input_event_usec;
#endif
}

static void pagepress_event(struct app *app, const InputEvent *event)
{
    struct pagepress_state *press = &app->pagepress;
    if (event->type == EV_SYN) {
        if (event->code == SYN_DROPPED)
            *press = (struct pagepress_state){.dropping = true};
        else if (event->code == SYN_REPORT)
            press->dropping = false;
        return;
    }
    if (press->dropping || event->type != EV_KEY || event->value != 1)
        return;
    if (app->clean_deadline) {
        stop_cleaning(app);
        return;
    }
    if (event->code != KEY_PAGEUP && event->code != KEY_PAGEDOWN)
        return;

    int64_t pressed_at_us = pagepress_event_us(event);
    int64_t gap_us = pressed_at_us - press->last_press_us;
    if (press->count && (gap_us < 0 || gap_us >= PAGEPRESS_GAP_MS * 1000LL))
        finish_pagepress_sequence(app);

    int direction = event->code == KEY_PAGEUP ? -1 : 1;
    if (!calendar_home(app)) {
        handle_pagepress(app, direction);
    } else if (press->count == PAGEPRESS_LOCK_COUNT - 1) {
        clear_pagepress_sequence(press);
        set_calendar_locked(app, !app->view.calendar_locked);
    } else {
        /* Wait for the rest of the sequence before sending any page turns. */
        press->directions[press->count++] = direction;
        press->last_press_us = pressed_at_us;
        press->deadline = now_ms() + PAGEPRESS_GAP_MS;
    }
}

static void input_ready(struct app *app, struct pollfd *device, struct touch_state *touch,
                        bool ignore_taps)
{
    InputEvent events[32];
    ssize_t size = read(device->fd, events, sizeof(events));
    if (size == -1 && (errno == EINTR || errno == EAGAIN))
        return;
    if (size <= 0 || (size_t)size % sizeof(events[0]) != 0) {
        fprintf(stderr, "kv-app: %s input disconnected\n", touch ? "touchscreen" : "PagePress");
        close(device->fd);
        device->fd = -1;
        if (!touch) {
            app->pagepress = (struct pagepress_state){0};
            if (app->view.calendar_locked)
                set_calendar_locked(app, false);
        }
        return;
    }
    for (size_t i = 0; i < (size_t)size / sizeof(events[0]); ++i) {
        if (touch) {
            bool tapped = touch_event(touch, &events[i]);
            if (ignore_taps && touch->down)
                touch->canceled = true;
            if (tapped && !ignore_taps && !app->clean_deadline) {
                handle_tap(app, touch->start_x, touch->start_y, touch->options->trace_touch);
                if (!calendar_home(app))
                    clear_pagepress_sequence(&app->pagepress);
            }
        } else {
            pagepress_event(app, &events[i]);
        }
    }
}
#endif

static int acquire_display_lock(const char *inherited)
{
#if defined(KV_OTA) && !defined(KV_DESKTOP)
    if (inherited) {
        struct stat open_file, lock_file;
        int fd = parse_number(inherited, 0, 65535);
        if (fd == -1 || fstat(fd, &open_file) == -1 || lstat(LOCK_PATH, &lock_file) == -1 ||
            open_file.st_dev != lock_file.st_dev || open_file.st_ino != lock_file.st_ino ||
            flock(fd, LOCK_EX | LOCK_NB) == -1 || fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
            errno = EINVAL;
            return -1;
        }
        return fd;
    }
#else
    (void)inherited;
#endif
    int fd = open(LOCK_PATH, O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_RDWR, 0600);
    if (fd == -1)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) == -1) {
        int saved_errno = errno;
        close(fd);
        errno = saved_errno;
        return -1;
    }
    return fd;
}

static int check_startup_failure(bool resumed, char **argv)
{
#if defined(KV_DESKTOP) || !defined(KV_OTA)
    (void)resumed;
    (void)argv;
#else
    if (resumed && restore_previous()) {
        (void)setenv(ROLLBACK_ENV, "1", 1);
        exec_installed(argv);
    }
#endif
    return 1;
}

#ifndef KV_DESKTOP
static void finish_power_command(struct app *app)
{
    if (!app->view.power_busy)
        return;
    int status;
    pid_t result = waitpid(app->power_worker, &status, WNOHANG);
    if (result == 0 || (result == -1 && errno == EINTR))
        return;
    app->power_worker = 0;
    app->view.power_busy = false;
    app->view.power_message = result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 ?
        "Power request sent" : "Power command failed";
    app->dirty = true;
}

static volatile pid_t watchdog_child;
static volatile sig_atomic_t watchdog_signal;

#ifdef KV_OTA
/* The supervisor may still be the old binary after the UI execs an update.
 * The durable marker, not the supervisor's own build, identifies the trial. */
static bool rollback_after_crash(unsigned int *build, unsigned *failures)
{
    unsigned int pending;
    if (!read_build_file(OTA_PENDING, &pending)) {
        *failures = 0;
        return false;
    }
    if (*build != pending) {
        *build = pending;
        *failures = 0;
    }
    if (++*failures < OTA_CRASH_LIMIT)
        return false;
    if (!restore_previous()) {
        fprintf(stderr, "kv-app: watchdog: could not roll back build %u\n", pending);
        return false;
    }
    fprintf(stderr, "kv-app: watchdog: rolled back build %u\n", pending);
    *failures = 0;
    return true;
}
#endif

static void watchdog_stop(int sig)
{
    int saved_errno = errno;
    watchdog_signal = sig;
    if (watchdog_child > 0)
        (void)kill(watchdog_child, sig);
    errno = saved_errno;
}

/* Run the app as a child and restart it after a crash. Updates replace ./kv-app in place. */
static int run_watchdog(const char *directory, char **argv)
{
    if (chdir(directory) == -1) {
        perror("kv-app: app directory");
        return 1;
    }
    struct sigaction action = { .sa_handler = watchdog_stop };
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) == -1 || sigaction(SIGTERM, &action, NULL) == -1 ||
        sigaction(SIGHUP, &action, NULL) == -1) {
        perror("kv-app: watchdog signal setup");
        return 1;
    }
    int delay = WATCHDOG_MIN_DELAY;
#ifdef KV_OTA
    unsigned int pending_build = 0, crashes = 0;
    bool rolled_back = false;
#endif
    while (!watchdog_signal) {
        int64_t started = now_ms();
        pid_t child = fork();
        if (child == 0) {
#ifdef KV_OTA
            if (rolled_back)
                (void)setenv(ROLLBACK_ENV, "1", 1);
#endif
            if (setenv(SUPERVISED_ENV, "1", 1) == 0) {
                execv("./kv-app", argv);
                execv("/proc/self/exe", argv);
            }
            _exit(127);
        }
        int status = 0;
        if (child > 0) {
            watchdog_child = child;
            if (watchdog_signal)
                (void)kill(child, watchdog_signal);
            while (waitpid(child, &status, 0) == -1 && errno == EINTR) {}
            watchdog_child = 0;
            if (watchdog_signal)
                break;
            if (WIFEXITED(status) && (WEXITSTATUS(status) == 0 ||
                                      WEXITSTATUS(status) == EXIT_ALREADY_RUNNING))
                return WEXITSTATUS(status);
            if (WIFSIGNALED(status))
                fprintf(stderr, "kv-app: watchdog: app killed by signal %d\n", WTERMSIG(status));
            else
                fprintf(stderr, "kv-app: watchdog: app exited with status %d\n", WEXITSTATUS(status));
            /* Upstart sees a running watchdog even when the UI cannot start. */
            int lock = acquire_display_lock(NULL);
            if (lock >= 0) {
#ifdef KV_OTA
                rolled_back = rollback_after_crash(&pending_build, &crashes);
                if (rolled_back)
                    delay = WATCHDOG_MIN_DELAY;
#endif
                const char *job = getenv("UPSTART_JOB");
                if (job && !strcmp(job, "kindle-calendar") && now_ms() - started < WATCHDOG_STABLE_MS) {
                    char *args[] = {"eips", "1", "2", "Calendar failed. Retrying. Check files and reboot.", NULL};
                    (void)kv_run_eips(args);
                }
                close(lock);
            }
        } else {
            perror("kv-app: watchdog fork");
        }
        if (now_ms() - started >= WATCHDOG_STABLE_MS)
            delay = WATCHDOG_MIN_DELAY;
        fprintf(stderr, "kv-app: watchdog: restarting in %d s\n", delay);
        struct timespec wait = { .tv_sec = delay };
        while (nanosleep(&wait, &wait) == -1 && errno == EINTR && !watchdog_signal) {}
        delay = delay * 2 < WATCHDOG_MAX_DELAY ? delay * 2 : WATCHDOG_MAX_DELAY;
    }
    return 0;
}
#endif

static bool watch_local_clock(const struct app *app)
{
    return !app->settings.remote && (app->view.page == KV_CALENDAR || weather_usage_visible(app) ||
           (app->view.weather_limit_reached && can_fetch(app)));
}

static void update_clock(struct app *app, int64_t now)
{
    time_t previous = app->view.now;
    app->view.now = time(NULL);
    if (!watch_local_clock(app))
        return;
    if (app->next_minute && now < app->next_minute && previous / 60 == app->view.now / 60)
        return;
    struct timespec wall;
    if (clock_gettime(CLOCK_REALTIME, &wall) == 0) {
        app->view.now = wall.tv_sec;
        app->next_minute = now_ms() + (60 - wall.tv_sec % 60) * 1000 - wall.tv_nsec / 1000000;
    } else {
        app->next_minute = now + 60000;
    }
    if (kv_weather_month() != app->view.weather_usage_month)
        load_weather_usage(app);
    if (app->view.page != KV_CALENDAR)
        return;
    int level = kv_battery_level();
    if (level >= 0)
        snprintf(app->device.battery, sizeof(app->device.battery), "%d", level);
    if (app->settings.weather && app->view.weather_ready) {
        struct kv_weather old = app->weather;
        load_weather(app, false);
        if (memcmp(&old, &app->weather, sizeof(old)) != 0)
            app->partial_updates |= KV_UPDATE_LOCAL;
    }
    app->partial_updates |= KV_UPDATE_MINUTE;
}

static void earlier(int64_t *deadline, int64_t next)
{
    if (next > 0 && (*deadline == 0 || next < *deadline))
        *deadline = next;
}

int main(int argc, char **argv)
{
    if ((argc == 2 || argc == 3) && strcmp(argv[1], WEATHER_WORKER_ARG) == 0) {
        if (argc == 3)
            progress_fd = parse_number(argv[2], 3, INT_MAX);
        return kv_download_weather();
    }
    if (argc == 3 && strcmp(argv[1], FETCH_WORKER_ARG) == 0)
        return run_fetch_worker(argv[2]);
#ifdef KV_OTA
    if (argc == 2 && (strcmp(argv[1], CHECK_OTA_WORKER_ARG) == 0 ||
                      strcmp(argv[1], DOWNLOAD_OTA_WORKER_ARG) == 0))
        return run_ota_worker(argv[1]);
#endif
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        usage(stdout);
        return 0;
    }
#if defined(KV_DESKTOP) || !defined(KV_OTA)
    const bool trial = false;
    const char *lock_text = NULL;
#else
    bool trial = argc > 4 && strcmp(argv[1], TRIAL_WORKER_ARG) == 0;
    if (trial) {
        int build = parse_number(argv[2], 1, 999999999);
        char key[65];
        if (build < 0 || (unsigned int)build != kv_app_build() ||
            !public_key_hex(key) || strcmp(key, argv[3]) != 0)
            return 1;
    }
    const char *lock_text = getenv(RESUME_LOCK_ENV);
#endif
    struct options options = {0};
    if (!parse_options(trial ? argc - 3 : argc, trial ? argv + 3 : argv, &options)) {
        usage(stderr);
        return 2;
    }
    bool resumed = lock_text != NULL;
#ifdef KV_OTA
    bool rolled_back = getenv(ROLLBACK_ENV) != NULL;
#endif
#ifdef KV_DESKTOP
    const bool supervised = false;
#else
    /* The watchdog has already entered the app directory. */
    bool supervised = getenv(SUPERVISED_ENV) != NULL;
    (void)unsetenv(SUPERVISED_ENV);
    if (!trial && !resumed && !supervised && !options.no_watchdog)
        return run_watchdog(options.directory, argv);
#endif
    if (!trial && !resumed && !supervised && chdir(options.directory) == -1) {
        perror("kv-app: app directory");
        return 1;
    }
    /* The display and input are shared even when app directories differ. */
    if (!trial) {
        display_lock_fd = acquire_display_lock(lock_text);
#ifdef KV_OTA
        (void)unsetenv(RESUME_LOCK_ENV);
        (void)unsetenv(ROLLBACK_ENV);
#endif
        if (display_lock_fd == -1) {
            bool already_running = !lock_text && errno == EWOULDBLOCK;
            perror("kv-app: could not lock the display");
            return already_running ? EXIT_ALREADY_RUNNING : 1;
        }
#ifdef KV_OTA
        cleanup_ota();
#endif
    }
    int wake_pipe[2];
    if (install_signals(wake_pipe) == -1) {
        perror("kv-app: signal setup");
        return check_startup_failure(resumed, argv);
    }
#ifdef KV_DESKTOP
    struct pollfd devices[] = {
        { .fd = kv_desktop_open(), .events = POLLIN },
        { .fd = -1 },
        { .fd = wake_pipe[0], .events = POLLIN },
        { .fd = -1, .events = POLLIN },
    };
#else
    struct pollfd devices[] = {
        { .fd = open_input(options.keys, "fsr_keypad"), .events = POLLIN },
        { .fd = open_input(options.touch, "cyttsp4_mt"), .events = POLLIN },
        { .fd = wake_pipe[0], .events = POLLIN },
        { .fd = -1, .events = POLLIN },
    };
    struct touch_state touch = { .options = &options };
    if (devices[1].fd >= 0 && !touch_init(&touch, devices[1].fd)) {
        close(devices[1].fd);
        devices[1].fd = -1;
    }
#endif
    if (devices[0].fd == -1 && devices[1].fd == -1)
        return check_startup_failure(resumed, argv);
    struct app app = {
        .settings = kv_load_settings(options.interval), .views.selected = "calendar", .dirty = true,
        .weather_progress = -1,
#ifdef KV_OTA
        .argc = argc, .argv = argv,
#endif
    };
    if (!trial)
        kv_tools_init(&app.tools);
    unsigned flags = kv_config_flags();
    if (!app.settings.source_selected)
        app.settings.remote = flags & KV_REMOTE_READY;
    app.view = (struct kv_view) {
        .page = KV_CALENDAR, .workdir = "/tmp", .battery = app.device.battery,
        .charging = app.device.charging, .wifi = app.device.wifi, .firmware = app.device.firmware,
        .battery_temperature = app.device.battery_temperature, .load_average = app.device.load_average,
        .storage = app.device.storage, .last_sync = app.last_sync, .light = -1, .pressure = -1,
        .settings = &app.settings, .weather = &app.weather, .auth_status = kv_auth_status(),
        .sync_interval_seconds = app.settings.interval_seconds,
        .refresh_mode = app.settings.refresh_mode,
        .full_refresh_minutes = app.settings.full_refresh_minutes,
#ifndef KV_DESKTOP
        .full_refresh = !trial, /* Replace the previous owner's screen contents. */
#endif
        .tools = &app.tools,
        .app_version = kv_app_version(),
#ifdef KV_OTA
        .ota_message = rolled_back ? "UPDATE ROLLED BACK" : resumed ? "UPDATE COMPLETE" : NULL,
#endif
    };
    app.next_full_refresh = next_full_refresh(&app);
#if defined(KV_OTA) && !defined(KV_DESKTOP)
    unsigned int pending;
    if (!trial && read_build_file(OTA_PENDING, &pending)) {
        if (pending == kv_app_build())
            app.confirm_update = -1; /* Start the timer on the first successful draw. */
        else
            (void)clear_pending_update(); /* Interrupted install or manual replacement. */
    }
#endif
    activate_source(&app, flags);
    if (!kv_enable_device(&app.settings)) {
        fprintf(stderr, "kv-app: could not initialize PagePress or restore settings\n");
        if (trial || resumed)
            return check_startup_failure(resumed, argv);
    }
    update_clock(&app, now_ms());
#ifdef KV_OTA
    if (trial)
        return kv_draw(&app.view, NULL) == 0 ? 0 : 1;
#endif
    if (app.settings.remote && !app.has_calendar && !interrupted)
        start_fetch(&app);

    int result = 0;
    while (!interrupted) {
#ifndef KV_DESKTOP
        finish_power_command(&app);
#endif
        finish_fetch(&app);
#ifdef KV_OTA
        finish_ota_worker(&app);
#endif
        (void)idle_expired(&app, now_ms());
        update_clock(&app, now_ms());
        if (app.terminal_redraw && now_ms() >= app.terminal_redraw) {
            app.partial_updates |= KV_UPDATE_INPUT;
            app.terminal_redraw = 0;
        }
        if (finish_countdown(&app, now_ms())) {
            if (app.view.page == KV_TOOLS)
                app.dirty = true;
            else
                app.partial_updates |= KV_UPDATE_NAVIGATION;
        }
        if (app.clean_deadline && now_ms() >= app.clean_deadline) {
            if (kv_draw_clean_frame(&app.clean_frames, app.clean_black) != 0) {
                fprintf(stderr, "kv-app: screen clean refresh failed\n");
                stop_cleaning(&app);
            } else if (app.clean_frames_left > 0 && --app.clean_frames_left == 0) {
                stop_cleaning(&app);
            } else {
                app.clean_black = !app.clean_black;
                app.clean_deadline = now_ms() +
                                     (app.clean_frames_left > 0 ? ALERT_FRAME_MS : CLEAN_FRAME_MS);
            }
        }
        bool trying_candidate = trial_active(&app);
        int64_t now = now_ms();
        bool can_draw = !trying_candidate && !app.clean_deadline && now >= app.draw_retry;
        bool tools_visible = app.view.page == KV_TOOLS && !app.view.auth && !app.view.terminal && can_draw;
        if (tools_visible && kv_tools_active_timer(&app.tools)) {
            int64_t seconds = kv_tools_timer_seconds(&app.tools, now);
            if (seconds != app.view.timer_seconds)
                app.tool_updates |= KV_TOOL_UPDATE_CLOCK;
            app.view.timer_seconds = seconds;
        }
        bool full_refresh_due = app.settings.full_refresh_minutes > 0 && app.ghosted;
        if (can_draw && full_refresh_due && now >= app.next_full_refresh) {
            app.view.full_refresh = true;
            app.dirty = true;
        }
        if (app.dirty && can_draw) {
            if (app.settings.remote && app.view.remote_ready && !app.view.auth &&
                app.view.page != KV_TOOLS && !kv_cache_current()) {
                cancel_fetch(&app);
                activate_source(&app, kv_config_flags());
            }
#ifndef KV_DESKTOP
            if (touch.down)
                touch.canceled = true;
#endif
            app.calendar_links.count = 0;
            struct kv_calendar_links *links = app.settings.remote && !remote_error(&app.view) &&
                                              !app.displayed_queue && !app.view.calendar_detail ?
                                              &app.calendar_links : NULL;
            if (kv_draw(&app.view, links) != 0) {
                fprintf(stderr, "kv-app: display refresh failed\n");
#ifdef KV_OTA
                if (resumed) {
                    /* The first screen of an update failed: return to the previous version. */
                    cancel_fetch(&app);
                    result = check_startup_failure(resumed, argv);
                    break;
                }
#endif
                if (++app.draw_failures >= DRAW_MAX_FAILURES) {
                    result = 1;
                    break;
                }
                app.draw_retry = now_ms() + DRAW_RETRY_MS;
                continue;
            }
            app.draw_failures = 0;
            app.draw_retry = 0;
            app.closing_input = false;
            if (app.view.full_refresh) {
                app.view.full_refresh = false;
                app.ghosted = false;
                app.next_full_refresh = next_full_refresh(&app);
            } else {
                app.ghosted = true;
            }
            resumed = false;
#if defined(KV_OTA) && !defined(KV_DESKTOP)
            if (app.confirm_update < 0)
                app.confirm_update = now_ms() + WATCHDOG_STABLE_MS;
#endif
            app.dirty = false;
            app.tool_updates = 0;
            app.partial_updates = 0;
        } else if (can_draw) {
            if ((app.partial_updates && kv_draw_partial(&app.view, app.partial_updates) != 0) ||
                (tools_visible && app.tool_updates && kv_draw_tools_update(&app.view, app.tool_updates) != 0)) {
                app.dirty = true;
                continue;
            }
            if (app.partial_updates || (tools_visible && app.tool_updates))
                app.ghosted = true;
            app.partial_updates = 0;
            app.tool_updates = 0;
        }
        now = now_ms();
        if (app.fetcher <= 0 && !app.view.power_busy && !ota_running(&app) && now >= app.next_fetch)
            start_fetch(&app);
        if (can_draw && (app.dirty || app.partial_updates))
            continue;
        int64_t deadline = app.fetcher > 0 ? app.fetch_deadline :
#ifdef KV_OTA
                           app.ota_worker > 0 ? app.ota_deadline :
#endif
                           !app.view.power_busy && can_fetch(&app) ? app.next_fetch : 0;
        earlier(&deadline, app.queue_expires);
#if defined(KV_OTA) && !defined(KV_DESKTOP)
        if (app.confirm_update > 0 && now >= app.confirm_update) {
            app.confirm_update = clear_pending_update() ? 0 : now + 60000;
        }
        earlier(&deadline, app.confirm_update);
#endif
        earlier(&deadline, app.clean_deadline);
#ifndef KV_DESKTOP
        earlier(&deadline, app.pagepress.deadline);
#endif
        earlier(&deadline, app.draw_retry);
        earlier(&deadline, app.idle_deadline);
        earlier(&deadline, app.terminal_redraw);
        if (watch_local_clock(&app))
            earlier(&deadline, app.next_minute);
        full_refresh_due = app.settings.full_refresh_minutes > 0 && app.ghosted;
        if (can_draw && full_refresh_due)
            earlier(&deadline, app.next_full_refresh);
        earlier(&deadline, kv_tools_deadline(&app.tools, now, tools_visible));
        int64_t remaining = deadline - now_ms();
        int timeout = deadline == 0 ? -1 : remaining > 0 ? (int)remaining : 0;
#ifdef KV_DESKTOP
        if (kv_desktop_has_events())
            timeout = 0;
#endif
        struct pollfd *polled = trying_candidate ? devices + 2 : devices;
        devices[3].fd = app.view.terminal ? app.terminal.fd : -1;
        if (poll(polled, trying_candidate ? 1 : 4, timeout) == -1) {
            if (errno == EINTR)
                continue;
            perror("kv-app: input poll");
            result = 1;
            break;
        }
        if (devices[2].revents) {
            char discarded[64];
            (void)read(devices[2].fd, discarded, sizeof(discarded));
        }
        if (trying_candidate)
            continue;
        if (app.view.terminal && (devices[3].revents || devices[2].revents)) {
            if (!kv_terminal_read(&app.terminal))
                close_input(&app);
            else if (!app.terminal_redraw && devices[3].revents)
                app.terminal_redraw = now_ms() + 180;
        }
#ifdef KV_DESKTOP
        if ((devices[0].revents & (POLLERR | POLLHUP | POLLNVAL)) ||
            !desktop_input_ready(&app, options.trace_touch)) {
            fprintf(stderr, "kv-app-desktop: X11 display or input failed\n");
            result = 1;
            break;
        }
#else
        bool was_locked = app.view.calendar_locked;
        if (!interrupted && devices[0].revents) {
            if (touch.down)
                touch.canceled = true;
            input_ready(&app, &devices[0], NULL, false);
        }
        if (!interrupted && app.pagepress.deadline && now_ms() >= app.pagepress.deadline)
            finish_pagepress_sequence(&app);
        bool ignore_taps = was_locked || app.view.calendar_locked;
        if (ignore_taps && touch.down)
            touch.canceled = true;
        if (!interrupted && devices[1].revents)
            input_ready(&app, &devices[1], &touch, ignore_taps);
        if (app.clean_deadline && devices[0].fd == -1)
            stop_cleaning(&app);
#endif
        if (app.queue_expires > 0 && now_ms() >= app.queue_expires) {
            app.queue_expires = 0;
            if (app.fetcher > 0)
                app.fetch_pending = true;
            else
                app.next_fetch = 0;
            refresh_calendar_display(&app);
        }
        if (devices[0].fd == -1 && devices[1].fd == -1) {
            result = 1;
            break;
        }
    }
    kv_clear_clean_frames(&app.clean_frames);
    close_input(&app);
    cancel_fetch(&app);
#ifdef KV_OTA
    if (app.ota_worker > 0) {
        (void)kill(-app.ota_worker, SIGKILL);
        while (waitpid(app.ota_worker, NULL, 0) == -1 && errno == EINTR) {}
    }
#endif
#ifdef KV_DESKTOP
    kv_desktop_close();
#endif
#ifdef KV_OTA
    cleanup_ota();
#endif
    return result;
}
