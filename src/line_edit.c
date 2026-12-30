#include "painless.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

/* Step backward one UTF-8 codepoint */
static size_t utf8_prev(const char *buf, size_t pos) {
    if (pos == 0) {
        return 0;
    }
    pos--;
    while (pos > 0 && (((unsigned char)buf[pos]) & 0xC0) == 0x80) {
        pos--;
    }
    return pos;
}

/* Step forward one UTF-8 codepoint */
static size_t utf8_next(const char *buf, size_t len, size_t pos) {
    if (pos >= len) {
        return len;
    }
    pos++;
    while (pos < len && (((unsigned char)buf[pos]) & 0xC0) == 0x80) {
        pos++;
    }
    return pos;
}

/* Expected byte length of a UTF-8 sequence from its leading byte */
static size_t utf8_seq_len(unsigned char c) {
    if ((c & 0x80) == 0x00) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

/* Display column width of a UTF-8 slice (ignoring ANSI CSI escape sequences) */
static size_t utf8_display_width(const char *s, size_t len) {
    size_t cols = 0;
    size_t i = 0;
    mbstate_t st;
    memset(&st, 0, sizeof(st));

    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b == 0x1B && i + 1 < len && s[i + 1] == '[') {
            i += 2;
            while (i < len && !((unsigned char)s[i] >= 0x40 && (unsigned char)s[i] <= 0x7E)) {
                i++;
            }
            if (i < len) i++;
            continue;
        }
        if (b < 0x80) {
            cols++;
            i++;
            continue;
        }
        wchar_t wc = 0;
        size_t consumed = mbrtowc(&wc, s + i, len - i, &st);
        if (consumed == (size_t)-1 || consumed == (size_t)-2 || consumed == 0) {
            memset(&st, 0, sizeof(st));
            /* Fallback: advance past one UTF-8 codepoint and count as 1 column */
            i = utf8_next(s, len, i);
            cols++;
            continue;
        }
        int w = wcwidth(wc);
        if (w > 0) {
            cols += (size_t)w;
        }
        i += consumed;
    }
    return cols;
}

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
    const char *p = line;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if (!*p) {
        return;
    }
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

/* Completion list */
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
    ml->items = NULL;
    ml->count = 0;
    ml->cap = 0;
}

static int cmp_strptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

/* Built-in fallback suggestions for common commands/subcommands */
static const char *const BUILTIN_SUGGESTIONS[] = {
    "git add .",
    "git add ",
    "git commit -m \"\"",
    "git status",
    "git push",
    "git pull",
    "git clone ",
    "git checkout ",
    "git switch ",
    "git branch",
    "git diff",
    "git log --oneline",
    "git init",
    "git remote -v",
    "bmake clean && bmake",
    "bmake install",
    "sudo xbps-install -S ",
    "sudo xbps-remove ",
    "exec -sh ",
    "~~ reread",
    "~~ -v",
    "reread",
    "ls -la",
    "mkdir -p ",
    "chmod +x ",
    "rm -rf ",
    NULL
};

/* Find most recent history entry (or built-in command hint) starting with buf */
static const char *find_suggestion(const char *buf, size_t len, size_t pos) {
    if (len == 0 || pos != len) {
        return NULL;
    }
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            return NULL;
        }
    }
    for (size_t i = g_shell.history_count; i > 0; i--) {
        const char *h = g_shell.history[i - 1];
        if (strchr(h, '\n')) {
            continue;
        }
        size_t hlen = strlen(h);
        if (hlen > len && strncmp(h, buf, len) == 0) {
            return h + len;
        }
    }
    for (size_t i = 0; BUILTIN_SUGGESTIONS[i] != NULL; i++) {
        const char *s = BUILTIN_SUGGESTIONS[i];
        size_t slen = strlen(s);
        if (slen > len && strncmp(s, buf, len) == 0) {
            return s + len;
        }
    }
    return NULL;
}

/* Visible column width of prompt (ignoring ANSI CSI escape sequences) */
static size_t visible_prompt_len(const char *prompt) {
    return prompt ? utf8_display_width(prompt, strlen(prompt)) : 0;
}

/* Interactive completion menu state */
typedef struct {
    bool      active;
    MatchList matches;
    size_t    selected;
    size_t    word_start;
    size_t    word_len;
} CompMenu;

/* Query terminal width in columns (falls back to 80 if unknown). */
static size_t terminal_cols(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        return (size_t)ws.ws_col;
    }
    return 80;
}

/*
 * Advance (row, col) by the display width of UTF-8 text s[0..len),
 * accounting for explicit '\n' newlines and soft-wrapping at `term_cols`.
 */
static void advance_cursor_pos(const char *s, size_t len, size_t term_cols,
                               size_t *row, size_t *col) {
    size_t i = 0;
    while (i < len) {
        if (s[i] == '\n') {
            (*row)++;
            *col = 0;
            i++;
            continue;
        }
        size_t next = utf8_next(s, len, i);
        size_t w = utf8_display_width(s + i, next - i);
        if (term_cols > 0 && *col + w > term_cols && *col > 0) {
            (*row)++;
            *col = 0;
        }
        *col += w;
        if (term_cols > 0 && *col >= term_cols) {
            (*row)++;
            *col -= term_cols;
        }
        i = next;
    }
}

/* Multi-line + soft-wrap + ghost-suggestion + interactive-menu redraw */
static void refresh_line(const char *prompt, const char *buf, size_t len, size_t pos,
                         size_t *prev_cursor_row, const CompMenu *menu, bool show_ghost) {
    char move[64];
    size_t cols = terminal_cols();

    if (*prev_cursor_row > 0) {
        int m = snprintf(move, sizeof(move), "\033[%zuA", *prev_cursor_row);
        if (m > 0) write_str(move, (size_t)m);
    }
    /* Return to col 0 and clear to end of screen */
    write_str("\r\033[J", 4);
    write_str(prompt, strlen(prompt));

    /* Write buffer, rendering '\n' as "\r\n" */
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            if (i > start) {
                write_str(buf + start, i - start);
            }
            write_str("\r\n", 2);
            start = i + 1;
        }
    }
    if (len > start) {
        write_str(buf + start, len - start);
    }

    /* Render semi-transparent history suggestion when enabled & menu closed */
    const char *ghost = NULL;
    if (show_ghost && (!menu || !menu->active)) {
        ghost = find_suggestion(buf, len, pos);
        if (ghost && *ghost) {
            write_str("\033[90m", 5);
            write_str(ghost, strlen(ghost));
            write_str("\033[0m", 4);
        }
    }

    /* Compute prompt, cursor, and end-of-content positions with soft-wrapping */
    size_t prompt_w = visible_prompt_len(prompt);
    size_t cur_row = 0;
    size_t cur_col = (cols > 0) ? (prompt_w % cols) : prompt_w;
    if (cols > 0) {
        cur_row = prompt_w / cols;
    }
    advance_cursor_pos(buf, pos, cols, &cur_row, &cur_col);

    size_t total_rows = cur_row;
    size_t end_col = cur_col;
    if (pos < len) {
        advance_cursor_pos(buf + pos, len - pos, cols, &total_rows, &end_col);
    }
    if (ghost && *ghost) {
        advance_cursor_pos(ghost, strlen(ghost), cols, &total_rows, &end_col);
    }
    /* Avoid phantom row if output ended at exact right margin with no extra char */
    if (end_col == 0 && total_rows > cur_row &&
        !(len > 0 && buf[len - 1] == '\n' && (!ghost || !*ghost))) {
        /* If a character wrapped exactly to the margin, keep row in sync with tty cursor */
        total_rows--;
    }

    /* Render interactive completion TUI menu below the input lines */
    size_t menu_rows = 0;
    if (menu && menu->active && menu->matches.count > 0) {
        size_t max_show = 10;
        size_t count = menu->matches.count;
        size_t win_start = 0;
        if (count > max_show) {
            if (menu->selected >= max_show) {
                win_start = menu->selected - max_show + 1;
            }
        }
        size_t win_end = win_start + max_show;
        if (win_end > count) win_end = count;

        for (size_t i = win_start; i < win_end; i++) {
            write_str("\r\n", 2);
            menu_rows++;
            if (i == menu->selected) {
                write_str("\033[7m> ", 6);
                write_str(menu->matches.items[i], strlen(menu->matches.items[i]));
                write_str(" \033[0m", 5);
            } else {
                write_str("  ", 2);
                write_str(menu->matches.items[i], strlen(menu->matches.items[i]));
            }
        }
        if (count > max_show) {
            char footer[64];
            int fl = snprintf(footer, sizeof(footer), "\r\n\033[90m  [%zu/%zu]\033[0m",
                              menu->selected + 1, count);
            if (fl > 0) {
                write_str(footer, (size_t)fl);
                menu_rows++;
            }
        }
    }

    size_t bottom_row = total_rows + menu_rows;
    if (cur_row < bottom_row) {
        int m = snprintf(move, sizeof(move), "\033[%zuA", bottom_row - cur_row);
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

static void menu_close(CompMenu *menu) {
    if (menu->active) {
        ml_free(&menu->matches);
        menu->active = false;
        menu->selected = 0;
        menu->word_start = 0;
        menu->word_len = 0;
    }
}

static void menu_apply_selection(CompMenu *menu, char **buf, size_t *cap, size_t *len, size_t *pos) {
    if (!menu->active || menu->matches.count == 0) {
        return;
    }
    const char *m = menu->matches.items[menu->selected];
    size_t mlen = strlen(m);
    size_t start = menu->word_start;
    size_t old_wlen = menu->word_len;

    /* Remove original word fragment */
    memmove(*buf + start, *buf + start + old_wlen, *len - (start + old_wlen) + 1);
    *len -= old_wlen;
    *pos = start;

    /* Insert selected match (and space if not a directory) */
    buf_insert(buf, cap, len, pos, m, mlen);
    if (mlen > 0 && m[mlen - 1] != '/') {
        buf_insert(buf, cap, len, pos, " ", 1);
    }
    menu_close(menu);
}

static void collect_matches(const char *buf, size_t pos, size_t *out_start, size_t *out_wlen,
                            MatchList *ml) {
    size_t start = pos;
    while (start > 0 && !isspace((unsigned char)buf[start - 1]) &&
           buf[start - 1] != '|' && buf[start - 1] != ';' &&
           buf[start - 1] != '&') {
        start--;
    }

    size_t wlen = pos - start;
    char *word = painless_strndup(buf + start, wlen);
    *out_start = start;
    *out_wlen = wlen;

    bool is_cmd = true;
    for (size_t i = 0; i < start; i++) {
        char c = buf[i];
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

    if (is_cmd) {
        static const char *const builtins[] = {
            "cd", "pwd", "echo", "export", "unset", "env",
            "alias", "unalias", "type", "history", "source", "deactivate",
            "reread", "~~", "exec", "clear", "help", "exit", "jobs", NULL
        };
        for (size_t i = 0; builtins[i]; i++) {
            if (strncmp(builtins[i], word, wlen) == 0) {
                ml_add_unique(ml, builtins[i]);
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
                            ml_add_unique(ml, de->d_name);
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
                    ml_add_unique(ml, full);
                }
            }
            closedir(d);
        }
        free(dir_part);
    }

    if (ml->count > 1) {
        qsort(ml->items, ml->count, sizeof(char *), cmp_strptr);
    }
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

    size_t hist_idx = g_shell.history_count;
    char *saved_draft = NULL;
    bool in_paste = false;
    CompMenu menu = {0};

    write_str(prompt, strlen(prompt));

    for (;;) {
        unsigned char c = 0;
        ssize_t r = read(STDIN_FILENO, &c, 1);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) {
                continue;
            }
            menu_close(&menu);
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
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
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
            if (menu.active) {
                menu_apply_selection(&menu, &buf, &cap, &len, &pos);
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                continue;
            }
            /* Clear any trailing ghost suggestion and move cursor to end of buffer */
            refresh_line(prompt, buf, len, len, &prev_cursor_row, NULL, false);
            write_str("\r\n", 2);
            menu_close(&menu);
            free(saved_draft);
            disable_raw_mode();
            return buf;
        }

        if (c == 3) { /* Ctrl-C */
            if (menu.active) {
                menu_close(&menu);
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                continue;
            }
            write_str("^C\r\n", 4);
            free(saved_draft);
            saved_draft = NULL;
            hist_idx = g_shell.history_count;
            len = 0;
            pos = 0;
            prev_cursor_row = 0;
            buf[0] = '\0';
            g_shell.last_status = 130;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 4) { /* Ctrl-D */
            menu_close(&menu);
            if (len == 0) {
                write_str("\r\n", 2);
                free(saved_draft);
                free(buf);
                disable_raw_mode();
                return NULL;
            }
            if (pos < len) {
                size_t next = utf8_next(buf, len, pos);
                memmove(buf + pos, buf + next, len - next + 1);
                len -= (next - pos);
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            }
            continue;
        }

        if (c == '\t') { /* Tab: open interactive completion TUI or cycle forward */
            if (menu.active) {
                menu.selected = (menu.selected + 1) % menu.matches.count;
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                continue;
            }
            MatchList ml = {NULL, 0, 0};
            size_t wstart = 0, wlen = 0;
            collect_matches(buf, pos, &wstart, &wlen, &ml);
            if (ml.count == 1) {
                const char *m = ml.items[0];
                size_t mlen = strlen(m);
                if (mlen > wlen) {
                    buf_insert(&buf, &cap, &len, &pos, m + wlen, mlen - wlen);
                    if (m[mlen - 1] != '/') {
                        buf_insert(&buf, &cap, &len, &pos, " ", 1);
                    }
                }
                ml_free(&ml);
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            } else if (ml.count > 1) {
                menu.active = true;
                menu.matches = ml;
                menu.selected = 0;
                menu.word_start = wstart;
                menu.word_len = wlen;
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            } else {
                ml_free(&ml);
            }
            continue;
        }

        if (c == 127 || c == '\b') { /* Backspace (UTF-8 aware) */
            menu_close(&menu);
            if (pos > 0) {
                size_t prev = utf8_prev(buf, pos);
                memmove(buf + prev, buf + pos, len - pos + 1);
                len -= (pos - prev);
                pos = prev;
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            }
            continue;
        }

        if (c == 1) { /* Ctrl-A */
            menu_close(&menu);
            while (pos > 0 && buf[pos - 1] != '\n') pos--;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 5) { /* Ctrl-E */
            menu_close(&menu);
            while (pos < len && buf[pos] != '\n') pos++;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 11) { /* Ctrl-K */
            menu_close(&menu);
            size_t end = pos;
            while (end < len && buf[end] != '\n') end++;
            if (end == pos && end < len) end++;
            memmove(buf + pos, buf + end, len - end + 1);
            len -= (end - pos);
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 21) { /* Ctrl-U */
            menu_close(&menu);
            size_t start = pos;
            while (start > 0 && buf[start - 1] != '\n') start--;
            memmove(buf + start, buf + pos, len - pos + 1);
            len -= (pos - start);
            pos = start;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 23) { /* Ctrl-W */
            menu_close(&menu);
            size_t old_pos = pos;
            while (pos > 0 && isspace((unsigned char)buf[pos - 1])) {
                pos--;
            }
            while (pos > 0 && !isspace((unsigned char)buf[pos - 1])) {
                pos--;
            }
            memmove(buf + pos, buf + old_pos, len - old_pos + 1);
            len -= (old_pos - pos);
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 12) { /* Ctrl-L */
            menu_close(&menu);
            write_str("\033[H\033[2J\033[3J", 11);
            prev_cursor_row = 0;
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
            continue;
        }

        if (c == 27) { /* Escape sequence */
            unsigned char first = 0;
            if (read(STDIN_FILENO, &first, 1) != 1) {
                if (menu.active) {
                    menu_close(&menu);
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                }
                continue;
            }

            /* Alt+Enter fallback */
            if (first == '\r' || first == '\n') {
                menu_close(&menu);
                char nl = '\n';
                buf_insert(&buf, &cap, &len, &pos, &nl, 1);
                refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                continue;
            }

            if (first == '[') {
                char seq[32];
                read_csi_seq(seq, sizeof(seq));

                /* Bracketed paste start */
                if (strcmp(seq, "200~") == 0) {
                    menu_close(&menu);
                    in_paste = true;
                    continue;
                }
                /* Ctrl+Tab: accept inline history suggestion */
                if (strcmp(seq, "9;5u") == 0 || strcmp(seq, "27;5;9~") == 0) {
                    menu_close(&menu);
                    const char *ghost = find_suggestion(buf, len, pos);
                    if (ghost && *ghost) {
                        buf_insert(&buf, &cap, &len, &pos, ghost, strlen(ghost));
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    }
                    continue;
                }
                /* Shift+Tab: previous item in completion menu */
                if (strcmp(seq, "Z") == 0) {
                    if (menu.active && menu.matches.count > 0) {
                        menu.selected = (menu.selected == 0)
                                            ? menu.matches.count - 1
                                            : menu.selected - 1;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    }
                    continue;
                }
                /* Shift+Enter */
                if (strcmp(seq, "13;2u") == 0 || strcmp(seq, "27;2;13~") == 0) {
                    menu_close(&menu);
                    char nl = '\n';
                    buf_insert(&buf, &cap, &len, &pos, &nl, 1);
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    continue;
                }
                if (strcmp(seq, "3~") == 0) { /* Delete (UTF-8 aware) */
                    menu_close(&menu);
                    if (pos < len) {
                        size_t next = utf8_next(buf, len, pos);
                        memmove(buf + pos, buf + next, len - next + 1);
                        len -= (next - pos);
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    }
                } else if (strcmp(seq, "1~") == 0 || strcmp(seq, "7~") == 0 ||
                           strcmp(seq, "H") == 0) { /* Home */
                    menu_close(&menu);
                    while (pos > 0 && buf[pos - 1] != '\n') pos--;
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                } else if (strcmp(seq, "4~") == 0 || strcmp(seq, "8~") == 0 ||
                           strcmp(seq, "F") == 0) { /* End */
                    menu_close(&menu);
                    while (pos < len && buf[pos] != '\n') pos++;
                    refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                } else if (strcmp(seq, "A") == 0) { /* Up */
                    if (menu.active) {
                        menu.selected = (menu.selected == 0)
                                            ? menu.matches.count - 1
                                            : menu.selected - 1;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    } else if (g_shell.history_count > 0 && hist_idx > 0) {
                        if (hist_idx == g_shell.history_count) {
                            free(saved_draft);
                            saved_draft = painless_strdup(buf);
                        }
                        hist_idx--;
                        buf_replace(&buf, &cap, &len, &pos, g_shell.history[hist_idx]);
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    }
                } else if (strcmp(seq, "B") == 0) { /* Down */
                    if (menu.active) {
                        menu.selected = (menu.selected + 1) % menu.matches.count;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    } else if (hist_idx < g_shell.history_count) {
                        hist_idx++;
                        if (hist_idx == g_shell.history_count) {
                            buf_replace(&buf, &cap, &len, &pos, saved_draft ? saved_draft : "");
                        } else {
                            buf_replace(&buf, &cap, &len, &pos, g_shell.history[hist_idx]);
                        }
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    }
                } else if (strcmp(seq, "C") == 0) { /* Right */
                    if (menu.active) {
                        menu.selected = (menu.selected + 1) % menu.matches.count;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    } else if (pos < len) {
                        pos = utf8_next(buf, len, pos);
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    } else {
                        /* Accept ghost suggestion with Right arrow at end of line */
                        const char *ghost = find_suggestion(buf, len, pos);
                        if (ghost && *ghost) {
                            buf_insert(&buf, &cap, &len, &pos, ghost, strlen(ghost));
                            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                        }
                    }
                } else if (strcmp(seq, "D") == 0) { /* Left */
                    if (menu.active) {
                        menu.selected = (menu.selected == 0)
                                            ? menu.matches.count - 1
                                            : menu.selected - 1;
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    } else if (pos > 0) {
                        pos = utf8_prev(buf, pos);
                        refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
                    }
                }
            }
            continue;
        }

        if (c >= 32) {
            menu_close(&menu);
            char ubuf[4];
            size_t need = utf8_seq_len(c);
            size_t got = 1;
            ubuf[0] = (char)c;
            while (got < need) {
                unsigned char cont = 0;
                if (read(STDIN_FILENO, &cont, 1) != 1) {
                    break;
                }
                ubuf[got++] = (char)cont;
            }
            buf_insert(&buf, &cap, &len, &pos, ubuf, got);
            refresh_line(prompt, buf, len, pos, &prev_cursor_row, &menu, true);
        }
    }
}
