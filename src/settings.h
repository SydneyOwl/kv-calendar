#ifndef KV_SETTINGS_H
#define KV_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

enum {
    KV_DEFAULT_INTERVAL = 60,
    KV_MIN_INTERVAL = 15,
    KV_MAX_INTERVAL = 86400,
    KV_MAX_LIGHT = 24,
    KV_MAX_PRESSURE = 2,
    KV_DEFAULT_FULL_REFRESH = 60,
    KV_MAX_FULL_REFRESH = 1440,
    KV_DEFAULT_WEATHER_MONTHLY_LIMIT = 10000,
    KV_MAX_WEATHER_MONTHLY_LIMIT = 999999999,
    KV_ZONE_MIN = -720,
    KV_ZONE_MAX = 840,
    KV_ZONE_DEVICE = 1440,
};

enum kv_refresh_mode {
    KV_REFRESH_GC16,
    KV_REFRESH_GL16,
    KV_REFRESH_DU,
    KV_REFRESH_MODE_COUNT,
};

struct kv_settings {
    bool remote, source_selected;
    bool h12, sunday, weather, fahrenheit;
    int utc_offset_minutes, weather_minutes;
    int weather_monthly_limit; /* 0 is unlimited. */
    int interval_seconds;
    int light;
    int pressure;
    enum kv_refresh_mode refresh_mode;
    int full_refresh_minutes; /* 0 disables the periodic full GC16 refresh. */
};

const char *kv_refresh_mode_name(enum kv_refresh_mode mode);
struct kv_settings kv_load_settings(int default_interval);
bool kv_save_settings(const struct kv_settings *settings);
uint32_t kv_weather_month(void); /* YYYYMM in device time, or 0 on failure. */
uint32_t kv_weather_monthly_limit(void);

#endif
