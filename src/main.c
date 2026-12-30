#include "painless.h"
#include "psl.h"

#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

ShellState g_shell = {
    .last_status   = 0,
    .running       = true,
    .interactive   = false,
    .history       = NULL,
    .history_count = 0,
    .history_cap   = 0,
    .aliases       = NULL,
    .alias_count   = 0,
    .alias_cap     = 0,
    .jobs          = NULL,
    .job_count     = 0,
    .job_cap       = 0,
    .next_job_id   = 1,
    .self_path     = NULL,
};

void *painless_xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "painless: out of memory\n");
        exit(1);
    }
    return p;
}

void *painless_xrealloc(void *ptr, size_t n) {
    void *p = realloc(ptr, n ? n : 1);
    if (!p) {
        fprintf(stderr, "painless: out of memory\n");
        exit(1);
    }
    return p;
}

char *painless_strdup(const char *s) {
    size_t len = strlen(s);
    char *copy = painless_xmalloc(len + 1);
    memcpy(copy, s, len + 1);
    return copy;
}

char *painless_strndup(const char *s, size_t n) {
    char *copy = painless_xmalloc(n + 1);
    memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

void painless_reap_jobs(bool announce) {
    /* First reap tracked background jobs */
    size_t i = 0;
    while (i < g_shell.job_count) {
        int wstatus = 0;
        pid_t r = waitpid(g_shell.jobs[i].pid, &wstatus, WNOHANG);
        if (r > 0) {
            if (announce && g_shell.interactive) {
                printf("[%d]  done  %s\n",
                       g_shell.jobs[i].id,
                       g_shell.jobs[i].cmd ? g_shell.jobs[i].cmd : "");
            }
            free(g_shell.jobs[i].cmd);
            for (size_t j = i + 1; j < g_shell.job_count; j++) {
                g_shell.jobs[j - 1] = g_shell.jobs[j];
            }
            g_shell.job_count--;
        } else if (r < 0 && errno == ECHILD) {
            free(g_shell.jobs[i].cmd);
            for (size_t j = i + 1; j < g_shell.job_count; j++) {
                g_shell.jobs[j - 1] = g_shell.jobs[j];
            }
            g_shell.job_count--;
        } else {
            i++;
        }
    }
    /* Reap any stray finished children */
    int wstatus = 0;
    while (waitpid(-1, &wstatus, WNOHANG) > 0) {
        /* reaped */
    }
}

int painless_eval_line(const char *line) {
    if (!line || !*line) {
        return g_shell.last_status;
    }

    int lex_err = 0;
    TokenList tl = painless_lex(line, &lex_err);
    if (lex_err) {
        painless_tokens_free(&tl);
        g_shell.last_status = 2;
        return 2;
    }

    int parse_err = 0;
    CommandList cl = painless_parse(&tl, &parse_err);
    painless_tokens_free(&tl);
    if (parse_err) {
        painless_cmdlist_free(&cl);
        g_shell.last_status = 2;
        return 2;
    }

    int rc = painless_exec_list(&cl);
    painless_cmdlist_free(&cl);
    return rc;
}

int painless_source_file(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "painless: %s: %s\n", path, strerror(errno));
        return 1;
    }

    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    int rc = 0;
    bool prev_interactive = g_shell.interactive;
    g_shell.interactive = false;

    while (g_shell.running && (n = getline(&line, &cap, fp)) > 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }
        /* Skip shebang on first line */
        if (n >= 2 && line[0] == '#' && line[1] == '!') {
            continue;
        }
        rc = painless_eval_line(line);
    }

    g_shell.interactive = prev_interactive;
    free(line);
    fclose(fp);
    return rc;
}

int painless_reload_config(void) {
    char *path = painless_config_path();
    if (!path) {
        fprintf(stderr, "painless: neither USER_HOME nor HOME is set\n");
        return 1;
    }
    if (access(path, R_OK) != 0) {
        fprintf(stderr, "painless: %s: %s\n", path, strerror(errno));
        free(path);
        return 1;
    }
    psl_reset_env();
    int rc = psl_eval_file(path);
    free(path);
    return rc;
}

static void load_config_file(void) {
    char *path = painless_config_path();
    if (!path) {
        return;
    }
    if (access(path, R_OK) == 0) {
        psl_eval_file(path);
    }
    free(path);
}

static void format_venv_prefix(char *out, size_t size) {
    out[0] = '\0';
    size_t used = 0;

    const char *esh = getenv("ESH_ACTIVE");
    if (esh && *esh && strcmp(esh, "0") != 0) {
        const char *esh_label = getenv("ESH_PROMPT");
        if (!esh_label || !*esh_label) {
            esh_label = "ephemeral";
        }
        int n = snprintf(out + used, size - used, "\033[1;33m(%s)\033[0m ", esh_label);
        if (n > 0 && (size_t)n < size - used) {
            used += (size_t)n;
        }
    }

    const char *disable = getenv("VIRTUAL_ENV_DISABLE_PROMPT");
    if (disable && *disable) {
        return;
    }
    const char *venv = getenv("VIRTUAL_ENV");
    if (!venv || !*venv) {
        return;
    }
    const char *name = getenv("VIRTUAL_ENV_PROMPT");
    if (!name || !*name) {
        const char *slash = strrchr(venv, '/');
        name = (slash && slash[1] != '\0') ? slash + 1 : venv;
    }
    snprintf(out + used, size - used, "\033[1;32m(%s)\033[0m ", name);
}

static void build_prompt(char *out, size_t size) {
    char venv_prefix[320];
    format_venv_prefix(venv_prefix, sizeof(venv_prefix));

    char *custom = psl_eval_prefix();
    if (custom) {
        snprintf(out, size, "%s%s", venv_prefix, custom);
        free(custom);
        return;
    }

    char cwd[PATH_MAX];
    const char *dir = "?";
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        dir = cwd;
    }

    const char *home = getenv("HOME");
    char pretty[PATH_MAX];
    if (home && *home) {
        size_t hlen = strlen(home);
        if (strncmp(dir, home, hlen) == 0 && (dir[hlen] == '/' || dir[hlen] == '\0')) {
            snprintf(pretty, sizeof(pretty), "~%s", dir + hlen);
            dir = pretty;
        }
    }

    const char *color = (g_shell.last_status == 0) ? "\033[1;32m" : "\033[1;31m";
    snprintf(out, size, "%s\033[1;36mpainless\033[0m %s %s>\033[0m ", venv_prefix, dir, color);
}

static void cleanup_shell(void) {
    for (size_t i = 0; i < g_shell.job_count; i++) {
        free(g_shell.jobs[i].cmd);
    }
    free(g_shell.jobs);
    free(g_shell.self_path);
    psl_reset_env();
    painless_aliases_free();
    painless_history_free();
}

int main(int argc, char **argv) {
    /* Enable UTF-8 locale for Cyrillic and all Unicode languages */
    setlocale(LC_ALL, "");

    /* Resolve path to the running painless binary for `~~` */
    if (argc > 0 && argv[0]) {
        char resolved[PATH_MAX];
        ssize_t rlen = readlink("/proc/self/exe", resolved, sizeof(resolved) - 1);
        if (rlen > 0) {
            resolved[rlen] = '\0';
            g_shell.self_path = painless_strdup(resolved);
        } else {
            g_shell.self_path = painless_strdup(argv[0]);
        }
        setenv("SHELL", g_shell.self_path, 0);
    }

    /* Mode 1: painless -c "command" */
    if (argc >= 3 && strcmp(argv[1], "-c") == 0) {
        g_shell.interactive = false;
        int rc = painless_eval_line(argv[2]);
        cleanup_shell();
        return rc;
    }

    /* Mode 2: painless reread / --version / script.ps */
    if (argc >= 2) {
        if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
            printf("painless %s\n", PAINLESS_VERSION);
            return 0;
        }
        if (strcmp(argv[1], "reread") == 0) {
            g_shell.interactive = false;
            int rc = painless_reload_config();
            cleanup_shell();
            return rc;
        }
        g_shell.interactive = false;
        int rc = psl_eval_file(argv[1]);
        cleanup_shell();
        return rc;
    }

    /* Mode 3: Interactive or piped stdin */
    g_shell.interactive = isatty(STDIN_FILENO);
    if (g_shell.interactive) {
        signal(SIGINT, SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
        painless_history_load();
        load_config_file();
    }

    char prompt[PATH_MAX + 64];
    while (g_shell.running) {
        painless_reap_jobs(true);
        if (g_shell.interactive) {
            build_prompt(prompt, sizeof(prompt));
        } else {
            prompt[0] = '\0';
        }

        char *line = painless_readline(prompt);
        if (!line) {
            break;
        }

        if (g_shell.interactive) {
            painless_history_add(line);
        }
        g_shell.last_status = painless_eval_line(line);
        free(line);
    }

    if (g_shell.interactive) {
        painless_history_save();
    }
    cleanup_shell();
    return g_shell.last_status;
}
