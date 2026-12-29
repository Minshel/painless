#include "painless.h"
#include "psl.h"

#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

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
};

void *painless_xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "psl: out of memory\n");
        exit(1);
    }
    return p;
}

void *painless_xrealloc(void *ptr, size_t n) {
    void *p = realloc(ptr, n ? n : 1);
    if (!p) {
        fprintf(stderr, "psl: out of memory\n");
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
    (void)announce;
    int wstatus = 0;
    while (waitpid(-1, &wstatus, WNOHANG) > 0) {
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
    return psl_eval_file(path);
}

int painless_reload_config(void) {
    char *path = painless_config_path();
    if (!path) {
        fprintf(stderr, "psl: neither USER_HOME nor HOME is set\n");
        return 1;
    }
    psl_reset_env();
    int rc = psl_eval_file(path);
    free(path);
    return rc;
}

static void print_usage(void) {
    printf("Usage:\n");
    printf("  psl <script.ps>        Run a Painless Script Language (PSL) file\n");
    printf("  psl -sh <script.ps>    Convert a PSL script to POSIX sh\n");
    printf("  psl --version          Show version\n");
}

int main(int argc, char **argv) {
    /* Enable UTF-8 locale for Cyrillic and all Unicode languages */
    setlocale(LC_ALL, "");

    if (argc < 2) {
        print_usage();
        return 1;
    }
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
        printf("psl (painless) %s\n", PAINLESS_VERSION);
        return 0;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(argv[1], "-sh") == 0) {
        if (argc < 3) {
            fprintf(stderr, "psl: missing script file after -sh\n");
            return 1;
        }
        return psl_transpile_to_sh_file(argv[2]);
    }

    int rc = psl_eval_file(argv[1]);
    psl_reset_env();
    painless_aliases_free();
    free(g_shell.jobs);
    return rc;
}
