#ifndef KV_TOOLS_H
#define KV_TOOLS_H

#include "qr.h"

enum kv_tool_page {
    KV_TOOLS_MENU,
    KV_TOOL_STOPWATCH,
    KV_TOOL_COUNTDOWN,
    KV_TOOL_COUNTDOWN_EDIT,
    KV_TOOL_QR_CARDS,
    KV_TOOL_WIFI_CARD,
    KV_TOOL_WIFI_EDIT,
    KV_TOOL_QR_CARD,
    KV_TOOL_QR_EDIT,
    KV_TOOL_QR_DELETE,
};

enum kv_tool_action {
    KV_TOOL_NONE,
    KV_TOOL_OPEN,
    KV_TOOL_TIMER_TOGGLE,
    KV_TOOL_TIMER_RESET,
    KV_TOOL_COUNTDOWN_EDIT_START,
    KV_TOOL_COUNTDOWN_FOCUS,
    KV_TOOL_COUNTDOWN_STEP_FIELD,
    KV_TOOL_COUNTDOWN_DIGIT,
    KV_TOOL_COUNTDOWN_ERASE,
    KV_TOOL_COUNTDOWN_CLEAR,
    KV_TOOL_COUNTDOWN_SAVE,
    KV_TOOL_WIFI_EDIT_START,
    KV_TOOL_WIFI_SECURITY,
    KV_TOOL_WIFI_REVEAL,
    KV_TOOL_CARD_SHOW,
    KV_TOOL_CARD_ADD,
    KV_TOOL_CARD_EDIT_START,
    KV_TOOL_CARD_DELETE_START,
    KV_TOOL_CARD_DELETE_CANCEL,
    KV_TOOL_CARD_DELETE_CONFIRM,
    KV_TOOL_CARD_SAVE,
    KV_TOOL_CARD_FOCUS,
    KV_TOOL_CARD_TYPE,
    KV_TOOL_CARD_ERASE,
    KV_TOOL_CARD_CLEAR,
    KV_TOOL_CARD_CAPS,
    KV_TOOL_CARD_SYMBOLS,
    KV_KEY_ENTER,
    KV_KEY_EXIT,
    KV_KEY_INTERRUPT,
    KV_KEY_UP,
    KV_KEY_DOWN,
    KV_KEY_PGUP,
    KV_KEY_PGDN,
};

struct kv_tool_input {
    enum kv_tool_action action;
    int value;
};

enum kv_tool_update {
    KV_TOOL_UPDATE_NONE = 0,
    KV_TOOL_UPDATE_FIELDS = 1,
    KV_TOOL_UPDATE_KEYS = 2,
    KV_TOOL_UPDATE_CLOCK = 4,
    KV_TOOL_UPDATE_PAGE = 8,
    KV_TOOL_UPDATE_DURATION = 16,
};

enum {
    KV_SSID_MAX = 32,
    KV_PASSPHRASE_MAX = 64,
    KV_QR_CARD_LIMIT = 6,
    KV_QR_TITLE_MAX = 24,
    KV_QR_NOTE_MAX = 72,
};

enum kv_card_field {
    KV_CARD_TITLE,
    KV_CARD_CONTENT,
    KV_CARD_NOTE,
};

struct kv_wifi_card {
    char ssid[KV_SSID_MAX + 1];
    char passphrase[KV_PASSPHRASE_MAX + 1];
    bool open;
};

struct kv_qr_card {
    char title[KV_QR_TITLE_MAX + 1];
    char content[KV_QR_CAPACITY + 1];
    char note[KV_QR_NOTE_MAX + 1];
};

struct kv_timer {
    int64_t value_ms;
    int64_t started_at;
    bool running;
};

enum kv_countdown_field {
    KV_COUNTDOWN_HOURS,
    KV_COUNTDOWN_MINUTES,
    KV_COUNTDOWN_SECONDS,
    KV_COUNTDOWN_FIELD_COUNT,
};

struct kv_countdown_edit {
    int values[KV_COUNTDOWN_FIELD_COUNT];
    enum kv_countdown_field field;
    unsigned digits;
    const char *error;
};

struct kv_tools {
    enum kv_tool_page page;
    struct kv_timer stopwatch, countdown;
    int countdown_preset;
    bool countdown_done;
    struct kv_countdown_edit countdown_edit;
    struct kv_wifi_card wifi, wifi_draft;
    struct kv_qr wifi_qr;
    struct kv_qr_card cards[KV_QR_CARD_LIMIT], card_draft;
    struct kv_qr card_qr;
    int card_count, card_index;
    enum kv_card_field card_field;
    bool reveal_passphrase, caps, symbols;
    const char *card_error;
};

void kv_tools_init(struct kv_tools *tools);
void kv_tools_leave(struct kv_tools *tools);
const struct kv_timer *kv_tools_active_timer(const struct kv_tools *tools);
int64_t kv_tools_timer_seconds(const struct kv_tools *tools, int64_t now);
bool kv_tools_finish_countdown(struct kv_tools *tools, int64_t now);
int64_t kv_tools_deadline(const struct kv_tools *tools, int64_t now, bool visible);
enum kv_tool_update kv_tools_action(struct kv_tools *tools, struct kv_tool_input input, int64_t now);

#endif
