// A tiny Brainfuck interpreter. Self-contained, stresses:
//   - pointer-heavy loops & string scanning
//   - switch + fallthrough-less cases
//   - recursion (nested [ ] via stack indices)
//   - narrow-integer memory (unsigned char tape)
//   - function pointers via putchar (indirectly)
//   - VLA-free, works on compilers without alloca
//
// Return value: sum of tape cells after the program runs, so the
// harness has a deterministic check.

#include <stdio.h>
#include <string.h>

#define TAPE 30000
#define NEST 1024

int run_bf(const char *src) {
    unsigned char tape[TAPE];
    memset(tape, 0, TAPE);
    int dp = 0;

    int stack[NEST];
    int sp = 0;

    int pc = 0;
    int srclen = (int)strlen(src);

    while (pc < srclen) {
        char c = src[pc];
        if (c == '>') dp++;
        else if (c == '<') dp--;
        else if (c == '+') tape[dp]++;
        else if (c == '-') tape[dp]--;
        else if (c == '.') putchar(tape[dp]);
        else if (c == '[') {
            if (tape[dp] == 0) {
                // Skip forward to the matching `]`.
                int depth = 1;
                while (depth) {
                    pc++;
                    if (src[pc] == '[') depth++;
                    else if (src[pc] == ']') depth--;
                }
            } else {
                stack[sp++] = pc;
            }
        } else if (c == ']') {
            if (tape[dp] != 0) {
                pc = stack[sp - 1];
            } else {
                sp--;
            }
        }
        pc++;
    }

    int s = 0;
    for (int i = 0; i < TAPE; i++) s += tape[i];
    return s;
}

int main(void) {
    // Increment cell 0 to 7, cell 1 to 3. Sum should be 10.
    const char *p = "+++++++>+++";
    int r = run_bf(p);
    return r;
}
