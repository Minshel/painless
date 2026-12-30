#ifndef PSL_H
#define PSL_H

#include <stdbool.h>
#include <stddef.h>

/* ---------- PSL Tokens ---------- */
typedef enum {
    PSL_TOK_EOF = 0,
    PSL_TOK_NEWLINE,
    PSL_TOK_IDENT,
    PSL_TOK_INT,
    PSL_TOK_STRING,

    /* Keywords */
    PSL_TOK_CONST,
    PSL_TOK_VAR,
    PSL_TOK_FUNCTION,
    PSL_TOK_DISABLE,
    PSL_TOK_IF,
    PSL_TOK_ELSE,
    PSL_TOK_FOR,
    PSL_TOK_RETURN,
    PSL_TOK_BREAK,
    PSL_TOK_CONTINUE,
    PSL_TOK_ENV_VAR,
    PSL_TOK_TRUE,
    PSL_TOK_FALSE,

    /* Punctuation & operators */
    PSL_TOK_AT,         /* @   */
    PSL_TOK_DOT,        /* .   */
    PSL_TOK_DOTDOTDOT,  /* ... */
    PSL_TOK_COMMA,      /* ,   */
    PSL_TOK_SEMI,       /* ;   */
    PSL_TOK_LPAREN,     /* (   */
    PSL_TOK_RPAREN,     /* )   */
    PSL_TOK_LBRACE,     /* {   */
    PSL_TOK_RBRACE,     /* }   */
    PSL_TOK_LBRACKET,   /* [   */
    PSL_TOK_RBRACKET,   /* ]   */
    PSL_TOK_QUESTION,   /* ?   */

    PSL_TOK_EQ,         /* =   */
    PSL_TOK_EQEQ,       /* ==  */
    PSL_TOK_NEQ,        /* !=  */
    PSL_TOK_LT,         /* <   */
    PSL_TOK_LE,         /* <=  */
    PSL_TOK_GT,         /* >   */
    PSL_TOK_GE,         /* >=  */
    PSL_TOK_AND,        /* &&  */
    PSL_TOK_AMP,        /* &   */
    PSL_TOK_OR,         /* ||  */
    PSL_TOK_BANG,       /* !   */
    PSL_TOK_PLUS,       /* +   */
    PSL_TOK_MINUS,      /* -   */
    PSL_TOK_STAR,       /* *   */
    PSL_TOK_SLASH,      /* /   */
    PSL_TOK_PERCENT,    /* %   */
    PSL_TOK_PLUSPLUS,   /* ++  */
    PSL_TOK_MINUSMINUS, /* --  */
    PSL_TOK_PLUSEQ,     /* +=  */
    PSL_TOK_MINUSEQ     /* -=  */
} PslTokType;

typedef struct {
    PslTokType type;
    char      *text;
    long       int_val;
    int        line;
} PslToken;

typedef struct {
    PslToken *items;
    size_t    count;
    size_t    cap;
} PslTokList;

/* ---------- PSL AST ---------- */
typedef struct PslExpr PslExpr;
typedef struct PslStmt PslStmt;

typedef enum {
    EXPR_INT,
    EXPR_BOOL,
    EXPR_STRING,
    EXPR_IDENT,
    EXPR_CALL,
    EXPR_TUPLE,      /* .{a, b, ...} */
    EXPR_FORMAT,     /* "str".{a, b, ...} */
    EXPR_UNARY,
    EXPR_BINARY
} PslExprKind;

struct PslExpr {
    PslExprKind kind;
    int         line;
    union {
        long int_val;
        bool bool_val;
        char *str_val;
        struct {
            char     *name;
            PslExpr **args;
            size_t    arg_count;
        } call;
        struct {
            PslExpr **items;
            size_t    count;
        } tuple;
        struct {
            PslExpr  *fmt;
            PslExpr **args;
            size_t    arg_count;
            bool      is_printf; /* true for "fmt" &(a, b), false for "fmt".{a, b} */
        } format;
        struct {
            PslTokType op;
            PslExpr   *operand;
        } unary;
        struct {
            PslTokType op;
            PslExpr   *left;
            PslExpr   *right;
        } binary;
    } u;
};

typedef enum {
    STMT_VAR,         /* [const] var name [type] = expr */
    STMT_ENV_VAR,     /* env_var NAME = expr */
    STMT_ASSIGN,      /* name = expr / += / -= */
    STMT_INCDEC,      /* name++ / name-- */
    STMT_EXPR,        /* expr */
    STMT_IF,          /* if (cond) { body } [else { else_body }] */
    STMT_FOR_C,       /* for (init, cond, step) { body } */
    STMT_FOR_RANGE,   /* for (start...end) { body } */
    STMT_FOR_INF,     /* for { body } */
    STMT_FUNC,        /* [@attr...] function name(params) { body } */
    STMT_RETURN,      /* return [expr] */
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_BLOCK
} PslStmtKind;

typedef struct {
    PslStmt **stmts;
    size_t    count;
    size_t    cap;
} PslBlock;

struct PslStmt {
    PslStmtKind kind;
    int         line;
    union {
        struct {
            bool     is_const;
            char    *name;
            char    *type_name; /* e.g. "u8[3]", "u8[]", "int", or NULL */
            PslExpr *init;
        } var;
        struct {
            char    *name;
            PslExpr *value;
        } env_var;
        struct {
            char      *name;
            PslTokType op; /* EQ, PLUSEQ, MINUSEQ */
            PslExpr   *value;
        } assign;
        struct {
            char      *name;
            PslTokType op; /* PLUSPLUS, MINUSMINUS */
        } incdec;
        struct {
            PslExpr *expr;
        } expr;
        struct {
            PslExpr *cond;
            PslBlock then_body;
            PslBlock else_body;
            bool     has_else;
        } if_stmt;
        struct {
            PslStmt *init; /* may be NULL */
            PslExpr *cond; /* may be NULL */
            PslStmt *step; /* may be NULL */
            PslBlock body;
        } for_c;
        struct {
            PslExpr *start;
            PslExpr *end;
            PslBlock body;
        } for_range;
        struct {
            PslBlock body;
        } for_inf;
        struct {
            char   **attrs;
            size_t   attr_count;
            bool     disabled;
            char    *name;
            char   **params;
            size_t   param_count;
            bool     has_variadic;
            PslBlock body;
        } func;
        struct {
            PslExpr *value; /* may be NULL */
        } ret;
        PslBlock block;
    } u;
};

/* ---------- PSL Runtime Values ---------- */
typedef enum {
    VAL_NONE = 0,
    VAL_INT,
    VAL_BOOL,
    VAL_STR
} PslValKind;

typedef struct {
    PslValKind kind;
    long       int_val;
    bool       bool_val;
    char      *str_val;
} PslVal;

/* Lexer */
PslTokList psl_lex(const char *src, int *err);
void       psl_tokens_free(PslTokList *tl);

/* Parser */
PslBlock psl_parse(const PslTokList *tl, int *err);
void     psl_block_free(PslBlock *blk);
void     psl_stmt_free(PslStmt *s);
void     psl_expr_free(PslExpr *e);

/* Evaluator & shell integration */
int  psl_eval_file(const char *path);
int  psl_eval_string(const char *src, const char *filename);
void psl_reset_env(void);
bool psl_has_alias_func(const char *name);
int  psl_call_alias_func(const char *name, char *const *argv, size_t argc);
void psl_list_alias_funcs(void);
char *psl_eval_prefix(void);
bool psl_colorfuncs_enabled(void);

/* Config path helper */
char *painless_config_path(void);

/* Transpiler to POSIX sh */
int psl_transpile_to_sh_file(const char *path);

#endif /* PSL_H */
