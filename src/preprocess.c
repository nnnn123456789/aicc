#include "aicc.h"

// System-header search paths for `#include <...>`. Kept simple: the
// aicc repo bundles its own tiny `include/` directory, and we resolve
// relative to it here. A -I option could extend this list later.
static const char *sys_include_paths[] = {
    "include/",
    "/Users/yuanzm/Desktop/AICC/include/",
    NULL,
};

static int file_exists(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    fclose(fp);
    return 1;
}

static char *search_sys_header(const char *name) {
    for (int i = 0; sys_include_paths[i]; i++) {
        int plen = strlen(sys_include_paths[i]);
        int nlen = strlen(name);
        char *buf = calloc(plen + nlen + 1, 1);
        memcpy(buf, sys_include_paths[i], plen);
        memcpy(buf + plen, name, nlen);
        if (file_exists(buf)) return buf;
        free(buf);
    }
    return NULL;
}

// Minimal C preprocessor. Supports:
//   #include "file"
//   #define NAME token-list
//   #undef NAME
//   #ifdef NAME / #ifndef NAME / #else / #endif
//   #if <int-literal-or-macro> / #else / #endif     (very simplified)
//
// Not supported: function-like macros, `defined` operator, #elif,
// token pasting, stringizing, system-path #include <...>.

typedef struct Macro Macro;
struct Macro {
    Macro *next;
    char *name;
    int is_defined;  // 0 means the name was shadowed by #undef
    Token *body;     // replacement tokens, possibly NULL even when defined
};
static Macro *macros;

static Macro *find_macro(Token *tok) {
    if (tok->kind != TK_IDENT && tok->kind != TK_KEYWORD)
        return NULL;
    for (Macro *m = macros; m; m = m->next)
        if ((int)strlen(m->name) == tok->len && !memcmp(m->name, tok->loc, tok->len))
            return m;
    return NULL;
}

static void add_macro(char *name, int is_defined, Token *body) {
    Macro *m = calloc(1, sizeof(Macro));
    m->name = name;
    m->is_defined = is_defined;
    m->body = body;
    m->next = macros;
    macros = m;
}

static Token *copy_token(Token *t) {
    Token *c = calloc(1, sizeof(Token));
    *c = *t;
    c->next = NULL;
    return c;
}

// Copy the tokens from `tok` up to (but not including) the next
// at_bol token or EOF. Returns the copied list and advances *rest.
static Token *copy_line(Token **rest, Token *tok) {
    Token head = {0};
    Token *cur = &head;
    while (tok->kind != TK_EOF && !tok->at_bol) {
        cur = cur->next = copy_token(tok);
        tok = tok->next;
    }
    cur->next = NULL;
    *rest = tok;
    return head.next;
}

// Advance through a skipped #if/#ifdef branch. Stops at the matching
// #else, #endif, or EOF, with nesting handled.
static Token *skip_cond(Token *tok) {
    while (tok->kind != TK_EOF) {
        if (tok->at_bol && equal(tok, "#") && tok->next) {
            Token *d = tok->next;
            if (equal(d, "if") || equal(d, "ifdef") || equal(d, "ifndef")) {
                tok = skip_cond(d->next);
                if (tok->kind != TK_EOF) tok = tok->next;  // past #endif
                continue;
            }
            if (equal(d, "else") || equal(d, "endif"))
                return tok;
        }
        tok = tok->next;
    }
    return tok;
}

// Lazily register the predefined object-like macros. Called on the
// first preprocess() invocation per process.
static int predefined_ready;

static void define_predefined_num(char *name, char *num_str) {
    Token *body = tokenize(strdup(num_str));
    // trim the trailing TK_EOF so it doesn't leak into expansions
    if (body->kind == TK_EOF) {
        body = NULL;
    } else {
        Token *t = body;
        while (t->next && t->next->kind != TK_EOF) t = t->next;
        t->next = NULL;
    }
    add_macro(strdup(name), 1, body);
}

static void define_predefined(void) {
    if (predefined_ready) return;
    predefined_ready = 1;

    define_predefined_num("__APPLE__",       "1");
    define_predefined_num("__aarch64__",     "1");
    define_predefined_num("__arm64__",       "1");
    define_predefined_num("__AICC__",        "1");
    define_predefined_num("__STDC__",        "1");
    define_predefined_num("__STDC_HOSTED__", "1");
}

// Build a fresh TK_NUM token for use as a macro replacement.
static Token *new_num_token(long val, Token *like) {
    Token *t = calloc(1, sizeof(Token));
    t->kind = TK_NUM;
    t->val = val;
    // Use the callsite's own source location so that error reporting
    // still points at something meaningful.
    t->loc = like->loc;
    t->len = like->len;
    t->file = like->file;
    t->line_no = like->line_no;
    return t;
}

// Build a fresh TK_STR token holding `s` (not including the trailing NUL
// in the source text representation; the buffer we hand to `.str` does).
static Token *new_str_token(char *s, Token *like) {
    Token *t = calloc(1, sizeof(Token));
    t->kind = TK_STR;
    int len = strlen(s);
    char *buf = calloc(len + 1, 1);
    memcpy(buf, s, len);
    t->str = buf;
    t->ty = array_of(ty_char, len + 1);
    t->loc = like->loc;
    t->len = like->len;
    t->file = like->file;
    t->line_no = like->line_no;
    return t;
}

// Handle __FILE__ / __LINE__ expansion directly from the token's own
// source location. Returns NULL if the identifier isn't one of these.
static Token *expand_builtin(Token *tok) {
    if (tok->kind != TK_IDENT) return NULL;
    if (tok->len == 8 && !memcmp(tok->loc, "__FILE__", 8))
        return new_str_token(tok->file ? tok->file : "<unknown>", tok);
    if (tok->len == 8 && !memcmp(tok->loc, "__LINE__", 8))
        return new_num_token(tok->line_no, tok);
    return NULL;
}

Token *preprocess(Token *tok) {
    define_predefined();
    Token head = {0};
    Token *cur = &head;

    while (tok && tok->kind != TK_EOF) {
        // Preprocessor directive
        if (tok->at_bol && equal(tok, "#")) {
            Token *directive = tok->next;

            if (equal(directive, "include")) {
                Token *arg = directive->next;
                char *path = NULL;

                if (arg->kind == TK_STR) {
                    path = arg->str;
                    if (path[0] != '/' && tok->file) {
                        char *slash = strrchr(tok->file, '/');
                        if (slash) {
                            int dlen = slash - tok->file + 1;
                            char *buf = calloc(dlen + strlen(path) + 1, 1);
                            memcpy(buf, tok->file, dlen);
                            strcat(buf, path);
                            path = buf;
                        }
                    }
                    tok = arg->next;
                } else if (equal(arg, "<")) {
                    // The raw source text between '<' and '>' is the
                    // filename. All tokens come from the same file, so
                    // we can rebuild the name from their .loc pointers.
                    Token *start = arg->next;
                    Token *end = start;
                    while (!equal(end, ">")) {
                        if (end->kind == TK_EOF || end->at_bol)
                            error_tok(arg, "unterminated #include <...>");
                        end = end->next;
                    }
                    int flen = end->loc - start->loc;
                    char *fname = calloc(flen + 1, 1);
                    memcpy(fname, start->loc, flen);

                    path = search_sys_header(fname);
                    if (!path)
                        error_tok(arg, "cannot find system header");
                    tok = end->next;
                } else {
                    error_tok(arg, "expected \"filename\" or <filename> after #include");
                }

                Token *included = preprocess(tokenize_file(path));
                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;

                while (included && included->kind != TK_EOF) {
                    cur = cur->next = included;
                    included = included->next;
                }
                continue;
            }

            if (equal(directive, "define")) {
                Token *name_tok = directive->next;
                if (name_tok->kind != TK_IDENT && name_tok->kind != TK_KEYWORD)
                    error_tok(name_tok, "macro name must be an identifier");
                char *name = strndup(name_tok->loc, name_tok->len);
                Token *body = copy_line(&tok, name_tok->next);
                add_macro(name, 1, body);
                continue;
            }

            if (equal(directive, "undef")) {
                Token *name_tok = directive->next;
                if (name_tok->kind != TK_IDENT && name_tok->kind != TK_KEYWORD)
                    error_tok(name_tok, "macro name must be an identifier");
                char *name = strndup(name_tok->loc, name_tok->len);
                add_macro(name, 0, NULL);
                // skip to end of line
                tok = name_tok->next;
                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;
                continue;
            }

            if (equal(directive, "ifdef") || equal(directive, "ifndef")) {
                int want = equal(directive, "ifdef") ? 1 : 0;
                Token *name_tok = directive->next;
                Macro *m = find_macro(name_tok);
                int defined = m && m->is_defined;
                tok = name_tok->next;
                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;

                if (defined == want) {
                    // keep this branch; skip the else (if any) until #endif
                    // (handled naturally when we reach #else/#endif below)
                } else {
                    tok = skip_cond(tok);
                    if (equal(tok->next, "else")) {
                        tok = tok->next->next;
                        while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;
                    }
                }
                continue;
            }

            if (equal(directive, "if")) {
                // Evaluate a very limited expression: single integer or
                // single macro name (defined = non-zero).
                Token *arg = directive->next;
                long val = 0;
                if (arg->kind == TK_NUM) val = arg->val;
                else {
                    Macro *m = find_macro(arg);
                    val = (m && m->is_defined) ? 1 : 0;
                }
                tok = arg->next;
                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;

                if (val == 0) {
                    tok = skip_cond(tok);
                    if (equal(tok->next, "else")) {
                        tok = tok->next->next;
                        while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;
                    }
                }
                continue;
            }

            if (equal(directive, "else")) {
                // Reaching #else at top-level means we're ending the
                // "kept" branch; skip to matching #endif.
                tok = skip_cond(directive->next);
                continue;
            }

            if (equal(directive, "endif")) {
                tok = directive->next;
                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;
                continue;
            }

            error_tok(tok, "unknown preprocessor directive");
        }

        // Regular token. Check for macro expansion.
        Token *builtin = expand_builtin(tok);
        if (builtin) {
            cur = cur->next = builtin;
            tok = tok->next;
            continue;
        }
        Macro *m = find_macro(tok);
        if (m && m->is_defined) {
            for (Token *b = m->body; b; b = b->next) {
                Token *c = copy_token(b);
                cur = cur->next = c;
            }
            tok = tok->next;
            continue;
        }

        cur = cur->next = tok;
        tok = tok->next;
    }

    cur->next = tok;  // EOF
    return head.next;
}
