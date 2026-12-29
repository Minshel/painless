#include "psl.h"
#include "painless.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void emit_indent(int depth) {
    for (int i = 0; i < depth; i++) {
        fputs("    ", stdout);
    }
}

static void emit_escaped_sh_str(const char *s) {
    putchar('"');
    for (const char *p = s; p && *p; p++) {
        switch (*p) {
            case '\\': fputs("\\\\", stdout); break;
            case '"':  fputs("\\\"", stdout); break;
            case '$':  fputs("\\$", stdout);  break;
            case '`':  fputs("\\`", stdout);  break;
            case '\n': fputs("\\n", stdout);  break;
            case '\t': fputs("\\t", stdout);  break;
            case '\r': fputs("\\r", stdout);  break;
            default:   putchar(*p);           break;
        }
    }
    putchar('"');
}

static void emit_expr_sh(const PslExpr *e);

static void emit_format_sh(const char *fmt, PslExpr *const *args, size_t arg_count) {
    putchar('"');
    for (const char *p = fmt; p && *p; p++) {
        if (*p == '{') {
            const char *close = strchr(p + 1, '}');
            if (close && close > p + 1) {
                char key[128];
                size_t klen = (size_t)(close - (p + 1));
                if (klen < sizeof(key)) {
                    memcpy(key, p + 1, klen);
                    key[klen] = '\0';
                    bool all_digits = true;
                    for (size_t i = 0; i < klen; i++) {
                        if (!isdigit((unsigned char)key[i])) {
                            all_digits = false;
                            break;
                        }
                    }
                    if (all_digits) {
                        size_t idx = (size_t)strtoul(key, NULL, 10);
                        if (idx >= 1 && idx <= arg_count) {
                            putchar('"');
                            emit_expr_sh(args[idx - 1]);
                            putchar('"');
                            p = close;
                            continue;
                        }
                    } else {
                        printf("${%s}", key);
                        p = close;
                        continue;
                    }
                }
            }
        }
        switch (*p) {
            case '\\': fputs("\\\\", stdout); break;
            case '"':  fputs("\\\"", stdout); break;
            case '$':  fputs("\\$", stdout);  break;
            case '`':  fputs("\\`", stdout);  break;
            case '\n': fputs("\\n", stdout);  break;
            case '\t': fputs("\\t", stdout);  break;
            default:   putchar(*p);           break;
        }
    }
    putchar('"');
}

static bool is_str_expr(const PslExpr *e) {
    if (!e) return false;
    if (e->kind == EXPR_STRING || e->kind == EXPR_FORMAT) return true;
    if (e->kind == EXPR_BINARY && e->u.binary.op == PSL_TOK_PLUS) {
        return is_str_expr(e->u.binary.left) || is_str_expr(e->u.binary.right);
    }
    return false;
}

static void emit_expr_sh(const PslExpr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_INT:
            printf("%ld", e->u.int_val);
            break;
        case EXPR_BOOL:
            printf("%s", e->u.bool_val ? "1" : "0");
            break;
        case EXPR_STRING:
            emit_escaped_sh_str(e->u.str_val);
            break;
        case EXPR_IDENT:
            printf("$%s", e->u.str_val);
            break;
        case EXPR_FORMAT:
            if (e->u.format.is_printf) {
                fputs("$(printf ", stdout);
                emit_expr_sh(e->u.format.fmt);
                for (size_t i = 0; i < e->u.format.arg_count; i++) {
                    putchar(' ');
                    emit_expr_sh(e->u.format.args[i]);
                }
                putchar(')');
            } else if (e->u.format.fmt->kind == EXPR_STRING) {
                emit_format_sh(e->u.format.fmt->u.str_val,
                               e->u.format.args, e->u.format.arg_count);
            } else {
                emit_expr_sh(e->u.format.fmt);
            }
            break;
        case EXPR_CALL:
            if (strcmp(e->u.call.name, "env") == 0 && e->u.call.arg_count >= 1 &&
                e->u.call.args[0]->kind == EXPR_STRING) {
                printf("${%s}", e->u.call.args[0]->u.str_val);
            } else if (strcmp(e->u.call.name, "get") == 0 && e->u.call.arg_count >= 1 &&
                       e->u.call.args[0]->kind == EXPR_STRING) {
                printf("$(%s)", e->u.call.args[0]->u.str_val);
            } else {
                printf("$(%s", e->u.call.name);
                for (size_t i = 0; i < e->u.call.arg_count; i++) {
                    putchar(' ');
                    emit_expr_sh(e->u.call.args[i]);
                }
                putchar(')');
            }
            break;
        case EXPR_UNARY:
            if (e->u.unary.op == PSL_TOK_MINUS) {
                fputs("$((- ", stdout);
                emit_expr_sh(e->u.unary.operand);
                fputs("))", stdout);
            } else if (e->u.unary.op == PSL_TOK_BANG) {
                fputs("! ", stdout);
                emit_expr_sh(e->u.unary.operand);
            }
            break;
        case EXPR_BINARY:
            if (e->u.binary.op == PSL_TOK_PLUS && is_str_expr(e)) {
                emit_expr_sh(e->u.binary.left);
                emit_expr_sh(e->u.binary.right);
                break;
            }
            fputs("$(( ", stdout);
            emit_expr_sh(e->u.binary.left);
            switch (e->u.binary.op) {
                case PSL_TOK_PLUS:    fputs(" + ", stdout); break;
                case PSL_TOK_MINUS:   fputs(" - ", stdout); break;
                case PSL_TOK_STAR:    fputs(" * ", stdout); break;
                case PSL_TOK_SLASH:   fputs(" / ", stdout); break;
                case PSL_TOK_PERCENT: fputs(" % ", stdout); break;
                case PSL_TOK_EQEQ:    fputs(" == ", stdout); break;
                case PSL_TOK_NEQ:     fputs(" != ", stdout); break;
                case PSL_TOK_LT:      fputs(" < ", stdout); break;
                case PSL_TOK_LE:      fputs(" <= ", stdout); break;
                case PSL_TOK_GT:      fputs(" > ", stdout); break;
                case PSL_TOK_GE:      fputs(" >= ", stdout); break;
                default:              fputs(" ", stdout); break;
            }
            emit_expr_sh(e->u.binary.right);
            fputs(" ))", stdout);
            break;
        case EXPR_TUPLE:
            break;
    }
}

static void emit_cond_sh(const PslExpr *c) {
    if (!c) {
        fputs("[ 1 = 1 ]", stdout);
        return;
    }
    if (c->kind == EXPR_BINARY &&
        (c->u.binary.op == PSL_TOK_EQEQ || c->u.binary.op == PSL_TOK_NEQ ||
         c->u.binary.op == PSL_TOK_LT   || c->u.binary.op == PSL_TOK_LE  ||
         c->u.binary.op == PSL_TOK_GT   || c->u.binary.op == PSL_TOK_GE)) {
        bool str_cmp = (c->u.binary.left->kind == EXPR_STRING ||
                        c->u.binary.right->kind == EXPR_STRING);
        fputs("[ ", stdout);
        emit_expr_sh(c->u.binary.left);
        switch (c->u.binary.op) {
            case PSL_TOK_EQEQ: fputs(str_cmp ? " = " : " -eq ", stdout); break;
            case PSL_TOK_NEQ:  fputs(str_cmp ? " != " : " -ne ", stdout); break;
            case PSL_TOK_LT:   fputs(" -lt ", stdout); break;
            case PSL_TOK_LE:   fputs(" -le ", stdout); break;
            case PSL_TOK_GT:   fputs(" -gt ", stdout); break;
            case PSL_TOK_GE:   fputs(" -ge ", stdout); break;
            default: break;
        }
        emit_expr_sh(c->u.binary.right);
        fputs(" ]", stdout);
        return;
    }
    if (c->kind == EXPR_BINARY && c->u.binary.op == PSL_TOK_AND) {
        emit_cond_sh(c->u.binary.left);
        fputs(" && ", stdout);
        emit_cond_sh(c->u.binary.right);
        return;
    }
    if (c->kind == EXPR_BINARY && c->u.binary.op == PSL_TOK_OR) {
        emit_cond_sh(c->u.binary.left);
        fputs(" || ", stdout);
        emit_cond_sh(c->u.binary.right);
        return;
    }
    fputs("[ ", stdout);
    emit_expr_sh(c);
    fputs(" != 0 ]", stdout);
}

static void emit_block_sh(const PslBlock *blk, int depth);

static void emit_stmt_sh(const PslStmt *s, int depth) {
    if (!s) return;
    switch (s->kind) {
        case STMT_VAR:
            emit_indent(depth);
            printf("%s=", s->u.var.name);
            emit_expr_sh(s->u.var.init);
            putchar('\n');
            if (s->u.var.is_const) {
                emit_indent(depth);
                printf("readonly %s\n", s->u.var.name);
            }
            break;
        case STMT_ENV_VAR:
            emit_indent(depth);
            printf("export %s=", s->u.env_var.name);
            emit_expr_sh(s->u.env_var.value);
            putchar('\n');
            break;
        case STMT_ASSIGN:
            emit_indent(depth);
            if (s->u.assign.op == PSL_TOK_EQ) {
                printf("%s=", s->u.assign.name);
                emit_expr_sh(s->u.assign.value);
            } else if (s->u.assign.op == PSL_TOK_PLUSEQ) {
                printf("%s=$(( %s + ", s->u.assign.name, s->u.assign.name);
                emit_expr_sh(s->u.assign.value);
                fputs(" ))", stdout);
            } else {
                printf("%s=$(( %s - ", s->u.assign.name, s->u.assign.name);
                emit_expr_sh(s->u.assign.value);
                fputs(" ))", stdout);
            }
            putchar('\n');
            break;
        case STMT_INCDEC:
            emit_indent(depth);
            printf("%s=$(( %s %c 1 ))\n",
                   s->u.incdec.name,
                   s->u.incdec.name,
                   s->u.incdec.op == PSL_TOK_PLUSPLUS ? '+' : '-');
            break;
        case STMT_EXPR: {
            const PslExpr *e = s->u.expr.expr;
            emit_indent(depth);
            if (e->kind == EXPR_CALL && strcmp(e->u.call.name, "printstr") == 0) {
                fputs("printf ", stdout);
                if (e->u.call.arg_count >= 1) {
                    const PslExpr *fmt = e->u.call.args[0];
                    if (fmt->kind == EXPR_STRING && e->u.call.arg_count >= 2 &&
                        e->u.call.args[1]->kind == EXPR_TUPLE) {
                        emit_format_sh(fmt->u.str_val,
                                       e->u.call.args[1]->u.tuple.items,
                                       e->u.call.args[1]->u.tuple.count);
                    } else {
                        emit_expr_sh(fmt);
                    }
                }
                putchar('\n');
            } else if (e->kind == EXPR_CALL && strcmp(e->u.call.name, "exec") == 0) {
                if (e->u.call.arg_count >= 1 && e->u.call.args[0]->kind == EXPR_STRING) {
                    puts(e->u.call.args[0]->u.str_val);
                } else {
                    fputs("eval ", stdout);
                    if (e->u.call.arg_count >= 1) emit_expr_sh(e->u.call.args[0]);
                    putchar('\n');
                }
            } else if (e->kind == EXPR_CALL) {
                printf("%s", e->u.call.name);
                for (size_t i = 0; i < e->u.call.arg_count; i++) {
                    putchar(' ');
                    emit_expr_sh(e->u.call.args[i]);
                }
                putchar('\n');
            } else {
                emit_expr_sh(e);
                putchar('\n');
            }
            break;
        }
        case STMT_IF:
            emit_indent(depth);
            fputs("if ", stdout);
            emit_cond_sh(s->u.if_stmt.cond);
            puts("; then");
            emit_block_sh(&s->u.if_stmt.then_body, depth + 1);
            if (s->u.if_stmt.has_else) {
                emit_indent(depth);
                puts("else");
                emit_block_sh(&s->u.if_stmt.else_body, depth + 1);
            }
            emit_indent(depth);
            puts("fi");
            break;
        case STMT_FOR_C:
            if (s->u.for_c.init) {
                emit_stmt_sh(s->u.for_c.init, depth);
            }
            emit_indent(depth);
            fputs("while ", stdout);
            emit_cond_sh(s->u.for_c.cond);
            puts("; do");
            emit_block_sh(&s->u.for_c.body, depth + 1);
            if (s->u.for_c.step) {
                emit_stmt_sh(s->u.for_c.step, depth + 1);
            }
            emit_indent(depth);
            puts("done");
            break;
        case STMT_FOR_RANGE:
            emit_indent(depth);
            fputs("for _psl_i in $(seq ", stdout);
            emit_expr_sh(s->u.for_range.start);
            putchar(' ');
            emit_expr_sh(s->u.for_range.end);
            puts("); do");
            emit_block_sh(&s->u.for_range.body, depth + 1);
            emit_indent(depth);
            puts("done");
            break;
        case STMT_FOR_INF:
            emit_indent(depth);
            puts("while :; do");
            emit_block_sh(&s->u.for_inf.body, depth + 1);
            emit_indent(depth);
            puts("done");
            break;
        case STMT_FUNC: {
            if (s->u.func.disabled) {
                emit_indent(depth);
                printf("# disabled function %s()\n", s->u.func.name);
                break;
            }
            bool is_alias = false;
            for (size_t i = 0; i < s->u.func.attr_count; i++) {
                if (strcmp(s->u.func.attrs[i], "alias") == 0) is_alias = true;
            }
            emit_indent(depth);
            printf("%s() {\n", s->u.func.name);
            if (s->u.func.body.count == 0) {
                emit_indent(depth + 1);
                puts(":");
            } else {
                emit_block_sh(&s->u.func.body, depth + 1);
            }
            emit_indent(depth);
            puts("}");
            if (is_alias) {
                emit_indent(depth);
                printf("alias %s='%s'\n", s->u.func.name, s->u.func.name);
            }
            break;
        }
        case STMT_RETURN:
            emit_indent(depth);
            if (s->u.ret.value) {
                fputs("return ", stdout);
                emit_expr_sh(s->u.ret.value);
                putchar('\n');
            } else {
                puts("return");
            }
            break;
        case STMT_BREAK:
            emit_indent(depth);
            puts("break");
            break;
        case STMT_CONTINUE:
            emit_indent(depth);
            puts("continue");
            break;
        case STMT_BLOCK:
            emit_block_sh(&s->u.block, depth);
            break;
    }
}

static void emit_block_sh(const PslBlock *blk, int depth) {
    if (blk->count == 0) {
        emit_indent(depth);
        puts(":");
        return;
    }
    for (size_t i = 0; i < blk->count; i++) {
        emit_stmt_sh(blk->stmts[i], depth);
    }
}

int psl_transpile_to_sh_file(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "psl: %s: %s\n", path, strerror(errno));
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    rewind(fp);
    char *src = painless_xmalloc((size_t)(sz > 0 ? sz : 0) + 1);
    size_t n = (sz > 0) ? fread(src, 1, (size_t)sz, fp) : 0;
    src[n] = '\0';
    fclose(fp);

    int lex_err = 0;
    PslTokList tl = psl_lex(src, &lex_err);
    free(src);
    if (lex_err) {
        psl_tokens_free(&tl);
        return 1;
    }
    int parse_err = 0;
    PslBlock root = psl_parse(&tl, &parse_err);
    psl_tokens_free(&tl);
    if (parse_err) {
        psl_block_free(&root);
        return 1;
    }

    puts("#!/bin/sh");
    printf("# Generated from %s by psl -sh\n\n", path);
    for (size_t i = 0; i < root.count; i++) {
        emit_stmt_sh(root.stmts[i], 0);
        if (i + 1 < root.count) putchar('\n');
    }

    psl_block_free(&root);
    return 0;
}
