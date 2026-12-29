#include "painless.h"
#include "psl.h"
#include "colorfuncs.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static const char *const BUILTIN_NAMES[] = {
    "cd", "pwd", "echo", "export", "unset", "env",
    "alias", "unalias", "type", "history", "source", ".",
    "reread", "~~", "exec", "clear", "help", "exit", "jobs",
    NULL
};

bool painless_is_builtin(const char *name) {
    if (!name) {
        return false;
    }
    for (size_t i = 0; BUILTIN_NAMES[i] != NULL; i++) {
        if (strcmp(name, BUILTIN_NAMES[i]) == 0) {
            return true;
        }
    }
    return false;
}

const char *painless_alias_get(const char *name) {
    if (!name) {
        return NULL;
    }
    for (size_t i = 0; i < g_shell.alias_count; i++) {
        if (strcmp(g_shell.aliases[i].name, name) == 0) {
            return g_shell.aliases[i].value;
        }
    }
    return NULL;
}

void painless_alias_set(const char *name, const char *value) {
    for (size_t i = 0; i < g_shell.alias_count; i++) {
        if (strcmp(g_shell.aliases[i].name, name) == 0) {
            free(g_shell.aliases[i].value);
            g_shell.aliases[i].value = painless_strdup(value);
            return;
        }
    }
    if (g_shell.alias_count == g_shell.alias_cap) {
        g_shell.alias_cap = g_shell.alias_cap ? g_shell.alias_cap * 2 : 8;
        g_shell.aliases = painless_xrealloc(g_shell.aliases, g_shell.alias_cap * sizeof(Alias));
    }
    g_shell.aliases[g_shell.alias_count].name = painless_strdup(name);
    g_shell.aliases[g_shell.alias_count].value = painless_strdup(value);
    g_shell.alias_count++;
}

bool painless_alias_remove(const char *name) {
    for (size_t i = 0; i < g_shell.alias_count; i++) {
        if (strcmp(g_shell.aliases[i].name, name) == 0) {
            free(g_shell.aliases[i].name);
            free(g_shell.aliases[i].value);
            for (size_t j = i + 1; j < g_shell.alias_count; j++) {
                g_shell.aliases[j - 1] = g_shell.aliases[j];
            }
            g_shell.alias_count--;
            return true;
        }
    }
    return false;
}

void painless_aliases_free(void) {
    for (size_t i = 0; i < g_shell.alias_count; i++) {
        free(g_shell.aliases[i].name);
        free(g_shell.aliases[i].value);
    }
    free(g_shell.aliases);
    g_shell.aliases = NULL;
    g_shell.alias_count = 0;
    g_shell.alias_cap = 0;
}

static char *find_in_path(const char *cmd) {
    if (!cmd || !*cmd) {
        return NULL;
    }
    if (strchr(cmd, '/')) {
        if (access(cmd, X_OK) == 0) {
            return painless_strdup(cmd);
        }
        return NULL;
    }
    const char *path = getenv("PATH");
    if (!path) {
        return NULL;
    }
    char *copy = painless_strdup(path);
    char *save = NULL;
    for (char *dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
        size_t len = strlen(dir) + strlen(cmd) + 2;
        char *full = painless_xmalloc(len);
        snprintf(full, len, "%s/%s", dir, cmd);
        if (access(full, X_OK) == 0) {
            free(copy);
            return full;
        }
        free(full);
    }
    free(copy);
    return NULL;
}

static int builtin_cd(const Command *cmd) {
    const char *target = NULL;
    bool print_dir = false;

    if (cmd->argc < 2) {
        target = getenv("HOME");
        if (!target) {
            fprintf(stderr, "cd: HOME not set\n");
            return 1;
        }
    } else if (strcmp(cmd->argv[1], "-") == 0) {
        target = getenv("OLDPWD");
        if (!target) {
            fprintf(stderr, "cd: OLDPWD not set\n");
            return 1;
        }
        print_dir = true;
    } else {
        target = cmd->argv[1];
    }

    char oldpwd[PATH_MAX];
    bool have_old = (getcwd(oldpwd, sizeof(oldpwd)) != NULL);

    if (chdir(target) != 0) {
        fprintf(stderr, "cd: %s: %s\n", target, strerror(errno));
        return 1;
    }

    if (have_old) {
        setenv("OLDPWD", oldpwd, 1);
    }
    char newpwd[PATH_MAX];
    if (getcwd(newpwd, sizeof(newpwd)) != NULL) {
        setenv("PWD", newpwd, 1);
        if (print_dir) {
            printf("%s\n", newpwd);
        }
    }
    return 0;
}

static void print_colored_env_entry(const char *prefix, const char *entry) {
    const char *eq = strchr(entry, '=');
    if (prefix) {
        printf("\033[1;35m%s\033[0m ", prefix);
    }
    if (eq) {
        printf("\033[1;36m%.*s\033[0m\033[90m=\033[0m\033[32m%s\033[0m\n",
               (int)(eq - entry), entry, eq + 1);
    } else {
        printf("\033[1;36m%s\033[0m\n", entry);
    }
}

static int builtin_pwd(void) {
    char buf[PATH_MAX];
    if (getcwd(buf, sizeof(buf)) == NULL) {
        perror("pwd");
        return 1;
    }
    if (colorfuncs_active()) {
        const char *last_slash = strrchr(buf, '/');
        if (last_slash && last_slash[1] != '\0') {
            for (const char *p = buf; p <= last_slash; p++) {
                if (*p == '/') {
                    fputs("\033[90m/\033[0m", stdout);
                } else {
                    fputs("\033[34m", stdout);
                    while (p < last_slash && *p != '/') {
                        putchar(*p++);
                    }
                    fputs("\033[0m", stdout);
                    p--;
                }
            }
            printf("\033[1;36m%s\033[0m\n", last_slash + 1);
        } else {
            printf("\033[1;36m%s\033[0m\n", buf);
        }
    } else {
        printf("%s\n", buf);
    }
    return 0;
}

static int builtin_echo(const Command *cmd) {
    bool newline = true;
    size_t i = 1;
    if (i < cmd->argc && strcmp(cmd->argv[i], "-n") == 0) {
        newline = false;
        i++;
    }
    for (; i < cmd->argc; i++) {
        if (i > (newline ? 1 : 2)) {
            putchar(' ');
        }
        fputs(cmd->argv[i], stdout);
    }
    if (newline) {
        putchar('\n');
    }
    fflush(stdout);
    return 0;
}

static int builtin_export(const Command *cmd) {
    if (cmd->argc < 2) {
        bool colored = colorfuncs_active();
        for (char **e = environ; e && *e; e++) {
            if (colored) {
                print_colored_env_entry("export", *e);
            } else {
                printf("export %s\n", *e);
            }
        }
        return 0;
    }
    int status = 0;
    for (size_t i = 1; i < cmd->argc; i++) {
        const char *arg = cmd->argv[i];
        const char *eq = strchr(arg, '=');
        if (eq) {
            char *name = painless_strndup(arg, (size_t)(eq - arg));
            if (*name == '\0' || setenv(name, eq + 1, 1) != 0) {
                fprintf(stderr, "export: invalid identifier '%s'\n", arg);
                status = 1;
            }
            free(name);
        } else {
            const char *val = getenv(arg);
            if (val) {
                setenv(arg, val, 1);
            }
        }
    }
    return status;
}

static int builtin_unset(const Command *cmd) {
    int status = 0;
    for (size_t i = 1; i < cmd->argc; i++) {
        if (unsetenv(cmd->argv[i]) != 0) {
            fprintf(stderr, "unset: '%s': %s\n", cmd->argv[i], strerror(errno));
            status = 1;
        }
    }
    return status;
}

static int builtin_env(void) {
    bool colored = colorfuncs_active();
    for (char **e = environ; e && *e; e++) {
        if (colored) {
            print_colored_env_entry(NULL, *e);
        } else {
            puts(*e);
        }
    }
    return 0;
}

static int builtin_alias(const Command *cmd) {
    bool colored = colorfuncs_active();
    if (cmd->argc < 2) {
        for (size_t i = 0; i < g_shell.alias_count; i++) {
            if (colored) {
                printf("\033[1;35malias\033[0m \033[1;33m%s\033[0m\033[90m=\033[0m\033[32m'%s'\033[0m\n",
                       g_shell.aliases[i].name, g_shell.aliases[i].value);
            } else {
                printf("alias %s='%s'\n", g_shell.aliases[i].name, g_shell.aliases[i].value);
            }
        }
        psl_list_alias_funcs();
        return 0;
    }
    int status = 0;
    for (size_t i = 1; i < cmd->argc; i++) {
        const char *arg = cmd->argv[i];
        const char *eq = strchr(arg, '=');
        if (eq) {
            char *name = painless_strndup(arg, (size_t)(eq - arg));
            painless_alias_set(name, eq + 1);
            free(name);
        } else {
            const char *val = painless_alias_get(arg);
            if (val) {
                if (colored) {
                    printf("\033[1;35malias\033[0m \033[1;33m%s\033[0m\033[90m=\033[0m\033[32m'%s'\033[0m\n",
                           arg, val);
                } else {
                    printf("alias %s='%s'\n", arg, val);
                }
            } else {
                fprintf(stderr, "alias: %s: not found\n", arg);
                status = 1;
            }
        }
    }
    return status;
}

static int builtin_unalias(const Command *cmd) {
    if (cmd->argc < 2) {
        fprintf(stderr, "unalias: usage: unalias name [...]\n");
        return 1;
    }
    int status = 0;
    for (size_t i = 1; i < cmd->argc; i++) {
        if (!painless_alias_remove(cmd->argv[i])) {
            fprintf(stderr, "unalias: %s: not found\n", cmd->argv[i]);
            status = 1;
        }
    }
    return status;
}

static int builtin_type(const Command *cmd) {
    if (cmd->argc < 2) {
        fprintf(stderr, "type: usage: type name [...]\n");
        return 1;
    }
    bool colored = colorfuncs_active();
    int status = 0;
    for (size_t i = 1; i < cmd->argc; i++) {
        const char *name = cmd->argv[i];
        const char *al = painless_alias_get(name);
        if (al) {
            if (colored) {
                printf("\033[1;37m%s\033[0m is aliased to \033[32m`%s'\033[0m\n", name, al);
            } else {
                printf("%s is aliased to `%s'\n", name, al);
            }
        } else if (psl_has_alias_func(name)) {
            if (colored) {
                printf("\033[1;37m%s\033[0m is a \033[1;36mPSL @alias function\033[0m\n", name);
            } else {
                printf("%s is a PSL @alias function\n", name);
            }
        } else if (painless_is_builtin(name)) {
            if (colored) {
                printf("\033[1;37m%s\033[0m is a \033[1;35mpainless builtin\033[0m\n", name);
            } else {
                printf("%s is a painless builtin\n", name);
            }
        } else {
            char *path = find_in_path(name);
            if (path) {
                if (colored) {
                    printf("\033[1;37m%s\033[0m is \033[36m%s\033[0m\n", name, path);
                } else {
                    printf("%s is %s\n", name, path);
                }
                free(path);
            } else {
                fprintf(stderr, "type: %s: not found\n", name);
                status = 1;
            }
        }
    }
    return status;
}

static int builtin_history(void) {
    bool colored = colorfuncs_active();
    for (size_t i = 0; i < g_shell.history_count; i++) {
        if (colored) {
            const char *line = g_shell.history[i];
            const char *sp = strchr(line, ' ');
            if (sp) {
                printf("\033[90m%4zu\033[0m  \033[1;32m%.*s\033[0m%s\n",
                       i + 1, (int)(sp - line), line, sp);
            } else {
                printf("\033[90m%4zu\033[0m  \033[1;32m%s\033[0m\n", i + 1, line);
            }
        } else {
            printf("%4zu  %s\n", i + 1, g_shell.history[i]);
        }
    }
    return 0;
}

static int builtin_source(const Command *cmd) {
    if (cmd->argc < 2) {
        fprintf(stderr, "%s: filename argument required\n", cmd->argv[0]);
        return 1;
    }
    return psl_eval_file(cmd->argv[1]);
}

static int builtin_reread(void) {
    return painless_reload_config();
}

static int builtin_self(const Command *cmd) {
    if (cmd->argc >= 2 && strcmp(cmd->argv[1], "reread") == 0) {
        return painless_reload_config();
    }
    const char *bin = g_shell.self_path ? g_shell.self_path : "painless";
    pid_t pid = fork();
    if (pid < 0) {
        perror("~~: fork");
        return 1;
    }
    if (pid == 0) {
        char **nargv = painless_xmalloc((cmd->argc + 1) * sizeof(char *));
        nargv[0] = (char *)bin;
        for (size_t i = 1; i < cmd->argc; i++) {
            nargv[i] = cmd->argv[i];
        }
        nargv[cmd->argc] = NULL;
        execv(bin, nargv);
        execvp(bin, nargv);
        fprintf(stderr, "~~: %s: %s\n", bin, strerror(errno));
        _exit(127);
    }
    int wstatus = 0;
    while (waitpid(pid, &wstatus, 0) < 0) {
        if (errno == EINTR) continue;
        return 1;
    }
    if (WIFEXITED(wstatus)) return WEXITSTATUS(wstatus);
    if (WIFSIGNALED(wstatus)) return 128 + WTERMSIG(wstatus);
    return 1;
}

static int builtin_exec_psl(const Command *cmd) {
    if (cmd->argc < 2) {
        fprintf(stderr, "exec: usage: exec [-sh] <script.ps>\n");
        return 1;
    }
    if (strcmp(cmd->argv[1], "-v") == 0 || strcmp(cmd->argv[1], "--version") == 0) {
        printf("psl (painless) %s\n", PAINLESS_VERSION);
        return 0;
    }
    if (strcmp(cmd->argv[1], "-sh") == 0) {
        if (cmd->argc < 3) {
            fprintf(stderr, "exec: missing script file after -sh\n");
            return 1;
        }
        return psl_transpile_to_sh_file(cmd->argv[2]);
    }
    return psl_eval_file(cmd->argv[1]);
}

static int builtin_jobs(void) {
    painless_reap_jobs(false);
    bool colored = colorfuncs_active();
    for (size_t i = 0; i < g_shell.job_count; i++) {
        if (colored) {
            printf("\033[1;33m[%d]\033[0m  \033[1;32mrunning\033[0m  \033[90m(pid %ld)\033[0m  %s\n",
                   g_shell.jobs[i].id,
                   (long)g_shell.jobs[i].pid,
                   g_shell.jobs[i].cmd ? g_shell.jobs[i].cmd : "");
        } else {
            printf("[%d]  running  (pid %ld)  %s\n",
                   g_shell.jobs[i].id,
                   (long)g_shell.jobs[i].pid,
                   g_shell.jobs[i].cmd ? g_shell.jobs[i].cmd : "");
        }
    }
    return 0;
}

static int builtin_clear(void) {
    fputs("\033[H\033[2J\033[3J", stdout);
    fflush(stdout);
    return 0;
}

static int builtin_help(void) {
    if (colorfuncs_active()) {
        printf("\033[1;36mpainless %s\033[0m - a lightweight Linux shell written in C\n\n", PAINLESS_VERSION);
        printf("\033[1;33mBuiltins:\033[0m\n");
        printf("  \033[1;32mcd [dir|-]\033[0m        Change directory\n");
        printf("  \033[1;32mpwd\033[0m               Print working directory\n");
        printf("  \033[1;32mecho [-n] ...\033[0m     Print arguments\n");
        printf("  \033[1;32mexport [K[=V]]\033[0m    Set or list environment variables\n");
        printf("  \033[1;32munset K ...\033[0m       Unset environment variables\n");
        printf("  \033[1;32menv\033[0m               Print environment\n");
        printf("  \033[1;32malias [K[=V]]\033[0m     Define or list aliases\n");
        printf("  \033[1;32munalias K ...\033[0m     Remove aliases\n");
        printf("  \033[1;32mtype NAME ...\033[0m     Describe how a command is resolved\n");
        printf("  \033[1;32mhistory\033[0m           Show command history\n");
        printf("  \033[1;32mjobs\033[0m              List background jobs\n");
        printf("  \033[1;32msource / . FILE\033[0m   Execute a PSL script file\n");
        printf("  \033[1;32mexec [-sh] FILE\033[0m   Run or transpile a PSL script (psl alias)\n");
        printf("  \033[1;32m~~ [ARGS...]\033[0m      Invoke this painless binary (e.g. ~~ -v, ~~ reread)\n");
        printf("  \033[1;32mreread\033[0m            Reload $USER_HOME/.painfile.ps\n");
        printf("  \033[1;32mclear\033[0m             Clear the terminal\n");
        printf("  \033[1;32mhelp\033[0m              Show this help\n");
        printf("  \033[1;32mexit [CODE]\033[0m       Exit painless\n\n");
        printf("\033[1;33mOperators:\033[0m  |   <   >   >>   2>   2>>   ;   &&   ||   &\n");
        printf("\033[1;33mExpansion:\033[0m  $VAR  ${VAR}  $?  $$  ~  '...'  \"...\"  \\x\n");
        printf("\033[1;33mShortcuts:\033[0m  Arrows, Home/End, Ctrl-A/E/K/U/W/L/C/D, Tab\n");
        return 0;
    }
    printf("painless %s - a lightweight Linux shell written in C\n\n", PAINLESS_VERSION);
    printf("Builtins:\n");
    printf("  cd [dir|-]        Change directory\n");
    printf("  pwd               Print working directory\n");
    printf("  echo [-n] ...     Print arguments\n");
    printf("  export [K[=V]]    Set or list environment variables\n");
    printf("  unset K ...       Unset environment variables\n");
    printf("  env               Print environment\n");
    printf("  alias [K[=V]]     Define or list aliases\n");
    printf("  unalias K ...     Remove aliases\n");
    printf("  type NAME ...     Describe how a command is resolved\n");
    printf("  history           Show command history\n");
    printf("  jobs              List background jobs\n");
    printf("  source / . FILE   Execute a PSL script file\n");
    printf("  exec [-sh] FILE   Run or transpile a PSL script (psl alias)\n");
    printf("  ~~ [ARGS...]      Invoke this painless binary (e.g. ~~ -v, ~~ reread)\n");
    printf("  reread            Reload $USER_HOME/.painfile.ps\n");
    printf("  clear             Clear the terminal\n");
    printf("  help              Show this help\n");
    printf("  exit [CODE]       Exit painless\n\n");
    printf("Operators:  |   <   >   >>   2>   2>>   ;   &&   ||   &\n");
    printf("Expansion:  $VAR  ${VAR}  $?  $$  ~  '...'  \"...\"  \\x\n");
    printf("Shortcuts:  Arrows, Home/End, Ctrl-A/E/K/U/W/L/C/D, Tab\n");
    return 0;
}

static int builtin_exit(const Command *cmd) {
    int code = g_shell.last_status;
    if (cmd->argc >= 2) {
        char *end = NULL;
        long val = strtol(cmd->argv[1], &end, 10);
        if (end && *end == '\0') {
            code = (int)(val & 0xFF);
        } else {
            fprintf(stderr, "exit: %s: numeric argument required\n", cmd->argv[1]);
            code = 2;
        }
    }
    g_shell.running = false;
    return code;
}

int painless_run_builtin(const Command *cmd) {
    if (!cmd || cmd->argc == 0) {
        return 0;
    }
    const char *name = cmd->argv[0];
    if (strcmp(name, "cd") == 0)      return builtin_cd(cmd);
    if (strcmp(name, "pwd") == 0)     return builtin_pwd();
    if (strcmp(name, "echo") == 0)    return builtin_echo(cmd);
    if (strcmp(name, "export") == 0)  return builtin_export(cmd);
    if (strcmp(name, "unset") == 0)   return builtin_unset(cmd);
    if (strcmp(name, "env") == 0)     return builtin_env();
    if (strcmp(name, "alias") == 0)   return builtin_alias(cmd);
    if (strcmp(name, "unalias") == 0) return builtin_unalias(cmd);
    if (strcmp(name, "type") == 0)    return builtin_type(cmd);
    if (strcmp(name, "history") == 0) return builtin_history();
    if (strcmp(name, "jobs") == 0)    return builtin_jobs();
    if (strcmp(name, "source") == 0 || strcmp(name, ".") == 0) return builtin_source(cmd);
    if (strcmp(name, "reread") == 0)  return builtin_reread();
    if (strcmp(name, "~~") == 0)      return builtin_self(cmd);
    if (strcmp(name, "exec") == 0)    return builtin_exec_psl(cmd);
    if (strcmp(name, "clear") == 0)   return builtin_clear();
    if (strcmp(name, "help") == 0)    return builtin_help();
    if (strcmp(name, "exit") == 0)    return builtin_exit(cmd);
    return 127;
}
