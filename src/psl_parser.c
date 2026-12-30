#include "psl.h"
#include "painless.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const PslTokList *tl;
    size_t            pos;
    int               err;
} Parser;

static const PslToken *peek(Parser *p) {
    if (p->pos >= p->tl->count) {
        return &p->tl->items[p->tl->count - 1];
    }
    return &p->tl->items[p->pos];
}

static const PslToken *peek_at(Parser *p, size_t offset) {
    size_t idx = p->pos + offset;
    if (idx >= p->tl->count) {
        return &p->tl->items[p->tl->count - 1];
    }
    return &p->tl->items[idx];
}

static const PslToken *advance(Parser *p) {
    const PslToken *t = peek(p);
    if (t->type != PSL_TOK_EOF) {
        p->pos++;
    }
    return t;
}

static void skip_newlines(Parser *p) {
    while (peek(p)->type == PSL_TOK_NEWLINE || peek(p)->type == PSL_TOK_SEMI) {
        p->pos++;
    }
}

static void skip_nl_only(Parser *p) {
    while (peek(p)->type == PSL_TOK_NEWLINE) {
        p->pos++;
    }
}

static bool match(Parser *p, PslTokType t) {
    if (peek(p)->type == t) {
        p->pos++;
        return true;
    }
    return false;
}

static void parse_error(Parser *p, const char *msg) {
    if (!p->err) {
        fprintf(stderr, "psl: line %d: parse error: %s\n", peek(p)->line, msg);
        p->err = 1;
    }
}

static bool expect(Parser *p, PslTokType t, const char *msg) {
    if (peek(p)->type == t) {
        p->pos++;
        return true;
    }
    parse_error(p, msg);
    return false;
}

static PslExpr *new_expr(PslExprKind kind, int line) {
    PslExpr *e = painless_xmalloc(sizeof(PslExpr));
    memset(e, 0, sizeof(*e));
    e->kind = kind;
    e->line = line;
    return e;
}

static PslStmt *new_stmt(PslStmtKind kind, int line) {
    PslStmt *s = painless_xmalloc(sizeof(PslStmt));
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->line = line;
    return s;
}

static void block_push(PslBlock *b, PslStmt *s) {
    if (b->count == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 8;
        b->stmts = painless_xrealloc(b->stmts, b->cap * sizeof(PslStmt *));
    }
    b->stmts[b->count++] = s;
}

/* Forward declarations */
static PslExpr *parse_expr(Parser *p);
static PslStmt *parse_stmt(Parser *p);
static PslBlock parse_block(Parser *p);

static void parse_arg_list(Parser *p, PslExpr ***out_args, size_t *out_count, PslTokType close_tok) {
    PslExpr **args = NULL;
    size_t count = 0, cap = 0;

    skip_nl_only(p);
    if (peek(p)->type != close_tok) {
        for (;;) {
            skip_nl_only(p);
            PslExpr *arg = parse_expr(p);
            if (!arg) {
                break;
            }
            if (count == cap) {
                cap = cap ? cap * 2 : 4;
                args = painless_xrealloc(args, cap * sizeof(PslExpr *));
            }
            args[count++] = arg;
            skip_nl_only(p);
            if (!match(p, PSL_TOK_COMMA)) {
                break;
            }
        }
    }
    skip_nl_only(p);
    expect(p, close_tok, close_tok == PSL_TOK_RBRACE ? "expected '}'" : "expected ')'");
    *out_args = args;
    *out_count = count;
}

static PslExpr *parse_primary(Parser *p) {
    const PslToken *t = peek(p);

    if (t->type == PSL_TOK_INT) {
        advance(p);
        PslExpr *e = new_expr(EXPR_INT, t->line);
        e->u.int_val = t->int_val;
        return e;
    }
    if (t->type == PSL_TOK_TRUE || t->type == PSL_TOK_FALSE) {
        advance(p);
        PslExpr *e = new_expr(EXPR_BOOL, t->line);
        e->u.bool_val = (t->type == PSL_TOK_TRUE);
        return e;
    }
    if (t->type == PSL_TOK_STRING) {
        advance(p);
        PslExpr *e = new_expr(EXPR_STRING, t->line);
        e->u.str_val = painless_strdup(t->text ? t->text : "");
        return e;
    }
    if (t->type == PSL_TOK_DOT && peek_at(p, 1)->type == PSL_TOK_LBRACE) {
        int line = t->line;
        p->pos += 2; /* consume '.' '{' */
        PslExpr *e = new_expr(EXPR_TUPLE, line);
        parse_arg_list(p, &e->u.tuple.items, &e->u.tuple.count, PSL_TOK_RBRACE);
        return e;
    }
    if (t->type == PSL_TOK_IDENT) {
        advance(p);
        if (peek(p)->type == PSL_TOK_LPAREN) {
            advance(p);
            PslExpr *e = new_expr(EXPR_CALL, t->line);
            e->u.call.name = painless_strdup(t->text);
            parse_arg_list(p, &e->u.call.args, &e->u.call.arg_count, PSL_TOK_RPAREN);
            return e;
        }
        PslExpr *e = new_expr(EXPR_IDENT, t->line);
        e->u.str_val = painless_strdup(t->text);
        return e;
    }
    if (t->type == PSL_TOK_LPAREN) {
        advance(p);
        PslExpr *e = parse_expr(p);
        expect(p, PSL_TOK_RPAREN, "expected ')'");
        return e;
    }

    parse_error(p, "expected expression");
    return NULL;
}

static PslExpr *parse_postfix(Parser *p) {
    PslExpr *e = parse_primary(p);
    while (e) {
        if (peek(p)->type == PSL_TOK_DOT && peek_at(p, 1)->type == PSL_TOK_LBRACE) {
            int line = peek(p)->line;
            p->pos += 2; /* consume '.' '{' */
            PslExpr *fmt = new_expr(EXPR_FORMAT, line);
            fmt->u.format.fmt = e;
            fmt->u.format.is_printf = false;
            parse_arg_list(p, &fmt->u.format.args, &fmt->u.format.arg_count, PSL_TOK_RBRACE);
            e = fmt;
        } else if (peek(p)->type == PSL_TOK_AMP && peek_at(p, 1)->type == PSL_TOK_LPAREN) {
            int line = peek(p)->line;
            p->pos += 2; /* consume '&' '(' */
            PslExpr *fmt = new_expr(EXPR_FORMAT, line);
            fmt->u.format.fmt = e;
            fmt->u.format.is_printf = true;
            parse_arg_list(p, &fmt->u.format.args, &fmt->u.format.arg_count, PSL_TOK_RPAREN);
            e = fmt;
        } else {
            break;
        }
    }
    return e;
}

static PslExpr *parse_unary(Parser *p) {
    if (peek(p)->type == PSL_TOK_BANG || peek(p)->type == PSL_TOK_MINUS) {
        const PslToken *op = advance(p);
        PslExpr *e = new_expr(EXPR_UNARY, op->line);
        e->u.unary.op = op->type;
        e->u.unary.operand = parse_unary(p);
        return e;
    }
    return parse_postfix(p);
}

static PslExpr *parse_mul(Parser *p) {
    PslExpr *left = parse_unary(p);
    while (peek(p)->type == PSL_TOK_STAR || peek(p)->type == PSL_TOK_SLASH ||
           peek(p)->type == PSL_TOK_PERCENT) {
        const PslToken *op = advance(p);
        PslExpr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->type;
        b->u.binary.left = left;
        b->u.binary.right = parse_unary(p);
        left = b;
    }
    return left;
}

static PslExpr *parse_add(Parser *p) {
    PslExpr *left = parse_mul(p);
    while (peek(p)->type == PSL_TOK_PLUS || peek(p)->type == PSL_TOK_MINUS) {
        const PslToken *op = advance(p);
        PslExpr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->type;
        b->u.binary.left = left;
        b->u.binary.right = parse_mul(p);
        left = b;
    }
    return left;
}

static PslExpr *parse_cmp(Parser *p) {
    PslExpr *left = parse_add(p);
    while (peek(p)->type == PSL_TOK_LT || peek(p)->type == PSL_TOK_LE ||
           peek(p)->type == PSL_TOK_GT || peek(p)->type == PSL_TOK_GE) {
        const PslToken *op = advance(p);
        PslExpr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->type;
        b->u.binary.left = left;
        b->u.binary.right = parse_add(p);
        left = b;
    }
    return left;
}

static PslExpr *parse_eq(Parser *p) {
    PslExpr *left = parse_cmp(p);
    while (peek(p)->type == PSL_TOK_EQEQ || peek(p)->type == PSL_TOK_NEQ) {
        const PslToken *op = advance(p);
        PslExpr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->type;
        b->u.binary.left = left;
        b->u.binary.right = parse_cmp(p);
        left = b;
    }
    return left;
}

static PslExpr *parse_and(Parser *p) {
    PslExpr *left = parse_eq(p);
    while (peek(p)->type == PSL_TOK_AND) {
        const PslToken *op = advance(p);
        PslExpr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->type;
        b->u.binary.left = left;
        b->u.binary.right = parse_eq(p);
        left = b;
    }
    return left;
}

static PslExpr *parse_expr(Parser *p) {
    PslExpr *left = parse_and(p);
    while (peek(p)->type == PSL_TOK_OR) {
        const PslToken *op = advance(p);
        PslExpr *b = new_expr(EXPR_BINARY, op->line);
        b->u.binary.op = op->type;
        b->u.binary.left = left;
        b->u.binary.right = parse_and(p);
        left = b;
    }
    return left;
}

static char *parse_optional_type(Parser *p) {
    if (peek(p)->type != PSL_TOK_IDENT) {
        return NULL;
    }
    const PslToken *base = advance(p);
    char buf[128];
    if (peek(p)->type == PSL_TOK_LBRACKET) {
        advance(p);
        if (peek(p)->type == PSL_TOK_INT) {
            const PslToken *sz = advance(p);
            expect(p, PSL_TOK_RBRACKET, "expected ']'");
            snprintf(buf, sizeof(buf), "%s[%ld]", base->text, sz->int_val);
        } else {
            expect(p, PSL_TOK_RBRACKET, "expected ']'");
            snprintf(buf, sizeof(buf), "%s[]", base->text);
        }
        return painless_strdup(buf);
    }
    return painless_strdup(base->text);
}

static PslStmt *parse_var_decl(Parser *p, bool is_const) {
    int line = peek(p)->line;
    expect(p, PSL_TOK_VAR, "expected 'var'");
    if (peek(p)->type != PSL_TOK_IDENT) {
        parse_error(p, "expected variable name");
        return NULL;
    }
    const PslToken *name = advance(p);
    char *type_name = parse_optional_type(p);
    expect(p, PSL_TOK_EQ, "expected '=' in variable declaration");
    PslExpr *init = parse_expr(p);

    PslStmt *s = new_stmt(STMT_VAR, line);
    s->u.var.is_const = is_const;
    s->u.var.name = painless_strdup(name->text);
    s->u.var.type_name = type_name;
    s->u.var.init = init;
    return s;
}

static PslStmt *parse_simple_assign_or_incdec(Parser *p) {
    const PslToken *name = peek(p);
    if (name->type != PSL_TOK_IDENT) {
        return NULL;
    }
    PslTokType next = peek_at(p, 1)->type;
    if (next == PSL_TOK_EQ || next == PSL_TOK_PLUSEQ || next == PSL_TOK_MINUSEQ) {
        advance(p);
        advance(p);
        PslStmt *s = new_stmt(STMT_ASSIGN, name->line);
        s->u.assign.name = painless_strdup(name->text);
        s->u.assign.op = next;
        s->u.assign.value = parse_expr(p);
        return s;
    }
    if (next == PSL_TOK_PLUSPLUS || next == PSL_TOK_MINUSMINUS) {
        advance(p);
        advance(p);
        PslStmt *s = new_stmt(STMT_INCDEC, name->line);
        s->u.incdec.name = painless_strdup(name->text);
        s->u.incdec.op = next;
        return s;
    }
    return NULL;
}

static PslStmt *parse_func_decl(Parser *p, char **attrs, size_t attr_count, bool disabled) {
    int line = peek(p)->line;
    expect(p, PSL_TOK_FUNCTION, "expected 'function'");
    if (peek(p)->type != PSL_TOK_IDENT) {
        parse_error(p, "expected function name");
        for (size_t i = 0; i < attr_count; i++) free(attrs[i]);
        free(attrs);
        return NULL;
    }
    const PslToken *name = advance(p);
    expect(p, PSL_TOK_LPAREN, "expected '(' after function name");

    char **params = NULL;
    size_t param_count = 0, param_cap = 0;
    bool has_variadic = false;
    if (peek(p)->type != PSL_TOK_RPAREN) {
        for (;;) {
            if (peek(p)->type != PSL_TOK_IDENT) {
                parse_error(p, "expected parameter name");
                break;
            }
            const PslToken *pt = advance(p);
            if (param_count == param_cap) {
                param_cap = param_cap ? param_cap * 2 : 4;
                params = painless_xrealloc(params, param_cap * sizeof(char *));
            }
            params[param_count++] = painless_strdup(pt->text);
            if (match(p, PSL_TOK_LBRACKET)) {
                expect(p, PSL_TOK_QUESTION, "expected '?' in variadic parameter '[?]'");
                expect(p, PSL_TOK_RBRACKET, "expected ']' after '?' in variadic parameter");
                has_variadic = true;
                if (peek(p)->type == PSL_TOK_COMMA) {
                    parse_error(p, "variadic parameter '[?]' must be the last parameter");
                    break;
                }
                break;
            }
            if (!match(p, PSL_TOK_COMMA)) {
                break;
            }
        }
    }
    expect(p, PSL_TOK_RPAREN, "expected ')' after parameter list");
    skip_nl_only(p);
    PslBlock body = parse_block(p);

    PslStmt *s = new_stmt(STMT_FUNC, line);
    s->u.func.attrs = attrs;
    s->u.func.attr_count = attr_count;
    s->u.func.disabled = disabled;
    s->u.func.name = painless_strdup(name->text);
    s->u.func.params = params;
    s->u.func.param_count = param_count;
    s->u.func.has_variadic = has_variadic;
    s->u.func.body = body;
    return s;
}

static PslBlock parse_block(Parser *p) {
    PslBlock blk = {NULL, 0, 0};
    if (!expect(p, PSL_TOK_LBRACE, "expected '{'")) {
        return blk;
    }
    skip_newlines(p);
    while (!p->err && peek(p)->type != PSL_TOK_RBRACE && peek(p)->type != PSL_TOK_EOF) {
        PslStmt *s = parse_stmt(p);
        if (s) {
            block_push(&blk, s);
        }
        skip_newlines(p);
    }
    expect(p, PSL_TOK_RBRACE, "expected '}'");
    return blk;
}

static PslStmt *parse_if(Parser *p) {
    int line = peek(p)->line;
    expect(p, PSL_TOK_IF, "expected 'if'");
    expect(p, PSL_TOK_LPAREN, "expected '(' after 'if'");
    PslExpr *cond = parse_expr(p);
    expect(p, PSL_TOK_RPAREN, "expected ')' after if condition");
    skip_nl_only(p);
    PslBlock then_body = parse_block(p);

    PslStmt *s = new_stmt(STMT_IF, line);
    s->u.if_stmt.cond = cond;
    s->u.if_stmt.then_body = then_body;
    s->u.if_stmt.has_else = false;

    skip_nl_only(p);
    if (match(p, PSL_TOK_ELSE)) {
        s->u.if_stmt.has_else = true;
        skip_nl_only(p);
        if (peek(p)->type == PSL_TOK_IF) {
            PslStmt *elif = parse_if(p);
            if (elif) {
                block_push(&s->u.if_stmt.else_body, elif);
            }
        } else {
            s->u.if_stmt.else_body = parse_block(p);
        }
    }
    return s;
}

static PslStmt *parse_for(Parser *p) {
    int line = peek(p)->line;
    expect(p, PSL_TOK_FOR, "expected 'for'");
    skip_nl_only(p);

    /* Infinite loop: for { ... } */
    if (peek(p)->type == PSL_TOK_LBRACE) {
        PslStmt *s = new_stmt(STMT_FOR_INF, line);
        s->u.for_inf.body = parse_block(p);
        return s;
    }

    expect(p, PSL_TOK_LPAREN, "expected '(' or '{' after 'for'");
    skip_nl_only(p);

    /* Check for C-style loop starting with var/const */
    if (peek(p)->type == PSL_TOK_VAR || peek(p)->type == PSL_TOK_CONST) {
        bool is_const = match(p, PSL_TOK_CONST);
        PslStmt *init = parse_var_decl(p, is_const);
        if (!match(p, PSL_TOK_COMMA)) {
            expect(p, PSL_TOK_SEMI, "expected ',' or ';' in for header");
        }
        skip_nl_only(p);
        PslExpr *cond = parse_expr(p);
        if (!match(p, PSL_TOK_COMMA)) {
            expect(p, PSL_TOK_SEMI, "expected ',' or ';' in for header");
        }
        skip_nl_only(p);
        PslStmt *step = parse_simple_assign_or_incdec(p);
        if (!step) {
            PslExpr *se = parse_expr(p);
            step = new_stmt(STMT_EXPR, line);
            step->u.expr.expr = se;
        }
        skip_nl_only(p);
        expect(p, PSL_TOK_RPAREN, "expected ')' after for header");
        skip_nl_only(p);
        PslStmt *s = new_stmt(STMT_FOR_C, line);
        s->u.for_c.init = init;
        s->u.for_c.cond = cond;
        s->u.for_c.step = step;
        s->u.for_c.body = parse_block(p);
        return s;
    }

    /* Otherwise parse first expression: could be range (1...10) or C-style init */
    PslExpr *first = parse_expr(p);
    if (match(p, PSL_TOK_DOTDOTDOT)) {
        PslExpr *end = parse_expr(p);
        skip_nl_only(p);
        expect(p, PSL_TOK_RPAREN, "expected ')' after range");
        skip_nl_only(p);
        PslStmt *s = new_stmt(STMT_FOR_RANGE, line);
        s->u.for_range.start = first;
        s->u.for_range.end = end;
        s->u.for_range.body = parse_block(p);
        return s;
    }

    /* C-style with expression init */
    if (!match(p, PSL_TOK_COMMA)) {
        expect(p, PSL_TOK_SEMI, "expected '...' or ',' or ';' in for header");
    }
    PslStmt *init = new_stmt(STMT_EXPR, line);
    init->u.expr.expr = first;
    skip_nl_only(p);
    PslExpr *cond = parse_expr(p);
    if (!match(p, PSL_TOK_COMMA)) {
        expect(p, PSL_TOK_SEMI, "expected ',' or ';' in for header");
    }
    skip_nl_only(p);
    PslStmt *step = parse_simple_assign_or_incdec(p);
    if (!step) {
        PslExpr *se = parse_expr(p);
        step = new_stmt(STMT_EXPR, line);
        step->u.expr.expr = se;
    }
    skip_nl_only(p);
    expect(p, PSL_TOK_RPAREN, "expected ')' after for header");
    skip_nl_only(p);
    PslStmt *s = new_stmt(STMT_FOR_C, line);
    s->u.for_c.init = init;
    s->u.for_c.cond = cond;
    s->u.for_c.step = step;
    s->u.for_c.body = parse_block(p);
    return s;
}

static PslStmt *parse_stmt(Parser *p) {
    skip_newlines(p);
    const PslToken *t = peek(p);

    if (t->type == PSL_TOK_AT || t->type == PSL_TOK_DISABLE) {
        char **attrs = NULL;
        size_t attr_count = 0, attr_cap = 0;
        bool disabled = false;
        while (peek(p)->type == PSL_TOK_AT || peek(p)->type == PSL_TOK_DISABLE) {
            if (match(p, PSL_TOK_DISABLE)) {
                disabled = true;
                skip_newlines(p);
                continue;
            }
            if (match(p, PSL_TOK_AT)) {
                if (peek(p)->type != PSL_TOK_IDENT) {
                    parse_error(p, "expected attribute name after '@'");
                    break;
                }
                const PslToken *at = advance(p);
                if (attr_count == attr_cap) {
                    attr_cap = attr_cap ? attr_cap * 2 : 4;
                    attrs = painless_xrealloc(attrs, attr_cap * sizeof(char *));
                }
                attrs[attr_count++] = painless_strdup(at->text);
                skip_newlines(p);
            }
        }
        return parse_func_decl(p, attrs, attr_count, disabled);
    }

    if (t->type == PSL_TOK_CONST) {
        advance(p);
        return parse_var_decl(p, true);
    }
    if (t->type == PSL_TOK_VAR) {
        return parse_var_decl(p, false);
    }
    if (t->type == PSL_TOK_ENV_VAR) {
        int line = t->line;
        advance(p);
        if (peek(p)->type != PSL_TOK_IDENT) {
            parse_error(p, "expected environment variable name");
            return NULL;
        }
        const PslToken *name = advance(p);
        expect(p, PSL_TOK_EQ, "expected '=' in env_var declaration");
        PslExpr *val = parse_expr(p);
        PslStmt *s = new_stmt(STMT_ENV_VAR, line);
        s->u.env_var.name = painless_strdup(name->text);
        s->u.env_var.value = val;
        return s;
    }
    if (t->type == PSL_TOK_FUNCTION) {
        return parse_func_decl(p, NULL, 0, false);
    }
    if (t->type == PSL_TOK_IF) {
        return parse_if(p);
    }
    if (t->type == PSL_TOK_FOR) {
        return parse_for(p);
    }
    if (t->type == PSL_TOK_RETURN) {
        int line = t->line;
        advance(p);
        PslStmt *s = new_stmt(STMT_RETURN, line);
        if (peek(p)->type != PSL_TOK_NEWLINE && peek(p)->type != PSL_TOK_SEMI &&
            peek(p)->type != PSL_TOK_RBRACE && peek(p)->type != PSL_TOK_EOF) {
            s->u.ret.value = parse_expr(p);
        }
        return s;
    }
    if (t->type == PSL_TOK_BREAK) {
        advance(p);
        return new_stmt(STMT_BREAK, t->line);
    }
    if (t->type == PSL_TOK_CONTINUE) {
        advance(p);
        return new_stmt(STMT_CONTINUE, t->line);
    }
    if (t->type == PSL_TOK_LBRACE) {
        PslStmt *s = new_stmt(STMT_BLOCK, t->line);
        s->u.block = parse_block(p);
        return s;
    }

    PslStmt *assign = parse_simple_assign_or_incdec(p);
    if (assign) {
        return assign;
    }

    PslExpr *e = parse_expr(p);
    if (!e) {
        return NULL;
    }
    PslStmt *s = new_stmt(STMT_EXPR, e->line);
    s->u.expr.expr = e;
    return s;
}

PslBlock psl_parse(const PslTokList *tl, int *err) {
    Parser p = {tl, 0, 0};
    PslBlock root = {NULL, 0, 0};

    skip_newlines(&p);
    while (!p.err && peek(&p)->type != PSL_TOK_EOF) {
        PslStmt *s = parse_stmt(&p);
        if (s) {
            block_push(&root, s);
        }
        skip_newlines(&p);
    }
    if (err) {
        *err = p.err;
    }
    return root;
}

void psl_expr_free(PslExpr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_STRING:
        case EXPR_IDENT:
            free(e->u.str_val);
            break;
        case EXPR_CALL:
            free(e->u.call.name);
            for (size_t i = 0; i < e->u.call.arg_count; i++) {
                psl_expr_free(e->u.call.args[i]);
            }
            free(e->u.call.args);
            break;
        case EXPR_TUPLE:
            for (size_t i = 0; i < e->u.tuple.count; i++) {
                psl_expr_free(e->u.tuple.items[i]);
            }
            free(e->u.tuple.items);
            break;
        case EXPR_FORMAT:
            psl_expr_free(e->u.format.fmt);
            for (size_t i = 0; i < e->u.format.arg_count; i++) {
                psl_expr_free(e->u.format.args[i]);
            }
            free(e->u.format.args);
            break;
        case EXPR_UNARY:
            psl_expr_free(e->u.unary.operand);
            break;
        case EXPR_BINARY:
            psl_expr_free(e->u.binary.left);
            psl_expr_free(e->u.binary.right);
            break;
        case EXPR_INT:
        case EXPR_BOOL:
            break;
    }
    free(e);
}

void psl_stmt_free(PslStmt *s) {
    if (!s) return;
    switch (s->kind) {
        case STMT_VAR:
            free(s->u.var.name);
            free(s->u.var.type_name);
            psl_expr_free(s->u.var.init);
            break;
        case STMT_ENV_VAR:
            free(s->u.env_var.name);
            psl_expr_free(s->u.env_var.value);
            break;
        case STMT_ASSIGN:
            free(s->u.assign.name);
            psl_expr_free(s->u.assign.value);
            break;
        case STMT_INCDEC:
            free(s->u.incdec.name);
            break;
        case STMT_EXPR:
            psl_expr_free(s->u.expr.expr);
            break;
        case STMT_IF:
            psl_expr_free(s->u.if_stmt.cond);
            psl_block_free(&s->u.if_stmt.then_body);
            psl_block_free(&s->u.if_stmt.else_body);
            break;
        case STMT_FOR_C:
            psl_stmt_free(s->u.for_c.init);
            psl_expr_free(s->u.for_c.cond);
            psl_stmt_free(s->u.for_c.step);
            psl_block_free(&s->u.for_c.body);
            break;
        case STMT_FOR_RANGE:
            psl_expr_free(s->u.for_range.start);
            psl_expr_free(s->u.for_range.end);
            psl_block_free(&s->u.for_range.body);
            break;
        case STMT_FOR_INF:
            psl_block_free(&s->u.for_inf.body);
            break;
        case STMT_FUNC:
            for (size_t i = 0; i < s->u.func.attr_count; i++) free(s->u.func.attrs[i]);
            free(s->u.func.attrs);
            free(s->u.func.name);
            for (size_t i = 0; i < s->u.func.param_count; i++) free(s->u.func.params[i]);
            free(s->u.func.params);
            psl_block_free(&s->u.func.body);
            break;
        case STMT_RETURN:
            psl_expr_free(s->u.ret.value);
            break;
        case STMT_BLOCK:
            psl_block_free(&s->u.block);
            break;
        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
    }
    free(s);
}

void psl_block_free(PslBlock *blk) {
    if (!blk) return;
    for (size_t i = 0; i < blk->count; i++) {
        psl_stmt_free(blk->stmts[i]);
    }
    free(blk->stmts);
    blk->stmts = NULL;
    blk->count = 0;
    blk->cap = 0;
}
