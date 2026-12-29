#include "painless.h"

#include <stdio.h>
#include <stdlib.h>

static bool is_redir(TokenType t) {
    return t == TOK_REDIR_IN || t == TOK_HEREDOC || t == TOK_REDIR_OUT ||
           t == TOK_REDIR_APP || t == TOK_REDIR_ERR || t == TOK_REDIR_EAPP;
}

static void cmd_init(Command *cmd) {
    cmd->argv = NULL;
    cmd->argc = 0;
    cmd->argv_cap = 0;
    cmd->redirs = NULL;
    cmd->redir_count = 0;
    cmd->redir_cap = 0;
}

static void cmd_push_arg(Command *cmd, const char *arg) {
    if (cmd->argc + 2 > cmd->argv_cap) {
        cmd->argv_cap = cmd->argv_cap ? cmd->argv_cap * 2 : 8;
        cmd->argv = painless_xrealloc(cmd->argv, cmd->argv_cap * sizeof(char *));
    }
    cmd->argv[cmd->argc++] = painless_strdup(arg);
    cmd->argv[cmd->argc] = NULL;
}

static void cmd_push_redir(Command *cmd, TokenType type, const char *target) {
    if (cmd->redir_count == cmd->redir_cap) {
        cmd->redir_cap = cmd->redir_cap ? cmd->redir_cap * 2 : 4;
        cmd->redirs = painless_xrealloc(cmd->redirs, cmd->redir_cap * sizeof(Redir));
    }
    cmd->redirs[cmd->redir_count].type = type;
    cmd->redirs[cmd->redir_count].target = painless_strdup(target);
    cmd->redir_count++;
}

static void cmd_free(Command *cmd) {
    for (size_t i = 0; i < cmd->argc; i++) {
        free(cmd->argv[i]);
    }
    free(cmd->argv);
    for (size_t i = 0; i < cmd->redir_count; i++) {
        free(cmd->redirs[i].target);
    }
    free(cmd->redirs);
}

static void pl_init(Pipeline *pl) {
    pl->cmds = NULL;
    pl->count = 0;
    pl->capacity = 0;
    pl->background = false;
}

static Command *pl_push_cmd(Pipeline *pl) {
    if (pl->count == pl->capacity) {
        pl->capacity = pl->capacity ? pl->capacity * 2 : 4;
        pl->cmds = painless_xrealloc(pl->cmds, pl->capacity * sizeof(Command));
    }
    Command *c = &pl->cmds[pl->count++];
    cmd_init(c);
    return c;
}

static void pl_free(Pipeline *pl) {
    for (size_t i = 0; i < pl->count; i++) {
        cmd_free(&pl->cmds[i]);
    }
    free(pl->cmds);
}

static void cl_push_pipeline(CommandList *cl, Pipeline pl, Connector conn) {
    if (cl->count == cl->capacity) {
        cl->capacity = cl->capacity ? cl->capacity * 2 : 4;
        cl->pipelines = painless_xrealloc(cl->pipelines, cl->capacity * sizeof(Pipeline));
        cl->conns = painless_xrealloc(cl->conns, cl->capacity * sizeof(Connector));
    }
    cl->pipelines[cl->count] = pl;
    cl->conns[cl->count] = conn;
    cl->count++;
}

CommandList painless_parse(const TokenList *tl, int *err) {
    CommandList cl = {NULL, NULL, 0, 0};
    size_t pos = 0;

    if (err) {
        *err = 0;
    }

    while (pos < tl->count && tl->items[pos].type != TOK_EOF) {
        /* Skip redundant semicolons */
        if (tl->items[pos].type == TOK_SEMI) {
            pos++;
            continue;
        }

        Pipeline pl;
        pl_init(&pl);

        for (;;) {
            Command *cmd = pl_push_cmd(&pl);
            bool saw_anything = false;

            while (pos < tl->count) {
                TokenType tt = tl->items[pos].type;
                if (tt == TOK_WORD) {
                    cmd_push_arg(cmd, tl->items[pos].value);
                    pos++;
                    saw_anything = true;
                } else if (is_redir(tt)) {
                    pos++;
                    if (pos >= tl->count || tl->items[pos].type != TOK_WORD) {
                        fprintf(stderr, "painless: syntax error: expected filename after redirection\n");
                        pl_free(&pl);
                        painless_cmdlist_free(&cl);
                        if (err) {
                            *err = 1;
                        }
                        return cl;
                    }
                    cmd_push_redir(cmd, tt, tl->items[pos].value);
                    pos++;
                    saw_anything = true;
                } else {
                    break;
                }
            }

            if (!saw_anything) {
                fprintf(stderr, "painless: syntax error: unexpected token\n");
                pl_free(&pl);
                painless_cmdlist_free(&cl);
                if (err) {
                    *err = 1;
                }
                return cl;
            }

            if (pos < tl->count && tl->items[pos].type == TOK_PIPE) {
                pos++;
                continue;
            }
            break;
        }

        Connector conn = CONN_NONE;
        if (pos < tl->count) {
            TokenType tt = tl->items[pos].type;
            if (tt == TOK_AMP) {
                pl.background = true;
                pos++;
            } else if (tt == TOK_SEMI) {
                pos++;
            } else if (tt == TOK_AND) {
                conn = CONN_AND;
                pos++;
            } else if (tt == TOK_OR) {
                conn = CONN_OR;
                pos++;
            }
        }

        cl_push_pipeline(&cl, pl, conn);
    }

    return cl;
}

void painless_cmdlist_free(CommandList *cl) {
    if (!cl) {
        return;
    }
    for (size_t i = 0; i < cl->count; i++) {
        pl_free(&cl->pipelines[i]);
    }
    free(cl->pipelines);
    free(cl->conns);
    cl->pipelines = NULL;
    cl->conns = NULL;
    cl->count = 0;
    cl->capacity = 0;
}
