#include "aicc.h"

static void usage(void) {
    fprintf(stderr,
        "usage: aicc [-I <path>]... [-o <file>] [-e <source> | <file> | -]\n");
    exit(1);
}

// Ensure a path ends in '/' — search_sys_header concatenates
// path + filename without inserting a separator.
static char *with_slash(const char *p) {
    int n = strlen(p);
    if (n && p[n - 1] == '/') return strdup(p);
    char *q = calloc(n + 2, 1);
    memcpy(q, p, n);
    q[n] = '/';
    return q;
}

int main(int argc, char **argv) {
    const char *out_path = NULL;
    const char *inline_src = NULL;
    const char *input_path = NULL;

    int i = 1;
    while (i < argc) {
        char *a = argv[i];
        if (!strcmp(a, "-I")) {
            if (i + 1 >= argc) usage();
            add_sys_include_path(with_slash(argv[i + 1]));
            i += 2;
        } else if (!strncmp(a, "-I", 2) && a[2] != '\0') {
            add_sys_include_path(with_slash(a + 2));
            i++;
        } else if (!strcmp(a, "-o")) {
            if (i + 1 >= argc) usage();
            out_path = argv[i + 1];
            i += 2;
        } else if (!strncmp(a, "-o", 2) && a[2] != '\0') {
            out_path = a + 2;
            i++;
        } else if (!strcmp(a, "-e")) {
            if (i + 1 >= argc) usage();
            inline_src = argv[i + 1];
            i += 2;
        } else if (!strcmp(a, "-")) {
            if (input_path) usage();
            input_path = a;
            i++;
        } else if (a[0] == '-') {
            usage();
        } else {
            if (input_path) usage();
            input_path = a;
            i++;
        }
    }

    Token *tok;
    if (inline_src && !input_path) tok = tokenize(strdup(inline_src));
    else if (input_path && !inline_src) tok = tokenize_file((char *)input_path);
    else usage();

    if (out_path && !freopen(out_path, "w", stdout)) {
        fprintf(stderr, "aicc: cannot open output file: %s\n", out_path);
        exit(1);
    }

    tok = preprocess(tok);
    Obj *prog = parse(tok);
    codegen(prog);
    return 0;
}
