#include "aicc.h"

static Type ty_auto_inst   = {.kind = TY_AUTO,   .size = 0, .align = 0};
static Type ty_void_inst   = {.kind = TY_VOID,   .size = 1, .align = 1};
static Type ty_char_inst   = {.kind = TY_CHAR,   .size = 1, .align = 1};
static Type ty_short_inst  = {.kind = TY_SHORT,  .size = 2, .align = 2};
static Type ty_int_inst    = {.kind = TY_INT,    .size = 4, .align = 4};
static Type ty_long_inst   = {.kind = TY_LONG,   .size = 8, .align = 8};
static Type ty_uchar_inst  = {.kind = TY_CHAR,   .size = 1, .align = 1, .is_unsigned = 1};
static Type ty_ushort_inst = {.kind = TY_SHORT,  .size = 2, .align = 2, .is_unsigned = 1};
static Type ty_uint_inst   = {.kind = TY_INT,    .size = 4, .align = 4, .is_unsigned = 1};
static Type ty_ulong_inst  = {.kind = TY_LONG,   .size = 8, .align = 8, .is_unsigned = 1};
static Type ty_float_inst  = {.kind = TY_FLOAT,  .size = 4, .align = 4};
static Type ty_double_inst = {.kind = TY_DOUBLE, .size = 8, .align = 8};
Type *ty_auto   = &ty_auto_inst;
Type *ty_void   = &ty_void_inst;
Type *ty_char   = &ty_char_inst;
Type *ty_short  = &ty_short_inst;
Type *ty_int    = &ty_int_inst;
Type *ty_long   = &ty_long_inst;
Type *ty_uchar  = &ty_uchar_inst;
Type *ty_ushort = &ty_ushort_inst;
Type *ty_uint   = &ty_uint_inst;
Type *ty_ulong  = &ty_ulong_inst;
Type *ty_float  = &ty_float_inst;
Type *ty_double = &ty_double_inst;

int is_integer(Type *ty) {
    TypeKind k = ty->kind;
    return k == TY_CHAR || k == TY_SHORT || k == TY_INT || k == TY_LONG;
}

int is_flonum(Type *ty) {
    return ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE;
}

int is_numeric(Type *ty) { return is_integer(ty) || is_flonum(ty); }

Type *copy_type(Type *ty) {
    Type *ret = calloc(1, sizeof(Type));
    *ret = *ty;
    return ret;
}

Type *pointer_to(Type *base) {
    Type *ty = calloc(1, sizeof(Type));
    ty->kind = TY_PTR;
    ty->size = 8;
    ty->align = 8;
    ty->base = base;
    return ty;
}

Type *func_type(Type *return_ty) {
    Type *ty = calloc(1, sizeof(Type));
    ty->kind = TY_FUNC;
    ty->return_ty = return_ty;
    return ty;
}

Type *array_of(Type *base, int len) {
    Type *ty = calloc(1, sizeof(Type));
    ty->kind = TY_ARRAY;
    ty->size = base->size * len;
    ty->align = base->align;
    ty->base = base;
    ty->array_len = len;
    return ty;
}

void add_type(Node *node) {
    if (!node || node->ty) return;

    add_type(node->lhs);
    add_type(node->rhs);
    add_type(node->cond);
    add_type(node->then);
    add_type(node->els);
    add_type(node->init);
    add_type(node->inc);

    for (Node *n = node->body; n; n = n->next) add_type(n);
    for (Node *n = node->args; n; n = n->next) add_type(n);

    switch (node->kind) {
    case ND_ADD:
    case ND_SUB:
    case ND_MUL:
    case ND_DIV:
    case ND_MOD:
    case ND_BITAND:
    case ND_BITOR:
    case ND_BITXOR:
        // Floating-point promotion: a double anywhere drags the
        // result to double; otherwise, if a float appears, result
        // is float. Integer-only operands still fall through to the
        // usual arithmetic conversions below.
        if (is_flonum(node->lhs->ty) || is_flonum(node->rhs->ty)) {
            if (node->lhs->ty->kind == TY_DOUBLE ||
                node->rhs->ty->kind == TY_DOUBLE)
                node->ty = ty_double;
            else
                node->ty = ty_float;
            return;
        }
        // Arithmetic between two integers promotes the result to the
        // wider operand's type so `int + long` yields long. Non-integer
        // operands (e.g. ptr + int already scaled) keep the lhs type.
        if (is_integer(node->lhs->ty) && is_integer(node->rhs->ty)) {
            // Usual arithmetic conversions: widen to the bigger type,
            // and if either side is unsigned at that width (or ties),
            // the result is unsigned. This is a simplified stand-in
            // for the full C rules; it matches the common cases.
            int rank_l = node->lhs->ty->size;
            int rank_r = node->rhs->ty->size;
            int rank = rank_l > rank_r ? rank_l : rank_r;
            int u;
            if (rank_l > rank_r)      u = node->lhs->ty->is_unsigned;
            else if (rank_r > rank_l) u = node->rhs->ty->is_unsigned;
            else u = node->lhs->ty->is_unsigned || node->rhs->ty->is_unsigned;
            if (rank >= 8) node->ty = u ? ty_ulong : ty_long;
            else           node->ty = u ? ty_uint  : ty_int;
        } else {
            node->ty = node->lhs->ty;
        }
        return;
    case ND_SHL:
    case ND_SHR:
    case ND_NEG:
    case ND_BITNOT:
    case ND_ASSIGN:
        node->ty = node->lhs->ty;
        return;
    case ND_COMMA:
        node->ty = node->rhs->ty;
        return;
    case ND_NOT:
        node->ty = ty_int;
        return;
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_LOGAND:
    case ND_LOGOR:
        node->ty = ty_int;
        return;
    case ND_NUM:
        // Literal tokens carry their own type (set by the tokenizer
        // for floating-point literals); leave it alone if so.
        if (!node->ty) node->ty = ty_int;
        return;
    case ND_VAR:
        node->ty = node->var->ty;
        return;
    case ND_ADDR:
        // &arr on an array yields pointer-to-element (array decays).
        if (node->lhs->ty->kind == TY_ARRAY)
            node->ty = pointer_to(node->lhs->ty->base);
        else
            node->ty = pointer_to(node->lhs->ty);
        return;
    case ND_DEREF:
        if (!node->lhs->ty->base)
            error_tok(node->tok, "invalid pointer dereference");
        node->ty = node->lhs->ty->base;
        return;
    case ND_FUNCALL: {
        Type *callee = node->lhs->ty;
        if (callee->kind == TY_PTR) callee = callee->base;
        if (callee->kind == TY_FUNC)
            node->ty = callee->return_ty;
        else
            node->ty = ty_int;
        return;
    }
    case ND_MEMBER:
        node->ty = node->member->ty;
        return;
    case ND_VA_START:
        node->ty = ty_void;
        return;
    case ND_CAST:
        // ty was set in parse.c to the target type; nothing to do.
        return;
    case ND_LABEL_ADDR:
        node->ty = pointer_to(ty_void);
        return;
    case ND_VA_ARG:
        // ty is set during parse; nothing to do.
        return;
    case ND_COND:
        // Use the "then" branch's type (usually both branches match).
        node->ty = node->then->ty;
        return;
    case ND_STMT_EXPR: {
        // The value is the last expression-statement in the body.
        Node *last = NULL;
        for (Node *n = node->body; n; n = n->next) last = n;
        if (last && last->kind == ND_EXPR_STMT) {
            add_type(last->lhs);
            node->ty = last->lhs->ty;
        } else {
            node->ty = ty_void;
        }
        return;
    }
    default:
        return;
    }
}
