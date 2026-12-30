#include "psl.h"
#include "painless.h"
#include "colorfuncs.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char  *name;
    bool   is_const;
    PslVal val;
} PslVar;

typedef struct {
    PslStmt *decl;
    bool     is_alias;
    bool     is_prefix;
} PslFunc;

typedef enum {
    FLOW_NONE = 0,
    FLOW_BREAK,
    FLOW_CONTINUE,
    FLOW_RETURN
} FlowKind;

typedef struct {
    PslVar  *vars;
    size_t   var_count;
    size_t   var_cap;
    PslFunc *funcs;
    size_t   func_count;
    size_t   func_cap;
    PslBlock *modules;
    size_t    mod_count;
    size_t    mod_cap;
    FlowKind  flow;
    PslVal    ret_val;
    int       err;
} PslEnv;

static PslEnv g_psl = {0};

static PslVal val_none(void) {
    PslVal v = {VAL_NONE, 0, false, NULL};
    return v;
}

static PslVal val_int(long n) {
    PslVal v = {VAL_INT, n, false, NULL};
    return v;
}

static PslVal val_bool(bool b) {
    PslVal v = {VAL_BOOL, 0, b, NULL};
    return v;
}

static PslVal val_str(const char *s) {
    PslVal v = {VAL_STR, 0, false, painless_strdup(s ? s : "")};
    return v;
}

static PslVal val_copy(const PslVal *v) {
    if (v->kind == VAL_STR) {
        return val_str(v->str_val);
    }
    return *v;
}

static void val_free(PslVal *v) {
    if (v->kind == VAL_STR) {
        free(v->str_val);
        v->str_val = NULL;
    }
    v->kind = VAL_NONE;
}

static char *val_to_cstr(const PslVal *v) {
    char buf[64];
    switch (v->kind) {
        case VAL_STR:  return painless_strdup(v->str_val ? v->str_val : "");
        case VAL_INT:  snprintf(buf, sizeof(buf), "%ld", v->int_val); return painless_strdup(buf);
        case VAL_BOOL: return painless_strdup(v->bool_val ? "true" : "false");
        case VAL_NONE: return painless_strdup("");
    }
    return painless_strdup("");
}

static bool val_truthy(const PslVal *v) {
    switch (v->kind) {
        case VAL_BOOL: return v->bool_val;
        case VAL_INT:  return v->int_val != 0;
        case VAL_STR:  return v->str_val && v->str_val[0] != '\0';
        case VAL_NONE: return false;
    }
    return false;
}

static bool val_equal(const PslVal *a, const PslVal *b) {
    if (a->kind == b->kind) {
        switch (a->kind) {
            case VAL_INT:  return a->int_val == b->int_val;
            case VAL_BOOL: return a->bool_val == b->bool_val;
            case VAL_STR:  return strcmp(a->str_val, b->str_val) == 0;
            case VAL_NONE: return true;
        }
    }
    char *sa = val_to_cstr(a);
    char *sb = val_to_cstr(b);
    bool eq = (strcmp(sa, sb) == 0);
    free(sa);
    free(sb);
    return eq;
}

static PslVar *find_var(const char *name) {
    for (size_t i = g_psl.var_count; i > 0; i--) {
        if (strcmp(g_psl.vars[i - 1].name, name) == 0) {
            return &g_psl.vars[i - 1];
        }
    }
    return NULL;
}

static void define_var(const char *name, bool is_const, PslVal val) {
    for (size_t i = 0; i < g_psl.var_count; i++) {
        if (strcmp(g_psl.vars[i].name, name) == 0) {
            if (g_psl.vars[i].is_const) {
                fprintf(stderr, "psl: cannot reassign const var '%s'\n", name);
                val_free(&val);
                g_psl.err = 1;
                return;
            }
            val_free(&g_psl.vars[i].val);
            g_psl.vars[i].val = val;
            g_psl.vars[i].is_const = is_const;
            return;
        }
    }
    if (g_psl.var_count == g_psl.var_cap) {
        g_psl.var_cap = g_psl.var_cap ? g_psl.var_cap * 2 : 16;
        g_psl.vars = painless_xrealloc(g_psl.vars, g_psl.var_cap * sizeof(PslVar));
    }
    g_psl.vars[g_psl.var_count].name = painless_strdup(name);
    g_psl.vars[g_psl.var_count].is_const = is_const;
    g_psl.vars[g_psl.var_count].val = val;
    g_psl.var_count++;
}

static PslFunc *find_func(const char *name) {
    for (size_t i = 0; i < g_psl.func_count; i++) {
        if (strcmp(g_psl.funcs[i].decl->u.func.name, name) == 0) {
            return &g_psl.funcs[i];
        }
    }
    return NULL;
}

static void register_func(PslStmt *decl) {
    if (decl->u.func.disabled) {
        return;
    }
    bool is_alias = false;
    bool is_prefix = false;
    for (size_t i = 0; i < decl->u.func.attr_count; i++) {
        if (strcmp(decl->u.func.attrs[i], "alias") == 0) {
            is_alias = true;
        } else if (strcmp(decl->u.func.attrs[i], "prefix") == 0) {
            is_prefix = true;
        }
    }
    const char *name = decl->u.func.name;
    for (size_t i = 0; i < g_psl.func_count; i++) {
        if (strcmp(g_psl.funcs[i].decl->u.func.name, name) == 0) {
            g_psl.funcs[i].decl = decl;
            g_psl.funcs[i].is_alias = is_alias;
            g_psl.funcs[i].is_prefix = is_prefix;
            return;
        }
    }
    if (g_psl.func_count == g_psl.func_cap) {
        g_psl.func_cap = g_psl.func_cap ? g_psl.func_cap * 2 : 16;
        g_psl.funcs = painless_xrealloc(g_psl.funcs, g_psl.func_cap * sizeof(PslFunc));
    }
    g_psl.funcs[g_psl.func_count].decl = decl;
    g_psl.funcs[g_psl.func_count].is_alias = is_alias;
    g_psl.funcs[g_psl.func_count].is_prefix = is_prefix;
    g_psl.func_count++;
}

static char *format_string(const char *fmt, const PslVal *args, size_t arg_count) {
    size_t cap = strlen(fmt) + 64;
    size_t len = 0;
    char *out = painless_xmalloc(cap);
    out[0] = '\0';

    const char *p = fmt;
    while (*p) {
        if (*p == '{') {
            const char *close = strchr(p + 1, '}');
            if (close && close > p + 1) {
                char key[128];
                size_t klen = (size_t)(close - (p + 1));
                if (klen < sizeof(key)) {
                    memcpy(key, p + 1, klen);
                    key[klen] = '\0';

                    char *sub = NULL;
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
                            sub = val_to_cstr(&args[idx - 1]);
                        }
                    } else {
                        PslVar *v = find_var(key);
                        if (v) {
                            sub = val_to_cstr(&v->val);
                        } else {
                            const char *ev = getenv(key);
                            if (ev) sub = painless_strdup(ev);
                        }
                    }

                    if (sub) {
                        size_t slen = strlen(sub);
                        while (len + slen + 1 > cap) cap *= 2;
                        out = painless_xrealloc(out, cap);
                        memcpy(out + len, sub, slen);
                        len += slen;
                        out[len] = '\0';
                        free(sub);
                        p = close + 1;
                        continue;
                    }
                }
            }
        }
        if (len + 2 > cap) {
            cap *= 2;
            out = painless_xrealloc(out, cap);
        }
        out[len++] = *p++;
        out[len] = '\0';
    }
    return out;
}

static char *format_printf(const char *fmt, const PslVal *args, size_t arg_count) {
    size_t cap = strlen(fmt) + 64;
    size_t len = 0;
    char *out = painless_xmalloc(cap);
    out[0] = '\0';

    size_t arg_idx = 0;
    const char *p = fmt;
    while (*p) {
        if (*p == '%' && p[1]) {
            p++;
            if (*p == '%') {
                if (len + 2 > cap) { cap *= 2; out = painless_xrealloc(out, cap); }
                out[len++] = '%';
                out[len] = '\0';
                p++;
                continue;
            }
            if (*p == 'd' || *p == 's') {
                char *sub = NULL;
                if (arg_idx < arg_count) {
                    if (*p == 'd') {
                        char num[64];
                        long n = (args[arg_idx].kind == VAL_INT) ? args[arg_idx].int_val : 0;
                        snprintf(num, sizeof(num), "%ld", n);
                        sub = painless_strdup(num);
                    } else {
                        sub = val_to_cstr(&args[arg_idx]);
                    }
                    arg_idx++;
                } else {
                    sub = painless_strdup("");
                }
                size_t slen = strlen(sub);
                while (len + slen + 1 > cap) cap *= 2;
                out = painless_xrealloc(out, cap);
                memcpy(out + len, sub, slen);
                len += slen;
                out[len] = '\0';
                free(sub);
                p++;
                continue;
            }
            /* Unknown specifier: keep literally */
            if (len + 3 > cap) { cap *= 2; out = painless_xrealloc(out, cap); }
            out[len++] = '%';
            out[len++] = *p++;
            out[len] = '\0';
            continue;
        }
        if (len + 2 > cap) {
            cap *= 2;
            out = painless_xrealloc(out, cap);
        }
        out[len++] = *p++;
        out[len] = '\0';
    }
    return out;
}

static PslVal eval_expr(const PslExpr *e);
static void   exec_block(const PslBlock *blk);

static char *join_variadic_args(const PslVal *args, size_t start, size_t arg_count) {
    size_t cap = 64;
    size_t len = 0;
    char *out = painless_xmalloc(cap);
    out[0] = '\0';

    for (size_t i = start; i < arg_count; i++) {
        char *s = val_to_cstr(&args[i]);
        size_t slen = strlen(s);
        size_t need = len + (i > start ? 1 : 0) + slen + 1;
        if (need > cap) {
            while (cap < need) cap *= 2;
            out = painless_xrealloc(out, cap);
        }
        if (i > start) {
            out[len++] = ' ';
        }
        memcpy(out + len, s, slen);
        len += slen;
        out[len] = '\0';
        free(s);
    }
    return out;
}

static bool needs_shell_quote(const char *s) {
    if (!s || !*s) {
        return true;
    }
    for (const char *p = s; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
            *p == '\'' || *p == '"' || *p == '\\' || *p == '$' ||
            *p == '`' || *p == ';' || *p == '&' || *p == '|' ||
            *p == '<' || *p == '>' || *p == '(' || *p == ')') {
            return true;
        }
    }
    return false;
}

static char *shell_quote_arg(const char *s) {
    if (!needs_shell_quote(s)) {
        return painless_strdup(s);
    }
    size_t cap = strlen(s) * 4 + 3;
    char *out = painless_xmalloc(cap);
    size_t len = 0;
    out[len++] = '\'';
    for (const char *p = s; *p; p++) {
        if (*p == '\'') {
            memcpy(out + len, "'\\''", 4);
            len += 4;
        } else {
            out[len++] = *p;
        }
    }
    out[len++] = '\'';
    out[len] = '\0';
    return out;
}

static PslVal call_user_func(PslFunc *fn, const PslVal *args, size_t arg_count) {
    size_t saved_vars = g_psl.var_count;
    FlowKind saved_flow = g_psl.flow;
    PslVal saved_ret = g_psl.ret_val;
    g_psl.flow = FLOW_NONE;
    g_psl.ret_val = val_none();

    /* Push parameters as local variables */
    size_t pcount = fn->decl->u.func.param_count;
    bool has_var = fn->decl->u.func.has_variadic;
    for (size_t i = 0; i < pcount; i++) {
        PslVal pv;
        if (has_var && i + 1 == pcount) {
            char *joined = join_variadic_args(args, i, arg_count);
            pv = val_str(joined);
            free(joined);
        } else {
            pv = (i < arg_count) ? val_copy(&args[i]) : val_none();
        }
        if (g_psl.var_count == g_psl.var_cap) {
            g_psl.var_cap = g_psl.var_cap ? g_psl.var_cap * 2 : 16;
            g_psl.vars = painless_xrealloc(g_psl.vars, g_psl.var_cap * sizeof(PslVar));
        }
        g_psl.vars[g_psl.var_count].name = painless_strdup(fn->decl->u.func.params[i]);
        g_psl.vars[g_psl.var_count].is_const = false;
        g_psl.vars[g_psl.var_count].val = pv;
        g_psl.var_count++;
    }

    exec_block(&fn->decl->u.func.body);

    PslVal result = (g_psl.flow == FLOW_RETURN) ? g_psl.ret_val : val_none();

    /* Pop parameter locals */
    while (g_psl.var_count > saved_vars) {
        g_psl.var_count--;
        free(g_psl.vars[g_psl.var_count].name);
        val_free(&g_psl.vars[g_psl.var_count].val);
    }

    g_psl.flow = saved_flow;
    g_psl.ret_val = saved_ret;
    return result;
}

static PslVal eval_call(const PslExpr *e) {
    const char *name = e->u.call.name;

    /* printstr(fmt [, .{arg1, arg2, ...} | arg1, ...]) */
    if (strcmp(name, "printstr") == 0) {
        if (e->u.call.arg_count == 0) {
            return val_none();
        }
        PslVal fv = eval_expr(e->u.call.args[0]);
        char *fmt = val_to_cstr(&fv);
        val_free(&fv);

        PslVal *fargs = NULL;
        size_t fcount = 0;

        if (e->u.call.arg_count >= 2 && e->u.call.args[1]->kind == EXPR_TUPLE) {
            const PslExpr *tup = e->u.call.args[1];
            fcount = tup->u.tuple.count;
            if (fcount > 0) {
                fargs = painless_xmalloc(fcount * sizeof(PslVal));
                for (size_t i = 0; i < fcount; i++) {
                    fargs[i] = eval_expr(tup->u.tuple.items[i]);
                }
            }
        } else if (e->u.call.arg_count > 1) {
            fcount = e->u.call.arg_count - 1;
            fargs = painless_xmalloc(fcount * sizeof(PslVal));
            for (size_t i = 0; i < fcount; i++) {
                fargs[i] = eval_expr(e->u.call.args[i + 1]);
            }
        }

        char *rendered = format_string(fmt, fargs, fcount);
        fputs(rendered, stdout);
        fflush(stdout);
        free(rendered);
        free(fmt);
        for (size_t i = 0; i < fcount; i++) {
            val_free(&fargs[i]);
        }
        free(fargs);
        return val_none();
    }

    /* get("cmd") - execute command and return stdout */
    if (strcmp(name, "get") == 0) {
        if (e->u.call.arg_count < 1) {
            fprintf(stderr, "psl: line %d: get() expects a command string\n", e->line);
            g_psl.err = 1;
            return val_str("");
        }
        PslVal cv = eval_expr(e->u.call.args[0]);
        char *cmd = val_to_cstr(&cv);
        val_free(&cv);

        FILE *fp = popen(cmd, "r");
        free(cmd);
        if (!fp) {
            return val_str("");
        }

        size_t cap = 128, len = 0;
        char *buf = painless_xmalloc(cap);
        buf[0] = '\0';
        char chunk[256];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
            while (len + n + 1 > cap) {
                cap *= 2;
                buf = painless_xrealloc(buf, cap);
            }
            memcpy(buf + len, chunk, n);
            len += n;
            buf[len] = '\0';
        }
        pclose(fp);

        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
            buf[--len] = '\0';
        }
        PslVal out = val_str(buf);
        free(buf);
        return out;
    }

    /* exec("cmd") */
    if (strcmp(name, "exec") == 0) {
        if (e->u.call.arg_count < 1) {
            fprintf(stderr, "psl: line %d: exec() expects a command string\n", e->line);
            g_psl.err = 1;
            return val_int(1);
        }
        PslVal cv = eval_expr(e->u.call.args[0]);
        char *cmd = val_to_cstr(&cv);
        val_free(&cv);
        int rc = painless_eval_line(cmd);
        free(cmd);
        return val_int(rc);
    }

    /* env("VAR") */
    if (strcmp(name, "env") == 0) {
        if (e->u.call.arg_count < 1) {
            return val_str("");
        }
        PslVal kv = eval_expr(e->u.call.args[0]);
        char *key = val_to_cstr(&kv);
        val_free(&kv);
        const char *val = getenv(key);
        free(key);
        return val_str(val ? val : "");
    }

    /* User-defined function */
    PslFunc *fn = find_func(name);
    if (fn) {
        size_t ac = e->u.call.arg_count;
        PslVal *args = NULL;
        if (ac > 0) {
            args = painless_xmalloc(ac * sizeof(PslVal));
            for (size_t i = 0; i < ac; i++) {
                args[i] = eval_expr(e->u.call.args[i]);
            }
        }
        PslVal res = call_user_func(fn, args, ac);
        for (size_t i = 0; i < ac; i++) {
            val_free(&args[i]);
        }
        free(args);
        return res;
    }

    fprintf(stderr, "psl: line %d: unknown function '%s'\n", e->line, name);
    g_psl.err = 1;
    return val_none();
}

static PslVal eval_expr(const PslExpr *e) {
    if (!e || g_psl.err) {
        return val_none();
    }
    switch (e->kind) {
        case EXPR_INT:    return val_int(e->u.int_val);
        case EXPR_BOOL:   return val_bool(e->u.bool_val);
        case EXPR_STRING: return val_str(e->u.str_val);
        case EXPR_IDENT: {
            PslVar *v = find_var(e->u.str_val);
            if (v) {
                return val_copy(&v->val);
            }
            const char *ev = getenv(e->u.str_val);
            if (ev) {
                return val_str(ev);
            }
            fprintf(stderr, "psl: line %d: undefined variable '%s'\n", e->line, e->u.str_val);
            g_psl.err = 1;
            return val_none();
        }
        case EXPR_CALL:
            return eval_call(e);
        case EXPR_FORMAT: {
            PslVal fv = eval_expr(e->u.format.fmt);
            char *fmt = val_to_cstr(&fv);
            val_free(&fv);
            size_t ac = e->u.format.arg_count;
            PslVal *args = NULL;
            if (ac > 0) {
                args = painless_xmalloc(ac * sizeof(PslVal));
                for (size_t i = 0; i < ac; i++) {
                    args[i] = eval_expr(e->u.format.args[i]);
                }
            }
            char *rendered = e->u.format.is_printf
                                 ? format_printf(fmt, args, ac)
                                 : format_string(fmt, args, ac);
            free(fmt);
            for (size_t i = 0; i < ac; i++) {
                val_free(&args[i]);
            }
            free(args);
            PslVal out = val_str(rendered);
            free(rendered);
            return out;
        }
        case EXPR_TUPLE:
            return val_none();
        case EXPR_UNARY: {
            PslVal v = eval_expr(e->u.unary.operand);
            if (e->u.unary.op == PSL_TOK_BANG) {
                bool b = !val_truthy(&v);
                val_free(&v);
                return val_bool(b);
            }
            if (e->u.unary.op == PSL_TOK_MINUS) {
                long n = (v.kind == VAL_INT) ? -v.int_val : 0;
                val_free(&v);
                return val_int(n);
            }
            val_free(&v);
            return val_none();
        }
        case EXPR_BINARY: {
            PslTokType op = e->u.binary.op;
            if (op == PSL_TOK_AND) {
                PslVal l = eval_expr(e->u.binary.left);
                if (!val_truthy(&l)) { val_free(&l); return val_bool(false); }
                val_free(&l);
                PslVal r = eval_expr(e->u.binary.right);
                bool res = val_truthy(&r);
                val_free(&r);
                return val_bool(res);
            }
            if (op == PSL_TOK_OR) {
                PslVal l = eval_expr(e->u.binary.left);
                if (val_truthy(&l)) { val_free(&l); return val_bool(true); }
                val_free(&l);
                PslVal r = eval_expr(e->u.binary.right);
                bool res = val_truthy(&r);
                val_free(&r);
                return val_bool(res);
            }
            PslVal l = eval_expr(e->u.binary.left);
            PslVal r = eval_expr(e->u.binary.right);
            PslVal out = val_none();

            if (op == PSL_TOK_EQEQ) {
                out = val_bool(val_equal(&l, &r));
            } else if (op == PSL_TOK_NEQ) {
                out = val_bool(!val_equal(&l, &r));
            } else if (op == PSL_TOK_PLUS && (l.kind == VAL_STR || r.kind == VAL_STR)) {
                char *sl = val_to_cstr(&l);
                char *sr = val_to_cstr(&r);
                size_t len = strlen(sl) + strlen(sr) + 1;
                char *cat = painless_xmalloc(len);
                snprintf(cat, len, "%s%s", sl, sr);
                free(sl);
                free(sr);
                out = val_str(cat);
                free(cat);
            } else {
                long a = (l.kind == VAL_INT) ? l.int_val : 0;
                long b = (r.kind == VAL_INT) ? r.int_val : 0;
                switch (op) {
                    case PSL_TOK_PLUS:    out = val_int(a + b); break;
                    case PSL_TOK_MINUS:   out = val_int(a - b); break;
                    case PSL_TOK_STAR:    out = val_int(a * b); break;
                    case PSL_TOK_SLASH:   out = val_int(b != 0 ? a / b : 0); break;
                    case PSL_TOK_PERCENT: out = val_int(b != 0 ? a % b : 0); break;
                    case PSL_TOK_LT:      out = val_bool(a < b); break;
                    case PSL_TOK_LE:      out = val_bool(a <= b); break;
                    case PSL_TOK_GT:      out = val_bool(a > b); break;
                    case PSL_TOK_GE:      out = val_bool(a >= b); break;
                    default: break;
                }
            }
            val_free(&l);
            val_free(&r);
            return out;
        }
    }
    return val_none();
}

static void exec_stmt(PslStmt *s) {
    if (!s || g_psl.err || g_psl.flow != FLOW_NONE) {
        return;
    }
    switch (s->kind) {
        case STMT_VAR: {
            PslVal v = eval_expr(s->u.var.init);
            define_var(s->u.var.name, s->u.var.is_const, v);
            break;
        }
        case STMT_ENV_VAR: {
            PslVal v = eval_expr(s->u.env_var.value);
            char *str = val_to_cstr(&v);
            val_free(&v);
            setenv(s->u.env_var.name, str, 1);
            free(str);
            break;
        }
        case STMT_ASSIGN: {
            PslVar *var = find_var(s->u.assign.name);
            if (!var) {
                fprintf(stderr, "psl: line %d: undefined variable '%s'\n", s->line, s->u.assign.name);
                g_psl.err = 1;
                break;
            }
            if (var->is_const) {
                fprintf(stderr, "psl: line %d: cannot assign to const var '%s'\n", s->line, s->u.assign.name);
                g_psl.err = 1;
                break;
            }
            PslVal rhs = eval_expr(s->u.assign.value);
            if (s->u.assign.op == PSL_TOK_EQ) {
                val_free(&var->val);
                var->val = rhs;
            } else if (s->u.assign.op == PSL_TOK_PLUSEQ) {
                if (var->val.kind == VAL_INT && rhs.kind == VAL_INT) {
                    var->val.int_val += rhs.int_val;
                }
                val_free(&rhs);
            } else if (s->u.assign.op == PSL_TOK_MINUSEQ) {
                if (var->val.kind == VAL_INT && rhs.kind == VAL_INT) {
                    var->val.int_val -= rhs.int_val;
                }
                val_free(&rhs);
            }
            break;
        }
        case STMT_INCDEC: {
            PslVar *var = find_var(s->u.incdec.name);
            if (!var) {
                fprintf(stderr, "psl: line %d: undefined variable '%s'\n", s->line, s->u.incdec.name);
                g_psl.err = 1;
                break;
            }
            if (var->is_const) {
                fprintf(stderr, "psl: line %d: cannot modify const var '%s'\n", s->line, s->u.incdec.name);
                g_psl.err = 1;
                break;
            }
            if (var->val.kind == VAL_INT) {
                var->val.int_val += (s->u.incdec.op == PSL_TOK_PLUSPLUS) ? 1 : -1;
            }
            break;
        }
        case STMT_EXPR: {
            PslVal v = eval_expr(s->u.expr.expr);
            val_free(&v);
            break;
        }
        case STMT_IF: {
            PslVal c = eval_expr(s->u.if_stmt.cond);
            bool ok = val_truthy(&c);
            val_free(&c);
            if (ok) {
                exec_block(&s->u.if_stmt.then_body);
            } else if (s->u.if_stmt.has_else) {
                exec_block(&s->u.if_stmt.else_body);
            }
            break;
        }
        case STMT_FOR_C: {
            if (s->u.for_c.init) {
                exec_stmt(s->u.for_c.init);
            }
            while (!g_psl.err) {
                if (s->u.for_c.cond) {
                    PslVal c = eval_expr(s->u.for_c.cond);
                    bool ok = val_truthy(&c);
                    val_free(&c);
                    if (!ok) break;
                }
                exec_block(&s->u.for_c.body);
                if (g_psl.flow == FLOW_BREAK) {
                    g_psl.flow = FLOW_NONE;
                    break;
                }
                if (g_psl.flow == FLOW_CONTINUE) {
                    g_psl.flow = FLOW_NONE;
                }
                if (g_psl.flow == FLOW_RETURN) {
                    break;
                }
                if (s->u.for_c.step) {
                    exec_stmt(s->u.for_c.step);
                }
            }
            break;
        }
        case STMT_FOR_RANGE: {
            PslVal sv = eval_expr(s->u.for_range.start);
            PslVal ev = eval_expr(s->u.for_range.end);
            long start = (sv.kind == VAL_INT) ? sv.int_val : 0;
            long end = (ev.kind == VAL_INT) ? ev.int_val : 0;
            val_free(&sv);
            val_free(&ev);

            long step = (start <= end) ? 1 : -1;
            for (long i = start; !g_psl.err; i += step) {
                if (step > 0 && i > end) break;
                if (step < 0 && i < end) break;
                exec_block(&s->u.for_range.body);
                if (g_psl.flow == FLOW_BREAK) {
                    g_psl.flow = FLOW_NONE;
                    break;
                }
                if (g_psl.flow == FLOW_CONTINUE) {
                    g_psl.flow = FLOW_NONE;
                }
                if (g_psl.flow == FLOW_RETURN) {
                    break;
                }
            }
            break;
        }
        case STMT_FOR_INF: {
            while (!g_psl.err) {
                exec_block(&s->u.for_inf.body);
                if (g_psl.flow == FLOW_BREAK) {
                    g_psl.flow = FLOW_NONE;
                    break;
                }
                if (g_psl.flow == FLOW_CONTINUE) {
                    g_psl.flow = FLOW_NONE;
                }
                if (g_psl.flow == FLOW_RETURN) {
                    break;
                }
            }
            break;
        }
        case STMT_FUNC:
            register_func(s);
            break;
        case STMT_RETURN:
            val_free(&g_psl.ret_val);
            g_psl.ret_val = s->u.ret.value ? eval_expr(s->u.ret.value) : val_none();
            g_psl.flow = FLOW_RETURN;
            break;
        case STMT_BREAK:
            g_psl.flow = FLOW_BREAK;
            break;
        case STMT_CONTINUE:
            g_psl.flow = FLOW_CONTINUE;
            break;
        case STMT_BLOCK:
            exec_block(&s->u.block);
            break;
    }
}

static void exec_block(const PslBlock *blk) {
    for (size_t i = 0; i < blk->count; i++) {
        if (g_psl.err || g_psl.flow != FLOW_NONE) {
            break;
        }
        exec_stmt(blk->stmts[i]);
    }
}

void psl_reset_env(void) {
    for (size_t i = 0; i < g_psl.var_count; i++) {
        free(g_psl.vars[i].name);
        val_free(&g_psl.vars[i].val);
    }
    free(g_psl.vars);
    free(g_psl.funcs);
    for (size_t i = 0; i < g_psl.mod_count; i++) {
        psl_block_free(&g_psl.modules[i]);
    }
    free(g_psl.modules);
    val_free(&g_psl.ret_val);
    memset(&g_psl, 0, sizeof(g_psl));
}

int psl_eval_string(const char *src, const char *filename) {
    int lex_err = 0;
    PslTokList tl = psl_lex(src, &lex_err);
    if (lex_err) {
        if (filename) fprintf(stderr, "psl: in %s\n", filename);
        psl_tokens_free(&tl);
        return 1;
    }
    int parse_err = 0;
    PslBlock root = psl_parse(&tl, &parse_err);
    psl_tokens_free(&tl);
    if (parse_err) {
        if (filename) fprintf(stderr, "psl: in %s\n", filename);
        psl_block_free(&root);
        return 1;
    }

    /* Keep module AST alive so registered functions/aliases remain callable */
    if (g_psl.mod_count == g_psl.mod_cap) {
        g_psl.mod_cap = g_psl.mod_cap ? g_psl.mod_cap * 2 : 4;
        g_psl.modules = painless_xrealloc(g_psl.modules, g_psl.mod_cap * sizeof(PslBlock));
    }
    g_psl.modules[g_psl.mod_count++] = root;

    g_psl.err = 0;
    g_psl.flow = FLOW_NONE;
    exec_block(&g_psl.modules[g_psl.mod_count - 1]);
    return g_psl.err ? 1 : 0;
}

static char *read_entire_file(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "psl: %s: %s\n", path, strerror(errno));
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    char *buf = painless_xmalloc((size_t)sz + 1);
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    return buf;
}

int psl_eval_file(const char *path) {
    char *src = read_entire_file(path);
    if (!src) {
        return 1;
    }
    int rc = psl_eval_string(src, path);
    free(src);
    return rc;
}

bool psl_has_alias_func(const char *name) {
    if (!name) return false;
    PslFunc *fn = find_func(name);
    return fn && fn->is_alias;
}

int psl_call_alias_func(const char *name, char *const *argv, size_t argc) {
    PslFunc *fn = find_func(name);
    if (!fn || !fn->is_alias) {
        return 127;
    }
    size_t ac = (argc > 1) ? argc - 1 : 0;
    size_t pcount = fn->decl->u.func.param_count;
    bool has_var = fn->decl->u.func.has_variadic;
    PslVal *args = NULL;
    if (ac > 0) {
        args = painless_xmalloc(ac * sizeof(PslVal));
        for (size_t i = 0; i < ac; i++) {
            if (has_var && pcount > 0 && i >= pcount - 1) {
                char *quoted = shell_quote_arg(argv[i + 1]);
                args[i] = val_str(quoted);
                free(quoted);
            } else {
                args[i] = val_str(argv[i + 1]);
            }
        }
    }
    g_psl.err = 0;
    PslVal res = call_user_func(fn, args, ac);
    int rc = (res.kind == VAL_INT) ? (int)res.int_val : (g_psl.err ? 1 : g_shell.last_status);
    val_free(&res);
    for (size_t i = 0; i < ac; i++) {
        val_free(&args[i]);
    }
    free(args);
    return rc;
}

void psl_list_alias_funcs(void) {
    bool colored = colorfuncs_active();
    for (size_t i = 0; i < g_psl.func_count; i++) {
        if (g_psl.funcs[i].is_alias) {
            if (colored) {
                printf("\033[1;36m@alias\033[0m \033[1;35mfunction\033[0m \033[1;34m%s\033[0m()\n",
                       g_psl.funcs[i].decl->u.func.name);
            } else {
                printf("@alias function %s()\n", g_psl.funcs[i].decl->u.func.name);
            }
        }
    }
}

bool psl_colorfuncs_enabled(void) {
    PslVar *v = find_var("colorfuncs");
    if (!v) {
        return false;
    }
    if (v->val.kind == VAL_INT) {
        return v->val.int_val != 0;
    }
    if (v->val.kind == VAL_BOOL) {
        return v->val.bool_val;
    }
    return false;
}

char *psl_eval_prefix(void) {
    PslFunc *fn = NULL;
    for (size_t i = g_psl.func_count; i > 0; i--) {
        if (g_psl.funcs[i - 1].is_prefix) {
            fn = &g_psl.funcs[i - 1];
            break;
        }
    }
    if (!fn) {
        return NULL;
    }
    g_psl.err = 0;
    PslVal res = call_user_func(fn, NULL, 0);
    if (g_psl.err || res.kind == VAL_NONE) {
        val_free(&res);
        return NULL;
    }
    char *str = val_to_cstr(&res);
    val_free(&res);
    return str;
}

char *painless_config_path(void) {
    const char *home = getenv("USER_HOME");
    if (!home || !*home) {
        home = getenv("HOME");
    }
    if (!home || !*home) {
        return NULL;
    }
    size_t len = strlen(home) + sizeof("/.painfile.ps");
    char *path = painless_xmalloc(len);
    snprintf(path, len, "%s/.painfile.ps", home);
    return path;
}
