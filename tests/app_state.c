/* Exercise the app's state transitions without opening any device or network.
 * Compile with function sections and dead-code elimination (see build.zig). */
#define KV_OTA 1
#define main kv_app_main
#include "../src/kv.c"
#undef main

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); exit(1); } } while (0)

static void write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    CHECK(file && fputs(text, file) >= 0 && fclose(file) == 0);
}

static void test_rollback(void)
{
    unsigned build = 0, failures = 0;
    write_text("kv-app", "1\n");
    CHECK(save_previous());
    write_text("kv-app", "2\n");
    write_text(OTA_PENDING, "2\n");
    cleanup_ota();
    CHECK(!rollback_after_crash(&build, &failures) && failures == 1);
    CHECK(!rollback_after_crash(&build, &failures) && failures == 2);
    CHECK(rollback_after_crash(&build, &failures));
    CHECK(read_build_file("kv-app", &build) && build == 1);
    CHECK(access(OTA_PENDING, F_OK) < 0 && errno == ENOENT);

    CHECK(save_previous());
    write_text("kv-app", "3\n");
    write_text(OTA_PENDING, "3\n");
    CHECK(!rollback_after_crash(&build, &failures));
    CHECK(clear_pending_update());
    for (int i = 0; i < 4; ++i)
        CHECK(!rollback_after_crash(&build, &failures));
    CHECK(read_build_file("kv-app", &build) && build == 3);
    CHECK(unlink("kv-app") == 0 && unlink(OTA_BACKUP) == 0);
}

static void test_queue_navigation(void)
{
    struct app app = {
        .view = {.page = KV_CALENDAR, .remote_ready = true},
        .settings.remote = true, .displayed_queue = true,
        .views = {.count = 2, .selected = "calendar", .ids = {"calendar", "sensor-AABBCCDDEEFF"}},
        .next_fetch = 1234,
    };
    change_calendar_view(&app, 1);
    CHECK(!strcmp(app.views.selected, "calendar") && app.next_fetch == 1234);
    app.displayed_queue = false;
    change_calendar_view(&app, 1);
    CHECK(app.view.calendar_detail && app.next_fetch == 0);
    app.displayed_queue = true;
    change_calendar_view(&app, -1);
    CHECK(!strcmp(app.views.selected, "sensor-AABBCCDDEEFF"));
}

static void test_backoff(void)
{
    struct app app = {.settings = {.remote = true, .interval_seconds = 60}, .sync_failures = 4};
    const int64_t last = 123456;
    app.next_fetch = last + sync_delay_ms(&app);
    adjust_interval(&app, false);
    CHECK(app.settings.interval_seconds == 30 && app.next_fetch == last + 480000);
    app.sync_failures = 12;
    app.next_fetch = last + sync_delay_ms(&app);
    adjust_interval(&app, true);
    CHECK(app.next_fetch == last + SYNC_BACKOFF_MAX_MS);
    app.next_fetch = 0;
    adjust_interval(&app, true);
    CHECK(app.next_fetch == 0);
    CHECK(unlink("prefs.dat") == 0);
}

static void test_chart_refresh(void)
{
    struct app app = {
        .view = {.page = KV_CALENDAR, .calendar_detail = true, .calendar_path = "chart.png"},
        .fetcher = 42,
    };
    update_chart_loading(&app);
    CHECK(!app.view.chart_loading && !app.dirty);
    app.view.calendar_path = NULL;
    update_chart_loading(&app);
    CHECK(app.view.chart_loading && app.dirty);
    app.view.calendar_path = "chart.png";
    app.dirty = false;
    update_chart_loading(&app);
    CHECK(!app.view.chart_loading && app.dirty);
}

int main(void)
{
    char temp[] = "/tmp/kv-state.XXXXXX";
    CHECK(mkdtemp(temp) && chdir(temp) == 0);
    test_rollback();
    test_queue_navigation();
    test_backoff();
    test_chart_refresh();
    CHECK(chdir("/") == 0 && rmdir(temp) == 0);
    puts("App state tests passed");
    return 0;
}
