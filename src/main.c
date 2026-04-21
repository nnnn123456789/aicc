#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// aicc — a small C compiler targeting arm64-apple-darwin.
//
// Stage 2: the input is an arithmetic expression in `+` and `-`, for
// example "5+20-4". We tokenize into numbers and punctuators, then emit
// assembly that evaluates the expression left-to-right using w0.

typedef enum {
    TK_PUNCT,  // punctuators
    TK_NUM,    // integer literal
    TK_EOF,    // end of input
} TokenKind;

typedef struct Token Token;
struct Token {
    TokenKind kind;
    Token *next;
    long val;    // TK_NUM
    char *loc;   // pointer into source
    int len;
};

static char *current_input;

static void verror_at(char *loc, char *fmt, va_list ap) {
    int pos = loc - current_input;
    fprintf(stderr, "%s\n", current_input);
    fprintf(stderr, "%*s^ ", pos, "");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    exit(1);
}

static void error(char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    exit(1);
}

static void error_at(char *loc, char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    verror_at(loc, fmt, ap);
}

static int equal(Token *tok, char *s) {
    return memcmp(tok->loc, s, tok->len) == 0 && s[tok->len] == '\0';
}

static Token *skip(Token *tok, char *s) {
    if (!equal(tok, s)) error_at(tok->loc, "expected '%s'", s);
    return tok->next;
}

static long get_number(Token *tok) {
    if (tok->kind != TK_NUM) error_at(tok->loc, "expected a number");
    return tok->val;
}

static Token *new_token(TokenKind kind, char *start, char *end) {
    Token *tok = calloc(1, sizeof(Token));
    tok->kind = kind;
    tok->loc = start;
    tok->len = end - start;
    return tok;
}

static Token *tokenize(char *p) {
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

        if (*p == '+' || *p == '-') {
            cur = cur->next = new_token(TK_PUNCT, p, p + 1);
            p++;
            continue;
        }

        error_at(p, "invalid token");
    }

    cur->next = new_token(TK_EOF, p, p);
    return head.next;
}

int main(int argc, char **argv) {
    if (argc != 2) error("usage: aicc <expression>");

    Token *tok = tokenize(argv[1]);

    printf(".section __TEXT,__text\n");
    printf(".globl _main\n");
    printf(".p2align 2\n");
    printf("_main:\n");

    // First term must be a number; load it into w0.
    printf("    mov w0, #%ld\n", get_number(tok));
    tok = tok->next;

    // Consume (+|-) <number> pairs.
    while (tok->kind != TK_EOF) {
        if (equal(tok, "+")) {
            tok = tok->next;
            printf("    add w0, w0, #%ld\n", get_number(tok));
            tok = tok->next;
            continue;
        }
        tok = skip(tok, "-");
        printf("    sub w0, w0, #%ld\n", get_number(tok));
        tok = tok->next;
    }

    printf("    ret\n");
    return 0;
}
