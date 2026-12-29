#ifndef SYNTAX_H
#define SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef enum {
    LANG_PLAIN = 0,
    LANG_C,
    LANG_CPP,
    LANG_PSL,
    LANG_PYTHON,
    LANG_RUST,
    LANG_GO,
    LANG_JS,
    LANG_JAVA,
    LANG_ZIG,
    LANG_LUA,
    LANG_RUBY,
    LANG_PHP,
    LANG_SHELL,
    LANG_SQL,
    LANG_HTML,
    LANG_CSS,
    LANG_JSON,
    LANG_YAML,
    LANG_TOML,
    LANG_MARKDOWN,
    LANG_MAKEFILE,
    LANG_DIFF,
    LANG_DOCKERFILE,
    LANG_ASM,
    LANG_PERL,
    LANG_SWIFT,
    LANG_HASKELL,
    LANG_NIX,
    LANG_LOG
} SyntaxLang;

typedef struct {
    SyntaxLang lang;
    SyntaxLang md_fence_lang;
    bool       in_block_comment;
    bool       in_triple_dquote;
    bool       in_triple_squote;
    bool       in_backtick_str;
    bool       in_md_fence;
    bool       in_html_tag;
} SyntaxState;

void       syntax_state_init(SyntaxState *st, SyntaxLang lang);
SyntaxLang syntax_detect_filename(const char *path);
SyntaxLang syntax_detect_content(const char *first_line, size_t len);
SyntaxLang syntax_lang_from_name(const char *name);
void       syntax_highlight_line(SyntaxState *st, const char *line, size_t len,
                                 bool show_tabs, FILE *out);

#endif /* SYNTAX_H */
