#ifndef KV_TERMINAL_H
#define KV_TERMINAL_H

#include "tools.h"
#include <sys/types.h>

enum { KV_TERM_COLS = 52, KV_TERM_ROWS = 14, KV_TERM_LINES = 160,
       KV_TERM_HISTORY = 20, KV_TERM_INPUT = 256 };

struct kv_terminal {
    pid_t pid;
    int fd;
    bool caps, symbols;
    char lines[KV_TERM_LINES][KV_TERM_COLS + 1];
    int end, count, col, scroll, escape;
    char input[KV_TERM_INPUT];
    char history[KV_TERM_HISTORY][KV_TERM_INPUT];
    int history_count, cursor;
};

/* Row 0 is the top of the visible window. */
const char *kv_terminal_line(const struct kv_terminal *term, int row);
bool kv_terminal_open(struct kv_terminal *term);
void kv_terminal_close(struct kv_terminal *term);
bool kv_terminal_read(struct kv_terminal *term);
bool kv_terminal_input(struct kv_terminal *term, struct kv_tool_input key);

#endif
