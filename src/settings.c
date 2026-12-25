#define _GNU_SOURCE

#include "settings.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SETTINGS_PATH "prefs.dat"

const char *kv_refresh_mode_name(enum kv_refresh_mode mode)
{
    static const char *const names[KV_REFRESH_MODE_COUNT] = {
        [KV_REFRESH_GC16] = "gc16",
        [KV_REFRESH_GL16] = "gl16",
        [KV_REFRESH_DU] = "du",
    };
    return names[mode];
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        ++text;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1]))
        --end;
    *end = '\0';
    return text;
}

struct kv_settings kv_load_settings(int default_interval)
{
    struct kv_settings settings = {
        .weather = true, .weather_minutes = 30, .utc_offset_minutes = KV_ZONE_DEVICE,
        .weather_monthly_limit = KV_DEFAULT_WEATHER_MONTHLY_LIMIT,
        .interval_seconds = default_interval, .light = -1, .pressure = -1,
        .refresh_mode = KV_REFRESH_GC16, .full_refresh_minutes = KV_DEFAULT_FULL_REFRESH,
    };
    int fd = open(SETTINGS_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd == -1)
        return settings;

    struct stat info;
    FILE *file = NULL;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode))
        file = fdopen(fd, "r");
    if (!file) {
        close(fd);
        return settings;
    }

    char contents[4097];
    size_t size = fread(contents, 1, sizeof(contents), file);
    bool ok = !ferror(file) && size < sizeof(contents) && !memchr(contents, '\0', size);
    fclose(file);
    if (!ok)
        return settings;
    contents[size] = '\0';

    char *next;
    for (char *line = strtok_r(contents, "\n", &next); line; line = strtok_r(NULL, "\n", &next)) {
        char *name = trim(line);
        char *equals = strchr(name, '=');
        if (*name == '#' || !equals)
            continue;
        *equals = '\0';
        name = trim(name);

        char *start = trim(equals + 1);
        if (strcmp(name, "source") == 0) {
            if (strcmp(start, "local") == 0 || strcmp(start, "remote") == 0) {
                settings.source_selected = true;
                settings.remote = strcmp(start, "remote") == 0;
            }
            continue;
        }
        if (strcmp(name, "refresh_mode") == 0) {
            for (enum kv_refresh_mode mode = KV_REFRESH_GC16; mode < KV_REFRESH_MODE_COUNT; ++mode) {
                if (strcmp(start, kv_refresh_mode_name(mode)) == 0) {
                    settings.refresh_mode = mode;
                    break;
                }
            }
            continue;
        }
        char *end;
        long value = strtol(start, &end, 10);
        if (start == end || *end)
            continue;
        if (value == 0 || value == 1) {
            if (strcmp(name, "h12") == 0)
                settings.h12 = value;
            if (strcmp(name, "sunday") == 0)
                settings.sunday = value;
            if (strcmp(name, "weather") == 0)
                settings.weather = value;
            if (strcmp(name, "fahrenheit") == 0)
                settings.fahrenheit = value;
        }
        if (strcmp(name, "weather_minutes") == 0 &&
            (value == 15 || value == 30 || value == 60 || value == 120))
            settings.weather_minutes = (int)value;
        if (strcmp(name, "weather_monthly_limit") == 0 && value >= 0 && value <= KV_MAX_WEATHER_MONTHLY_LIMIT)
            settings.weather_monthly_limit = (int)value;
        if (strcmp(name, "utc_offset_minutes") == 0 &&
            value >= KV_ZONE_MIN && value <= KV_ZONE_MAX && value % 15 == 0)
            settings.utc_offset_minutes = (int)value;

        if (strcmp(name, "interval_seconds") == 0 && value >= KV_MIN_INTERVAL && value <= KV_MAX_INTERVAL)
            settings.interval_seconds = (int)value;
        if (strcmp(name, "light") == 0 && value >= 0 && value <= KV_MAX_LIGHT)
            settings.light = (int)value;
        if (strcmp(name, "pressure") == 0 && value >= 0 && value <= KV_MAX_PRESSURE)
            settings.pressure = (int)value;
        if (strcmp(name, "full_refresh_minutes") == 0 && value >= 0 && value <= KV_MAX_FULL_REFRESH)
            settings.full_refresh_minutes = (int)value;
    }
    return settings;
}

bool kv_save_settings(const struct kv_settings *settings)
{
    char temporary[] = "." SETTINGS_PATH ".XXXXXX";
    int fd = mkstemp(temporary);
    if (fd == -1)
        return false;
    FILE *file = fdopen(fd, "w");
    bool ok = false;
    if (file) {
        ok = fprintf(file, "interval_seconds=%d\n", settings->interval_seconds) >= 0 &&
             (!settings->source_selected ||
              fprintf(file, "source=%s\n", settings->remote ? "remote" : "local") >= 0) &&
             fprintf(file, "h12=%d\nsunday=%d\nweather=%d\nfahrenheit=%d\nweather_minutes=%d\n",
                     settings->h12, settings->sunday, settings->weather, settings->fahrenheit,
                     settings->weather_minutes) >= 0 &&
             fprintf(file, "weather_monthly_limit=%d\n", settings->weather_monthly_limit) >= 0 &&
             (settings->utc_offset_minutes == KV_ZONE_DEVICE ||
              fprintf(file, "utc_offset_minutes=%d\n", settings->utc_offset_minutes) >= 0) &&
             (settings->light < 0 || fprintf(file, "light=%d\n", settings->light) >= 0) &&
             (settings->pressure < 0 || fprintf(file, "pressure=%d\n", settings->pressure) >= 0) &&
             fprintf(file, "refresh_mode=%s\n", kv_refresh_mode_name(settings->refresh_mode)) >= 0 &&
             fprintf(file, "full_refresh_minutes=%d\n", settings->full_refresh_minutes) >= 0 &&
             fflush(file) == 0 && fsync(fd) == 0;
        ok = fclose(file) == 0 && ok;
    } else {
        close(fd);
    }
    if (ok && rename(temporary, SETTINGS_PATH) == 0)
        return true;
    unlink(temporary);
    return false;
}

uint32_t kv_weather_month(void)
{
    time_t now = time(NULL);
    struct tm local;
    if (now == (time_t)-1 || !localtime_r(&now, &local))
        return 0;
    int64_t year = 1900LL + local.tm_year;
    if (year < 1 || year > 9999)
        return 0;
    return (uint32_t)(year * 100 + local.tm_mon + 1);
}

uint32_t kv_weather_monthly_limit(void)
{
    return (uint32_t)kv_load_settings(KV_DEFAULT_INTERVAL).weather_monthly_limit;
}
