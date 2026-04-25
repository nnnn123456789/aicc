#include "aicc.h"
#include <stdarg.h>

// Integer-argument registers per the AAPCS64 / Darwin arm64 ABI.
static const char *argreg[]  = {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7"};
static const char *argreg32[] = {"w0", "w1", "w2", "w3", "w4", "w5", "w6", "w7"};
// Floating-point arg registers (d0-d7 for doubles, s0-s7 for floats —
// same physical registers with different views).
static const char *fargreg[] = {"d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7"};
static const char *fargreg_s[] = {"s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7"};

// Line-level peephole. Codegen emits through emit(), which buffers
// the most recent line and, before flushing it, checks whether the
// (buffered, new) pair matches a known redundancy. The only pattern
// rewritten today is the classic `push(); pop(reg);` produced by a
// binary-operator evaluation:
//
//     str x0, [sp, #-16]!     ->
//     ldr xK, [sp], #16            mov xK, x0      (or dropped if xK = x0)
//
// which collapses two memory accesses per binary op to a register
// move. Direct `printf` remains for .data-section emission so string
// literals land verbatim without going through the peephole.

static char buf_line[256];
static int  buf_has;

static void emit_flush(void) {
    if (buf_has) {
        fputs(buf_line, stdout);
        buf_has = 0;
    }
}

static void emit(const char *fmt, ...) {
    char cur[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cur, sizeof cur, fmt, ap);
    va_end(ap);

    // Peephole: buffered push immediately followed by a pop fuses
    // into a mov (or vanishes entirely for pop("x0")).
    if (buf_has && !strcmp(buf_line, "    str x0, [sp, #-16]!\n")) {
        char reg[8];
        if (sscanf(cur, "    ldr %7[^,], [sp], #16", reg) == 1) {
            if (strcmp(reg, "x0") != 0)
                printf("    mov %s, x0\n", reg);
            buf_has = 0;
            return;
        }
    }

    emit_flush();
    // Anything that isn't a candidate for the push-pop fusion is
    // flushed straight through; only `str x0, [sp, #-16]!` is held
    // back in case a `ldr xK, [sp], #16` follows.
    if (!strcmp(cur, "    str x0, [sp, #-16]!\n")) {
        strcpy(buf_line, cur);
        buf_has = 1;
    } else {
        fputs(cur, stdout);
    }
}

#define printf emit

static Obj *current_fn;

// Labels currently in scope for break/continue.
static int brk_label;
static int cont_label;

// Emit `mov reg, #imm` with movk continuation for large immediates.
static void emit_imm(const char *reg, long val) {
    if (val >= 0 && val < 65536) {
        printf("    mov %s, #%ld\n", reg, val);
        return;
    }
    printf("    mov %s, #%ld\n", reg, val & 0xffff);
    long v = (val >> 16) & 0xffff;
    if (v) printf("    movk %s, #%ld, lsl #16\n", reg, v);
    v = (val >> 32) & 0xffff;
    if (v) printf("    movk %s, #%ld, lsl #32\n", reg, v);
    v = (val >> 48) & 0xffff;
    if (v) printf("    movk %s, #%ld, lsl #48\n", reg, v);
}

// sub sp, sp, #n — splitting via a scratch register when n > 4095.
static void emit_sub_sp(int n) {
    if (n <= 4095) {
        printf("    sub sp, sp, #%d\n", n);
        return;
    }
    emit_imm("x9", n);
    printf("    sub sp, sp, x9\n");
}

// x0 = x29 - off. Uses a scratch for off > 4095.
static void emit_local_addr(int off) {
    if (off <= 4095) {
        printf("    sub x0, x29, #%d\n", off);
        return;
    }
    emit_imm("x9", off);
    printf("    sub x0, x29, x9\n");
}

// Emit a store of `reg` at [x29, #-off]. Uses a scratch for off > 255.
static void emit_store_local(const char *reg, int off, int is_strb, int is_strh, int is_strw) {
    if (off <= 255) {
        const char *op = is_strb ? "strb" : is_strh ? "strh" : "str";
        (void)is_strw;
        printf("    %s %s, [x29, #-%d]\n", op, reg, off);
        return;
    }
    emit_imm("x9", off);
    printf("    sub x9, x29, x9\n");
    const char *op = is_strb ? "strb" : is_strh ? "strh" : "str";
    printf("    %s %s, [x9]\n", op, reg);
}

// Darwin arm64 requires a 16-byte aligned SP on all memory accesses,
// so each push/pop moves SP by 16 even though we only use 8 bytes.
static void push(void) {
    printf("    str x0, [sp, #-16]!\n");
}

static void pop(const char *reg) {
    printf("    ldr %s, [sp], #16\n", reg);
}

static int label_count(void);

// Inline memcpy of `size` bytes from x0 to x1. Used by struct copy
// paths (assignment, struct-by-value arg/return lowering).
static void copy_struct_bytes_x0_to_x1(int size) {
    int c = label_count();
    printf("    mov x2, #0\n");
    printf("L.cpy.%d:\n", c);
    printf("    cmp x2, #%d\n", size);
    printf("    b.ge L.cpyend.%d\n", c);
    printf("    ldrb w3, [x0, x2]\n");
    printf("    strb w3, [x1, x2]\n");
    printf("    add x2, x2, #1\n");
    printf("    b L.cpy.%d\n", c);
    printf("L.cpyend.%d:\n", c);
}

static void gen_expr(Node *node);
static void gen_stmt(Node *node);

// Pre-pass: walk the function body and assign an x29-relative scratch
// offset to every funcall whose return type is a struct (≤16 bytes).
// After assign_lvar_offsets ran, fn->stack_size is the total space
// for all source-level locals; we extend it by 16 bytes per such
// funcall so every call has an independent spill slot that survives
// intervening push/pop sequences.
static void assign_ret_buf_offsets(Node *node, Obj *fn);
static void assign_ret_buf_offsets_list(Node *list, Obj *fn) {
    for (Node *n = list; n; n = n->next) assign_ret_buf_offsets(n, fn);
}
static int cg_align_to(int n, int a) { return (n + a - 1) / a * a; }
static void assign_ret_buf_offsets(Node *node, Obj *fn) {
    if (!node) return;
    if (node->kind == ND_FUNCALL &&
        node->ty && node->ty->kind == TY_STRUCT) {
        // Size the scratch to fit the actual return struct. The
        // ≤16 B register path only writes 16 bytes, the hidden-
        // pointer path writes sizeof(struct).
        int sz = node->ty->size <= 16 ? 16 : cg_align_to(node->ty->size, 16);
        fn->stack_size = cg_align_to(fn->stack_size + sz, 16);
        node->ret_buf_offset = fn->stack_size;
    }
    // Any struct arg bigger than 16 B also needs a caller-side
    // buffer: we memcpy the struct there and pass its address.
    if (node->kind == ND_FUNCALL) {
        for (Node *a = node->args; a; a = a->next) {
            if (a->ty && a->ty->kind == TY_STRUCT && a->ty->size > 16) {
                int sz = cg_align_to(a->ty->size, 16);
                fn->stack_size = cg_align_to(fn->stack_size + sz, 16);
                a->ret_buf_offset = fn->stack_size;
            }
        }
    }
    assign_ret_buf_offsets(node->lhs, fn);
    assign_ret_buf_offsets(node->rhs, fn);
    assign_ret_buf_offsets(node->cond, fn);
    assign_ret_buf_offsets(node->then, fn);
    assign_ret_buf_offsets(node->els, fn);
    assign_ret_buf_offsets(node->init, fn);
    assign_ret_buf_offsets(node->inc, fn);
    assign_ret_buf_offsets_list(node->body, fn);
    assign_ret_buf_offsets_list(node->args, fn);
}

// If x0 holds the address of a scalar, load it into the register
// that matches its type: d0 for double, s0 for float, x0/w0 for
// integers (sign- or zero-extending per signedness). Arrays, structs
// and functions keep the address — their "value" is their address.
static void load(Type *ty) {
    if (ty->kind == TY_ARRAY || ty->kind == TY_STRUCT || ty->kind == TY_FUNC)
        return;
    if (ty->kind == TY_FLOAT)  { printf("    ldr s0, [x0]\n"); return; }
    if (ty->kind == TY_DOUBLE) { printf("    ldr d0, [x0]\n"); return; }
    int u = ty->is_unsigned;
    if (ty->size == 1) {
        if (u) printf("    ldrb w0, [x0]\n");
        else   printf("    ldrsb w0, [x0]\n");
    } else if (ty->size == 2) {
        if (u) printf("    ldrh w0, [x0]\n");
        else   printf("    ldrsh w0, [x0]\n");
    } else if (ty->size == 4) {
        // ldr w0 zero-extends into x0; ldrsw x0 sign-extends.
        if (u) printf("    ldr w0, [x0]\n");
        else   printf("    ldrsw x0, [x0]\n");
    } else {
        printf("    ldr x0, [x0]\n");
    }
}

// x0 = address of the storage unit holding the bit-field m.
// Load the unit, left-shift so the bit-field's MSB sits at the
// unit's MSB, then right-shift by (unit_bits - width) to extract the
// field; signed fields use asr (sign-extend), unsigned use lsr.
static void load_bitfield(Member *m) {
    int unit = m->ty->size;
    int unit_bits = unit * 8;
    if (unit == 1)      printf("    ldrb w0, [x0]\n");
    else if (unit == 2) printf("    ldrh w0, [x0]\n");
    else if (unit == 4) printf("    ldr w0, [x0]\n");
    else                printf("    ldr x0, [x0]\n");
    int left  = unit_bits - m->bit_offset - m->bit_width;
    int right = unit_bits - m->bit_width;
    const char *sr = m->ty->is_unsigned ? "lsr" : "asr";
    if (unit == 8) {
        if (left)  printf("    lsl x0, x0, #%d\n", left);
        if (right) printf("    %s x0, x0, #%d\n", sr, right);
    } else {
        if (left)  printf("    lsl w0, w0, #%d\n", left);
        if (right) printf("    %s w0, w0, #%d\n", sr, right);
        printf("    sxtw x0, w0\n");
    }
}

// Value to store is in x0 (integers), s0 (float), or d0 (double);
// the destination address is on top of the stack.
static void store(Type *ty) {
    printf("    ldr x1, [sp], #16\n");
    if (ty->kind == TY_FLOAT)  { printf("    str s0, [x1]\n"); return; }
    if (ty->kind == TY_DOUBLE) { printf("    str d0, [x1]\n"); return; }
    if (ty->size == 1)      printf("    strb w0, [x1]\n");
    else if (ty->size == 2) printf("    strh w0, [x1]\n");
    else if (ty->size == 4) printf("    str w0, [x1]\n");
    else                    printf("    str x0, [x1]\n");
}

// Push the current float/double value (in s0 / d0) onto the stack.
static void push_f(void) {
    printf("    str d0, [sp, #-16]!\n");
}
static void pop_f(const char *reg) {
    printf("    ldr %s, [sp], #16\n", reg);
}

// Convert the current "expression value" (in x0, s0, or d0 per
// `from`) to its `to` counterpart in-place so the next step can
// consume it without caring about the original type.
static void convert_type(Type *from, Type *to) {
    if (from == to || from->kind == to->kind) return;
    // int-kind → float kinds
    if (is_integer(from) && to->kind == TY_DOUBLE) {
        const char *op = from->is_unsigned ? "ucvtf" : "scvtf";
        if (from->size <= 4) printf("    %s d0, w0\n", op);
        else                 printf("    %s d0, x0\n", op);
        return;
    }
    if (is_integer(from) && to->kind == TY_FLOAT) {
        const char *op = from->is_unsigned ? "ucvtf" : "scvtf";
        if (from->size <= 4) printf("    %s s0, w0\n", op);
        else                 printf("    %s s0, x0\n", op);
        return;
    }
    // float kinds → int-kind
    if (from->kind == TY_DOUBLE && is_integer(to)) {
        if (to->size <= 4) printf("    fcvtzs w0, d0\n");
        else               printf("    fcvtzs x0, d0\n");
        return;
    }
    if (from->kind == TY_FLOAT && is_integer(to)) {
        if (to->size <= 4) printf("    fcvtzs w0, s0\n");
        else               printf("    fcvtzs x0, s0\n");
        return;
    }
    // between the two floating kinds
    if (from->kind == TY_FLOAT  && to->kind == TY_DOUBLE) {
        printf("    fcvt d0, s0\n");
        return;
    }
    if (from->kind == TY_DOUBLE && to->kind == TY_FLOAT) {
        printf("    fcvt s0, d0\n");
        return;
    }
    // integer-to-integer widening is handled by the existing load /
    // sign-extension paths, so no action needed here.
}

// Anonymous file-local labels like "L..N" (strings, compiler-minted
// statics) keep the raw name so the linker sees them as file-local
// per the Mach-O convention. Everything else (including user-written
// `static int foo`) keeps Darwin's leading underscore.
static const char *sym_prefix(Obj *v) {
    if (v->name[0] == 'L' && v->name[1] == '.' && v->name[2] == '.')
        return "";
    return "_";
}

// Load the address of node's lvalue into x0.
static void gen_addr(Node *node) {
    switch (node->kind) {
    case ND_VAR:
        if (node->var->is_local) {
            emit_local_addr(node->var->offset);
        } else {
            const char *p = sym_prefix(node->var);
            // Extern data symbols may live in a dylib; on Darwin we
            // reach them through the GOT. Functions use `bl _name`
            // directly elsewhere, so they don't come through here.
            if (!node->var->is_definition && !node->var->is_function) {
                printf("    adrp x0, %s%s@GOTPAGE\n", p, node->var->name);
                printf("    ldr x0, [x0, %s%s@GOTPAGEOFF]\n", p, node->var->name);
            } else {
                printf("    adrp x0, %s%s@PAGE\n", p, node->var->name);
                printf("    add x0, x0, %s%s@PAGEOFF\n", p, node->var->name);
            }
        }
        return;
    case ND_DEREF:
        gen_expr(node->lhs);
        return;
    case ND_MEMBER:
        gen_addr(node->lhs);
        if (node->member->offset)
            printf("    add x0, x0, #%d\n", node->member->offset);
        return;
    case ND_COMMA:
        gen_expr(node->lhs);
        gen_addr(node->rhs);
        return;
    default:
        break;
    }
    error_tok(node->tok, "not an lvalue");
}

static int label_count(void) {
    static int i = 1;
    return i++;
}

static void gen_expr(Node *node) {
    switch (node->kind) {
    case ND_NUM:
        if (node->ty && node->ty->kind == TY_DOUBLE) {
            // Move the IEEE 754 bit pattern through x1 so we can
            // materialise any double constant without a .data lookup.
            union { double d; long l; } u = { .d = node->fval };
            emit_imm("x1", u.l);
            printf("    fmov d0, x1\n");
            return;
        }
        if (node->ty && node->ty->kind == TY_FLOAT) {
            union { float f; int i; } u = { .f = (float)node->fval };
            emit_imm("x1", (long)(unsigned int)u.i);
            printf("    fmov s0, w1\n");
            return;
        }
        emit_imm("x0", node->val);
        return;
    case ND_NEG:
        gen_expr(node->lhs);
        printf("    neg x0, x0\n");
        return;
    case ND_NOT:
        gen_expr(node->lhs);
        printf("    cmp x0, #0\n");
        printf("    cset x0, eq\n");
        return;
    case ND_BITNOT:
        gen_expr(node->lhs);
        printf("    mvn x0, x0\n");
        return;
    case ND_VAR:
        gen_addr(node);
        load(node->ty);
        return;
    case ND_ADDR:
        gen_addr(node->lhs);
        return;
    case ND_DEREF:
        gen_expr(node->lhs);
        load(node->ty);
        return;
    case ND_MEMBER:
        gen_addr(node);
        if (node->member->is_bitfield) load_bitfield(node->member);
        else load(node->ty);
        return;
    case ND_CAST:
        gen_expr(node->lhs);
        convert_type(node->lhs->ty, node->ty);
        return;
    case ND_LABEL_ADDR:
        // Load the address of a function-local label into x0. The
        // unique_label is a `L..N`-style file-local symbol, which the
        // Mach-O assembler still accepts for adrp/add relocations.
        printf("    adrp x0, %s@PAGE\n", node->unique_label);
        printf("    add x0, x0, %s@PAGEOFF\n", node->unique_label);
        return;
    case ND_VA_START:
        // Store (x29 + 16) — the first variadic slot — into *ap.
        gen_addr(node->lhs);
        push();
        printf("    add x0, x29, #16\n");
        pop("x1");
        printf("    str x0, [x1]\n");
        return;
    case ND_VA_ARG: {
        // x0 = *ap (load the 8-byte slot value), then advance *ap by 8.
        gen_addr(node->lhs);            // &ap
        printf("    mov x9, x0\n");     // save &ap in x9
        printf("    ldr x0, [x9]\n");   // ap's current value (a pointer)
        printf("    mov x10, x0\n");    // save old ptr for the load
        printf("    add x0, x0, #8\n"); // new ap
        printf("    str x0, [x9]\n");   // write back
        printf("    mov x0, x10\n");    // x0 points to the slot
        load(node->ty);                 // load value of the right width
        return;
    }
    case ND_ASSIGN: {
        // Bit-field assignment: read-modify-write the storage unit.
        if (node->lhs->kind == ND_MEMBER && node->lhs->member->is_bitfield) {
            Member *m = node->lhs->member;
            int unit = m->ty->size;
            int unit_bits = unit * 8;
            unsigned long all_ones =
                (unit_bits == 64) ? ~0UL : ((1UL << unit_bits) - 1);
            unsigned long value_mask = (1UL << m->bit_width) - 1;
            unsigned long field_mask = value_mask << m->bit_offset;
            unsigned long keep_mask = ~field_mask & all_ones;

            gen_expr(node->rhs);
            push();                     // save rhs
            gen_addr(node->lhs);        // x0 = addr of storage unit
            printf("    mov x1, x0\n");
            if (unit == 1)      printf("    ldrb w2, [x1]\n");
            else if (unit == 2) printf("    ldrh w2, [x1]\n");
            else if (unit == 4) printf("    ldr w2, [x1]\n");
            else                printf("    ldr x2, [x1]\n");
            emit_imm("x3", (long)keep_mask);
            printf("    and x2, x2, x3\n");
            pop("x0");                  // rhs back in x0
            emit_imm("x3", (long)value_mask);
            printf("    and x0, x0, x3\n");
            if (m->bit_offset)
                printf("    lsl x0, x0, #%d\n", m->bit_offset);
            printf("    orr x2, x2, x0\n");
            if (unit == 1)      printf("    strb w2, [x1]\n");
            else if (unit == 2) printf("    strh w2, [x1]\n");
            else if (unit == 4) printf("    str w2, [x1]\n");
            else                printf("    str x2, [x1]\n");
            // Expression value = stored field sign-extended.
            int left  = unit_bits - m->bit_offset - m->bit_width;
            int right = unit_bits - m->bit_width;
            if (unit == 8) {
                printf("    mov x0, x2\n");
                if (left)  printf("    lsl x0, x0, #%d\n", left);
                if (right) printf("    asr x0, x0, #%d\n", right);
            } else {
                printf("    mov w0, w2\n");
                if (left)  printf("    lsl w0, w0, #%d\n", left);
                if (right) printf("    asr w0, w0, #%d\n", right);
                printf("    sxtw x0, w0\n");
            }
            return;
        }
        if (node->ty->kind == TY_STRUCT) {
            // Struct-to-struct assignment: copy ty->size bytes from the
            // rhs's address to the lhs's address.
            gen_addr(node->lhs);
            push();
            gen_expr(node->rhs);         // x0 = rhs address (struct decays to address via load's skip)
            pop("x1");                    // x1 = lhs address
            copy_struct_bytes_x0_to_x1(node->ty->size);
            return;
        }
        gen_addr(node->lhs);
        push();
        gen_expr(node->rhs);
        store(node->ty);
        return;
    }
    case ND_COMMA:
        gen_expr(node->lhs);
        gen_expr(node->rhs);
        return;
    case ND_STMT_EXPR:
        // Run each statement in order. ND_EXPR_STMT leaves its
        // expression's value in x0, so the last one's value is what
        // the whole `({ ... })` expression produces.
        for (Node *n = node->body; n; n = n->next)
            gen_stmt(n);
        return;
    case ND_COND: {
        int c = label_count();
        gen_expr(node->cond);
        printf("    cmp x0, #0\n");
        printf("    b.eq L.else.%d\n", c);
        gen_expr(node->then);
        printf("    b L.end.%d\n", c);
        printf("L.else.%d:\n", c);
        gen_expr(node->els);
        printf("L.end.%d:\n", c);
        return;
    }
    case ND_LOGAND: {
        int c = label_count();
        gen_expr(node->lhs);
        printf("    cmp x0, #0\n");
        printf("    b.eq L.false.%d\n", c);
        gen_expr(node->rhs);
        printf("    cmp x0, #0\n");
        printf("    b.eq L.false.%d\n", c);
        printf("    mov x0, #1\n");
        printf("    b L.end.%d\n", c);
        printf("L.false.%d:\n", c);
        printf("    mov x0, #0\n");
        printf("L.end.%d:\n", c);
        return;
    }
    case ND_LOGOR: {
        int c = label_count();
        gen_expr(node->lhs);
        printf("    cmp x0, #0\n");
        printf("    b.ne L.true.%d\n", c);
        gen_expr(node->rhs);
        printf("    cmp x0, #0\n");
        printf("    b.ne L.true.%d\n", c);
        printf("    mov x0, #0\n");
        printf("    b L.end.%d\n", c);
        printf("L.true.%d:\n", c);
        printf("    mov x0, #1\n");
        printf("L.end.%d:\n", c);
        return;
    }
    case ND_FUNCALL: {
        int is_direct = node->lhs->kind == ND_VAR && node->lhs->var->is_function;

        // Peek the callee's function type (if statically known) so we
        // know the named-parameter count for variadic calls.
        Type *ft = is_direct ? node->lhs->var->ty : node->lhs->ty;
        if (ft && ft->kind == TY_PTR) ft = ft->base;
        int is_variadic = ft && ft->kind == TY_FUNC && ft->is_variadic;

        int nfixed = 0;
        if (ft && ft->kind == TY_FUNC)
            for (Type *p = ft->params; p; p = p->next) nfixed++;

        int nargs = 0;
        for (Node *a = node->args; a; a = a->next) nargs++;
        int nvar = is_variadic && nargs > nfixed ? nargs - nfixed : 0;

        // Darwin's arm64 ABI places variadic args in the caller's frame
        // above sp, with 16-byte alignment.
        int var_space = (nvar * 8 + 15) / 16 * 16;
        if (var_space) {
            printf("    sub sp, sp, #%d\n", var_space);
            printf("    mov x10, sp\n");
        }

        int fixed_limit = is_variadic ? nfixed : nargs;

        // Pre-compute per-arg routing. AAPCS64 has independent int
        // (x0..x7) and float (d0..d7) queues; a struct 9-16 B takes
        // two int slots. This mapping is computed eagerly so the pop
        // loop can pull each arg into the register it actually owns.
        enum ArgKind { AK_INT, AK_FLT, AK_STRUCT2 };
        enum ArgKind akind[32];
        int aslot[32];
        Type *aty[32];
        int arg_count = 0;
        int int_slots = 0, flt_slots = 0;
        for (Node *a = node->args; a; a = a->next) {
            aty[arg_count] = a->ty;
            if (arg_count < fixed_limit) {
                if (is_flonum(a->ty)) {
                    akind[arg_count] = AK_FLT;
                    aslot[arg_count] = flt_slots++;
                } else if (a->ty && a->ty->kind == TY_STRUCT &&
                           a->ty->size > 8 && a->ty->size <= 16) {
                    akind[arg_count] = AK_STRUCT2;
                    aslot[arg_count] = int_slots;
                    int_slots += 2;
                } else {
                    akind[arg_count] = AK_INT;
                    aslot[arg_count] = int_slots++;
                }
            } else {
                // Variadic on Darwin: all args go on the stack in
                // 8-byte slots, so we only need the AK_INT vs
                // AK_STRUCT2 distinction for the push-shape. Mark
                // floats as AK_INT here too — push_f / push both
                // write 8 bytes into the same kind of slot.
                akind[arg_count] = a->ty && a->ty->kind == TY_STRUCT &&
                                   a->ty->size > 8 && a->ty->size <= 16
                                       ? AK_STRUCT2 : AK_INT;
                aslot[arg_count] = arg_count - nfixed;
            }
            arg_count++;
        }

        int pushed = 0;
        int i = 0;

        // For indirect calls, stash the callee first so arg evaluation
        // can't clobber the address.
        if (!is_direct) {
            gen_expr(node->lhs);
            push();
            pushed++;
        }

        for (Node *a = node->args; a; a = a->next, i++) {
            gen_expr(a);
            int is_struct_arg = a->ty && a->ty->kind == TY_STRUCT;
            // Large struct args (> 16 B) go through a caller-side
            // buffer: memcpy the struct, and treat the buffer's
            // address as an ordinary pointer-sized argument.
            if (is_struct_arg && a->ty->size > 16) {
                printf("    sub x1, x29, #%d\n", a->ret_buf_offset);
                copy_struct_bytes_x0_to_x1(a->ty->size);
                printf("    sub x0, x29, #%d\n", a->ret_buf_offset);
                is_struct_arg = 0;
            }
            if (i < fixed_limit) {
                if (akind[i] == AK_FLT) {
                    push_f();
                    pushed++;
                } else if (akind[i] == AK_STRUCT2) {
                    printf("    ldr x1, [x0, #8]\n");
                    printf("    ldr x0, [x0]\n");
                    push();                                // low
                    printf("    str x1, [sp, #-16]!\n");   // high
                    pushed += 2;
                } else if (is_struct_arg) {
                    // struct size ≤ 8: a single-slot int arg whose
                    // value is the single 8-byte word.
                    printf("    ldr x0, [x0]\n");
                    push();
                    pushed++;
                } else {
                    push();
                    pushed++;
                }
            } else {
                // Variadic slot. For floats on Darwin, the value is
                // in d0; spill it as 8 bytes. Structs still split.
                if (is_struct_arg) {
                    printf("    ldr x9, [x0]\n");
                    printf("    str x9, [x10, #%d]\n", (i - nfixed) * 8);
                    if (a->ty->size > 8) {
                        printf("    ldr x9, [x0, #8]\n");
                        printf("    str x9, [x10, #%d]\n", (i - nfixed + 1) * 8);
                    }
                } else if (is_flonum(a->ty)) {
                    printf("    str d0, [x10, #%d]\n", (i - nfixed) * 8);
                } else {
                    printf("    str x0, [x10, #%d]\n", (i - nfixed) * 8);
                }
            }
        }

        // Pop fixed args off the stack, in reverse order, into the
        // register each was routed to.
        for (int k = arg_count > fixed_limit ? fixed_limit - 1
                                              : arg_count - 1;
             k >= 0; k--) {
            if (akind[k] == AK_FLT) {
                const char **regs = aty[k]->kind == TY_DOUBLE
                                        ? fargreg : fargreg_s;
                pop_f(regs[aslot[k]]);
            } else if (akind[k] == AK_STRUCT2) {
                pop(argreg[aslot[k] + 1]);
                pop(argreg[aslot[k]]);
            } else {
                pop(argreg[aslot[k]]);
            }
        }

        // Large-struct return: AAPCS64 routes the destination through
        // x8 (the "indirect result location"). Point it at the scratch
        // slot we reserved, so the callee writes sizeof(struct) bytes
        // straight there.
        int big_struct_ret =
            node->ty && node->ty->kind == TY_STRUCT && node->ty->size > 16;
        if (big_struct_ret)
            printf("    sub x8, x29, #%d\n", node->ret_buf_offset);

        if (is_direct) {
            printf("    bl _%s\n", node->lhs->var->name);
        } else {
            pop("x9");
            printf("    blr x9\n");
        }

        if (var_space)
            printf("    add sp, sp, #%d\n", var_space);

        // Struct return value:
        //   size ≤ 16: callee placed up to 16 bytes in x0/x1. Spill
        //     them into the x29-relative scratch so the return value's
        //     address is stable across enclosing push/pop sequences.
        //   size > 16: the scratch already holds the struct (the
        //     callee wrote directly to [x8]); just hand the caller the
        //     scratch's address in x0.
        if (node->ty && node->ty->kind == TY_STRUCT) {
            int off = node->ret_buf_offset;
            if (node->ty->size <= 16) {
                printf("    str x0, [x29, #-%d]\n", off);
                if (node->ty->size > 8)
                    printf("    str x1, [x29, #-%d]\n", off - 8);
            }
            printf("    sub x0, x29, #%d\n", off);
        }
        return;
    }
    default:
        break;
    }

    // Floating-point binary op: both operands are promoted to the
    // result type before fadd/fsub/fmul/fdiv. Comparisons emit fcmp
    // and cset. Only homogeneous float↔float binary ops are handled
    // here; mixing integer and float is the user's job today via
    // an explicit cast — heterogeneous auto-promotion inside binary
    // ops is not wired in yet.
    if (node->ty && is_flonum(node->ty)) {
        gen_expr(node->rhs);
        convert_type(node->rhs->ty, node->ty);
        push_f();
        gen_expr(node->lhs);
        convert_type(node->lhs->ty, node->ty);
        const char *dreg = node->ty->kind == TY_DOUBLE ? "d" : "s";
        pop_f(node->ty->kind == TY_DOUBLE ? "d1" : "s1");
        switch (node->kind) {
        case ND_ADD: printf("    fadd %s0, %s0, %s1\n", dreg, dreg, dreg); return;
        case ND_SUB: printf("    fsub %s0, %s0, %s1\n", dreg, dreg, dreg); return;
        case ND_MUL: printf("    fmul %s0, %s0, %s1\n", dreg, dreg, dreg); return;
        case ND_DIV: printf("    fdiv %s0, %s0, %s1\n", dreg, dreg, dreg); return;
        default: break;
        }
        error_tok(node->tok, "invalid float binary op");
    }
    // Comparisons between two floats always return int. Detect those
    // by inspecting the operand types (not the result type).
    if (node->lhs && node->rhs &&
        (is_flonum(node->lhs->ty) || is_flonum(node->rhs->ty))) {
        Type *cmp_ty = node->lhs->ty->kind == TY_DOUBLE ||
                       node->rhs->ty->kind == TY_DOUBLE
                           ? ty_double : ty_float;
        gen_expr(node->rhs);
        convert_type(node->rhs->ty, cmp_ty);
        push_f();
        gen_expr(node->lhs);
        convert_type(node->lhs->ty, cmp_ty);
        const char *dreg = cmp_ty->kind == TY_DOUBLE ? "d" : "s";
        pop_f(cmp_ty->kind == TY_DOUBLE ? "d1" : "s1");
        printf("    fcmp %s0, %s1\n", dreg, dreg);
        switch (node->kind) {
        case ND_EQ: printf("    cset x0, eq\n"); return;
        case ND_NE: printf("    cset x0, ne\n"); return;
        case ND_LT: printf("    cset x0, mi\n"); return;
        case ND_LE: printf("    cset x0, ls\n"); return;
        default: break;
        }
        error_tok(node->tok, "invalid float compare");
    }

    gen_expr(node->rhs);
    push();
    gen_expr(node->lhs);
    pop("x1");

    // Signedness for the operation derives from the "common type" of
    // the two operands (C's usual arithmetic conversions): widen to
    // the bigger size, and on a tie let unsigned win. For comparisons
    // this is needed at codegen time because node->ty is always int.
    int op_unsigned;
    if (node->kind == ND_SHR) {
        // Shift right: the shifted operand's own signedness picks
        // arithmetic vs logical right shift (the rhs is just a count).
        op_unsigned = node->lhs->ty && node->lhs->ty->is_unsigned;
    } else {
        Type *lt = node->lhs->ty, *rt = node->rhs->ty;
        int sz_l = lt ? lt->size : 0;
        int sz_r = rt ? rt->size : 0;
        int u_l = lt ? lt->is_unsigned : 0;
        int u_r = rt ? rt->is_unsigned : 0;
        if (sz_l > sz_r)      op_unsigned = u_l;
        else if (sz_r > sz_l) op_unsigned = u_r;
        else                  op_unsigned = u_l || u_r;
    }

    switch (node->kind) {
    case ND_ADD: printf("    add x0, x0, x1\n"); return;
    case ND_SUB: printf("    sub x0, x0, x1\n"); return;
    case ND_MUL: printf("    mul x0, x0, x1\n"); return;
    case ND_DIV:
        printf("    %s x0, x0, x1\n", op_unsigned ? "udiv" : "sdiv");
        return;
    case ND_MOD:
        printf("    %s x2, x0, x1\n", op_unsigned ? "udiv" : "sdiv");
        printf("    msub x0, x2, x1, x0\n");
        return;
    case ND_BITAND: printf("    and x0, x0, x1\n"); return;
    case ND_BITOR:  printf("    orr x0, x0, x1\n"); return;
    case ND_BITXOR: printf("    eor x0, x0, x1\n"); return;
    case ND_SHL:    printf("    lsl x0, x0, x1\n"); return;
    case ND_SHR:
        printf("    %s x0, x0, x1\n", op_unsigned ? "lsr" : "asr");
        return;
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
        printf("    cset x0, %s\n", op_unsigned ? "lo" : "lt");
        return;
    case ND_LE:
        printf("    cmp x0, x1\n");
        printf("    cset x0, %s\n", op_unsigned ? "ls" : "le");
        return;
    default:
        break;
    }
    error_tok(node->tok, "invalid node kind");
}

// Emit a DWARF-line directive for the source line this statement
// starts at. The assembler turns these into a `__debug_line` table
// inside the Mach-O object, which lldb consumes for breakpoints and
// stack traces. `.file 1` is declared once at the top of the text
// section; statements from other translation units (headers, `-e`
// input) share that file number — the line numbers are still right,
// only the path attribution is approximate.
static int last_loc_line;
static void emit_loc(Node *node) {
    if (!node || !node->tok || !node->tok->line_no) return;
    int line = node->tok->line_no;
    if (line == last_loc_line) return;
    last_loc_line = line;
    printf("    .loc 1 %d\n", line);
}

static void gen_stmt(Node *node) {
    emit_loc(node);
    switch (node->kind) {
    case ND_EXPR_STMT:
        gen_expr(node->lhs);
        return;
    case ND_VLA_ALLOC: {
        // Runtime stack allocation for a VLA declaration. We kept this
        // out of gen_expr deliberately: `sub sp, sp, x0` would shift
        // the push/pop scratch stack the surrounding expression is
        // using to carry saved values. As a statement there is no such
        // expression context — the only invariant is that x29 stays
        // fixed, so locals addressed via x29-relative offsets are
        // still reachable.
        //
        //   gen size into x0, align up to 16, sub sp, store sp into
        //   the pointer-slot at [x29, #-offset].
        gen_expr(node->cond);
        printf("    add x0, x0, #15\n");
        printf("    and x0, x0, #-16\n");
        printf("    sub sp, sp, x0\n");
        printf("    mov x1, sp\n");
        printf("    str x1, [x29, #-%d]\n", node->var->offset);
        return;
    }
    case ND_RETURN:
        if (node->lhs) {
            gen_expr(node->lhs);
            // Struct-by-value return:
            //   size ≤ 16: pack the first 1-2 8-byte words into x0/x1
            //     per the AAPCS64 register path.
            //   size >16: copy the bytes to the caller-provided buffer
            //     whose address we saved at prologue; leave that
            //     address in x0 as a convenience.
            if (node->lhs->ty && node->lhs->ty->kind == TY_STRUCT) {
                Type *rt = node->lhs->ty;
                if (rt->size <= 16) {
                    if (rt->size > 8) {
                        printf("    ldr x1, [x0, #8]\n");
                        printf("    ldr x0, [x0]\n");
                    } else {
                        printf("    ldr x0, [x0]\n");
                    }
                } else {
                    printf("    ldr x1, [x29, #-%d]\n",
                           current_fn->ret_ptr_offset);
                    copy_struct_bytes_x0_to_x1(rt->size);
                    printf("    ldr x0, [x29, #-%d]\n",
                           current_fn->ret_ptr_offset);
                }
            }
        }
        printf("    b L.return.%s\n", current_fn->name);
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
        int saved_brk = brk_label, saved_cont = cont_label;
        brk_label = c;
        cont_label = c;

        if (node->is_do_while) {
            // do { body } while (cond);
            printf("L.begin.%d:\n", c);
            gen_stmt(node->then);
            printf("L.cont.%d:\n", c);
            gen_expr(node->cond);
            printf("    cmp x0, #0\n");
            printf("    b.ne L.begin.%d\n", c);
            printf("L.end.%d:\n", c);
        } else {
            if (node->init) gen_stmt(node->init);
            printf("L.begin.%d:\n", c);
            if (node->cond) {
                gen_expr(node->cond);
                printf("    cmp x0, #0\n");
                printf("    b.eq L.end.%d\n", c);
            }
            gen_stmt(node->then);
            printf("L.cont.%d:\n", c);
            if (node->inc) gen_expr(node->inc);
            printf("    b L.begin.%d\n", c);
            printf("L.end.%d:\n", c);
        }

        brk_label = saved_brk;
        cont_label = saved_cont;
        return;
    }
    case ND_SWITCH: {
        int c = label_count();
        int saved_brk = brk_label;
        brk_label = c;

        gen_expr(node->cond);
        for (Node *n = node->case_next; n; n = n->case_next) {
            n->case_label = label_count();
            if (n->is_range) {
                int skip = label_count();
                emit_imm("x1", n->val);
                printf("    cmp x0, x1\n");
                printf("    b.lt L.case.%d\n", skip);
                emit_imm("x1", n->val2);
                printf("    cmp x0, x1\n");
                printf("    b.le L.case.%d\n", n->case_label);
                printf("L.case.%d:\n", skip);
            } else {
                emit_imm("x1", n->val);
                printf("    cmp x0, x1\n");
                printf("    b.eq L.case.%d\n", n->case_label);
            }
        }
        if (node->default_case) {
            node->default_case->case_label = label_count();
            printf("    b L.case.%d\n", node->default_case->case_label);
        }
        printf("    b L.end.%d\n", c);
        gen_stmt(node->then);
        printf("L.end.%d:\n", c);

        brk_label = saved_brk;
        return;
    }
    case ND_CASE:
        printf("L.case.%d:\n", node->case_label);
        gen_stmt(node->lhs);
        return;
    case ND_BREAK:
        if (!brk_label) error_tok(node->tok, "stray 'break'");
        printf("    b L.end.%d\n", brk_label);
        return;
    case ND_CONTINUE:
        if (!cont_label) error_tok(node->tok, "stray 'continue'");
        printf("    b L.cont.%d\n", cont_label);
        return;
    case ND_GOTO:
        printf("    b %s\n", node->unique_label);
        return;
    case ND_GOTO_EXPR:
        gen_expr(node->lhs);
        printf("    br x0\n");
        return;
    case ND_LABEL:
        printf("%s:\n", node->unique_label);
        gen_stmt(node->lhs);
        return;
    default:
        break;
    }
    error_tok(node->tok, "invalid statement");
}

static int log2_align(int n) {
    int r = 0;
    while (n > 1) { n >>= 1; r++; }
    return r;
}

static void emit_data(Obj *prog) {
    int first = 1;
    for (Obj *v = prog; v; v = v->next) {
        if (v->is_function) continue;
        if (!v->is_definition) continue;   // extern-only, no storage
        if (first) {
            printf(".section __DATA,__data\n");
            first = 0;
        }

        const char *prefix = sym_prefix(v);
        if (!v->is_static) printf(".globl %s%s\n", prefix, v->name);
        printf(".p2align %d\n", log2_align(v->ty->align));
        printf("%s%s:\n", prefix, v->name);

        if (!v->init_data && !v->rels) {
            printf("    .zero %d\n", v->ty->size);
            continue;
        }

        // Walk the storage byte-by-byte, switching to `.quad sym+addend`
        // when we reach a relocation's offset.
        Relocation *r = v->rels;
        int pos = 0;
        while (pos < v->ty->size) {
            if (r && r->offset == pos) {
                // Find the target Obj (if any) so we can emit with the
                // right underscore convention.
                Obj *tgt = NULL;
                for (Obj *o = prog; o; o = o->next)
                    if (!strcmp(o->name, r->label)) { tgt = o; break; }
                const char *tprefix = "_";
                if (tgt) tprefix = sym_prefix(tgt);
                if (r->addend == 0)
                    printf("    .quad %s%s\n", tprefix, r->label);
                else
                    printf("    .quad %s%s + %ld\n", tprefix, r->label, r->addend);
                pos += 8;
                r = r->next;
                continue;
            }
            if (v->init_data)
                printf("    .byte %d\n", (unsigned char)v->init_data[pos]);
            else
                printf("    .byte 0\n");
            pos++;
        }
    }
}

// Pick a file path to tag every `.loc 1 N` with. We prefer the
// first function body's token (same file most source came from);
// fall back to a placeholder so assembly without a real origin
// still validates through `as`.
static const char *pick_source_file(Obj *prog) {
    for (Obj *fn = prog; fn; fn = fn->next) {
        if (fn->is_function && fn->body && fn->body->tok && fn->body->tok->file)
            return fn->body->tok->file;
    }
    return "<source>";
}

static void emit_text(Obj *prog) {
    int first = 1;
    for (Obj *fn = prog; fn; fn = fn->next) {
        if (!fn->is_function) continue;
        if (!fn->body) continue;  // extern / implicit declaration, no body
        if (first) {
            printf(".section __TEXT,__text\n");
            printf(".file 1 \"%s\"\n", pick_source_file(prog));
            first = 0;
        }

        current_fn = fn;

        // Reserve per-call scratch slots for struct-returning
        // funcalls; this must happen before we emit the prologue's
        // stack allocation.
        assign_ret_buf_offsets(fn->body, fn);

        // If this function itself returns a struct > 16 B, AAPCS64
        // hands the caller's buffer address to us in x8. Reserve an
        // 8-byte local slot to save it — ND_RETURN loads it back when
        // the function wants to deposit the return value.
        Type *fn_rt = fn->ty && fn->ty->kind == TY_FUNC
                          ? fn->ty->return_ty : NULL;
        int returns_big_struct =
            fn_rt && fn_rt->kind == TY_STRUCT && fn_rt->size > 16;
        if (returns_big_struct) {
            fn->stack_size = cg_align_to(fn->stack_size + 8, 16);
            fn->ret_ptr_offset = fn->stack_size;
        }

        fn->stack_size = cg_align_to(fn->stack_size, 16);

        if (!fn->is_static) printf(".globl _%s\n", fn->name);
        printf(".p2align 2\n");
        printf("_%s:\n", fn->name);

        printf("    stp x29, x30, [sp, #-16]!\n");
        printf("    mov x29, sp\n");
        if (fn->stack_size) emit_sub_sp(fn->stack_size);

        // Save x8 (the caller-supplied result buffer address) early —
        // it must survive any intervening calls the function body makes.
        if (returns_big_struct)
            printf("    str x8, [x29, #-%d]\n", fn->ret_ptr_offset);

        // AAPCS64 uses independent x0..x7 and d0..d7 queues, so we
        // count int and float arg slots separately.
        int int_i = 0, flt_i = 0;
        for (Obj *p = fn->params; p; p = p->next) {
            if (is_flonum(p->ty)) {
                if (p->ty->kind == TY_DOUBLE)
                    printf("    str %s, [x29, #-%d]\n",
                           fargreg[flt_i], p->offset);
                else
                    printf("    str %s, [x29, #-%d]\n",
                           fargreg_s[flt_i], p->offset);
                flt_i++;
            } else if (p->ty->kind == TY_STRUCT) {
                if (p->ty->size > 16) {
                    printf("    mov x0, %s\n", argreg[int_i]);
                    printf("    sub x1, x29, #%d\n", p->offset);
                    copy_struct_bytes_x0_to_x1(p->ty->size);
                } else {
                    emit_store_local(argreg[int_i], p->offset, 0, 0, 0);
                    if (p->ty->size > 8) {
                        int_i++;
                        emit_store_local(argreg[int_i], p->offset - 8, 0, 0, 0);
                    }
                }
                int_i++;
            } else if (p->ty->size == 1) {
                emit_store_local(argreg32[int_i], p->offset, 1, 0, 0);
                int_i++;
            } else if (p->ty->size == 2) {
                emit_store_local(argreg32[int_i], p->offset, 0, 1, 0);
                int_i++;
            } else if (p->ty->size == 4) {
                emit_store_local(argreg32[int_i], p->offset, 0, 0, 1);
                int_i++;
            } else {
                emit_store_local(argreg[int_i], p->offset, 0, 0, 0);
                int_i++;
            }
        }

        gen_stmt(fn->body);

        printf("L.return.%s:\n", fn->name);
        printf("    mov sp, x29\n");
        printf("    ldp x29, x30, [sp], #16\n");
        printf("    ret\n");
    }
}

void codegen(Obj *prog) {
    emit_data(prog);
    emit_text(prog);
}
