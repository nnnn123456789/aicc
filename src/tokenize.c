#include "aicc.h"

static char *current_input;

static void verror_at(char *loc, char *fmt, va_list ap) {
    int pos = loc - current_input;
    fprintf(stderr, "%s\n", current_input);
    fprintf(stderr, "%*s^ ", pos, "");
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

void error_tok(Token *tok, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    verror_at(tok->loc, fmt, ap);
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
    static const char *multi[] = {"==", "!=", "<=", ">="};
    for (size_t i = 0; i < sizeof(multi) / sizeof(*multi); i++)
        if (startswith(p, multi[i])) return 2;
    if (strchr("+-*/&()<>=;{},[]", *p)) return 1;
    return 0;
}

static int is_keyword(Token *tok) {
    static const char *kw[] = {"return", "if", "else", "while", "for", "int", "char", "sizeof"};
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

Token *tokenize(char *p) {
    current_input = p;
    Token head = {0};
    Token *cur = &head;

    while (*p) {
        if (isspace((unsigned char)*p)) { p++; continue; }

        if (isdigit((unsigned char)*p)) {
            char *q = p;
            long val = strtol(p, &p, 10);
            cur = cur->next = new_token(TK_NUM, q, p);
            cur->val = val;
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

            char *buf = calloc(1, len + 1);
            int i = 0;
            for (char *r = start; r != q;) {
                if (*r != '\\') { buf[i++] = *r++; continue; }
                r++;
                switch (*r) {
                case 'a': buf[i++] = '\a'; break;
                case 'b': buf[i++] = '\b'; break;
                case 'n': buf[i++] = '\n'; break;
                case 't': buf[i++] = '\t'; break;
                case 'v': buf[i++] = '\v'; break;
                case 'f': buf[i++] = '\f'; break;
                case 'r': buf[i++] = '\r'; break;
                case '0': buf[i++] = '\0'; break;
                case '\\': buf[i++] = '\\'; break;
                case '\'': buf[i++] = '\''; break;
                case '"': buf[i++] = '"'; break;
                default: buf[i++] = *r; break;
                }
                r++;
            }
            buf[len] = '\0';

            cur = cur->next = new_token(TK_STR, p, q + 1);
            cur->ty  = array_of(ty_char, len + 1);
            cur->str = buf;
            p = q + 1;
            continue;
        }

        if (isalpha((unsigned char)*p) || *p == '_') {
            char *q = p++;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            cur = cur->next = new_token(TK_IDENT, q, p);
            continue;
        }

        int len = punct_len(p);
        if (len) {
            cur = cur->next = new_token(TK_PUNCT, p, p + len);
            p += len;
            continue;
        }

        error_at(p, "invalid token");
    }

    cur->next = new_token(TK_EOF, p, p);
    convert_keywords(head.next);
    return head.next;
}
