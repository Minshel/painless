#ifndef PAINLESS_H
#define PAINLESS_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#define PAINLESS_VERSION "0.2.0"
#define PAINLESS_MAX_HISTORY 512

/* Token types produced by the lexer */
typedef enum {
    TOK_EOF = 0,
    TOK_WORD,
    TOK_PIPE,       /* |   */
    TOK_SEMI,       /* ;   */
    TOK_AMP,        /* &   */
    TOK_AND,        /* &&  */
    TOK_OR,         /* ||  */
    TOK_REDIR_IN,   /* <   */
    TOK_HEREDOC,    /* <<  */
    TOK_REDIR_OUT,  /* >   */
    TOK_REDIR_APP,  /* >>  */
    TOK_REDIR_ERR,  /* 2>  */
    TOK_REDIR_EAPP  /* 2>> */
} TokenType;

typedef struct {
    TokenType type;
    char     *value;
} Token;

typedef struct {
    Token *items;
    size_t count;
    size_t capacity;
} TokenList;

/* Redirection attached to a simple command */
typedef struct {
    TokenType type; /* TOK_REDIR_IN, OUT, APP, ERR, EAPP */
    char     *target;
} Redir;

/* Simple command: argv + optional redirections */
typedef struct {
    char  **argv;
    size_t  argc;
    size_t  argv_cap;
    Redir  *redirs;
    size_t  redir_count;
    size_t  redir_cap;
} Command;

/* Pipeline: cmd0 | cmd1 | ... | cmdN */
typedef struct {
    Command *cmds;
    size_t   count;
    size_t   capacity;
    bool     background;
} Pipeline;

/* Connector between pipelines in a list */
typedef enum {
    CONN_NONE = 0,  /* end or ';' */
    CONN_AND,       /* && */
    CONN_OR         /* || */
} Connector;

typedef struct {
    Pipeline  *pipelines;
    Connector *conns;      /* conns[i] is the operator AFTER pipelines[i] */
    size_t     count;
    size_t     capacity;
} CommandList;

/* Alias entry */
typedef struct {
    char *name;
    char *value;
} Alias;

/* Background job record */
typedef struct {
    pid_t pid;
    int   id;
    char *cmd;
} BgJob;

/* Global shell state */
typedef struct {
    int     last_status;
    bool    running;
    bool    interactive;
    char  **history;
    size_t  history_count;
    size_t  history_cap;
    Alias  *aliases;
    size_t  alias_count;
    size_t  alias_cap;
    BgJob  *jobs;
    size_t  job_count;
    size_t  job_cap;
    int     next_job_id;
    char   *self_path;
} ShellState;

extern ShellState g_shell;

/* main.c */
int  painless_eval_line(const char *line);
int  painless_source_file(const char *path);
int  painless_reload_config(void);
void painless_reap_jobs(bool announce);
char *painless_strdup(const char *s);
char *painless_strndup(const char *s, size_t n);
void *painless_xmalloc(size_t n);
void *painless_xrealloc(void *ptr, size_t n);

/* line_edit.c */
char *painless_readline(const char *prompt);
void  painless_history_add(const char *line);
void  painless_history_load(void);
void  painless_history_save(void);
void  painless_history_free(void);

/* lexer.c */
TokenList painless_lex(const char *line, int *err);
void      painless_tokens_free(TokenList *tl);
char     *painless_expand_word(const char *raw);

/* parser.c */
CommandList painless_parse(const TokenList *tl, int *err);
void        painless_cmdlist_free(CommandList *cl);

/* exec.c */
int painless_exec_list(const CommandList *cl);
int painless_exec_pipeline(const Pipeline *pl, const char *raw_hint);

/* builtins.c */
bool painless_is_builtin(const char *name);
int  painless_run_builtin(const Command *cmd);
const char *painless_alias_get(const char *name);
void painless_alias_set(const char *name, const char *value);
bool painless_alias_remove(const char *name);
void painless_aliases_free(void);

#endif /* PAINLESS_H */
