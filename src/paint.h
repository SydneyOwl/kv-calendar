#ifndef KV_PAINT_H
#define KV_PAINT_H

#include "ui.h"

enum {
    INK = 0, MUTED = 76, RULE = 165, PANEL = 240, PAPER = 255,
    MARGIN = 60, BODY_WIDTH = KV_WIDTH - 2 * MARGIN,
    NAV_HEIGHT = KV_HEIGHT - KV_NAV_Y, SCANLINE = KV_WIDTH + 1,
};

struct rect { int x, y, width, height; };

static inline bool contains(struct rect rect, int x, int y)
{
    return x >= rect.x && x < rect.x + rect.width &&
           y >= rect.y && y < rect.y + rect.height;
}

struct surface {
    uint8_t *rows;
    int top, height;
    bool monochrome;
};

enum alignment { LEFT, CENTER, RIGHT };
void fill(struct surface *s, struct rect box, uint8_t gray);
void disk(struct surface *s, int x, int y, int radius, uint8_t gray);
void line(struct surface *s, int x, int y, int end_x, int end_y, int thickness);
void label(struct surface *s, struct rect box, const char *text, int size,
           uint8_t gray, bool bold, enum alignment align);
int measure(const char *text, int size, bool bold);
size_t line_length(const char *text, int width, int size, bool bold, bool whole_words);
void battery(struct surface *s, const struct kv_view *view, int y);
void draw_local(struct surface *s, const struct kv_view *view);
int local_minute_height(const struct kv_view *view, time_t previous);
enum kv_action local_hit(const struct kv_view *view, int x, int y);
void zone_name(char *out, size_t size, int minutes);

#endif
