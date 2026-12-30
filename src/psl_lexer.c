#include "psl.h"
#include "painless.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void ptl_push(PslTokList *tl, PslTokType type, char *text, long int_val, int line) {
    if (tl->count == tl->cap) {
        tl->cap = tl->cap ? tl->cap * 2 : 32;
        tl->items = painless_xrealloc(tl->items, tl->cap * sizeof(PslToken));
    }
    tl->items[tl->count].type = type;
    tl->items[tl->count].text = text;
    tl->items[tl->count].int_val = int_val;
    tl->items[tl->count].line = line;
    tl->count++;
}

static bool is_utf8_lquote(const unsigned char *p) {
    return p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0x9C;
}

static bool is_utf8_rquote(const unsigned char *p) {
    return p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0x9D;
}

static bool is_utf8_ls(const unsigned char *p) {
    /* U+2028 line separator */
    return p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0xA8;
}

static PslTokType keyword_type(const char *s) {
    if (strcmp(s, "const") == 0)    return PSL_TOK_CONST;
    if (strcmp(s, "var") == 0)      return PSL_TOK_VAR;
    if (strcmp(s, "function") == 0) return PSL_TOK_FUNCTION;
    if (strcmp(s, "disable") == 0)  return PSL_TOK_DISABLE;
    if (strcmp(s, "if") == 0)       return PSL_TOK_IF;
    if (strcmp(s, "else") == 0)     return PSL_TOK_ELSE;
    if (strcmp(s, "for") == 0)      return PSL_TOK_FOR;
    if (strcmp(s, "return") == 0)   return PSL_TOK_RETURN;
    if (strcmp(s, "break") == 0)    return PSL_TOK_BREAK;
    if (strcmp(s, "continue") == 0) return PSL_TOK_CONTINUE;
    if (strcmp(s, "env_var") == 0)  return PSL_TOK_ENV_VAR;
    if (strcmp(s, "true") == 0)     return PSL_TOK_TRUE;
    if (strcmp(s, "false") == 0)    return PSL_TOK_FALSE;
    return PSL_TOK_IDENT;
}

PslTokList psl_lex(const char *src, int *err) {
    PslTokList tl = {NULL, 0, 0};
    const unsigned char *p = (const unsigned char *)src;
    int line = 1;

    if (err) {
        *err = 0;
    }

    while (*p) {
        /* Handle UTF-8 line separator */
        if (is_utf8_ls(p)) {
            ptl_push(&tl, PSL_TOK_NEWLINE, NULL, 0, line++);
            p += 3;
            continue;
        }
        /* Skip horizontal whitespace */
        if (*p == ' ' || *p == '\t' || *p == '\r') {
            p++;
            continue;
        }
        if (*p == '\n') {
            ptl_push(&tl, PSL_TOK_NEWLINE, NULL, 0, line++);
            p++;
            continue;
        }
        /* Comments: // ... or # ... */
        if ((p[0] == '/' && p[1] == '/') || p[0] == '#') {
            while (*p && *p != '\n' && !is_utf8_ls(p)) {
                p++;
            }
            continue;
        }
        /* Block comment */
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) {
                if (*p == '\n') line++;
                p++;
            }
            if (*p) p += 2;
            continue;
        }

        /* String literal: "..." or curly quotes “...” */
        if (*p == '"' || is_utf8_lquote(p)) {
            int start_line = line;
            bool smart = (*p != '"');
            p += smart ? 3 : 1;

            size_t cap = 64, len = 0;
            char *buf = painless_xmalloc(cap);
            bool closed = false;

            while (*p) {
                if (*p == '"' || is_utf8_rquote(p) || is_utf8_lquote(p)) {
                    p += (*p == '"') ? 1 : 3;
                    closed = true;
                    break;
                }
                char out_ch;
                if (*p == '\\' && p[1]) {
                    p++;
                    switch (*p) {
                        case 'n':  out_ch = '\n'; break;
                        case 't':  out_ch = '\t'; break;
                        case 'r':  out_ch = '\r'; break;
                        case '\\': out_ch = '\\'; break;
                        case '"':  out_ch = '"';  break;
                        case '0':  out_ch = '\0'; break;
                        default:   out_ch = (char)*p; break;
                    }
                    p++;
                } else {
                    if (*p == '\n') line++;
                    out_ch = (char)*p++;
                }
                if (len + 2 > cap) {
                    cap *= 2;
                    buf = painless_xrealloc(buf, cap);
                }
                buf[len++] = out_ch;
            }
            if (!closed) {
                fprintf(stderr, "psl: line %d: unterminated string literal\n", start_line);
                free(buf);
                psl_tokens_free(&tl);
                if (err) *err = 1;
                return tl;
            }
            buf[len] = '\0';
            ptl_push(&tl, PSL_TOK_STRING, buf, 0, start_line);
            continue;
        }

        /* Integer literal */
        if (isdigit(*p)) {
            const char *start = (const char *)p;
            long val = 0;
            while (isdigit(*p)) {
                val = val * 10 + (*p - '0');
                p++;
            }
            char *txt = painless_strndup(start, (size_t)((const char *)p - start));
            ptl_push(&tl, PSL_TOK_INT, txt, val, line);
            continue;
        }

        /* Identifier or keyword */
        if (isalpha(*p) || *p == '_') {
            const char *start = (const char *)p;
            while (isalnum(*p) || *p == '_') {
                p++;
            }
            char *txt = painless_strndup(start, (size_t)((const char *)p - start));
            PslTokType kt = keyword_type(txt);
            if (kt == PSL_TOK_IDENT) {
                ptl_push(&tl, kt, txt, 0, line);
            } else {
                free(txt);
                ptl_push(&tl, kt, NULL, 0, line);
            }
            continue;
        }

        /* Multi-char operators */
        if (p[0] == '.' && p[1] == '.' && p[2] == '.') {
            ptl_push(&tl, PSL_TOK_DOTDOTDOT, NULL, 0, line); p += 3; continue;
        }
        if (p[0] == '=' && p[1] == '=') {
            ptl_push(&tl, PSL_TOK_EQEQ, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '!' && p[1] == '=') {
            ptl_push(&tl, PSL_TOK_NEQ, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '<' && p[1] == '=') {
            ptl_push(&tl, PSL_TOK_LE, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '>' && p[1] == '=') {
            ptl_push(&tl, PSL_TOK_GE, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '&' && p[1] == '&') {
            ptl_push(&tl, PSL_TOK_AND, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '|' && p[1] == '|') {
            ptl_push(&tl, PSL_TOK_OR, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '+' && p[1] == '+') {
            ptl_push(&tl, PSL_TOK_PLUSPLUS, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '-' && p[1] == '-') {
            ptl_push(&tl, PSL_TOK_MINUSMINUS, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '+' && p[1] == '=') {
            ptl_push(&tl, PSL_TOK_PLUSEQ, NULL, 0, line); p += 2; continue;
        }
        if (p[0] == '-' && p[1] == '=') {
            ptl_push(&tl, PSL_TOK_MINUSEQ, NULL, 0, line); p += 2; continue;
        }

        /* Single-char tokens */
        PslTokType single = PSL_TOK_EOF;
        switch (*p) {
            case '@': single = PSL_TOK_AT;       break;
            case '.': single = PSL_TOK_DOT;      break;
            case ',': single = PSL_TOK_COMMA;    break;
            case ';': single = PSL_TOK_SEMI;     break;
            case '(': single = PSL_TOK_LPAREN;   break;
            case ')': single = PSL_TOK_RPAREN;   break;
            case '{': single = PSL_TOK_LBRACE;   break;
            case '}': single = PSL_TOK_RBRACE;   break;
            case '[': single = PSL_TOK_LBRACKET; break;
            case ']': single = PSL_TOK_RBRACKET; break;
            case '?': single = PSL_TOK_QUESTION; break;
            case '=': single = PSL_TOK_EQ;       break;
            case '<': single = PSL_TOK_LT;       break;
            case '>': single = PSL_TOK_GT;       break;
            case '!': single = PSL_TOK_BANG;     break;
            case '+': single = PSL_TOK_PLUS;     break;
            case '-': single = PSL_TOK_MINUS;    break;
            case '*': single = PSL_TOK_STAR;     break;
            case '/': single = PSL_TOK_SLASH;    break;
            case '%': single = PSL_TOK_PERCENT;  break;
            case '&': single = PSL_TOK_AMP;      break;
            default:
                fprintf(stderr, "psl: line %d: unexpected character '%c'\n", line, *p);
                psl_tokens_free(&tl);
                if (err) *err = 1;
                return tl;
        }
        ptl_push(&tl, single, NULL, 0, line);
        p++;
    }

    ptl_push(&tl, PSL_TOK_EOF, NULL, 0, line);
    return tl;
}

void psl_tokens_free(PslTokList *tl) {
    if (!tl) return;
    for (size_t i = 0; i < tl->count; i++) {
        free(tl->items[i].text);
    }
    free(tl->items);
    tl->items = NULL;
    tl->count = 0;
    tl->cap = 0;
}
