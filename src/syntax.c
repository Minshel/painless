#include "syntax.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

/* ANSI color palette */
#define C_RESET     "\033[0m"
#define C_COMMENT   "\033[90m"
#define C_KEYWORD   "\033[1;35m"
#define C_TYPE      "\033[36m"
#define C_STRING    "\033[32m"
#define C_ESCAPE    "\033[1;33m"
#define C_NUMBER    "\033[33m"
#define C_FUNC      "\033[1;34m"
#define C_PREPROC   "\033[1;36m"
#define C_CONST     "\033[1;31m"
#define C_VAR       "\033[96m"
#define C_TAG       "\033[1;34m"
#define C_ATTR      "\033[33m"
#define C_HEADING   "\033[1;36m"
#define C_BOLD      "\033[1m"
#define C_DIM       "\033[2m"
#define C_DIFF_ADD  "\033[32m"
#define C_DIFF_DEL  "\033[31m"
#define C_DIFF_HUNK "\033[1;36m"
#define C_DIFF_HDR  "\033[1;33m"
#define C_ERR       "\033[1;31m"
#define C_WARN      "\033[1;33m"
#define C_OK        "\033[1;32m"

/* Emit a single byte, optionally visualizing tabs while preserving active color */
static void emit_ch(char ch, bool show_tabs, const char *active_color, FILE *out) {
    if (show_tabs && ch == '\t') {
        fputs(C_COMMENT "^I" C_RESET, out);
        if (active_color) {
            fputs(active_color, out);
        }
    } else {
        fputc((unsigned char)ch, out);
    }
}

static void emit_span(const char *s, size_t n, const char *color,
                      bool show_tabs, FILE *out) {
    if (n == 0) {
        return;
    }
    if (color) {
        fputs(color, out);
    }
    for (size_t i = 0; i < n; i++) {
        emit_ch(s[i], show_tabs, color, out);
    }
    if (color) {
        fputs(C_RESET, out);
    }
}

static bool is_ident_start(unsigned char c) {
    return isalpha(c) || c == '_';
}

static bool is_ident_char(unsigned char c) {
    return isalnum(c) || c == '_';
}

static bool word_in_list(const char *w, size_t len, const char *const *list, bool icase) {
    if (!list) {
        return false;
    }
    for (size_t i = 0; list[i] != NULL; i++) {
        if (strlen(list[i]) != len) {
            continue;
        }
        if (icase) {
            if (strncasecmp(w, list[i], len) == 0) {
                return true;
            }
        } else {
            if (memcmp(w, list[i], len) == 0) {
                return true;
            }
        }
    }
    return false;
}

static bool is_all_caps_const(const char *w, size_t len) {
    if (len < 2) {
        return false;
    }
    bool has_alpha = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)w[i];
        if (isupper(c)) {
            has_alpha = true;
        } else if (!isdigit(c) && c != '_') {
            return false;
        }
    }
    return has_alpha;
}

/* ---------- Keyword / Type / Constant Tables ---------- */

static const char *const KW_C[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else",
    "enum", "extern", "for", "goto", "if", "inline", "register", "restrict",
    "return", "sizeof", "static", "struct", "switch", "typedef", "union",
    "volatile", "while", "_Alignas", "_Alignof", "_Atomic", "_Generic",
    "_Noreturn", "_Static_assert", "_Thread_local", NULL
};
static const char *const TY_C[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed",
    "unsigned", "bool", "_Bool", "size_t", "ssize_t", "ptrdiff_t", "intptr_t",
    "uintptr_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t",
    "uint16_t", "uint32_t", "uint64_t", "pid_t", "uid_t", "gid_t", "mode_t",
    "off_t", "time_t", "FILE", "DIR", "wchar_t", "mbstate_t", NULL
};
static const char *const CO_C[] = {
    "true", "false", "NULL", "EOF", "stdin", "stdout", "stderr", NULL
};

static const char *const KW_CPP[] = {
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor",
    "break", "case", "catch", "class", "co_await", "co_return", "co_yield",
    "compl", "concept", "const", "consteval", "constexpr", "constinit",
    "const_cast", "continue", "decltype", "default", "delete", "do",
    "dynamic_cast", "else", "enum", "explicit", "export", "extern", "final",
    "for", "friend", "goto", "if", "inline", "mutable", "namespace", "new",
    "noexcept", "not", "not_eq", "operator", "or", "or_eq", "override",
    "private", "protected", "public", "register", "reinterpret_cast",
    "requires", "return", "sizeof", "static", "static_assert", "static_cast",
    "struct", "switch", "template", "this", "thread_local", "throw", "try",
    "typedef", "typeid", "typename", "union", "using", "virtual", "volatile",
    "while", "xor", "xor_eq", NULL
};
static const char *const TY_CPP[] = {
    "void", "bool", "char", "char8_t", "char16_t", "char32_t", "wchar_t",
    "short", "int", "long", "float", "double", "signed", "unsigned",
    "size_t", "ssize_t", "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "string", "string_view",
    "vector", "map", "unordered_map", "set", "optional", "variant", "span",
    "unique_ptr", "shared_ptr", "pair", "tuple", "array", NULL
};
static const char *const CO_CPP[] = {
    "true", "false", "nullptr", "NULL", "EOF", NULL
};

static const char *const KW_PSL[] = {
    "const", "var", "function", "disable", "if", "else", "for", "return",
    "break", "continue", "env_var", NULL
};
static const char *const TY_PSL[] = {
    "int", "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "bool",
    "str", "string", "void", NULL
};
static const char *const CO_PSL[] = {
    "true", "false", "null", NULL
};

static const char *const KW_PYTHON[] = {
    "and", "as", "assert", "async", "await", "break", "class", "continue",
    "def", "del", "elif", "else", "except", "finally", "for", "from",
    "global", "if", "import", "in", "is", "lambda", "match", "case",
    "nonlocal", "not", "or", "pass", "raise", "return", "try", "while",
    "with", "yield", NULL
};
static const char *const TY_PYTHON[] = {
    "int", "float", "str", "bool", "bytes", "list", "dict", "set", "tuple",
    "frozenset", "object", "type", "range", "complex", "Any", "Optional",
    "Union", "List", "Dict", "Tuple", "Set", "Callable", "Sequence", NULL
};
static const char *const CO_PYTHON[] = {
    "True", "False", "None", "self", "cls", "NotImplemented", "Ellipsis", NULL
};

static const char *const KW_RUST[] = {
    "as", "async", "await", "break", "const", "continue", "crate", "dyn",
    "else", "enum", "extern", "fn", "for", "if", "impl", "in", "let",
    "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self",
    "Self", "static", "struct", "super", "trait", "type", "unsafe", "use",
    "where", "while", NULL
};
static const char *const TY_RUST[] = {
    "bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize",
    "u8", "u16", "u32", "u64", "u128", "usize", "f32", "f64", "String",
    "Vec", "Option", "Result", "Box", "Rc", "Arc", "HashMap", "HashSet",
    "BTreeMap", "Path", "PathBuf", "Slice", NULL
};
static const char *const CO_RUST[] = {
    "true", "false", "Some", "None", "Ok", "Err", NULL
};

static const char *const KW_GO[] = {
    "break", "case", "chan", "const", "continue", "default", "defer", "else",
    "fallthrough", "for", "func", "go", "goto", "if", "import", "interface",
    "map", "package", "range", "return", "select", "struct", "switch",
    "type", "var", NULL
};
static const char *const TY_GO[] = {
    "any", "bool", "byte", "comparable", "complex64", "complex128", "error",
    "float32", "float64", "int", "int8", "int16", "int32", "int64", "rune",
    "string", "uint", "uint8", "uint16", "uint32", "uint64", "uintptr", NULL
};
static const char *const CO_GO[] = {
    "true", "false", "iota", "nil", NULL
};

static const char *const KW_JS[] = {
    "abstract", "as", "async", "await", "break", "case", "catch", "class",
    "const", "continue", "debugger", "declare", "default", "delete", "do",
    "else", "enum", "export", "extends", "finally", "for", "from", "function",
    "get", "if", "implements", "import", "in", "instanceof", "interface",
    "is", "keyof", "let", "module", "namespace", "new", "of", "override",
    "package", "private", "protected", "public", "readonly", "return", "set",
    "static", "super", "switch", "this", "throw", "try", "type", "typeof",
    "var", "void", "while", "with", "yield", NULL
};
static const char *const TY_JS[] = {
    "any", "bigint", "boolean", "never", "number", "object", "string",
    "symbol", "unknown", "Array", "Map", "Set", "Promise", "Record",
    "Partial", "Required", "Readonly", "Date", "RegExp", "Error", "Buffer",
    "Uint8Array", "Int32Array", "HTMLElement", NULL
};
static const char *const CO_JS[] = {
    "true", "false", "null", "undefined", "NaN", "Infinity", "globalThis",
    "console", "window", "document", "process", NULL
};

static const char *const KW_JAVA[] = {
    "abstract", "as", "assert", "async", "await", "base", "break", "case",
    "catch", "checked", "class", "const", "continue", "data", "default",
    "delegate", "do", "else", "enum", "event", "explicit", "extends",
    "extern", "final", "finally", "fixed", "for", "foreach", "fun", "goto",
    "if", "implements", "implicit", "import", "in", "init", "inner",
    "instanceof", "interface", "internal", "is", "lateinit", "lock",
    "namespace", "native", "new", "object", "open", "operator", "out",
    "override", "package", "params", "partial", "private", "protected",
    "public", "readonly", "record", "ref", "return", "sealed", "sizeof",
    "stackalloc", "static", "strictfp", "struct", "super", "suspend",
    "switch", "synchronized", "this", "throw", "throws", "transient", "try",
    "typeof", "unchecked", "unsafe", "using", "val", "var", "virtual",
    "volatile", "when", "where", "while", "yield", NULL
};
static const char *const TY_JAVA[] = {
    "boolean", "bool", "byte", "char", "decimal", "double", "float", "int",
    "long", "sbyte", "short", "uint", "ulong", "ushort", "void", "String",
    "Object", "Integer", "Long", "Double", "Float", "Boolean", "List", "Map",
    "Set", "Optional", "Int", "Unit", "Any", "Nothing", "Array", NULL
};
static const char *const CO_JAVA[] = {
    "true", "false", "null", NULL
};

static const char *const KW_ZIG[] = {
    "addrspace", "align", "allowzero", "and", "anyframe", "anytype", "asm",
    "async", "await", "break", "callconv", "catch", "comptime", "const",
    "continue", "defer", "else", "enum", "errdefer", "error", "export",
    "extern", "fn", "for", "if", "inline", "linksection", "noalias",
    "noinline", "nosuspend", "opaque", "or", "orelse", "packed", "pub",
    "resume", "return", "struct", "suspend", "switch", "test", "threadlocal",
    "try", "union", "unreachable", "usingnamespace", "var", "volatile",
    "while", NULL
};
static const char *const TY_ZIG[] = {
    "bool", "void", "noreturn", "type", "anyerror", "comptime_int",
    "comptime_float", "usize", "isize", "u8", "u16", "u32", "u64", "u128",
    "i8", "i16", "i32", "i64", "i128", "f16", "f32", "f64", "f128",
    "c_char", "c_short", "c_ushort", "c_int", "c_uint", "c_long", "c_ulong",
    NULL
};
static const char *const CO_ZIG[] = {
    "true", "false", "null", "undefined", NULL
};

static const char *const KW_LUA[] = {
    "and", "break", "do", "else", "elseif", "end", "for", "function",
    "goto", "if", "in", "local", "not", "or", "repeat", "return", "then",
    "until", "while", NULL
};
static const char *const CO_LUA[] = {
    "true", "false", "nil", "self", "_G", NULL
};

static const char *const KW_RUBY[] = {
    "BEGIN", "END", "alias", "and", "begin", "break", "case", "class", "def",
    "defined?", "do", "else", "elsif", "end", "ensure", "for", "if", "in",
    "module", "next", "not", "or", "redo", "rescue", "retry", "return",
    "super", "then", "undef", "unless", "until", "when", "while", "yield",
    "require", "require_relative", "include", "extend", "attr_reader",
    "attr_writer", "attr_accessor", "private", "protected", "public", NULL
};
static const char *const CO_RUBY[] = {
    "true", "false", "nil", "self", "__FILE__", "__LINE__", NULL
};

static const char *const KW_PHP[] = {
    "abstract", "and", "array", "as", "break", "callable", "case", "catch",
    "class", "clone", "const", "continue", "declare", "default", "do",
    "echo", "else", "elseif", "empty", "enddeclare", "endfor", "endforeach",
    "endif", "endswitch", "endwhile", "enum", "eval", "exit", "extends",
    "final", "finally", "fn", "for", "foreach", "function", "global", "goto",
    "if", "implements", "include", "include_once", "instanceof", "insteadof",
    "interface", "isset", "list", "match", "namespace", "new", "or", "print",
    "private", "protected", "public", "readonly", "require", "require_once",
    "return", "static", "switch", "throw", "trait", "try", "unset", "use",
    "var", "while", "xor", "yield", NULL
};
static const char *const TY_PHP[] = {
    "int", "float", "string", "bool", "void", "mixed", "never", "object",
    "iterable", "self", "parent", NULL
};
static const char *const CO_PHP[] = {
    "true", "false", "null", "TRUE", "FALSE", "NULL", NULL
};

static const char *const KW_SHELL[] = {
    "if", "then", "else", "elif", "fi", "case", "esac", "for", "select",
    "while", "until", "do", "done", "in", "function", "time", "coproc",
    "return", "exit", "break", "continue", "export", "readonly", "local",
    "declare", "typeset", "unset", "shift", "source", "eval", "exec",
    "trap", "set", "alias", "unalias", NULL
};
static const char *const TY_SHELL[] = {
    "echo", "printf", "read", "test", "cd", "pwd", "ls", "cat", "grep",
    "sed", "awk", "find", "xargs", "sort", "uniq", "cut", "tr", "wc",
    "head", "tail", "mkdir", "rm", "cp", "mv", "chmod", "chown", "ln",
    "touch", "curl", "wget", "git", "make", "bmake", "sudo", "env", NULL
};
static const char *const CO_SHELL[] = {
    "true", "false", NULL
};

static const char *const KW_SQL[] = {
    "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET",
    "DELETE", "CREATE", "DROP", "ALTER", "TABLE", "INDEX", "VIEW", "DATABASE",
    "SCHEMA", "JOIN", "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "CROSS",
    "ON", "AS", "AND", "OR", "NOT", "IN", "IS", "LIKE", "ILIKE", "BETWEEN",
    "EXISTS", "CASE", "WHEN", "THEN", "ELSE", "END", "GROUP", "BY", "HAVING",
    "ORDER", "ASC", "DESC", "LIMIT", "OFFSET", "DISTINCT", "UNION", "ALL",
    "PRIMARY", "KEY", "FOREIGN", "REFERENCES", "UNIQUE", "CHECK", "DEFAULT",
    "CONSTRAINT", "BEGIN", "COMMIT", "ROLLBACK", "TRANSACTION", "WITH",
    "RECURSIVE", "RETURNING", "EXPLAIN", "ANALYZE", "GRANT", "REVOKE", NULL
};
static const char *const TY_SQL[] = {
    "INT", "INTEGER", "BIGINT", "SMALLINT", "TINYINT", "SERIAL", "BIGSERIAL",
    "NUMERIC", "DECIMAL", "FLOAT", "REAL", "DOUBLE", "BOOLEAN", "BOOL",
    "CHAR", "VARCHAR", "TEXT", "BLOB", "BYTEA", "DATE", "TIME", "TIMESTAMP",
    "TIMESTAMPTZ", "INTERVAL", "UUID", "JSON", "JSONB", NULL
};
static const char *const CO_SQL[] = {
    "TRUE", "FALSE", "NULL", "CURRENT_TIMESTAMP", "CURRENT_DATE", NULL
};

static const char *const KW_PERL[] = {
    "my", "our", "local", "sub", "use", "require", "package", "if", "elsif",
    "else", "unless", "while", "until", "for", "foreach", "do", "next",
    "last", "redo", "return", "die", "warn", "print", "say", "open", "close",
    "chomp", "shift", "unshift", "push", "pop", "keys", "values", "exists",
    "delete", "defined", "undef", "and", "or", "not", "eq", "ne", "lt", "gt",
    "le", "ge", "cmp", NULL
};

static const char *const KW_SWIFT[] = {
    "associatedtype", "class", "deinit", "enum", "extension", "fileprivate",
    "func", "import", "init", "inout", "internal", "let", "open", "operator",
    "private", "precedencegroup", "protocol", "public", "rethrows", "static",
    "struct", "subscript", "typealias", "var", "break", "case", "catch",
    "continue", "default", "defer", "do", "else", "fallthrough", "for",
    "guard", "if", "in", "repeat", "return", "switch", "throw", "throws",
    "try", "where", "while", "as", "async", "await", "is", "self", "Self",
    "super", "actor", "some", "any", NULL
};
static const char *const TY_SWIFT[] = {
    "Int", "Int8", "Int16", "Int32", "Int64", "UInt", "Float", "Double",
    "Bool", "String", "Character", "Array", "Dictionary", "Set", "Optional",
    "Result", "Void", "Any", "AnyObject", NULL
};
static const char *const CO_SWIFT[] = {
    "true", "false", "nil", NULL
};

static const char *const KW_HASKELL[] = {
    "case", "class", "data", "default", "deriving", "do", "else", "forall",
    "foreign", "hiding", "if", "import", "in", "infix", "infixl", "infixr",
    "instance", "let", "module", "newtype", "of", "qualified", "then",
    "type", "where", NULL
};
static const char *const TY_HASKELL[] = {
    "Int", "Integer", "Float", "Double", "Bool", "Char", "String", "Maybe",
    "Either", "IO", "Ordering", "Eq", "Ord", "Show", "Read", "Functor",
    "Applicative", "Monad", "Num", NULL
};
static const char *const CO_HASKELL[] = {
    "True", "False", "Nothing", "Just", "Left", "Right", "LT", "EQ", "GT", NULL
};

static const char *const KW_NIX[] = {
    "assert", "else", "if", "in", "inherit", "let", "or", "rec", "then",
    "with", "import", "builtins", NULL
};
static const char *const CO_NIX[] = {
    "true", "false", "null", NULL
};

static const char *const KW_DOCKER[] = {
    "FROM", "AS", "RUN", "CMD", "LABEL", "MAINTAINER", "EXPOSE", "ENV",
    "ADD", "COPY", "ENTRYPOINT", "VOLUME", "USER", "WORKDIR", "ARG",
    "ONBUILD", "STOPSIGNAL", "HEALTHCHECK", "SHELL", NULL
};

static const char *const KW_ASM[] = {
    "mov", "movq", "movl", "movw", "movb", "movzx", "movsx", "lea", "leaq",
    "push", "pushq", "pop", "popq", "add", "addq", "addl", "sub", "subq",
    "subl", "mul", "imul", "div", "idiv", "inc", "dec", "and", "or", "xor",
    "not", "neg", "shl", "shr", "sar", "sal", "cmp", "cmpq", "cmpl", "test",
    "jmp", "je", "jne", "jz", "jnz", "jg", "jge", "jl", "jle", "ja", "jb",
    "call", "callq", "ret", "retq", "syscall", "int", "nop", "hlt", "ldr",
    "str", "bl", "bx", "b", "beq", "bne", "cbz", "cbnz", "stp", "ldp",
    "section", "global", "extern", "bits", "db", "dw", "dd", "dq", NULL
};

/* ---------- Language Detection ---------- */

void syntax_state_init(SyntaxState *st, SyntaxLang lang) {
    memset(st, 0, sizeof(*st));
    st->lang = lang;
}

SyntaxLang syntax_lang_from_name(const char *name) {
    if (!name || !*name) return LANG_PLAIN;
    if (strcasecmp(name, "c") == 0 || strcasecmp(name, "h") == 0) return LANG_C;
    if (strcasecmp(name, "cpp") == 0 || strcasecmp(name, "c++") == 0 ||
        strcasecmp(name, "cxx") == 0 || strcasecmp(name, "cc") == 0 ||
        strcasecmp(name, "hpp") == 0 || strcasecmp(name, "hxx") == 0) return LANG_CPP;
    if (strcasecmp(name, "psl") == 0 || strcasecmp(name, "ps") == 0) return LANG_PSL;
    if (strcasecmp(name, "py") == 0 || strcasecmp(name, "python") == 0 ||
        strcasecmp(name, "python3") == 0) return LANG_PYTHON;
    if (strcasecmp(name, "rs") == 0 || strcasecmp(name, "rust") == 0) return LANG_RUST;
    if (strcasecmp(name, "go") == 0 || strcasecmp(name, "golang") == 0) return LANG_GO;
    if (strcasecmp(name, "js") == 0 || strcasecmp(name, "javascript") == 0 ||
        strcasecmp(name, "ts") == 0 || strcasecmp(name, "typescript") == 0 ||
        strcasecmp(name, "jsx") == 0 || strcasecmp(name, "tsx") == 0 ||
        strcasecmp(name, "mjs") == 0 || strcasecmp(name, "cjs") == 0) return LANG_JS;
    if (strcasecmp(name, "java") == 0 || strcasecmp(name, "kt") == 0 ||
        strcasecmp(name, "kotlin") == 0 || strcasecmp(name, "cs") == 0 ||
        strcasecmp(name, "csharp") == 0 || strcasecmp(name, "scala") == 0) return LANG_JAVA;
    if (strcasecmp(name, "zig") == 0) return LANG_ZIG;
    if (strcasecmp(name, "lua") == 0) return LANG_LUA;
    if (strcasecmp(name, "rb") == 0 || strcasecmp(name, "ruby") == 0) return LANG_RUBY;
    if (strcasecmp(name, "php") == 0) return LANG_PHP;
    if (strcasecmp(name, "sh") == 0 || strcasecmp(name, "bash") == 0 ||
        strcasecmp(name, "zsh") == 0 || strcasecmp(name, "shell") == 0 ||
        strcasecmp(name, "ksh") == 0 || strcasecmp(name, "dash") == 0) return LANG_SHELL;
    if (strcasecmp(name, "sql") == 0) return LANG_SQL;
    if (strcasecmp(name, "html") == 0 || strcasecmp(name, "htm") == 0 ||
        strcasecmp(name, "xml") == 0 || strcasecmp(name, "svg") == 0 ||
        strcasecmp(name, "xhtml") == 0) return LANG_HTML;
    if (strcasecmp(name, "css") == 0 || strcasecmp(name, "scss") == 0 ||
        strcasecmp(name, "sass") == 0 || strcasecmp(name, "less") == 0) return LANG_CSS;
    if (strcasecmp(name, "json") == 0 || strcasecmp(name, "jsonc") == 0) return LANG_JSON;
    if (strcasecmp(name, "yml") == 0 || strcasecmp(name, "yaml") == 0) return LANG_YAML;
    if (strcasecmp(name, "toml") == 0 || strcasecmp(name, "ini") == 0 ||
        strcasecmp(name, "cfg") == 0 || strcasecmp(name, "conf") == 0 ||
        strcasecmp(name, "env") == 0) return LANG_TOML;
    if (strcasecmp(name, "md") == 0 || strcasecmp(name, "markdown") == 0 ||
        strcasecmp(name, "mdx") == 0) return LANG_MARKDOWN;
    if (strcasecmp(name, "make") == 0 || strcasecmp(name, "makefile") == 0 ||
        strcasecmp(name, "mk") == 0) return LANG_MAKEFILE;
    if (strcasecmp(name, "diff") == 0 || strcasecmp(name, "patch") == 0) return LANG_DIFF;
    if (strcasecmp(name, "dockerfile") == 0 || strcasecmp(name, "docker") == 0) return LANG_DOCKERFILE;
    if (strcasecmp(name, "asm") == 0 || strcasecmp(name, "s") == 0 ||
        strcasecmp(name, "nasm") == 0) return LANG_ASM;
    if (strcasecmp(name, "pl") == 0 || strcasecmp(name, "pm") == 0 ||
        strcasecmp(name, "perl") == 0) return LANG_PERL;
    if (strcasecmp(name, "swift") == 0) return LANG_SWIFT;
    if (strcasecmp(name, "hs") == 0 || strcasecmp(name, "haskell") == 0) return LANG_HASKELL;
    if (strcasecmp(name, "nix") == 0) return LANG_NIX;
    if (strcasecmp(name, "log") == 0) return LANG_LOG;
    return LANG_PLAIN;
}

SyntaxLang syntax_detect_filename(const char *path) {
    if (!path || !*path) {
        return LANG_PLAIN;
    }
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;

    /* Exact filename matches */
    if (strcmp(base, "Makefile") == 0 || strcmp(base, "makefile") == 0 ||
        strcmp(base, "GNUmakefile") == 0 || strcmp(base, "BSDmakefile") == 0) {
        return LANG_MAKEFILE;
    }
    if (strcmp(base, "Dockerfile") == 0 || strcmp(base, "Containerfile") == 0 ||
        strncmp(base, "Dockerfile.", 11) == 0) {
        return LANG_DOCKERFILE;
    }
    if (strcmp(base, "Rakefile") == 0 || strcmp(base, "Gemfile") == 0 ||
        strcmp(base, "Vagrantfile") == 0) {
        return LANG_RUBY;
    }
    if (strcmp(base, ".bashrc") == 0 || strcmp(base, ".bash_profile") == 0 ||
        strcmp(base, ".zshrc") == 0 || strcmp(base, ".profile") == 0 ||
        strcmp(base, ".zprofile") == 0 || strcmp(base, ".kshrc") == 0) {
        return LANG_SHELL;
    }
    if (strcmp(base, ".gitignore") == 0 || strcmp(base, ".gitconfig") == 0 ||
        strcmp(base, ".editorconfig") == 0 || strcmp(base, ".env") == 0 ||
        strncmp(base, ".env.", 5) == 0) {
        return LANG_TOML;
    }
    if (strcmp(base, ".painfile.ps") == 0 || strcmp(base, "painfile.ps") == 0) {
        return LANG_PSL;
    }

    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) {
        return LANG_PLAIN;
    }
    const char *ext = dot + 1;

    if (strcasecmp(ext, "c") == 0 || strcasecmp(ext, "h") == 0) return LANG_C;
    if (strcasecmp(ext, "cpp") == 0 || strcasecmp(ext, "cc") == 0 ||
        strcasecmp(ext, "cxx") == 0 || strcasecmp(ext, "hpp") == 0 ||
        strcasecmp(ext, "hh") == 0 || strcasecmp(ext, "hxx") == 0 ||
        strcasecmp(ext, "inl") == 0) return LANG_CPP;
    if (strcasecmp(ext, "ps") == 0 || strcasecmp(ext, "psl") == 0) return LANG_PSL;
    if (strcasecmp(ext, "py") == 0 || strcasecmp(ext, "pyw") == 0 ||
        strcasecmp(ext, "pyi") == 0) return LANG_PYTHON;
    if (strcasecmp(ext, "rs") == 0) return LANG_RUST;
    if (strcasecmp(ext, "go") == 0) return LANG_GO;
    if (strcasecmp(ext, "js") == 0 || strcasecmp(ext, "mjs") == 0 ||
        strcasecmp(ext, "cjs") == 0 || strcasecmp(ext, "jsx") == 0 ||
        strcasecmp(ext, "ts") == 0 || strcasecmp(ext, "tsx") == 0) return LANG_JS;
    if (strcasecmp(ext, "java") == 0 || strcasecmp(ext, "kt") == 0 ||
        strcasecmp(ext, "kts") == 0 || strcasecmp(ext, "cs") == 0 ||
        strcasecmp(ext, "scala") == 0) return LANG_JAVA;
    if (strcasecmp(ext, "zig") == 0) return LANG_ZIG;
    if (strcasecmp(ext, "lua") == 0) return LANG_LUA;
    if (strcasecmp(ext, "rb") == 0 || strcasecmp(ext, "gemspec") == 0) return LANG_RUBY;
    if (strcasecmp(ext, "php") == 0 || strcasecmp(ext, "phtml") == 0) return LANG_PHP;
    if (strcasecmp(ext, "sh") == 0 || strcasecmp(ext, "bash") == 0 ||
        strcasecmp(ext, "zsh") == 0 || strcasecmp(ext, "ksh") == 0) return LANG_SHELL;
    if (strcasecmp(ext, "sql") == 0) return LANG_SQL;
    if (strcasecmp(ext, "html") == 0 || strcasecmp(ext, "htm") == 0 ||
        strcasecmp(ext, "xml") == 0 || strcasecmp(ext, "svg") == 0 ||
        strcasecmp(ext, "xhtml") == 0 || strcasecmp(ext, "plist") == 0) return LANG_HTML;
    if (strcasecmp(ext, "css") == 0 || strcasecmp(ext, "scss") == 0 ||
        strcasecmp(ext, "sass") == 0 || strcasecmp(ext, "less") == 0) return LANG_CSS;
    if (strcasecmp(ext, "json") == 0 || strcasecmp(ext, "jsonc") == 0) return LANG_JSON;
    if (strcasecmp(ext, "yml") == 0 || strcasecmp(ext, "yaml") == 0) return LANG_YAML;
    if (strcasecmp(ext, "toml") == 0 || strcasecmp(ext, "ini") == 0 ||
        strcasecmp(ext, "cfg") == 0 || strcasecmp(ext, "conf") == 0 ||
        strcasecmp(ext, "service") == 0 || strcasecmp(ext, "desktop") == 0 ||
        strcasecmp(ext, "properties") == 0) return LANG_TOML;
    if (strcasecmp(ext, "md") == 0 || strcasecmp(ext, "markdown") == 0 ||
        strcasecmp(ext, "mdx") == 0) return LANG_MARKDOWN;
    if (strcasecmp(ext, "mk") == 0 || strcasecmp(ext, "mak") == 0) return LANG_MAKEFILE;
    if (strcasecmp(ext, "diff") == 0 || strcasecmp(ext, "patch") == 0) return LANG_DIFF;
    if (strcasecmp(ext, "s") == 0 || strcasecmp(ext, "asm") == 0 ||
        strcasecmp(ext, "nasm") == 0) return LANG_ASM;
    if (strcasecmp(ext, "pl") == 0 || strcasecmp(ext, "pm") == 0) return LANG_PERL;
    if (strcasecmp(ext, "swift") == 0) return LANG_SWIFT;
    if (strcasecmp(ext, "hs") == 0) return LANG_HASKELL;
    if (strcasecmp(ext, "nix") == 0) return LANG_NIX;
    if (strcasecmp(ext, "log") == 0) return LANG_LOG;

    return LANG_PLAIN;
}

SyntaxLang syntax_detect_content(const char *line, size_t len) {
    if (!line || len == 0) {
        return LANG_PLAIN;
    }
    /* Shebang detection */
    if (len >= 2 && line[0] == '#' && line[1] == '!') {
        char buf[128];
        size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
        memcpy(buf, line, n);
        buf[n] = '\0';
        if (strstr(buf, "python")) return LANG_PYTHON;
        if (strstr(buf, "bash") || strstr(buf, "zsh") || strstr(buf, "ksh") ||
            strstr(buf, "dash") || strstr(buf, "/sh") || strstr(buf, " sh")) {
            return LANG_SHELL;
        }
        if (strstr(buf, "node") || strstr(buf, "deno") || strstr(buf, "bun")) return LANG_JS;
        if (strstr(buf, "ruby")) return LANG_RUBY;
        if (strstr(buf, "perl")) return LANG_PERL;
        if (strstr(buf, "lua")) return LANG_LUA;
        if (strstr(buf, "php")) return LANG_PHP;
        if (strstr(buf, "psl") || strstr(buf, "painless")) return LANG_PSL;
        return LANG_SHELL;
    }
    /* Unified diff header */
    if ((len >= 10 && strncmp(line, "diff --git", 10) == 0) ||
        (len >= 4 && (strncmp(line, "--- ", 4) == 0 || strncmp(line, "+++ ", 4) == 0))) {
        return LANG_DIFF;
    }
    /* XML / HTML */
    size_t i = 0;
    while (i < len && isspace((unsigned char)line[i])) i++;
    if (i < len && line[i] == '<') {
        if ((len - i >= 5 && strncasecmp(line + i, "<?xml", 5) == 0) ||
            (len - i >= 9 && strncasecmp(line + i, "<!doctype", 9) == 0) ||
            (len - i >= 5 && strncasecmp(line + i, "<html", 5) == 0) ||
            (len - i >= 4 && strncasecmp(line + i, "<svg", 4) == 0)) {
            return LANG_HTML;
        }
    }
    /* JSON object/array */
    if (i < len && (line[i] == '{' || line[i] == '[')) {
        for (size_t j = i + 1; j < len; j++) {
            if (line[j] == '"') {
                return LANG_JSON;
            }
        }
    }
    return LANG_PLAIN;
}

/* ---------- Language Configuration for General Code Highlighter ---------- */

typedef struct {
    const char *const *keywords;
    const char *const *types;
    const char *const *consts;
    bool slash_comment;    /* // */
    bool block_comment;    /* C-style block comments */
    bool hash_comment;     /* # */
    bool dash_comment;     /* -- */
    bool semi_comment;     /* ; */
    bool has_preproc;      /* #directive at line start */
    bool has_decorator;    /* @ident */
    bool has_dollar_var;   /* $var, ${var} */
    bool has_triple_quote; /* """ / ''' */
    bool has_backtick;     /* `...` */
    bool single_is_str;    /* '...' can be multi-char string */
    bool case_insensitive; /* SQL */
} LangSpec;

static LangSpec get_lang_spec(SyntaxLang lang) {
    LangSpec s;
    memset(&s, 0, sizeof(s));
    switch (lang) {
        case LANG_C:
            s.keywords = KW_C; s.types = TY_C; s.consts = CO_C;
            s.slash_comment = true; s.block_comment = true; s.has_preproc = true;
            break;
        case LANG_CPP:
            s.keywords = KW_CPP; s.types = TY_CPP; s.consts = CO_CPP;
            s.slash_comment = true; s.block_comment = true; s.has_preproc = true;
            break;
        case LANG_PSL:
            s.keywords = KW_PSL; s.types = TY_PSL; s.consts = CO_PSL;
            s.slash_comment = true; s.block_comment = true; s.hash_comment = true;
            s.has_decorator = true;
            break;
        case LANG_PYTHON:
            s.keywords = KW_PYTHON; s.types = TY_PYTHON; s.consts = CO_PYTHON;
            s.hash_comment = true; s.has_decorator = true;
            s.has_triple_quote = true; s.single_is_str = true;
            break;
        case LANG_RUST:
            s.keywords = KW_RUST; s.types = TY_RUST; s.consts = CO_RUST;
            s.slash_comment = true; s.block_comment = true;
            break;
        case LANG_GO:
            s.keywords = KW_GO; s.types = TY_GO; s.consts = CO_GO;
            s.slash_comment = true; s.block_comment = true; s.has_backtick = true;
            break;
        case LANG_JS:
            s.keywords = KW_JS; s.types = TY_JS; s.consts = CO_JS;
            s.slash_comment = true; s.block_comment = true; s.has_decorator = true;
            s.has_backtick = true; s.single_is_str = true;
            break;
        case LANG_JAVA:
            s.keywords = KW_JAVA; s.types = TY_JAVA; s.consts = CO_JAVA;
            s.slash_comment = true; s.block_comment = true; s.has_decorator = true;
            break;
        case LANG_ZIG:
            s.keywords = KW_ZIG; s.types = TY_ZIG; s.consts = CO_ZIG;
            s.slash_comment = true; s.has_decorator = true;
            break;
        case LANG_LUA:
            s.keywords = KW_LUA; s.consts = CO_LUA;
            s.dash_comment = true; s.single_is_str = true;
            break;
        case LANG_RUBY:
            s.keywords = KW_RUBY; s.consts = CO_RUBY;
            s.hash_comment = true; s.has_decorator = true; s.single_is_str = true;
            s.has_dollar_var = true;
            break;
        case LANG_PHP:
            s.keywords = KW_PHP; s.types = TY_PHP; s.consts = CO_PHP;
            s.slash_comment = true; s.block_comment = true; s.hash_comment = true;
            s.has_dollar_var = true; s.single_is_str = true;
            break;
        case LANG_SHELL:
            s.keywords = KW_SHELL; s.types = TY_SHELL; s.consts = CO_SHELL;
            s.hash_comment = true; s.has_dollar_var = true;
            s.single_is_str = true; s.has_backtick = true;
            break;
        case LANG_SQL:
            s.keywords = KW_SQL; s.types = TY_SQL; s.consts = CO_SQL;
            s.dash_comment = true; s.block_comment = true;
            s.single_is_str = true; s.case_insensitive = true;
            break;
        case LANG_PERL:
            s.keywords = KW_PERL; s.hash_comment = true;
            s.has_dollar_var = true; s.single_is_str = true;
            break;
        case LANG_SWIFT:
            s.keywords = KW_SWIFT; s.types = TY_SWIFT; s.consts = CO_SWIFT;
            s.slash_comment = true; s.block_comment = true; s.has_decorator = true;
            break;
        case LANG_HASKELL:
            s.keywords = KW_HASKELL; s.types = TY_HASKELL; s.consts = CO_HASKELL;
            s.dash_comment = true;
            break;
        case LANG_NIX:
            s.keywords = KW_NIX; s.consts = CO_NIX;
            s.hash_comment = true; s.block_comment = true; s.has_dollar_var = true;
            break;
        case LANG_DOCKERFILE:
            s.keywords = KW_DOCKER; s.hash_comment = true;
            s.has_dollar_var = true; s.case_insensitive = true;
            break;
        case LANG_ASM:
            s.keywords = KW_ASM; s.semi_comment = true; s.hash_comment = true;
            s.slash_comment = true; s.block_comment = true; s.case_insensitive = true;
            break;
        default:
            break;
    }
    return s;
}

/* Parse a numeric literal starting at line[i], returning new index */
static size_t scan_number(const char *line, size_t len, size_t i) {
    if (line[i] == '0' && i + 1 < len &&
        (line[i + 1] == 'x' || line[i + 1] == 'X')) {
        i += 2;
        while (i < len && (isxdigit((unsigned char)line[i]) || line[i] == '_')) i++;
    } else if (line[i] == '0' && i + 1 < len &&
               (line[i + 1] == 'b' || line[i + 1] == 'B')) {
        i += 2;
        while (i < len && (line[i] == '0' || line[i] == '1' || line[i] == '_')) i++;
    } else {
        while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '_')) i++;
        if (i + 1 < len && line[i] == '.' && isdigit((unsigned char)line[i + 1])) {
            i++;
            while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '_')) i++;
        }
        if (i < len && (line[i] == 'e' || line[i] == 'E')) {
            size_t j = i + 1;
            if (j < len && (line[j] == '+' || line[j] == '-')) j++;
            if (j < len && isdigit((unsigned char)line[j])) {
                i = j;
                while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '_')) i++;
            }
        }
    }
    /* Optional numeric suffix (u, ul, f, i32, etc.) */
    while (i < len && isalnum((unsigned char)line[i])) i++;
    return i;
}

/* Highlight a string literal with escape sequences */
static size_t emit_quoted_string(const char *line, size_t len, size_t i, char quote,
                                 bool allow_escapes, bool show_tabs, FILE *out) {
    fputs(C_STRING, out);
    emit_ch(line[i++], show_tabs, C_STRING, out);
    while (i < len) {
        if (allow_escapes && line[i] == '\\' && i + 1 < len) {
            fputs(C_ESCAPE, out);
            emit_ch(line[i], show_tabs, C_ESCAPE, out);
            emit_ch(line[i + 1], show_tabs, C_ESCAPE, out);
            fputs(C_STRING, out);
            i += 2;
            continue;
        }
        char c = line[i++];
        emit_ch(c, show_tabs, C_STRING, out);
        if (c == quote) {
            break;
        }
    }
    fputs(C_RESET, out);
    return i;
}

/* ---------- Specialized Language Highlighters ---------- */

static void highlight_diff_line(const char *line, size_t len, bool show_tabs, FILE *out) {
    if (len >= 3 && (strncmp(line, "+++", 3) == 0 || strncmp(line, "---", 3) == 0)) {
        emit_span(line, len, C_DIFF_HDR, show_tabs, out);
    } else if (len >= 4 && strncmp(line, "diff", 4) == 0) {
        emit_span(line, len, C_DIFF_HDR, show_tabs, out);
    } else if (len >= 5 && strncmp(line, "index", 5) == 0) {
        emit_span(line, len, C_COMMENT, show_tabs, out);
    } else if (len >= 2 && strncmp(line, "@@", 2) == 0) {
        emit_span(line, len, C_DIFF_HUNK, show_tabs, out);
    } else if (len >= 1 && line[0] == '+') {
        emit_span(line, len, C_DIFF_ADD, show_tabs, out);
    } else if (len >= 1 && line[0] == '-') {
        emit_span(line, len, C_DIFF_DEL, show_tabs, out);
    } else {
        emit_span(line, len, NULL, show_tabs, out);
    }
}

static void highlight_json_line(const char *line, size_t len, bool show_tabs, FILE *out) {
    size_t i = 0;
    while (i < len) {
        if (line[i] == '/' && i + 1 < len && line[i + 1] == '/') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (line[i] == '"') {
            size_t end = i + 1;
            while (end < len) {
                if (line[end] == '\\' && end + 1 < len) {
                    end += 2;
                    continue;
                }
                if (line[end] == '"') {
                    end++;
                    break;
                }
                end++;
            }
            size_t k = end;
            while (k < len && (line[k] == ' ' || line[k] == '\t')) k++;
            bool is_key = (k < len && line[k] == ':');
            if (is_key) {
                emit_span(line + i, end - i, C_VAR, show_tabs, out);
                i = end;
            } else {
                i = emit_quoted_string(line, len, i, '"', true, show_tabs, out);
            }
            continue;
        }
        if ((isdigit((unsigned char)line[i]) ||
             (line[i] == '-' && i + 1 < len && isdigit((unsigned char)line[i + 1])))) {
            size_t start = i;
            if (line[i] == '-') i++;
            i = scan_number(line, len, i);
            emit_span(line + start, i - start, C_NUMBER, show_tabs, out);
            continue;
        }
        if (is_ident_start((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && is_ident_char((unsigned char)line[i])) i++;
            size_t wlen = i - start;
            if ((wlen == 4 && strncmp(line + start, "true", 4) == 0) ||
                (wlen == 5 && strncmp(line + start, "false", 5) == 0) ||
                (wlen == 4 && strncmp(line + start, "null", 4) == 0)) {
                emit_span(line + start, wlen, C_CONST, show_tabs, out);
            } else {
                emit_span(line + start, wlen, NULL, show_tabs, out);
            }
            continue;
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_yaml_line(const char *line, size_t len, bool show_tabs, FILE *out) {
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        emit_ch(line[i++], show_tabs, NULL, out);
    }
    if (i < len && line[i] == '#') {
        emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
        return;
    }
    if (len - i >= 3 && (strncmp(line + i, "---", 3) == 0 || strncmp(line + i, "...", 3) == 0)) {
        emit_span(line + i, len - i, C_HEADING, show_tabs, out);
        return;
    }
    /* List bullet */
    if (i + 1 < len && line[i] == '-' && (line[i + 1] == ' ' || line[i + 1] == '\t')) {
        emit_span(line + i, 1, C_KEYWORD, show_tabs, out);
        i++;
        while (i < len && (line[i] == ' ' || line[i] == '\t')) {
            emit_ch(line[i++], show_tabs, NULL, out);
        }
    }
    /* Check for key: value */
    size_t colon = i;
    while (colon < len && line[colon] != ':' && line[colon] != '#' &&
           line[colon] != '"' && line[colon] != '\'') {
        colon++;
    }
    if (colon < len && line[colon] == ':' && colon > i &&
        (colon + 1 == len || line[colon + 1] == ' ' || line[colon + 1] == '\t')) {
        emit_span(line + i, colon - i, C_VAR, show_tabs, out);
        emit_ch(':', show_tabs, NULL, out);
        i = colon + 1;
    }
    /* Highlight value portion */
    while (i < len) {
        if (line[i] == '#' && (i == 0 || isspace((unsigned char)line[i - 1]))) {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (line[i] == '"' || line[i] == '\'') {
            i = emit_quoted_string(line, len, i, line[i], line[i] == '"', show_tabs, out);
            continue;
        }
        if ((i == 0 || isspace((unsigned char)line[i - 1]) || line[i - 1] == '[' || line[i - 1] == ',') &&
            (isdigit((unsigned char)line[i]) ||
             (line[i] == '-' && i + 1 < len && isdigit((unsigned char)line[i + 1])))) {
            size_t start = i;
            if (line[i] == '-') i++;
            i = scan_number(line, len, i);
            emit_span(line + start, i - start, C_NUMBER, show_tabs, out);
            continue;
        }
        if (is_ident_start((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && is_ident_char((unsigned char)line[i])) i++;
            size_t wlen = i - start;
            if (word_in_list(line + start, wlen,
                             (const char *const[]){"true", "false", "null", "yes", "no", "on", "off", NULL},
                             true)) {
                emit_span(line + start, wlen, C_CONST, show_tabs, out);
            } else {
                emit_span(line + start, wlen, C_STRING, show_tabs, out);
            }
            continue;
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_toml_line(const char *line, size_t len, bool show_tabs, FILE *out) {
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        emit_ch(line[i++], show_tabs, NULL, out);
    }
    if (i < len && (line[i] == '#' || line[i] == ';')) {
        emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
        return;
    }
    if (i < len && line[i] == '[') {
        emit_span(line + i, len - i, C_HEADING, show_tabs, out);
        return;
    }
    /* Look for key = value */
    size_t eq = i;
    while (eq < len && line[eq] != '=' && line[eq] != '#' && line[eq] != ';') {
        eq++;
    }
    if (eq < len && line[eq] == '=' && eq > i) {
        emit_span(line + i, eq - i, C_VAR, show_tabs, out);
        emit_ch('=', show_tabs, NULL, out);
        i = eq + 1;
    }
    while (i < len) {
        if (line[i] == '#' || line[i] == ';') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (line[i] == '"' || line[i] == '\'') {
            i = emit_quoted_string(line, len, i, line[i], line[i] == '"', show_tabs, out);
            continue;
        }
        if (isdigit((unsigned char)line[i])) {
            size_t start = i;
            i = scan_number(line, len, i);
            emit_span(line + start, i - start, C_NUMBER, show_tabs, out);
            continue;
        }
        if (is_ident_start((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && is_ident_char((unsigned char)line[i])) i++;
            size_t wlen = i - start;
            if (word_in_list(line + start, wlen,
                             (const char *const[]){"true", "false", "yes", "no", "on", "off", NULL},
                             true)) {
                emit_span(line + start, wlen, C_CONST, show_tabs, out);
            } else {
                emit_span(line + start, wlen, NULL, show_tabs, out);
            }
            continue;
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_makefile_line(const char *line, size_t len, bool show_tabs, FILE *out) {
    if (len > 0 && line[0] == '#') {
        emit_span(line, len, C_COMMENT, show_tabs, out);
        return;
    }
    /* Recipe line starting with tab */
    if (len > 0 && line[0] == '\t') {
        emit_ch('\t', show_tabs, NULL, out);
        SyntaxState sh;
        syntax_state_init(&sh, LANG_SHELL);
        syntax_highlight_line(&sh, line + 1, len - 1, show_tabs, out);
        return;
    }
    size_t i = 0;
    while (i < len && line[i] == ' ') {
        emit_ch(line[i++], show_tabs, NULL, out);
    }
    if (i < len && line[i] == '#') {
        emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
        return;
    }
    /* Check for variable assignment (=, :=, ?=, +=) or target (:) */
    size_t k = i;
    while (k < len && line[k] != '=' && line[k] != ':' && line[k] != '#') k++;
    if (k < len && line[k] == '=' && k > i) {
        size_t end_key = k;
        if (end_key > i && (line[end_key - 1] == ':' || line[end_key - 1] == '?' ||
                            line[end_key - 1] == '+')) {
            end_key--;
        }
        emit_span(line + i, end_key - i, C_VAR, show_tabs, out);
        emit_span(line + end_key, (k - end_key) + 1, C_KEYWORD, show_tabs, out);
        i = k + 1;
    } else if (k < len && line[k] == ':' && (k + 1 >= len || line[k + 1] != '=')) {
        emit_span(line + i, k - i, C_FUNC, show_tabs, out);
        emit_ch(':', show_tabs, NULL, out);
        i = k + 1;
    }
    while (i < len) {
        if (line[i] == '#') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (line[i] == '$' && i + 1 < len && (line[i + 1] == '(' || line[i + 1] == '{')) {
            char close = (line[i + 1] == '(') ? ')' : '}';
            size_t start = i;
            i += 2;
            while (i < len && line[i] != close) i++;
            if (i < len) i++;
            emit_span(line + start, i - start, C_VAR, show_tabs, out);
            continue;
        }
        if (line[i] == '$' && i + 1 < len) {
            emit_span(line + i, 2, C_VAR, show_tabs, out);
            i += 2;
            continue;
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_html_line(SyntaxState *st, const char *line, size_t len,
                                bool show_tabs, FILE *out) {
    size_t i = 0;
    while (i < len) {
        if (st->in_block_comment) {
            size_t start = i;
            while (i < len) {
                if (i + 2 < len && line[i] == '-' && line[i + 1] == '-' && line[i + 2] == '>') {
                    i += 3;
                    st->in_block_comment = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }
        if (i + 3 < len && strncmp(line + i, "<!--", 4) == 0) {
            st->in_block_comment = true;
            size_t start = i;
            i += 4;
            while (i < len) {
                if (i + 2 < len && line[i] == '-' && line[i + 1] == '-' && line[i + 2] == '>') {
                    i += 3;
                    st->in_block_comment = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }
        if (line[i] == '<') {
            st->in_html_tag = true;
            emit_span("<", 1, C_DIM, show_tabs, out);
            i++;
            if (i < len && (line[i] == '/' || line[i] == '!' || line[i] == '?')) {
                emit_span(line + i, 1, C_DIM, show_tabs, out);
                i++;
            }
            size_t start = i;
            while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '-' || line[i] == ':')) {
                i++;
            }
            emit_span(line + start, i - start, C_TAG, show_tabs, out);
            continue;
        }
        if (st->in_html_tag) {
            if (line[i] == '>') {
                emit_span(">", 1, C_DIM, show_tabs, out);
                st->in_html_tag = false;
                i++;
                continue;
            }
            if (line[i] == '/' && i + 1 < len && line[i + 1] == '>') {
                emit_span("/>", 2, C_DIM, show_tabs, out);
                st->in_html_tag = false;
                i += 2;
                continue;
            }
            if (line[i] == '"' || line[i] == '\'') {
                i = emit_quoted_string(line, len, i, line[i], false, show_tabs, out);
                continue;
            }
            if (is_ident_start((unsigned char)line[i])) {
                size_t start = i;
                while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '-' ||
                                   line[i] == '_' || line[i] == ':')) {
                    i++;
                }
                emit_span(line + start, i - start, C_ATTR, show_tabs, out);
                continue;
            }
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_css_line(SyntaxState *st, const char *line, size_t len,
                               bool show_tabs, FILE *out) {
    size_t i = 0;
    while (i < len) {
        if (st->in_block_comment) {
            size_t start = i;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2;
                    st->in_block_comment = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }
        if (i + 1 < len && line[i] == '/' && line[i + 1] == '*') {
            st->in_block_comment = true;
            size_t start = i;
            i += 2;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2;
                    st->in_block_comment = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }
        if (i + 1 < len && line[i] == '/' && line[i + 1] == '/') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (line[i] == '"' || line[i] == '\'') {
            i = emit_quoted_string(line, len, i, line[i], true, show_tabs, out);
            continue;
        }
        if (line[i] == '@' || line[i] == '#') {
            size_t start = i++;
            while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '-' || line[i] == '_')) {
                i++;
            }
            emit_span(line + start, i - start,
                      line[start] == '@' ? C_PREPROC : C_NUMBER, show_tabs, out);
            continue;
        }
        if (isdigit((unsigned char)line[i])) {
            size_t start = i;
            i = scan_number(line, len, i);
            if (i < len && line[i] == '%') i++;
            emit_span(line + start, i - start, C_NUMBER, show_tabs, out);
            continue;
        }
        if (is_ident_start((unsigned char)line[i]) || line[i] == '-') {
            size_t start = i++;
            while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '-' || line[i] == '_')) {
                i++;
            }
            size_t k = i;
            while (k < len && line[k] == ' ') k++;
            if (k < len && line[k] == ':' && (k + 1 >= len || line[k + 1] != ':')) {
                emit_span(line + start, i - start, C_VAR, show_tabs, out);
            } else if (i < len && line[i] == '(') {
                emit_span(line + start, i - start, C_FUNC, show_tabs, out);
            } else {
                emit_span(line + start, i - start, C_ATTR, show_tabs, out);
            }
            continue;
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_markdown_line(SyntaxState *st, const char *line, size_t len,
                                    bool show_tabs, FILE *out) {
    /* Fenced code block toggle ```lang */
    size_t lead = 0;
    while (lead < len && line[lead] == ' ') lead++;
    if (len - lead >= 3 && strncmp(line + lead, "```", 3) == 0) {
        if (!st->in_md_fence) {
            st->in_md_fence = true;
            char lname[32];
            size_t p = lead + 3;
            while (p < len && line[p] == ' ') p++;
            size_t k = 0;
            while (p < len && !isspace((unsigned char)line[p]) && k + 1 < sizeof(lname)) {
                lname[k++] = line[p++];
            }
            lname[k] = '\0';
            st->md_fence_lang = syntax_lang_from_name(lname);
        } else {
            st->in_md_fence = false;
            st->md_fence_lang = LANG_PLAIN;
            st->in_block_comment = false;
            st->in_triple_dquote = false;
            st->in_triple_squote = false;
            st->in_backtick_str = false;
        }
        emit_span(line, len, C_COMMENT, show_tabs, out);
        return;
    }
    if (st->in_md_fence) {
        if (st->md_fence_lang != LANG_PLAIN && st->md_fence_lang != LANG_MARKDOWN) {
            SyntaxLang saved = st->lang;
            st->lang = st->md_fence_lang;
            syntax_highlight_line(st, line, len, show_tabs, out);
            st->lang = saved;
        } else {
            emit_span(line, len, C_STRING, show_tabs, out);
        }
        return;
    }
    /* Headings */
    if (lead < len && line[lead] == '#') {
        emit_span(line, len, C_HEADING, show_tabs, out);
        return;
    }
    /* Blockquote */
    if (lead < len && line[lead] == '>') {
        emit_span(line, len, C_COMMENT, show_tabs, out);
        return;
    }
    /* Horizontal rule */
    if (len - lead >= 3 &&
        (strncmp(line + lead, "---", 3) == 0 || strncmp(line + lead, "***", 3) == 0)) {
        emit_span(line, len, C_COMMENT, show_tabs, out);
        return;
    }
    size_t i = 0;
    /* List bullet */
    if (lead + 1 < len && (line[lead] == '-' || line[lead] == '*' || line[lead] == '+') &&
        line[lead + 1] == ' ') {
        emit_span(line, lead, NULL, show_tabs, out);
        emit_span(line + lead, 1, C_KEYWORD, show_tabs, out);
        i = lead + 1;
    }
    while (i < len) {
        /* Inline code `...` */
        if (line[i] == '`') {
            size_t start = i++;
            while (i < len && line[i] != '`') i++;
            if (i < len) i++;
            emit_span(line + start, i - start, C_STRING, show_tabs, out);
            continue;
        }
        /* Bold **...** */
        if (i + 1 < len && line[i] == '*' && line[i + 1] == '*') {
            size_t start = i;
            i += 2;
            while (i + 1 < len && !(line[i] == '*' && line[i + 1] == '*')) i++;
            if (i + 1 < len) i += 2;
            emit_span(line + start, i - start, C_BOLD, show_tabs, out);
            continue;
        }
        /* Links [text](url) */
        if (line[i] == '[') {
            size_t close_b = i + 1;
            while (close_b < len && line[close_b] != ']') close_b++;
            if (close_b + 1 < len && line[close_b] == ']' && line[close_b + 1] == '(') {
                size_t close_p = close_b + 2;
                while (close_p < len && line[close_p] != ')') close_p++;
                if (close_p < len) {
                    emit_span(line + i, close_b - i + 1, C_FUNC, show_tabs, out);
                    emit_span(line + close_b + 1, close_p - close_b, C_VAR, show_tabs, out);
                    i = close_p + 1;
                    continue;
                }
            }
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

static void highlight_log_line(const char *line, size_t len, bool show_tabs, FILE *out) {
    size_t i = 0;
    while (i < len) {
        /* Bracketed timestamps or tags [...] */
        if (line[i] == '[') {
            size_t start = i++;
            while (i < len && line[i] != ']') i++;
            if (i < len) i++;
            emit_span(line + start, i - start, C_VAR, show_tabs, out);
            continue;
        }
        /* ISO timestamp / time HH:MM:SS */
        if (isdigit((unsigned char)line[i]) && i + 7 < len &&
            ((line[i + 4] == '-' && line[i + 7] == '-') ||
             (line[i + 2] == ':' && line[i + 5] == ':'))) {
            size_t start = i;
            while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '-' ||
                               line[i] == ':' || line[i] == 'T' || line[i] == '.' ||
                               line[i] == 'Z' || line[i] == '+')) {
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }
        if (line[i] == '"' || line[i] == '\'') {
            i = emit_quoted_string(line, len, i, line[i], true, show_tabs, out);
            continue;
        }
        if (is_ident_start((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && is_ident_char((unsigned char)line[i])) i++;
            size_t wlen = i - start;
            if (word_in_list(line + start, wlen,
                             (const char *const[]){"ERROR", "ERR", "FATAL", "CRIT", "CRITICAL", "FAIL", "FAILED", "PANIC", NULL},
                             true)) {
                emit_span(line + start, wlen, C_ERR, show_tabs, out);
            } else if (word_in_list(line + start, wlen,
                                    (const char *const[]){"WARN", "WARNING", "ALERT", NULL},
                                    true)) {
                emit_span(line + start, wlen, C_WARN, show_tabs, out);
            } else if (word_in_list(line + start, wlen,
                                    (const char *const[]){"INFO", "OK", "SUCCESS", "PASS", "PASSED", NULL},
                                    true)) {
                emit_span(line + start, wlen, C_OK, show_tabs, out);
            } else if (word_in_list(line + start, wlen,
                                    (const char *const[]){"DEBUG", "TRACE", "NOTICE", NULL},
                                    true)) {
                emit_span(line + start, wlen, C_TYPE, show_tabs, out);
            } else {
                emit_span(line + start, wlen, NULL, show_tabs, out);
            }
            continue;
        }
        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

/* ---------- General Code Highlighter ---------- */

static void highlight_code_line(SyntaxState *st, const char *line, size_t len,
                                bool show_tabs, FILE *out) {
    LangSpec spec = get_lang_spec(st->lang);
    size_t i = 0;

    /* Shebang on line */
    if (len >= 2 && line[0] == '#' && line[1] == '!') {
        emit_span(line, len, C_PREPROC, show_tabs, out);
        return;
    }

    /* Preprocessor directive (#include, #define, etc.) */
    if (spec.has_preproc && !st->in_block_comment) {
        size_t lead = 0;
        while (lead < len && (line[lead] == ' ' || line[lead] == '\t')) lead++;
        if (lead < len && line[lead] == '#') {
            emit_span(line, lead, NULL, show_tabs, out);
            size_t p = lead + 1;
            while (p < len && (line[p] == ' ' || line[p] == '\t')) p++;
            while (p < len && is_ident_char((unsigned char)line[p])) p++;
            emit_span(line + lead, p - lead, C_PREPROC, show_tabs, out);
            i = p;
            /* Highlight <header.h> or "header.h" on #include lines */
            while (i < len) {
                if (line[i] == '/' && i + 1 < len && line[i + 1] == '/') {
                    emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
                    return;
                }
                if (line[i] == '/' && i + 1 < len && line[i + 1] == '*') {
                    st->in_block_comment = true;
                    size_t cs = i;
                    i += 2;
                    while (i < len) {
                        if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                            i += 2;
                            st->in_block_comment = false;
                            break;
                        }
                        i++;
                    }
                    emit_span(line + cs, i - cs, C_COMMENT, show_tabs, out);
                    continue;
                }
                if (line[i] == '"') {
                    i = emit_quoted_string(line, len, i, '"', true, show_tabs, out);
                    continue;
                }
                if (line[i] == '<') {
                    size_t end = i + 1;
                    while (end < len && line[end] != '>') end++;
                    if (end < len) {
                        emit_span(line + i, end - i + 1, C_STRING, show_tabs, out);
                        i = end + 1;
                        continue;
                    }
                }
                if (isdigit((unsigned char)line[i])) {
                    size_t start = i;
                    i = scan_number(line, len, i);
                    emit_span(line + start, i - start, C_NUMBER, show_tabs, out);
                    continue;
                }
                emit_ch(line[i++], show_tabs, NULL, out);
            }
            return;
        }
    }

    while (i < len) {
        /* Ongoing block comment */
        if (st->in_block_comment) {
            size_t start = i;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2;
                    st->in_block_comment = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }

        /* Ongoing triple-quoted string */
        if (st->in_triple_dquote || st->in_triple_squote) {
            char q = st->in_triple_dquote ? '"' : '\'';
            size_t start = i;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) {
                    i += 2;
                    continue;
                }
                if (i + 2 < len && line[i] == q && line[i + 1] == q && line[i + 2] == q) {
                    i += 3;
                    st->in_triple_dquote = false;
                    st->in_triple_squote = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_STRING, show_tabs, out);
            continue;
        }

        /* Ongoing backtick raw/template string */
        if (st->in_backtick_str) {
            size_t start = i;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len && st->lang != LANG_GO) {
                    i += 2;
                    continue;
                }
                if (line[i] == '`') {
                    i++;
                    st->in_backtick_str = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_STRING, show_tabs, out);
            continue;
        }

        /* Comments */
        if (spec.slash_comment && i + 1 < len && line[i] == '/' && line[i + 1] == '/') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (spec.block_comment && i + 1 < len && line[i] == '/' && line[i + 1] == '*') {
            st->in_block_comment = true;
            size_t start = i;
            i += 2;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2;
                    st->in_block_comment = false;
                    break;
                }
                i++;
            }
            emit_span(line + start, i - start, C_COMMENT, show_tabs, out);
            continue;
        }
        if (spec.hash_comment && line[i] == '#') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (spec.dash_comment && i + 1 < len && line[i] == '-' && line[i + 1] == '-') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }
        if (spec.semi_comment && line[i] == ';') {
            emit_span(line + i, len - i, C_COMMENT, show_tabs, out);
            return;
        }

        /* Rust attributes #[...] */
        if (st->lang == LANG_RUST && line[i] == '#' && i + 1 < len &&
            (line[i + 1] == '[' || (line[i + 1] == '!' && i + 2 < len && line[i + 2] == '['))) {
            size_t start = i;
            while (i < len && line[i] != ']') i++;
            if (i < len) i++;
            emit_span(line + start, i - start, C_PREPROC, show_tabs, out);
            continue;
        }

        /* Decorators / attributes (@alias, @prefix, @staticmethod, @builtin) */
        if (spec.has_decorator && line[i] == '@' && i + 1 < len &&
            is_ident_start((unsigned char)line[i + 1])) {
            size_t start = i++;
            while (i < len && is_ident_char((unsigned char)line[i])) i++;
            emit_span(line + start, i - start, C_PREPROC, show_tabs, out);
            continue;
        }

        /* Triple-quoted strings */
        if (spec.has_triple_quote && i + 2 < len &&
            ((line[i] == '"' && line[i + 1] == '"' && line[i + 2] == '"') ||
             (line[i] == '\'' && line[i + 1] == '\'' && line[i + 2] == '\''))) {
            char q = line[i];
            size_t start = i;
            i += 3;
            bool closed = false;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) {
                    i += 2;
                    continue;
                }
                if (i + 2 < len && line[i] == q && line[i + 1] == q && line[i + 2] == q) {
                    i += 3;
                    closed = true;
                    break;
                }
                i++;
            }
            if (!closed) {
                if (q == '"') st->in_triple_dquote = true;
                else st->in_triple_squote = true;
            }
            emit_span(line + start, i - start, C_STRING, show_tabs, out);
            continue;
        }

        /* Double-quoted strings */
        if (line[i] == '"') {
            i = emit_quoted_string(line, len, i, '"', true, show_tabs, out);
            continue;
        }

        /* Single-quoted strings / char literals */
        if (line[i] == '\'') {
            /* In Rust, avoid treating lifetimes like 'a or 'static as unclosed strings */
            if (st->lang == LANG_RUST && i + 1 < len && is_ident_start((unsigned char)line[i + 1]) &&
                (i + 2 >= len || line[i + 2] != '\'')) {
                size_t start = i++;
                while (i < len && is_ident_char((unsigned char)line[i])) i++;
                emit_span(line + start, i - start, C_TYPE, show_tabs, out);
                continue;
            }
            i = emit_quoted_string(line, len, i, '\'', st->lang != LANG_SHELL, show_tabs, out);
            continue;
        }

        /* Backtick strings */
        if (spec.has_backtick && line[i] == '`') {
            size_t start = i++;
            bool closed = false;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len && st->lang != LANG_GO) {
                    i += 2;
                    continue;
                }
                if (line[i] == '`') {
                    i++;
                    closed = true;
                    break;
                }
                i++;
            }
            if (!closed) {
                st->in_backtick_str = true;
            }
            emit_span(line + start, i - start, C_STRING, show_tabs, out);
            continue;
        }

        /* Dollar variables ($VAR, ${VAR}, $1, $?) */
        if (spec.has_dollar_var && line[i] == '$') {
            size_t start = i++;
            if (i < len && line[i] == '{') {
                while (i < len && line[i] != '}') i++;
                if (i < len) i++;
            } else if (i < len && (is_ident_start((unsigned char)line[i]) ||
                                   isdigit((unsigned char)line[i]) ||
                                   line[i] == '?' || line[i] == '$' ||
                                   line[i] == '@' || line[i] == '*' || line[i] == '#')) {
                if (is_ident_start((unsigned char)line[i])) {
                    while (i < len && is_ident_char((unsigned char)line[i])) i++;
                } else {
                    i++;
                }
            }
            emit_span(line + start, i - start, C_VAR, show_tabs, out);
            continue;
        }

        /* Numbers */
        if (isdigit((unsigned char)line[i])) {
            size_t start = i;
            i = scan_number(line, len, i);
            emit_span(line + start, i - start, C_NUMBER, show_tabs, out);
            continue;
        }

        /* Identifiers, keywords, types, constants, function calls */
        if (is_ident_start((unsigned char)line[i])) {
            size_t start = i;
            while (i < len && is_ident_char((unsigned char)line[i])) i++;
            size_t wlen = i - start;

            const char *color = NULL;
            if (word_in_list(line + start, wlen, spec.keywords, spec.case_insensitive)) {
                color = C_KEYWORD;
            } else if (word_in_list(line + start, wlen, spec.types, spec.case_insensitive)) {
                color = C_TYPE;
            } else if (word_in_list(line + start, wlen, spec.consts, spec.case_insensitive)) {
                color = C_CONST;
            } else if (i < len && line[i] == '(') {
                color = C_FUNC;
            } else if (st->lang == LANG_RUST && i < len && line[i] == '!') {
                /* Rust macro invocation e.g. println! */
                i++;
                wlen++;
                color = C_PREPROC;
            } else if (is_all_caps_const(line + start, wlen)) {
                color = C_CONST;
            } else if (st->lang == LANG_ASM && i < len && line[i] == ':') {
                color = C_FUNC;
            }

            emit_span(line + start, wlen, color, show_tabs, out);
            continue;
        }

        emit_ch(line[i++], show_tabs, NULL, out);
    }
}

/* ---------- Public Entry Point ---------- */

void syntax_highlight_line(SyntaxState *st, const char *line, size_t len,
                           bool show_tabs, FILE *out) {
    if (!st || !line || len == 0) {
        return;
    }
    switch (st->lang) {
        case LANG_PLAIN:
            emit_span(line, len, NULL, show_tabs, out);
            break;
        case LANG_DIFF:
            highlight_diff_line(line, len, show_tabs, out);
            break;
        case LANG_JSON:
            highlight_json_line(line, len, show_tabs, out);
            break;
        case LANG_YAML:
            highlight_yaml_line(line, len, show_tabs, out);
            break;
        case LANG_TOML:
            highlight_toml_line(line, len, show_tabs, out);
            break;
        case LANG_MAKEFILE:
            highlight_makefile_line(line, len, show_tabs, out);
            break;
        case LANG_HTML:
            highlight_html_line(st, line, len, show_tabs, out);
            break;
        case LANG_CSS:
            highlight_css_line(st, line, len, show_tabs, out);
            break;
        case LANG_MARKDOWN:
            highlight_markdown_line(st, line, len, show_tabs, out);
            break;
        case LANG_LOG:
            highlight_log_line(line, len, show_tabs, out);
            break;
        default:
            highlight_code_line(st, line, len, show_tabs, out);
            break;
    }
}
