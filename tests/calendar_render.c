/* Compare the retained frame after each minute tick against a full render. */
#define KV_DESKTOP 1
#include "../src/ui.c"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); exit(1); } } while (0)

int kv_desktop_show_png(const char *path, int x, int y, int width, int height)
{
    CHECK(access(path, R_OK) == 0);
    CHECK(x >= 0 && y >= 0 && x + width <= KV_WIDTH && y + height <= KV_HEIGHT);
    return 0;
}

static void check_tick(struct kv_view *view, int height)
{
    CHECK(kv_draw(view, NULL) == 0);
    view->now += 60;
    view->battery = "89";
    CHECK(local_minute_height(view, previous_frame_time) == height);
    CHECK(kv_draw_partial(view, KV_UPDATE_MINUTE) == 0);
    struct surface expected;
    CHECK(create_surface(&expected, 0, KV_HEIGHT, view->refresh_mode));
    draw_page(&expected, view, false);
    CHECK(memcmp(expected.rows, previous_frame, SCANLINE * KV_HEIGHT) == 0);
    free(expected.rows);
}

int main(void)
{
    struct kv_tools tools = {0};
    struct kv_settings settings = {.weather = true, .weather_minutes = 30, .utc_offset_minutes = 480};
    struct kv_weather weather = {.condition = "Cloudy", .attribution = "QWeather"};
    const time_t noon = 20000 * 86400LL + 4 * 3600;
    for (int h12 = 0; h12 <= 1; ++h12) {
        settings.h12 = h12;
        struct kv_view view = {
            .workdir = "/tmp", .page = KV_CALENDAR, .settings = &settings,
            .tools = &tools, .weather = &weather, .now = noon - 60, .battery = "90",
        };
        check_tick(&view, 448);
        view.weather_ready = true;
        view.now = weather.updated_at = noon - 60;
        check_tick(&view, 352);
        view.sources_open = true;
        check_tick(&view, 352);
        view.sources_open = false;
        view.now = weather.updated_at + 1800;
        check_tick(&view, KV_HEIGHT);
        view.now = noon + 12 * 3600 - 60;
        check_tick(&view, KV_HEIGHT);
    }
    replace_frame(NULL);
    puts("Minute and full renders match");
    return 0;
}
