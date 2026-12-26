#ifndef KV_UI_H
#define KV_UI_H

#include <stddef.h>
#include <time.h>

#include "settings.h"
#include "tools.h"
#include "weather.h"

enum { KV_WIDTH = 1072, KV_HEIGHT = 1448, KV_NAV_Y = 1392, KV_TAP_SLOP = 64 };
enum { KV_VIEW_ID_SIZE = 20, KV_MAX_VIEWS = 64 };

struct kv_calendar_link {
    int left, top, right, bottom;
    char view_id[KV_VIEW_ID_SIZE];
};

struct kv_calendar_links {
    size_t count;
    struct kv_calendar_link entries[KV_MAX_VIEWS - 1];
};

enum kv_page {
    KV_CALENDAR,
    KV_DEVICE,
    KV_SETTINGS,
    KV_TOOLS,
    KV_PAGE_COUNT,
};

enum kv_settings_tab { KV_TAB_CALENDAR, KV_TAB_HARDWARE, KV_TAB_SECURITY };

enum kv_calendar_settings_page {
    KV_CALENDAR_SETTINGS_MAIN,
    KV_CALENDAR_SETTINGS_ZONE,
    KV_CALENDAR_SETTINGS_WEATHER_USAGE,
    KV_CALENDAR_SETTINGS_WEATHER_LIMIT,
};

enum kv_action {
    KV_NONE,
    KV_GO_CALENDAR,
    KV_GO_DEVICE,
    KV_GO_SETTINGS,
    KV_GO_TOOLS,
    KV_SYNC,
#ifdef KV_OTA
    KV_CHECK_OTA,
    KV_DOWNLOAD_OTA,
#endif
    KV_LIGHT_DOWN,
    KV_LIGHT_UP,
    KV_PRESSURE_LIGHT,
    KV_PRESSURE_MEDIUM,
    KV_PRESSURE_FIRM,
    KV_INTERVAL_DOWN,
    KV_INTERVAL_UP,
    KV_CLEAN_SCREEN,
    KV_SET_REFRESH_GC16,
    KV_SET_REFRESH_GL16,
    KV_SET_REFRESH_DU,
    KV_FULL_REFRESH_DOWN,
    KV_FULL_REFRESH_UP,
    KV_SHOW_CALENDAR,
    KV_SHOW_HARDWARE,
    KV_SHOW_SECURITY,
    KV_SOURCE_LOCAL,
    KV_SOURCE_REMOTE,
    KV_TIME_24,
    KV_TIME_12,
    KV_ZONE_OPEN,
    KV_ZONE_CLOSE,
    KV_ZONE_RESET,
    KV_ZONE_DOWN,
    KV_ZONE_UP,
    KV_WEEK_MONDAY,
    KV_WEEK_SUNDAY,
    KV_WEATHER_OFF,
    KV_WEATHER_ON,
    KV_UNIT_C,
    KV_UNIT_F,
    KV_WEATHER_15,
    KV_WEATHER_30,
    KV_WEATHER_60,
    KV_WEATHER_120,
    KV_WEATHER_USAGE_OPEN,
    KV_WEATHER_USAGE_CLOSE,
    KV_WEATHER_LIMIT_EDIT,
    KV_WEATHER_LIMIT_CANCEL,
    KV_WEATHER_LIMIT_SAVE,
    KV_WEATHER_LIMIT_UNLIMITED,
    KV_PASSWORD_SET,
    KV_PASSWORD_REMOVE,
    KV_PASSWORD_LOCK,
    KV_OPEN_TERMINAL,
    KV_TOGGLE_SOURCES,
    KV_POWER_OFF,
    KV_POWER_REBOOT,
    KV_POWER_CANCEL,
    KV_POWER_CONFIRM,
};

struct kv_view {
    enum kv_page page;
    enum kv_action power_prompt;
    const char *calendar_path;
    const char *workdir;
    const char *battery;
    const char *charging;
    const char *battery_temperature;
    const char *load_average;
    const char *wifi;
    const char *last_sync;
    const char *app_version;
    const char *firmware;
    const char *storage;
    const char *message;
    const char *power_message;
    const struct kv_tools *tools;
    const struct kv_settings *settings;
    const struct kv_weather *weather;
    const struct kv_auth *auth; /* Present only during password entry. */
    const struct kv_terminal *terminal; /* Present only during a session. */
    enum kv_settings_tab tab;
    enum kv_calendar_settings_page calendar_settings;
    time_t now;
    int auth_status;
    bool unlocked, sources_open;
    bool remote_ready, weather_ready;
    int weather_error; /* Whole worker result, independent of observation age. */
    uint32_t weather_usage_month, weather_attempts;
    int weather_limit_input;
    bool weather_usage_available, weather_limit_reached;
    bool server_unavailable, auth_failed;
    int64_t timer_seconds;
    int light;
    int pressure;
    int sync_interval_seconds;
    enum kv_refresh_mode refresh_mode;
    int full_refresh_minutes;
    bool syncing;
    bool calendar_offline;
    bool power_busy;
#ifdef KV_OTA
    const char *ota_message;
    bool ota_ready;
    bool ota_busy;
    bool ota_enabled;
    bool ota_available;
#endif
    bool calendar_detail;
    bool calendar_locked;
    bool chart_loading;
    bool full_refresh; /* Redraw the whole page with a flashing GC16 update to clear ghosting. */
};

struct kv_clean_frames {
    char *paths[2];
};

enum kv_partial_update {
    KV_UPDATE_NAVIGATION = 1 << 0,
    KV_UPDATE_DEVICE_SYNC = 1 << 1,
    KV_UPDATE_LOCAL = 1 << 2, /* Repaint changed clock/date/weather/battery only. */
    KV_UPDATE_INPUT = 1 << 3, /* Password or terminal. */
    KV_UPDATE_MINUTE = 1 << 4, /* Only wall time and battery may have changed. */
};

int kv_draw(struct kv_view *view, struct kv_calendar_links *links);
int kv_draw_partial(const struct kv_view *view, unsigned updates);
int kv_draw_tools_update(const struct kv_view *view, unsigned updates);
int kv_draw_clean_frame(struct kv_clean_frames *frames, bool black);
void kv_clear_clean_frames(struct kv_clean_frames *frames);
enum kv_action kv_hit(const struct kv_view *view, int x, int y);
struct kv_tool_input kv_keyboard_hit(const struct kv_view *view, int x, int y);
struct kv_tool_input kv_numeric_key(int x, int y);
struct kv_tool_input kv_tools_hit(const struct kv_tools *tools, int x, int y);
const char *kv_calendar_link_at(const struct kv_calendar_links *links, int x, int y);

#endif
