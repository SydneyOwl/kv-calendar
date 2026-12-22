#define _GNU_SOURCE

#include "tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define WIFI_CARD_PATH "wifi-card.conf"
#define QR_CARDS_PATH "qr-cards.conf"

enum {
    DEFAULT_COUNTDOWN_SECONDS = 300,
    WIFI_CARD_FILE_SIZE = 160,
    QR_CARDS_FILE_SIZE = KV_QR_CARD_LIMIT * (KV_QR_TITLE_MAX + KV_QR_CAPACITY + KV_QR_NOTE_MAX + 4) + 1,
};

static bool printable(const char *text)
{
    for (; *text; ++text)
        if ((unsigned char)*text < ' ' || (unsigned char)*text > '~')
            return false;
    return true;
}

static bool hexadecimal(const char *text)
{
    return *text && text[strspn(text, "0123456789abcdefABCDEF")] == '\0';
}

static const char *wifi_error(const struct kv_wifi_card *wifi)
{
    if (!wifi->ssid[0] || !printable(wifi->ssid))
        return "Enter a network name";
    if (!wifi->open) {
        size_t length = strlen(wifi->passphrase);
        if (length < 8 || (length == 64 && !hexadecimal(wifi->passphrase)) ||
            !printable(wifi->passphrase))
            return "Use 8-63 characters or 64 hex digits";
    }
    return NULL;
}

static char *append_wifi_field(char *out, const char *value, bool quote)
{
    if (quote)
        *out++ = '"';
    for (; *value; ++value) {
        if (strchr("\\;,\":", *value))
            *out++ = '\\';
        *out++ = *value;
    }
    if (quote)
        *out++ = '"';
    *out++ = ';';
    return out;
}

static bool encode_wifi(const struct kv_wifi_card *wifi, struct kv_qr *qr)
{
    /* Wi-Fi configuration QR syntax, with room for both fields fully escaped. */
    char payload[24 + 2 * (KV_SSID_MAX + KV_PASSPHRASE_MAX)];
    strcpy(payload, wifi->open ? "WIFI:T:nopass;S:" : "WIFI:T:WPA;S:");
    char *out = payload + strlen(payload);
    out = append_wifi_field(out, wifi->ssid, hexadecimal(wifi->ssid));
    if (!wifi->open) {
        *out++ = 'P';
        *out++ = ':';
        bool quote = strlen(wifi->passphrase) != 64 && hexadecimal(wifi->passphrase);
        out = append_wifi_field(out, wifi->passphrase, quote);
    }
    *out++ = ';';
    return kv_qr_encode(qr, payload, (size_t)(out - payload));
}

static bool read_card_file(const char *path, char *contents, size_t capacity)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd == -1)
        return false;
    struct stat info;
    FILE *file = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) ? fdopen(fd, "r") : NULL;
    if (!file) {
        close(fd);
        return false;
    }
    size_t size = fread(contents, 1, capacity, file);
    bool ok = !ferror(file) && size < capacity && !memchr(contents, '\0', size);
    fclose(file);
    if (!ok)
        return false;
    contents[size] = '\0';
    return true;
}

static bool read_wifi(struct kv_wifi_card *wifi)
{
    char contents[WIFI_CARD_FILE_SIZE];
    if (!read_card_file(WIFI_CARD_PATH, contents, sizeof(contents)))
        return false;

    char *next = contents;
    const char *security = strsep(&next, "\n");
    const char *ssid = strsep(&next, "\n");
    const char *passphrase = strsep(&next, "\n");
    bool open = strcmp(security, "security=open") == 0;
    if ((!open && strcmp(security, "security=wpa") != 0) ||
        !ssid || strncmp(ssid, "ssid=", 5) != 0 || strlen(ssid + 5) > KV_SSID_MAX ||
        !passphrase || strncmp(passphrase, "passphrase=", 11) != 0 ||
        strlen(passphrase + 11) > KV_PASSPHRASE_MAX || !next || *next)
        return false;
    *wifi = (struct kv_wifi_card){.open = open};
    strcpy(wifi->ssid, ssid + 5);
    if (!open)
        strcpy(wifi->passphrase, passphrase + 11);
    return !wifi_error(wifi);
}

static bool save_card_file(const char *path, const char *contents)
{
    char temporary[64];
    int length = snprintf(temporary, sizeof(temporary), ".%s.XXXXXX", path);
    if (length < 0 || (size_t)length >= sizeof(temporary))
        return false;
    int fd = mkstemp(temporary);
    if (fd == -1)
        return false;
    FILE *file = fdopen(fd, "w");
    bool ok = false;
    if (file) {
        ok = fputs(contents, file) != EOF && fflush(file) == 0 && fsync(fd) == 0;
        ok = fclose(file) == 0 && ok;
    } else {
        close(fd);
    }
    if (ok && rename(temporary, path) == 0)
        return true;
    unlink(temporary);
    return false;
}

static bool save_wifi(const struct kv_wifi_card *wifi)
{
    char contents[WIFI_CARD_FILE_SIZE];
    int length = snprintf(contents, sizeof(contents), "security=%s\nssid=%s\npassphrase=%s\n",
                          wifi->open ? "open" : "wpa", wifi->ssid, wifi->passphrase);
    return length >= 0 && (size_t)length < sizeof(contents) && save_card_file(WIFI_CARD_PATH, contents);
}

static const char *qr_card_error(const struct kv_qr_card *card)
{
    if (!card->title[strspn(card->title, " ")] || !printable(card->title))
        return "Enter a card name";
    if (!card->content[strspn(card->content, " ")] || !printable(card->content))
        return "Enter QR content";
    if (!printable(card->note))
        return "Use printable ASCII for the note";
    return NULL;
}

static void read_qr_cards(struct kv_tools *tools)
{
    char contents[QR_CARDS_FILE_SIZE];
    if (!read_card_file(QR_CARDS_PATH, contents, sizeof(contents)))
        return;

    char *next = contents;
    while (next && tools->card_count < KV_QR_CARD_LIMIT) {
        char *line = strsep(&next, "\n");
        size_t length = strlen(line);
        if (length && line[length - 1] == '\r')
            line[length - 1] = '\0';
        const char *title = strsep(&line, "\t");
        const char *content = strsep(&line, "\t");
        const char *note = line;
        if (!note || strlen(title) > KV_QR_TITLE_MAX || strlen(content) > KV_QR_CAPACITY ||
            strlen(note) > KV_QR_NOTE_MAX)
            continue;

        struct kv_qr_card card = {0};
        strcpy(card.title, title);
        strcpy(card.content, content);
        strcpy(card.note, note);
        if (!qr_card_error(&card))
            tools->cards[tools->card_count++] = card;
    }
}

static bool save_qr_cards(struct kv_tools *tools, const struct kv_qr_card *cards, int count)
{
    char contents[QR_CARDS_FILE_SIZE];
    char *out = contents;
    for (int index = 0; index < count; ++index) {
        const struct kv_qr_card *card = &cards[index];
        out = stpcpy(out, card->title);
        *out++ = '\t';
        out = stpcpy(out, card->content);
        *out++ = '\t';
        out = stpcpy(out, card->note);
        *out++ = '\n';
    }
    *out = '\0';
    if (!save_card_file(QR_CARDS_PATH, contents))
        return false;
    memcpy(tools->cards, cards, sizeof(tools->cards));
    tools->card_count = count;
    return true;
}

static void reset_card_editor(struct kv_tools *tools)
{
    tools->wifi_draft = (struct kv_wifi_card){0};
    tools->card_draft = (struct kv_qr_card){0};
    tools->card_field = KV_CARD_TITLE;
    tools->reveal_passphrase = false;
    tools->caps = false;
    tools->symbols = false;
    tools->card_error = NULL;
}

void kv_tools_init(struct kv_tools *tools)
{
    tools->countdown_preset = DEFAULT_COUNTDOWN_SECONDS;
    tools->countdown.value_ms = DEFAULT_COUNTDOWN_SECONDS * 1000LL;
    struct kv_wifi_card wifi;
    if (read_wifi(&wifi) && encode_wifi(&wifi, &tools->wifi_qr))
        tools->wifi = wifi;
    read_qr_cards(tools);
}

void kv_tools_leave(struct kv_tools *tools)
{
    if (tools->page == KV_TOOL_WIFI_EDIT) {
        reset_card_editor(tools);
        tools->page = KV_TOOL_WIFI_CARD;
    } else if (tools->page == KV_TOOL_QR_EDIT || tools->page == KV_TOOL_QR_DELETE) {
        reset_card_editor(tools);
        tools->page = tools->card_index < tools->card_count ? KV_TOOL_QR_CARD : KV_TOOL_QR_CARDS;
    } else if (tools->page == KV_TOOL_COUNTDOWN_EDIT) {
        tools->page = KV_TOOL_COUNTDOWN;
    }
}

const struct kv_timer *kv_tools_active_timer(const struct kv_tools *tools)
{
    if (tools->page == KV_TOOL_STOPWATCH)
        return &tools->stopwatch;
    if (tools->page == KV_TOOL_COUNTDOWN)
        return &tools->countdown;
    return NULL;
}

static int64_t timer_value(const struct kv_timer *timer, bool countdown, int64_t now)
{
    int64_t elapsed = timer->running && now > timer->started_at ? now - timer->started_at : 0;
    int64_t value = timer->value_ms + (countdown ? -elapsed : elapsed);
    return value > 0 ? value : 0;
}

int64_t kv_tools_timer_seconds(const struct kv_tools *tools, int64_t now)
{
    const struct kv_timer *timer = kv_tools_active_timer(tools);
    if (!timer)
        return 0;
    bool countdown = tools->page == KV_TOOL_COUNTDOWN;
    int64_t value = timer_value(timer, countdown, now);
    return (value + (countdown ? 999 : 0)) / 1000;
}

bool kv_tools_finish_countdown(struct kv_tools *tools, int64_t now)
{
    if (!tools->countdown.running || timer_value(&tools->countdown, true, now) > 0)
        return false;
    tools->countdown = (struct kv_timer){0};
    tools->countdown_done = true;
    return true;
}

int64_t kv_tools_deadline(const struct kv_tools *tools, int64_t now, bool visible)
{
    int64_t deadline = tools->countdown.running ?
                       tools->countdown.started_at + tools->countdown.value_ms : 0;
    const struct kv_timer *timer = visible ? kv_tools_active_timer(tools) : NULL;
    if (timer && timer->running) {
        bool countdown = tools->page == KV_TOOL_COUNTDOWN;
        int64_t value = timer_value(timer, countdown, now);
        /* Remaining seconds round up, while elapsed seconds round down. */
        int64_t step = countdown ? value - (value - 1) / 1000 * 1000 : 1000 - value % 1000;
        int64_t next = now + step;
        if (deadline == 0 || next < deadline)
            deadline = next;
    }
    return deadline;
}

static enum kv_tool_update change_timer(struct kv_tools *tools, struct kv_tool_input input, int64_t now)
{
    if (!kv_tools_active_timer(tools))
        return KV_TOOL_UPDATE_NONE;
    bool countdown = tools->page == KV_TOOL_COUNTDOWN;
    struct kv_timer *timer = countdown ? &tools->countdown : &tools->stopwatch;
    if (input.action == KV_TOOL_TIMER_RESET) {
        *timer = (struct kv_timer){.value_ms = countdown ? tools->countdown_preset * 1000LL : 0};
    } else if (timer->running) {
        timer->value_ms = timer_value(timer, countdown, now);
        timer->running = false;
    } else {
        if (countdown && timer->value_ms == 0)
            timer->value_ms = tools->countdown_preset * 1000LL;
        timer->started_at = now;
        timer->running = true;
    }
    if (countdown)
        tools->countdown_done = false;
    return KV_TOOL_UPDATE_PAGE;
}

static enum kv_tool_update open_countdown_editor(struct kv_tools *tools, int64_t now)
{
    if (tools->page != KV_TOOL_COUNTDOWN || tools->countdown.running)
        return KV_TOOL_UPDATE_NONE;
    int seconds = tools->countdown_done ? tools->countdown_preset : (int)kv_tools_timer_seconds(tools, now);
    tools->countdown_edit = (struct kv_countdown_edit){
        .values = {seconds / 3600, seconds / 60 % 60, seconds % 60},
        .field = KV_COUNTDOWN_MINUTES,
    };
    tools->page = KV_TOOL_COUNTDOWN_EDIT;
    return KV_TOOL_UPDATE_PAGE;
}

static enum kv_tool_update save_countdown(struct kv_tools *tools)
{
    struct kv_countdown_edit *edit = &tools->countdown_edit;
    int minutes = edit->values[KV_COUNTDOWN_MINUTES];
    int seconds = edit->values[KV_COUNTDOWN_SECONDS];
    int duration = edit->values[KV_COUNTDOWN_HOURS] * 3600 + minutes * 60 + seconds;
    if (minutes >= 60 || seconds >= 60) {
        edit->error = "Minutes and seconds must be 00-59";
        return KV_TOOL_UPDATE_DURATION;
    }
    if (duration == 0) {
        edit->error = "Enter at least 1 second";
        return KV_TOOL_UPDATE_DURATION;
    }
    tools->countdown_preset = duration;
    tools->countdown = (struct kv_timer){.value_ms = duration * 1000LL};
    tools->countdown_done = false;
    kv_tools_leave(tools);
    return KV_TOOL_UPDATE_PAGE;
}

static enum kv_tool_update edit_countdown(struct kv_tools *tools, struct kv_tool_input input)
{
    if (tools->page != KV_TOOL_COUNTDOWN_EDIT)
        return KV_TOOL_UPDATE_NONE;
    struct kv_countdown_edit *edit = &tools->countdown_edit;
    int *value = &edit->values[edit->field];
    switch (input.action) {
    case KV_TOOL_COUNTDOWN_FOCUS:
        if (input.value < 0 || input.value >= KV_COUNTDOWN_FIELD_COUNT)
            return KV_TOOL_UPDATE_NONE;
        edit->field = (enum kv_countdown_field)input.value;
        edit->digits = 0;
        break;
    case KV_TOOL_COUNTDOWN_STEP_FIELD: {
        int step = input.value < 0 ? -1 : 1;
        int field = ((int)edit->field + KV_COUNTDOWN_FIELD_COUNT + step) % KV_COUNTDOWN_FIELD_COUNT;
        edit->field = (enum kv_countdown_field)field;
        edit->digits = 0;
        break;
    }
    case KV_TOOL_COUNTDOWN_DIGIT:
        if (edit->digits == 2 || input.value < 0 || input.value > 9)
            return KV_TOOL_UPDATE_NONE;
        *value = (edit->digits ? *value * 10 : 0) + input.value;
        ++edit->digits;
        break;
    case KV_TOOL_COUNTDOWN_ERASE:
        if (edit->digits > 0) {
            *value /= 10;
            --edit->digits;
        } else {
            *value = 0;
        }
        break;
    case KV_TOOL_COUNTDOWN_CLEAR:
        memset(edit->values, 0, sizeof(edit->values));
        edit->digits = 0;
        break;
    case KV_TOOL_COUNTDOWN_SAVE:
        return save_countdown(tools);
    default:
        return KV_TOOL_UPDATE_NONE;
    }
    edit->error = NULL;
    return KV_TOOL_UPDATE_DURATION;
}

static enum kv_tool_update update_card_text(struct kv_tools *tools, struct kv_tool_input input)
{
    char *field;
    size_t limit;
    if (tools->page == KV_TOOL_WIFI_EDIT) {
        bool second = tools->card_field == KV_CARD_CONTENT;
        field = second ? tools->wifi_draft.passphrase : tools->wifi_draft.ssid;
        limit = second ? KV_PASSPHRASE_MAX : KV_SSID_MAX;
    } else if (tools->card_field == KV_CARD_CONTENT) {
        field = tools->card_draft.content;
        limit = KV_QR_CAPACITY;
    } else if (tools->card_field == KV_CARD_NOTE) {
        field = tools->card_draft.note;
        limit = KV_QR_NOTE_MAX;
    } else {
        field = tools->card_draft.title;
        limit = KV_QR_TITLE_MAX;
    }
    size_t length = strlen(field);
    if (input.action == KV_TOOL_CARD_CLEAR) {
        if (!length)
            return KV_TOOL_UPDATE_NONE;
        memset(field, 0, length);
    } else if (input.action == KV_TOOL_CARD_ERASE) {
        if (!length)
            return KV_TOOL_UPDATE_NONE;
        field[length - 1] = '\0';
    } else {
        if (length == limit || input.value < ' ' || input.value > '~')
            return KV_TOOL_UPDATE_NONE;
        field[length] = (char)input.value;
        field[length + 1] = '\0';
    }
    tools->card_error = NULL;
    return KV_TOOL_UPDATE_FIELDS;
}

static enum kv_tool_update submit_wifi(struct kv_tools *tools)
{
    tools->card_error = wifi_error(&tools->wifi_draft);
    if (tools->card_error)
        return KV_TOOL_UPDATE_FIELDS;

    struct kv_wifi_card wifi = tools->wifi_draft;
    if (wifi.open)
        memset(wifi.passphrase, 0, sizeof(wifi.passphrase));
    struct kv_qr qr;
    if (!encode_wifi(&wifi, &qr) || !save_wifi(&wifi)) {
        tools->card_error = "Could not save Wi-Fi card";
        return KV_TOOL_UPDATE_FIELDS;
    }
    tools->wifi = wifi;
    tools->wifi_qr = qr;
    kv_tools_leave(tools);
    return KV_TOOL_UPDATE_PAGE;
}

static enum kv_tool_update submit_qr_card(struct kv_tools *tools)
{
    const struct kv_qr_card *draft = &tools->card_draft;
    tools->card_error = qr_card_error(draft);
    if (tools->card_error)
        return KV_TOOL_UPDATE_FIELDS;

    struct kv_qr qr;
    if (!kv_qr_encode(&qr, draft->content, strlen(draft->content))) {
        tools->card_error = "QR content is too long";
        return KV_TOOL_UPDATE_FIELDS;
    }

    struct kv_qr_card cards[KV_QR_CARD_LIMIT];
    memcpy(cards, tools->cards, sizeof(cards));
    cards[tools->card_index] = *draft;
    int count = tools->card_count;
    if (tools->card_index == count)
        ++count;
    if (!save_qr_cards(tools, cards, count)) {
        tools->card_error = "Could not save QR cards";
        return KV_TOOL_UPDATE_FIELDS;
    }

    tools->card_qr = qr;
    reset_card_editor(tools);
    tools->page = KV_TOOL_QR_CARD;
    return KV_TOOL_UPDATE_PAGE;
}

static enum kv_tool_update delete_qr_card(struct kv_tools *tools)
{
    int index = tools->card_index;
    int count = tools->card_count - 1;
    struct kv_qr_card cards[KV_QR_CARD_LIMIT];
    memcpy(cards, tools->cards, sizeof(cards));
    if (index < count)
        memmove(&cards[index], &cards[index + 1], (size_t)(count - index) * sizeof(cards[0]));
    cards[count] = (struct kv_qr_card){0};
    if (!save_qr_cards(tools, cards, count)) {
        tools->card_error = "Could not delete card";
        return KV_TOOL_UPDATE_PAGE;
    }

    reset_card_editor(tools);
    tools->page = KV_TOOL_QR_CARDS;
    return KV_TOOL_UPDATE_PAGE;
}

static enum kv_tool_update edit_card(struct kv_tools *tools, struct kv_tool_input input)
{
    bool wifi = tools->page == KV_TOOL_WIFI_EDIT;
    if (!wifi && tools->page != KV_TOOL_QR_EDIT)
        return KV_TOOL_UPDATE_NONE;

    switch (input.action) {
    case KV_TOOL_CARD_SAVE:
        return wifi ? submit_wifi(tools) : submit_qr_card(tools);
    case KV_TOOL_CARD_FOCUS:
        if (input.value < KV_CARD_TITLE || input.value > KV_CARD_NOTE ||
            (wifi && (input.value == KV_CARD_NOTE ||
                      (input.value == KV_CARD_CONTENT && tools->wifi_draft.open))))
            return KV_TOOL_UPDATE_NONE;
        tools->card_field = (enum kv_card_field)input.value;
        return KV_TOOL_UPDATE_FIELDS;
    case KV_TOOL_WIFI_SECURITY:
        if (!wifi)
            return KV_TOOL_UPDATE_NONE;
        tools->wifi_draft.open = input.value != 0;
        if (tools->wifi_draft.open)
            tools->card_field = KV_CARD_TITLE;
        tools->card_error = NULL;
        return KV_TOOL_UPDATE_FIELDS;
    case KV_TOOL_WIFI_REVEAL:
        if (!wifi)
            return KV_TOOL_UPDATE_NONE;
        tools->reveal_passphrase = !tools->reveal_passphrase;
        return KV_TOOL_UPDATE_FIELDS;
    case KV_TOOL_CARD_TYPE:
    case KV_TOOL_CARD_ERASE:
    case KV_TOOL_CARD_CLEAR:
        return update_card_text(tools, input);
    case KV_TOOL_CARD_CAPS:
        tools->caps = !tools->caps;
        tools->symbols = false;
        return KV_TOOL_UPDATE_KEYS;
    case KV_TOOL_CARD_SYMBOLS:
        tools->symbols = !tools->symbols;
        return KV_TOOL_UPDATE_KEYS;
    default:
        return KV_TOOL_UPDATE_NONE;
    }
}

static enum kv_tool_update open_qr_editor(struct kv_tools *tools, int index)
{
    reset_card_editor(tools);
    tools->card_index = index;
    if (index < tools->card_count)
        tools->card_draft = tools->cards[index];
    tools->page = KV_TOOL_QR_EDIT;
    return KV_TOOL_UPDATE_PAGE;
}

enum kv_tool_update kv_tools_action(struct kv_tools *tools, struct kv_tool_input input, int64_t now)
{
    switch (input.action) {
    case KV_TOOL_OPEN:
        kv_tools_leave(tools);
        tools->page = (enum kv_tool_page)input.value;
        return KV_TOOL_UPDATE_PAGE;
    case KV_TOOL_TIMER_TOGGLE:
    case KV_TOOL_TIMER_RESET:
        return change_timer(tools, input, now);
    case KV_TOOL_COUNTDOWN_EDIT_START:
        return open_countdown_editor(tools, now);
    case KV_TOOL_COUNTDOWN_FOCUS:
    case KV_TOOL_COUNTDOWN_STEP_FIELD:
    case KV_TOOL_COUNTDOWN_DIGIT:
    case KV_TOOL_COUNTDOWN_ERASE:
    case KV_TOOL_COUNTDOWN_CLEAR:
    case KV_TOOL_COUNTDOWN_SAVE:
        return edit_countdown(tools, input);
    case KV_TOOL_WIFI_EDIT_START:
        if (tools->page != KV_TOOL_WIFI_CARD)
            return KV_TOOL_UPDATE_NONE;
        reset_card_editor(tools);
        tools->wifi_draft = tools->wifi;
        tools->page = KV_TOOL_WIFI_EDIT;
        return KV_TOOL_UPDATE_PAGE;
    case KV_TOOL_CARD_SHOW: {
        int index = input.value;
        if (tools->page != KV_TOOL_QR_CARDS || index < 0 || index >= tools->card_count)
            return KV_TOOL_UPDATE_NONE;
        const char *content = tools->cards[index].content;
        if (!kv_qr_encode(&tools->card_qr, content, strlen(content)))
            return KV_TOOL_UPDATE_NONE;
        tools->card_index = index;
        tools->page = KV_TOOL_QR_CARD;
        return KV_TOOL_UPDATE_PAGE;
    }
    case KV_TOOL_CARD_ADD:
        if (tools->page != KV_TOOL_QR_CARDS || tools->card_count >= KV_QR_CARD_LIMIT)
            return KV_TOOL_UPDATE_NONE;
        return open_qr_editor(tools, tools->card_count);
    case KV_TOOL_CARD_EDIT_START:
        if (tools->page != KV_TOOL_QR_CARD)
            return KV_TOOL_UPDATE_NONE;
        return open_qr_editor(tools, tools->card_index);
    case KV_TOOL_CARD_DELETE_START:
        if (tools->page != KV_TOOL_QR_EDIT || tools->card_index >= tools->card_count)
            return KV_TOOL_UPDATE_NONE;
        tools->card_error = NULL;
        tools->page = KV_TOOL_QR_DELETE;
        return KV_TOOL_UPDATE_PAGE;
    case KV_TOOL_CARD_DELETE_CANCEL:
        if (tools->page != KV_TOOL_QR_DELETE)
            return KV_TOOL_UPDATE_NONE;
        tools->card_error = NULL;
        tools->page = KV_TOOL_QR_EDIT;
        return KV_TOOL_UPDATE_PAGE;
    case KV_TOOL_CARD_DELETE_CONFIRM:
        if (tools->page != KV_TOOL_QR_DELETE)
            return KV_TOOL_UPDATE_NONE;
        return delete_qr_card(tools);
    case KV_TOOL_CARD_SAVE:
    case KV_TOOL_CARD_FOCUS:
    case KV_TOOL_WIFI_SECURITY:
    case KV_TOOL_WIFI_REVEAL:
    case KV_TOOL_CARD_TYPE:
    case KV_TOOL_CARD_ERASE:
    case KV_TOOL_CARD_CLEAR:
    case KV_TOOL_CARD_CAPS:
    case KV_TOOL_CARD_SYMBOLS:
        return edit_card(tools, input);
    default:
        return KV_TOOL_UPDATE_NONE;
    }
}
