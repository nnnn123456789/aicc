#include "aicc.h"

// Simple C preprocessor. Handles only `#include "file"` for now; every
// other directive is rejected. Macros, conditionals and system-path
// includes are deferred to the next stage.

static Token *skip_line(Token *tok) {
    // Advance to the first token with at_bol=1 (or EOF).
    while (tok->kind != TK_EOF && !tok->at_bol)
        tok = tok->next;
    return tok;
}

// Append the non-EOF tokens of `src` onto `tail` and return the new tail.
static Token *append_non_eof(Token *tail, Token *src) {
    while (src && src->kind != TK_EOF) {
        tail = tail->next = src;
        src = src->next;
    }
    return tail;
}

Token *preprocess(Token *tok) {
    Token head = {0};
    Token *cur = &head;

    while (tok && tok->kind != TK_EOF) {
        if (tok->at_bol && equal(tok, "#")) {
            Token *directive = tok->next;

            if (equal(directive, "include")) {
                Token *arg = directive->next;
                if (arg->kind != TK_STR)
                    error_tok(arg, "expected \"filename\" after #include");

                // Resolve the path relative to the including file's dir.
                char *path = arg->str;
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

                Token *included = tokenize_file(path);
                included = preprocess(included);

                // Any trailing tokens on the same line as `#include`
                // (pre-processor line is terminated by a newline).
                tok = skip_line(arg->next);

                cur = append_non_eof(cur, included);
                continue;
            }

            error_tok(tok, "unknown preprocessor directive");
        }

        cur = cur->next = tok;
        tok = tok->next;
    }

    cur->next = tok;  // attach EOF
    return head.next;
}
