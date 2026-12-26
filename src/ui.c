#define _GNU_SOURCE

#include "paint.h"
#include "auth.h"
#include "terminal.h"

#ifdef KV_DESKTOP
#include "desktop.h"
#else
#include "device.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

enum {
    TOOL_CLOCK_TOP = 368,
    TOOL_CLOCK_HEIGHT = 160,
    DURATION_COLUMNS = 3,
    DURATION_COLUMN_GAP = 20,
    DURATION_COLUMN_WIDTH = (BODY_WIDTH - 2 * DURATION_COLUMN_GAP) / DURATION_COLUMNS,
    DURATION_FIELDS_TOP = TOOL_CLOCK_TOP,
    DURATION_FIELD_HEIGHT = 142,
    DURATION_ERROR_Y = 532,
    DURATION_FIELDS_BOTTOM = 568,
    DURATION_KEYS_TOP = 600,
    DURATION_KEY_HEIGHT = 96,
    DURATION_KEY_GAP = 16,
    CARD_FIELDS_TOP = 328,
    CARD_KEYS_TOP = 744,
    CARD_KEY_WIDTH = 84,
    CARD_KEY_HEIGHT = 84,
    CARD_KEY_PITCH = 93,
    CARD_KEYS_BOTTOM = 1200,
};

static const enum kv_action page_actions[KV_PAGE_COUNT] = {
    KV_GO_CALENDAR, KV_GO_DEVICE, KV_GO_SETTINGS, KV_GO_TOOLS,
};
static const char *const page_labels[KV_PAGE_COUNT] = {"Calendar", "Device", "Settings", "Tools"};
static const struct {
    enum kv_tool_page page;
    const char *label;
} tool_menu[] = {
    {KV_TOOL_STOPWATCH, "Stopwatch"},
    {KV_TOOL_COUNTDOWN, "Countdown"},
    {KV_TOOL_QR_CARDS, "QR Cards"},
};

static const struct rect tools_back = {768, 257, 232, 64};
static const struct rect timer_toggle = {MARGIN, 605, 448, 100};
static const struct rect timer_reset = {552, 605, 448, 100};
static const struct rect timer_clock = {MARGIN, TOOL_CLOCK_TOP, BODY_WIDTH, TOOL_CLOCK_HEIGHT};
static const struct rect duration_edit = {MARGIN, 786, BODY_WIDTH, 100};
static const struct rect duration_save = {MARGIN, 1080, BODY_WIDTH, 106};
static const struct {
    const char *label;
    struct kv_tool_input input;
} duration_keys[] = {
    {"1", {KV_TOOL_COUNTDOWN_DIGIT, 1}},
    {"2", {KV_TOOL_COUNTDOWN_DIGIT, 2}},
    {"3", {KV_TOOL_COUNTDOWN_DIGIT, 3}},
    {"4", {KV_TOOL_COUNTDOWN_DIGIT, 4}},
    {"5", {KV_TOOL_COUNTDOWN_DIGIT, 5}},
    {"6", {KV_TOOL_COUNTDOWN_DIGIT, 6}},
    {"7", {KV_TOOL_COUNTDOWN_DIGIT, 7}},
    {"8", {KV_TOOL_COUNTDOWN_DIGIT, 8}},
    {"9", {KV_TOOL_COUNTDOWN_DIGIT, 9}},
    {"Clear", {KV_TOOL_COUNTDOWN_CLEAR, 0}},
    {"0", {KV_TOOL_COUNTDOWN_DIGIT, 0}},
    {"Del", {KV_TOOL_COUNTDOWN_ERASE, 0}},
};
static const struct rect wifi_setup = {MARGIN, 540, BODY_WIDTH, 96};
static const struct rect card_footer = {MARGIN, 1240, BODY_WIDTH, 90};
static const struct rect card_edit_delete = {MARGIN, 1240, 448, 90};
static const struct rect card_edit_save = {552, 1240, 448, 90};
static const struct rect card_delete_cancel = {MARGIN, 525, 448, 96};
static const struct rect card_delete_confirm = {552, 525, 448, 96};
static const struct rect card_title_field = {MARGIN, 368, BODY_WIDTH, 74};
static const struct rect card_content_field = {MARGIN, 498, BODY_WIDTH, 74};
static const struct rect card_note_field = {MARGIN, 628, BODY_WIDTH, 74};
static const struct rect wifi_passphrase = {MARGIN, 498, 744, 74};
static const struct rect wifi_reveal = {832, 498, 168, 74};
static const struct rect wifi_wpa = {474, 591, 280, 73};
static const struct rect wifi_open = {770, 591, 230, 73};

static const struct {
    struct rect bounds;
    enum kv_tool_action action;
    int value;
    const char *label;
} card_key_controls[] = {
    {{72, 1112, 114, 84}, KV_TOOL_CARD_CAPS, 0, "Caps"},
    {{198, 1112, 176, 84}, KV_TOOL_CARD_SYMBOLS, 0, "Symbols"},
    {{386, 1112, 208, 84}, KV_TOOL_CARD_TYPE, ' ', "Space"},
    {{606, 1112, 228, 84}, KV_TOOL_CARD_ERASE, 0, "Backspace"},
    {{846, 1112, 154, 84}, KV_TOOL_CARD_CLEAR, 0, "Clear"},
};

static const char *const card_keys[][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"},
    {"!@#$%^&*()", "-_=+[]{}<>", "\\|;:'\",.?/", "\x60~"},
};

static struct rect tool_menu_button(size_t index)
{
    return (struct rect){MARGIN, 142 + (int)index * 225, BODY_WIDTH, 225};
}

static struct rect duration_cell(int column, int top, int height)
{
    return (struct rect){MARGIN + column * (DURATION_COLUMN_WIDTH + DURATION_COLUMN_GAP),
                         top, DURATION_COLUMN_WIDTH, height};
}

static struct rect duration_key_button(size_t index)
{
    int row = (int)(index / DURATION_COLUMNS);
    return duration_cell((int)(index % DURATION_COLUMNS),
                         DURATION_KEYS_TOP + row * (DURATION_KEY_HEIGHT + DURATION_KEY_GAP),
                         DURATION_KEY_HEIGHT);
}

struct kv_tool_input kv_numeric_key(int x, int y)
{
    for (size_t i = 0; i < sizeof(duration_keys) / sizeof(duration_keys[0]); ++i)
        if (contains(duration_key_button(i), x, y))
            return duration_keys[i].input;
    return (struct kv_tool_input){KV_TOOL_NONE, 0};
}

static struct rect qr_card_button(int index)
{
    return (struct rect){MARGIN, 340 + index * 142, BODY_WIDTH, 116};
}

static struct rect card_key_button(int row, int column, int count)
{
    int width = (count - 1) * CARD_KEY_PITCH + CARD_KEY_WIDTH;
    return (struct rect){(KV_WIDTH - width) / 2 + column * CARD_KEY_PITCH,
                         CARD_KEYS_TOP + row * CARD_KEY_PITCH, CARD_KEY_WIDTH, CARD_KEY_HEIGHT};
}

static char card_key(bool caps, bool symbols, int row, int column)
{
    char key = card_keys[symbols][row][column];
    return caps && key >= 'a' && key <= 'z' ? key - ('a' - 'A') : key;
}

static struct kv_tool_input keyboard_key(bool caps, bool symbols, int x, int y)
{
    for (size_t i = 0; i < sizeof(card_key_controls) / sizeof(card_key_controls[0]); ++i)
        if (contains(card_key_controls[i].bounds, x, y))
            return (struct kv_tool_input){card_key_controls[i].action, card_key_controls[i].value};
    for (int row = 0; row < 4; ++row) {
        int count = (int)strlen(card_keys[symbols][row]);
        for (int column = 0; column < count; ++column)
            if (contains(card_key_button(row, column, count), x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_TYPE, card_key(caps, symbols, row, column)};
    }
    return (struct kv_tool_input){KV_TOOL_NONE, 0};
}

static enum kv_tool_page tool_parent(const struct kv_tools *tools)
{
    switch (tools->page) {
    case KV_TOOL_COUNTDOWN_EDIT:
        return KV_TOOL_COUNTDOWN;
    case KV_TOOL_WIFI_EDIT:
        return KV_TOOL_WIFI_CARD;
    case KV_TOOL_QR_EDIT:
        return tools->card_index < tools->card_count ? KV_TOOL_QR_CARD : KV_TOOL_QR_CARDS;
    case KV_TOOL_WIFI_CARD:
    case KV_TOOL_QR_CARD:
        return KV_TOOL_QR_CARDS;
    default:
        return KV_TOOLS_MENU;
    }
}

struct kv_tool_input kv_tools_hit(const struct kv_tools *tools, int x, int y)
{
    if (tools->page == KV_TOOLS_MENU) {
        for (size_t i = 0; i < sizeof(tool_menu) / sizeof(tool_menu[0]); ++i)
            if (contains(tool_menu_button(i), x, y))
                return (struct kv_tool_input){KV_TOOL_OPEN, tool_menu[i].page};
    } else if (tools->page == KV_TOOL_QR_DELETE) {
        if (contains(card_delete_cancel, x, y))
            return (struct kv_tool_input){KV_TOOL_CARD_DELETE_CANCEL, 0};
        if (contains(card_delete_confirm, x, y))
            return (struct kv_tool_input){KV_TOOL_CARD_DELETE_CONFIRM, 0};
    } else if (contains(tools_back, x, y)) {
        return (struct kv_tool_input){KV_TOOL_OPEN, tool_parent(tools)};
    } else if (tools->page == KV_TOOL_COUNTDOWN_EDIT) {
        if (contains(duration_save, x, y))
            return (struct kv_tool_input){KV_TOOL_COUNTDOWN_SAVE, 0};
        for (int field = 0; field < KV_COUNTDOWN_FIELD_COUNT; ++field)
            if (contains(duration_cell(field, DURATION_FIELDS_TOP, DURATION_FIELD_HEIGHT), x, y))
                return (struct kv_tool_input){KV_TOOL_COUNTDOWN_FOCUS, field};
        return kv_numeric_key(x, y);
    } else if (tools->page == KV_TOOL_QR_CARDS) {
        if (contains(qr_card_button(0), x, y))
            return (struct kv_tool_input){KV_TOOL_OPEN, KV_TOOL_WIFI_CARD};
        for (int index = 0; index < tools->card_count; ++index)
            if (contains(qr_card_button(index + 1), x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_SHOW, index};
        if (tools->card_count < KV_QR_CARD_LIMIT &&
            contains(qr_card_button(tools->card_count + 1), x, y))
            return (struct kv_tool_input){KV_TOOL_CARD_ADD, 0};
    } else if (tools->page == KV_TOOL_QR_CARD) {
        if (contains(card_footer, x, y))
            return (struct kv_tool_input){KV_TOOL_CARD_EDIT_START, 0};
    } else if (tools->page == KV_TOOL_WIFI_CARD) {
        if (contains(tools->wifi.ssid[0] ? card_footer : wifi_setup, x, y))
            return (struct kv_tool_input){KV_TOOL_WIFI_EDIT_START, 0};
    } else if (tools->page == KV_TOOL_WIFI_EDIT || tools->page == KV_TOOL_QR_EDIT) {
        if (tools->page == KV_TOOL_QR_EDIT && tools->card_index < tools->card_count) {
            if (contains(card_edit_delete, x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_DELETE_START, 0};
            if (contains(card_edit_save, x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_SAVE, 0};
        } else if (contains(card_footer, x, y)) {
            return (struct kv_tool_input){KV_TOOL_CARD_SAVE, 0};
        }
        if (contains(card_title_field, x, y))
            return (struct kv_tool_input){KV_TOOL_CARD_FOCUS, KV_CARD_TITLE};
        if (tools->page == KV_TOOL_WIFI_EDIT) {
            if (!tools->wifi_draft.open && contains(wifi_passphrase, x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_FOCUS, KV_CARD_CONTENT};
            if (!tools->wifi_draft.open && contains(wifi_reveal, x, y))
                return (struct kv_tool_input){KV_TOOL_WIFI_REVEAL, 0};
            if (contains(wifi_wpa, x, y) || contains(wifi_open, x, y))
                return (struct kv_tool_input){KV_TOOL_WIFI_SECURITY, contains(wifi_open, x, y)};
        } else {
            if (contains(card_content_field, x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_FOCUS, KV_CARD_CONTENT};
            if (contains(card_note_field, x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_FOCUS, KV_CARD_NOTE};
        }
        return keyboard_key(tools->caps, tools->symbols, x, y);
    } else {
        if (contains(timer_toggle, x, y))
            return (struct kv_tool_input){KV_TOOL_TIMER_TOGGLE, 0};
        if (contains(timer_reset, x, y))
            return (struct kv_tool_input){KV_TOOL_TIMER_RESET, 0};
        if (tools->page == KV_TOOL_COUNTDOWN && !tools->countdown.running &&
            (contains(duration_edit, x, y) || contains(timer_clock, x, y)))
            return (struct kv_tool_input){KV_TOOL_COUNTDOWN_EDIT_START, 0};
    }
    return (struct kv_tool_input){KV_TOOL_NONE, 0};
}

const char *kv_calendar_link_at(const struct kv_calendar_links *links, int x, int y)
{
    for (size_t i = 0; i < links->count; ++i) {
        const struct kv_calendar_link *link = &links->entries[i];
        if (x >= link->left && x < link->right && y >= link->top && y < link->bottom)
            return link->view_id;
    }
    return NULL;
}

/* Fixed-width alphabet for terminal output and literal QR card text. */
static const uint8_t font[128][7] = {
    ['A'] = {14, 17, 17, 31, 17, 17, 17}, ['B'] = {30, 17, 17, 30, 17, 17, 30},
    ['C'] = {14, 17, 16, 16, 16, 17, 14}, ['D'] = {30, 17, 17, 17, 17, 17, 30},
    ['E'] = {31, 16, 16, 30, 16, 16, 31}, ['F'] = {31, 16, 16, 30, 16, 16, 16},
    ['G'] = {14, 17, 16, 23, 17, 17, 15}, ['H'] = {17, 17, 17, 31, 17, 17, 17},
    ['I'] = {14, 4, 4, 4, 4, 4, 14}, ['J'] = {7, 2, 2, 2, 2, 18, 12},
    ['K'] = {17, 18, 20, 24, 20, 18, 17}, ['L'] = {16, 16, 16, 16, 16, 16, 31},
    ['M'] = {17, 27, 21, 21, 17, 17, 17}, ['N'] = {17, 25, 21, 19, 17, 17, 17},
    ['O'] = {14, 17, 17, 17, 17, 17, 14}, ['P'] = {30, 17, 17, 30, 16, 16, 16},
    ['Q'] = {14, 17, 17, 17, 21, 18, 13}, ['R'] = {30, 17, 17, 30, 20, 18, 17},
    ['S'] = {15, 16, 16, 14, 1, 1, 30}, ['T'] = {31, 4, 4, 4, 4, 4, 4},
    ['U'] = {17, 17, 17, 17, 17, 17, 14}, ['V'] = {17, 17, 17, 17, 10, 10, 4},
    ['W'] = {17, 17, 17, 21, 21, 27, 17}, ['X'] = {17, 17, 10, 4, 10, 17, 17},
    ['Y'] = {17, 17, 10, 4, 4, 4, 4}, ['Z'] = {31, 1, 2, 4, 8, 16, 31},
    ['a'] = {0, 0, 14, 1, 15, 17, 15}, ['b'] = {16, 16, 30, 17, 17, 17, 30},
    ['c'] = {0, 0, 14, 16, 16, 17, 14}, ['d'] = {1, 1, 15, 17, 17, 17, 15},
    ['e'] = {0, 0, 14, 17, 31, 16, 14}, ['f'] = {6, 9, 8, 28, 8, 8, 8},
    ['g'] = {0, 15, 17, 17, 15, 1, 14}, ['h'] = {16, 16, 30, 17, 17, 17, 17},
    ['i'] = {4, 0, 12, 4, 4, 4, 14}, ['j'] = {2, 0, 6, 2, 2, 18, 12},
    ['k'] = {16, 16, 18, 20, 24, 20, 18}, ['l'] = {12, 4, 4, 4, 4, 4, 14},
    ['m'] = {0, 0, 26, 21, 21, 21, 21}, ['n'] = {0, 0, 22, 25, 17, 17, 17},
    ['o'] = {0, 0, 14, 17, 17, 17, 14}, ['p'] = {0, 30, 17, 17, 30, 16, 16},
    ['q'] = {0, 15, 17, 17, 15, 1, 1}, ['r'] = {0, 0, 22, 25, 16, 16, 16},
    ['s'] = {0, 0, 15, 16, 14, 1, 30}, ['t'] = {8, 8, 30, 8, 8, 9, 6},
    ['u'] = {0, 0, 17, 17, 17, 19, 13}, ['v'] = {0, 0, 17, 17, 17, 10, 4},
    ['w'] = {0, 0, 17, 17, 21, 21, 10}, ['x'] = {0, 0, 17, 10, 4, 10, 17},
    ['y'] = {0, 17, 17, 17, 15, 1, 14}, ['z'] = {0, 0, 31, 2, 4, 8, 31},
    ['0'] = {14, 17, 19, 21, 25, 17, 14}, ['1'] = {4, 12, 4, 4, 4, 4, 14},
    ['2'] = {14, 17, 1, 2, 4, 8, 31}, ['3'] = {30, 1, 1, 6, 1, 1, 30},
    ['4'] = {2, 6, 10, 18, 31, 2, 2}, ['5'] = {31, 16, 16, 30, 1, 1, 30},
    ['6'] = {14, 16, 16, 30, 17, 17, 14}, ['7'] = {31, 1, 2, 4, 8, 8, 8},
    ['8'] = {14, 17, 17, 14, 17, 17, 14}, ['9'] = {14, 17, 17, 15, 1, 1, 14},
    ['-'] = {0, 0, 0, 31, 0, 0, 0}, ['+'] = {0, 4, 4, 31, 4, 4, 0},
    ['.'] = {0, 0, 0, 0, 0, 0, 4}, [':'] = {0, 0, 4, 0, 4, 0, 0},
    ['/'] = {1, 1, 2, 4, 8, 16, 16}, ['%'] = {24, 25, 2, 4, 8, 19, 3},
    ['?'] = {14, 17, 1, 2, 4, 0, 4}, ['!'] = {4, 4, 4, 4, 4, 0, 4},
    ['_'] = {0, 0, 0, 0, 0, 0, 31}, ['('] = {2, 4, 8, 8, 8, 4, 2},
    [')'] = {8, 4, 2, 2, 2, 4, 8}, [','] = {0, 0, 0, 0, 0, 4, 8},
    ['='] = {0, 0, 31, 0, 31, 0, 0}, ['#'] = {10, 10, 31, 10, 31, 10, 10},
    ['<'] = {0, 2, 4, 8, 4, 2, 0}, ['>'] = {0, 8, 4, 2, 4, 8, 0},
    ['&'] = {12, 18, 20, 8, 21, 18, 13}, ['\''] = {4, 4, 8, 0, 0, 0, 0},
    ['"'] = {10, 10, 0, 0, 0, 0, 0}, ['$'] = {4, 15, 20, 14, 5, 30, 4},
    ['*'] = {0, 21, 14, 31, 14, 21, 0}, [';'] = {0, 0, 4, 0, 4, 4, 8},
    ['@'] = {14, 17, 23, 21, 23, 16, 14}, ['['] = {14, 8, 8, 8, 8, 8, 14},
    ['\\'] = {16, 8, 4, 4, 4, 2, 1}, [']'] = {14, 2, 2, 2, 2, 2, 14},
    ['^'] = {4, 10, 17, 0, 0, 0, 0}, [0x60] = {8, 4, 0, 0, 0, 0, 0},
    ['{'] = {6, 8, 8, 16, 8, 8, 6}, ['|'] = {4, 4, 4, 4, 4, 4, 4},
    ['}'] = {12, 2, 2, 1, 2, 2, 12}, ['~'] = {0, 0, 9, 22, 0, 0, 0},
};

static void draw_bitmap_text(struct surface *surface, int x, int y, int width,
                             const char *text, int scale, uint8_t gray, bool preserve_case)
{
    int max_chars = (width + scale) / (6 * scale);
    for (int index = 0; *text && index < max_chars; ++index) {
        unsigned char letter = (unsigned char)*text++;
        if ((letter & 0xC0) == 0xC0) {
            while (((unsigned char)*text & 0xC0) == 0x80)
                ++text;
        }
        if (*text && index == max_chars - 1)
            letter = '.';
        if (letter == ' ')
            continue;
        if (!preserve_case && letter >= 'a' && letter <= 'z')
            letter -= 'a' - 'A';
        // Unsupported punctuation or a non-ASCII codepoint occupies one cell.
        uint8_t rows = 0;
        if (letter < 128) {
            for (int row = 0; row < 7; ++row)
                rows |= font[letter][row];
        }
        if (rows == 0)
            letter = '?';

        for (int row = 0; row < 7; ++row) {
            for (int column = 0; column < 5; ++column) {
                if (font[letter][row] & (1u << (4 - column))) {
                    struct rect pixel = {x + (6 * index + column) * scale,
                                         y + row * scale, scale, scale};
                    fill(surface, pixel, gray);
                }
            }
        }
    }
}

static void draw_text(struct surface *surface, int x, int y, int width,
                      const char *text, int scale, uint8_t gray)
{
    label(surface, (struct rect){x, y, width, scale * 7}, text, scale * 8, gray, false, LEFT);
}

static void centered_bitmap_text(struct surface *surface, struct rect rect,
                                 const char *text, int scale, uint8_t gray, bool preserve_case)
{
    int width = ((int)strlen(text) * 6 - 1) * scale;
    draw_bitmap_text(surface, rect.x + (rect.width - width) / 2,
                     rect.y + (rect.height - 7 * scale) / 2, width, text, scale, gray, preserve_case);
}

static void centered_text(struct surface *surface, struct rect rect,
                          const char *text, int scale, uint8_t gray)
{
    label(surface, rect, text, scale * 8, gray, true, CENTER);
}

static void button_frame(struct surface *surface, struct rect rect, bool selected)
{
    fill(surface, rect, INK);
    if (!selected) {
        struct rect inside = {rect.x + 3, rect.y + 3, rect.width - 6, rect.height - 6};
        fill(surface, inside, PAPER);
    }
}

static void button(struct surface *surface, struct rect rect,
                   const char *title, int scale, bool selected)
{
    button_frame(surface, rect, selected);
    centered_text(surface, rect, title, scale, selected ? PAPER : INK);
}

static void draw_numeric_keys(struct surface *s)
{
    for (size_t i = 0; i < sizeof(duration_keys) / sizeof(duration_keys[0]); ++i)
        button(s, duration_key_button(i), duration_keys[i].label, 8, false);
}

static void rule(struct surface *surface, int y, uint8_t gray)
{
    fill(surface, (struct rect){MARGIN, y, BODY_WIDTH, 3}, gray);
}

static const char *value(const char *text)
{
    return text && *text ? text : "Unknown";
}

static const char *last_sync(const struct kv_view *v)
{
    return v->last_sync && *v->last_sync ? v->last_sync : "Never";
}

/* Layout drives painting and hit testing together. A hidden or disabled
 * control cannot leave an active region from a different tab or source. */
struct layout {
    struct surface *s;
    int x, y;
    enum kv_action hit;
};

static void heading(struct surface *s, const char *title, const struct kv_view *v)
{
    label(s, (struct rect){MARGIN, 0, 735, 140}, title, 53, INK, true, LEFT);
    if (s) {
        battery(s, v, 70);
        rule(s, 139, INK);
    }
}

static void control(struct layout *l, struct rect box, enum kv_action action,
                    const char *text, bool solid, bool enabled)
{
    if (enabled && contains(box, l->x, l->y))
        l->hit = action;
    if (!l->s)
        return;
    if (enabled)
        button(l->s, box, text, 4, solid);
    else {
        fill(l->s, box, RULE);
        if (!solid)
            fill(l->s, (struct rect){box.x + 3, box.y + 3, box.width - 6, box.height - 6}, PAPER);
        label(l->s, box, text, 31, solid ? PAPER : MUTED, false, CENTER);
    }
}

static void setting(struct layout *l, int y, const char *name, bool end)
{
    label(l->s, (struct rect){MARGIN, y - 42, 456, 84}, name, 35, INK, false, LEFT);
    if (l->s && y < 1150)
        rule(l->s, y + 58, end ? INK : RULE);
}

static void options(struct layout *l, int y, const char *const *names, int count,
                    enum kv_action first, int selected, bool enabled)
{
    for (int i = 0; i < count; ++i) {
        struct rect box = {537 + 475 * i / count, y - 41, 475 * (i + 1) / count - 475 * i / count, 82};
        bool no_change = selected == i && first != KV_SOURCE_LOCAL;
        control(l, box, no_change ? KV_NONE : first + i, names[i], selected == i, enabled);
    }
}

static void stepper(struct layout *l, int y, const char *text, enum kv_action down,
                    bool less, bool more)
{
    control(l, (struct rect){537,y-41,110,82}, down, "-", false, less);
    control(l, (struct rect){902,y-41,110,82}, down + 1, "+", false, more);
    label(l->s, (struct rect){652,y-41,245,82}, text, 34, INK, true, CENTER);
}

static void duration(char *out, size_t size, int seconds)
{
    if (!seconds)
        snprintf(out, size, "Off");
    else if (seconds % 3600 == 0)
        snprintf(out, size, "%d hr", seconds / 3600);
    else if (seconds % 60 == 0)
        snprintf(out, size, "%d min", seconds / 60);
    else
        snprintf(out, size, "%d sec", seconds);
}

static void section(struct surface *s, int y, const char *name)
{
    label(s, (struct rect){MARGIN,y-40,BODY_WIDTH,80}, name, 41, INK, true, LEFT);
}

static void hardware(struct layout *l, const struct kv_view *v)
{
    static const char *const forces[] = {"Light","Medium","Firm"};
    static const char *const modes[] = {"GC16","GL16","DU"};
    char text[32] = "--";
    section(l->s, 204, "Light & buttons");
    setting(l, 337, "Front light", false);
    if (v->light >= 0)
        snprintf(text, sizeof(text), "%d", v->light);
    stepper(l, 337, text, KV_LIGHT_DOWN, v->light > 0, v->light >= 0 && v->light < KV_MAX_LIGHT);
    setting(l, 482, "PagePress force", true);
    options(l, 482, forces, 3, KV_PRESSURE_LIGHT, v->pressure, true);
    if (v->pressure < 0)
        label(l->s, (struct rect){MARGIN,505,438,30}, "Force unavailable", 22, MUTED, false, LEFT);
    section(l->s, 623, "E Ink display");
    setting(l, 756, "Refresh mode", false);
    options(l, 756, modes, 3, KV_SET_REFRESH_GC16, v->refresh_mode, true);
    setting(l, 900, "Full refresh", true);
    duration(text, sizeof(text), v->full_refresh_minutes * 60);
    stepper(l, 900, text, KV_FULL_REFRESH_DOWN, v->full_refresh_minutes > 0,
            v->full_refresh_minutes < KV_MAX_FULL_REFRESH);
    label(l->s, (struct rect){MARGIN,980,BODY_WIDTH,70},
          "Full refresh briefly flashes the screen to clear ghosting.", 29, MUTED, false, LEFT);
}

static void security(struct layout *l, const struct kv_view *v)
{
    bool set = v->auth_status > 0;
    section(l->s, 212, "Local password");
    if (v->auth_status < 0) {
        label(l->s, (struct rect){MARGIN,283,BODY_WIDTH,85},
              "Cannot read auth.dat. Protected actions are locked.", 32, INK, true, LEFT);
        return;
    }
    setting(l, 334, "Password", false);
    label(l->s, (struct rect){540,284,472,100}, set ? "Set" : "Not set", 35, INK, true, RIGHT);
    setting(l, 453, "Settings access", true);
    if (v->unlocked && set)
        control(l, (struct rect){710,412,302,82}, KV_PASSWORD_LOCK, "Lock now", false, true);
    else
        label(l->s, (struct rect){540,403,472,100}, set ? "Locked" : "Open", 35, INK, true, RIGHT);
    control(l, (struct rect){MARGIN,555,set ? 462 : BODY_WIDTH,100},
            KV_PASSWORD_SET, set ? "Change password" : "Set password", true, true);
    if (set)
        control(l, (struct rect){550,555,462,100}, KV_PASSWORD_REMOVE, "Remove password", false, true);
    section(l->s, 765, set ? "When to verify" : "If you set a password");
    const struct { const char *name, *detail; } rows[] = {
        {"Settings", "Before the first change. Locks on exit or after two idle minutes."},
        {"Local Terminal", "Each time you start a new terminal session."},
#ifdef KV_OTA
        {"App updates", "Separately for checking and installing."},
#endif
    };
    int count = sizeof(rows) / sizeof(rows[0]);
#ifdef KV_OTA
    if (!v->ota_enabled)
        --count;
#endif
    for (int i = 0; i < count; ++i) {
        int y = 833 + i * 132;
        label(l->s, (struct rect){MARGIN,y,BODY_WIDTH,45}, rows[i].name, 32, INK, true, LEFT);
        label(l->s, (struct rect){MARGIN,y+46,BODY_WIDTH,52}, rows[i].detail, 28, MUTED, false, LEFT);
    }
}

static bool sync_available(const struct kv_view *v)
{
#ifdef KV_OTA
    if (v->ota_busy)
        return false;
#endif
    return !v->syncing;
}

static void sync_control(struct layout *l, const struct kv_view *v, int y)
{
    control(l, (struct rect){MARGIN,y,BODY_WIDTH,98}, KV_SYNC,
            v->syncing ? "Syncing..." : v->remote_ready ? "Sync now" : "Remote not configured",
            true, sync_available(v) && v->remote_ready);
}

static const char weather_config_hint[] =
    "Set api_host, api_key and location=lon,lat in calendar.conf.";

static void format_count(char out[static 14], uint32_t count)
{
    char digits[11];
    snprintf(digits, sizeof(digits), "%" PRIu32, count);
    size_t length = strlen(digits);
    for (size_t i = 0; i < length; ++i) {
        if (i && (length - i) % 3 == 0)
            *out++ = ',';
        *out++ = digits[i];
    }
    *out = '\0';
}

static const char *weather_usage_status(const struct kv_view *v)
{
    if (!v->weather_usage_available)
        return "Usage unavailable";
    if (v->weather_limit_reached)
        return "Monthly limit reached";
    if (v->weather_error == KV_WEATHER_USAGE_ERROR)
        return "Could not record API attempts";
    return NULL;
}

static void weather_usage_summary(struct layout *l, const struct kv_view *v)
{
    char used[16] = "--", summary[40];
    if (v->weather_usage_available)
        format_count(used, v->weather_attempts);
    if (v->settings->weather_monthly_limit > 0) {
        char limit[16];
        format_count(limit, (uint32_t)v->settings->weather_monthly_limit);
        snprintf(summary, sizeof(summary), "%s / %s  >", used, limit);
    } else {
        snprintf(summary, sizeof(summary), "%s · Unlimited  >", used);
    }

    struct rect row = {MARGIN,1277,BODY_WIDTH,v->weather_ready ? KV_NAV_Y - 1277 : 80};
    const char *status = weather_usage_status(v);
    if (contains(row, l->x, l->y))
        l->hit = KV_WEATHER_USAGE_OPEN;
    if (status) {
        int center = row.y + row.height / 2;
        label(l->s, (struct rect){MARGIN,center-39,456,46}, "API usage this month", 33, INK, false, LEFT);
        label(l->s, (struct rect){MARGIN,center+7,456,33}, status, 26, MUTED, false, LEFT);
    } else {
        label(l->s, (struct rect){MARGIN,row.y,456,row.height}, "API usage this month", 33, INK, false, LEFT);
    }
    label(l->s, (struct rect){537,row.y,475,row.height}, summary, 30, INK, true, RIGHT);
    if (!v->weather_ready)
        label(l->s, (struct rect){MARGIN,1357,BODY_WIDTH,35}, weather_config_hint, 25, MUTED, false, LEFT);
}

static void weather_usage_settings(struct layout *l, const struct kv_view *v)
{
    char used[16] = "--", limit[16] = "Unlimited", details[64];
    if (v->weather_usage_available)
        format_count(used, v->weather_attempts);
    if (v->settings->weather_monthly_limit > 0)
        format_count(limit, (uint32_t)v->settings->weather_monthly_limit);

    section(l->s, 212, "Weather API usage");
    if (v->weather_usage_month) {
        snprintf(details, sizeof(details), "%04" PRIu32 "-%02" PRIu32 " · Device time",
                 v->weather_usage_month / 100, v->weather_usage_month % 100);
        label(l->s, (struct rect){MARGIN,260,BODY_WIDTH,56}, details, 29, MUTED, false, LEFT);
    }
    setting(l, 389, "Attempts this month", false);
    label(l->s, (struct rect){537,347,475,84}, used, 39, INK, true, RIGHT);
    setting(l, 512, "Monthly limit", true);
    snprintf(details, sizeof(details), "%s  >", limit);
    control(l, (struct rect){537,471,475,82}, KV_WEATHER_LIMIT_EDIT, details, false, true);
    label(l->s, (struct rect){MARGIN,597,BODY_WIDTH,56}, weather_usage_status(v), 30, INK, true, LEFT);
    control(l, (struct rect){MARGIN,817,BODY_WIDTH,98}, KV_WEATHER_USAGE_CLOSE, "Done", true, true);
}

static void weather_limit_settings(struct layout *l, const struct kv_view *v)
{
    char number[16] = "Enter a limit";
    bool entered = v->weather_limit_input > 0;
    if (entered)
        format_count(number, (uint32_t)v->weather_limit_input);
    section(l->s, 212, "Monthly limit");
    label(l->s, (struct rect){MARGIN,355,BODY_WIDTH,160}, number, 57, entered ? INK : MUTED, true, CENTER);
    if (l->s)
        draw_numeric_keys(l->s);
    control(l, duration_cell(0,1080,106), KV_WEATHER_LIMIT_CANCEL, "Cancel", false, true);
    control(l, duration_cell(1,1080,106), KV_WEATHER_LIMIT_UNLIMITED, "Unlimited", false, true);
    control(l, duration_cell(2,1080,106), KV_WEATHER_LIMIT_SAVE, "Apply", true, entered);
}

static void calendar_settings(struct layout *l, const struct kv_view *v)
{
    static const char *const sources[] = {"Local","Remote"};
    static const char *const hours[] = {"24-hour","12-hour"};
    static const char *const week[] = {"Monday","Sunday"};
    static const char *const enable[] = {"Off","On"};
    static const char *const units[] = {"°C","°F"};
    static const char *const periods[] = {"15","30","60","120"};
    const struct kv_settings *p = v->settings;
    if (v->calendar_settings == KV_CALENDAR_SETTINGS_WEATHER_USAGE) {
        weather_usage_settings(l, v);
        return;
    }
    if (v->calendar_settings == KV_CALENDAR_SETTINGS_WEATHER_LIMIT) {
        weather_limit_settings(l, v);
        return;
    }
    struct tm local = {0};
    localtime_r(&v->now, &local);
    int device_offset = (int)local.tm_gmtoff / 60;
    int offset = p->utc_offset_minutes == KV_ZONE_DEVICE ? device_offset : p->utc_offset_minutes;
    char zone[32], text[72];
    zone_name(zone, sizeof(zone), offset);
    if (v->calendar_settings == KV_CALENDAR_SETTINGS_ZONE) {
        section(l->s, 212, "Time zone");
        setting(l, 331, "Device default", false);
        zone_name(text, sizeof(text), device_offset);
        control(l, (struct rect){537,290,475,82}, KV_ZONE_RESET, text, p->utc_offset_minutes == KV_ZONE_DEVICE, true);
        setting(l, 470, "Manual offset", true);
        stepper(l, 470, zone, KV_ZONE_DOWN, offset > KV_ZONE_MIN, offset < KV_ZONE_MAX);
        label(l->s, (struct rect){MARGIN,563,BODY_WIDTH,62},
              "The offset applies only to the local calendar.", 32, MUTED, false, LEFT);
        control(l, (struct rect){MARGIN,690,BODY_WIDTH,98}, KV_ZONE_CLOSE, "Done", true, true);
        return;
    }
    setting(l, 222, "Calendar source", true);
    options(l, 222, sources, 2, KV_SOURCE_LOCAL, p->remote, true);
    if (p->remote) {
        section(l->s, 350, "Image sync");
        setting(l, 479, "Sync interval", false);
        duration(text, sizeof(text), v->sync_interval_seconds);
        stepper(l, 479, text, KV_INTERVAL_DOWN, v->sync_interval_seconds > KV_MIN_INTERVAL,
                v->sync_interval_seconds < KV_MAX_INTERVAL);
        setting(l, 618, "Last sync", false);
        label(l->s, (struct rect){525,570,487,96}, last_sync(v), 33, INK, true, RIGHT);
        sync_control(l, v, 729);
    } else {
        section(l->s, 345, "Local display");
        setting(l, 458, "Time format", false);
        options(l, 458, hours, 2, KV_TIME_24, p->h12, true);
        setting(l, 575, "Time zone", false);
        snprintf(text, sizeof(text), "%s   %s  >", p->utc_offset_minutes == KV_ZONE_DEVICE ? "Device default" : "Manual", zone);
        struct rect zone_box = {533,523,479,104};
        label(l->s, zone_box, text, 31, INK, false, RIGHT);
        if (contains(zone_box, l->x, l->y))
            l->hit = KV_ZONE_OPEN;
        setting(l, 692, "Week starts on", true);
        options(l, 692, week, 2, KV_WEEK_MONDAY, p->sunday, true);
        section(l->s, 812, "Weather");
        label(l->s, (struct rect){625,770,387,84}, v->weather_ready ? "Optional" : "Not configured", 28, MUTED, false, RIGHT);
        setting(l, 924, "Enable weather", false);
        options(l, 924, enable, 2, KV_WEATHER_OFF, p->weather, true);
        setting(l, 1041, "Temperature unit", false);
        options(l, 1041, units, 2, KV_UNIT_C, p->fahrenheit, true);
        setting(l, 1158, "Update interval (min)", false);
        int selected = p->weather_minutes == 15 ? 0 : p->weather_minutes == 30 ? 1 : p->weather_minutes == 60 ? 2 : 3;
        options(l, 1158, periods, 4, KV_WEATHER_15, selected, p->weather);
    }
    if (l->s)
        rule(l->s, 1276, RULE);
    if (p->remote)
        label(l->s, (struct rect){MARGIN,1278,BODY_WIDTH,114},
              "Set url in calendar.conf. Add client_key if required.", 28, MUTED, false, LEFT);
    else
        weather_usage_summary(l, v);
}

static void settings_page(struct layout *l, const struct kv_view *v)
{
    static const char *const tabs[] = {"Calendar", "Hardware", "Security"};
    label(l->s, (struct rect){MARGIN,0,325,140}, "Settings", 53, INK, true, LEFT);
    if (l->s)
        rule(l->s, 139, INK);
    for (int i = 0; i < 3; ++i) {
        struct rect r = {403 + i * 203, 0, 203, 140};
        bool active = i == (int)v->tab;
        label(l->s, r, tabs[i], 32, active ? INK : MUTED, active, CENTER);
        if (l->s && active) {
            int width = 89;
            fill(l->s, (struct rect){r.x + (r.width - width) / 2,102,width,5}, INK);
        }
        if (contains(r, l->x, l->y))
            l->hit = KV_SHOW_CALENDAR + i;
    }
    if (v->tab == KV_TAB_HARDWARE)
        hardware(l, v);
    else if (v->tab == KV_TAB_SECURITY)
        security(l, v);
    else
        calendar_settings(l, v);
    label(l->s, (struct rect){MARGIN,1210,BODY_WIDTH,62}, v->message, 25, INK, true, LEFT);
}

static void field(struct surface *s, int x, int y, const char *title, const char *text, int size)
{
    label(s, (struct rect){x,y,456,40}, title, 29, MUTED, false, LEFT);
    label(s, (struct rect){x,y+45,456,size + 17}, value(text), size, INK, true, LEFT);
}

static bool power_available(const struct kv_view *v)
{
#ifdef KV_OTA
    if (v->ota_busy)
        return false;
#endif
    return !v->power_busy;
}

static void power_confirmation(struct layout *l, const struct kv_view *v)
{
    bool reboot = v->power_prompt == KV_POWER_REBOOT;
    heading(l->s, "Device power", v);
    label(l->s, (struct rect){MARGIN,425,BODY_WIDTH,100},
          reboot ? "Reboot Kindle?" : "Power off Kindle?", 55, INK, true, CENTER);
    control(l, (struct rect){MARGIN,600,456,96}, KV_POWER_CANCEL, "Cancel", false, true);
    control(l, (struct rect){552,600,460,96}, KV_POWER_CONFIRM,
            reboot ? "Reboot" : "Power off", true, power_available(v));
}

static void device_page(struct layout *l, const struct kv_view *v)
{
    struct surface *s = l->s;
    bool remote = v->settings->remote;
    if (s) {
        heading(s, "Device info", v);
        char text[48];
        snprintf(text, sizeof(text), "%s%s", value(v->battery), v->battery && *v->battery ? "%" : "");
        field(s, MARGIN, 174, "Battery", text, 70);
        field(s, 552, 197, "Power", v->charging, 35);
        rule(s, 335, RULE);
        field(s, MARGIN, 357, "Battery temp", v->battery_temperature, 35);
        field(s, 552, 357, "Load (1 / 5 / 15 min)", v->load_average, 35);
        rule(s, 478, RULE);
        field(s, MARGIN, 502, "Wi-Fi", v->wifi, 35);
        field(s, 552, 502, "Free storage", v->storage, 35);
        rule(s, 623, RULE);
        field(s, MARGIN, 647, "Firmware", v->firmware, 35);
        field(s, 552, 647, "App version", v->app_version, 35);
        rule(s, 768, INK);
        field(s, MARGIN, 797, "Calendar source", remote ? "Remote" : "Local", 35);
        const char *status = !v->settings->weather ? "Weather off" : !v->weather_ready ? "Not configured" : "Never";
        if (v->settings->weather && v->weather_ready && v->weather && v->weather->updated_at) {
            time_t stamp = (time_t)v->weather->updated_at;
            struct tm tm;
            if (localtime_r(&stamp, &tm) && strftime(text, sizeof(text), "%b %d, %H:%M:%S", &tm))
                status = text;
        }
        field(s, 552, 797, remote ? "Last calendar sync" : "Last weather update",
              remote ? last_sync(v) : status, 35);
    }
    int y = 938;
    if (remote) {
        sync_control(l, v, y);
        y += 120;
    }
    label(s, (struct rect){MARGIN,y,BODY_WIDTH,42}, v->message, 26, MUTED, false, LEFT);
#ifdef KV_OTA
    if (v->ota_enabled) {
        y += 46;
        if (s)
            rule(s, y, INK);
        bool enabled = v->ota_ready && !v->syncing && !v->ota_busy && !v->power_busy;
        label(s, (struct rect){MARGIN,y+10,419,76}, "App updates", 36, INK, true, LEFT);
        control(l, (struct rect){500,y+10,230,76}, KV_CHECK_OTA, "Check", false, enabled);
        if (v->ota_available)
            control(l, (struct rect){749,y+10,263,76}, KV_DOWNLOAD_OTA,
#ifdef KV_DESKTOP
                    "Download",
#else
                    "Install",
#endif
                    true, enabled);
        label(s, (struct rect){MARGIN,y+89,BODY_WIDTH,48},
              v->ota_ready ? v->ota_message : "Check update settings and the built-in signing key.",
              28, INK, true, LEFT);
    }
#endif
    label(s, (struct rect){MARGIN,1245,BODY_WIDTH,35}, v->power_message, 25, MUTED, false, LEFT);
    control(l, (struct rect){MARGIN,1282,456,84}, KV_POWER_OFF, "Power off", false, power_available(v));
    control(l, (struct rect){552,1282,460,84}, KV_POWER_REBOOT, "Reboot", false, power_available(v));
}

static bool remote_error(const struct kv_view *v)
{
    return v->calendar_offline || v->server_unavailable || v->auth_failed || !v->remote_ready;
}

static void placeholder(struct layout *l, const struct kv_view *v)
{
    struct surface *s = l->s;
    const char *title = !v->remote_ready ? "Remote not configured" :
                        v->calendar_offline ? "Network disconnected" :
                        v->auth_failed ? "Authentication failed" :
                        v->server_unavailable ? "Server unavailable" :
                        v->chart_loading ? "Loading chart" :
                        v->syncing ? "Loading calendar" : "Calendar unavailable";
    const char *hint = !v->remote_ready ? "Check url and optional client_key in calendar.conf." :
                       v->auth_failed ? "Check client_key in calendar.conf." :
                       remote_error(v) ? "Will retry automatically." : "Waiting for a calendar image.";
    if (s) {
        disk(s, 536, 345, 74, INK);
        disk(s, 536, 345, 66, PAPER);
        label(s, (struct rect){460,265,152,152}, remote_error(v) ? "!" : "...", 94, INK, true, CENTER);
    }
    label(s, (struct rect){MARGIN,470,BODY_WIDTH,112}, title, 61, INK, true, CENTER);
    label(s, (struct rect){MARGIN,590,BODY_WIDTH,74}, hint, 37, MUTED, false, CENTER);
    label(s, (struct rect){MARGIN,728,BODY_WIDTH,67}, "Last sync", 31, MUTED, false, CENTER);
    label(s, (struct rect){MARGIN,795,BODY_WIDTH,72}, last_sync(v), 40, INK, true, CENTER);
    if (v->remote_ready)
        control(l, (struct rect){341,936,390,101}, KV_SYNC, v->syncing ? "Retrying..." : "Retry",
                true, sync_available(v));
}

enum kv_action kv_hit(const struct kv_view *v, int x, int y)
{
    if (x < 0 || x >= KV_WIDTH || y < 0 || y >= KV_HEIGHT)
        return KV_NONE;
    struct layout l = {.x = x, .y = y};
    if (v->power_prompt) {
        power_confirmation(&l, v);
        return l.hit;
    }
    if (y >= KV_NAV_Y)
        return page_actions[x * KV_PAGE_COUNT / KV_WIDTH];
    if (v->auth || v->terminal)
        return KV_NONE;
    if (v->page == KV_DEVICE)
        device_page(&l, v);
    else if (v->page == KV_SETTINGS)
        settings_page(&l, v);
    else if (v->page == KV_CALENDAR && !v->settings->remote)
        return local_hit(v, x, y);
    else if (v->page == KV_CALENDAR &&
             (remote_error(v) || !v->calendar_path || !*v->calendar_path || v->chart_loading))
        placeholder(&l, v);
    else if (v->page == KV_TOOLS && v->tools->page == KV_TOOLS_MENU) {
        if (contains(tool_menu_button(3), x, y))
            return KV_OPEN_TERMINAL;
        if (contains(tool_menu_button(4), x, y))
            return KV_CLEAN_SCREEN;
    }
    return l.hit;
}

static void draw_tool_clock(struct surface *surface, int64_t seconds)
{
    char time[32];
    snprintf(time, sizeof(time), "%02" PRId64 ":%02" PRId64 ":%02" PRId64,
             seconds / 3600, seconds / 60 % 60, seconds % 60);
    int scale = BODY_WIDTH / ((int)strlen(time) * 6 - 1);
    centered_text(surface, timer_clock, time, scale < 18 ? scale : 18, 0);
}

static void draw_tool_timer(struct surface *surface, const struct kv_view *view)
{
    const struct kv_tools *tools = view->tools;
    const struct kv_timer *timer = kv_tools_active_timer(tools);
    bool countdown = tools->page == KV_TOOL_COUNTDOWN;

    draw_tool_clock(surface, view->timer_seconds);
    if (countdown && tools->countdown_done) {
        struct rect notice = {MARGIN, 534, BODY_WIDTH, 55};
        fill(surface, notice, INK);
        centered_text(surface, notice, "Time's up", 6, PAPER);
    }
    button(surface, timer_toggle, timer->running ? "Pause" : "Start", 6, true);
    button(surface, timer_reset, "Reset", 6, false);
    if (countdown && !timer->running)
        button(surface, duration_edit, "Set duration", 6, false);
    rule(surface, 962, INK);
    draw_text(surface, MARGIN, 1002, BODY_WIDTH, "PagePress shortcuts", 5, INK);
    draw_text(surface, MARGIN, 1092, BODY_WIDTH, "Next page", 4, MUTED);
    draw_text(surface, MARGIN, 1180, BODY_WIDTH, "Previous page", 4, MUTED);
    label(surface, (struct rect){550, 1080, 462, 54}, "Start or pause", 32, INK, true, RIGHT);
    label(surface, (struct rect){550, 1168, 462, 54}, "Reset", 32, INK, true, RIGHT);
    if (countdown)
        draw_text(surface, MARGIN, 1284, BODY_WIDTH, "When time is up, press either side key to stop flashing.", 4, MUTED);
}

static void draw_duration_fields(struct surface *surface, const struct kv_countdown_edit *edit)
{
    static const char *const labels[] = {"Hours", "Minutes", "Seconds"};
    for (enum kv_countdown_field field = KV_COUNTDOWN_HOURS; field < KV_COUNTDOWN_FIELD_COUNT; ++field) {
        struct rect bounds = duration_cell(field, DURATION_FIELDS_TOP, DURATION_FIELD_HEIGHT);
        bool selected = edit->field == field;
        uint8_t gray = selected ? PAPER : INK;
        button_frame(surface, bounds, selected);
        struct rect label = {bounds.x, bounds.y + 9, bounds.width, 38};
        centered_text(surface, label, labels[field], 5, gray);
        char value[16];
        snprintf(value, sizeof(value), "%02d", edit->values[field]);
        struct rect number = {bounds.x, bounds.y + 47, bounds.width, bounds.height - 47};
        centered_text(surface, number, value, 12, gray);
    }
    if (edit->error)
        draw_text(surface, MARGIN, DURATION_ERROR_Y, BODY_WIDTH, edit->error, 4, INK);
}

static void draw_card_lines(struct surface *surface, int y, const char *text)
{
    while (*text) {
        char line[37];
        size_t length = strnlen(text, sizeof(line) - 1);
        memcpy(line, text, length);
        line[length] = '\0';
        draw_bitmap_text(surface, MARGIN, y, BODY_WIDTH, line, 4, INK, true);
        text += length;
        y += 40;
    }
}

static void draw_qr(struct surface *surface, const struct kv_qr *qr, const char *prompt)
{
    /* Integer module sizes and at least four white modules on all sides. */
    enum { MODULE = 10, QR_TOP = 592 };
    int left = (KV_WIDTH - KV_QR_SIZE * MODULE) / 2;
    for (int y = 0; y < KV_QR_SIZE; ++y)
        for (int x = 0; x < KV_QR_SIZE; ++x)
            if (qr->dark[y][x])
                fill(surface, (struct rect){left + x * MODULE, QR_TOP + y * MODULE, MODULE, MODULE}, 0);
    centered_text(surface, (struct rect){MARGIN, 1204, BODY_WIDTH, 32}, prompt, 4, MUTED);
}

static void draw_qr_cards(struct surface *surface, const struct kv_tools *tools)
{
    button(surface, qr_card_button(0), "Guest Wi-Fi", 6, false);
    for (int index = 0; index < tools->card_count; ++index) {
        struct rect bounds = qr_card_button(index + 1);
        button_frame(surface, bounds, false);
        centered_bitmap_text(surface, bounds, tools->cards[index].title, 6, INK, true);
    }
    if (tools->card_count < KV_QR_CARD_LIMIT)
        button(surface, qr_card_button(tools->card_count + 1), "+ Add card", 6, true);
}

static void draw_qr_card(struct surface *surface, const struct kv_tools *tools)
{
    const struct kv_qr_card *card = &tools->cards[tools->card_index];
    centered_bitmap_text(surface, (struct rect){MARGIN, 340, BODY_WIDTH, 100}, card->title, 6, INK, true);
    draw_card_lines(surface, 462, card->note);
    draw_qr(surface, &tools->card_qr, "Scan with your phone");
    button(surface, card_footer, "Edit card", 5, false);
}

static void draw_wifi_card(struct surface *surface, const struct kv_tools *tools)
{
    if (!tools->wifi.ssid[0]) {
        draw_text(surface, MARGIN, 378, BODY_WIDTH, "No network saved", 6, INK);
        button(surface, wifi_setup, "Set up Wi-Fi", 6, true);
        return;
    }
    draw_text(surface, MARGIN, 334, BODY_WIDTH, "SSID", 4, MUTED);
    draw_card_lines(surface, 371, tools->wifi.ssid);
    draw_text(surface, MARGIN, 425, BODY_WIDTH, "Password", 4, MUTED);
    draw_card_lines(surface, 462, tools->wifi.open ? "Open network" : tools->wifi.passphrase);
    draw_qr(surface, &tools->wifi_qr, "Scan to join");
    button(surface, card_footer, "Edit Wi-Fi", 5, false);
}

static void draw_card_field(struct surface *surface, struct rect bounds, const char *title,
                            const char *text, bool active, bool masked)
{
    draw_text(surface, bounds.x, bounds.y - 39, bounds.width, title, 4, MUTED);
    fill(surface, bounds, active ? INK : RULE);
    int border = active ? 4 : 2;
    fill(surface, (struct rect){bounds.x + border, bounds.y + border,
                                bounds.width - 2 * border, bounds.height - 2 * border}, PAPER);
    char field[KV_QR_CAPACITY + 2];
    size_t length = strlen(text);
    if (masked)
        memset(field, '*', length);
    else
        memcpy(field, text, length);
    if (active)
        field[length++] = '|';
    field[length] = '\0';
    int width = bounds.width - 30;
    int scale = length > (size_t)((width + 4) / 24) ? 3 : 4;
    size_t visible = (width + scale) / (6 * scale);
    char *display = field;
    if (active && length > visible) {
        display += length - visible;
        *display = '<';
    }
    draw_bitmap_text(surface, bounds.x + 15, bounds.y + (bounds.height - 7 * scale) / 2,
                     width, display, scale, INK, true);
}

static void draw_wifi_fields(struct surface *surface, const struct kv_tools *tools)
{
    draw_card_field(surface, card_title_field, "Network name", tools->wifi_draft.ssid,
                    tools->card_field == KV_CARD_TITLE, false);
    if (tools->wifi_draft.open) {
        draw_card_field(surface, wifi_passphrase, "Passphrase", "Open network", false, false);
    } else {
        draw_card_field(surface, wifi_passphrase, "Passphrase", tools->wifi_draft.passphrase,
                        tools->card_field == KV_CARD_CONTENT, !tools->reveal_passphrase);
        button(surface, wifi_reveal, tools->reveal_passphrase ? "Hide" : "Show", 4, false);
    }
    draw_text(surface, MARGIN, 613, 360, "Security", 5, MUTED);
    button(surface, wifi_wpa, "WPA / WPA2", 4, !tools->wifi_draft.open);
    button(surface, wifi_open, "Open", 4, tools->wifi_draft.open);
}

static void draw_card_fields(struct surface *surface, const struct kv_tools *tools)
{
    if (tools->page == KV_TOOL_WIFI_EDIT) {
        draw_wifi_fields(surface, tools);
    } else {
        const struct kv_qr_card *draft = &tools->card_draft;
        draw_card_field(surface, card_title_field, "Title", draft->title,
                        tools->card_field == KV_CARD_TITLE, false);
        draw_card_field(surface, card_content_field, "QR content (URL or text)", draft->content,
                        tools->card_field == KV_CARD_CONTENT, false);
        draw_card_field(surface, card_note_field, "Note (optional)", draft->note,
                        tools->card_field == KV_CARD_NOTE, false);
    }

    if (tools->card_error)
        draw_text(surface, MARGIN, 708, BODY_WIDTH, tools->card_error, 4, INK);
}

static void draw_keys(struct surface *surface, bool caps, bool symbols)
{
    for (int row = 0; row < 4; ++row) {
        int count = (int)strlen(card_keys[symbols][row]);
        for (int col = 0; col < count; ++col) {
            struct rect bounds = card_key_button(row, col, count);
            char key[] = {card_key(caps, symbols, row, col), '\0'};
            button_frame(surface, bounds, false);
            label(surface, bounds, key, 42, INK, false, CENTER);
        }
    }
    for (size_t i = 0; i < sizeof(card_key_controls) / sizeof(card_key_controls[0]); ++i) {
        enum kv_tool_action action = card_key_controls[i].action;
        bool selected = action == KV_TOOL_CARD_CAPS ? caps && !symbols :
                        action == KV_TOOL_CARD_SYMBOLS && symbols;
        button(surface, card_key_controls[i].bounds, card_key_controls[i].label, 4, selected);
    }
}

static void menu_icon(struct surface *s, int icon, int y)
{
    int x = 98;
    switch (icon) {
    case 0:
        disk(s, x, y+4, 29, INK);
        disk(s, x, y+4, 24, PAPER);
        line(s,x-9,y-34,x+9,y-34,5);
        line(s,x,y-34,x,y-25,5);
        line(s,x+21,y-17,x+29,y-25,5);
        line(s,x,y+4,x+12,y-9,5);
        break;
    case 1:
        for (int sign = -1; sign <= 1; sign += 2) {
            int edge = y + sign*32;
            line(s,x-23,edge,x+23,edge,5);
            for (int dx = -20; dx <= 20; dx += 40) {
                line(s,x+dx,edge,x+dx,y+sign*17,5);
                line(s,x+dx,y+sign*17,x,y,5);
            }
            line(s,x-11,y+sign*18,x+11,y+sign*18,4);
        }
        break;
    case 2:
        for (int i = 0; i < 3; ++i) {
            int left = x - 32 + (i == 1 ? 40 : 0);
            int top = y - 32 + (i == 2 ? 40 : 0);
            fill(s, (struct rect){left, top, 27, 27}, INK);
            fill(s, (struct rect){left+5, top+5, 17, 17}, PAPER);
            fill(s, (struct rect){left+10, top+10, 7, 7}, INK);
        }
        line(s,x+8,y+8,x+8,y+31,6);
        line(s,x+8,y+8,x+19,y+8,6);
        line(s,x+19,y+8,x+19,y+19,6);
        line(s,x+19,y+19,x+31,y+19,6);
        disk(s,x+31,y+31,4,INK);
        break;
    case 3:
        fill(s, (struct rect){x-34,y-31,68,62}, INK);
        fill(s, (struct rect){x-29,y-26,58,52}, PAPER);
        line(s,x-18,y-12,x-6,y,5);
        line(s,x-18,y+12,x-6,y,5);
        line(s,x+4,y+12,x+19,y+12,5);
        break;
    case 4:
        fill(s, (struct rect){x-32,y-28,62,62}, INK);
        fill(s, (struct rect){x-27,y-23,52,52}, PAPER);
        fill(s, (struct rect){x-1,y-32,36,33}, PAPER);
        for (int i = 0; i < 2; ++i) {
            int r = 13 + 4*i, cx = x-9+i*28, cy = y+9-i*29;
            for (int d = -r; d <= r; ++d) {
                int half = (r - abs(d)) * (r - abs(d)) / r;
                fill(s, (struct rect){cx-half,cy+d,2*half+1,1}, INK);
            }
        }
        break;
    }
}

static void draw_menu(struct surface *s, const struct kv_view *v)
{
    const char *details[] = {
        "Measure elapsed time",
        v->tools->countdown_done ? "Time's up" : "Start a timer",
        "Guest Wi-Fi and saved cards",
        v->auth_status < 0 ? "Cannot read auth.dat" : v->auth_status ?
            "On this Kindle  /  Password required" : "On this Kindle  /  No password required",
        "Press either side key to stop screen cleaning.",
    };
    for (int i = 0; i < 5; ++i) {
        struct rect row = tool_menu_button(i);
        int y = row.y + row.height / 2;
        menu_icon(s, i, y);
        const char *title = i < 3 ? tool_menu[i].label : i == 3 ? "Local Terminal" : "Clean";
        label(s, (struct rect){172,y-63,774,69}, title, 44, INK, true, LEFT);
        label(s, (struct rect){172,y+10,774,55}, details[i], 31, MUTED, false, LEFT);
        line(s,982,y-15,997,y,4);
        line(s,997,y,982,y+15,4);
        fill(s, (struct rect){MARGIN,row.y+row.height-2,BODY_WIDTH,2}, RULE);
    }
    label(s, (struct rect){MARGIN,1276,BODY_WIDTH,100}, v->message, 28, INK, true, LEFT);
}

static const struct rect key_exit = {794,26,218,89};
static const struct rect key_enter = {588,1240,424,98};
static const struct rect key_extra = {MARGIN,1240,502,98};
static const struct rect term_keys[] = {
    {60,614,213,90}, {304,614,213,90}, {548,614,213,90}, {792,614,220,90},
};
static const enum kv_tool_action term_actions[] = {KV_KEY_UP, KV_KEY_DOWN, KV_KEY_PGUP, KV_KEY_PGDN};

static struct rect password_box(int field)
{
    return (struct rect){MARGIN,309 + field * 168,BODY_WIDTH,95};
}

struct kv_tool_input kv_keyboard_hit(const struct kv_view *v, int x, int y)
{
    if (!v->auth && !v->terminal)
        return (struct kv_tool_input){0};
    if (v->terminal && contains(key_exit, x, y))
        return (struct kv_tool_input){KV_KEY_EXIT, 0};
    if (contains(key_enter, x, y))
        return (struct kv_tool_input){KV_KEY_ENTER, 0};
    if (contains(key_extra, x, y))
        return (struct kv_tool_input){v->terminal ? KV_KEY_INTERRUPT : KV_KEY_EXIT, 0};
    if (v->auth) {
        for (int i = 0; i <= (v->auth->prompt == KV_SETUP); ++i)
            if (contains(password_box(i), x, y))
                return (struct kv_tool_input){KV_TOOL_CARD_FOCUS, i};
    } else {
        for (int i = 0; i < 4; ++i)
            if (contains(term_keys[i], x, y))
                return (struct kv_tool_input){term_actions[i], 0};
    }
    bool caps = v->auth ? v->auth->caps : v->terminal->caps;
    bool symbols = v->auth ? v->auth->symbols : v->terminal->symbols;
    return keyboard_key(caps, symbols, x, y);
}

static void draw_input(struct surface *s, const struct kv_view *v)
{
    const struct kv_auth *a = v->auth;
    const struct kv_terminal *t = v->terminal;
    label(s, (struct rect){MARGIN,0,698,140}, a ? a->title : "Local Terminal", 51, INK, true, LEFT);
    rule(s, 139, INK);
    if (a)
        battery(s, v, 70);
    else
        button(s, key_exit, "Exit", 4, false);
    if (a) {
        bool setup = a->prompt == KV_SETUP;
        label(s, (struct rect){MARGIN,158,BODY_WIDTH,64},
              setup ? "Enter your new password twice." : "Verify your password to continue.", 31, MUTED, false, LEFT);
        for (int i = 0; i <= setup; ++i) {
            struct rect r = password_box(i);
            label(s, (struct rect){MARGIN,r.y-57,BODY_WIDTH,48},
                  !setup ? "Current password" : i ? "Confirm password" : "New password", 29, MUTED, false, LEFT);
            int weight = a->active == i ? 6 : 2;
            fill(s, r, a->active == i ? INK : RULE);
            fill(s, (struct rect){r.x+weight,r.y+weight,r.width-2*weight,r.height-2*weight}, PAPER);
            size_t n = strlen(a->entry[i]);
            for (size_t k = 0; k < n; ++k)
                disk(s, r.x+22+(int)k*14, r.y+47, 5, INK);
        }
        label(s, (struct rect){MARGIN,594,BODY_WIDTH,92}, a->error, 32, INK, true, LEFT);
    } else {
        for (int i = 0; i < KV_TERM_ROWS; ++i)
            draw_bitmap_text(s, MARGIN, 154 + i * 26, BODY_WIDTH, kv_terminal_line(t,i), 3, INK, true);
        struct rect r = {MARGIN,526,BODY_WIDTH,72};
        button_frame(s, r, false);
        size_t n = strlen(t->input);
        draw_bitmap_text(s, MARGIN+15, 550, BODY_WIDTH-30, t->input + (n > 50 ? n-50 : 0), 3, INK, true);
        fill(s,(struct rect){MARGIN+15+18*(int)(n>50 ? 50:n),547,3,31},INK);
        static const char *const names[] = {"History -","History +","PgUp","PgDn"};
        for (int i = 0; i < 4; ++i)
            button(s, term_keys[i], names[i], 4, false);
    }
    draw_keys(s, a ? a->caps : t->caps, a ? a->symbols : t->symbols);
    button(s, key_extra, a ? "Cancel" : "Ctrl+C", 4, false);
    button(s, key_enter, !a ? "Enter" : a->prompt == KV_SETUP ? "Save password" : "Verify", 4, true);
}

static void draw_tools(struct surface *surface, const struct kv_view *view)
{
    const struct kv_tools *tools = view->tools;
    static const char *const titles[] = {
        [KV_TOOLS_MENU] = "Tools", [KV_TOOL_STOPWATCH] = "Stopwatch", [KV_TOOL_COUNTDOWN] = "Countdown",
        [KV_TOOL_COUNTDOWN_EDIT] = "Set duration",
        [KV_TOOL_QR_CARDS] = "QR Cards", [KV_TOOL_QR_CARD] = "QR Card",
        [KV_TOOL_QR_EDIT] = "Edit card", [KV_TOOL_QR_DELETE] = "Delete card?",
        [KV_TOOL_WIFI_CARD] = "Guest Wi-Fi", [KV_TOOL_WIFI_EDIT] = "Set up Wi-Fi",
    };
    bool adding = tools->page == KV_TOOL_QR_EDIT && tools->card_index == tools->card_count;
    heading(surface, adding ? "Add card" : titles[tools->page], view);
    if (tools->page != KV_TOOLS_MENU && tools->page != KV_TOOL_QR_DELETE) {
        const char *back = "< Tools";
        if (tools->page == KV_TOOL_COUNTDOWN_EDIT || tools->page == KV_TOOL_QR_EDIT)
            back = "Cancel";
        else if (tools->page == KV_TOOL_WIFI_EDIT)
            back = "< Wi-Fi";
        else if (tool_parent(tools) == KV_TOOL_QR_CARDS)
            back = "< Cards";
        button(surface, tools_back, back, 4, false);
    }

    switch (tools->page) {
    case KV_TOOLS_MENU:
        draw_menu(surface, view);
        break;
    case KV_TOOL_STOPWATCH:
    case KV_TOOL_COUNTDOWN:
        draw_tool_timer(surface, view);
        break;
    case KV_TOOL_COUNTDOWN_EDIT:
        draw_duration_fields(surface, &tools->countdown_edit);
        draw_numeric_keys(surface);
        button(surface, duration_save, "Apply", 6, true);
        break;
    case KV_TOOL_QR_CARDS:
        draw_qr_cards(surface, tools);
        break;
    case KV_TOOL_QR_CARD:
        draw_qr_card(surface, tools);
        break;
    case KV_TOOL_WIFI_CARD:
        draw_wifi_card(surface, tools);
        break;
    case KV_TOOL_WIFI_EDIT:
    case KV_TOOL_QR_EDIT:
        draw_card_fields(surface, tools);
        draw_keys(surface, tools->caps, tools->symbols);
        if (tools->page == KV_TOOL_WIFI_EDIT) {
            button(surface, card_footer, "Save Wi-Fi card", 5, true);
        } else if (adding) {
            button(surface, card_footer, "Save card", 5, true);
        } else {
            button(surface, card_edit_delete, "Delete card", 5, false);
            button(surface, card_edit_save, "Save card", 5, true);
        }
        break;
    case KV_TOOL_QR_DELETE: {
        const char *title = tools->cards[tools->card_index].title;
        centered_bitmap_text(surface, (struct rect){MARGIN, 340, BODY_WIDTH, 100}, title, 6, INK, true);
        button(surface, card_delete_cancel, "Cancel", 5, false);
        button(surface, card_delete_confirm, "Delete card", 5, true);
        if (tools->card_error)
            draw_text(surface, MARGIN, 652, BODY_WIDTH, tools->card_error, 5, INK);
        break;
    }
    }
}

static void draw_navigation(struct surface *surface, int y, const struct kv_view *view)
{
    fill(surface, (struct rect){0, y, KV_WIDTH, NAV_HEIGHT}, PAPER);
    fill(surface, (struct rect){0, y, KV_WIDTH, 2}, RULE);
    for (int index = 0; index < KV_PAGE_COUNT; ++index) {
        int left = index * KV_WIDTH / KV_PAGE_COUNT;
        int right = (index + 1) * KV_WIDTH / KV_PAGE_COUNT;
        struct rect tab = {left + 8, y + 2, right - left - 16, NAV_HEIGHT - 12};
        bool active = (enum kv_page)index == view->page;
        if (active) {
            int width = (right - left) / 3;
            fill(surface, (struct rect){(left + right - width) / 2, y + NAV_HEIGHT - 10, width, 5}, INK);
        }
        const char *text = active && index == KV_CALENDAR && view->calendar_detail ?
                           "< Calendar" : index == KV_TOOLS && view->tools->countdown_done ?
                           "Timer done" : page_labels[index];
        if (active && index == KV_CALENDAR && !view->calendar_detail && view->calendar_locked) {
            int text_width = measure(text, 28, true);
            int x = tab.x + (tab.width - text_width - 28) / 2;
            int top = tab.y + tab.height / 2 - 11;
            disk(surface, x + 10, top + 8, 8, INK);
            disk(surface, x + 10, top + 8, 5, PAPER);
            fill(surface, (struct rect){x, top + 9, 20, 13}, INK);
            tab.x = x + 28;
            tab.width = text_width;
        }
        label(surface, tab, text, 28, active ? INK : MUTED, active, CENTER);
    }
}

static void draw_page(struct surface *s, const struct kv_view *v, bool footer_only)
{
    struct layout l = {.s = s, .x = -1, .y = -1};
    if (footer_only) {
        draw_navigation(s, KV_NAV_Y, v);
        return;
    }
    if (v->power_prompt) {
        power_confirmation(&l, v);
        return;
    }
    if (v->auth || v->terminal)
        draw_input(s, v);
    else if (v->page == KV_DEVICE)
        device_page(&l, v);
    else if (v->page == KV_SETTINGS)
        settings_page(&l, v);
    else if (v->page == KV_TOOLS)
        draw_tools(s, v);
    else if (!v->settings->remote)
        draw_local(s, v);
    else
        placeholder(&l, v);
    draw_navigation(s, KV_NAV_Y, v);
}

static void big_endian(uint8_t out[4], uint32_t number)
{
    out[0] = (uint8_t)(number >> 24);
    out[1] = (uint8_t)(number >> 16);
    out[2] = (uint8_t)(number >> 8);
    out[3] = (uint8_t)number;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *bytes, size_t length)
{
    static const uint32_t table[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC,
        0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    for (size_t index = 0; index < length; ++index) {
        crc ^= bytes[index];
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return crc;
}

static unsigned read_u16(const uint8_t bytes[2])
{
    return ((unsigned)bytes[0] << 8) | bytes[1];
}

static uint32_t read_u32(const uint8_t bytes[4])
{
    return ((uint32_t)read_u16(bytes) << 16) | read_u16(bytes + 2);
}

static void read_calendar_links(FILE *file, struct kv_calendar_links *links)
{
    enum { CHUNK_OFFSET = 33, ID_LENGTH = KV_VIEW_ID_SIZE - 1, RECORD_SIZE = 8 + ID_LENGTH };
    uint8_t header[CHUNK_OFFSET + 8];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, "\x89PNG\r\n\x1a\n", 8) != 0 ||
        memcmp(header + CHUNK_OFFSET + 4, "kvHT", 4) != 0)
        return;

    uint8_t data[1 + (KV_MAX_VIEWS - 1) * RECORD_SIZE];
    uint8_t checksum[4];
    size_t length = read_u32(header + CHUNK_OFFSET);
    if (length <= 1 || length > sizeof(data) || (length - 1) % RECORD_SIZE != 0 ||
        fread(data, 1, length, file) != length || data[0] != 1 ||
        fread(checksum, 1, sizeof(checksum), file) != sizeof(checksum))
        return;
    uint32_t crc = crc32_update(UINT32_MAX, header + CHUNK_OFFSET + 4, 4);
    if (~crc32_update(crc, data, length) != read_u32(checksum))
        return;

    size_t count = (length - 1) / RECORD_SIZE;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *record = data + 1 + i * RECORD_SIZE;
        struct kv_calendar_link *link = &links->entries[i];
        link->left = read_u16(record);
        link->top = read_u16(record + 2);
        link->right = read_u16(record + 4);
        link->bottom = read_u16(record + 6);
        memcpy(link->view_id, record + 8, ID_LENGTH);
        link->view_id[ID_LENGTH] = '\0';
        if (link->left >= link->right || link->right > KV_WIDTH ||
            link->top >= link->bottom || link->bottom > KV_NAV_Y ||
            memcmp(link->view_id, "sensor-", 7) != 0 ||
            strspn(link->view_id + 7, "0123456789ABCDEF") != ID_LENGTH - 7)
            return;
    }
    links->count = count;
}

static bool png_start_chunk(FILE *file, const char type[4], size_t length, uint32_t *crc)
{
    uint8_t header_bytes[8];
    big_endian(header_bytes, (uint32_t)length);
    memcpy(header_bytes + 4, type, 4);
    *crc = crc32_update(UINT32_MAX, header_bytes + 4, 4);
    return fwrite(header_bytes, 1, sizeof(header_bytes), file) == sizeof(header_bytes);
}

static bool png_data(FILE *file, const uint8_t *bytes, size_t length, uint32_t *crc)
{
    *crc = crc32_update(*crc, bytes, length);
    return fwrite(bytes, 1, length, file) == length;
}

static bool png_end_chunk(FILE *file, uint32_t crc)
{
    uint8_t bytes[4];
    big_endian(bytes, ~crc);
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static bool png_image_data(FILE *file, const uint8_t *pixels, size_t size)
{
    // A zlib stream with stored (uncompressed) blocks, requiring no Kindle-side codec.
    const uint8_t zlib_header[] = {0x78, 0x01};
    const size_t max_block = 65535;
    const uint32_t modulus = 65521;
    uint32_t crc;
    uint32_t a = 1, b = 0;
    size_t blocks = (size + max_block - 1) / max_block;
    if (!png_start_chunk(file, "IDAT", 6 + size + 5 * blocks, &crc) ||
        !png_data(file, zlib_header, sizeof(zlib_header), &crc))
        return false;

    while (size > 0) {
        uint16_t length = (uint16_t)(size > max_block ? max_block : size);
        uint16_t complement = (uint16_t)~length;
        uint8_t block[] = {(uint8_t)(length == size), (uint8_t)length, (uint8_t)(length >> 8),
                           (uint8_t)complement, (uint8_t)(complement >> 8)};
        if (!png_data(file, block, sizeof(block), &crc) || !png_data(file, pixels, length, &crc))
            return false;
        for (size_t index = 0; index < length; ++index) {
            a = (a + pixels[index]) % modulus;
            b = (b + a) % modulus;
        }
        size -= length;
        pixels += length;
    }

    uint8_t checksum[4];
    big_endian(checksum, (b << 16) | a);
    return png_data(file, checksum, sizeof(checksum), &crc) && png_end_chunk(file, crc);
}

static bool write_png(FILE *file, const uint8_t *rows, int width, int height)
{
    const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t header_bytes[13] = {[8] = 8}; // 8-bit grayscale, no interlace.
    big_endian(header_bytes, (uint32_t)width);
    big_endian(header_bytes + 4, (uint32_t)height);
    uint32_t crc;
    return fwrite(signature, 1, sizeof(signature), file) == sizeof(signature) &&
           png_start_chunk(file, "IHDR", sizeof(header_bytes), &crc) &&
           png_data(file, header_bytes, sizeof(header_bytes), &crc) && png_end_chunk(file, crc) &&
           png_image_data(file, rows, (size_t)height * (width + 1)) &&
           png_start_chunk(file, "IEND", 0, &crc) && png_end_chunk(file, crc);
}

static int show_png(const char *path, struct rect area, enum kv_refresh_mode mode, bool full)
{
#ifdef KV_DESKTOP
    (void)mode;
    (void)full;
    return kv_desktop_show_png(path, area.x, area.y, area.width, area.height);
#else
    char x[12], y[12];
    snprintf(x, sizeof(x), "%d", area.x);
    snprintf(y, sizeof(y), "%d", area.y);
    char *args[11];
    size_t count = 0;
    args[count++] = "eips";
    args[count++] = "-g";
    args[count++] = (char *)path;
    args[count++] = "-w";
    args[count++] = (char *)kv_refresh_mode_name(full ? KV_REFRESH_GC16 : mode);
    if (full)
        args[count++] = "-f";
    if (area.x || area.y) {
        args[count++] = "-x";
        args[count++] = x;
        args[count++] = "-y";
        args[count++] = y;
    }
    args[count] = NULL;
    return kv_run_eips(args);
#endif
}

static int show_calendar(const struct kv_view *view, struct kv_calendar_links *links)
{
    if (view->page != KV_CALENDAR || view->chart_loading || !view->calendar_path ||
        !*view->calendar_path)
        return -1;

    int fd = links ? open(view->calendar_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK) : -1;
    struct rect screen = {0, 0, KV_WIDTH, KV_HEIGHT};
    int result = show_png(view->calendar_path, screen, view->refresh_mode, view->full_refresh);
    if (fd >= 0) {
        struct stat opened, current;
        // A sync worker may replace the path while eips opens it.
        FILE *file = NULL;
        if (result == 0 && fstat(fd, &opened) == 0 && S_ISREG(opened.st_mode) &&
            stat(view->calendar_path, &current) == 0 &&
            opened.st_dev == current.st_dev && opened.st_ino == current.st_ino)
            file = fdopen(fd, "rb");
        if (file) {
            read_calendar_links(file, links);
            fclose(file);
        } else {
            close(fd);
        }
    }
    return result;
}

static char *create_clean_frame(bool black)
{
    struct surface surface = {.height = KV_HEIGHT};
    surface.rows = malloc((size_t)surface.height * SCANLINE);
    if (!surface.rows)
        return NULL;
    for (int y = 0; y < surface.height; ++y) {
        uint8_t *row = surface.rows + (size_t)y * SCANLINE;
        row[0] = 0;
        memset(row + 1, black ? 0 : PAPER, KV_WIDTH);
    }
    char *path = strdup("/tmp/kv-clean.XXXXXX.png");
    if (!path) {
        free(surface.rows);
        return NULL;
    }
    int fd = mkstemps(path, 4);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "wb");
    bool ok = file && write_png(file, surface.rows, KV_WIDTH, surface.height);
    free(surface.rows);
    if (file)
        ok = (fclose(file) == 0) && ok;
    else if (fd >= 0)
        close(fd);
    if (ok)
        return path;
    if (fd >= 0)
        unlink(path);
    free(path);
    return NULL;
}

int kv_draw_clean_frame(struct kv_clean_frames *frames, bool black)
{
    char **path = &frames->paths[black];
    if (!*path)
        *path = create_clean_frame(black);
    struct rect screen = {0, 0, KV_WIDTH, KV_HEIGHT};
    return *path ? show_png(*path, screen, KV_REFRESH_GC16, false) : -1;
}

void kv_clear_clean_frames(struct kv_clean_frames *frames)
{
    for (size_t i = 0; i < sizeof(frames->paths) / sizeof(frames->paths[0]); ++i) {
        if (frames->paths[i]) {
            unlink(frames->paths[i]);
            free(frames->paths[i]);
            frames->paths[i] = NULL;
        }
    }
}

static bool create_surface(struct surface *surface, int top, int height, enum kv_refresh_mode mode)
{
    *surface = (struct surface){
        .rows = malloc((size_t)height * SCANLINE),
        .top = top,
        .height = height,
        .monochrome = mode == KV_REFRESH_DU,
    };
    if (!surface->rows)
        return false;
    for (int y = 0; y < height; ++y) {
        uint8_t *row = surface->rows + (size_t)y * SCANLINE;
        row[0] = 0; // PNG scanline filter None.
        memset(row + 1, PAPER, KV_WIDTH);
    }
    return true;
}

static int present_region(const uint8_t *rows, struct rect area, const char *workdir,
                          enum kv_refresh_mode mode, bool full)
{
    const char suffix[] = "/kv-view.XXXXXX.png";
    char *path = malloc(strlen(workdir) + sizeof(suffix));
    if (!path)
        return -1;
    strcpy(path, workdir);
    strcat(path, suffix);
    int fd = mkstemps(path, 4);
    if (fd < 0) {
        free(path);
        return -1;
    }

    FILE *file = fdopen(fd, "wb");
    bool ok = file && write_png(file, rows, area.width, area.height);
    if (file)
        ok = (fclose(file) == 0) && ok;
    else
        close(fd);
    int result = ok ? show_png(path, area, mode, full) : -1;
    unlink(path);
    free(path);
    return result;
}

static int present_surface(const struct surface *surface, const char *workdir,
                           enum kv_refresh_mode mode, bool full)
{
    struct rect area = {0, surface->top, KV_WIDTH, surface->height};
    return present_region(surface->rows, area, workdir, mode, full);
}

/* Keep exactly one reference image for views with changing content. The
 * reference is valid only after all eips updates completed successfully. */
static uint8_t *previous_frame;
static time_t previous_frame_time;

static bool track_frame(const struct kv_view *view)
{
    return view->auth || view->terminal || view->page == KV_DEVICE ||
           (view->page == KV_CALENDAR && !view->settings->remote);
}

static void discard_frame(uint8_t *rows)
{
    if (rows) {
        explicit_bzero(rows, (size_t)SCANLINE * KV_HEIGHT);
        free(rows);
    }
}

static void replace_frame(uint8_t *rows)
{
    discard_frame(previous_frame);
    previous_frame = rows;
}

static int present_crop(const struct kv_view *view, const uint8_t *rows,
                        int left, int top, int right, int bottom)
{
    /* Both screen dimensions and the navigation boundary are multiples of 8. */
    left &= ~7;
    top &= ~7;
    right = (right + 7) & ~7;
    bottom = (bottom + 7) & ~7;
    struct rect area = {left, top, right - left, bottom - top};
    const uint8_t *src = rows + top * SCANLINE;
    if (area.width == KV_WIDTH)
        return present_region(src, area, view->workdir, view->refresh_mode, false);

    size_t stride = (size_t)area.width + 1;
    size_t size = stride * area.height;
    uint8_t *packed = malloc(size);
    if (!packed)
        return -1;
    for (int i = 0; i < area.height; ++i) {
        packed[i * stride] = 0;
        memcpy(packed + i * stride + 1, src + i * SCANLINE + 1 + left, area.width);
    }
    int result = present_region(packed, area, view->workdir, view->refresh_mode, false);
    explicit_bzero(packed, size);
    free(packed);
    return result;
}

static int present_changes(const struct kv_view *view, const uint8_t *rows, int height)
{
    /* Keep distant changes (e.g. battery, minutes, navigation) independent,
     * without spawning eips for each line or segment of a digit. */
    int left = KV_WIDTH, right = 0, top = 0, bottom = 0;
    for (int y = 0; y < height; ++y) {
        const uint8_t *a = rows + y * SCANLINE + 1;
        const uint8_t *b = previous_frame + y * SCANLINE + 1;
        if (!memcmp(a, b, KV_WIDTH))
            continue;
        if (bottom && (y - bottom >= 56 || (bottom <= KV_NAV_Y && y >= KV_NAV_Y))) {
            if (present_crop(view, rows, left, top, right, bottom) != 0)
                return -1;
            left = KV_WIDTH;
            right = bottom = 0;
        }
        if (!bottom)
            top = y;
        bottom = y + 1;
        for (int x = 0; x < left; ++x) {
            if (a[x] != b[x]) {
                left = x;
                break;
            }
        }
        for (int x = KV_WIDTH; x > right; --x) {
            if (a[x - 1] != b[x - 1]) {
                right = x;
                break;
            }
        }
    }
    return bottom ? present_crop(view, rows, left, top, right, bottom) : 0;
}

int kv_draw(struct kv_view *view, struct kv_calendar_links *links)
{
    replace_frame(NULL);
    if (links)
        links->count = 0;
    bool show_image = view->page == KV_CALENDAR && view->settings->remote && !remote_error(view) &&
                      !view->auth && !view->terminal && !view->chart_loading;
    int image_result = show_image ? show_calendar(view, links) : -1;
    /* A stalled display needs a retry, not a second eips call for a placeholder. */
    if (image_result == -ETIMEDOUT)
        return -1;
    bool footer_only = image_result == 0;
    /* A file can exist but fail to decode. Keep Retry active on the placeholder
     * and retry drawing after the next sync, even for an unchanged image. */
    if (show_image && !footer_only)
        view->calendar_path = NULL;
    struct surface surface;
    if (!create_surface(&surface, footer_only ? KV_NAV_Y : 0, footer_only ? NAV_HEIGHT : KV_HEIGHT,
                        view->refresh_mode))
        return -1;

    draw_page(&surface, view, footer_only);

    /* After a full calendar image, only the footer remains to draw. */
    int result = present_surface(&surface, view->workdir, view->refresh_mode,
                                 view->full_refresh && !footer_only);
    if (!footer_only && track_frame(view)) {
        if (result == 0) {
            previous_frame = surface.rows;
            previous_frame_time = view->now;
        } else
            discard_frame(surface.rows);
    } else {
        free(surface.rows);
    }
    return result;
}

int kv_draw_partial(const struct kv_view *view, unsigned updates)
{
    bool diff = track_frame(view);
    if (!diff && !(updates & KV_UPDATE_NAVIGATION))
        return 0;
    if (diff && !previous_frame)
        return -1; /* Request a full repaint. */
    struct surface surface;
    int height = diff ? KV_HEIGHT : NAV_HEIGHT;
    if (updates == KV_UPDATE_MINUTE && view->page == KV_CALENDAR && !view->settings->remote)
        height = local_minute_height(view, previous_frame_time);
    if (!create_surface(&surface, diff ? 0 : KV_NAV_Y, height, view->refresh_mode))
        return -1;
    draw_page(&surface, view, !diff);
    int result = diff ? present_changes(view, surface.rows, height) :
                        present_surface(&surface, view->workdir, view->refresh_mode, false);
    if (!diff || height < KV_HEIGHT) {
        if (diff && result == 0)
            memcpy(previous_frame, surface.rows, (size_t)height * SCANLINE);
        free(surface.rows);
    } else if (result == 0) {
        replace_frame(surface.rows);
    } else {
        discard_frame(surface.rows);
    }
    if (diff && result == 0)
        previous_frame_time = view->now;
    return result;
}

int kv_draw_tools_update(const struct kv_view *view, unsigned updates)
{
    struct surface surface;
    enum kv_refresh_mode mode = KV_REFRESH_DU;
    if (updates & KV_TOOL_UPDATE_DURATION) {
        mode = view->refresh_mode;
        if (!create_surface(&surface, DURATION_FIELDS_TOP, DURATION_FIELDS_BOTTOM - DURATION_FIELDS_TOP, mode))
            return -1;
        draw_duration_fields(&surface, &view->tools->countdown_edit);
    } else if (updates & KV_TOOL_UPDATE_CLOCK) {
        if (!create_surface(&surface, TOOL_CLOCK_TOP, TOOL_CLOCK_HEIGHT, KV_REFRESH_DU))
            return -1;
        draw_tool_clock(&surface, view->timer_seconds);
    } else {
        int top = updates & KV_TOOL_UPDATE_FIELDS ? CARD_FIELDS_TOP : CARD_KEYS_TOP;
        int bottom = updates & KV_TOOL_UPDATE_KEYS ? CARD_KEYS_BOTTOM : CARD_KEYS_TOP;
        if (view->tools->page == KV_TOOL_QR_EDIT)
            mode = view->refresh_mode;
        if (!create_surface(&surface, top, bottom - top, mode))
            return -1;
        if (updates & KV_TOOL_UPDATE_FIELDS)
            draw_card_fields(&surface, view->tools);
        if (updates & KV_TOOL_UPDATE_KEYS)
            draw_keys(&surface, view->tools->caps, view->tools->symbols);
    }
    int result = present_surface(&surface, view->workdir, mode, false);
    free(surface.rows);
    return result;
}
