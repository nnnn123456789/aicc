#include "aicc.h"

int main(int argc, char **argv) {
    if (argc != 2) error("usage: aicc <expression>");

    Token *tok = tokenize(argv[1]);
    Function *prog = parse(tok);
    codegen(prog);
    return 0;
}
