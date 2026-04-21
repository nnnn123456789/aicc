#include "aicc.h"

// Darwin arm64 requires a 16-byte aligned SP on all memory accesses,
// so each push/pop moves SP by 16 even though we only use 8 bytes.
static void push(void) {
    printf("    str x0, [sp, #-16]!\n");
}

static void pop(const char *reg) {
    printf("    ldr %s, [sp], #16\n", reg);
}

static void gen_expr(Node *node);

// Load the address of node's lvalue into x0.
static void gen_addr(Node *node) {
    switch (node->kind) {
    case ND_VAR:
        printf("    sub x0, x29, #%d\n", node->var->offset);
        return;
    case ND_DEREF:
        gen_expr(node->lhs);
        return;
    default:
        break;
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
    case ND_ADDR:
        gen_addr(node->lhs);
        return;
    case ND_DEREF:
        gen_expr(node->lhs);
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

static int label_count(void) {
    static int i = 1;
    return i++;
}

static void gen_stmt(Node *node) {
    switch (node->kind) {
    case ND_EXPR_STMT:
        gen_expr(node->lhs);
        return;
    case ND_RETURN:
        gen_expr(node->lhs);
        printf("    b L.return\n");
        return;
    case ND_BLOCK:
        for (Node *n = node->body; n; n = n->next)
            gen_stmt(n);
        return;
    case ND_IF: {
        int c = label_count();
        gen_expr(node->cond);
        printf("    cmp x0, #0\n");
        printf("    b.eq L.else.%d\n", c);
        gen_stmt(node->then);
        printf("    b L.end.%d\n", c);
        printf("L.else.%d:\n", c);
        if (node->els) gen_stmt(node->els);
        printf("L.end.%d:\n", c);
        return;
    }
    case ND_FOR: {
        int c = label_count();
        if (node->init) gen_stmt(node->init);
        printf("L.begin.%d:\n", c);
        if (node->cond) {
            gen_expr(node->cond);
            printf("    cmp x0, #0\n");
            printf("    b.eq L.end.%d\n", c);
        }
        gen_stmt(node->then);
        if (node->inc) gen_expr(node->inc);
        printf("    b L.begin.%d\n", c);
        printf("L.end.%d:\n", c);
        return;
    }
    default:
        break;
    }
    error("invalid statement");
}

void codegen(Function *prog) {
    printf(".section __TEXT,__text\n");
    printf(".globl _main\n");
    printf(".p2align 2\n");
    printf("_main:\n");

    printf("    stp x29, x30, [sp, #-16]!\n");
    printf("    mov x29, sp\n");
    if (prog->stack_size)
        printf("    sub sp, sp, #%d\n", prog->stack_size);

    gen_stmt(prog->body);

    printf("L.return:\n");
    printf("    mov sp, x29\n");
    printf("    ldp x29, x30, [sp], #16\n");
    printf("    ret\n");
}
