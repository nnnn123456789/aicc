#include "aicc.h"
#include <time.h>

// System-header search paths for `#include <...>`. `-I <path>` entries
// from the command line are searched before the built-in defaults
// (`include/` and the bundled absolute path).
static char **sys_include_paths;
static int sys_include_count;
static int sys_include_cap;
static int sys_defaults_added;

static void push_sys_include(const char *path) {
    if (sys_include_count == sys_include_cap) {
        sys_include_cap = sys_include_cap ? sys_include_cap * 2 : 4;
        sys_include_paths =
            realloc(sys_include_paths, sys_include_cap * sizeof(char *));
    }
    sys_include_paths[sys_include_count++] = (char *)path;
}

// Track every file opened via #include so -M / -MM / -MD can emit
// make-style dependency info. Deduplicated on first-seen basis;
// order preserves the textual include order.
static char **dep_paths;
static int dep_count;
static int dep_cap;

void dep_record(const char *path) {
    for (int i = 0; i < dep_count; i++)
        if (!strcmp(dep_paths[i], path)) return;
    if (dep_count == dep_cap) {
        dep_cap = dep_cap ? dep_cap * 2 : 8;
        dep_paths = realloc(dep_paths, dep_cap * sizeof(char *));
    }
    dep_paths[dep_count++] = strdup(path);
}

char **dep_get_paths(int *count) {
    *count = dep_count;
    return dep_paths;
}

// A path counts as "system" (excluded by -MM) when it starts with a
// system prefix: aicc's bundled include dir, anything under /usr, or
// anything under /Library (Xcode SDK roots on macOS live there).
int dep_is_system(const char *path) {
    if (!path) return 0;
    if (!strncmp(path, "/usr/",        5)) return 1;
    if (!strncmp(path, "/Library/",    9)) return 1;
    if (!strncmp(path, "/Applications/",14)) return 1;
    // Bundled include/ directory: any dep path whose last `/include/`
    // segment comes from a system search path.
    for (int i = 0; i < sys_include_count; i++) {
        int plen = (int)strlen(sys_include_paths[i]);
        if (plen && !strncmp(path, sys_include_paths[i], plen))
            return 1;
    }
    return 0;
}

void add_sys_include_path(const char *path) {
    push_sys_include(path);
}

static void ensure_sys_defaults(void) {
    if (sys_defaults_added) return;
    sys_defaults_added = 1;
    push_sys_include("include/");
    push_sys_include("/Users/yuanzm/Desktop/AICC/include/");
}

static int file_exists(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    fclose(fp);
    return 1;
}

static char *search_sys_header(const char *name) {
    ensure_sys_defaults();
    for (int i = 0; i < sys_include_count; i++) {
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

typedef struct MacroParam MacroParam;
struct MacroParam {
    MacroParam *next;
    char *name;
};

typedef struct MacroArg MacroArg;
struct MacroArg {
    MacroArg *next;
    char *name;
    Token *tok;      // the argument's token list, NULL-terminated
};

typedef struct Macro Macro;
struct Macro {
    Macro *next;
    char *name;
    int is_defined;   // 0 means the name was shadowed by #undef
    int is_func;      // 1 = function-like, 0 = object-like
    int is_variadic;  // 1 if the last param is `...`
    MacroParam *params;
    Token *body;      // replacement tokens, possibly NULL even when defined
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

static Token *copy_token(Token *t);

static Macro *add_macro_func(char *name, MacroParam *params, int is_variadic, Token *body) {
    Macro *m = calloc(1, sizeof(Macro));
    m->name = name;
    m->is_defined = 1;
    m->is_func = 1;
    m->is_variadic = is_variadic;
    m->params = params;
    m->body = body;
    m->next = macros;
    macros = m;
    return m;
}

// Read macro parameters after the opening '('. Returns the list;
// advances *rest past the closing ')'. A trailing `...` becomes an
// explicit parameter named "__VA_ARGS__", and *is_variadic_out is set.
static MacroParam *read_macro_params(Token **rest, Token *tok, int *is_variadic_out) {
    *is_variadic_out = 0;
    MacroParam head = {0};
    MacroParam *cur = &head;
    while (!equal(tok, ")")) {
        if (cur != &head) {
            if (!equal(tok, ",")) error_tok(tok, "expected ',' in macro params");
            tok = tok->next;
        }
        if (equal(tok, "...")) {
            *is_variadic_out = 1;
            MacroParam *p = calloc(1, sizeof(MacroParam));
            p->name = "__VA_ARGS__";
            cur = cur->next = p;
            tok = tok->next;
            break;
        }
        if (tok->kind != TK_IDENT && tok->kind != TK_KEYWORD)
            error_tok(tok, "expected macro parameter name");
        MacroParam *p = calloc(1, sizeof(MacroParam));
        p->name = strndup(tok->loc, tok->len);
        cur = cur->next = p;
        tok = tok->next;
    }
    *rest = tok->next;
    return head.next;
}

// Read one macro argument: tokens up to a comma-or-right-paren at
// nesting depth 0. Returns a NUL-terminated copy of those tokens.
static Token *read_macro_arg(Token **rest, Token *tok) {
    Token head = {0};
    Token *cur = &head;
    int depth = 0;
    while (tok->kind != TK_EOF) {
        if (depth == 0 && (equal(tok, ",") || equal(tok, ")"))) break;
        if (equal(tok, "(")) depth++;
        else if (equal(tok, ")")) depth--;
        cur = cur->next = copy_token(tok);
        tok = tok->next;
    }
    cur->next = NULL;
    *rest = tok;
    return head.next;
}

// Read tokens for the variadic rest of a macro's arg list: everything
// up to the matching ')' at paren depth 0, commas included.
static Token *read_macro_arg_rest(Token **rest, Token *tok) {
    Token head = {0};
    Token *cur = &head;
    int depth = 0;
    while (tok->kind != TK_EOF) {
        if (depth == 0 && equal(tok, ")")) break;
        if (equal(tok, "(")) depth++;
        else if (equal(tok, ")")) depth--;
        cur = cur->next = copy_token(tok);
        tok = tok->next;
    }
    cur->next = NULL;
    *rest = tok;
    return head.next;
}

// Read all function-macro arguments starting after '('. Produces one
// MacroArg per formal param; if the macro is variadic, the last param
// (__VA_ARGS__) absorbs the rest. *rest advances past ')'.
static MacroArg *read_macro_args(Token **rest, Token *tok, MacroParam *params, int is_variadic) {
    MacroArg head = {0};
    MacroArg *cur = &head;

    // Count formal params so we can identify the variadic one.
    int nparams = 0;
    for (MacroParam *p = params; p; p = p->next) nparams++;

    int i = 0;
    for (MacroParam *p = params; p; p = p->next, i++) {
        if (cur != &head) {
            // For a variadic macro's last (variadic) parameter, the
            // caller may omit the trailing comma when passing zero extra
            // arguments: `FOO(fixed)` → __VA_ARGS__ = empty.
            if (!equal(tok, ",")) {
                if (is_variadic && i == nparams - 1) {
                    // create an empty __VA_ARGS__ arg
                    MacroArg *a = calloc(1, sizeof(MacroArg));
                    a->name = p->name;
                    a->tok = NULL;
                    cur = cur->next = a;
                    break;
                }
                error_tok(tok, "too few macro args");
            }
            tok = tok->next;
        }
        MacroArg *a = calloc(1, sizeof(MacroArg));
        a->name = p->name;
        if (is_variadic && i == nparams - 1)
            a->tok = read_macro_arg_rest(&tok, tok);
        else
            a->tok = read_macro_arg(&tok, tok);
        cur = cur->next = a;
    }
    if (!equal(tok, ")")) error_tok(tok, "expected ')'");
    *rest = tok->next;
    return head.next;
}

static MacroArg *find_arg(MacroArg *args, Token *tok) {
    if (tok->kind != TK_IDENT && tok->kind != TK_KEYWORD) return NULL;
    for (MacroArg *a = args; a; a = a->next)
        if ((int)strlen(a->name) == tok->len &&
            !memcmp(a->name, tok->loc, tok->len))
            return a;
    return NULL;
}

// Turn a token list into a single string-literal token whose contents
// are the source text of those tokens separated by a single space.
static Token *stringize_tokens(Token *tokens, Token *like) {
    int cap = 64, len = 0;
    char *buf = calloc(cap, 1);
    for (Token *t = tokens; t; t = t->next) {
        int need = t->len + 2;
        while (len + need >= cap) { cap *= 2; buf = realloc(buf, cap); }
        if (len) buf[len++] = ' ';
        memcpy(buf + len, t->loc, t->len);
        len += t->len;
    }
    buf[len] = '\0';

    Token *s = calloc(1, sizeof(Token));
    s->kind = TK_STR;
    s->str = buf;
    s->ty = array_of(ty_char, len + 1);
    s->loc = like->loc;
    s->len = like->len;
    s->file = like->file;
    s->line_no = like->line_no;
    return s;
}

// Paste the text of `a` and `b` into one blob, tokenize the result,
// and return whatever the scanner found (should normally be a single
// token, but we don't insist).
static Token *paste_tokens(Token *a, Token *b) {
    int alen = a ? a->len : 0;
    int blen = b ? b->len : 0;
    char *buf = calloc(alen + blen + 2, 1);
    if (a) memcpy(buf, a->loc, alen);
    if (b) memcpy(buf + alen, b->loc, blen);
    buf[alen + blen] = '\n';   // tokenizer expects a terminating newline
    buf[alen + blen + 1] = '\0';

    Token *tok = tokenize(buf);
    Token *head = tok;
    if (!head || head->kind == TK_EOF) return NULL;
    Token *t = head;
    while (t->next && t->next->kind != TK_EOF) t = t->next;
    t->next = NULL;
    return head;
}

// Append a fresh copy of `src` to the output. Returns the new tail.
static Token *append_copy(Token *cur, Token *src) {
    for (Token *t = src; t; t = t->next)
        cur = cur->next = copy_token(t);
    return cur;
}

// Substitute macro arg tokens into `body`, returning a fresh list.
// Handles `#PARAM` (stringize) and `A ## B` (token paste).
static Token *subst_macro_body(Token *body, MacroArg *args) {
    Token head = {0};
    Token *cur = &head;

    Token *t = body;
    while (t) {
        // `__VA_OPT__(content)` — C23/GCC: expand `content` iff __VA_ARGS__
        // is non-empty, otherwise emit nothing.
        if (equal(t, "__VA_OPT__") && t->next && equal(t->next, "(")) {
            int va_nonempty = 0;
            for (MacroArg *a = args; a; a = a->next)
                if (!strcmp(a->name, "__VA_ARGS__") &&
                    a->tok && a->tok->kind != TK_EOF)
                    { va_nonempty = 1; break; }
            Token inner_head = {0};
            Token *inner_cur = &inner_head;
            int depth = 1;
            t = t->next->next;  // skip '__VA_OPT__' and '('
            while (t && depth > 0) {
                if (equal(t, "(")) depth++;
                else if (equal(t, ")")) { if (--depth == 0) { t = t->next; break; } }
                if (depth > 0) inner_cur = inner_cur->next = copy_token(t);
                t = t->next;
            }
            inner_cur->next = NULL;
            if (va_nonempty && inner_head.next) {
                Token *expanded = subst_macro_body(inner_head.next, args);
                if (expanded) {
                    cur->next = expanded;
                    while (cur->next) cur = cur->next;
                }
            }
            continue;
        }

        // `#PARAM` → string literal of PARAM's tokens.
        if (equal(t, "#") && t->next) {
            MacroArg *a = find_arg(args, t->next);
            if (a) {
                cur = cur->next = stringize_tokens(a->tok, t);
                t = t->next->next;
                continue;
            }
        }

        // Emit the current token (param-substituted if applicable) as
        // a sub-list so we can still grab its tail for `##`.
        Token sub_head = {0};
        Token *sub = &sub_head;
        MacroArg *a = find_arg(args, t);
        if (a) {
            sub = append_copy(sub, a->tok);
        } else {
            sub = sub->next = copy_token(t);
        }

        // Handle a chain of `##` on the right.
        while (t->next && equal(t->next, "##") && t->next->next) {
            Token *rhs_tok = t->next->next;
            // RHS may be a parameter: substitute first.
            Token rhs_head = {0};
            Token *rhs = &rhs_head;
            MacroArg *ra = find_arg(args, rhs_tok);
            if (ra) rhs = append_copy(rhs, ra->tok);
            else    rhs = rhs->next = copy_token(rhs_tok);

            if (rhs_head.next) {
                // Last emitted token on the LHS fuses with the first
                // token of the RHS.
                Token *lhs_last = &sub_head;
                while (lhs_last->next) lhs_last = lhs_last->next;

                if (lhs_last != &sub_head) {
                    Token *pasted = paste_tokens(lhs_last, rhs_head.next);
                    // Remove lhs_last, replace with pasted + rest of RHS.
                    // Find the element pointing to lhs_last.
                    Token *prev = &sub_head;
                    while (prev->next != lhs_last) prev = prev->next;
                    prev->next = pasted;
                    if (pasted) {
                        Token *ptail = pasted;
                        while (ptail->next) ptail = ptail->next;
                        ptail->next = rhs_head.next->next;
                    } else {
                        prev->next = rhs_head.next->next;
                    }
                } else {
                    // Nothing to paste onto; just take RHS.
                    sub_head.next = rhs_head.next;
                }
                // Advance sub to the tail.
                sub = &sub_head;
                while (sub->next) sub = sub->next;
            }

            t = t->next->next;   // past the '##' and the RHS body token
        }

        // Splice the sub-list onto the main output.
        if (sub_head.next) {
            cur->next = sub_head.next;
            cur = sub;
        }
        t = t->next;
    }

    cur->next = NULL;
    return head.next;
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

// Advance through a skipped branch until we hit an alternative at the
// same #if-nesting level: #elif, #else, or #endif. Nested #if's are
// consumed entirely.
static Token *skip_cond(Token *tok) {
    while (tok->kind != TK_EOF) {
        if (tok->at_bol && equal(tok, "#") && tok->next) {
            Token *d = tok->next;
            if (equal(d, "if") || equal(d, "ifdef") || equal(d, "ifndef")) {
                tok = skip_cond(d->next);
                if (tok->kind != TK_EOF) tok = tok->next;  // past #endif
                continue;
            }
            if (equal(d, "elif") || equal(d, "else") || equal(d, "endif"))
                return tok;
        }
        tok = tok->next;
    }
    return tok;
}

// Skip tokens to the end of the current source line.
static Token *skip_to_next_line(Token *tok) {
    while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;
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

// Define `name` from a body source fragment. The body is tokenized
// and stripped of TK_EOF the same way as define_predefined_num.
void add_macro_from_string(const char *name, const char *body_src) {
    Token *body = tokenize(strdup(body_src));
    if (body->kind == TK_EOF) {
        body = NULL;
    } else {
        Token *t = body;
        while (t->next && t->next->kind != TK_EOF) t = t->next;
        t->next = NULL;
    }
    add_macro(strdup(name), 1, body);
}

// Remove `name` from the macro table by re-adding it as undefined.
void undef_macro(const char *name) {
    add_macro(strdup(name), 0, NULL);
}

// Register a function-like macro from plain C source strings. The
// param list "a, b" and body "(a)" are each tokenised and wired
// into the macro table the same way the #define path does it.
static void add_builtin_func_macro(const char *name,
                                   const char *params_src,
                                   const char *body_src) {
    int is_variadic = 0;
    MacroParam *params = NULL;
    if (*params_src) {
        Token *pt = tokenize(strdup(params_src));
        MacroParam head = {0};
        MacroParam *cur = &head;
        while (pt && pt->kind != TK_EOF) {
            if (cur != &head) {
                if (!equal(pt, ","))
                    error_tok(pt, "builtin macro: expected ','");
                pt = pt->next;
            }
            if (equal(pt, "...")) {
                is_variadic = 1;
                MacroParam *p = calloc(1, sizeof(MacroParam));
                p->name = "__VA_ARGS__";
                cur = cur->next = p;
                pt = pt->next;
                break;
            }
            MacroParam *p = calloc(1, sizeof(MacroParam));
            p->name = strndup(pt->loc, pt->len);
            cur = cur->next = p;
            pt = pt->next;
        }
        params = head.next;
    }

    Token *body = NULL;
    if (*body_src) {
        body = tokenize(strdup(body_src));
        if (body && body->kind == TK_EOF) {
            body = NULL;
        } else if (body) {
            Token *t = body;
            while (t->next && t->next->kind != TK_EOF) t = t->next;
            t->next = NULL;
        }
    }
    add_macro_func(strdup(name), params, is_variadic, body);
}

void init_predefined_macros(void) {
    if (predefined_ready) return;
    predefined_ready = 1;

    define_predefined_num("__APPLE__",       "1");
    define_predefined_num("__aarch64__",     "1");
    define_predefined_num("__arm64__",       "1");
    define_predefined_num("__AICC__",        "1");
    define_predefined_num("__STDC__",        "1");
    define_predefined_num("__STDC_HOSTED__", "1");
    define_predefined_num("__STDC_VERSION__", "201112L");
    define_predefined_num("__SIZEOF_INT__",     "4");
    define_predefined_num("__SIZEOF_LONG__",    "8");
    define_predefined_num("__SIZEOF_SHORT__",   "2");
    define_predefined_num("__SIZEOF_POINTER__", "8");
    define_predefined_num("__SIZEOF_SIZE_T__",  "8");
    define_predefined_num("__SIZEOF_PTRDIFF_T__", "8");
    define_predefined_num("__LP64__",           "1");

    // Build __DATE__ / __TIME__ from the aicc process's wall clock.
    // Stored as string literals so user code sees them as `char *`.
    time_t now = time(NULL);
    struct tm *tm_now = localtime(&now);
    char date_buf[32] = {0};
    char time_buf[32] = {0};
    if (tm_now) {
        strftime(date_buf, sizeof(date_buf), "\"%b %e %Y\"", tm_now);
        strftime(time_buf, sizeof(time_buf), "\"%H:%M:%S\"", tm_now);
    } else {
        strcpy(date_buf, "\"??? ?? ????\"");
        strcpy(time_buf, "\"??:??:??\"");
    }
    add_macro_from_string("__DATE__", date_buf);
    add_macro_from_string("__TIME__", time_buf);

    // Compiler-builtin macros: real compilers lower these to CPU
    // intrinsics / branch hints. aicc has no optimiser, so it
    // satisfies the observable C-level contract via macros so
    // that clever code feature-detecting `__builtin_*` parses and
    // still behaves correctly on the non-hint path.
    //
    //   __builtin_expect(e, v)        returns e, no hint
    //   __builtin_unreachable()       becomes (void)0
    //   __builtin_constant_p(x)       always 0 (no const prop)
    //   __builtin_types_compatible_p  always 0 — compat shims
    //                                 fall through to portable
    //   __builtin_offsetof(T, m)      classic &((T *)0)->m trick
    add_builtin_func_macro("__builtin_expect",             "a, b", "(a)");
    add_builtin_func_macro("__builtin_unreachable",        "",     "((void)0)");
    add_builtin_func_macro("__builtin_constant_p",         "x",    "0");
    add_builtin_func_macro("__builtin_types_compatible_p", "a, b", "0");
    add_builtin_func_macro("__builtin_offsetof",           "T, m", "((long)&(((T *)0)->m))");

    // Bit-counting builtins via statement expressions.
    //   popcount: Kernighan's clear-lowest-set-bit trick
    //   clz / clzl: scan from MSB until a 1 bit is found
    //   ctz / ctzl: scan from LSB until a 1 bit is found
    //   bswap / bswap32 / bswap64: byte reversal
    //   abs / labs / llabs: absolute value
    add_builtin_func_macro("__builtin_popcount",  "x",
        "({ unsigned __v=(unsigned)(x); int __n=0; while(__v){__v&=__v-1;__n++;} __n; })");
    add_builtin_func_macro("__builtin_popcountl", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; while(__v){__v&=__v-1;__n++;} __n; })");
    add_builtin_func_macro("__builtin_popcountll", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; while(__v){__v&=__v-1;__n++;} __n; })");
    add_builtin_func_macro("__builtin_clz",  "x",
        "({ unsigned __v=(unsigned)(x); int __n=0; if(!__v) __n=32; else { while(!(__v&0x80000000u)){__v<<=1;__n++;} } __n; })");
    add_builtin_func_macro("__builtin_clzl", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; if(!__v) __n=64; else { while(!(__v&0x8000000000000000ul)){__v<<=1;__n++;} } __n; })");
    add_builtin_func_macro("__builtin_clzll", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; if(!__v) __n=64; else { while(!(__v&0x8000000000000000ul)){__v<<=1;__n++;} } __n; })");
    add_builtin_func_macro("__builtin_ctz",  "x",
        "({ unsigned __v=(unsigned)(x); int __n=0; if(!__v) __n=32; else { while(!(__v&1u)){__v>>=1;__n++;} } __n; })");
    add_builtin_func_macro("__builtin_ctzl", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; if(!__v) __n=64; else { while(!(__v&1ul)){__v>>=1;__n++;} } __n; })");
    add_builtin_func_macro("__builtin_ctzll", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; if(!__v) __n=64; else { while(!(__v&1ul)){__v>>=1;__n++;} } __n; })");
    // ffs(x): position of least-significant 1 bit, 1-based; 0 if x==0.
    add_builtin_func_macro("__builtin_ffs",  "x",
        "({ unsigned __v=(unsigned)(x); int __n=0; if(__v) { while(!(__v&1u)){__v>>=1;__n++;} __n+=1; } __n; })");
    add_builtin_func_macro("__builtin_ffsl", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; if(__v) { while(!(__v&1ul)){__v>>=1;__n++;} __n+=1; } __n; })");
    add_builtin_func_macro("__builtin_ffsll","x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; if(__v) { while(!(__v&1ul)){__v>>=1;__n++;} __n+=1; } __n; })");
    // parity(x): low bit of popcount (0 or 1).
    add_builtin_func_macro("__builtin_parity",  "x",
        "({ unsigned __v=(unsigned)(x); int __n=0; while(__v){__v&=__v-1;__n++;} __n&1; })");
    add_builtin_func_macro("__builtin_parityl", "x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; while(__v){__v&=__v-1;__n++;} __n&1; })");
    add_builtin_func_macro("__builtin_parityll","x",
        "({ unsigned long __v=(unsigned long)(x); int __n=0; while(__v){__v&=__v-1;__n++;} __n&1; })");
    add_builtin_func_macro("__builtin_bswap16", "x",
        "({ unsigned __v=(unsigned)(x); (unsigned short)(((__v>>8)&0xffu)|((__v<<8)&0xff00u)); })");
    add_builtin_func_macro("__builtin_bswap32", "x",
        "({ unsigned __v=(unsigned)(x); ((__v>>24)|((__v>>8)&0xff00u)|((__v<<8)&0xff0000u)|(__v<<24)); })");
    add_builtin_func_macro("__builtin_bswap64", "x",
        "({ unsigned long __v=(unsigned long)(x); ((__v>>56)|((__v>>40)&0xff00ul)|((__v>>24)&0xff0000ul)|((__v>>8)&0xff000000ul)|((__v<<8)&0xff00000000ul)|((__v<<24)&0xff0000000000ul)|((__v<<40)&0xff000000000000ul)|(__v<<56)); })");
    add_builtin_func_macro("__builtin_abs",   "x", "((x)<0?-(x):(x))");
    add_builtin_func_macro("__builtin_labs",  "x", "((x)<0?-(x):(x))");
    add_builtin_func_macro("__builtin_llabs", "x", "((x)<0?-(x):(x))");

    // C23 `nullptr`: a null pointer constant. aicc has no separate
    // `nullptr_t`, so nullptr lowers to `((void*)0)` which is
    // assignable to any pointer and compares equal to any null.
    add_macro_from_string("nullptr", "((void*)0)");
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
// Monotonically-increasing counter returned by `__COUNTER__`. Each
// expansion site produces the next integer.
static long counter_val;

// Per-preprocess state for `#line N "file"` and `__BASE_FILE__`.
// `line_delta` is added to every subsequent token's line_no until
// another `#line` resets it; `line_file` (when non-NULL) overrides
// the reported path.
static int   line_delta;
static char *line_file;
static char *base_file_path;

void aicc_set_base_file(const char *path) {
    base_file_path = strdup(path ? path : "<stdin>");
}

// Depth tracking for __INCLUDE_LEVEL__ and for #pragma once dedup.
static int  include_level;
#define MAX_PRAGMA_ONCE 256
static char *pragma_once_paths[MAX_PRAGMA_ONCE];
static int   pragma_once_count;

static Token *expand_builtin(Token *tok) {
    if (tok->kind != TK_IDENT) return NULL;
    if (tok->len == 8 && !memcmp(tok->loc, "__FILE__", 8))
        return new_str_token(tok->file ? tok->file : "<unknown>", tok);
    if (tok->len == 8 && !memcmp(tok->loc, "__LINE__", 8))
        return new_num_token(tok->line_no, tok);
    if (tok->len == 11 && !memcmp(tok->loc, "__COUNTER__", 11))
        return new_num_token(counter_val++, tok);
    if (tok->len == 13 && !memcmp(tok->loc, "__BASE_FILE__", 13))
        return new_str_token(base_file_path ? base_file_path : "<unknown>", tok);
    if (tok->len == 17 && !memcmp(tok->loc, "__INCLUDE_LEVEL__", 17))
        return new_num_token(include_level, tok);
    return NULL;
}

// -------------- #if expression evaluator ---------------------------------
//
// Parse and evaluate a C constant integer expression from a token list
// that has been stripped of the leading `#if`/`#elif` keyword. The list
// is terminated by a sentinel TK_EOF we inject. Macro expansion + the
// defined() operator are applied before recursive-descent parsing.

static long pp_expr(Token **tok);
static long pp_cond(Token **tok);
static long pp_logor(Token **tok);
static long pp_logand(Token **tok);
static long pp_bitor(Token **tok);
static long pp_bitxor(Token **tok);
static long pp_bitand(Token **tok);
static long pp_eq(Token **tok);
static long pp_rel(Token **tok);
static long pp_shift(Token **tok);
static long pp_add(Token **tok);
static long pp_mul(Token **tok);
static long pp_unary(Token **tok);
static long pp_primary(Token **tok);

static long pp_expr(Token **tok)   { return pp_cond(tok); }
static long pp_cond(Token **tok) {
    long c = pp_logor(tok);
    if (equal(*tok, "?")) {
        *tok = (*tok)->next;
        long t = pp_expr(tok);
        if (!equal(*tok, ":")) error_tok(*tok, "expected ':' in #if expression");
        *tok = (*tok)->next;
        long e = pp_cond(tok);
        return c ? t : e;
    }
    return c;
}
static long pp_logor(Token **tok) {
    long v = pp_logand(tok);
    while (equal(*tok, "||")) { *tok = (*tok)->next; long r = pp_logand(tok); v = v || r; }
    return v;
}
static long pp_logand(Token **tok) {
    long v = pp_bitor(tok);
    while (equal(*tok, "&&")) { *tok = (*tok)->next; long r = pp_bitor(tok); v = v && r; }
    return v;
}
static long pp_bitor(Token **tok) {
    long v = pp_bitxor(tok);
    while (equal(*tok, "|"))  { *tok = (*tok)->next; v |= pp_bitxor(tok); }
    return v;
}
static long pp_bitxor(Token **tok) {
    long v = pp_bitand(tok);
    while (equal(*tok, "^"))  { *tok = (*tok)->next; v ^= pp_bitand(tok); }
    return v;
}
static long pp_bitand(Token **tok) {
    long v = pp_eq(tok);
    while (equal(*tok, "&"))  { *tok = (*tok)->next; v &= pp_eq(tok); }
    return v;
}
static long pp_eq(Token **tok) {
    long v = pp_rel(tok);
    for (;;) {
        if (equal(*tok, "==")) { *tok = (*tok)->next; v = v == pp_rel(tok); continue; }
        if (equal(*tok, "!=")) { *tok = (*tok)->next; v = v != pp_rel(tok); continue; }
        return v;
    }
}
static long pp_rel(Token **tok) {
    long v = pp_shift(tok);
    for (;;) {
        if (equal(*tok, "<"))  { *tok = (*tok)->next; v = v <  pp_shift(tok); continue; }
        if (equal(*tok, "<=")) { *tok = (*tok)->next; v = v <= pp_shift(tok); continue; }
        if (equal(*tok, ">"))  { *tok = (*tok)->next; v = v >  pp_shift(tok); continue; }
        if (equal(*tok, ">=")) { *tok = (*tok)->next; v = v >= pp_shift(tok); continue; }
        return v;
    }
}
static long pp_shift(Token **tok) {
    long v = pp_add(tok);
    for (;;) {
        if (equal(*tok, "<<")) { *tok = (*tok)->next; v <<= pp_add(tok); continue; }
        if (equal(*tok, ">>")) { *tok = (*tok)->next; v >>= pp_add(tok); continue; }
        return v;
    }
}
static long pp_add(Token **tok) {
    long v = pp_mul(tok);
    for (;;) {
        if (equal(*tok, "+")) { *tok = (*tok)->next; v += pp_mul(tok); continue; }
        if (equal(*tok, "-")) { *tok = (*tok)->next; v -= pp_mul(tok); continue; }
        return v;
    }
}
static long pp_mul(Token **tok) {
    long v = pp_unary(tok);
    for (;;) {
        if (equal(*tok, "*")) { *tok = (*tok)->next; v *= pp_unary(tok); continue; }
        if (equal(*tok, "/")) { *tok = (*tok)->next; long r = pp_unary(tok); v = r ? v/r : 0; continue; }
        if (equal(*tok, "%")) { *tok = (*tok)->next; long r = pp_unary(tok); v = r ? v%r : 0; continue; }
        return v;
    }
}
static long pp_unary(Token **tok) {
    if (equal(*tok, "+")) { *tok = (*tok)->next; return  pp_unary(tok); }
    if (equal(*tok, "-")) { *tok = (*tok)->next; return -pp_unary(tok); }
    if (equal(*tok, "!")) { *tok = (*tok)->next; return !pp_unary(tok); }
    if (equal(*tok, "~")) { *tok = (*tok)->next; return ~pp_unary(tok); }
    return pp_primary(tok);
}
static long pp_primary(Token **tok) {
    Token *t = *tok;
    if (equal(t, "(")) {
        *tok = t->next;
        long v = pp_expr(tok);
        if (!equal(*tok, ")")) error_tok(*tok, "expected ')' in #if expression");
        *tok = (*tok)->next;
        return v;
    }
    if (t->kind == TK_NUM) {
        *tok = t->next;
        return t->val;
    }
    // Any identifier here is undefined (already macro-expanded and
    // `defined X` already folded). C says they evaluate to 0.
    if (t->kind == TK_IDENT || t->kind == TK_KEYWORD) {
        *tok = t->next;
        return 0;
    }
    error_tok(t, "unexpected token in #if expression");
    return 0;
}

// Replace `defined X` and `defined(X)` in the line's tokens with a
// single TK_NUM 0/1 token. Return the rewritten head.
// Fold `defined X` / `defined(X)` / `__has_include(...)` /
// `__has_feature(...)` / `__has_builtin(...)` into a TK_NUM before
// macro expansion. Everything else passes through unchanged.
static Token *fold_defined(Token *tok) {
    Token head = {0};
    Token *cur = &head;
    while (tok && tok->kind != TK_EOF) {
        if (tok->kind == TK_IDENT && tok->len == 7 &&
            !memcmp(tok->loc, "defined", 7)) {
            Token *name;
            int paren = 0;
            tok = tok->next;
            if (equal(tok, "(")) { paren = 1; tok = tok->next; }
            name = tok;
            if (name->kind != TK_IDENT && name->kind != TK_KEYWORD)
                error_tok(name, "expected identifier after 'defined'");
            tok = tok->next;
            if (paren) {
                if (!equal(tok, ")"))
                    error_tok(tok, "expected ')'");
                tok = tok->next;
            }
            Macro *m = find_macro(name);
            int defined = m && m->is_defined;
            Token *n = calloc(1, sizeof(Token));
            n->kind = TK_NUM;
            n->val = defined ? 1 : 0;
            n->loc = name->loc;
            n->len = name->len;
            n->file = name->file;
            n->line_no = name->line_no;
            cur = cur->next = n;
            continue;
        }
        // __has_include(<header>) or __has_include("header"). Returns
        // 1 iff the filename can be located through the same search
        // rules as a real #include (system paths for <>, relative to
        // the current file for "").
        if (tok->kind == TK_IDENT && tok->len == 13 &&
            !memcmp(tok->loc, "__has_include", 13) &&
            equal(tok->next, "(")) {
            Token *at = tok;
            Token *a = tok->next->next;
            int val = 0;
            if (a->kind == TK_STR) {
                char *path = a->str;
                if (path[0] != '/' && at->file) {
                    char *slash = strrchr(at->file, '/');
                    if (slash) {
                        int dlen = slash - at->file + 1;
                        char *buf = calloc(dlen + strlen(path) + 1, 1);
                        memcpy(buf, at->file, dlen);
                        strcat(buf, path);
                        path = buf;
                    }
                }
                val = file_exists(path);
                tok = a->next;
            } else if (equal(a, "<")) {
                Token *s = a->next, *e = s;
                while (!equal(e, ">")) e = e->next;
                int flen = e->loc - s->loc;
                char *fname = calloc(flen + 1, 1);
                memcpy(fname, s->loc, flen);
                char *p = search_sys_header(fname);
                val = p != NULL;
                tok = e->next;
            }
            if (!equal(tok, ")")) error_tok(tok, "expected ')'");
            tok = tok->next;
            Token *n = calloc(1, sizeof(Token));
            n->kind = TK_NUM; n->val = val;
            n->loc = at->loc; n->len = at->len;
            n->file = at->file; n->line_no = at->line_no;
            cur = cur->next = n;
            continue;
        }
        // __has_feature(x) / __has_builtin(x) / __has_attribute(x):
        // aicc doesn't implement any features/builtins beyond what
        // the rest of the code already advertises, so report 0 for
        // all queries. Feature-sniffing compat shims will fall back
        // to portable code paths.
        if (tok->kind == TK_IDENT &&
            ((tok->len == 13 && !memcmp(tok->loc, "__has_feature", 13)) ||
             (tok->len == 13 && !memcmp(tok->loc, "__has_builtin", 13)) ||
             (tok->len == 15 && !memcmp(tok->loc, "__has_attribute", 15))) &&
            equal(tok->next, "(")) {
            Token *at = tok;
            tok = tok->next->next;         // past `(`
            int depth = 1;
            while (depth > 0 && tok->kind != TK_EOF) {
                if (equal(tok, "(")) depth++;
                else if (equal(tok, ")")) { depth--; if (!depth) break; }
                tok = tok->next;
            }
            if (equal(tok, ")")) tok = tok->next;
            Token *n = calloc(1, sizeof(Token));
            n->kind = TK_NUM; n->val = 0;
            n->loc = at->loc; n->len = at->len;
            n->file = at->file; n->line_no = at->line_no;
            cur = cur->next = n;
            continue;
        }
        cur = cur->next = tok;
        tok = tok->next;
    }
    // Terminate with a fresh EOF.
    Token *eof = calloc(1, sizeof(Token));
    eof->kind = TK_EOF;
    cur->next = eof;
    return head.next;
}

// Expand macros inside a #if line's token list.
static Token *expand_line_macros(Token *tok) {
    Token head = {0};
    Token *cur = &head;
    while (tok && tok->kind != TK_EOF) {
        Token *bi = expand_builtin(tok);
        if (bi) {
            cur = cur->next = bi;
            tok = tok->next;
            continue;
        }
        Macro *m = find_macro(tok);
        if (m && m->is_defined && !m->is_func) {
            // Object-like macro: splice body. Function-like macros in
            // a #if context without an argument list evaluate to 0
            // (same as any other unknown identifier).
            for (Token *b = m->body; b; b = b->next) {
                cur = cur->next = copy_token(b);
            }
            tok = tok->next;
            continue;
        }
        cur = cur->next = tok;
        tok = tok->next;
    }
    Token *eof = calloc(1, sizeof(Token));
    eof->kind = TK_EOF;
    cur->next = eof;
    return head.next;
}

// Evaluate a #if / #elif expression. `tok` points at the first token
// after the directive name; sets *rest to the first token of the next
// line. `defined` is resolved before macro expansion (per C rules).
static long eval_if_line(Token **rest, Token *tok) {
    // Collect the line (up to next at_bol or EOF) into a detached list.
    Token head = {0};
    Token *cur = &head;
    while (tok->kind != TK_EOF && !tok->at_bol) {
        Token *c = copy_token(tok);
        cur = cur->next = c;
        tok = tok->next;
    }
    *rest = tok;
    Token *eof = calloc(1, sizeof(Token));
    eof->kind = TK_EOF;
    cur->next = eof;

    // defined() first, then macro expansion, then parse.
    Token *line = fold_defined(head.next);
    line = expand_line_macros(line);
    return pp_expr(&line);
}

Token *preprocess(Token *tok) {
    init_predefined_macros();
    Token head = {0};
    Token *cur = &head;

    while (tok && tok->kind != TK_EOF) {
        // Apply any pending `#line` remap before anyone inspects
        // tok->line_no / tok->file (including __LINE__/__FILE__
        // expansion and the downstream emit path).
        if (line_delta) tok->line_no += line_delta;
        if (line_file)  tok->file = line_file;
        // Preprocessor directive
        if (tok->at_bol && equal(tok, "#")) {
            Token *directive = tok->next;

            // C23 `#embed "file"` / `#embed <file>`. Reads the file
            // as raw bytes and expands to a comma-separated list of
            // integer literals — perfect for binary blobs baked into
            // a `static const unsigned char data[] = { #embed "…" };`.
            if (equal(directive, "embed")) {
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
                    Token *start = arg->next;
                    Token *end = start;
                    while (!equal(end, ">")) {
                        if (end->kind == TK_EOF || end->at_bol)
                            error_tok(arg, "unterminated #embed <...>");
                        end = end->next;
                    }
                    int flen = end->loc - start->loc;
                    char *fname = calloc(flen + 1, 1);
                    memcpy(fname, start->loc, flen);
                    path = search_sys_header(fname);
                    if (!path)
                        error_tok(arg, "cannot find embedded file");
                    tok = end->next;
                } else {
                    error_tok(arg, "expected \"filename\" or <filename> after #embed");
                }

                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;

                FILE *ep = fopen(path, "r");
                if (!ep)
                    error_tok(directive, "cannot open #embed file");
                fseek(ep, 0, 2);         // SEEK_END
                long elen = ftell(ep);
                fseek(ep, 0, 0);         // SEEK_SET
                unsigned char *bytes = NULL;
                if (elen > 0) {
                    bytes = malloc(elen);
                    fread(bytes, 1, elen, ep);
                }
                fclose(ep);

                // Emit one TK_NUM per byte, separated by comma
                // punctuators. An empty file emits nothing.
                for (long i = 0; i < elen; i++) {
                    Token *n = calloc(1, sizeof(Token));
                    n->kind = TK_NUM;
                    n->val = bytes[i];
                    n->loc = directive->loc;
                    n->len = directive->len;
                    n->file = directive->file;
                    n->line_no = directive->line_no;
                    cur = cur->next = n;
                    if (i + 1 < elen) {
                        Token *c = calloc(1, sizeof(Token));
                        c->kind = TK_PUNCT;
                        c->loc = ",";
                        c->len = 1;
                        c->file = directive->file;
                        c->line_no = directive->line_no;
                        cur = cur->next = c;
                    }
                }
                continue;
            }

            // aicc approximates #include_next as #include — we don't
            // track the current header's index in the search path,
            // which is enough for typical header-shim compat uses.
            if (equal(directive, "include") ||
                equal(directive, "include_next")) {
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

                // Skip already-seen `#pragma once` files.
                int skip_include = 0;
                for (int i = 0; i < pragma_once_count; i++) {
                    if (!strcmp(pragma_once_paths[i], path)) {
                        skip_include = 1;
                        break;
                    }
                }
                while (tok->kind != TK_EOF && !tok->at_bol) tok = tok->next;
                if (skip_include) continue;

                dep_record(path);

                include_level++;
                Token *included = preprocess(tokenize_file(path));
                include_level--;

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
                Token *after = name_tok->next;

                // Function-like macro if '(' appears *immediately* after
                // the name, with no intervening whitespace.
                if (equal(after, "(") &&
                    name_tok->loc + name_tok->len == after->loc) {
                    Token *params_start = after->next;
                    int is_variadic = 0;
                    MacroParam *params = read_macro_params(&after, params_start, &is_variadic);
                    Token *body = copy_line(&tok, after);
                    add_macro_func(name, params, is_variadic, body);
                    continue;
                }

                Token *body = copy_line(&tok, after);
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

            // #if / #ifdef / #ifndef start a chain. Evaluate the first
            // branch; if false, walk through #elif / #else / #endif.
            if (equal(directive, "if")   ||
                equal(directive, "ifdef") ||
                equal(directive, "ifndef")) {

                long cond;
                if (equal(directive, "if")) {
                    Token *next = directive->next;
                    cond = eval_if_line(&tok, next);
                } else {
                    int want = equal(directive, "ifdef") ? 1 : 0;
                    Token *name = directive->next;
                    Macro *m = find_macro(name);
                    cond = ((m && m->is_defined) == want) ? 1 : 0;
                    tok = skip_to_next_line(name->next);
                }

                // Alt-branch scan state.
                int any_taken = 0;
                if (cond) {
                    any_taken = 1;
                    // Fall through — normal preprocessing continues on
                    // the tokens of this branch until we hit #elif /
                    // #else / #endif at the same nesting level, at
                    // which point we re-enter this loop with tok at
                    // '#'.
                } else {
                    // Skip the taken-false branch; land on the next
                    // alternative marker.
                    tok = skip_cond(tok);
                    while (tok->kind != TK_EOF && tok->at_bol && equal(tok, "#")) {
                        Token *d = tok->next;
                        if (equal(d, "elif")) {
                            Token *next = d->next;
                            long c = eval_if_line(&tok, next);
                            if (c) { any_taken = 1; break; }
                            tok = skip_cond(tok);
                            continue;
                        }
                        if (equal(d, "else")) {
                            any_taken = 1;
                            tok = skip_to_next_line(d->next);
                            break;
                        }
                        if (equal(d, "endif")) {
                            tok = skip_to_next_line(d->next);
                            break;
                        }
                        break;
                    }
                    // Mark state flows naturally from here; continue.
                }
                (void)any_taken;
                continue;
            }

            // Closing or alternative markers reached at the top level
            // means the taken branch just ended; skip the remaining
            // alternatives to #endif.
            if (equal(directive, "elif") || equal(directive, "else")) {
                tok = skip_cond(directive->next);
                while (tok->kind != TK_EOF && tok->at_bol && equal(tok, "#") &&
                       (equal(tok->next, "elif") || equal(tok->next, "else"))) {
                    tok = skip_cond(tok->next);
                }
                if (equal(tok, "#") && equal(tok->next, "endif"))
                    tok = skip_to_next_line(tok->next->next);
                continue;
            }

            if (equal(directive, "endif")) {
                tok = skip_to_next_line(directive->next);
                continue;
            }

            if (equal(directive, "error")) {
                fprintf(stderr, "%s: #error", tok->file ? tok->file : "<unknown>");
                for (Token *t = directive->next; t->kind != TK_EOF && !t->at_bol; t = t->next)
                    fprintf(stderr, " %.*s", t->len, t->loc);
                fprintf(stderr, "\n");
                exit(1);
            }

            if (equal(directive, "warning")) {
                fprintf(stderr, "%s: #warning", tok->file ? tok->file : "<unknown>");
                for (Token *t = directive->next; t->kind != TK_EOF && !t->at_bol; t = t->next)
                    fprintf(stderr, " %.*s", t->len, t->loc);
                fprintf(stderr, "\n");
                tok = skip_to_next_line(directive->next);
                continue;
            }

            if (equal(directive, "pragma")) {
                // `#pragma once` — file-scoped include guard.
                // `#pragma pack(N)` / `pack(push,N)` / `pack(pop)`
                // — affects struct member alignment going forward.
                Token *a = directive->next;
                if (a && a->kind == TK_IDENT &&
                    a->len == 4 && !memcmp(a->loc, "once", 4) &&
                    tok->file) {
                    if (pragma_once_count < MAX_PRAGMA_ONCE)
                        pragma_once_paths[pragma_once_count++] =
                            strdup(tok->file);
                } else if (a && a->kind == TK_IDENT &&
                           a->len == 4 && !memcmp(a->loc, "pack", 4)) {
                    // Emit a synthetic TK_PRAGMA_PACK token in stream
                    // order so the parser can apply pack settings at
                    // each struct definition's actual position.
                    static int pp_stack[64];
                    static int pp_depth;
                    static int pp_current;
                    Token *p = a->next;
                    int new_pack = pp_current;
                    if (equal(p, "(")) {
                        Token *q = p->next;
                        if (equal(q, ")")) {
                            new_pack = 0;
                        } else if (q->kind == TK_IDENT &&
                                   q->len == 4 && !memcmp(q->loc, "push", 4)) {
                            if (pp_depth < 64) pp_stack[pp_depth++] = pp_current;
                            Token *r = q->next;
                            if (equal(r, ",") && r->next && r->next->kind == TK_NUM)
                                new_pack = (int)r->next->val;
                        } else if (q->kind == TK_IDENT &&
                                   q->len == 3 && !memcmp(q->loc, "pop", 3)) {
                            if (pp_depth > 0) new_pack = pp_stack[--pp_depth];
                            else              new_pack = 0;
                        } else if (q->kind == TK_NUM) {
                            new_pack = (int)q->val;
                        }
                    }
                    pp_current = new_pack;
                    Token *m = calloc(1, sizeof(Token));
                    m->kind = TK_PRAGMA_PACK;
                    m->val = new_pack;
                    m->loc = directive->loc;
                    m->len = 0;
                    m->file = directive->file;
                    m->line_no = directive->line_no;
                    cur = cur->next = m;
                }
                tok = skip_to_next_line(directive->next);
                continue;
            }

            if (equal(directive, "line")) {
                // #line N [ "file" ] — remap the reported line (and
                // optionally the file) for subsequent tokens in this
                // translation unit.
                Token *a = directive->next;
                if (a->kind != TK_NUM)
                    error_tok(a, "#line: expected line number");
                int new_line = (int)a->val;
                Token *after = a->next;
                if (after && after->kind == TK_STR) {
                    line_file = strdup(after->str);
                    after = after->next;
                }
                // Skip to end-of-line; the NEXT token's original
                // line_no becomes the anchor for `line_delta`.
                Token *eol = skip_to_next_line(after);
                if (eol && eol->kind != TK_EOF)
                    line_delta = new_line - eol->line_no;
                tok = eol;
                continue;
            }

            error_tok(tok, "unknown preprocessor directive");
        }

        // `_Pragma("...")` — operator form of `#pragma`. aicc already
        // ignores `#pragma`, so just consume the call and move on.
        if (equal(tok, "_Pragma") && equal(tok->next, "(")) {
            Token *p = tok->next->next;          // past `(`
            if (p->kind == TK_STR) p = p->next;  // skip the string arg
            if (equal(p, ")"))     p = p->next;  // skip `)`
            tok = p;
            continue;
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
            // Function-like macros only expand when followed by '('.
            if (m->is_func) {
                if (!equal(tok->next, "(")) {
                    cur = cur->next = tok;
                    tok = tok->next;
                    continue;
                }
                // tok is the name; read args between ().
                Token *args_start = tok->next->next;
                Token *after_args = args_start;
                MacroArg *args = read_macro_args(&after_args, args_start,
                                                  m->params, m->is_variadic);

                Token *expanded = subst_macro_body(m->body, args);
                // Splice the expansion back into the input stream so
                // any further macro references inside it get rescanned.
                if (expanded) {
                    Token *end = expanded;
                    while (end->next) end = end->next;
                    end->next = after_args;
                    tok = expanded;
                } else {
                    tok = after_args;
                }
                continue;
            }

            // Object-like macro: same splice-and-rescan trick so nested
            // object macros expand too.
            if (!m->body) {
                tok = tok->next;
                continue;
            }
            Token *expanded = subst_macro_body(m->body, NULL);
            Token *end = expanded;
            while (end->next) end = end->next;
            end->next = tok->next;
            tok = expanded;
            continue;
        }

        cur = cur->next = tok;
        tok = tok->next;
    }

    cur->next = tok;  // EOF
    // Re-fuse adjacent string literals: after macro expansion
    // `"v=%" PRId32 "\n"` becomes `"v=%" "d" "\n"`, and parse-time
    // code expects a single string token there.
    if (head.next) join_adjacent_strings(head.next);
    return head.next;
}
