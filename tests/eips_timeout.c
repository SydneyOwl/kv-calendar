/* Linux, from the project root:
 * zig cc -std=c11 -O2 -Isrc tests/eips_timeout.c src/{ui,device,settings,paint,calendar,weather_icons,tools,qr,terminal}.c -o /tmp/test-eips
 * /tmp/test-eips
 */
#define _GNU_SOURCE
#include "ui.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); return 1; } } while (0)

static void wake_up(int sig)
{
    (void)sig;
}

int main(int argc, char **argv)
{
    /* The child executes this same binary through an isolated PATH. */
    if (argc > 1) {
        CHECK(argc >= 5 && !strcmp(argv[1], "-g"));
        if (!strcmp(argv[2], "hang.png"))
            for (;;) pause();
        return !strcmp(argv[2], "invalid.png");
    }

    char temp[] = "/tmp/kv-eips.XXXXXX";
    CHECK(mkdtemp(temp) && chdir(temp) == 0);
    CHECK(symlink("/proc/self/exe", "eips") == 0 && setenv("PATH", temp, 1) == 0);
    struct sigaction action = {.sa_handler = wake_up};
    sigemptyset(&action.sa_mask);
    CHECK(sigaction(SIGCHLD, &action, NULL) == 0);
    alarm(20);
    struct kv_settings settings = {.remote = true};
    struct kv_tools tools = {0};
    struct kv_view view = {
        .page = KV_CALENDAR, .remote_ready = true, .calendar_path = "hang.png",
        .workdir = temp, .settings = &settings, .tools = &tools,
    };

    pid_t other = fork();
    CHECK(other >= 0);
    if (!other)
        _exit(42);
    struct timespec start, end;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    CHECK(kv_draw(&view, NULL) != 0 && view.calendar_path != NULL);
    CHECK(clock_gettime(CLOCK_MONOTONIC, &end) == 0);
    double elapsed = end.tv_sec - start.tv_sec + (end.tv_nsec - start.tv_nsec) / 1e9;
    CHECK(elapsed >= 9.9 && elapsed < 15);
    int status;
    CHECK(waitpid(other, &status, 0) == other && WIFEXITED(status) && WEXITSTATUS(status) == 42);
    CHECK(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);

    view.calendar_path = "valid.png";
    CHECK(kv_draw(&view, NULL) == 0 && view.calendar_path != NULL);
    view.calendar_path = "invalid.png";
    CHECK(kv_draw(&view, NULL) == 0 && view.calendar_path == NULL);
    CHECK(unlink("eips") == 0 && chdir("/") == 0 && rmdir(temp) == 0);
    printf("eips timeout after %.3f s, child reaped, redraw and fallback passed\n", elapsed);
    return 0;
}
