#include "aicc.h"

static void usage(void) {
    fprintf(stderr, "usage: aicc [-e <source>] [<file>|-]\n");
    exit(1);
}

int main(int argc, char **argv) {
    Token *tok = NULL;

    if (argc == 3 && !strcmp(argv[1], "-e")) {
        tok = tokenize(argv[2]);
    } else if (argc == 2) {
        tok = tokenize_file(argv[1]);
    } else {
        usage();
    }

    tok = preprocess(tok);
    Obj *prog = parse(tok);
    codegen(prog);
    return 0;
}
