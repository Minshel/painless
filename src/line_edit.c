#include "painless.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

static struct termios g_orig_termios;
static bool g_raw_active = false;

static void write_str(const char *s, size_t len) {
    while (len > 0) {
        ssize_t w = write(STDOUT_FILENO, s, len);
        if (w < 0) {
            if (errno == EINTR) continue;
            break;
        }
        s += w;
        len -= (size_t)w;
    }
}

static void disable_raw_mode(void) {
    if (g_raw_active) {
        /* Disable bracketed paste mode */
        write_str("\033[?2004l", 8);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
        g_raw_active = false;
    }
}

static bool enable_raw_mode(void) {
    if (!isatty(STDIN_FILENO)) {
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &g_orig_termios) < 0) {
        return false;
    }
    struct termios raw = g_orig_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag |= OPOST;
    raw.c_cflag |= CS8;
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) < 0) {
        return false;
    }
    g_raw_active = true;
    /* Enable bracketed paste mode so multi-line pastes aren't submitted early */
    write_str("\033[?2004h", 8);
    return true;
}

static char *history_file_path(void) {
    const char *home = getenv("HOME");
    if (!home || !*home) {
        return NULL;
    }
    size_t len = strlen(home) + sizeof("/.painless_history");
    char *path = painless_xmalloc(len);
    snprintf(path, len, "%s/.painless_history", home);
    return path;
}

void painless_history_add(const char *line) {
    if (!line || !*line) {
        return;
    }
    /* Skip whitespace-only lines */
    const char *p = line;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if (!*p) {
        return;
    }
    /* Avoid duplicate consecutive entries */
    if (g_shell.history_count > 0 &&
        strcmp(g_shell.history[g_shell.history_count - 1], line) == 0) {
        return;
    }
    if (g_shell.history_count >= PAINLESS_MAX_HISTORY) {
        free(g_shell.history[0]);
        memmove(g_shell.history, g_shell.history + 1,
                (g_shell.history_count - 1) * sizeof(char *));
        g_shell.history_count--;
    } else if (g_shell.history_count == g_shell.history_cap) {
        g_shell.history_cap = g_shell.history_cap ? g_shell.history_cap * 2 : 32;
        g_shell.history = painless_xrealloc(g_shell.history, g_shell.history_cap * sizeof(char *));
    }
    g_shell.history[g_shell.history_count++] = painless_strdup(line);
}

static char *history_unescape(const char *s, size_t n) {
    char *out = painless_xmalloc(n + 1);
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n) {
            if (s[i + 1] == 'n') {
                out[j++] = '\n';
                i++;
                continue;
            }
            if (s[i + 1] == '\\') {
                out[j++] = '\\';
                i++;
                continue;
            }
        }
        out[j++] = s[i];
    }
    out[j] = '\0';
    return out;
}

void painless_history_load(void) {
    char *path = history_file_path();
    if (!path) {
        return;
    }
    FILE *fp = fopen(path, "r");
    free(path);
    if (!fp) {
        return;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, fp)) > 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }
        if (n > 0) {
            char *entry = history_unescape(line, (size_t)n);
            painless_history_add(entry);
            free(entry);
        }
    }
    free(line);
    fclose(fp);
}

void painless_history_save(void) {
    char *path = history_file_path();
    if (!path) {
        return;
    }
    FILE *fp = fopen(path, "w");
    free(path);
    if (!fp) {
        return;
    }
    for (size_t i = 0; i < g_shell.history_count; i++) {
        const char *p = g_shell.history[i];
        while (*p) {
            if (*p == '\\') {
                fputs("\\\\", fp);
            } else if (*p == '\n') {
                fputs("\\n", fp);
            } else if (*p != '\r') {
                fputc(*p, fp);
            }
            p++;
        }
        fputc('\n', fp);
    }
    fclose(fp);
}

void painless_history_free(void) {
    for (size_t i = 0; i < g_shell.history_count; i++) {
        free(g_shell.history[i]);
    }
    free(g_shell.history);
    g_shell.history = NULL;
    g_shell.history_count = 0;
    g_shell.history_cap = 0;
}

/* Visible column width of prompt (ignoring ANSI CSI escape sequences) */
static size_t visible_prompt_len(const char *prompt) {
    size_t cols = 0;
    for (const unsigned char *p = (const unsigned char *)prompt; p && *p; p++) {
        if (*p == 0x1B && p[1] == '[') {
            p += 2;
            while (*p && !(*p >= 0x40 && *p <= 0x7E)) {
                p++;
            }
            if (!*p) break;
            continue;
        }
        /* Skip UTF-8 continuation bytes */
        if ((*p & 0xC0) == 0x80) {
            continue;
        }
        cols++;
    }
    return cols;
}

/* Multi-line aware redraw */
static void refresh_line(const char *prompt, const char *buf, size_t len, size_t pos,
                         size_t *prev_cursor_row) {
    char move[64];

    if (*prev_cursor_row > 0) {
        int m = snprintf(move, sizeof(move), "\033[%zuA", *prev_cursor_row);
        if (m > 0) write_str(move, (size_t)m);
    }
    /* Return to col 0 and clear to end of screen */
    write_str("\r\033[J", 4);
    write_str(prompt, strlen(prompt));

    /* Write buffer, rendering '\n' as "\r\n" */
    size_t start = 0;
    size_t total_rows = 0;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            if (i > start) {
                write_str(buf + start, i - start);
            }
            write_str("\r\n", 2);
            start = i + 1;
            total_rows++;
        }
    }
    if (len > start) {
        write_str(buf + start, len - start);
    }

    /* Compute cursor row & col */
    size_t cur_row = 0;
    size_t line_start = 0;
    for (size_t i = 0; i < pos; i++) {
        if (buf[i] == '\n') {
            cur_row++;
            line_start = i + 1;
        }
    }
    size_t cur_col = (cur_row == 0)
                         ? visible_prompt_len(prompt) + pos
                         : (pos - line_start);

    if (cur_row < total_rows) {
        int m = snprintf(move, sizeof(move), "\033[%zuA", total_rows - cur_row);
        if (m > 0) write_str(move, (size_t)m);
    }
    write_str("\r", 1);
    if (cur_col > 0) {
        int m = snprintf(move, sizeof(move), "\033[%zuC", cur_col);
        if (m > 0) write_str(move, (size_t)m);
    }
    *prev_cursor_row = cur_row;
}

static void buf_ensure(char **buf, size_t *cap, size_t needed) {
    if (needed + 1 <= *cap) {
        return;
    }
    size_t ncap = *cap ? *cap : 128;
    while (ncap < needed + 1) {
        ncap *= 2;
    }
    *buf = painless_xrealloc(*buf, ncap);
    *cap = ncap;
}

static void buf_replace(char **buf, size_t *cap, size_t *len, size_t *pos, const char *text) {
    size_t tlen = strlen(text);
    buf_ensure(buf, cap, tlen);
    memcpy(*buf, text, tlen + 1);
    *len = tlen;
    *pos = tlen;
}

static void buf_insert(char **buf, size_t *cap, size_t *len, size_t *pos, const char *s, size_t slen) {
    buf_ensure(buf, cap, *len + slen);
    memmove(*buf + *pos + slen, *buf + *pos, *len - *pos + 1);
    memcpy(*buf + *pos, s, slen);
    *len += slen;
    *pos += slen;
}

/* Simple completion list */
typedef struct {
    char **items;
    size_t count;
    size_t cap;
} MatchList;

static void ml_add_unique(MatchList *ml, const char *s) {
    for (size_t i = 0; i < ml->count; i++) {
        if (strcmp(ml->items[i], s) == 0) {
            return;
        }
    }
    if (ml->count == ml->cap) {
        ml->cap = ml->cap ? ml->cap * 2 : 16;
        ml->items = painless_xrealloc(ml->items, ml->cap * sizeof(char *));
    }
    ml->items[ml->count++] = painless_strdup(s);
}

static void ml_free(MatchList *ml) {
    for (size_t i = 0; i < ml->count; i++) {
        free(ml->items[i]);
    }
    free(ml->items);
}

static int cmp_strptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static void complete_word(const char *prompt, char **buf, size_t *cap, size_t *len,
                          size_t *pos, size_t *prev_cursor_row) {
    size_t start = *pos;
    while (start > 0 && !isspace((unsigned char)(*buf)[start - 1]) &&
           (*buf)[start - 1] != '|' && (*buf)[start - 1] != ';' &&
           (*buf)[start - 1] != '&') {
        start--;
    }

    size_t wlen = *pos - start;
    char *word = painless_strndup(*buf + start, wlen);

    bool is_cmd = true;
    for (size_t i = 0; i < start; i++) {
        char c = (*buf)[i];
        if (!isspace((unsigned char)c)) {
            if (c == '|' || c == ';' || c == '&' || c == '\n') {
                is_cmd = true;
            } else {
                is_cmd = false;
            }
        }
    }
    if (strchr(word, '/')) {
        is_cmd = false;
    }

    MatchList ml = {NULL, 0, 0};

    if (is_cmd) {
        static const char *const builtins[] = {
            "cd", "pwd", "echo", "export", "unset", "env",
            "alias", "unalias", "type", "history", "source",
            "reread", "clear", "help", "exit", "jobs", NULL
        };
        for (size_t i = 0; builtins[i]; i++) {
            if (strncmp(builtins[i], word, wlen) == 0) {
                ml_add_unique(&ml, builtins[i]);
            }
        }
        const char *path = getenv("PATH");
        if (path) {
            char *pcopy = painless_strdup(path);
            char *save = NULL;
            for (char *dir = strtok_r(pcopy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
                DIR *d = opendir(dir);
                if (!d) continue;
                struct dirent *de;
                while ((de = readdir(d)) != NULL) {
                    if (de->d_name[0] == '.' && word[0] != '.') continue;
                    if (strncmp(de->d_name, word, wlen) == 0) {
                        char full[PATH_MAX];
                        snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
                        if (access(full, X_OK) == 0) {
                            ml_add_unique(&ml, de->d_name);
                        }
                    }
                }
                closedir(d);
            }
            free(pcopy);
        }
    } else {
        const char *slash = strrchr(word, '/');
        char *dir_part = NULL;
        const char *base_part = word;
        if (slash) {
            dir_part = painless_strndup(word, (size_t)(slash - word + 1));
            base_part = slash + 1;
        }
        const char *open_dir = dir_part ? dir_part : ".";
        size_t blen = strlen(base_part);
        DIR *d = opendir(open_dir);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (de->d_name[0] == '.' && base_part[0] != '.') continue;
                if (strncmp(de->d_name, base_part, blen) == 0) {
                    char full[PATH_MAX];
                    snprintf(full, sizeof(full), "%s%s", dir_part ? dir_part : "", de->d_name);
                    struct stat st;
                    if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                        size_t fl = strlen(full);
                        if (fl + 2 < sizeof(full)) {
                            full[fl] = '/';
                            full[fl + 1] = '\0';
                        }
                    }
                    ml_add_unique(&ml, full);
                }
            }
            closedir(d);
        }
        free(dir_part);
    }

    if (ml.count == 1) {
        const char *m = ml.items[0];
        size_t mlen = strlen(m);
        if (mlen > wlen) {
            buf_insert(buf, cap, len, pos, m + wlen, mlen - wlen);
            if (m[mlen - 1] != '/') {
                buf_insert(buf, cap, len, pos, " ", 1);
            }
        }
        refresh_line(prompt, *buf, *len, *pos, prev_cursor_row);
    } else if (ml.count > 1) {
        qsort(ml.items, ml.count, sizeof(char *), cmp_strptr);
        size_t lcp = strlen(ml.items[0]);
        for (size_t i = 1; i < ml.count; i++) {
            size_t j = 0;
            while (j < lcp && ml.items[i][j] == ml.items[0][j]) {
                j++;
            }
            lcp = j;
        }
        if (lcp > wlen) {
            buf_insert(buf, cap, len, pos, ml.items[0] + wlen, lcp - wlen);
        } else {
            write_str("\r\n", 2);
            for (size_t i = 0; i < ml.count; i++) {
                write_str(ml.items[i], strlen(ml.items[i]));
                write_str("  ", 2);
            }
            write_str("\r\n", 2);
            *prev_cursor_row = 0;
        }
        refresh_line(prompt, *buf, *len, *pos, prev_cursor_row);
    }

    ml_free(&ml);
    free(word);
}

static char *readline_fallback(const char *prompt) {
    if (g_shell.interactive && prompt) {
        fputs(prompt, stdout);
        fflush(stdout);
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t n = getline(&line, &cap, stdin);
    if (n < 0) {
        free(line);
        return NULL;
    }
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        line[--n] = '\0';
    }
    return line;
}

static void read_csi_seq(char *out, size_t out_size) {
    size_t n = 0;
    while (n + 1 < out_size) {
        unsigned char b = 0;
        if (read(STDIN_FILENO, &b, 1) != 1) {
            break;
        }
        out[n++] = (char)b;
        if (b >= 0x40 && b <= 0x7E) {
            break;
        }
    }
    out[n] = '\0';
}

char *painless_readline(const char *prompt) {
    if (!g_shell.interactive || !enable_raw_mode()) {
        return readline_fallback(prompt);
    }

    size_t cap = 128;
    size_t len = 0;
    size_t pos = 0;
    size_t prev_cursor_row = 0;
    char *buf = painless_xmalloc(cap);
    buf[0] = '\0';

    /* History navigation state */
    size_t hist_idx = g_shell.history_count;
    char *saved_draft = NULL;
    bool in_paste = false;

    write_str(prompt, strlen(prompt));

    for (;;) {
        unsigned char c = 0;
        ssize_t r = read(STDIN_FILENO, &c, 1);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) {
                continue;
            }
            free(saved_draft);
            free(buf);
            disable_raw_mode();
            return NULL;
        }

        /* Handle bracketed paste content verbatim until ESC[201~ */
        if (in_paste) {
            if (c == 27) {
                unsigned char next = 0;
                if (read(STDIN_FILENO, &next, 1) == 1 && next == '[') {
                    char seq[32];
                    read_csi_seq(seq, sizeof(seq));
                    if (strcmp(seq, "201~") == 0) {
                        in_paste = false;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    }
                }
                continue;
            }
            if (c == '\r') {
                char nl = '\n';
                buf_insert(&buf, &cap, &len, &pos, &nl, 1);
                continue;
            }
            if (c == '\n' || c == '\t' || c >= 32) {
                char ch = (char)c;
                buf_insert(&buf, &cap, &len, &pos, &ch, 1);
            }
            continue;
        }

        if (c == '\r' || c == '\n') {
            /* Move cursor to the last line before printing newline so lower lines stay intact */
            size_t total_rows = 0;
            for (size_t i = 0; i < len; i++) {
                if (buf[i] == '\n') total_rows++;
            }
            if (prev_cursor_row < total_rows) {
                char move[32];
                int m = snprintf(move, sizeof(move), "\033[%zuB", total_rows - prev_cursor_row);
                if (m > 0) write_str(move, (size_t)m);
            }
            write_str("\r\n", 2);
            free(saved_draft);
            disable_raw_mode();
            return buf;
        }

        if (c == 3) { /* Ctrl-C */
            write_str("^C\r\n", 4);
            free(saved_draft);
            saved_draft = NULL;
            hist_idx = g_shell.history_count;
            len = 0;
            pos = 0;
            prev_cursor_row = 0;
            buf[0] = '\0';
            g_shell.last_status = 130;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 4) { /* Ctrl-D */
            if (len == 0) {
                write_str("\r\n", 2);
                free(saved_draft);
                free(buf);
                disable_raw_mode();
                return NULL;
            }
            if (pos < len) {
                memmove(buf + pos, buf + pos + 1, len - pos);
                len--;
                refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            }
            continue;
        }

        if (c == 127 || c == '\b') { /* Backspace */
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos + 1);
                pos--;
                len--;
                refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            }
            continue;
        }

        if (c == '\t') { /* Tab completion */
            complete_word(prompt, &buf, &cap, &len, &pos, &prev_cursor_row);
            continue;
        }

        if (c == 1) { /* Ctrl-A: start of current line */
            while (pos > 0 && buf[pos - 1] != '\n') pos--;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 5) { /* Ctrl-E: end of current line */
            while (pos < len && buf[pos] != '\n') pos++;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 11) { /* Ctrl-K: kill to end of line */
            size_t end = pos;
            while (end < len && buf[end] != '\n') end++;
            if (end == pos && end < len) end++;
            memmove(buf + pos, buf + end, len - end + 1);
            len -= (end - pos);
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 21) { /* Ctrl-U: kill to start of current line */
            size_t start = pos;
            while (start > 0 && buf[start - 1] != '\n') start--;
            memmove(buf + start, buf + pos, len - pos + 1);
            len -= (pos - start);
            pos = start;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 23) { /* Ctrl-W: delete previous word */
            size_t old_pos = pos;
            while (pos > 0 && isspace((unsigned char)buf[pos - 1])) {
                pos--;
            }
            while (pos > 0 && !isspace((unsigned char)buf[pos - 1])) {
                pos--;
            }
            memmove(buf + pos, buf + old_pos, len - old_pos + 1);
            len -= (old_pos - pos);
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 12) { /* Ctrl-L: clear screen */
            write_str("\033[2J\033[H", 7);
            prev_cursor_row = 0;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
            continue;
        }

        if (c == 27) { /* Escape sequence */
            unsigned char first = 0;
            if (read(STDIN_FILENO, &first, 1) != 1) continue;

            /* Alt+Enter fallback: ESC followed by CR or LF inserts newline */
            if (first == '\r' || first == '\n') {
                char nl = '\n';
                buf_insert(&buf, &cap, &len, &pos, &nl, 1);
                refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                continue;
            }

            if (first == '[') {
                char seq[32];
                read_csi_seq(seq, sizeof(seq));

                /* Bracketed paste start */
                if (strcmp(seq, "200~") == 0) {
                    in_paste = true;
                    continue;
                }
                /* Shift+Enter (Kitty CSI u: ESC[13;2u, xterm modifyOtherKeys: ESC[27;2;13~) */
                if (strcmp(seq, "13;2u") == 0 || strcmp(seq, "27;2;13~") == 0) {
                    char nl = '\n';
                    buf_insert(&buf, &cap, &len, &pos, &nl, 1);
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    continue;
                }
                if (strcmp(seq, "3~") == 0) { /* Delete */
                    if (pos < len) {
                        memmove(buf + pos, buf + pos + 1, len - pos);
                        len--;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    }
                } else if (strcmp(seq, "1~") == 0 || strcmp(seq, "7~") == 0 ||
                           strcmp(seq, "H") == 0) { /* Home */
                    while (pos > 0 && buf[pos - 1] != '\n') pos--;
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                } else if (strcmp(seq, "4~") == 0 || strcmp(seq, "8~") == 0 ||
                           strcmp(seq, "F") == 0) { /* End */
                    while (pos < len && buf[pos] != '\n') pos++;
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                } else if (strcmp(seq, "A") == 0) { /* Up: previous history */
                    if (g_shell.history_count > 0 && hist_idx > 0) {
                        if (hist_idx == g_shell.history_count) {
                            free(saved_draft);
                            saved_draft = painless_strdup(buf);
                        }
                        hist_idx--;
                        buf_replace(&buf, &cap, &len, &pos, g_shell.history[hist_idx]);
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    }
                } else if (strcmp(seq, "B") == 0) { /* Down: next history */
                    if (hist_idx < g_shell.history_count) {
                        hist_idx++;
                        if (hist_idx == g_shell.history_count) {
                            buf_replace(&buf, &cap, &len, &pos, saved_draft ? saved_draft : "");
                        } else {
                            buf_replace(&buf, &cap, &len, &pos, g_shell.history[hist_idx]);
                        }
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    }
                } else if (strcmp(seq, "C") == 0) { /* Right */
                    if (pos < len) {
                        pos++;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    }
                } else if (strcmp(seq, "D") == 0) { /* Left */
                    if (pos > 0) {
                        pos--;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row);
                    }
                }
            }
            continue;
        }

        if (c >= 32 || c == 0x80) {
            char ch = (char)c;
            buf_insert(&buf, &cap, &len, &pos, &ch, 1);
            refresh_line(prompt, buf, len, pos, &prev_cursor_row);
        }
    }
}
