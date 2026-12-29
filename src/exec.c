#include "painless.h"
#include "psl.h"
#include "colorfuncs.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static bool is_exec_psl(const char *cmd) {
    if (!cmd) {
        return false;
    }
    size_t len = strlen(cmd);
    if (len < 4 || strcmp(cmd + len - 3, ".ps") != 0) {
        return false;
    }
    struct stat st;
    if (stat(cmd, &st) != 0 || S_ISDIR(st.st_mode)) {
        return false;
    }
    return access(cmd, X_OK) == 0;
}

static void restore_child_signals(void) {
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
}

static int apply_redirs(const Command *cmd) {
    for (size_t i = 0; i < cmd->redir_count; i++) {
        const Redir *r = &cmd->redirs[i];
        int fd = -1;
        int target_fd = -1;

        switch (r->type) {
            case TOK_REDIR_IN:
                fd = open(r->target, O_RDONLY);
                target_fd = STDIN_FILENO;
                break;
            case TOK_HEREDOC: {
                int hp[2];
                if (pipe(hp) < 0) {
                    perror("painless: pipe");
                    return -1;
                }
                size_t hlen = r->target ? strlen(r->target) : 0;
                if (hlen <= 65536) {
                    const char *wp = r->target;
                    size_t left = hlen;
                    while (left > 0) {
                        ssize_t w = write(hp[1], wp, left);
                        if (w < 0) {
                            if (errno == EINTR) continue;
                            break;
                        }
                        wp += w;
                        left -= (size_t)w;
                    }
                    close(hp[1]);
                } else {
                    pid_t wpid = fork();
                    if (wpid == 0) {
                        close(hp[0]);
                        const char *wp = r->target;
                        size_t left = hlen;
                        while (left > 0) {
                            ssize_t w = write(hp[1], wp, left);
                            if (w < 0) {
                                if (errno == EINTR) continue;
                                break;
                            }
                            wp += w;
                            left -= (size_t)w;
                        }
                        close(hp[1]);
                        _exit(0);
                    }
                    close(hp[1]);
                }
                fd = hp[0];
                target_fd = STDIN_FILENO;
                break;
            }
            case TOK_REDIR_OUT:
                fd = open(r->target, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                target_fd = STDOUT_FILENO;
                break;
            case TOK_REDIR_APP:
                fd = open(r->target, O_WRONLY | O_CREAT | O_APPEND, 0644);
                target_fd = STDOUT_FILENO;
                break;
            case TOK_REDIR_ERR:
                fd = open(r->target, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                target_fd = STDERR_FILENO;
                break;
            case TOK_REDIR_EAPP:
                fd = open(r->target, O_WRONLY | O_CREAT | O_APPEND, 0644);
                target_fd = STDERR_FILENO;
                break;
            default:
                return -1;
        }

        if (fd < 0) {
            fprintf(stderr, "painless: %s: %s\n", r->target, strerror(errno));
            return -1;
        }
        if (dup2(fd, target_fd) < 0) {
            perror("painless: dup2");
            close(fd);
            return -1;
        }
        close(fd);
    }
    return 0;
}

static void record_job(pid_t pid, const char *hint) {
    if (g_shell.job_count == g_shell.job_cap) {
        g_shell.job_cap = g_shell.job_cap ? g_shell.job_cap * 2 : 8;
        g_shell.jobs = painless_xrealloc(g_shell.jobs, g_shell.job_cap * sizeof(BgJob));
    }
    int id = g_shell.next_job_id++;
    g_shell.jobs[g_shell.job_count].pid = pid;
    g_shell.jobs[g_shell.job_count].id = id;
    g_shell.jobs[g_shell.job_count].cmd = hint ? painless_strdup(hint) : painless_strdup("");
    g_shell.job_count++;
    if (g_shell.interactive) {
        printf("[%d] %ld\n", id, (long)pid);
    }
}

static int status_from_wait(int wstatus) {
    if (WIFEXITED(wstatus)) {
        return WEXITSTATUS(wstatus);
    }
    if (WIFSIGNALED(wstatus)) {
        return 128 + WTERMSIG(wstatus);
    }
    return 1;
}

static int run_single_builtin_in_parent(const Command *cmd) {
    int saved_in = -1, saved_out = -1, saved_err = -1;
    bool has_redirs = (cmd->redir_count > 0);

    if (has_redirs) {
        saved_in = dup(STDIN_FILENO);
        saved_out = dup(STDOUT_FILENO);
        saved_err = dup(STDERR_FILENO);
        if (saved_in < 0 || saved_out < 0 || saved_err < 0) {
            perror("painless: dup");
            if (saved_in >= 0) close(saved_in);
            if (saved_out >= 0) close(saved_out);
            if (saved_err >= 0) close(saved_err);
            return 1;
        }
        if (apply_redirs(cmd) != 0) {
            dup2(saved_in, STDIN_FILENO);
            dup2(saved_out, STDOUT_FILENO);
            dup2(saved_err, STDERR_FILENO);
            close(saved_in);
            close(saved_out);
            close(saved_err);
            return 1;
        }
    }

    int status = painless_run_builtin(cmd);

    if (has_redirs) {
        fflush(stdout);
        fflush(stderr);
        dup2(saved_in, STDIN_FILENO);
        dup2(saved_out, STDOUT_FILENO);
        dup2(saved_err, STDERR_FILENO);
        close(saved_in);
        close(saved_out);
        close(saved_err);
    }
    return status;
}

static char **build_alias_argv(const Command *cmd, const char *alias_val) {
    int err = 0;
    TokenList tl = painless_lex(alias_val, &err);
    if (err) {
        painless_tokens_free(&tl);
        return NULL;
    }
    size_t extra = 0;
    for (size_t i = 0; i < tl.count; i++) {
        if (tl.items[i].type == TOK_WORD) {
            extra++;
        }
    }
    if (extra == 0) {
        painless_tokens_free(&tl);
        return NULL;
    }
    size_t total = extra + (cmd->argc > 1 ? cmd->argc - 1 : 0);
    char **argv = painless_xmalloc((total + 1) * sizeof(char *));
    size_t k = 0;
    for (size_t i = 0; i < tl.count; i++) {
        if (tl.items[i].type == TOK_WORD) {
            argv[k++] = painless_strdup(tl.items[i].value);
        }
    }
    for (size_t i = 1; i < cmd->argc; i++) {
        argv[k++] = painless_strdup(cmd->argv[i]);
    }
    argv[k] = NULL;
    painless_tokens_free(&tl);
    return argv;
}

int painless_exec_pipeline(const Pipeline *pl, const char *raw_hint) {
    if (!pl || pl->count == 0) {
        return 0;
    }

    /* Single command with no pipe and not backgrounded: run builtin in parent */
    if (pl->count == 1 && !pl->background) {
        const Command *c = &pl->cmds[0];
        if (c->argc == 0) {
            /* Redirection-only command (e.g. "> file") */
            int saved_in = dup(STDIN_FILENO);
            int saved_out = dup(STDOUT_FILENO);
            int saved_err = dup(STDERR_FILENO);
            int rc = (apply_redirs(c) == 0) ? 0 : 1;
            if (saved_in >= 0) { dup2(saved_in, STDIN_FILENO); close(saved_in); }
            if (saved_out >= 0) { dup2(saved_out, STDOUT_FILENO); close(saved_out); }
            if (saved_err >= 0) { dup2(saved_err, STDERR_FILENO); close(saved_err); }
            return rc;
        }
        if (painless_is_builtin(c->argv[0])) {
            return run_single_builtin_in_parent(c);
        }
        if (psl_has_alias_func(c->argv[0])) {
            return psl_call_alias_func(c->argv[0], c->argv, c->argc);
        }
        if (is_exec_psl(c->argv[0])) {
            if (c->redir_count > 0) {
                int saved_in = dup(STDIN_FILENO);
                int saved_out = dup(STDOUT_FILENO);
                int saved_err = dup(STDERR_FILENO);
                int rc = (apply_redirs(c) == 0) ? psl_eval_file(c->argv[0]) : 1;
                fflush(stdout);
                fflush(stderr);
                if (saved_in >= 0) { dup2(saved_in, STDIN_FILENO); close(saved_in); }
                if (saved_out >= 0) { dup2(saved_out, STDOUT_FILENO); close(saved_out); }
                if (saved_err >= 0) { dup2(saved_err, STDERR_FILENO); close(saved_err); }
                return rc;
            }
            return psl_eval_file(c->argv[0]);
        }
    }

    size_t n = pl->count;
    pid_t *pids = painless_xmalloc(n * sizeof(pid_t));
    int prev_read_fd = -1;

    for (size_t i = 0; i < n; i++) {
        int pipefd[2] = {-1, -1};
        if (i + 1 < n) {
            if (pipe(pipefd) < 0) {
                perror("painless: pipe");
                if (prev_read_fd >= 0) close(prev_read_fd);
                free(pids);
                return 1;
            }
        }

        pid_t pid = fork();
        if (pid < 0) {
            perror("painless: fork");
            if (prev_read_fd >= 0) close(prev_read_fd);
            if (pipefd[0] >= 0) close(pipefd[0]);
            if (pipefd[1] >= 0) close(pipefd[1]);
            free(pids);
            return 1;
        }

        if (pid == 0) {
            restore_child_signals();

            if (prev_read_fd >= 0) {
                dup2(prev_read_fd, STDIN_FILENO);
                close(prev_read_fd);
            }
            if (pipefd[1] >= 0) {
                dup2(pipefd[1], STDOUT_FILENO);
                close(pipefd[1]);
            }
            if (pipefd[0] >= 0) {
                close(pipefd[0]);
            }

            const Command *cmd = &pl->cmds[i];
            if (apply_redirs(cmd) != 0) {
                _exit(1);
            }
            if (cmd->argc == 0) {
                _exit(0);
            }
            if (painless_is_builtin(cmd->argv[0])) {
                int rc = painless_run_builtin(cmd);
                fflush(stdout);
                fflush(stderr);
                _exit(rc);
            }
            if (is_exec_psl(cmd->argv[0])) {
                int rc = psl_eval_file(cmd->argv[0]);
                fflush(stdout);
                fflush(stderr);
                _exit(rc);
            }

            char *const *run_argv = cmd->argv;
            size_t run_argc = cmd->argc;

            const char *al = painless_alias_get(cmd->argv[0]);
            if (al) {
                char **new_argv = build_alias_argv(cmd, al);
                if (new_argv) {
                    size_t new_argc = 0;
                    while (new_argv[new_argc] != NULL) {
                        new_argc++;
                    }
                    run_argv = new_argv;
                    run_argc = new_argc;
                }
            }

            if (colorfuncs_active()) {
                int cstatus = 0;
                if (colorfuncs_try_exec(run_argv, run_argc, &cstatus)) {
                    fflush(stdout);
                    fflush(stderr);
                    _exit(cstatus);
                }
            }

            execvp(run_argv[0], run_argv);
            fprintf(stderr, "painless: %s: %s\n", run_argv[0], strerror(errno));
            _exit(errno == ENOENT ? 127 : 126);
        }

        /* Parent */
        pids[i] = pid;
        if (prev_read_fd >= 0) {
            close(prev_read_fd);
        }
        if (pipefd[1] >= 0) {
            close(pipefd[1]);
        }
        prev_read_fd = pipefd[0];
    }

    if (pl->background) {
        record_job(pids[n - 1], raw_hint ? raw_hint : pl->cmds[0].argv[0]);
        free(pids);
        return 0;
    }

    int last_status = 0;
    for (size_t i = 0; i < n; i++) {
        int wstatus = 0;
        while (waitpid(pids[i], &wstatus, 0) < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (i == n - 1) {
            last_status = status_from_wait(wstatus);
        }
    }

    free(pids);
    return last_status;
}

int painless_exec_list(const CommandList *cl) {
    if (!cl || cl->count == 0) {
        return g_shell.last_status;
    }

    int status = 0;
    bool skip_next = false;

    for (size_t i = 0; i < cl->count; i++) {
        const Pipeline *pl = &cl->pipelines[i];
        if (!skip_next) {
            const char *hint = (pl->count > 0 && pl->cmds[0].argc > 0) ? pl->cmds[0].argv[0] : "";
            status = painless_exec_pipeline(pl, hint);
            g_shell.last_status = status;
        }

        if (!g_shell.running) {
            break;
        }

        Connector conn = cl->conns[i];
        if (conn == CONN_AND) {
            skip_next = (status != 0);
        } else if (conn == CONN_OR) {
            skip_next = (status == 0);
        } else {
            skip_next = false;
        }
    }

    return status;
}
