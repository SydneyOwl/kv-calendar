#define _GNU_SOURCE

#include "terminal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

/* Do not depend on a particular PTY number, login shell, or inherited environment. */
static void shell_child(int master, const char *slave_name, pid_t parent)
{
    if (prctl(PR_SET_PDEATHSIG, (unsigned long)SIGKILL, 0UL, 0UL, 0UL) == -1 ||
        getppid() != parent || setsid() == -1)
        _exit(126);
    close(master);
    int slave = open(slave_name, O_RDWR | O_NOCTTY);
    struct winsize size = {.ws_col = KV_TERM_COLS, .ws_row = KV_TERM_ROWS};
    if (slave == -1 || ioctl(slave, TIOCSCTTY, 0) == -1 ||
        ioctl(slave, TIOCSWINSZ, &size) == -1)
        _exit(126);
    for (int i = 0; i <= STDERR_FILENO; i++)
        if (dup2(slave, i) == -1)
            _exit(126);

    DIR *dir = opendir("/proc/self/fd");
    if (!dir)
        _exit(126);
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        int fd = atoi(entry->d_name);
        if (fd > STDERR_FILENO && fd != dirfd(dir))
            close(fd);
    }
    closedir(dir);
    char *const env[] = {"PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",
                         "TERM=dumb", "HOME=/tmp", "HISTFILE=/dev/null", "ENV=", NULL};
    char *const args[] = {"sh", "-i", NULL};
    execve("/bin/sh", args, env);
    _exit(127);
}

bool kv_terminal_open(struct kv_terminal *term)
{
    int fd = posix_openpt(O_RDWR | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
    if (fd == -1)
        return false;
    char path[64];
    if (grantpt(fd) == -1 || unlockpt(fd) == -1 || ptsname_r(fd, path, sizeof(path))) {
        close(fd);
        return false;
    }
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid == 0)
        shell_child(fd, path, parent);
    if (pid < 0) {
        close(fd);
        return false;
    }
    *term = (struct kv_terminal){.fd = fd, .pid = pid, .count = 1};
    return true;
}

void kv_terminal_close(struct kv_terminal *term)
{
    pid_t pid = term->pid;
    if (pid > 0) {
        /* Job control can put each command in a separate process group. Keep
         * the leader unreaped until all remaining jobs in its session are gone. */
        (void)kill(pid, SIGKILL);
        DIR *dir = opendir("/proc");
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir))) {
                pid_t job = atoi(entry->d_name);
                if (job > 1 && getsid(job) == pid)
                    (void)kill(job, SIGKILL);
            }
            closedir(dir);
        }
        close(term->fd);
        while (waitpid(pid, NULL, 0) == -1 && errno == EINTR) {}
    }
    explicit_bzero(term, sizeof(*term));
}

static int scroll_limit(const struct kv_terminal *term)
{
    return term->count > KV_TERM_ROWS ? term->count - KV_TERM_ROWS : 0;
}

const char *kv_terminal_line(const struct kv_terminal *term, int row)
{
    int offset = scroll_limit(term) - term->scroll + row;
    if (row < 0 || row >= KV_TERM_ROWS || offset >= term->count)
        return "";
    return term->lines[(term->end + KV_TERM_LINES + 1 - term->count + offset) % KV_TERM_LINES];
}

static void newline(struct kv_terminal *term)
{
    term->end = (term->end + 1) % KV_TERM_LINES;
    term->col = 0;
    memset(term->lines[term->end], 0, sizeof(term->lines[0]));
    if (term->count < KV_TERM_LINES)
        ++term->count;
    if (term->scroll && term->scroll < scroll_limit(term))
        ++term->scroll;
}

/* A bounded plain-text console, deliberately ignoring formatting sequences. */
static void append(struct kv_terminal *term, unsigned char c)
{
    if (term->escape) {
        if (term->escape == 1 && c == '[')
            term->escape = 2;
        else if (term->escape == 1 || c >= 0x40)
            term->escape = 0;
        return;
    }
    if (c == 27)
        term->escape = 1;
    else if (c == '\n')
        newline(term);
    else if (c == '\r')
        term->col = 0;
    else if (c == '\b' && term->col)
        --term->col;
    else if (c == '\t') {
        int spaces = 8 - term->col % 8;
        while (spaces--)
            append(term, ' ');
    } else if (c >= 32 && c < 127) {
        if (term->col == KV_TERM_COLS)
            newline(term);
        term->lines[term->end][term->col++] = (char)c;
    }
}

bool kv_terminal_read(struct kv_terminal *term)
{
    siginfo_t info = {0};
    if (waitid(P_PID, term->pid, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid)
        return false;
    /* One batch per turn so a busy command cannot starve touch and idle timeout. */
    unsigned char buf[4096];
    ssize_t n = read(term->fd, buf, sizeof(buf));
    if (n <= 0)
        return n < 0 && (errno == EAGAIN || errno == EINTR);
    for (ssize_t i = 0; i < n; i++)
        append(term, buf[i]);
    return true;
}

static void remember(struct kv_terminal *term)
{
    if (term->history_count == KV_TERM_HISTORY) {
        memmove(term->history, term->history + 1, sizeof(term->history) - sizeof(term->history[0]));
        --term->history_count;
    }
    strcpy(term->history[term->history_count++], term->input);
}

bool kv_terminal_input(struct kv_terminal *term, struct kv_tool_input key)
{
    size_t n = strlen(term->input);
    switch (key.action) {
    case KV_TOOL_CARD_TYPE:
        if (n < sizeof(term->input) - 1 && key.value >= 32 && key.value <= 126) {
            term->input[n] = (char)key.value;
            term->input[n + 1] = '\0';
        }
        break;
    case KV_TOOL_CARD_ERASE:
        if (n)
            term->input[n - 1] = '\0';
        break;
    case KV_TOOL_CARD_CAPS: term->caps = !term->caps; break;
    case KV_TOOL_CARD_SYMBOLS: term->symbols = !term->symbols; break;
    case KV_TOOL_CARD_CLEAR:
        term->end = term->scroll = term->col = term->escape = 0;
        term->count = 1;
        explicit_bzero(term->lines, sizeof(term->lines));
        break;
    case KV_KEY_PGUP:
        term->scroll += KV_TERM_ROWS - 1;
        if (term->scroll > scroll_limit(term))
            term->scroll = scroll_limit(term);
        break;
    case KV_KEY_PGDN:
        term->scroll -= KV_TERM_ROWS - 1;
        if (term->scroll < 0)
            term->scroll = 0;
        break;
    case KV_KEY_UP:
    case KV_KEY_DOWN:
        if (key.action == KV_KEY_UP && term->cursor > 0)
            --term->cursor;
        if (key.action == KV_KEY_DOWN && term->cursor < term->history_count)
            ++term->cursor;
        strcpy(term->input, term->cursor == term->history_count ? "" : term->history[term->cursor]);
        break;
    case KV_KEY_ENTER:
    case KV_KEY_INTERRUPT: {
        bool interrupt = key.action == KV_KEY_INTERRUPT;
        size_t length = interrupt ? 0 : n;
        char line[KV_TERM_INPUT];
        memcpy(line, term->input, length);
        line[length] = interrupt ? '\003' : '\n';
        ssize_t sent;
        do {
            sent = write(term->fd, line, length + 1);
        } while (sent == -1 && errno == EINTR);
        explicit_bzero(line, sizeof(line));
        if (sent != (ssize_t)length + 1)
            return false;
        if (length)
            remember(term);
        explicit_bzero(term->input, sizeof(term->input));
        term->cursor = term->history_count;
        term->scroll = 0;
        break;
    }
    default:
        break;
    }
    return true;
}
