#ifndef KV_WEATHER_H
#define KV_WEATHER_H

#include <stdbool.h>
#include <stdint.h>

enum { KV_WEATHER_USAGE_ERROR = 5 };

/* Temperatures in Celsius, wind in km/h. Negative pop/aqi = unavailable.
 * Sunrise/sunset are local minutes after midnight or -1. daily_at is
 * cleared by kv_weather_read if the location has rolled to another date. */
struct kv_weather {
    int64_t updated_at, hourly_at, air_at, daily_at;
    int temp, feels, high, low, humidity, wind_speed, pop, aqi;
    int sunrise, sunset, icon;
    char condition[64], wind_dir[32], attribution[512];
    /* Optional labels from the selected index. Fall back to numeric aqi. */
    char aqi_display[32], aqi_category[64];
    bool hourly_stale, air_stale, daily_stale;
};

/* Run in worker. Exit 0 = success, 1 = error,
 * 3 = authentication failed, 4 = partial update, 5 = usage could not be recorded. */
int kv_download_weather(void);
/* Worker callbacks. Only static endpoint names and error names cross this boundary. */
void kv_weather_log_start(const char *endpoint);
void kv_weather_log_status(int http);
void kv_weather_log_end(const char *error);
/* Drop the parsed forecast after a source change or cache replacement. */
void kv_weather_clear(void);
/* Recompute rolling rain, day and freshness from the retained forecast. */
bool kv_weather_read(struct kv_weather *out);
bool kv_weather_usage_read(uint32_t month, uint32_t *attempts);

#endif
