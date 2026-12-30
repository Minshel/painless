#include "painless.h"
#include "psl.h"
#include "colorfuncs.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static const char *const BUILTIN_NAMES[] = {
    "cd", "pwd", "echo", "export", "unset", "env",
    "alias", "unalias", "type", "history", "source", ".",
    "deactivate", "reread", "~~", "exec", "clear", "help", "exit", "jobs",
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

static bool has_psl_extension(const char *path) {
    if (!path) {
        return false;
    }
    size_t len = strlen(path);
    return len >= 3 && strcmp(path + len - 3, ".ps") == 0;
}

static void trim_ws_and_quotes(char *s) {
    if (!s) {
        return;
    }
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') {
        start++;
    }
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' ||
                       start[len - 1] == '\r' || start[len - 1] == '\n')) {
        start[--len] = '\0';
    }
    if (len >= 2 && ((start[0] == '"' && start[len - 1] == '"') ||
                     (start[0] == '\'' && start[len - 1] == '\''))) {
        start[len - 1] = '\0';
        start++;
        len -= 2;
    }
    if (start != s) {
        memmove(s, start, len + 1);
    }
}

static bool file_exists_path(const char *dir, const char *name) {
    char buf[PATH_MAX];
    int n = snprintf(buf, sizeof(buf), "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= sizeof(buf)) {
        return false;
    }
    return access(buf, F_OK) == 0;
}

static bool script_mentions_virtual_env(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return false;
    }
    char line[512];
    bool found = false;
    size_t seen = 0;
    while (fgets(line, sizeof(line), fp) && seen < 120) {
        seen++;
        if (strstr(line, "VIRTUAL_ENV=") || strstr(line, "VIRTUAL_ENV_PROMPT=")) {
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

static bool detect_venv_activate(const char *path, char *venv_dir, size_t venv_size,
                                 char *bin_dir, size_t bin_size) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) {
        return false;
    }
    struct stat st;
    if (stat(resolved, &st) != 0 || S_ISDIR(st.st_mode)) {
        return false;
    }

    char *slash = strrchr(resolved, '/');
    if (!slash || slash == resolved) {
        return false;
    }
    const char *base = slash + 1;
    if (strcmp(base, "activate") != 0 && strcmp(base, "activate.sh") != 0) {
        return false;
    }

    *slash = '\0';
    char *parent_slash = strrchr(resolved, '/');
    if (!parent_slash) {
        return false;
    }

    char bin_buf[PATH_MAX];
    snprintf(bin_buf, sizeof(bin_buf), "%s", resolved);

    char venv_buf[PATH_MAX];
    if (parent_slash == resolved) {
        snprintf(venv_buf, sizeof(venv_buf), "/");
    } else {
        *parent_slash = '\0';
        snprintf(venv_buf, sizeof(venv_buf), "%s", resolved);
    }

    bool looks_like_venv =
        file_exists_path(venv_buf, "pyvenv.cfg") ||
        file_exists_path(bin_buf, "python") ||
        file_exists_path(bin_buf, "python3") ||
        file_exists_path(bin_buf, "python.exe") ||
        file_exists_path(bin_buf, "conda") ||
        script_mentions_virtual_env(path);

    if (!looks_like_venv) {
        return false;
    }

    snprintf(venv_dir, venv_size, "%s", venv_buf);
    snprintf(bin_dir, bin_size, "%s", bin_buf);
    return true;
}

static void read_venv_prompt(const char *venv_dir, const char *activate_path,
                             char *out, size_t out_size) {
    out[0] = '\0';

    /* Prefer prompt setting from pyvenv.cfg */
    char cfg_path[PATH_MAX];
    int n = snprintf(cfg_path, sizeof(cfg_path), "%s/pyvenv.cfg", venv_dir);
    if (n > 0 && (size_t)n < sizeof(cfg_path)) {
        FILE *fp = fopen(cfg_path, "r");
        if (fp) {
            char line[512];
            while (fgets(line, sizeof(line), fp)) {
                char *p = line;
                while (*p == ' ' || *p == '\t') p++;
                if (strncmp(p, "prompt", 6) == 0) {
                    p += 6;
                    while (*p == ' ' || *p == '\t') p++;
                    if (*p == '=') {
                        p++;
                        trim_ws_and_quotes(p);
                        if (*p) {
                            snprintf(out, out_size, "%s", p);
                            fclose(fp);
                            return;
                        }
                    }
                }
            }
            fclose(fp);
        }
    }

    /* Fall back to VIRTUAL_ENV_PROMPT assignment in the activate script */
    FILE *fp = fopen(activate_path, "r");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "export ", 7) == 0) {
                p += 7;
                while (*p == ' ' || *p == '\t') p++;
            }
            if (strncmp(p, "VIRTUAL_ENV_PROMPT=", 19) == 0) {
                p += 19;
                trim_ws_and_quotes(p);
                if (*p && !strchr(p, '$')) {
                    snprintf(out, out_size, "%s", p);
                    fclose(fp);
                    return;
                }
            }
        }
        fclose(fp);
    }

    /* Final fallback: basename of venv directory */
    const char *base = strrchr(venv_dir, '/');
    if (base && base[1] != '\0') {
        snprintf(out, out_size, "%s", base + 1);
    } else {
        snprintf(out, out_size, "%s", venv_dir);
    }
}

static bool is_venv_active(void) {
    return getenv("VIRTUAL_ENV") != NULL ||
           getenv("_OLD_VIRTUAL_PATH") != NULL ||
           getenv("_OLD_VIRTUAL_PYTHONHOME") != NULL ||
           getenv("_OLD_VIRTUAL_PS1") != NULL ||
           getenv("VIRTUAL_ENV_PROMPT") != NULL;
}

static int venv_deactivate(bool nondestructive) {
    if (!is_venv_active()) {
        if (nondestructive) {
            return 0;
        }
        fprintf(stderr, "deactivate: no virtual environment is currently active\n");
        return 1;
    }

    const char *old_path = getenv("_OLD_VIRTUAL_PATH");
    if (old_path) {
        setenv("PATH", old_path, 1);
        unsetenv("_OLD_VIRTUAL_PATH");
    }

    const char *old_pyhome = getenv("_OLD_VIRTUAL_PYTHONHOME");
    if (old_pyhome) {
        setenv("PYTHONHOME", old_pyhome, 1);
        unsetenv("_OLD_VIRTUAL_PYTHONHOME");
    }

    const char *old_ps1 = getenv("_OLD_VIRTUAL_PS1");
    if (old_ps1) {
        if (*old_ps1) {
            setenv("PS1", old_ps1, 1);
        } else {
            unsetenv("PS1");
        }
        unsetenv("_OLD_VIRTUAL_PS1");
    }

    unsetenv("VIRTUAL_ENV");
    unsetenv("VIRTUAL_ENV_PROMPT");
    return 0;
}

static int venv_activate(const char *venv_dir, const char *bin_dir, const char *activate_path) {
    venv_deactivate(true);

    const char *old_path = getenv("PATH");
    setenv("_OLD_VIRTUAL_PATH", old_path ? old_path : "", 1);

    size_t new_path_len = strlen(bin_dir) + (old_path && *old_path ? strlen(old_path) + 2 : 1);
    char *new_path = painless_xmalloc(new_path_len);
    if (old_path && *old_path) {
        snprintf(new_path, new_path_len, "%s:%s", bin_dir, old_path);
    } else {
        snprintf(new_path, new_path_len, "%s", bin_dir);
    }
    setenv("PATH", new_path, 1);
    free(new_path);

    setenv("VIRTUAL_ENV", venv_dir, 1);

    char prompt_name[256];
    read_venv_prompt(venv_dir, activate_path, prompt_name, sizeof(prompt_name));
    if (prompt_name[0] != '\0') {
        setenv("VIRTUAL_ENV_PROMPT", prompt_name, 1);
    }

    const char *pyhome = getenv("PYTHONHOME");
    if (pyhome && *pyhome) {
        setenv("_OLD_VIRTUAL_PYTHONHOME", pyhome, 1);
        unsetenv("PYTHONHOME");
    }

    const char *disable = getenv("VIRTUAL_ENV_DISABLE_PROMPT");
    if (!disable || !*disable) {
        const char *old_ps1 = getenv("PS1");
        setenv("_OLD_VIRTUAL_PS1", old_ps1 ? old_ps1 : "", 1);
        const char *p = prompt_name[0] ? prompt_name : "venv";
        const char *base_ps1 = old_ps1 ? old_ps1 : "";
        size_t ps1_len = strlen(p) + strlen(base_ps1) + 4;
        char *new_ps1 = painless_xmalloc(ps1_len);
        snprintf(new_ps1, ps1_len, "(%s) %s", p, base_ps1);
        setenv("PS1", new_ps1, 1);
        free(new_ps1);
    }

    return 0;
}

static bool env_key_ignored(const char *key) {
    return strcmp(key, "_") == 0 || strcmp(key, "SHLVL") == 0;
}

static int apply_env_snapshot(const char *env_path) {
    int fd = open(env_path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        close(fd);
        return 0;
    }

    size_t sz = (size_t)st.st_size;
    char *buf = painless_xmalloc(sz + 1);
    size_t total = 0;
    while (total < sz) {
        ssize_t r = read(fd, buf + total, sz - total);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        total += (size_t)r;
    }
    close(fd);
    buf[total] = '\0';

    char **new_keys = NULL;
    size_t new_count = 0, new_cap = 0;

    size_t pos = 0;
    while (pos < total) {
        char *entry = buf + pos;
        size_t elen = strlen(entry);
        pos += elen + 1;
        if (elen == 0) {
            continue;
        }
        char *eq = strchr(entry, '=');
        if (!eq || eq == entry) {
            continue;
        }
        *eq = '\0';
        const char *key = entry;
        const char *val = eq + 1;

        if (new_count == new_cap) {
            new_cap = new_cap ? new_cap * 2 : 32;
            new_keys = painless_xrealloc(new_keys, new_cap * sizeof(char *));
        }
        new_keys[new_count++] = entry;

        if (env_key_ignored(key)) {
            continue;
        }
        const char *cur = getenv(key);
        if (!cur || strcmp(cur, val) != 0) {
            setenv(key, val, 1);
        }
    }

    /* Collect removed keys before calling unsetenv */
    char **to_unset = NULL;
    size_t unset_count = 0, unset_cap = 0;
    for (char **e = environ; e && *e; e++) {
        const char *eq = strchr(*e, '=');
        if (!eq || eq == *e) {
            continue;
        }
        size_t klen = (size_t)(eq - *e);
        char *k = painless_strndup(*e, klen);
        if (env_key_ignored(k)) {
            free(k);
            continue;
        }
        bool found = false;
        for (size_t i = 0; i < new_count; i++) {
            if (strcmp(new_keys[i], k) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (unset_count == unset_cap) {
                unset_cap = unset_cap ? unset_cap * 2 : 8;
                to_unset = painless_xrealloc(to_unset, unset_cap * sizeof(char *));
            }
            to_unset[unset_count++] = k;
        } else {
            free(k);
        }
    }

    for (size_t i = 0; i < unset_count; i++) {
        unsetenv(to_unset[i]);
        free(to_unset[i]);
    }
    free(to_unset);
    free(new_keys);
    free(buf);
    return 0;
}

static int source_posix_script(const Command *cmd) {
    char resolved[PATH_MAX];
    const char *script_arg = cmd->argv[1];
    if (realpath(script_arg, resolved)) {
        script_arg = resolved;
    } else if (access(script_arg, R_OK) != 0) {
        fprintf(stderr, "%s: %s: %s\n", cmd->argv[0], cmd->argv[1], strerror(errno));
        return 1;
    }

    char tmp_path[] = "/tmp/painless_env_XXXXXX";
    int tmp_fd = mkstemp(tmp_path);
    if (tmp_fd < 0) {
        perror("source: mkstemp");
        return 1;
    }
    close(tmp_fd);

    static const char *wrapper =
        "painless_src=\"$1\"\n"
        "painless_out=\"$2\"\n"
        "shift 2\n"
        ". \"$painless_src\" \"$@\"\n"
        "painless_rc=$?\n"
        "env -0 > \"$painless_out\" 2>/dev/null || true\n"
        "exit \"$painless_rc\"\n";

    pid_t pid = fork();
    if (pid < 0) {
        perror("source: fork");
        unlink(tmp_path);
        return 1;
    }
    if (pid == 0) {
        size_t extra_args = cmd->argc > 2 ? cmd->argc - 2 : 0;
        char **sargv = painless_xmalloc((extra_args + 7) * sizeof(char *));
        size_t k = 0;
        sargv[k++] = "/bin/sh";
        sargv[k++] = "-c";
        sargv[k++] = (char *)wrapper;
        sargv[k++] = "painless_source";
        sargv[k++] = (char *)script_arg;
        sargv[k++] = tmp_path;
        for (size_t i = 2; i < cmd->argc; i++) {
            sargv[k++] = cmd->argv[i];
        }
        sargv[k] = NULL;
        execv("/bin/sh", sargv);
        fprintf(stderr, "source: /bin/sh: %s\n", strerror(errno));
        _exit(127);
    }

    int wstatus = 0;
    while (waitpid(pid, &wstatus, 0) < 0) {
        if (errno == EINTR) continue;
        unlink(tmp_path);
        return 1;
    }

    apply_env_snapshot(tmp_path);
    unlink(tmp_path);

    if (WIFEXITED(wstatus)) return WEXITSTATUS(wstatus);
    if (WIFSIGNALED(wstatus)) return 128 + WTERMSIG(wstatus);
    return 1;
}

static int builtin_source(const Command *cmd) {
    if (cmd->argc < 2) {
        fprintf(stderr, "%s: filename argument required\n", cmd->argv[0]);
        return 1;
    }
    const char *path = cmd->argv[1];
    if (has_psl_extension(path)) {
        return psl_eval_file(path);
    }

    char venv_dir[PATH_MAX];
    char bin_dir[PATH_MAX];
    if (detect_venv_activate(path, venv_dir, sizeof(venv_dir), bin_dir, sizeof(bin_dir))) {
        return venv_activate(venv_dir, bin_dir, path);
    }

    return source_posix_script(cmd);
}

static int builtin_deactivate(const Command *cmd) {
    bool nondestructive = (cmd->argc >= 2 && strcmp(cmd->argv[1], "nondestructive") == 0);
    return venv_deactivate(nondestructive);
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
        printf("  \033[1;32msource / . FILE\033[0m   Execute a PSL script, venv activate, or shell script\n");
        printf("  \033[1;32mdeactivate\033[0m        Deactivate the active virtual environment\n");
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
    printf("  source / . FILE   Execute a PSL script, venv activate, or shell script\n");
    printf("  deactivate        Deactivate the active virtual environment\n");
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
    if (cmd->argc == 1 && is_venv_active()) {
        return venv_deactivate(false);
    }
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
    if (strcmp(name, "deactivate") == 0) return builtin_deactivate(cmd);
    if (strcmp(name, "reread") == 0)  return builtin_reread();
    if (strcmp(name, "~~") == 0)      return builtin_self(cmd);
    if (strcmp(name, "exec") == 0)    return builtin_exec_psl(cmd);
    if (strcmp(name, "clear") == 0)   return builtin_clear();
    if (strcmp(name, "help") == 0)    return builtin_help();
    if (strcmp(name, "exit") == 0)    return builtin_exit(cmd);
    return 127;
}
