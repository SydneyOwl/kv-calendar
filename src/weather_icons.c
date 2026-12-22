#include "weather_icons.h"

/* tools/make-weather-icons.cjs emits a signed LE16 code and 4-bit alpha bitmap
 * for each icon, followed by the QWeather and Bootstrap license notices. */
enum { SIDE = 88, STRIDE = 2 + SIDE * SIDE / 2, ICONS = 62 + 3 };
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
static const uint8_t atlas[] = {
#embed "../assets/weather-icons.bin"
};
#pragma clang diagnostic pop
_Static_assert(sizeof(atlas) >= STRIDE * ICONS, "Incomplete weather icon atlas");

static const uint8_t *lookup(int code)
{
    for (int i = 0; i < ICONS; ++i) {
        const uint8_t *p = atlas + i * STRIDE;
        if ((int16_t)(p[0] | p[1] << 8) == code)
            return p + 2;
    }
    return atlas + 2; /* QWeather 999 (unknown) */
}

static int alpha(const uint8_t *src, int x, int y)
{
    uint8_t pair = src[y * (SIDE / 2) + x / 2];
    return x & 1 ? pair & 15 : pair >> 4;
}

/* Sample at pixel centers in 8.8 fixed point. */
static int coordinate(int pos, int size)
{
    int n = (2 * pos + 1) * SIDE * 128 / size - 128;
    if (n < 0)
        return 0;
    return n > (SIDE - 1) * 256 ? (SIDE - 1) * 256 : n;
}

void weather_icon(struct surface *s, int code, struct rect bounds)
{
    int size = bounds.width < bounds.height ? bounds.width : bounds.height;
    int x = bounds.x + (bounds.width - size) / 2;
    int y = bounds.y + (bounds.height - size) / 2;
    if (size <= 0 || y >= s->top + s->height || y + size <= s->top)
        return;
    const uint8_t *src = lookup(code);
    for (int row = 0; row < size; ++row) {
        int dy = y + row - s->top;
        if (dy < 0 || dy >= s->height)
            continue;
        uint8_t *dst = s->rows + dy * SCANLINE + 1;
        int v = coordinate(row, size), fy = v & 255;
        int y0 = v >> 8, y1 = y0 + (fy != 0);
        for (int col = 0; col < size; ++col) {
            int dx = x + col;
            if (dx < 0 || dx >= KV_WIDTH)
                continue;
            int u = coordinate(col, size), fx = u & 255;
            int x0 = u >> 8, x1 = x0 + (fx != 0);
            int a = alpha(src, x0, y0) * (256 - fx) + alpha(src, x1, y0) * fx;
            int b = alpha(src, x0, y1) * (256 - fx) + alpha(src, x1, y1) * fx;
            int coverage = (a * (256 - fy) + b * fy + 32768) >> 16;
            if (s->monochrome)
                coverage = coverage < 6 ? 0 : 15;
            dst[dx] = dst[dx] * (15 - coverage) / 15;
        }
    }
}
