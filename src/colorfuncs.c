#include "colorfuncs.h"
#include "painless.h"
#include "psl.h"
#include "syntax.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ANSI SGR codes */
#define A_RST     "\033[0m"
#define A_BOLD    "\033[1m"
#define A_DIM     "\033[2m"
#define A_GRAY    "\033[90m"
#define A_RED     "\033[31m"
#define A_BRED    "\033[1;31m"
#define A_GRN     "\033[32m"
#define A_BGRN    "\033[1;32m"
#define A_YLW     "\033[33m"
#define A_BYLW    "\033[1;33m"
#define A_BLU     "\033[34m"
#define A_BBLU    "\033[1;34m"
#define A_MAG     "\033[35m"
#define A_BMAG    "\033[1;35m"
#define A_CYN     "\033[36m"
#define A_BCYN    "\033[1;36m"
#define A_BWHT    "\033[1;37m"

static const char *const DEFAULT_LS_COLORS =
    "rs=0:di=01;34:ln=01;36:mh=00:pi=40;33:so=01;35:do=01;35:bd=40;33;01:"
    "cd=40;33;01:or=40;31;01:mi=00:su=37;41:sg=30;43:ca=00:tw=30;42:ow=34;42:"
    "st=37;44:ex=01;32:*.tar=01;31:*.tgz=01;31:*.arc=01;31:*.arj=01;31:"
    "*.taz=01;31:*.lha=01;31:*.lz4=01;31:*.lzh=01;31:*.lzma=01;31:*.tlz=01;31:"
    "*.txz=01;31:*.tzo=01;31:*.t7z=01;31:*.zip=01;31:*.z=01;31:*.dz=01;31:"
    "*.gz=01;31:*.lrz=01;31:*.lz=01;31:*.lzo=01;31:*.xz=01;31:*.zst=01;31:"
    "*.tzst=01;31:*.bz2=01;31:*.bz=01;31:*.tbz=01;31:*.tbz2=01;31:*.tz=01;31:"
    "*.deb=01;31:*.rpm=01;31:*.jar=01;31:*.rar=01;31:*.7z=01;31:*.xbps=01;31:"
    "*.jpg=01;35:*.jpeg=01;35:*.png=01;35:*.gif=01;35:*.bmp=01;35:*.svg=01;35:"
    "*.webp=01;35:*.mp4=01;35:*.mkv=01;35:*.webm=01;35:*.mp3=00;36:*.flac=00;36:"
    "*.ogg=00;36:*.wav=00;36:*.c=00;33:*.h=00;36:*.cpp=00;33:*.hpp=00;36:"
    "*.ps=01;36:*.py=00;33:*.rs=00;33:*.go=00;36:*.js=00;33:*.ts=00;36:"
    "*.sh=01;32:*.md=01;37:*.json=00;33:*.yml=00;33:*.yaml=00;33:*.toml=00;33:"
    "*Makefile=01;33:*README.md=01;36:";

static const char *const DEFAULT_GREP_COLORS =
    "ms=01;31:mc=01;31:sl=:cx=:fn=35:ln=32:bn=32:se=36";

bool colorfuncs_active(void) {
    if (!psl_colorfuncs_enabled()) {
        return false;
    }
    const char *no_color = getenv("NO_COLOR");
    if (no_color && *no_color) {
        return false;
    }
    const char *force = getenv("FORCE_COLOR");
    if (!force || !*force) {
        force = getenv("CLICOLOR_FORCE");
    }
    if (force && *force && strcmp(force, "0") != 0) {
        return true;
    }
    return isatty(STDOUT_FILENO) != 0;
}

static bool has_help_or_version(char *const *argv, size_t argc) {
    for (size_t i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            break;
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "--version") == 0) {
            return true;
        }
    }
    return false;
}

static bool has_color_flag(char *const *argv, size_t argc) {
    for (size_t i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            break;
        }
        if (strncmp(argv[i], "--color", 7) == 0 || strcmp(argv[i], "--colour") == 0 ||
            strncmp(argv[i], "--colour=", 9) == 0) {
            return true;
        }
    }
    return false;
}

/* Exec external command with one extra flag injected at argv[1] */
static void exec_with_flag(char *const *argv, size_t argc, const char *flag) {
    char **nargv = painless_xmalloc((argc + 2) * sizeof(char *));
    nargv[0] = argv[0];
    nargv[1] = (char *)flag;
    for (size_t i = 1; i < argc; i++) {
        nargv[i + 1] = argv[i];
    }
    nargv[argc + 1] = NULL;
    execvp(nargv[0], nargv);
    fprintf(stderr, "painless: %s: %s\n", nargv[0], strerror(errno));
    _exit(errno == ENOENT ? 127 : 126);
}

/* ---------- Syntax-Highlighted `cat` ---------- */

typedef struct {
    bool number_all;
    bool number_nonblank;
    bool squeeze_blank;
    bool show_ends;
    bool show_tabs;
    unsigned long line_no;
    bool prev_blank;
} CatOpts;

static void cat_emit_line(const char *buf, size_t len, bool has_nl,
                          SyntaxState *st, CatOpts *opts) {
    bool is_blank = (len == 0);
    if (opts->squeeze_blank && is_blank && opts->prev_blank) {
        return;
    }
    opts->prev_blank = is_blank;

    if (opts->number_nonblank) {
        if (!is_blank) {
            fprintf(stdout, A_GRAY "%6lu\t" A_RST, ++opts->line_no);
        }
    } else if (opts->number_all) {
        fprintf(stdout, A_GRAY "%6lu\t" A_RST, ++opts->line_no);
    }

    syntax_highlight_line(st, buf, len, opts->show_tabs, stdout);
    if (opts->show_ends && has_nl) {
        fputs(A_GRAY "$" A_RST, stdout);
    }
    if (has_nl) {
        fputc('\n', stdout);
    }
}

static int cat_stream_fp(FILE *fp, const char *filename, CatOpts *opts) {
    /* Peek first chunk to check for binary data (NUL bytes) and shebang */
    unsigned char probe[4096];
    size_t pn = fread(probe, 1, sizeof(probe), fp);

    if (pn == 0) {
        return ferror(fp) ? 1 : 0;
    }

    /* Binary file check: pass raw bytes through untouched */
    if (memchr(probe, '\0', pn) != NULL) {
        fwrite(probe, 1, pn, stdout);
        unsigned char buf[8192];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
            fwrite(buf, 1, n, stdout);
        }
        fflush(stdout);
        return ferror(fp) ? 1 : 0;
    }

    SyntaxLang lang = syntax_detect_filename(filename);
    if (lang == LANG_PLAIN) {
        /* Inspect first line of probe for shebang / JSON / XML / Diff */
        size_t first_len = 0;
        while (first_len < pn && probe[first_len] != '\n') first_len++;
        lang = syntax_detect_content((const char *)probe, first_len);
    }

    SyntaxState st;
    syntax_state_init(&st, lang);

    /* Line buffer */
    size_t lcap = 256, llen = 0;
    char *lbuf = painless_xmalloc(lcap);

    /* Helper macro-like loop over probe then remaining file */
    unsigned char chunk[8192];
    const unsigned char *src = probe;
    size_t src_len = pn;

    for (;;) {
        for (size_t i = 0; i < src_len; i++) {
            unsigned char c = src[i];
            if (c == '\n') {
                size_t emit_len = llen;
                bool had_cr = (emit_len > 0 && lbuf[emit_len - 1] == '\r');
                if (had_cr) emit_len--;
                cat_emit_line(lbuf, emit_len, true, &st, opts);
                llen = 0;
            } else {
                if (llen + 1 >= lcap) {
                    lcap *= 2;
                    lbuf = painless_xrealloc(lbuf, lcap);
                }
                lbuf[llen++] = (char)c;
            }
        }
        src_len = fread(chunk, 1, sizeof(chunk), fp);
        if (src_len == 0) {
            break;
        }
        src = chunk;
    }

    if (llen > 0) {
        cat_emit_line(lbuf, llen, false, &st, opts);
    }

    free(lbuf);
    fflush(stdout);
    return ferror(fp) ? 1 : 0;
}

static bool run_colored_cat(char *const *argv, size_t argc, int *out_status) {
    CatOpts opts;
    memset(&opts, 0, sizeof(opts));

    const char **files = NULL;
    size_t file_count = 0, file_cap = 0;
    bool end_opts = false;

    for (size_t i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!end_opts && strcmp(a, "--") == 0) {
            end_opts = true;
            continue;
        }
        if (!end_opts && a[0] == '-' && a[1] != '\0') {
            if (a[1] == '-') {
                if (strcmp(a, "--number") == 0) {
                    opts.number_all = true;
                } else if (strcmp(a, "--number-nonblank") == 0) {
                    opts.number_nonblank = true;
                } else if (strcmp(a, "--squeeze-blank") == 0) {
                    opts.squeeze_blank = true;
                } else if (strcmp(a, "--show-ends") == 0) {
                    opts.show_ends = true;
                } else if (strcmp(a, "--show-tabs") == 0) {
                    opts.show_tabs = true;
                } else {
                    /* Unknown long flag (--help, --version, --show-all, etc.): fall back */
                    free(files);
                    return false;
                }
                continue;
            }
            for (const char *p = a + 1; *p; p++) {
                switch (*p) {
                    case 'n': opts.number_all = true; break;
                    case 'b': opts.number_nonblank = true; break;
                    case 's': opts.squeeze_blank = true; break;
                    case 'E': opts.show_ends = true; break;
                    case 'T': opts.show_tabs = true; break;
                    case 'u': break;
                    default:
                        /* Unsupported short flag (-v, -A, -e, -t, etc.): fall back */
                        free(files);
                        return false;
                }
            }
            continue;
        }
        if (file_count == file_cap) {
            file_cap = file_cap ? file_cap * 2 : 4;
            files = painless_xrealloc(files, file_cap * sizeof(char *));
        }
        files[file_count++] = a;
    }

    int rc = 0;
    if (file_count == 0) {
        /* If stdin is an interactive tty, just stream line-by-line without buffering */
        if (isatty(STDIN_FILENO)) {
            SyntaxState st;
            syntax_state_init(&st, LANG_PLAIN);
            char *line = NULL;
            size_t cap = 0;
            ssize_t n;
            while ((n = getline(&line, &cap, stdin)) > 0) {
                bool has_nl = (n > 0 && line[n - 1] == '\n');
                if (has_nl) n--;
                cat_emit_line(line, (size_t)n, has_nl, &st, &opts);
                fflush(stdout);
            }
            free(line);
        } else {
            rc = cat_stream_fp(stdin, NULL, &opts);
        }
    } else {
        for (size_t i = 0; i < file_count; i++) {
            const char *path = files[i];
            if (strcmp(path, "-") == 0) {
                if (cat_stream_fp(stdin, NULL, &opts) != 0) rc = 1;
                continue;
            }
            struct stat sb;
            if (stat(path, &sb) == 0 && S_ISDIR(sb.st_mode)) {
                fprintf(stderr, "cat: %s: Is a directory\n", path);
                rc = 1;
                continue;
            }
            FILE *fp = fopen(path, "rb");
            if (!fp) {
                fprintf(stderr, "cat: %s: %s\n", path, strerror(errno));
                rc = 1;
                continue;
            }
            if (cat_stream_fp(fp, path, &opts) != 0) {
                rc = 1;
            }
            fclose(fp);
        }
    }

    free(files);
    *out_status = rc;
    return true;
}

/* ---------- Generic Pipe Filter Infrastructure ---------- */

typedef void (*LineFilterFn)(const char *line, size_t len, bool has_nl,
                             size_t line_idx, void *ctx);

static int run_piped_filter(char *const *argv, LineFilterFn filter, void *ctx) {
    int pipefd[2];
    if (pipe(pipefd) < 0) {
        execvp(argv[0], argv);
        fprintf(stderr, "painless: %s: %s\n", argv[0], strerror(errno));
        return errno == ENOENT ? 127 : 126;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        execvp(argv[0], argv);
        return errno == ENOENT ? 127 : 126;
    }

    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execvp(argv[0], argv);
        fprintf(stderr, "painless: %s: %s\n", argv[0], strerror(errno));
        _exit(errno == ENOENT ? 127 : 126);
    }

    close(pipefd[1]);
    FILE *fp = fdopen(pipefd[0], "r");
    if (!fp) {
        close(pipefd[0]);
    } else {
        char *line = NULL;
        size_t cap = 0;
        ssize_t n;
        size_t idx = 0;
        while ((n = getline(&line, &cap, fp)) > 0) {
            bool has_nl = (n > 0 && line[n - 1] == '\n');
            size_t len = has_nl ? (size_t)(n - 1) : (size_t)n;
            filter(line, len, has_nl, idx++, ctx);
            fflush(stdout);
        }
        free(line);
        fclose(fp);
    }

    int wstatus = 0;
    while (waitpid(pid, &wstatus, 0) < 0) {
        if (errno == EINTR) continue;
        return 1;
    }
    if (WIFEXITED(wstatus)) return WEXITSTATUS(wstatus);
    if (WIFSIGNALED(wstatus)) return 128 + WTERMSIG(wstatus);
    return 1;
}

/* ---------- Path Color Helper (for find / du) ---------- */

static const char *path_color_for(const char *path) {
    struct stat st;
    if (lstat(path, &st) == 0) {
        if (S_ISLNK(st.st_mode)) return A_BCYN;
        if (S_ISDIR(st.st_mode)) return A_BBLU;
        if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)) return A_BMAG;
        if (S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode)) return A_BYLW;
        if (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) return A_BGRN;
    }
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (base[0] == '.') {
        return A_GRAY;
    }
    const char *dot = strrchr(base, '.');
    if (dot && dot != base) {
        const char *ext = dot + 1;
        if (strcasecmp(ext, "tar") == 0 || strcasecmp(ext, "gz") == 0 ||
            strcasecmp(ext, "tgz") == 0 || strcasecmp(ext, "xz") == 0 ||
            strcasecmp(ext, "zst") == 0 || strcasecmp(ext, "bz2") == 0 ||
            strcasecmp(ext, "zip") == 0 || strcasecmp(ext, "rar") == 0 ||
            strcasecmp(ext, "7z") == 0  || strcasecmp(ext, "deb") == 0 ||
            strcasecmp(ext, "rpm") == 0 || strcasecmp(ext, "xbps") == 0) {
            return A_BRED;
        }
        if (strcasecmp(ext, "png") == 0 || strcasecmp(ext, "jpg") == 0 ||
            strcasecmp(ext, "jpeg") == 0 || strcasecmp(ext, "gif") == 0 ||
            strcasecmp(ext, "svg") == 0 || strcasecmp(ext, "webp") == 0 ||
            strcasecmp(ext, "mp4") == 0 || strcasecmp(ext, "mkv") == 0) {
            return A_BMAG;
        }
        if (strcasecmp(ext, "c") == 0 || strcasecmp(ext, "cpp") == 0 ||
            strcasecmp(ext, "py") == 0 || strcasecmp(ext, "rs") == 0 ||
            strcasecmp(ext, "go") == 0 || strcasecmp(ext, "js") == 0 ||
            strcasecmp(ext, "ts") == 0 || strcasecmp(ext, "ps") == 0 ||
            strcasecmp(ext, "h") == 0  || strcasecmp(ext, "hpp") == 0 ||
            strcasecmp(ext, "json") == 0 || strcasecmp(ext, "yml") == 0 ||
            strcasecmp(ext, "yaml") == 0 || strcasecmp(ext, "toml") == 0) {
            return A_YLW;
        }
    }
    return NULL;
}

/* ---------- Individual Command Line Filters ---------- */

/* 1. head / tail / nl */
typedef struct {
    SyntaxState st;
    bool        is_nl;
    bool        auto_detected;
    bool        follow_mode;
} SyntaxFilterCtx;

static void filter_syntax_stream(const char *line, size_t len, bool has_nl,
                                 size_t line_idx, void *vctx) {
    SyntaxFilterCtx *ctx = (SyntaxFilterCtx *)vctx;

    /* Detect multi-file header: "==> filename <==" */
    if (!ctx->is_nl && len >= 9 &&
        strncmp(line, "==> ", 4) == 0 &&
        strncmp(line + len - 4, " <==", 4) == 0) {
        size_t flen = len - 8;
        char *fname = painless_strndup(line + 4, flen);
        SyntaxLang nl = syntax_detect_filename(fname);
        if (nl == LANG_PLAIN && ctx->follow_mode) {
            nl = LANG_LOG;
        }
        syntax_state_init(&ctx->st, nl);
        ctx->auto_detected = (nl != LANG_PLAIN);
        free(fname);

        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }

    if (ctx->is_nl) {
        /* Leading line number column followed by tab */
        const char *tab = memchr(line, '\t', len);
        if (tab) {
            size_t prefix = (size_t)(tab - line);
            fputs(A_GRAY, stdout);
            fwrite(line, 1, prefix, stdout);
            fputs(A_RST "\t", stdout);
            const char *rest = tab + 1;
            size_t rlen = len - prefix - 1;
            if (line_idx == 0 && !ctx->auto_detected && ctx->st.lang == LANG_PLAIN) {
                SyntaxLang dl = syntax_detect_content(rest, rlen);
                if (dl != LANG_PLAIN) syntax_state_init(&ctx->st, dl);
                ctx->auto_detected = true;
            }
            syntax_highlight_line(&ctx->st, rest, rlen, false, stdout);
            if (has_nl) fputc('\n', stdout);
            return;
        }
    }

    if (line_idx == 0 && !ctx->auto_detected && ctx->st.lang == LANG_PLAIN) {
        SyntaxLang dl = syntax_detect_content(line, len);
        if (dl != LANG_PLAIN) {
            syntax_state_init(&ctx->st, dl);
        } else if (ctx->follow_mode) {
            syntax_state_init(&ctx->st, LANG_LOG);
        }
        ctx->auto_detected = true;
    }

    syntax_highlight_line(&ctx->st, line, len, false, stdout);
    if (has_nl) fputc('\n', stdout);
}

static const char *first_positional_file(char *const *argv, size_t argc, bool *is_follow) {
    bool end_opts = false;
    for (size_t i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!end_opts && strcmp(a, "--") == 0) {
            end_opts = true;
            continue;
        }
        if (!end_opts && a[0] == '-' && a[1] != '\0') {
            if (is_follow && (strcmp(a, "-f") == 0 || strcmp(a, "-F") == 0 ||
                              strcmp(a, "--follow") == 0 ||
                              strncmp(a, "--follow=", 9) == 0)) {
                *is_follow = true;
            }
            /* Options that consume the next argument */
            if (strcmp(a, "-n") == 0 || strcmp(a, "-c") == 0 ||
                strcmp(a, "-s") == 0 || strcmp(a, "-b") == 0 ||
                strcmp(a, "-i") == 0 || strcmp(a, "-l") == 0 ||
                strcmp(a, "-v") == 0 || strcmp(a, "-w") == 0 ||
                strcmp(a, "-d") == 0 || strcmp(a, "-h") == 0 ||
                strcmp(a, "-f") == 0) {
                /* For tail -f, -f does NOT take a next arg */
                if (strcmp(a, "-f") != 0 && i + 1 < argc) {
                    i++;
                }
            }
            continue;
        }
        return a;
    }
    return NULL;
}

/* 2. ps */
static void filter_ps(const char *line, size_t len, bool has_nl,
                      size_t line_idx, void *ctx) {
    (void)ctx;
    if (line_idx == 0) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    size_t i = 0;
    int col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) {
            fputc(line[i++], stdout);
        }
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        const char *w = line + start;

        const char *clr = NULL;
        bool all_digits = true;
        bool is_float = false;
        for (size_t k = 0; k < wlen; k++) {
            if (w[k] == '.') is_float = true;
            else if (!isdigit((unsigned char)w[k])) all_digits = false;
        }

        if (col == 0 && !all_digits) {
            clr = A_GRN; /* USER */
        } else if (all_digits && !is_float && col <= 2) {
            clr = A_BYLW; /* PID / PPID */
        } else if (all_digits && is_float) {
            double val = strtod(w, NULL);
            if (val >= 50.0) clr = A_BRED;
            else if (val >= 10.0) clr = A_BYLW;
            else clr = A_CYN;
        } else if (wlen >= 1 && wlen <= 5 &&
                   (w[0] == 'R' || w[0] == 'S' || w[0] == 'D' || w[0] == 'Z' ||
                    w[0] == 'T' || w[0] == 'I') && col >= 2 && col <= 8) {
            bool stat_like = true;
            for (size_t k = 1; k < wlen; k++) {
                if (!strchr("sNl+<", w[k])) { stat_like = false; break; }
            }
            if (stat_like) {
                if (w[0] == 'R') clr = A_BGRN;
                else if (w[0] == 'Z' || w[0] == 'D') clr = A_BRED;
                else if (w[0] == 'T') clr = A_YLW;
                else clr = A_GRAY;
            }
        } else if (memchr(w, ':', wlen) && col >= 2) {
            clr = A_CYN; /* TIME */
        } else if (col >= 3 && (w[0] == '/' || w[0] == '[')) {
            clr = A_BWHT;
        }

        if (clr) fputs(clr, stdout);
        fwrite(w, 1, wlen, stdout);
        if (clr) fputs(A_RST, stdout);
        col++;
    }
    if (has_nl) fputc('\n', stdout);
}

/* 3. df */
static void filter_df(const char *line, size_t len, bool has_nl,
                      size_t line_idx, void *ctx) {
    (void)ctx;
    if (line_idx == 0) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    size_t i = 0;
    int col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) {
            fputc(line[i++], stdout);
        }
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        const char *w = line + start;

        const char *clr = NULL;
        if (col == 0) {
            clr = A_BBLU; /* Filesystem */
        } else if (wlen >= 2 && w[wlen - 1] == '%' && isdigit((unsigned char)w[0])) {
            long pct = strtol(w, NULL, 10);
            if (pct >= 90) clr = A_BRED;
            else if (pct >= 70) clr = A_BYLW;
            else clr = A_BGRN;
        } else if (w[0] == '/' && col >= 4) {
            clr = A_BGRN; /* Mount point */
        } else if (isdigit((unsigned char)w[0])) {
            clr = A_YLW;
        }

        if (clr) fputs(clr, stdout);
        fwrite(w, 1, wlen, stdout);
        if (clr) fputs(A_RST, stdout);
        col++;
    }
    if (has_nl) fputc('\n', stdout);
}

/* 4. du */
static void filter_du(const char *line, size_t len, bool has_nl,
                      size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t sep = 0;
    while (sep < len && !isspace((unsigned char)line[sep])) sep++;
    if (sep > 0 && sep < len) {
        const char *sclr = A_CYN;
        char last = line[sep - 1];
        if (last == 'G' || last == 'T' || last == 'P') sclr = A_BRED;
        else if (last == 'M') sclr = A_BYLW;
        else if (last == 'K' || last == 'k') sclr = A_CYN;
        else if (isdigit((unsigned char)last)) sclr = A_GRN;

        fputs(sclr, stdout);
        fwrite(line, 1, sep, stdout);
        fputs(A_RST, stdout);

        size_t pstart = sep;
        while (pstart < len && isspace((unsigned char)line[pstart])) {
            fputc(line[pstart++], stdout);
        }
        char *path = painless_strndup(line + pstart, len - pstart);
        const char *pclr = path_color_for(path);
        if (pclr) fputs(pclr, stdout);
        fwrite(line + pstart, 1, len - pstart, stdout);
        if (pclr) fputs(A_RST, stdout);
        free(path);
    } else {
        fwrite(line, 1, len, stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 5. free */
static void filter_free(const char *line, size_t len, bool has_nl,
                        size_t line_idx, void *ctx) {
    (void)ctx;
    if (line_idx == 0) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    size_t i = 0;
    int col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) fputc(line[i++], stdout);
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        const char *clr = NULL;
        if (col == 0) clr = A_BMAG;
        else if (col == 1) clr = A_BWHT;
        else if (col == 2) clr = A_YLW;
        else if (col == 3) clr = A_GRN;
        else clr = A_CYN;
        fputs(clr, stdout);
        fwrite(line + start, 1, wlen, stdout);
        fputs(A_RST, stdout);
        col++;
    }
    if (has_nl) fputc('\n', stdout);
}

/* 6. stat */
static void filter_stat(const char *line, size_t len, bool has_nl,
                        size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t i = 0;
    while (i < len) {
        /* Highlight Label: pairs */
        if (isalpha((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && (isalpha((unsigned char)line[i]) || line[i] == ' ')) i++;
            if (i < len && line[i] == ':' && i - start <= 12) {
                fputs(A_BCYN, stdout);
                fwrite(line + start, 1, i - start + 1, stdout);
                fputs(A_RST, stdout);
                i++;
                continue;
            }
            fwrite(line + start, 1, i - start, stdout);
            continue;
        }
        if (isdigit((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '-' ||
                               line[i] == ':' || line[i] == '.')) {
                i++;
            }
            fputs(A_YLW, stdout);
            fwrite(line + start, 1, i - start, stdout);
            fputs(A_RST, stdout);
            continue;
        }
        if (line[i] == '(') {
            size_t start = i++;
            while (i < len && line[i] != ')') i++;
            if (i < len) i++;
            fputs(A_GRN, stdout);
            fwrite(line + start, 1, i - start, stdout);
            fputs(A_RST, stdout);
            continue;
        }
        fputc(line[i++], stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 7. id */
static void filter_id(const char *line, size_t len, bool has_nl,
                      size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t i = 0;
    while (i < len) {
        if (isalpha((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && isalpha((unsigned char)line[i])) i++;
            if (i < len && line[i] == '=') {
                fputs(A_BCYN, stdout);
                fwrite(line + start, 1, i - start, stdout);
                fputs(A_GRAY "=" A_RST, stdout);
                i++;
                continue;
            }
            fwrite(line + start, 1, i - start, stdout);
            continue;
        }
        if (isdigit((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && isdigit((unsigned char)line[i])) i++;
            fputs(A_BYLW, stdout);
            fwrite(line + start, 1, i - start, stdout);
            fputs(A_RST, stdout);
            continue;
        }
        if (line[i] == '(') {
            fputs(A_GRAY "(" A_BGRN, stdout);
            i++;
            while (i < len && line[i] != ')') fputc(line[i++], stdout);
            if (i < len && line[i] == ')') {
                fputs(A_GRAY ")" A_RST, stdout);
                i++;
            } else {
                fputs(A_RST, stdout);
            }
            continue;
        }
        fputc(line[i++], stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 8. uname */
static void filter_uname(const char *line, size_t len, bool has_nl,
                         size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t i = 0;
    int col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) fputc(line[i++], stdout);
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        const char *clr = A_CYN;
        if (col == 0) clr = A_BCYN;
        else if (col == 1) clr = A_BGRN;
        else if (col == 2) clr = A_BYLW;
        else if (line[start] == '#') clr = A_GRAY;
        fputs(clr, stdout);
        fwrite(line + start, 1, i - start, stdout);
        fputs(A_RST, stdout);
        col++;
    }
    if (has_nl) fputc('\n', stdout);
}

/* 9. wc */
static void filter_wc(const char *line, size_t len, bool has_nl,
                      size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t i = 0;
    int num_col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) fputc(line[i++], stdout);
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        bool is_num = true;
        for (size_t k = 0; k < wlen; k++) {
            if (!isdigit((unsigned char)line[start + k])) { is_num = false; break; }
        }
        const char *clr;
        if (is_num) {
            if (num_col == 0) clr = A_CYN;
            else if (num_col == 1) clr = A_YLW;
            else clr = A_GRN;
            num_col++;
        } else if (wlen == 5 && strncmp(line + start, "total", 5) == 0) {
            clr = A_BMAG;
        } else {
            clr = A_BWHT;
        }
        fputs(clr, stdout);
        fwrite(line + start, 1, wlen, stdout);
        fputs(A_RST, stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 10. find */
static void filter_find(const char *line, size_t len, bool has_nl,
                        size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    char *path = painless_strndup(line, len);
    const char *clr = path_color_for(path);
    const char *slash = strrchr(path, '/');
    if (slash) {
        size_t dlen = (size_t)(slash - path + 1);
        fputs(A_BLU, stdout);
        fwrite(path, 1, dlen, stdout);
        fputs(A_RST, stdout);
        if (clr) fputs(clr, stdout);
        fputs(slash + 1, stdout);
        if (clr) fputs(A_RST, stdout);
    } else {
        if (clr) fputs(clr, stdout);
        fputs(path, stdout);
        if (clr) fputs(A_RST, stdout);
    }
    free(path);
    if (has_nl) fputc('\n', stdout);
}

/* 11. ping */
static void filter_ping(const char *line, size_t len, bool has_nl,
                        size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    if ((len >= 4 && strncmp(line, "PING", 4) == 0) ||
        (len >= 3 && strncmp(line, "---", 3) == 0)) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    if (strstr(line, "100% packet loss") || strstr(line, "Unreachable") ||
        strstr(line, "timed out")) {
        fputs(A_BRED, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    size_t i = 0;
    while (i < len) {
        if (len - i >= 5 && strncmp(line + i, "time=", 5) == 0) {
            fputs(A_GRAY "time=" A_RST, stdout);
            i += 5;
            size_t start = i;
            while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '.')) i++;
            double ms = strtod(line + start, NULL);
            const char *tclr = (ms < 50.0) ? A_BGRN : (ms < 150.0 ? A_BYLW : A_BRED);
            fputs(tclr, stdout);
            fwrite(line + start, 1, i - start, stdout);
            fputs(A_RST, stdout);
            continue;
        }
        if ((len - i >= 9 && strncmp(line + i, "icmp_seq=", 9) == 0) ||
            (len - i >= 4 && strncmp(line + i, "ttl=", 4) == 0)) {
            size_t klen = (line[i] == 'i') ? 9 : 4;
            fputs(A_GRAY, stdout);
            fwrite(line + i, 1, klen, stdout);
            fputs(A_YLW, stdout);
            i += klen;
            while (i < len && isdigit((unsigned char)line[i])) fputc(line[i++], stdout);
            fputs(A_RST, stdout);
            continue;
        }
        if (len - i >= 10 && strncmp(line + i, "bytes from", 10) == 0) {
            fputs(A_GRN "bytes from" A_RST, stdout);
            i += 10;
            continue;
        }
        /* Highlight IPv4 addresses */
        if (isdigit((unsigned char)line[i])) {
            size_t j = i;
            int dots = 0;
            while (j < len && (isdigit((unsigned char)line[j]) || line[j] == '.')) {
                if (line[j] == '.') dots++;
                j++;
            }
            if (dots == 3 && j - i >= 7) {
                fputs(A_BCYN, stdout);
                fwrite(line + i, 1, j - i, stdout);
                fputs(A_RST, stdout);
                i = j;
                continue;
            }
        }
        fputc(line[i++], stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 12. ss / netstat */
static void filter_net(const char *line, size_t len, bool has_nl,
                       size_t line_idx, void *ctx) {
    (void)ctx;
    if (line_idx == 0) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    size_t i = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) fputc(line[i++], stdout);
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        const char *w = line + start;
        const char *clr = NULL;

        if ((wlen == 6 && strncmp(w, "LISTEN", 6) == 0)) clr = A_BGRN;
        else if ((wlen == 5 && strncmp(w, "ESTAB", 5) == 0) ||
                 (wlen == 11 && strncmp(w, "ESTABLISHED", 11) == 0)) clr = A_BCYN;
        else if ((wlen == 6 && strncmp(w, "UNCONN", 6) == 0)) clr = A_BLU;
        else if (wlen >= 4 && strncmp(w, "TIME", 4) == 0) clr = A_YLW;
        else if (wlen >= 5 && (strncmp(w, "CLOSE", 5) == 0 || strncmp(w, "SYN", 3) == 0)) clr = A_BRED;
        else if ((wlen == 3 && (strncmp(w, "tcp", 3) == 0 || strncmp(w, "udp", 3) == 0)) ||
                 (wlen == 4 && (strncmp(w, "tcp6", 4) == 0 || strncmp(w, "udp6", 4) == 0))) clr = A_BMAG;
        else if (memchr(w, ':', wlen) != NULL) clr = A_YLW;

        if (clr) fputs(clr, stdout);
        fwrite(w, 1, wlen, stdout);
        if (clr) fputs(A_RST, stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 13. mount */
static void filter_mount(const char *line, size_t len, bool has_nl,
                         size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t i = 0;
    int col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) fputc(line[i++], stdout);
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        const char *clr = NULL;
        if (col == 0) clr = A_BBLU;
        else if (col == 1 || col == 3) clr = A_GRAY;
        else if (col == 2) clr = A_BGRN;
        else if (col == 4) clr = A_BYLW;
        else clr = A_GRAY;
        fputs(clr, stdout);
        fwrite(line + start, 1, wlen, stdout);
        fputs(A_RST, stdout);
        col++;
    }
    if (has_nl) fputc('\n', stdout);
}

/* 14. lsblk / findmnt */
static void filter_lsblk(const char *line, size_t len, bool has_nl,
                         size_t line_idx, void *ctx) {
    (void)ctx;
    if (line_idx == 0) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
        if (has_nl) fputc('\n', stdout);
        return;
    }
    size_t i = 0;
    int col = 0;
    while (i < len) {
        while (i < len && isspace((unsigned char)line[i])) fputc(line[i++], stdout);
        if (i >= len) break;
        size_t start = i;
        while (i < len && !isspace((unsigned char)line[i])) i++;
        size_t wlen = i - start;
        const char *w = line + start;
        const char *clr = NULL;

        if (col == 0) clr = A_BWHT;
        else if (wlen == 4 && strncmp(w, "disk", 4) == 0) clr = A_BYLW;
        else if (wlen == 4 && strncmp(w, "part", 4) == 0) clr = A_CYN;
        else if ((wlen == 3 && (strncmp(w, "lvm", 3) == 0 || strncmp(w, "rom", 3) == 0)) ||
                 (wlen == 5 && strncmp(w, "crypt", 5) == 0) ||
                 (wlen == 4 && strncmp(w, "loop", 4) == 0)) clr = A_BMAG;
        else if (w[0] == '/' || (wlen >= 6 && strncmp(w, "[SWAP]", 6) == 0)) clr = A_BGRN;
        else if (isdigit((unsigned char)w[0])) clr = A_YLW;

        if (clr) fputs(clr, stdout);
        fwrite(w, 1, wlen, stdout);
        if (clr) fputs(A_RST, stdout);
        col++;
    }
    if (has_nl) fputc('\n', stdout);
}

/* 15. lscpu / key: value */
static void filter_kv_colon(const char *line, size_t len, bool has_nl,
                            size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    const char *colon = memchr(line, ':', len);
    if (colon) {
        size_t klen = (size_t)(colon - line + 1);
        fputs(A_CYN, stdout);
        fwrite(line, 1, klen, stdout);
        fputs(A_RST, stdout);
        size_t pos = klen;
        while (pos < len && isspace((unsigned char)line[pos])) fputc(line[pos++], stdout);
        fputs(A_BWHT, stdout);
        fwrite(line + pos, 1, len - pos, stdout);
        fputs(A_RST, stdout);
    } else {
        fwrite(line, 1, len, stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 16. printenv (KEY=VALUE) */
static void filter_env(const char *line, size_t len, bool has_nl,
                       size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    const char *eq = memchr(line, '=', len);
    if (eq) {
        size_t klen = (size_t)(eq - line);
        fputs(A_BCYN, stdout);
        fwrite(line, 1, klen, stdout);
        fputs(A_GRAY "=" A_GRN, stdout);
        fwrite(eq + 1, 1, len - klen - 1, stdout);
        fputs(A_RST, stdout);
    } else {
        fwrite(line, 1, len, stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 17. uptime / w / who / date */
static void filter_time_info(const char *line, size_t len, bool has_nl,
                             size_t line_idx, void *ctx) {
    (void)line_idx;
    (void)ctx;
    size_t i = 0;
    while (i < len) {
        /* HH:MM(:SS) */
        if (isdigit((unsigned char)line[i]) && i + 4 < len && line[i + 2] == ':') {
            size_t start = i;
            while (i < len && (isdigit((unsigned char)line[i]) || line[i] == ':')) i++;
            fputs(A_BYLW, stdout);
            fwrite(line + start, 1, i - start, stdout);
            fputs(A_RST, stdout);
            continue;
        }
        if (len - i >= 13 && strncmp(line + i, "load average:", 13) == 0) {
            fputs(A_BCYN "load average:" A_RST, stdout);
            i += 13;
            continue;
        }
        if (isdigit((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '.')) i++;
            fputs(A_CYN, stdout);
            fwrite(line + start, 1, i - start, stdout);
            fputs(A_RST, stdout);
            continue;
        }
        fputc(line[i++], stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* 18. cal */
static void filter_cal(const char *line, size_t len, bool has_nl,
                       size_t line_idx, void *ctx) {
    (void)ctx;
    if (line_idx == 0) {
        fputs(A_BCYN, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
    } else if (line_idx == 1) {
        fputs(A_YLW, stdout);
        fwrite(line, 1, len, stdout);
        fputs(A_RST, stdout);
    } else {
        fwrite(line, 1, len, stdout);
    }
    if (has_nl) fputc('\n', stdout);
}

/* ---------- Main Dispatch ---------- */

bool colorfuncs_try_exec(char *const *argv, size_t argc, int *out_status) {
    if (!argv || argc == 0 || !argv[0]) {
        return false;
    }
    const char *cmd = argv[0];

    /* Only colorize bare command names (allow `/bin/ls` or `/bin/cat` to bypass) */
    if (strchr(cmd, '/') != NULL) {
        return false;
    }

    if (has_help_or_version(argv, argc)) {
        return false;
    }

    /* 1. Built-in syntax-highlighted `cat` */
    if (strcmp(cmd, "cat") == 0) {
        return run_colored_cat(argv, argc, out_status);
    }

    /* 2. Direct flag-injected external commands */
    if (strcmp(cmd, "ls") == 0 || strcmp(cmd, "dir") == 0 || strcmp(cmd, "vdir") == 0) {
        const char *lsc = getenv("LS_COLORS");
        if (!lsc || !*lsc) {
            setenv("LS_COLORS", DEFAULT_LS_COLORS, 1);
        }
        if (!has_color_flag(argv, argc)) {
            exec_with_flag(argv, argc, "--color=always");
        }
        return false;
    }

    if (strcmp(cmd, "grep") == 0 || strcmp(cmd, "egrep") == 0 || strcmp(cmd, "fgrep") == 0) {
        const char *gc = getenv("GREP_COLORS");
        if (!gc || !*gc) {
            setenv("GREP_COLORS", DEFAULT_GREP_COLORS, 1);
        }
        bool quiet = false;
        for (size_t i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--") == 0) break;
            if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--quiet") == 0 ||
                strcmp(argv[i], "--silent") == 0) {
                quiet = true;
                break;
            }
        }
        if (!quiet && !has_color_flag(argv, argc)) {
            exec_with_flag(argv, argc, "--color=always");
        }
        return false;
    }

    if (strcmp(cmd, "diff") == 0) {
        bool brief = false;
        for (size_t i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--") == 0) break;
            if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--brief") == 0) {
                brief = true;
                break;
            }
        }
        if (!brief && !has_color_flag(argv, argc)) {
            exec_with_flag(argv, argc, "--color=always");
        }
        return false;
    }

    if (strcmp(cmd, "ip") == 0) {
        bool skip = false;
        for (size_t i = 1; i < argc; i++) {
            if (strncmp(argv[i], "-c", 2) == 0 || strncmp(argv[i], "-color", 6) == 0 ||
                strncmp(argv[i], "--color", 7) == 0 || strcmp(argv[i], "-j") == 0 ||
                strcmp(argv[i], "-json") == 0 || strcmp(argv[i], "-V") == 0 ||
                strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "-help") == 0) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            exec_with_flag(argv, argc, "-c=always");
        }
        return false;
    }

    if (strcmp(cmd, "dmesg") == 0) {
        if (!has_color_flag(argv, argc)) {
            exec_with_flag(argv, argc, "--color=always");
        }
        return false;
    }

    if (strcmp(cmd, "tree") == 0) {
        bool skip = false;
        for (size_t i = 1; i < argc; i++) {
            if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "-C") == 0) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            exec_with_flag(argv, argc, "-C");
        }
        return false;
    }

    if (strcmp(cmd, "jq") == 0) {
        bool skip = false;
        for (size_t i = 1; i < argc; i++) {
            if (strcmp(argv[i], "-M") == 0 || strcmp(argv[i], "--monochrome-output") == 0 ||
                strcmp(argv[i], "-C") == 0 || strcmp(argv[i], "--color-output") == 0 ||
                strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--raw-output") == 0) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            exec_with_flag(argv, argc, "-C");
        }
        return false;
    }

    /* 3. Stream-colorized standard commands */
    if (strcmp(cmd, "head") == 0 || strcmp(cmd, "tail") == 0 || strcmp(cmd, "nl") == 0) {
        bool follow = false;
        const char *fname = first_positional_file(argv, argc, &follow);
        SyntaxLang lang = fname ? syntax_detect_filename(fname) : LANG_PLAIN;
        if (lang == LANG_PLAIN && follow) {
            lang = LANG_LOG;
        }
        SyntaxFilterCtx ctx;
        syntax_state_init(&ctx.st, lang);
        ctx.is_nl = (strcmp(cmd, "nl") == 0);
        ctx.auto_detected = (lang != LANG_PLAIN);
        ctx.follow_mode = follow;
        *out_status = run_piped_filter(argv, filter_syntax_stream, &ctx);
        return true;
    }

    if (strcmp(cmd, "ps") == 0) {
        *out_status = run_piped_filter(argv, filter_ps, NULL);
        return true;
    }
    if (strcmp(cmd, "df") == 0) {
        *out_status = run_piped_filter(argv, filter_df, NULL);
        return true;
    }
    if (strcmp(cmd, "du") == 0) {
        *out_status = run_piped_filter(argv, filter_du, NULL);
        return true;
    }
    if (strcmp(cmd, "free") == 0) {
        *out_status = run_piped_filter(argv, filter_free, NULL);
        return true;
    }
    if (strcmp(cmd, "stat") == 0) {
        *out_status = run_piped_filter(argv, filter_stat, NULL);
        return true;
    }
    if (strcmp(cmd, "id") == 0) {
        *out_status = run_piped_filter(argv, filter_id, NULL);
        return true;
    }
    if (strcmp(cmd, "uname") == 0) {
        *out_status = run_piped_filter(argv, filter_uname, NULL);
        return true;
    }
    if (strcmp(cmd, "wc") == 0) {
        *out_status = run_piped_filter(argv, filter_wc, NULL);
        return true;
    }
    if (strcmp(cmd, "find") == 0) {
        *out_status = run_piped_filter(argv, filter_find, NULL);
        return true;
    }
    if (strcmp(cmd, "ping") == 0) {
        *out_status = run_piped_filter(argv, filter_ping, NULL);
        return true;
    }
    if (strcmp(cmd, "ss") == 0 || strcmp(cmd, "netstat") == 0) {
        *out_status = run_piped_filter(argv, filter_net, NULL);
        return true;
    }
    if (strcmp(cmd, "mount") == 0) {
        *out_status = run_piped_filter(argv, filter_mount, NULL);
        return true;
    }
    if (strcmp(cmd, "lsblk") == 0 || strcmp(cmd, "findmnt") == 0) {
        *out_status = run_piped_filter(argv, filter_lsblk, NULL);
        return true;
    }
    if (strcmp(cmd, "lscpu") == 0) {
        *out_status = run_piped_filter(argv, filter_kv_colon, NULL);
        return true;
    }
    if (strcmp(cmd, "printenv") == 0) {
        *out_status = run_piped_filter(argv, filter_env, NULL);
        return true;
    }
    if (strcmp(cmd, "uptime") == 0 || strcmp(cmd, "w") == 0 ||
        strcmp(cmd, "who") == 0 || strcmp(cmd, "date") == 0) {
        *out_status = run_piped_filter(argv, filter_time_info, NULL);
        return true;
    }
    if (strcmp(cmd, "cal") == 0) {
        *out_status = run_piped_filter(argv, filter_cal, NULL);
        return true;
    }

    return false;
}
