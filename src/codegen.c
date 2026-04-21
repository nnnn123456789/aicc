#include "aicc.h"

// Darwin arm64 requires a 16-byte aligned SP on all memory accesses,
// so each push/pop moves SP by 16 even though we only use 8 bytes.
static void push(void) {
    printf("    str x0, [sp, #-16]!\n");
}

static void pop(const char *reg) {
    printf("    ldr %s, [sp], #16\n", reg);
}

// Each single-letter local lives at [x29, #-(idx*8)], with 'a' at offset
// 8 through 'z' at offset 208. We pre-reserve all 26 slots (plus padding
// to keep the stack 16-byte aligned).
static int var_offset(char name) {
    return (name - 'a' + 1) * 8;
}

// Load the address of node's lvalue into x0.
static void gen_addr(Node *node) {
    if (node->kind == ND_VAR) {
        printf("    sub x0, x29, #%d\n", var_offset(node->name));
        return;
    }
    error("not an lvalue");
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
    case ND_VAR:
        gen_addr(node);
        printf("    ldr x0, [x0]\n");
        return;
    case ND_ASSIGN:
        gen_addr(node->lhs);
        push();
        gen_expr(node->rhs);
        pop("x1");
        printf("    str x0, [x1]\n");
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

static void gen_stmt(Node *node) {
    if (node->kind == ND_EXPR_STMT) {
        gen_expr(node->lhs);
        return;
    }
    error("invalid statement");
}

void codegen(Node *prog) {
    printf(".section __TEXT,__text\n");
    printf(".globl _main\n");
    printf(".p2align 2\n");
    printf("_main:\n");

    // Prologue. Reserve 208 bytes for a-z (26 × 8) plus 16 for saved fp/lr.
    // Total 224 is already 16-byte aligned.
    printf("    stp x29, x30, [sp, #-16]!\n");
    printf("    mov x29, sp\n");
    printf("    sub sp, sp, #208\n");

    for (Node *n = prog; n; n = n->next)
        gen_stmt(n);

    // Epilogue. The last statement's value is left in x0 and becomes
    // main's return value.
    printf("    mov sp, x29\n");
    printf("    ldp x29, x30, [sp], #16\n");
    printf("    ret\n");
}
