#include "painless.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Simple growable byte buffer */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_init(StrBuf *sb) {
    sb->cap = 64;
    sb->len = 0;
    sb->data = painless_xmalloc(sb->cap);
    sb->data[0] = '\0';
}

static void sb_reserve(StrBuf *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) {
        return;
    }
    while (sb->len + extra + 1 > sb->cap) {
        sb->cap *= 2;
    }
    sb->data = painless_xrealloc(sb->data, sb->cap);
}

static void sb_push(StrBuf *sb, char c) {
    sb_reserve(sb, 1);
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    if (!s || !*s) {
        return;
    }
    size_t n = strlen(s);
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void tl_push(TokenList *tl, TokenType type, char *value) {
    if (tl->count == tl->capacity) {
        tl->capacity = tl->capacity ? tl->capacity * 2 : 16;
        tl->items = painless_xrealloc(tl->items, tl->capacity * sizeof(Token));
    }
    tl->items[tl->count].type = type;
    tl->items[tl->count].value = value;
    tl->count++;
}

static void expand_var(StrBuf *sb, const char **pp) {
    const char *p = *pp; /* points right after '$' */
    char numbuf[32];

    if (*p == '?') {
        snprintf(numbuf, sizeof(numbuf), "%d", g_shell.last_status);
        sb_append(sb, numbuf);
        *pp = p + 1;
        return;
    }
    if (*p == '$') {
        snprintf(numbuf, sizeof(numbuf), "%ld", (long)getpid());
        sb_append(sb, numbuf);
        *pp = p + 1;
        return;
    }
    if (*p == '{') {
        p++;
        const char *start = p;
        while (*p && *p != '}') {
            p++;
        }
        if (*p != '}') {
            /* Unclosed brace: treat literally */
            sb_push(sb, '$');
            sb_push(sb, '{');
            *pp = start;
            return;
        }
        size_t len = (size_t)(p - start);
        if (len == 1 && *start == '?') {
            snprintf(numbuf, sizeof(numbuf), "%d", g_shell.last_status);
            sb_append(sb, numbuf);
        } else if (len == 1 && *start == '$') {
            snprintf(numbuf, sizeof(numbuf), "%ld", (long)getpid());
            sb_append(sb, numbuf);
        } else if (len > 0) {
            /* Support basic POSIX parameter expansions: :-, -, :+, + */
            size_t name_len = 0;
            while (name_len < len && (isalnum((unsigned char)start[name_len]) || start[name_len] == '_')) {
                name_len++;
            }
            if (name_len > 0 && name_len < len &&
                (start[name_len] == ':' || start[name_len] == '-' || start[name_len] == '+')) {
                bool check_empty = false;
                size_t op_pos = name_len;
                if (start[op_pos] == ':' && op_pos + 1 < len) {
                    check_empty = true;
                    op_pos++;
                }
                char op = start[op_pos];
                if (op == '-' || op == '+') {
                    char *name = painless_strndup(start, name_len);
                    const char *val = getenv(name);
                    free(name);
                    bool is_set = check_empty ? (val && *val) : (val != NULL);
                    const char *word = start + op_pos + 1;
                    size_t word_len = (size_t)((start + len) - word);
                    if (op == '-') {
                        if (is_set) {
                            sb_append(sb, val);
                        } else if (word_len > 0) {
                            char *def = painless_strndup(word, word_len);
                            sb_append(sb, def);
                            free(def);
                        }
                    } else {
                        if (is_set && word_len > 0) {
                            char *alt = painless_strndup(word, word_len);
                            sb_append(sb, alt);
                            free(alt);
                        }
                    }
                    *pp = p + 1;
                    return;
                }
            }
            char *name = painless_strndup(start, len);
            const char *val = getenv(name);
            if (val) {
                sb_append(sb, val);
            }
            free(name);
        }
        *pp = p + 1;
        return;
    }
    if (isalpha((unsigned char)*p) || *p == '_') {
        const char *start = p;
        while (isalnum((unsigned char)*p) || *p == '_') {
            p++;
        }
        char *name = painless_strndup(start, (size_t)(p - start));
        const char *val = getenv(name);
        if (val) {
            sb_append(sb, val);
        }
        free(name);
        *pp = p;
        return;
    }
    /* Lone '$' */
    sb_push(sb, '$');
    *pp = p;
}

static bool is_operator_start(const char *p) {
    return *p == '|' || *p == '&' || *p == ';' || *p == '<' || *p == '>';
}

typedef struct {
    char  *delim;
    size_t tok_idx; /* index of placeholder TOK_WORD in TokenList */
} PendingHeredoc;

static void consume_pending_heredocs(TokenList *tl, PendingHeredoc **pending,
                                     size_t *pending_count, const char **pp) {
    const char *p = *pp;
    for (size_t i = 0; i < *pending_count; i++) {
        StrBuf body;
        sb_init(&body);
        const char *delim = (*pending)[i].delim;
        size_t dlen = strlen(delim);

        while (*p) {
            const char *line_start = p;
            while (*p && *p != '\n') {
                p++;
            }
            size_t line_len = (size_t)(p - line_start);
            bool has_nl = (*p == '\n');
            if (has_nl) {
                p++;
            }

            /* Match delimiter line (ignore trailing '\r' if present) */
            size_t cmp_len = line_len;
            if (cmp_len > 0 && line_start[cmp_len - 1] == '\r') {
                cmp_len--;
            }
            if (cmp_len == dlen && strncmp(line_start, delim, dlen) == 0) {
                break;
            }

            sb_reserve(&body, line_len + (has_nl ? 1 : 0));
            memcpy(body.data + body.len, line_start, line_len);
            body.len += line_len;
            if (has_nl) {
                body.data[body.len++] = '\n';
            }
            body.data[body.len] = '\0';
        }

        free(tl->items[(*pending)[i].tok_idx].value);
        tl->items[(*pending)[i].tok_idx].value = body.data;
        free((*pending)[i].delim);
    }
    *pending_count = 0;
    *pp = p;
}

TokenList painless_lex(const char *line, int *err) {
    TokenList tl = {NULL, 0, 0};
    PendingHeredoc *pending = NULL;
    size_t pending_count = 0, pending_cap = 0;
    const char *p = line;

    if (err) {
        *err = 0;
    }

    while (*p) {
        /* Skip horizontal whitespace */
        while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\v' || *p == '\f')) {
            p++;
        }
        if (!*p) {
            break;
        }

        /* Newline separates commands in multi-line input */
        if (*p == '\n') {
            p++;
            if (pending_count > 0) {
                consume_pending_heredocs(&tl, &pending, &pending_count, &p);
            }
            tl_push(&tl, TOK_SEMI, NULL);
            continue;
        }

        /* Comment until end of line */
        if (*p == '#') {
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }

        /* Operators */
        if (*p == '|') {
            if (p[1] == '|') {
                tl_push(&tl, TOK_OR, NULL);
                p += 2;
            } else {
                tl_push(&tl, TOK_PIPE, NULL);
                p++;
            }
            continue;
        }
        if (*p == '&') {
            if (p[1] == '&') {
                tl_push(&tl, TOK_AND, NULL);
                p += 2;
            } else {
                tl_push(&tl, TOK_AMP, NULL);
                p++;
            }
            continue;
        }
        if (*p == ';') {
            tl_push(&tl, TOK_SEMI, NULL);
            p++;
            continue;
        }
        if (*p == '<') {
            if (p[1] == '<') {
                tl_push(&tl, TOK_HEREDOC, NULL);
                p += 2;
                while (*p == ' ' || *p == '\t') {
                    p++;
                }
                /* Read heredoc delimiter word (handles 'EOF', "EOF", EOF) */
                StrBuf db;
                sb_init(&db);
                while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' &&
                       !is_operator_start(p)) {
                    if (*p == '\'' || *p == '"') {
                        char q = *p++;
                        while (*p && *p != q) {
                            sb_push(&db, *p++);
                        }
                        if (*p == q) {
                            p++;
                        }
                    } else if (*p == '\\' && p[1]) {
                        p++;
                        sb_push(&db, *p++);
                    } else {
                        sb_push(&db, *p++);
                    }
                }
                if (db.len == 0) {
                    fprintf(stderr, "painless: syntax error: expected delimiter after '<<'\n");
                    free(db.data);
                    for (size_t i = 0; i < pending_count; i++) free(pending[i].delim);
                    free(pending);
                    painless_tokens_free(&tl);
                    if (err) *err = 1;
                    return tl;
                }
                size_t ph_idx = tl.count;
                tl_push(&tl, TOK_WORD, painless_strdup(""));
                if (pending_count == pending_cap) {
                    pending_cap = pending_cap ? pending_cap * 2 : 4;
                    pending = painless_xrealloc(pending, pending_cap * sizeof(PendingHeredoc));
                }
                pending[pending_count].delim = db.data;
                pending[pending_count].tok_idx = ph_idx;
                pending_count++;
            } else {
                tl_push(&tl, TOK_REDIR_IN, NULL);
                p++;
            }
            continue;
        }
        if (*p == '>') {
            if (p[1] == '>') {
                tl_push(&tl, TOK_REDIR_APP, NULL);
                p += 2;
            } else {
                tl_push(&tl, TOK_REDIR_OUT, NULL);
                p++;
            }
            continue;
        }
        if (*p == '2' && p[1] == '>') {
            if (p[2] == '>') {
                tl_push(&tl, TOK_REDIR_EAPP, NULL);
                p += 3;
            } else {
                tl_push(&tl, TOK_REDIR_ERR, NULL);
                p += 2;
            }
            continue;
        }

        /* Word token */
        StrBuf sb;
        sb_init(&sb);
        bool first_char = true;

        while (*p && !isspace((unsigned char)*p) && !is_operator_start(p)) {
            /* Leading tilde expansion: ~ or ~/... */
            if (first_char && *p == '~' && (p[1] == '\0' || p[1] == '/' || isspace((unsigned char)p[1]))) {
                const char *home = getenv("HOME");
                if (home) {
                    sb_append(&sb, home);
                } else {
                    sb_push(&sb, '~');
                }
                p++;
                first_char = false;
                continue;
            }
            first_char = false;

            if (*p == '\'') {
                p++;
                while (*p && *p != '\'') {
                    sb_push(&sb, *p++);
                }
                if (*p != '\'') {
                    fprintf(stderr, "painless: syntax error: unterminated single quote\n");
                    free(sb.data);
                    for (size_t i = 0; i < pending_count; i++) free(pending[i].delim);
                    free(pending);
                    painless_tokens_free(&tl);
                    if (err) {
                        *err = 1;
                    }
                    return tl;
                }
                p++;
            } else if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1] &&
                        (p[1] == '"' || p[1] == '\\' || p[1] == '$' || p[1] == '`')) {
                        p++;
                        sb_push(&sb, *p++);
                    } else if (*p == '$') {
                        p++;
                        expand_var(&sb, &p);
                    } else {
                        sb_push(&sb, *p++);
                    }
                }
                if (*p != '"') {
                    fprintf(stderr, "painless: syntax error: unterminated double quote\n");
                    free(sb.data);
                    for (size_t i = 0; i < pending_count; i++) free(pending[i].delim);
                    free(pending);
                    painless_tokens_free(&tl);
                    if (err) {
                        *err = 1;
                    }
                    return tl;
                }
                p++;
            } else if (*p == '\\') {
                if (p[1]) {
                    p++;
                    sb_push(&sb, *p++);
                } else {
                    p++;
                }
            } else if (*p == '$') {
                p++;
                expand_var(&sb, &p);
            } else {
                sb_push(&sb, *p++);
            }
        }

        tl_push(&tl, TOK_WORD, sb.data);
    }

    for (size_t i = 0; i < pending_count; i++) {
        free(pending[i].delim);
    }
    free(pending);
    tl_push(&tl, TOK_EOF, NULL);
    return tl;
}

void painless_tokens_free(TokenList *tl) {
    if (!tl) {
        return;
    }
    for (size_t i = 0; i < tl->count; i++) {
        free(tl->items[i].value);
    }
    free(tl->items);
    tl->items = NULL;
    tl->count = 0;
    tl->capacity = 0;
}

char *painless_expand_word(const char *raw) {
    if (!raw) {
        return NULL;
    }
    int err = 0;
    TokenList tl = painless_lex(raw, &err);
    char *out = NULL;
    if (!err && tl.count > 0 && tl.items[0].type == TOK_WORD) {
        out = painless_strdup(tl.items[0].value);
    } else {
        out = painless_strdup(raw);
    }
    painless_tokens_free(&tl);
    return out;
}
