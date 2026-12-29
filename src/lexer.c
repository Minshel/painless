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

TokenList painless_lex(const char *line, int *err) {
    TokenList tl = {NULL, 0, 0};
    const char *p = line;

    if (err) {
        *err = 0;
    }

    while (*p) {
        /* Skip whitespace */
        while (*p && isspace((unsigned char)*p)) {
            p++;
        }
        if (!*p) {
            break;
        }

        /* Comment until end of line */
        if (*p == '#') {
            break;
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
            tl_push(&tl, TOK_REDIR_IN, NULL);
            p++;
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
