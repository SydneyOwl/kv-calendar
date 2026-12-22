#ifndef KV_DESKTOP_H
#define KV_DESKTOP_H

#include <stdbool.h>

struct kv_tool_input;
struct kv_view;

enum kv_desktop_action {
    KV_DESKTOP_NONE,
    KV_DESKTOP_TAP,
    KV_DESKTOP_PREVIOUS,
    KV_DESKTOP_NEXT,
    KV_DESKTOP_TOOL_INPUT,
    KV_DESKTOP_ESCAPE,
    KV_DESKTOP_CLOSE,
    KV_DESKTOP_ERROR,
};

int kv_desktop_open(void);
void kv_desktop_close(void);
int kv_desktop_show_png(const char *path, int left, int top, int width, int height);
bool kv_desktop_has_events(void);
enum kv_desktop_action kv_desktop_next_event(const struct kv_view *view, int *x, int *y,
                                             struct kv_tool_input *tool_input);

#endif
