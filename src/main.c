#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// aicc — a small C compiler targeting arm64-apple-darwin.
//
// Stage 1: accepts an integer literal on stdin/argv and emits assembly
// for a program that returns that integer from main.

static void usage(void) {
    fprintf(stderr, "usage: aicc <integer>\n");
    exit(1);
}

int main(int argc, char **argv) {
    if (argc != 2) usage();

    char *p = argv[1];
    while (isspace((unsigned char)*p)) p++;

    char *end;
    long n = strtol(p, &end, 10);
    if (end == p) {
        fprintf(stderr, "aicc: expected integer, got '%s'\n", argv[1]);
        return 1;
    }
    while (isspace((unsigned char)*end)) end++;
    if (*end != '\0') {
        fprintf(stderr, "aicc: trailing garbage after integer: '%s'\n", end);
        return 1;
    }

    printf(".section __TEXT,__text\n");
    printf(".globl _main\n");
    printf(".p2align 2\n");
    printf("_main:\n");
    printf("    mov w0, #%ld\n", n);
    printf("    ret\n");
    return 0;
}
