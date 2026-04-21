#include "aicc.h"

// Darwin arm64 requires a 16-byte aligned SP on all memory accesses,
// so each push/pop moves SP by 16 even though we only use 8 bytes.
static void push(void) {
    printf("    str x0, [sp, #-16]!\n");
}

static void pop(const char *reg) {
    printf("    ldr %s, [sp], #16\n", reg);
}

static void gen_expr(Node *node) {
    switch (node->kind) {
    case ND_NUM:
        printf("    mov x0, #%ld\n", node->val);
        return;
    case ND_NEG:
        gen_expr(node->lhs);
        printf("    neg x0, x0\n");
        return;
    default:
        break;
    }

    gen_expr(node->rhs);
    push();
    gen_expr(node->lhs);
    pop("x1");

    switch (node->kind) {
    case ND_ADD: printf("    add x0, x0, x1\n"); return;
    case ND_SUB: printf("    sub x0, x0, x1\n"); return;
    case ND_MUL: printf("    mul x0, x0, x1\n"); return;
    case ND_DIV: printf("    sdiv x0, x0, x1\n"); return;
    case ND_EQ:
        printf("    cmp x0, x1\n");
        printf("    cset x0, eq\n");
        return;
    case ND_NE:
        printf("    cmp x0, x1\n");
        printf("    cset x0, ne\n");
        return;
    case ND_LT:
        printf("    cmp x0, x1\n");
        printf("    cset x0, lt\n");
        return;
    case ND_LE:
        printf("    cmp x0, x1\n");
        printf("    cset x0, le\n");
        return;
    default:
        break;
    }
    error("invalid node kind");
}

void codegen(Node *node) {
    printf(".section __TEXT,__text\n");
    printf(".globl _main\n");
    printf(".p2align 2\n");
    printf("_main:\n");
    gen_expr(node);
    printf("    ret\n");
}
