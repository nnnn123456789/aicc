#include "aicc.h"
#include <errno.h>
#include <unistd.h>

// ANSI colour escapes, suppressed when stderr isn't a TTY or the
// NO_COLOR env var is set (see https://no-color.org). Used by the
// error / note output below to highlight severity and location.
static int want_color(void) {
    static int cached = -1;
    if (cached == -1) {
        char *no = getenv("NO_COLOR");
        cached = (no && *no) ? 0 : isatty(2);
    }
    return cached;
}
#define C_RED   (want_color() ? "\033[31;1m" : "")
#define C_CYAN  (want_color() ? "\033[36;1m" : "")
#define C_BOLD  (want_color() ? "\033[1m"     : "")
#define C_OFF   (want_color() ? "\033[0m"     : "")

static char *current_input;

static void verror_at(char *loc, char *fmt, va_list ap) {
    // Guard against tokens that come from a different tokenized buffer
    // than `current_input` (common with #include). If the offset looks
    // out of bounds, skip the caret line entirely.
    long pos = loc - current_input;
    if (pos >= 0 && pos < (long)strlen(current_input)) {
        fprintf(stderr, "%s\n", current_input);
        fprintf(stderr, "%*s^ ", (int)pos, "");
    }
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    exit(1);
}

void error(char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    exit(1);
}

void error_at(char *loc, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    verror_at(loc, fmt, ap);
}

// Walk backwards from `loc` to find the start of its line. Stops at
// a newline, a NUL, or after scanning `max` bytes (a safety cap so
// we don't read past the beginning of the buffer for tokens whose
// origin buffer boundary we don't track).
static char *line_start(char *loc, int max) {
    int n = 0;
    while (n < max && loc[-1] != '\n' && loc[-1] != '\0') {
        loc--;
        n++;
    }
    return loc;
}

static int line_length(char *start) {
    int n = 0;
    while (start[n] && start[n] != '\n') n++;
    return n;
}

int warn_unused_variable = 0;
int warn_shadow          = 0;
int warn_return_type     = 0;
int warn_format          = 0;
int warn_error           = 0;
int had_warning          = 0;
int diag_json            = 0;

// Error recovery state — consulted by report_tok when fatal=1 and
// written by parse() in src/parse.c.
int parse_in_recovery = 0;
jmp_buf parse_err_jmp;
int parse_error_count = 0;
// Stop trying to recover after this many errors in one compilation.
#define ERROR_LIMIT 20

// Shared core for error_tok / warn_tok. `severity` is either "error"
// or "warning"; colour is picked to match. If `fatal` is non-zero we
// exit at the end; otherwise we return. `had_warning` is bumped on
// every warning so the driver can honour -Werror at the end.
static void report_tok(Token *tok, int fatal, const char *severity,
                       const char *colour, char *fmt, va_list ap) {
    int col = 0;
    char *ls = NULL;
    if (tok->loc) {
        ls = line_start(tok->loc, 4096);
        col = (int)(tok->loc - ls) + 1;
    }

    // JSON path: a single newline-delimited object with no colour, no
    // source-line/caret. Format the user message first into a scratch
    // buffer so we can json-escape it.
    if (diag_json) {
        char msg[1024];
        vsnprintf(msg, sizeof(msg), fmt, ap);
        fprintf(stderr, "{\"kind\":\"%s\"", severity);
        if (tok->file) fprintf(stderr, ",\"file\":\"%s\"", tok->file);
        if (tok->line_no) fprintf(stderr, ",\"line\":%d", tok->line_no);
        if (col) fprintf(stderr, ",\"column\":%d", col);
        fprintf(stderr, ",\"message\":\"");
        for (char *p = msg; *p; p++) {
            if (*p == '"'  || *p == '\\') fprintf(stderr, "\\%c", *p);
            else if (*p == '\n')          fprintf(stderr, "\\n");
            else if (*p == '\t')          fprintf(stderr, "\\t");
            else if ((unsigned char)*p < 0x20) fprintf(stderr, "\\u%04x", *p);
            else                          fputc(*p, stderr);
        }
        fprintf(stderr, "\"}\n");
        if (fatal) {
            parse_error_count++;
            if (parse_in_recovery && parse_error_count < ERROR_LIMIT)
                longjmp(parse_err_jmp, 1);
            exit(1);
        }
        return;
    }

    if (tok->file) {
        if (tok->line_no && col)
            fprintf(stderr, "%s%s:%d:%d:%s ",
                    C_BOLD, tok->file, tok->line_no, col, C_OFF);
        else if (tok->line_no)
            fprintf(stderr, "%s%s:%d:%s ",
                    C_BOLD, tok->file, tok->line_no, C_OFF);
        else
            fprintf(stderr, "%s%s:%s ", C_BOLD, tok->file, C_OFF);
    }
    fprintf(stderr, "%s%s:%s ", colour, severity, C_OFF);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");

    if (ls && col > 0) {
        int n = line_length(ls);
        fprintf(stderr, "%.*s\n", n, ls);
        fprintf(stderr, "%*s%s^%s\n", col - 1, "", colour, C_OFF);
    }
    if (fatal) {
        parse_error_count++;
        // If parse() installed a recovery target and we haven't hit
        // the error limit, hop back there so the driver can report
        // more than one mistake per invocation.
        if (parse_in_recovery && parse_error_count < ERROR_LIMIT)
            longjmp(parse_err_jmp, 1);
        exit(1);
    }
}

void warn_tok(Token *tok, char *fmt, ...) {
    had_warning = 1;
    va_list ap;
    va_start(ap, fmt);
    // -Werror promotes every warning into a hard error that exits.
    if (warn_error)
        report_tok(tok, 1, "error", C_RED, fmt, ap);
    else
        report_tok(tok, 0, "warning", C_CYAN, fmt, ap);
    va_end(ap);
}

void error_tok(Token *tok, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    report_tok(tok, 1, "error", C_RED, fmt, ap);
    va_end(ap);
}

int equal(Token *tok, char *s) {
    return memcmp(tok->loc, s, tok->len) == 0 && s[tok->len] == '\0';
}

Token *skip(Token *tok, char *s) {
    if (!equal(tok, s)) error_tok(tok, "expected '%s'", s);
    return tok->next;
}

static Token *new_token(TokenKind kind, char *start, char *end) {
    Token *tok = calloc(1, sizeof(Token));
    tok->kind = kind;
    tok->loc = start;
    tok->len = end - start;
    return tok;
}

static int startswith(const char *p, const char *q) {
    return strncmp(p, q, strlen(q)) == 0;
}

static int punct_len(const char *p) {
    static const char *three[] = {"<<=", ">>=", "..."};
    static const char *two[]   = {
        "==", "!=", "<=", ">=", "&&", "||", "<<", ">>",
        "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
        "++", "--", "->", "##",
    };
    for (size_t i = 0; i < sizeof(three) / sizeof(*three); i++)
        if (startswith(p, three[i])) return 3;
    for (size_t i = 0; i < sizeof(two) / sizeof(*two); i++)
        if (startswith(p, two[i])) return 2;
    if (strchr("+-*/%&|^()<>=;{},[]!~.:#?", *p)) return 1;
    return 0;
}

// Merge adjacent string-literal tokens (C89 string concatenation).
// "abc" "def" -> a single TK_STR with bytes "abcdef\0". Wide runs
// keep element size 4; mixed narrow / wide adjacent pairs are left
// as-is (C says they're implementation-defined — we just stop
// concat at the type boundary).
void join_adjacent_strings(Token *tok) {
    while (tok->kind != TK_EOF) {
        if (tok->kind != TK_STR || tok->next->kind != TK_STR) {
            tok = tok->next;
            continue;
        }
        // If the types disagree (narrow vs wide), don't concat here —
        // leave them side by side and let the parser error if needed.
        if (tok->ty->base != tok->next->ty->base) {
            tok = tok->next;
            continue;
        }

        int elem = tok->ty->base->size;

        // Gather the whole run starting at `tok`.
        Token *end = tok;
        int total = 0;
        while (end->kind == TK_STR && end->ty->base == tok->ty->base) {
            total += end->ty->array_len - 1;
            end = end->next;
        }
        total += 1; // trailing NUL element

        char *buf = calloc(1, total * elem);
        int pos = 0;   // element index, not byte
        for (Token *t = tok; t != end; t = t->next) {
            int n = t->ty->array_len - 1;
            memcpy(buf + pos * elem, t->str, n * elem);
            pos += n;
        }
        // Trailing NUL element bytes are already zero from calloc.

        tok->ty  = array_of(tok->ty->base, total);
        tok->str = buf;
        tok->next = end;
        tok = end;
    }
}

static int is_keyword(Token *tok) {
    static const char *kw[] = {
        "return", "if", "else", "while", "do", "for",
        "char", "short", "int", "long", "void", "const", "_Bool",
        "float", "double",
        "signed", "unsigned", "volatile", "restrict", "inline",
        "__signed__", "__volatile__", "__volatile", "__const__", "__const",
        "__restrict__", "__restrict", "__inline__", "__inline",
        "__extension__", "__asm__", "__asm", "asm",
        "_Alignas", "_Alignof", "alignof", "__alignof__",
        "_Noreturn", "_Thread_local", "__thread", "thread_local",
        "_Static_assert", "static_assert",
        "_Generic",
        "sizeof", "typeof", "__auto_type", "auto",
        "struct", "union", "typedef", "enum", "static", "extern",
        "switch", "case", "default", "break", "continue", "goto",
    };
    for (size_t i = 0; i < sizeof(kw) / sizeof(*kw); i++) {
        int len = strlen(kw[i]);
        if (tok->len == len && !memcmp(tok->loc, kw[i], len)) return 1;
    }
    return 0;
}

static void convert_keywords(Token *tok) {
    for (; tok->kind != TK_EOF; tok = tok->next)
        if (tok->kind == TK_IDENT && is_keyword(tok))
            tok->kind = TK_KEYWORD;
}

// Splice "backslash-newline" pairs out of the source in place. This is
// cheap: we never insert bytes, only shift later ones left. Runs before
// tokenisation so the scanner never sees line-continuation markers.
static void splice_line_continuations(char *p) {
    char *dst = p;
    while (*p) {
        if (p[0] == '\\' && p[1] == '\n') {
            p += 2;
            continue;
        }
        *dst++ = *p++;
    }
    *dst = '\0';
}

Token *tokenize(char *p) {
    splice_line_continuations(p);
    current_input = p;
    Token head = {0};
    Token *cur = &head;
    int at_bol = 1;  // start-of-file counts as BOL
    int line_no = 1;

    while (*p) {
        if (*p == '\n') { at_bol = 1; line_no++; p++; continue; }
        if (isspace((unsigned char)*p)) { p++; continue; }

        // Line comment.
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n') p++;
            continue;
        }

        // Block comment.
        if (p[0] == '/' && p[1] == '*') {
            char *start = p;
            p += 2;
            while (*p) {
                if (p[0] == '*' && p[1] == '/') { p += 2; break; }
                if (*p == '\n') { at_bol = 1; line_no++; }
                p++;
            }
            if (!*p && !(p[-2] == '*' && p[-1] == '/'))
                error_at(start, "unterminated block comment");
            continue;
        }

        if (isdigit((unsigned char)*p) ||
            (*p == '.' && isdigit((unsigned char)p[1]))) {
            char *q = p;

            // Collect the number span into a scratch buffer with C23
            // digit separators (apostrophes between digits) stripped,
            // so strtol / strtod see a plain literal. alnum picks up
            // prefix letters (0x / 0b), suffixes (l/L/u/U/f/F), and
            // exponent marks (e/E/p/P). `+` / `-` are kept only when
            // they follow an exponent mark.
            char scratch[128];
            int si = 0;
            char *src = p;
            while (*src) {
                char c = *src;
                int is_num_char = isalnum((unsigned char)c) || c == '.';
                int is_exp_sign = (c == '+' || c == '-') && si > 0 &&
                    (scratch[si-1] == 'e' || scratch[si-1] == 'E' ||
                     scratch[si-1] == 'p' || scratch[si-1] == 'P');
                if (is_num_char || is_exp_sign) {
                    if (si < 127) scratch[si++] = c;
                    src++;
                } else if (c == '\'' && si > 0 &&
                           isalnum((unsigned char)src[1])) {
                    src++;  // C23 digit separator — skip
                } else {
                    break;
                }
            }
            scratch[si] = 0;
            p = src;

            // GCC-style binary literal: 0b / 0B prefix.
            if (si > 2 && scratch[0] == '0' &&
                (scratch[1] == 'b' || scratch[1] == 'B') &&
                (scratch[2] == '0' || scratch[2] == '1')) {
                long val = 0;
                int i = 2;
                while (scratch[i] == '0' || scratch[i] == '1') {
                    val = val * 2 + (scratch[i] - '0');
                    i++;
                }
                cur = cur->next = new_token(TK_NUM, q, p);
                cur->val = val;
                cur->at_bol = at_bol; at_bol = 0; cur->line_no = line_no;
                continue;
            }

            // Peek for a floating-point literal. Decimal form: `.`
            // or `e`/`E` exponent after digits. Hex form: `.` or
            // `p`/`P` exponent after `0x…`. Integer 0x… / 0… still
            // goes through strtol.
            char *probe = scratch;
            int hex = (scratch[0] == '0' &&
                       (scratch[1] == 'x' || scratch[1] == 'X'));
            if (hex) {
                probe += 2;
                while (isxdigit((unsigned char)*probe)) probe++;
            } else {
                while (isdigit((unsigned char)*probe)) probe++;
            }
            int is_float;
            if (hex) is_float = (*probe == '.' || *probe == 'p' || *probe == 'P');
            else     is_float = (*probe == '.' || *probe == 'e' || *probe == 'E');

            if (is_float) {
                char *end;
                double dval = strtod(scratch, &end);
                Type *fty = ty_double;
                if (*end == 'f' || *end == 'F') fty = ty_float;
                cur = cur->next = new_token(TK_NUM, q, p);
                cur->ty = fty;
                cur->fval = dval;
            } else {
                // Use unsigned parsing so values with the high bit
                // set (e.g. 0x8000000000000000ul) preserve their bit
                // pattern when stored as a signed long.
                char *end;
                unsigned long val = strtoull(scratch, &end, 0);
                cur = cur->next = new_token(TK_NUM, q, p);
                cur->val = (long)val;
            }
            cur->at_bol = at_bol; at_bol = 0; cur->line_no = line_no;
            continue;
        }

        // Wide / UTF character & string literals.
        //   L'c' / L"…"    wchar_t  (int, 4 bytes)
        //   U'c' / U"…"    char32_t (unsigned int, 4 bytes)
        //   u'c' / u"…"    char16_t (unsigned short, 2 bytes)
        //   u8'c' / u8"…"  UTF-8    (char, 1 byte — C23 for the char form)
        // Each code point sits in a little-endian slot of the element
        // size; `ustr_elem` controls both alloc and per-char store width,
        // `ustr_ty` is the array element type on the resulting TK_STR.
        int ustr_elem = 1;
        Type *ustr_ty = ty_char;
        if ((*p == 'L' || *p == 'U') && (p[1] == '\'' || p[1] == '"')) {
            ustr_elem = 4;
            ustr_ty = (*p == 'L') ? ty_int : ty_uint;
            p++;
        } else if (*p == 'u' && p[1] == '8' &&
                   (p[2] == '\'' || p[2] == '"')) {
            // u8 — narrow UTF-8
            p += 2;
        } else if (*p == 'u' && (p[1] == '\'' || p[1] == '"')) {
            ustr_elem = 2;
            ustr_ty = ty_ushort;
            p++;
        }

        if (*p == '\'') {
            char *start = p++;
            char c;
            if (*p == '\\') {
                p++;
                switch (*p) {
                case 'a': c = '\a'; break;
                case 'b': c = '\b'; break;
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'v': c = '\v'; break;
                case 'f': c = '\f'; break;
                case 'r': c = '\r'; break;
                case '0': c = '\0'; break;
                case '\\': c = '\\'; break;
                case '\'': c = '\''; break;
                case '"': c = '"'; break;
                default: c = *p; break;
                }
                p++;
            } else {
                c = *p++;
            }
            if (*p != '\'') error_at(start, "unterminated char literal");
            p++;
            cur = cur->next = new_token(TK_NUM, start, p);
            cur->val = c;
            cur->at_bol = at_bol; at_bol = 0; cur->line_no = line_no;
            continue;
        }

        if (*p == '"') {
            char *start = p + 1;
            char *q = start;
            int len = 0;
            while (*q != '"') {
                if (!*q || *q == '\n') error_at(p, "unterminated string literal");
                if (*q == '\\') q++;
                if (!*q) error_at(p, "unterminated string literal");
                q++; len++;
            }

            // For wide / UTF strings we allocate (len+1)*elem bytes and
            // stash each decoded character as a LE word in the first
            // byte of its slot; the trailing zero element is already
            // zeroed by calloc.
            int elem = ustr_elem;
            char *buf = calloc(1, (len + 1) * elem);
            int i = 0;
            for (char *r = start; r != q;) {
                char ch;
                if (*r != '\\') { ch = *r++; }
                else {
                    r++;
                    switch (*r) {
                    case 'a': ch = '\a'; break;
                    case 'b': ch = '\b'; break;
                    case 'n': ch = '\n'; break;
                    case 't': ch = '\t'; break;
                    case 'v': ch = '\v'; break;
                    case 'f': ch = '\f'; break;
                    case 'r': ch = '\r'; break;
                    case '0': ch = '\0'; break;
                    case '\\': ch = '\\'; break;
                    case '\'': ch = '\''; break;
                    case '"':  ch = '"'; break;
                    default: ch = *r; break;
                    }
                    r++;
                }
                buf[i * elem] = ch;
                // higher bytes stay 0 for narrow chars, which is
                // the desired zero-extension for wide entries too.
                i++;
            }

            cur = cur->next = new_token(TK_STR, p, q + 1);
            cur->ty  = array_of(ustr_ty, len + 1);
            cur->str = buf;
            cur->at_bol = at_bol; at_bol = 0; cur->line_no = line_no;
            p = q + 1;
            continue;
        }

        if (isalpha((unsigned char)*p) || *p == '_') {
            char *q = p++;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            cur = cur->next = new_token(TK_IDENT, q, p);
            cur->at_bol = at_bol; at_bol = 0; cur->line_no = line_no;
            continue;
        }

        int len = punct_len(p);
        if (len) {
            cur = cur->next = new_token(TK_PUNCT, p, p + len);
            cur->at_bol = at_bol; at_bol = 0; cur->line_no = line_no;
            p += len;
            continue;
        }

        error_at(p, "invalid token");
    }

    cur->next = new_token(TK_EOF, p, p);
    join_adjacent_strings(head.next);
    convert_keywords(head.next);
    return head.next;
}

// Slurp the whole file into a malloc'd NUL-terminated buffer.
static char *read_file(char *path) {
    FILE *fp;
    if (!strcmp(path, "-")) {
        fp = stdin;
    } else {
        fp = fopen(path, "r");
        if (!fp) error("cannot open %s: %s", path, strerror(errno));
    }

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    for (;;) {
        if (len + 4096 > cap) { cap *= 2; buf = realloc(buf, cap); }
        size_t n = fread(buf + len, 1, 4096, fp);
        if (n == 0) break;
        len += n;
    }
    if (fp != stdin) fclose(fp);

    // Ensure the file ends in a newline followed by NUL so our scanner
    // never reads past the end of the buffer on unterminated tokens.
    if (len == 0 || buf[len - 1] != '\n') {
        if (len + 2 > cap) buf = realloc(buf, len + 2);
        buf[len++] = '\n';
    }
    buf[len] = '\0';
    return buf;
}

Token *tokenize_file(char *path) {
    Token *tok = tokenize(read_file(path));
    for (Token *t = tok; t; t = t->next)
        t->file = path;
    return tok;
}
