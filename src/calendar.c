#define _GNU_SOURCE
#include "paint.h"
#include "weather_icons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const months[] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December",
};
static const char *const weekdays[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};

static struct tm display_time(time_t now, int offset)
{
    struct tm tm = {0};
    if (offset == KV_ZONE_DEVICE)
        localtime_r(&now, &tm);
    else {
        now += offset * 60;
        gmtime_r(&now, &tm);
    }
    return tm;
}

void zone_name(char *out, size_t size, int minutes)
{
    snprintf(out, size, "UTC%c%02d:%02d", minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60);
}

static void label_time(char *out, size_t size, int minutes, bool h12)
{
    if (minutes < 0) {
        snprintf(out, size, "--");
        return;
    }
    int hour = minutes / 60;
    if (h12)
        snprintf(out, size, "%d:%02d %s", (hour + 11) % 12 + 1, minutes % 60, hour >= 12 ? "PM" : "AM");
    else
        snprintf(out, size, "%02d:%02d", hour, minutes % 60);
}

static void month_grid(struct surface *s, const struct tm *tm, int top, bool sunday)
{
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int year = tm->tm_year + 1900;
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    int count = days[tm->tm_mon] + (tm->tm_mon == 1 && leap);
    int first = (tm->tm_wday - tm->tm_mday + 1 + 35 - !sunday) % 7;
    int rows = (first + count + 6) / 7;
    int extra = 832 - top;
    int header = 100 + extra / 6, weekdays_h = 64 + extra / 12;
    char title[48], week[24];
    snprintf(title, sizeof(title), "%s %d", months[tm->tm_mon], year);
    strftime(week, sizeof(week), "Week %V", tm);
    fill(s, (struct rect){MARGIN, top, BODY_WIDTH, 4}, INK);
    struct rect row = {MARGIN, top, BODY_WIDTH, header};
    label(s, row, title, 43 + extra / 35, INK, true, LEFT);
    label(s, row, week, 32 + extra / 45, MUTED, false, RIGHT);
    top += header;
    int col = BODY_WIDTH / 7;
    for (int i = 0; i < 7; ++i) {
        int day = (i + !sunday) % 7;
        char name[4];
        snprintf(name, sizeof(name), "%.3s", weekdays[day]);
        bool active = day == tm->tm_wday;
        label(s, (struct rect){MARGIN + i * col, top, col, weekdays_h},
              name, 30 + extra / 40, active ? INK : MUTED, active, CENTER);
    }
    top += weekdays_h + 5;
    int available = KV_NAV_Y - 12 - top;
    int radius = (available / rows - 4) / 2;
    if (radius > 43)
        radius = 43;
    int size = rows == 6 ? 37 + extra / 24 : 42 + extra / 24;
    for (int d = 1; d <= count; ++d) {
        int pos = first + d - 1;
        int day = (pos + !sunday) % 7;
        bool today = d == tm->tm_mday;
        int x = MARGIN + (pos % 7) * col;
        int y = top + (2 * (pos / 7) + 1) * available / (2 * rows);
        if (today)
            disk(s, x + col / 2, y, radius, INK);
        char number[4];
        snprintf(number, sizeof(number), "%d", d);
        uint8_t color = today ? PAPER : day == 0 || day == 6 ? MUTED : INK;
        int font_size = today && size > radius + 3 ? radius + 3 : size;
        label(s, (struct rect){x, y - radius, col, 2 * radius}, number, font_size, color, today, CENTER);
    }
}

/* Seven segments in a 124 x 212 cell with bevelled joins and a slight slant. */
static void seven(struct surface *s, int x, int top, int width, int digit)
{
    static const uint8_t bits[] = {63,6,91,79,102,109,125,7,127,111};
    unsigned mask = digit < 0 ? 0 : bits[digit];
    int height = 212 * width / 660;
    for (int row = 0; row < height; ++row) {
        int y = row * 660 / width;
        int v = y > 106 ? 212 - y : y;
        int edge = x + (212 - y) * width / (12 * 660);
        int margin = v < 1 ? 0 : v + 3;
        int l = v < 94 ? 1 : v - 93;
        int r = v < 23 ? v - 3 : v >= 93 ? 113 - v : 20;
        int spans[4][2] = {
            {margin, 124 - margin}, {l, r}, {124 - r, 124 - l},
            {12 + abs(y - 106), 112 - abs(y - 106)},
        };
        bool on[] = {
            (mask & (y < 106 ? 1 : 8)) && v >= 1 && v <= 20,
            (mask & (y < 106 ? 32 : 16)) && v < 104 && r >= l,
            (mask & (y < 106 ? 2 : 4)) && v < 104 && r >= l,
            (mask & 64) && abs(y - 106) <= 10,
        };
        if (digit < 0 && ((y >= 47 && y < 71) || (y >= 141 && y < 165)))
            fill(s, (struct rect){edge, top + row, 24 * width / 660, 1}, INK);
        for (int i = 0; i < 4; ++i) {
            if (!on[i])
                continue;
            int start = spans[i][0] * width / 660;
            int end = spans[i][1] * width / 660;
            fill(s, (struct rect){edge + start, top + row, end - start + 1, 1}, INK);
        }
    }
}

static void clock_face(struct surface *s, const struct tm *tm, bool big, bool h12)
{
    int hour = h12 ? (tm->tm_hour + 11) % 12 + 1 : tm->tm_hour;
    int digits[] = {hour / 10, hour % 10, -1, tm->tm_min / 10, tm->tm_min % 10};
    static const int positions[] = {0,151,307,367,518};
    int width = (big ? 891 : 679) - (h12 ? 101 : 0);
    int x = (KV_WIDTH - width - (h12 ? 101 : 0)) / 2;
    int top = (big ? 145 : 127) + (h12 ? 16 : 0);
    for (int i = 0; i < 5; ++i)
        seven(s, x + positions[i] * width / 660, top, width, digits[i]);
    if (h12)
        label(s, (struct rect){x + width + 10, top + 212 * width / 660 - 61, 94, 61},
              tm->tm_hour >= 12 ? "PM" : "AM", 52, INK, true, RIGHT);
    char date[64];
    snprintf(date, sizeof(date), "%s, %s %d", weekdays[tm->tm_wday], months[tm->tm_mon], tm->tm_mday);
    label(s, (struct rect){MARGIN, big ? 460 : 366, BODY_WIDTH, big ? 130 : 96},
          date, big ? 57 : 49, INK, true, CENTER);
}

static int temperature(int c, bool fahrenheit)
{
    return fahrenheit ? (c * 9 + (c < 0 ? -2 : 2)) / 5 + 32 : c;
}

static const struct rect sources_link = {MARGIN,750,205,80};

static void info_icon(struct surface *s, int x, int y, int radius)
{
    disk(s, x, y, radius, INK);
    disk(s, x, y, radius - 3, PAPER);
    disk(s, x, y - 6, 2, INK);
    fill(s, (struct rect){x - 2,y - 1,5,10}, INK);
}

static bool observation_stale(const struct kv_view *v, time_t now)
{
    int64_t updated = v->weather->updated_at;
    return updated > now || now - updated > v->settings->weather_minutes * 60;
}

static void weather_footer(struct surface *s, const struct kv_view *v, const struct tm *today)
{
    const struct kv_weather *w = v->weather;
    const struct kv_settings *p = v->settings;
    struct tm last = display_time((time_t)w->updated_at, p->utc_offset_minutes);
    /* A later request can fail or time out after the observation was saved. */
    bool stale = observation_stale(v, v->now);
    bool usage_error = !v->weather_usage_available || v->weather_error == KV_WEATHER_USAGE_ERROR;
    bool paused = v->weather_limit_reached || usage_error;
    char stamp[64], date[24] = "", clock[24];
    if (paused || stale || today->tm_year != last.tm_year || today->tm_yday != last.tm_yday)
        strftime(date, sizeof(date), "%b %d, ", &last);
    label_time(clock, sizeof(clock), last.tm_hour * 60 + last.tm_min, p->h12);
    const char *prefix = v->weather_limit_reached ? "Limit reached · Last update " :
                         usage_error ? "Usage unavailable · Last update " :
                         stale ? "Outdated · Last update " : "Updated ";
    snprintf(stamp, sizeof(stamp), "%s%s%s", prefix, date, clock);

    label(s, sources_link, "QWeather", 25, MUTED, false, LEFT);
    info_icon(s, sources_link.x + measure("QWeather", 25, false) + 30,
              sources_link.y + sources_link.height / 2 + 1, 16);
    struct rect status = {MARGIN + sources_link.width,sources_link.y,
                          BODY_WIDTH - sources_link.width,sources_link.height};
    if (w->hourly_stale || w->air_stale || w->daily_stale) {
        label(s, status, "* Stale", 25, INK, false, LEFT);
        int legend = measure("* Stale", 25, false) + 16;
        status.x += legend;
        status.width -= legend;
    }
    int size = 25;
    while (size > 19 && measure(stamp, size, paused || stale) > status.width)
        --size;
    label(s, status, stamp, size, paused || stale ? INK : MUTED, paused || stale, RIGHT);
}

enum { SOURCE_WIDTH = BODY_WIDTH - 86, SOURCE_SIZE = 31, SOURCE_ROW = 37, SOURCE_ROWS = 19 };

struct source_dialog {
    struct rect box, close;
    const char *lines[SOURCE_ROWS];
    size_t lengths[SOURCE_ROWS];
    int count;
};

static struct source_dialog source_layout(const struct kv_weather *w)
{
    struct source_dialog d = {0};
    const char *start = w->attribution;
    /* The provider already has a heading. Only remove its exact prefix. */
    if (!strncmp(start, "QWeather | ", 11))
        start += 11;
    else if (!strcmp(start, "QWeather"))
        start = "";

    /* Prefer separate lines per source. Even 511 bytes of the widest
     * glyph fit in 19 rows if we break only at character boundaries. */
    const char *p = start;
    for (int pass = 0; pass < 2 && *p; ++pass) {
        p = start;
        d.count = 0;
        while (*p && d.count < SOURCE_ROWS) {
            size_t n = line_length(p, SOURCE_WIDTH, SOURCE_SIZE, false, pass == 0);
            const char *sep = pass == 0 ? strstr(p, " | ") : NULL;
            if (sep && (size_t)(sep - p) <= n)
                n = (size_t)(sep - p);
            d.lines[d.count] = p;
            d.lengths[d.count++] = n;
            p += n;
            if (p == sep)
                p += 3;
            while (*p == ' ')
                ++p;
        }
    }
    /* Grow in whole sections, so the border never cuts a line of text. */
    if (d.count <= 3)
        d.box = (struct rect){MARGIN,473,BODY_WIDTH,354};
    else if (d.count <= 7)
        d.box = (struct rect){MARGIN,386,BODY_WIDTH,506};
    else {
        int height = 260 + d.count * SOURCE_ROW;
        d.box = (struct rect){MARGIN,(360 + KV_NAV_Y - height) / 2,BODY_WIDTH,height};
    }
    d.close = (struct rect){d.box.x + d.box.width - 223,d.box.y + d.box.height - 96,180,68};
    return d;
}

static void draw_sources(struct surface *s, const struct kv_weather *w)
{
    struct source_dialog d = source_layout(w);
    int x = d.box.x + 43, y = d.box.y;
    if (d.count <= 3)
        fill(s, (struct rect){MARGIN,472,BODY_WIDTH,364}, PAPER);
    else
        fill(s, (struct rect){0,360,KV_WIDTH,(d.count > 7 ? KV_NAV_Y : 932) - 360}, PAPER);
    fill(s, (struct rect){d.box.x+8,y+8,d.box.width,d.box.height}, MUTED);
    fill(s, d.box, INK);
    fill(s, (struct rect){d.box.x+4,y+4,d.box.width-8,d.box.height-8}, PAPER);
    int gap = d.count < 2 ? 0 : 16;
    info_icon(s, x+18, y+57-gap, 19);
    label(s, (struct rect){x+56,y+22-gap,SOURCE_WIDTH-56,66}, "Data sources", 40, INK, true, LEFT);
    fill(s, (struct rect){x,y+106-gap,SOURCE_WIDTH,2}, RULE);
    label(s, (struct rect){x,y+126-2*gap,SOURCE_WIDTH,52}, "QWeather", 34, INK, true, LEFT);
    for (int i = 0; i < d.count; ++i) {
        char text[sizeof(w->attribution)];
        memcpy(text, d.lines[i], d.lengths[i]);
        text[d.lengths[i]] = 0;
        label(s, (struct rect){x,y+186-3*gap+i*SOURCE_ROW,SOURCE_WIDTH,SOURCE_ROW},
              text, SOURCE_SIZE, INK, false, LEFT);
    }
    fill(s, d.close, INK);
    label(s, d.close, "Close", 30, PAPER, true, CENTER);
}

static bool has_weather(const struct kv_view *v)
{
    return v->settings->weather && v->weather_ready && v->weather && v->weather->updated_at;
}

enum kv_action local_hit(const struct kv_view *v, int x, int y)
{
    if (!has_weather(v))
        return KV_NONE;
    if (!v->sources_open)
        return contains(sources_link, x, y) ? KV_TOGGLE_SOURCES : KV_NONE;
    struct source_dialog d = source_layout(v->weather);
    return contains(d.close, x, y) || !contains(d.box, x, y) ? KV_TOGGLE_SOURCES : KV_NONE;
}

struct metric {
    const char *name;
    const char *value;
    int icon;
};

static int metric_width(const struct metric *m, int size)
{
    return (m->icon ? 50 : 0) + measure(m->name, size, false) + 8 + measure(m->value, size, true);
}

static int metric(struct surface *s, int x, int y, const struct metric *m, int size)
{
    if (m->icon) {
        weather_icon(s, m->icon, (struct rect){x,y-21,42,42});
        x += 50;
    }
    int name = measure(m->name, size, false);
    int value = measure(m->value, size, true);
    label(s, (struct rect){x,y-22,name,44}, m->name, size, MUTED, false, LEFT);
    x += name + 8;
    label(s, (struct rect){x,y-22,value,44}, m->value, size, INK, true, LEFT);
    return x + value;
}

/* Measure text instead of relying on space padding or equal-width columns. */
static void metric_row(struct surface *s, int y, const struct metric *items, int count)
{
    int space, size = 30;
    for (;;) {
        space = BODY_WIDTH;
        for (int i = 0; i < count; ++i)
            space -= metric_width(&items[i], size);
        if (space >= 18 * (count - 1) || size == 19)
            break;
        --size;
    }
    int x = MARGIN;
    for (int i = 0; i < count; ++i) {
        x = metric(s, x, y, &items[i], size);
        if (i + 1 < count) {
            int gap = space / (count - i - 1);
            x += gap;
            space -= gap;
        }
    }
}

static void condition(struct surface *s, struct rect box, const char *name)
{
    int size = box.height >= 86 ? 37 : 30;
    char rows[4][64];
    int count;
    for (;;) {
        count = 0;
        const char *p = name;
        while (*p && count < 4) {
            size_t n = line_length(p, box.width, size, true, true);
            if (!n)
                return;
            memcpy(rows[count], p, n);
            rows[count++][n] = 0;
            p += n;
            while (*p == ' ')
                ++p;
        }
        if (!*p && count * (size + 5) <= box.height - 6 && (count == 1 || size <= 31))
            break;
        if (size == 19) {
            label(s, box, name, size, INK, true, LEFT);
            return;
        }
        --size;
    }
    int height = size + 5;
    int top = box.y + (box.height - count * height) / 2;
    for (int i = 0; i < count; ++i)
        label(s, (struct rect){box.x,top + i * height,box.width,height}, rows[i], size, INK, true, LEFT);
}

static void conditions(struct surface *s, const struct kv_weather *w, bool f, int top, int height)
{
    int middle = top + height / 2 + 4;
    int icon = height >= 100 ? 88 : height - 12;
    weather_icon(s, w->icon < 0 ? 999 : w->icon,
                 (struct rect){MARGIN,middle - icon / 2 - 3,icon,icon});

    char number[16], low[16], high[16];
    snprintf(number, sizeof(number), "%d", temperature(w->temp, f));
    snprintf(low, sizeof(low), "%d°", temperature(w->low, f));
    snprintf(high, sizeof(high), "%d°", temperature(w->high, f));
    struct metric lo = {w->daily_stale ? "Low*" : "Low", low, 0};
    struct metric hi = {w->daily_stale ? "High*" : "High", high, 0};
    int end = KV_WIDTH - MARGIN;
    if (w->daily_at) {
        int size = 30;
        while (size > 20 && metric_width(&lo, size) + metric_width(&hi, size) > 285)
            --size;
        int range = metric_width(&lo, size) + 30 + metric_width(&hi, size);
        end -= range;
        int x = metric(s, end, middle, &lo, size);
        metric(s, x + 30, middle, &hi, size);
        end -= 22;
    }

    int size = height >= 102 ? 78 : height * 3 / 4;
    while (size > 26 && measure(number, size, true) > 160)
        --size;
    int x = MARGIN + icon + 16;
    int width = measure(number, size, true);
    label(s, (struct rect){x,middle - size/2 + 3,width,size}, number, size, INK, true, LEFT);
    x += width - 3;
    int degree_size = size * 4 / 5;
    int degree = measure("°", degree_size, true);
    label(s, (struct rect){x,middle - size/2 + 3,degree,degree_size}, "°", degree_size, INK, true, LEFT);
    x += degree - 2;
    int unit_size = size / 2;
    const char *unit = f ? "F" : "C";
    int unit_w = measure(unit, unit_size, true);
    label(s, (struct rect){x,middle - size*3/8,unit_w,unit_size}, unit, unit_size, INK, true, LEFT);
    x += unit_w + 28;
    condition(s, (struct rect){x, top + 4, end - x, height}, w->condition);
}

static void weather_band(struct surface *s, const struct kv_view *v)
{
    const struct kv_weather *w = v->weather;
    const struct kv_settings *p = v->settings;
    int top = 476, bottom = sources_link.y + 17;
    int height = bottom - top;
    int first = height * 42 / 100;
    int split = top + height * 70 / 100;
    fill(s, (struct rect){MARGIN,top-4,BODY_WIDTH,4}, INK);
    conditions(s, w, p->fahrenheit, top, first);

    char feels[16], rain[16] = "--", humidity[16], wind[24], rise[20], set[20];
    snprintf(feels, sizeof(feels), "%d°", temperature(w->feels, p->fahrenheit));
    if (w->pop >= 0)
        snprintf(rain, sizeof(rain), "%d%%", w->pop);
    snprintf(humidity, sizeof(humidity), "%d%%", w->humidity);
    snprintf(wind, sizeof(wind), "%d km/h", w->wind_speed);
    struct metric metrics[] = {
        {"Feels like", feels, 0}, {w->hourly_stale ? "Rain (12h)*" : "Rain (12h)", rain, 0},
        {"Humidity", humidity, 0},
        {strlen(w->wind_dir) <= 5 ? w->wind_dir : "Wind", wind, 0},
    };
    metric_row(s, (top + first + split) / 2 - 3, metrics, 4);
    fill(s, (struct rect){MARGIN,split,BODY_WIDTH,2}, RULE);

    label_time(rise, sizeof(rise), w->daily_at ? w->sunrise : -1, p->h12);
    label_time(set, sizeof(set), w->daily_at ? w->sunset : -1, p->h12);
    char air[100] = "--";
    if (*w->aqi_display && measure(w->aqi_display, 30, true) <= 226)
        snprintf(air, sizeof(air), "%s", w->aqi_display);
    else if (w->aqi >= 0)
        snprintf(air, sizeof(air), "%d", w->aqi);
    if (*w->aqi_category && strcmp(air, "--") && measure(air, 30, true) + measure(w->aqi_category, 30, true) < 226) {
        size_t n = strlen(air);
        snprintf(air + n, sizeof(air) - n, " %s", w->aqi_category);
    }
    struct metric sun[] = {
        {w->daily_stale && w->sunrise >= 0 ? "Sunrise*" : "Sunrise", rise, WEATHER_SUNRISE},
        {w->daily_stale && w->sunset >= 0 ? "Sunset*" : "Sunset", set, WEATHER_SUNSET},
        {w->air_stale ? "AQI*" : "AQI", air, 0},
    };
    metric_row(s, (split + bottom) / 2, sun, 3);
}

/* Both clock layouts end above the date and the source dialog. The crop
 * must include complete 8-row eips blocks, including the AM/PM label. */
int local_minute_height(const struct kv_view *v, time_t previous)
{
    int offset = v->settings->utc_offset_minutes;
    struct tm last = display_time(previous, offset), now = display_time(v->now, offset);
    if (last.tm_year != now.tm_year || last.tm_yday != now.tm_yday)
        return KV_HEIGHT;
    if (!has_weather(v))
        return 448;
    return observation_stale(v, previous) != observation_stale(v, v->now) ? KV_HEIGHT : 352;
}

void draw_local(struct surface *s, const struct kv_view *v)
{
    const struct kv_settings *p = v->settings;
    struct tm tm = display_time(v->now, p->utc_offset_minutes);
    bool weather = p->weather && v->weather_ready;
    bool data = has_weather(v);
    battery(s, v, 60);
    clock_face(s, &tm, !data, p->h12);
    if (s->height < KV_HEIGHT)
        return;
    month_grid(s, &tm, data ? 832 : weather ? 749 : 622, p->sunday);
    if (data && v->sources_open) {
        draw_sources(s, v->weather);
    } else if (data) {
        weather_band(s, v);
        weather_footer(s, v, &tm);
    } else if (weather) {
        fill(s, (struct rect){MARGIN, 622, BODY_WIDTH, 4}, INK);
        const char *msg = v->weather_limit_reached ? "Monthly weather API limit reached." :
                          !v->weather_usage_available || v->weather_error == KV_WEATHER_USAGE_ERROR ?
                          "Weather API usage unavailable." :
                          v->weather_error == 3 ? "Weather authentication failed. Check api_key." :
                          v->weather_error ? "Weather unavailable. Will retry automatically." : "Updating weather...";
        label(s, (struct rect){MARGIN, 626, BODY_WIDTH, 120}, msg, 33, MUTED, false, CENTER);
    }
}
