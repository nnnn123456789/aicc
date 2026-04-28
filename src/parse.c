#include "aicc.h"

// Locals accumulated while parsing the current function body.
static Obj *locals;
static char *current_func_name;   // for C99 __func__ inside a body
// Globals accumulated across the whole translation unit.
static Obj *globals;

// Current `#pragma pack(N)` value (0 = no override). Driven by the
// preprocessor; see struct_members() for how it caps member alignment.
int current_pack_align;

// Lexical scope stack mapping source-level names to Obj*. Entries push
// onto the front; a function records the scope top on entry and pops
// back to it on exit so locals stop being visible outside the body.
typedef struct VarScope VarScope;
struct VarScope {
    VarScope *next;
    char *name;
    Obj *var;
};
static VarScope *var_scope;

static void push_var_scope(char *name, Obj *var) {
    VarScope *s = calloc(1, sizeof(VarScope));
    s->name = name;
    s->var = var;
    s->next = var_scope;
    var_scope = s;
}

// Struct tags, flat (single scope for now).
typedef struct TagScope TagScope;
struct TagScope {
    TagScope *next;
    char *name;
    Type *ty;
};
static TagScope *tag_scope;

// enum constants, flat.
typedef struct EnumConst EnumConst;
struct EnumConst {
    EnumConst *next;
    char *name;
    long val;
};
static EnumConst *enum_consts;

static EnumConst *find_enum_const(Token *tok) {
    if (tok->kind != TK_IDENT) return NULL;
    for (EnumConst *c = enum_consts; c; c = c->next)
        if ((int)strlen(c->name) == tok->len && !memcmp(c->name, tok->loc, tok->len))
            return c;
    return NULL;
}

static void push_enum_const(char *name, long val) {
    EnumConst *c = calloc(1, sizeof(EnumConst));
    c->name = name;
    c->val = val;
    c->next = enum_consts;
    enum_consts = c;
}

// typedef names, flat (single scope for now).
typedef struct TypedefScope TypedefScope;
struct TypedefScope {
    TypedefScope *next;
    char *name;
    Type *ty;
};
static TypedefScope *typedef_scope;

static Type *find_typedef(Token *tok) {
    if (tok->kind != TK_IDENT) return NULL;
    for (TypedefScope *s = typedef_scope; s; s = s->next)
        if ((int)strlen(s->name) == tok->len && !memcmp(s->name, tok->loc, tok->len))
            return s->ty;
    return NULL;
}

static void push_typedef(char *name, Type *ty) {
    TypedefScope *s = calloc(1, sizeof(TypedefScope));
    s->name = name;
    s->ty = ty;
    s->next = typedef_scope;
    typedef_scope = s;
}

static Type *find_tag(Token *tok) {
    for (TagScope *s = tag_scope; s; s = s->next)
        if ((int)strlen(s->name) == tok->len && !memcmp(s->name, tok->loc, tok->len))
            return s->ty;
    return NULL;
}

static void push_tag_scope(Token *tok, Type *ty) {
    TagScope *s = calloc(1, sizeof(TagScope));
    s->name = strndup(tok->loc, tok->len);
    s->ty = ty;
    s->next = tag_scope;
    tag_scope = s;
}

static Obj *find_var(Token *tok) {
    for (VarScope *s = var_scope; s; s = s->next)
        if ((int)strlen(s->name) == tok->len &&
            !memcmp(s->name, tok->loc, tok->len))
            return s->var;
    return NULL;
}

// Classic Levenshtein edit distance via a rolling 1-D buffer.
// Bounded so runaway misspellings don't blow through memory.
static int edit_distance(const char *a, int alen,
                         const char *b, int blen) {
    if (alen > 64 || blen > 64) return 99;
    int prev[66], cur[66];
    for (int j = 0; j <= blen; j++) prev[j] = j;
    for (int i = 1; i <= alen; i++) {
        cur[0] = i;
        for (int j = 1; j <= blen; j++) {
            int sub = prev[j-1] + (a[i-1] == b[j-1] ? 0 : 1);
            int del = prev[j] + 1;
            int ins = cur[j-1] + 1;
            int m = sub < del ? sub : del;
            if (ins < m) m = ins;
            cur[j] = m;
        }
        for (int j = 0; j <= blen; j++) prev[j] = cur[j];
    }
    return prev[blen];
}

// did-you-mean helper: scan every binding currently in scope and
// return the closest name to `tok` by edit distance. Returns NULL
// when the closest candidate is still too different to be a likely
// typo (threshold is proportional to the token length — a 3-letter
// token allows 1 edit, an 8-letter token allows 2, and so on).
static const char *find_similar_name(Token *tok) {
    int tlen = tok->len;
    if (tlen < 2) return NULL;
    int best = 99;
    const char *best_name = NULL;
    for (VarScope *s = var_scope; s; s = s->next) {
        if (!s->name || !s->name[0]) continue;
        int slen = (int)strlen(s->name);
        // Skip names that differ wildly in length — the distance
        // will just be the length diff.
        if (slen > tlen + 3 || slen + 3 < tlen) continue;
        int d = edit_distance(s->name, slen, tok->loc, tlen);
        if (d < best) { best = d; best_name = s->name; }
    }
    // Threshold: 1 edit for short names, 2 for longer, 3 for 9+.
    int threshold = tlen <= 4 ? 1 : tlen <= 8 ? 2 : 3;
    if (best <= threshold) return best_name;
    return NULL;
}

static Obj *new_var(char *name, Type *ty) {
    Obj *v = calloc(1, sizeof(Obj));
    v->name = name;
    v->ty = ty;
    v->is_definition = 1;
    return v;
}

static Obj *new_lvar(char *name, Type *ty) {
    Obj *v = new_var(name, ty);
    v->is_local = 1;
    v->name_tok = ty->name;
    v->next = locals;
    locals = v;

    // -Wshadow: if a binding for this name already exists (outer
    // block, function parameter, or global), warn. Anonymous names
    // (empty string — used by compiler-synthesised scratch locals)
    // and leading-underscore names are exempt.
    if (warn_shadow && ty->name && name && name[0] && name[0] != '_') {
        int nlen = (int)strlen(name);
        for (VarScope *s = var_scope; s; s = s->next) {
            if (!s->name) continue;
            if ((int)strlen(s->name) != nlen) continue;
            if (memcmp(s->name, name, nlen) != 0) continue;
            warn_tok(ty->name,
                     "declaration of '%s' shadows a previous declaration",
                     name);
            break;
        }
    }

    push_var_scope(name, v);
    return v;
}

static Obj *new_gvar(char *name, Type *ty) {
    Obj *v = new_var(name, ty);
    v->next = globals;
    globals = v;
    push_var_scope(name, v);
    return v;
}

// Round up n to the next multiple of align.
static int align_to(int n, int align) {
    return (n + align - 1) / align * align;
}

// Compile-time evaluation for global initializers. eval2() returns an
// integer, and if the expression was of the form `&var (+ const)` or a
// string literal it also sets *label to the target symbol's name. The
// returned integer is the addend.
static long eval2(Node *node, char **label);
static long eval(Node *node) { return eval2(node, NULL); }

static long eval2(Node *node, char **label) {
    add_type(node);

    switch (node->kind) {
    case ND_ADD: {
        long lhs_addend;
        char *lhs_label = NULL;
        lhs_addend = eval2(node->lhs, label ? &lhs_label : NULL);
        long rhs = eval(node->rhs);
        if (label) *label = lhs_label;
        return lhs_addend + rhs;
    }
    case ND_SUB: return eval2(node->lhs, label) - eval(node->rhs);
    case ND_MUL: return eval(node->lhs) * eval(node->rhs);
    case ND_DIV: return eval(node->lhs) / eval(node->rhs);
    case ND_MOD: return eval(node->lhs) % eval(node->rhs);
    case ND_BITAND: return eval(node->lhs) & eval(node->rhs);
    case ND_BITOR:  return eval(node->lhs) | eval(node->rhs);
    case ND_BITXOR: return eval(node->lhs) ^ eval(node->rhs);
    case ND_SHL: return eval(node->lhs) << eval(node->rhs);
    case ND_SHR: return eval(node->lhs) >> eval(node->rhs);
    case ND_EQ:  return eval(node->lhs) == eval(node->rhs);
    case ND_NE:  return eval(node->lhs) != eval(node->rhs);
    case ND_LT:  return eval(node->lhs) <  eval(node->rhs);
    case ND_LE:  return eval(node->lhs) <= eval(node->rhs);
    case ND_LOGAND: return eval(node->lhs) && eval(node->rhs);
    case ND_LOGOR:  return eval(node->lhs) || eval(node->rhs);
    case ND_NEG: return -eval(node->lhs);
    case ND_BITNOT: return ~eval(node->lhs);
    case ND_NOT: return !eval(node->lhs);
    case ND_COMMA:
        eval(node->lhs);
        return eval2(node->rhs, label);
    case ND_NUM:
        return node->val;

    case ND_ADDR:
        if (!label)
            error_tok(node->tok, "not a compile-time constant");
        if (node->lhs->kind == ND_VAR && !node->lhs->var->is_local) {
            *label = node->lhs->var->name;
            return 0;
        }
        error_tok(node->tok, "address-of only supports static storage here");

    case ND_VAR:
        if (node->var->ty->kind == TY_ARRAY) {
            if (!label) error_tok(node->tok, "not a compile-time constant");
            if (node->var->is_local)
                error_tok(node->tok, "local array in a static initializer");
            *label = node->var->name;
            return 0;
        }
        if (node->var->ty->kind == TY_FUNC) {
            if (!label) error_tok(node->tok, "not a compile-time constant");
            *label = node->var->name;
            return 0;
        }
        error_tok(node->tok, "not a compile-time constant");

    default:
        break;
    }
    error_tok(node->tok, "not a compile-time constant");
    return 0;
}

static char *new_unique_name(void) {
    static int counter;
    char *buf = calloc(1, 20);
    snprintf(buf, 20, "L..%d", counter++);
    return buf;
}

static Obj *new_string_literal(char *s, Type *ty) {
    Obj *v = new_gvar(new_unique_name(), ty);
    v->is_static = 1;
    v->init_data = s;
    return v;
}

// Grammar:
//   program         = function-definition*
//   function-def    = declspec declarator "{" compound-stmt
//   compound-stmt   = (declaration | stmt)* "}"
//   declaration     = declspec (init-declarator ("," init-declarator)*)? ";"
//   declspec        = "int"
//   init-declarator = declarator ("=" assign)?
//   declarator      = "*"* ident type-suffix
//   type-suffix     = "(" func-params? ")" | epsilon
//   func-params     = param ("," param)*
//   param           = declspec declarator
//   stmt            = "return" expr ";"
//                   | "if" "(" expr ")" stmt ("else" stmt)?
//                   | "while" "(" expr ")" stmt
//                   | "for" "(" expr-stmt expr? ";" expr? ")" stmt
//                   | "{" compound-stmt
//                   | expr-stmt
//   expr-stmt       = expr? ";"
//   expr       = assign ("," expr)?
//   assign     = logor (assign-op assign)?
//   assign-op  = "=" | "+=" | "-=" | "*=" | "/=" | "%="
//              | "&=" | "|=" | "^=" | "<<=" | ">>="
//   logor      = logand ("||" logand)*
//   logand     = bitor  ("&&" bitor)*
//   bitor      = bitxor ("|"  bitxor)*
//   bitxor     = bitand ("^"  bitand)*
//   bitand     = equality ("&" equality)*
//   equality   = relational ("==" relational | "!=" relational)*
//   relational = shift ("<" shift | "<=" shift | ">" shift | ">=" shift)*
//   shift      = add ("<<" add | ">>" add)*
//   add        = mul ("+" mul | "-" mul)*
//   mul        = unary ("*" unary | "/" unary | "%" unary)*
//   unary      = ("+" | "-" | "&" | "*" | "!" | "~" | "++" | "--") unary
//              | "sizeof" unary
//              | postfix
//   postfix    = primary ("[" expr "]" | "++" | "--")*
//   primary    = num | ident func-args? | "(" expr ")"
//   func-args  = "(" (assign ("," assign)*)? ")"

static Node *new_node(NodeKind kind, Token *tok) {
    Node *node = calloc(1, sizeof(Node));
    node->kind = kind;
    node->tok = tok;
    return node;
}

static Node *new_binary(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
    Node *node = new_node(kind, tok);
    node->lhs = lhs;
    node->rhs = rhs;
    return node;
}

static Node *new_unary(NodeKind kind, Node *lhs, Token *tok) {
    Node *node = new_node(kind, tok);
    node->lhs = lhs;
    return node;
}

static Node *new_num(long val, Token *tok) {
    Node *node = new_node(ND_NUM, tok);
    node->val = val;
    return node;
}

static Node *new_var_node(Obj *var, Token *tok) {
    Node *node = new_node(ND_VAR, tok);
    node->var = var;
    return node;
}

// numeric + numeric, pointer + integer (scaled by element size), integer + pointer.
static Node *new_add(Node *lhs, Node *rhs, Token *tok) {
    add_type(lhs);
    add_type(rhs);

    if (is_numeric(lhs->ty) && is_numeric(rhs->ty))
        return new_binary(ND_ADD, lhs, rhs, tok);

    if (lhs->ty->base && rhs->ty->base)
        error_tok(tok, "invalid operands");

    if (!lhs->ty->base && rhs->ty->base) {
        Node *tmp = lhs;
        lhs = rhs;
        rhs = tmp;
    }

    rhs = new_binary(ND_MUL, rhs, new_num(lhs->ty->base->size, tok), tok);
    return new_binary(ND_ADD, lhs, rhs, tok);
}

// numeric - numeric, pointer - integer (scaled), pointer - pointer (byte distance / elem size).
static Node *new_sub(Node *lhs, Node *rhs, Token *tok) {
    add_type(lhs);
    add_type(rhs);

    if (is_numeric(lhs->ty) && is_numeric(rhs->ty))
        return new_binary(ND_SUB, lhs, rhs, tok);

    if (lhs->ty->base && is_integer(rhs->ty)) {
        rhs = new_binary(ND_MUL, rhs, new_num(lhs->ty->base->size, tok), tok);
        add_type(rhs);
        Node *node = new_binary(ND_SUB, lhs, rhs, tok);
        node->ty = lhs->ty;
        return node;
    }

    if (lhs->ty->base && rhs->ty->base) {
        Node *node = new_binary(ND_SUB, lhs, rhs, tok);
        node->ty = ty_int;
        return new_binary(ND_DIV, node, new_num(lhs->ty->base->size, tok), tok);
    }

    error_tok(tok, "invalid operands");
    return NULL;
}

static Node *compound_stmt(Token **rest, Token *tok);
static Node *stmt(Token **rest, Token *tok);
static Node *expr_stmt(Token **rest, Token *tok);
static Node *expr(Token **rest, Token *tok);
static Node *assign(Token **rest, Token *tok);
static Node *conditional(Token **rest, Token *tok);
static Node *logor(Token **rest, Token *tok);
static Node *logand(Token **rest, Token *tok);
static Node *bitor_(Token **rest, Token *tok);
static Node *bitxor(Token **rest, Token *tok);
static Node *bitand_(Token **rest, Token *tok);
static Node *equality(Token **rest, Token *tok);
static Node *relational(Token **rest, Token *tok);
static Node *shift(Token **rest, Token *tok);
static Node *add(Token **rest, Token *tok);
static Node *mul(Token **rest, Token *tok);
static Node *unary(Token **rest, Token *tok);
static Node *primary(Token **rest, Token *tok);

typedef struct VarAttr {
    int is_typedef;
    int is_static;
    int is_extern;
    int align;       // requested alignment from `_Alignas(N)` /
                      // `__attribute__((aligned(N)))`, 0 if none
} VarAttr;

static Node *declaration(Token **rest, Token *tok);
static void gvar_init(Token **rest, Token *tok, Obj *var, Type *ty, int offset);
static int count_brace_elems(Token *tok);
static Member *find_member_opt(Type *ty, Token *tok);
static Type *declspec(Token **rest, Token *tok, VarAttr *attr);
static Type *declarator(Token **rest, Token *tok, Type *ty);
static Type *abstract_declarator(Token **rest, Token *tok, Type *ty);

// Conservative compile-time-constant predicate: returns 1 iff `n` is
// composed entirely of numeric leaves and pure arithmetic. Used by
// type_suffix to decide whether an array dimension should fold to a
// fixed size or get marked as a VLA. False negatives are fine (we'll
// just treat a foldable expression as a VLA and compute it at
// runtime), but false positives would crash eval().
static int is_const_expr(Node *n) {
    if (!n) return 1;
    switch (n->kind) {
    case ND_NUM:
        return 1;
    case ND_VAR:
    case ND_FUNCALL:
    case ND_MEMBER:
    case ND_DEREF:
    case ND_ASSIGN:
    case ND_COMMA:
    case ND_VLA_ALLOC:
        return 0;
    case ND_CAST:
        return is_const_expr(n->lhs);
    default:
        return is_const_expr(n->lhs) && is_const_expr(n->rhs);
    }
}

// Attribute syntax, both flavours:
//
//   GCC-style   __attribute__((name[,name...]))
//   C23 / C++11 [[name[,name...]]]
//
// aicc parses both permissively and then throws the contents away:
// attribute semantics (aligned, packed, noreturn, format, ...) don't
// influence our codegen, but ignoring the syntactic form outright
// would break vendor headers and modern C23 code that carry them
// routinely.
static int is_attribute_start(Token *tok) {
    if (equal(tok, "__attribute__") || equal(tok, "__attribute")) return 1;
    if (equal(tok, "[") && equal(tok->next, "[")) return 1;
    return 0;
}

// Aggregate attribute info caller cares about. Pass NULL when caller
// just wants the syntactic form consumed.
typedef struct {
    int is_packed;     // saw `packed` or `__packed__`
    int aligned;       // requested alignment from `aligned(N)`, 0 if none
} AttrInfo;

// Recognize `packed` / `__packed__` and `aligned(N)` / `__aligned__(N)`
// inside an attribute argument list and accumulate them into `out`.
// The walker doesn't validate other names — it skips over them.
static void scan_attr_args(Token *tok, Token *end, AttrInfo *out) {
    while (tok && tok != end && tok->kind != TK_EOF) {
        if (equal(tok, "packed") || equal(tok, "__packed__")) {
            if (out) out->is_packed = 1;
            tok = tok->next;
            continue;
        }
        if ((equal(tok, "aligned") || equal(tok, "__aligned__")) &&
            equal(tok->next, "(")) {
            Token *p = tok->next->next;  // first token after '('
            // best-effort: read a single integer constant
            if (p->kind == TK_NUM) {
                if (out && p->val > out->aligned) out->aligned = (int)p->val;
                p = p->next;
            }
            // walk to matching ')'
            int depth = 1;
            while (p->kind != TK_EOF && depth > 0) {
                if (equal(p, "(")) depth++;
                else if (equal(p, ")")) { depth--; if (!depth) { p = p->next; break; } }
                p = p->next;
            }
            tok = p;
            continue;
        }
        tok = tok->next;
    }
}

static Token *skip_attribute_into(Token *tok, AttrInfo *out) {
    while (is_attribute_start(tok)) {
        if (equal(tok, "[")) {
            // C23 [[...]] form. Scan until matching ]].
            Token *start = tok->next->next;
            tok = start;
            while (tok->kind != TK_EOF) {
                if (equal(tok, "]") && equal(tok->next, "]")) break;
                tok = tok->next;
            }
            scan_attr_args(start, tok, out);
            if (equal(tok, "]") && equal(tok->next, "]")) tok = tok->next->next;
            continue;
        }
        tok = skip(tok->next, "(");
        tok = skip(tok, "(");
        Token *start = tok;
        int depth = 1;
        while (depth > 0 && tok->kind != TK_EOF) {
            if (equal(tok, "(")) depth++;
            else if (equal(tok, ")")) { depth--; if (!depth) break; }
            tok = tok->next;
        }
        scan_attr_args(start, tok, out);
        tok = skip(tok, ")");
        tok = skip(tok, ")");
    }
    return tok;
}

static Token *skip_attribute(Token *tok) {
    return skip_attribute_into(tok, NULL);
}
static Type *typename(Token **rest, Token *tok);
static Type *type_suffix(Token **rest, Token *tok, Type *ty);
static int is_typename(Token *tok);

static char *get_ident(Token *tok) {
    if (tok->kind != TK_IDENT) error_tok(tok, "expected an identifier");
    return strndup(tok->loc, tok->len);
}

// The innermost switch currently being parsed, used so that `case`/
// `default` can attach themselves to it.
static Node *current_switch;

// Per-function lists so we can resolve `goto L` against `L:` after the
// whole body has been parsed. Both are reset at the top of function().
static Node *labels;
static Node *gotos;

// Set to 1 when stmt() parses a `return` anywhere in the current
// function body. Cleared at the top of each function(). Consumed by
// the -Wreturn-type check at function close.
static int saw_return;

static Node *stmt(Token **rest, Token *tok) {
    if (equal(tok, "return")) {
        Token *ret_tok = tok;
        tok = tok->next;
        Node *val = NULL;
        if (!equal(tok, ";")) val = expr(&tok, tok);
        Node *node = new_unary(ND_RETURN, val, ret_tok);
        *rest = skip(tok, ";");
        saw_return = 1;
        return node;
    }

    if (equal(tok, "if")) {
        Node *node = new_node(ND_IF, tok);
        tok = skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");
        node->then = stmt(&tok, tok);
        if (equal(tok, "else")) node->els = stmt(&tok, tok->next);
        *rest = tok;
        return node;
    }

    if (equal(tok, "while")) {
        Node *node = new_node(ND_FOR, tok);
        tok = skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");
        node->then = stmt(rest, tok);
        return node;
    }

    if (equal(tok, "do")) {
        Node *node = new_node(ND_FOR, tok);
        // Reuse ND_FOR. The shape we want is:
        //   <body>; if (cond) goto top;
        // Realise this with an outer loop whose cond is always true and
        // a trailing break when the real condition fails. Simpler: lower
        // to `for(;;)` with the body + conditional break — but we want
        // the body to run first. A direct codegen is simpler; set a flag.
        node->is_do_while = 1;
        node->then = stmt(&tok, tok->next);
        tok = skip(tok, "while");
        tok = skip(tok, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");
        *rest = skip(tok, ";");
        return node;
    }

    if (equal(tok, "for")) {
        Node *node = new_node(ND_FOR, tok);
        tok = skip(tok->next, "(");

        // C99 for-init can be either an expression-statement or a decl.
        VarScope *saved_scope = var_scope;
        if (is_typename(tok))
            node->init = declaration(&tok, tok);
        else
            node->init = expr_stmt(&tok, tok);

        if (!equal(tok, ";"))
            node->cond = expr(&tok, tok);
        tok = skip(tok, ";");

        if (!equal(tok, ")"))
            node->inc = expr(&tok, tok);
        tok = skip(tok, ")");

        node->then = stmt(rest, tok);
        var_scope = saved_scope;
        return node;
    }

    if (equal(tok, "switch")) {
        Node *node = new_node(ND_SWITCH, tok);
        tok = skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = skip(tok, ")");

        Node *sw = current_switch;
        current_switch = node;
        node->then = stmt(&tok, tok);
        current_switch = sw;

        *rest = tok;
        return node;
    }

    if (equal(tok, "case")) {
        if (!current_switch) error_tok(tok, "stray 'case'");
        Node *node = new_node(ND_CASE, tok);
        tok = tok->next;
        node->val = eval(conditional(&tok, tok));
        // GCC extension: `case LO ... HI:`
        if (equal(tok, "...")) {
            node->is_range = 1;
            node->val2 = eval(conditional(&tok, tok->next));
        }
        tok = skip(tok, ":");
        node->lhs = stmt(rest, tok);
        node->case_next = current_switch->case_next;
        current_switch->case_next = node;
        return node;
    }

    if (equal(tok, "default")) {
        if (!current_switch) error_tok(tok, "stray 'default'");
        Node *node = new_node(ND_CASE, tok);
        tok = skip(tok->next, ":");
        node->lhs = stmt(rest, tok);
        current_switch->default_case = node;
        return node;
    }

    if (equal(tok, "break")) {
        Node *node = new_node(ND_BREAK, tok);
        *rest = skip(tok->next, ";");
        return node;
    }

    if (equal(tok, "continue")) {
        Node *node = new_node(ND_CONTINUE, tok);
        *rest = skip(tok->next, ";");
        return node;
    }

    if (equal(tok, "goto")) {
        // `goto *expr;` — computed goto (GCC labels-as-values).
        if (equal(tok->next, "*")) {
            Node *node = new_node(ND_GOTO_EXPR, tok);
            node->lhs = expr(&tok, tok->next->next);
            *rest = skip(tok, ";");
            return node;
        }
        Node *node = new_node(ND_GOTO, tok);
        if (tok->next->kind != TK_IDENT) error_tok(tok->next, "expected label");
        node->label = get_ident(tok->next);
        node->goto_next = gotos;
        gotos = node;
        *rest = skip(tok->next->next, ";");
        return node;
    }

    // ident ":" stmt  — label (all keyword-prefixed cases handled above)
    if (tok->kind == TK_IDENT && equal(tok->next, ":")) {
        Node *node = new_node(ND_LABEL, tok);
        node->label = strndup(tok->loc, tok->len);
        node->unique_label = new_unique_name();
        node->lhs = stmt(rest, tok->next->next);
        node->goto_next = labels;
        labels = node;
        return node;
    }

    if (equal(tok, "{"))
        return compound_stmt(rest, tok->next);

    // `asm(...)` / `__asm__(...)` / `__asm(...)` statement: skip the whole
    // thing including operands and clobbers, then consume the semicolon.
    if (equal(tok, "asm") || equal(tok, "__asm__") || equal(tok, "__asm")) {
        tok = tok->next;
        // volatile / __volatile__ qualifier is optional
        if (equal(tok, "volatile") || equal(tok, "__volatile__") ||
            equal(tok, "__volatile"))
            tok = tok->next;
        if (equal(tok, "(")) {
            int depth = 0;
            while (tok->kind != TK_EOF) {
                if (equal(tok, "(")) depth++;
                else if (equal(tok, ")")) { if (--depth == 0) { tok = tok->next; break; } }
                tok = tok->next;
            }
        }
        *rest = skip(tok, ";");
        return new_node(ND_BLOCK, tok);
    }

    return expr_stmt(rest, tok);
}

static int is_typename(Token *tok) {
    if (equal(tok, "char") || equal(tok, "short") || equal(tok, "int") ||
        equal(tok, "long") || equal(tok, "void") || equal(tok, "const") ||
        equal(tok, "float") || equal(tok, "double") ||
        equal(tok, "_Bool") || equal(tok, "volatile") ||
        equal(tok, "restrict") || equal(tok, "inline") ||
        equal(tok, "__signed__") || equal(tok, "__volatile__") ||
        equal(tok, "__volatile") || equal(tok, "__const__") ||
        equal(tok, "__const") || equal(tok, "__restrict__") ||
        equal(tok, "__restrict") || equal(tok, "__inline__") ||
        equal(tok, "__inline") || equal(tok, "__extension__") ||
        equal(tok, "_Noreturn") || equal(tok, "_Thread_local") ||
        equal(tok, "__thread") || equal(tok, "thread_local") ||
        equal(tok, "_Alignas") || equal(tok, "typeof") ||
        equal(tok, "__typeof__") || equal(tok, "_Atomic") ||
        equal(tok, "auto") || equal(tok, "__auto_type") ||
        equal(tok, "signed") || equal(tok, "unsigned") ||
        equal(tok, "struct") || equal(tok, "union") || equal(tok, "enum") ||
        equal(tok, "typedef") || equal(tok, "static") || equal(tok, "extern"))
        return 1;
    return find_typedef(tok) != NULL;
}

static int consume_static_assert(Token **rest, Token *tok);

static Node *compound_stmt(Token **rest, Token *tok) {
    Node *block_tok = new_node(ND_BLOCK, tok);
    Node head = {0};
    Node *cur = &head;
    while (!equal(tok, "}")) {
        if (tok->kind == TK_PRAGMA_PACK) {
            current_pack_align = (int)tok->val;
            tok = tok->next;
            continue;
        }
        if (consume_static_assert(&tok, tok)) continue;
        // C23 / GCC statement-position attributes: swallow then
        // re-dispatch on whatever follows.
        if (is_attribute_start(tok)) { tok = skip_attribute(tok); continue; }
        if (is_typename(tok))
            cur = cur->next = declaration(&tok, tok);
        else
            cur = cur->next = stmt(&tok, tok);
        add_type(cur);
    }

    block_tok->body = head.next;
    *rest = tok->next;
    return block_tok;
}

static Type *struct_union_decl(Token **rest, Token *tok, int is_union);
static Type *enum_specifier(Token **rest, Token *tok);

// Collect a stream of int/char/short/long keywords (in any order and
// repetition — "long int", "long long", "int long", etc.) and pick the
// matching integer type. Non-integer declspecs (struct, enum, typedef
// name) short-circuit before the loop.
enum {
    SPEC_CHAR  = 1 << 0,
    SPEC_SHORT = 1 << 2,
    SPEC_INT   = 1 << 4,
    SPEC_LONG  = 1 << 6,
};

static Type *declspec(Token **rest, Token *tok, VarAttr *attr) {
    // Consume any leading storage-class specifiers and type qualifiers.
    // const/volatile/restrict/inline/_Noreturn/_Thread_local are
    // accepted and discarded. _Alignas(N) is parsed and discarded too.
    for (;;) {
        if (equal(tok, "typedef") || equal(tok, "static") || equal(tok, "extern")) {
            if (!attr)
                error_tok(tok, "storage class specifier not allowed here");
            if (equal(tok, "typedef"))      attr->is_typedef = 1;
            else if (equal(tok, "static"))  attr->is_static = 1;
            else                            attr->is_extern = 1;
            if (attr->is_typedef && (attr->is_static || attr->is_extern))
                error_tok(tok, "typedef combined with another storage class");
            tok = tok->next;
            continue;
        }
        if (equal(tok, "const")       || equal(tok, "volatile")   ||
            equal(tok, "restrict")    || equal(tok, "inline")     ||
            equal(tok, "__const__")   || equal(tok, "__const")    ||
            equal(tok, "__volatile__")|| equal(tok, "__volatile")  ||
            equal(tok, "__restrict__")|| equal(tok, "__restrict")  ||
            equal(tok, "__inline__")  || equal(tok, "__inline")   ||
            equal(tok, "__extension__") ||
            equal(tok, "_Noreturn")   || equal(tok, "_Thread_local") ||
            equal(tok, "__thread")    || equal(tok, "thread_local")) {
            tok = tok->next;
            continue;
        }
        if (equal(tok, "_Atomic")) {
            // `_Atomic` with no parens is a bare qualifier: ignore.
            // `_Atomic(T)` is a type specifier: parse T and return it.
            if (equal(tok->next, "(")) {
                Token *lp = tok->next;
                Type *ty = typename(&tok, lp->next);
                *rest = skip(tok, ")");
                return ty;
            }
            tok = tok->next;
            continue;
        }
        if (equal(tok, "_Alignas")) {
            tok = skip(tok->next, "(");
            // Either a type-name (use its alignof) or a constant
            // integer expression. Capture into VarAttr if provided.
            int n = 0;
            if (is_typename(tok)) {
                Type *t = typename(&tok, tok);
                if (t) n = t->align;
            } else {
                n = (int)eval(conditional(&tok, tok));
            }
            tok = skip(tok, ")");
            if (attr && n > attr->align) attr->align = n;
            continue;
        }
        if (is_attribute_start(tok)) {
            AttrInfo ai = {0};
            tok = skip_attribute_into(tok, &ai);
            if (attr && ai.aligned > attr->align) attr->align = ai.aligned;
            continue;
        }
        break;
    }

    Type *td = find_typedef(tok);
    if (td) {
        *rest = tok->next;
        return td;
    }
    if (equal(tok, "typeof") || equal(tok, "__typeof__")) {
        Token *lp = skip(tok->next, "(");
        Type *ty;
        if (is_typename(lp)) {
            ty = typename(&tok, lp);
        } else {
            Node *e = expr(&tok, lp);
            add_type(e);
            ty = e->ty;
        }
        *rest = skip(tok, ")");
        return ty;
    }
    // C23 `auto` (type inference) and GCC `__auto_type`: return a
    // placeholder type that declaration() resolves from the initializer.
    if (equal(tok, "auto") || equal(tok, "__auto_type")) {
        *rest = tok->next;
        return ty_auto;
    }
    if (equal(tok, "void")) {
        *rest = tok->next;
        return ty_void;
    }
    if (equal(tok, "float")) {
        *rest = tok->next;
        return ty_float;
    }
    if (equal(tok, "double") ||
        (equal(tok, "long") && equal(tok->next, "double"))) {
        // aicc maps `long double` to `double` — arm64 Darwin does
        // the same in practice.
        *rest = equal(tok, "long") ? tok->next->next : tok->next;
        return ty_double;
    }
    if (equal(tok, "struct"))
        return struct_union_decl(rest, tok->next, 0);
    if (equal(tok, "union"))
        return struct_union_decl(rest, tok->next, 1);
    if (equal(tok, "enum"))
        return enum_specifier(rest, tok->next);

    int counter = 0;
    int is_unsigned = 0;
    while (equal(tok, "char") || equal(tok, "short") ||
           equal(tok, "int")  || equal(tok, "long") ||
           equal(tok, "_Bool") ||
           equal(tok, "const")    || equal(tok, "__const__") ||
           equal(tok, "__const")  || equal(tok, "volatile") ||
           equal(tok, "__volatile__") || equal(tok, "__volatile") ||
           equal(tok, "restrict") || equal(tok, "__restrict__") ||
           equal(tok, "__restrict") || equal(tok, "_Atomic") ||
           equal(tok, "signed")   || equal(tok, "__signed__") ||
           equal(tok, "unsigned")) {
        if      (equal(tok, "char"))  counter += SPEC_CHAR;
        else if (equal(tok, "short")) counter += SPEC_SHORT;
        else if (equal(tok, "int"))   counter += SPEC_INT;
        else if (equal(tok, "long"))  counter += SPEC_LONG;
        else if (equal(tok, "_Bool")) counter += SPEC_CHAR;
        else if (equal(tok, "unsigned")) is_unsigned = 1;
        // const / volatile / restrict / signed / aliases consumed but ignored.
        tok = tok->next;
    }

    Type *ty;
    switch (counter) {
    case 0:
        // Bare `signed` / `unsigned` with no explicit width = int.
        ty = is_unsigned ? ty_uint : ty_int; break;
    case SPEC_CHAR:
        ty = is_unsigned ? ty_uchar : ty_char; break;
    case SPEC_SHORT:
    case SPEC_SHORT + SPEC_INT:
        ty = is_unsigned ? ty_ushort : ty_short; break;
    case SPEC_INT:
        ty = is_unsigned ? ty_uint : ty_int; break;
    case SPEC_LONG:
    case SPEC_LONG + SPEC_INT:
    case SPEC_LONG + SPEC_LONG:
    case SPEC_LONG + SPEC_LONG + SPEC_INT:
        ty = is_unsigned ? ty_ulong : ty_long; break;
    default:
        error_tok(tok, "invalid type");
        ty = NULL;
    }
    *rest = tok;
    return ty;
}

// enum-specifier = ident? "{" (ident ("=" num)? ("," ident ("=" num)?)* ","?)? "}"
//                | ident
static Type *enum_specifier(Token **rest, Token *tok) {
    if (tok->kind == TK_IDENT) tok = tok->next;   // optional tag, ignored

    if (!equal(tok, "{")) {
        *rest = tok;
        return ty_int;
    }
    tok = tok->next;

    long val = 0;
    int first = 1;
    while (!equal(tok, "}")) {
        if (!first) tok = skip(tok, ",");
        first = 0;
        if (equal(tok, "}")) break;   // trailing comma

        if (tok->kind != TK_IDENT) error_tok(tok, "expected enumerator");
        char *name = get_ident(tok);
        tok = tok->next;
        if (equal(tok, "=")) {
            val = eval(conditional(&tok, tok->next));
        }
        push_enum_const(name, val++);
    }
    *rest = tok->next;
    return ty_int;
}

// struct-members = (declspec declarator ("," declarator)* ";")* "}"
// For unions, all members share offset 0 and the size is the max;
// for structs they pack sequentially honoring each member's alignment.
// Append `src` as a new anonymous member: the nested aggregate is not
// flattened here; layout code below uses the outer struct's offset
// plus each sub-member's own offset to resolve `a.sub_field` in
// find_member_opt (which we extend to recurse).
static Member *push_member(Member *cur, Type *mty, Token *name) {
    Member *m = calloc(1, sizeof(Member));
    m->ty = mty;
    m->name = name;
    cur->next = m;
    return m;
}

static void struct_members(Token **rest, Token *tok, Type *ty) {
    Member head = {0};
    Member *cur = &head;

    while (!equal(tok, "}")) {
        Type *basety = declspec(&tok, tok, NULL);

        // Anonymous nested struct/union: `struct { … };` with no
        // declarator inside an outer struct. Represented as an
        // un-named member whose type is the nested struct.
        if (equal(tok, ";") && basety->kind == TY_STRUCT && !basety->name) {
            cur = push_member(cur, basety, NULL);
            tok = tok->next;
            continue;
        }

        int first = 1;
        while (!equal(tok, ";")) {
            if (!first) tok = skip(tok, ",");
            first = 0;
            Type *mty = declarator(&tok, tok, basety);
            Member *m = push_member(cur, mty, mty->name);
            cur = m;
            // `T name : W;` — integer bit-field of W bits.
            if (equal(tok, ":")) {
                m->is_bitfield = 1;
                m->bit_width = eval(conditional(&tok, tok->next));
            }
        }
        tok = tok->next;  // consume ';'
    }
    *rest = tok->next;    // consume '}'

    int offset = 0;
    int bit_cursor = 0;   // bits consumed in the current packing unit
    int word_size = 0;    // sizeof() of the in-flight packing unit
    ty->align = 1;
    int packed = ty->is_packed;
    int pack = current_pack_align;  // 0 = no cap
    for (Member *m = head.next; m; m = m->next) {
        if (ty->is_union) {
            m->offset = 0;
            if (m->is_bitfield) m->bit_offset = 0;
            int s = m->ty->size;
            if (ty->size < s) ty->size = s;
            if (!packed && ty->align < m->ty->align) ty->align = m->ty->align;
            continue;
        }
        int memb_align = packed ? 1 : m->ty->align;
        if (pack && memb_align > pack) memb_align = pack;
        if (m->is_bitfield) {
            int unit = m->ty->size;
            int unit_bits = unit * 8;
            if (bit_cursor > 0 &&
                (word_size != unit || bit_cursor + m->bit_width > unit_bits)) {
                offset += word_size;
                bit_cursor = 0;
                word_size = 0;
            }
            if (m->bit_width == 0) {
                // zero-width bit-field only flushes the current unit
                if (bit_cursor > 0) {
                    offset += word_size;
                    bit_cursor = 0;
                    word_size = 0;
                }
                if (!packed && ty->align < m->ty->align) ty->align = m->ty->align;
                continue;
            }
            if (bit_cursor == 0) {
                offset = align_to(offset, memb_align);
                word_size = unit;
            }
            m->offset = offset;
            m->bit_offset = bit_cursor;
            bit_cursor += m->bit_width;
        } else {
            if (bit_cursor > 0) {
                offset += word_size;
                bit_cursor = 0;
                word_size = 0;
            }
            offset = align_to(offset, memb_align);
            m->offset = offset;
            offset += m->ty->size;
        }
        if (!packed) {
            int eff = m->ty->align;
            if (pack && eff > pack) eff = pack;
            if (ty->align < eff) ty->align = eff;
        }
    }
    if (!ty->is_union) {
        if (bit_cursor > 0) offset += word_size;
        ty->size = offset;
    }
    ty->size = align_to(ty->size, ty->align);
    ty->members = head.next;
}

// struct-or-union-decl = ident? ("{" struct-members)?
static Type *struct_union_decl(Token **rest, Token *tok, int is_union) {
    // Attributes can sit before the tag (`struct __attribute__((packed))
    // S { ... }`) and after the closing brace
    // (`struct S { ... } __attribute__((packed))`). Capture both into
    // a single AttrInfo so the layout pass can honour `packed` /
    // `aligned(N)`.
    AttrInfo attr = {0};
    tok = skip_attribute_into(tok, &attr);

    Token *tag = NULL;
    if (tok->kind == TK_IDENT) {
        tag = tok;
        tok = tok->next;
    }

    if (tag && !equal(tok, "{")) {
        Type *ty = find_tag(tag);
        if (!ty) {
            ty = calloc(1, sizeof(Type));
            ty->kind = TY_STRUCT;
            ty->is_union = is_union;
            push_tag_scope(tag, ty);
        }
        *rest = tok;
        return ty;
    }

    Type *ty = NULL;
    if (tag) ty = find_tag(tag);
    if (!ty) {
        ty = calloc(1, sizeof(Type));
        ty->kind = TY_STRUCT;
        ty->is_union = is_union;
        if (tag) push_tag_scope(tag, ty);
    }
    // Peek at the trailing attribute (after `}`) before laying out, so
    // `struct S { ... } __attribute__((packed))` packs correctly without
    // a redundant re-layout pass.
    Token *body_start = skip(tok, "{");
    Token *body_end = body_start;
    int depth = 1;
    while (body_end->kind != TK_EOF && depth) {
        if (equal(body_end, "{")) depth++;
        else if (equal(body_end, "}")) { depth--; if (!depth) break; }
        body_end = body_end->next;
    }
    AttrInfo trailing = {0};
    if (equal(body_end, "}")) skip_attribute_into(body_end->next, &trailing);
    if (attr.is_packed || trailing.is_packed) ty->is_packed = 1;
    struct_members(rest, body_start, ty);
    *rest = skip_attribute_into(*rest, NULL);
    int requested = attr.aligned > trailing.aligned ? attr.aligned : trailing.aligned;
    if (requested > ty->align) {
        ty->align = requested;
        ty->size = align_to(ty->size, ty->align);
    }
    return ty;
}

static Type *maybe_named_declarator(Token **rest, Token *tok, Type *ty);

// type-suffix = "(" func-params? ")" | "[" num "]" type-suffix | epsilon
// func-params = param ("," param)*
// param       = declspec (declarator | abstract-declarator)
static Type *type_suffix(Token **rest, Token *tok, Type *ty) {
    if (equal(tok, "(")) {
        tok = tok->next;

        // "(void)" means no parameters.
        if (equal(tok, "void") && equal(tok->next, ")")) {
            ty = func_type(ty);
            *rest = tok->next->next;
            return ty;
        }

        // K&R old-style: `int f(a, b) int a; int b; { ... }`. The
        // first token in the parameter list is a bare identifier
        // (not a type keyword and not a typedef name), and all
        // params are just names — their types come from the
        // declaration list between the `)` and the `{` and are
        // refined by function() below.
        if (tok->kind == TK_IDENT && !is_typename(tok)) {
            Type head = {0};
            Type *cur = &head;
            while (!equal(tok, ")")) {
                if (cur != &head) tok = skip(tok, ",");
                if (tok->kind != TK_IDENT)
                    error_tok(tok, "expected parameter name");
                Type *pty = copy_type(ty_int);
                pty->name = tok;
                cur = cur->next = pty;
                tok = tok->next;
            }
            ty = func_type(ty);
            ty->params = head.next;
            ty->is_kr = 1;
            *rest = skip(tok, ")");
            return ty;
        }

        Type head = {0};
        Type *cur = &head;
        int is_variadic = 0;

        // Save the current var scope so that we can bind each named
        // parameter for the duration of the parameter list only. That
        // makes `int f(int n, int a[n])` parse — the bracketed `[n]`
        // needs `n` to already be in scope, per C's "parameter names
        // are in scope from where they appear to the end of the
        // declaration" rule. We unbind everything at `)`.
        VarScope *param_saved = var_scope;

        while (!equal(tok, ")")) {
            if (cur != &head) tok = skip(tok, ",");
            if (equal(tok, "...")) {
                is_variadic = 1;
                tok = tok->next;
                break;
            }
            Type *basety = declspec(&tok, tok, NULL);
            Type *pty = maybe_named_declarator(&tok, tok, basety);
            // Array-to-pointer decay: `T arr[N]` (and VLA `T arr[n]`)
            // as a function parameter becomes `T *arr`. Drops any
            // vla_size along with it.
            if (pty->kind == TY_ARRAY) {
                Token *name = pty->name;
                pty = pointer_to(pty->base);
                pty->name = name;
            }
            cur = cur->next = copy_type(pty);

            // Bind the parameter so later bracket-sizes can name it.
            // Fresh anonymous Obj — the real lvars are built later in
            // create_param_lvars() once the function body starts.
            if (pty->name) {
                char *pname = get_ident(pty->name);
                Obj *pobj = calloc(1, sizeof(Obj));
                pobj->name = pname;
                pobj->ty = pty;
                pobj->is_local = 1;
                push_var_scope(pname, pobj);
            }
        }

        var_scope = param_saved;

        ty = func_type(ty);
        ty->params = head.next;
        ty->is_variadic = is_variadic;
        *rest = skip(tok, ")");
        return ty;
    }

    if (equal(tok, "[")) {
        if (equal(tok->next, "]")) {
            // Unsized array — size will be deduced from initializer.
            tok = tok->next->next;
            ty = type_suffix(rest, tok, ty);
            return array_of(ty, 0);
        }

        // Parse the dimension as an expression. If every leaf is a
        // compile-time constant (numeric literal, enum constant, or
        // a pure arithmetic combination thereof) we fold to an
        // ordinary fixed-size array. Otherwise we mark the type as
        // a VLA and let declaration() lower it into a pointer slot
        // plus a runtime stack alloca.
        Node *dim = conditional(&tok, tok->next);
        add_type(dim);
        tok = skip(tok, "]");
        ty = type_suffix(rest, tok, ty);
        if (is_const_expr(dim)) {
            long sz = eval(dim);
            return array_of(ty, sz);
        }
        Type *vla = array_of(ty, 0);
        vla->vla_size = dim;
        return vla;
    }

    *rest = tok;
    return ty;
}

// declarator = "*"* ("(" declarator ")" | ident) type-suffix
//
// When we see a "(", the inner declarator's base type is the one built
// from the *outer* type-suffix. We handle this by first skipping the
// inner declarator with a dummy type (to find the closing ")"), then
// reading the outer type-suffix, and finally re-parsing the inner
// declarator with the correct outer type as its base. This lets
// `int (*fp)(int)` parse as "pointer to function(int) returning int".
static Type *declarator(Token **rest, Token *tok, Type *ty) {
    tok = skip_attribute(tok);
    while (equal(tok, "*")) {
        ty = pointer_to(ty);
        tok = tok->next;
        // Pointer-type qualifiers after `*` are accepted and ignored.
        while (equal(tok, "const")    || equal(tok, "volatile")    ||
               equal(tok, "restrict") || equal(tok, "_Atomic")     ||
               equal(tok, "__const__")|| equal(tok, "__const")     ||
               equal(tok, "__volatile__") || equal(tok, "__volatile") ||
               equal(tok, "__restrict__") || equal(tok, "__restrict"))
            tok = tok->next;
    }
    tok = skip_attribute(tok);

    if (equal(tok, "(")) {
        Token *start = tok;
        Type dummy = {0};
        declarator(&tok, tok->next, &dummy);
        tok = skip(tok, ")");
        ty = type_suffix(rest, tok, ty);
        return declarator(&start, start->next, ty);
    }

    if (tok->kind != TK_IDENT)
        error_tok(tok, "expected a variable name");

    Token *name = tok;
    ty = type_suffix(rest, tok->next, ty);
    ty->name = name;
    // Trailing `__attribute__((...))` after a declarator (function
    // prototypes tag things like noreturn / format here).
    *rest = skip_attribute(*rest);
    return ty;
}

// abstract-declarator = "*"* ("(" abstract-declarator ")")? type-suffix
static Type *abstract_declarator(Token **rest, Token *tok, Type *ty) {
    while (equal(tok, "*")) {
        ty = pointer_to(ty);
        tok = tok->next;
        while (equal(tok, "const")    || equal(tok, "volatile")    ||
               equal(tok, "restrict") || equal(tok, "_Atomic")     ||
               equal(tok, "__const__")|| equal(tok, "__const")     ||
               equal(tok, "__volatile__") || equal(tok, "__volatile") ||
               equal(tok, "__restrict__") || equal(tok, "__restrict"))
            tok = tok->next;
    }

    if (equal(tok, "(")) {
        Token *start = tok;
        Type dummy = {0};
        abstract_declarator(&tok, tok->next, &dummy);
        tok = skip(tok, ")");
        ty = type_suffix(rest, tok, ty);
        return abstract_declarator(&tok, start->next, ty);
    }

    return type_suffix(rest, tok, ty);
}

// A declarator that may or may not include an identifier. Used in
// function parameter lists where names are optional.
static Type *maybe_named_declarator(Token **rest, Token *tok, Type *ty) {
    while (equal(tok, "*")) {
        ty = pointer_to(ty);
        tok = tok->next;
        while (equal(tok, "const")    || equal(tok, "volatile")    ||
               equal(tok, "restrict") || equal(tok, "_Atomic")     ||
               equal(tok, "__const__")|| equal(tok, "__const")     ||
               equal(tok, "__volatile__") || equal(tok, "__volatile") ||
               equal(tok, "__restrict__") || equal(tok, "__restrict"))
            tok = tok->next;
    }

    if (equal(tok, "(")) {
        Token *start = tok;
        Type dummy = {0};
        maybe_named_declarator(&tok, tok->next, &dummy);
        tok = skip(tok, ")");
        ty = type_suffix(rest, tok, ty);
        return maybe_named_declarator(&tok, start->next, ty);
    }

    Token *name = NULL;
    if (tok->kind == TK_IDENT) {
        name = tok;
        tok = tok->next;
    }
    ty = type_suffix(rest, tok, ty);
    if (name) ty->name = name;
    return ty;
}

// typename = declspec abstract-declarator
static Type *typename(Token **rest, Token *tok) {
    Type *ty = declspec(&tok, tok, NULL);
    return abstract_declarator(rest, tok, ty);
}

static Node *declaration(Token **rest, Token *tok) {
    VarAttr attr = {0};
    Type *basety = declspec(&tok, tok, &attr);

    Node head = {0};
    Node *cur = &head;
    int i = 0;

    while (!equal(tok, ";")) {
        if (i++ > 0) tok = skip(tok, ",");

        Type *ty = declarator(&tok, tok, basety);
        // Clone the type and bump alignment if `_Alignas(N)` /
        // `__attribute__((aligned(N)))` was on this declaration.
        if (attr.align > ty->align) {
            Type *cloned = calloc(1, sizeof(Type));
            *cloned = *ty;
            cloned->align = attr.align;
            cloned->size = align_to(cloned->size, attr.align);
            ty = cloned;
        }

        if (attr.is_typedef) {
            push_typedef(get_ident(ty->name), ty);
            continue;
        }

        if (attr.is_static) {
            // Static local: storage is a global with a unique mangled
            // name; the source-level name is bound in the current
            // scope so later uses resolve to this global.
            char *source_name = get_ident(ty->name);
            Obj *var = new_gvar(new_unique_name(), ty);
            var->is_static = 1;
            push_var_scope(source_name, var);

            // `= <constant expression>` initialiser, reusing the same
            // mechanism as top-level globals.
            if (equal(tok, "=")) {
                tok = tok->next;
                if (ty->kind == TY_ARRAY && ty->array_len == 0) {
                    int n;
                    if (tok->kind == TK_STR &&
                        ty->base->kind == tok->ty->base->kind) {
                        n = tok->ty->array_len;
                    } else {
                        n = count_brace_elems(tok);
                    }
                    ty->array_len = n;
                    ty->size = ty->base->size * n;
                }
                var->init_data = calloc(1, ty->size ? ty->size : 1);
                gvar_init(&tok, tok, var, ty, 0);
            }
            continue;
        }

        // VLA at function scope: `T arr[n]` where n is a runtime
        // expression. We rewrite the decl into a plain `T *arr` slot
        // and emit an ND_VLA_ALLOC *statement* that at codegen time
        // computes (n * sizeof T), aligns up to 16, does `sub sp,
        // sp, size` and stores `sp` into the slot. Kept as a pure
        // statement (not wrapped in ND_EXPR_STMT) because sub-sp
        // inside an expression would clobber the surrounding
        // push/pop scratch stack. sizeof(arr) returns pointer size
        // rather than the true allocation — a practical trade for
        // not threading a new kind through the type system.
        if (ty->vla_size) {
            Token *t = ty->name;
            Type *ptr_ty = pointer_to(ty->base);
            ptr_ty->name = t;
            Obj *var = new_lvar(get_ident(t), ptr_ty);

            Node *size = new_binary(
                ND_MUL,
                ty->vla_size,
                new_num(ty->base->size, t),
                t);
            add_type(size);

            Node *alloc = new_node(ND_VLA_ALLOC, t);
            alloc->var  = var;
            alloc->cond = size;
            cur = cur->next = alloc;
            continue;
        }

        // `= { ... }` brace-enclosed local initializer for arrays
        // and structs.
        if (equal(tok, "=") && equal(tok->next, "{")) {
            if (ty->kind == TY_ARRAY) {
                tok = tok->next->next;

                // inits[k] is the init for array index k (NULL ->
                // zero-initialised). Designator forms `[N]` and
                // `[LO ... HI]` place the expression at chosen
                // indices; plain expressions advance a cursor.
                Node *inits[256] = {0};
                int max_idx = -1;
                int cursor = 0;
                if (!equal(tok, "}")) {
                    for (;;) {
                        int range_lo = -1, range_hi = -1;
                        if (equal(tok, "[")) {
                            int idx = eval(conditional(&tok, tok->next));
                            if (equal(tok, "...")) {
                                range_lo = idx;
                                range_hi = eval(conditional(&tok, tok->next));
                            }
                            tok = skip(tok, "]");
                            tok = skip(tok, "=");
                            cursor = range_lo >= 0 ? range_lo : idx;
                        }
                        Node *val = assign(&tok, tok);
                        if (range_lo >= 0) {
                            for (int k = range_lo; k <= range_hi; k++) {
                                if (k >= 256) error_tok(tok, "array too large");
                                inits[k] = val;
                                if (k > max_idx) max_idx = k;
                            }
                            cursor = range_hi + 1;
                        } else {
                            if (cursor >= 256) error_tok(tok, "array too large");
                            inits[cursor] = val;
                            if (cursor > max_idx) max_idx = cursor;
                            cursor++;
                        }
                        if (equal(tok, ",") && equal(tok->next, "}")) tok = tok->next;
                        if (!equal(tok, ",")) break;
                        tok = tok->next;
                    }
                }
                tok = skip(tok, "}");

                int count = max_idx + 1;
                if (ty->array_len == 0) {
                    ty->array_len = count;
                    ty->size = ty->base->size * count;
                }

                Obj *var = new_lvar(get_ident(ty->name), ty);
                Token *t = ty->name;
                for (int k = 0; k < ty->array_len; k++) {
                    Node *elem = new_unary(
                        ND_DEREF,
                        new_add(new_var_node(var, t), new_num(k, t), t),
                        t);
                    Node *rhs = (k < 256 && inits[k]) ? inits[k]
                                                      : new_num(0, t);
                    Node *as = new_binary(ND_ASSIGN, elem, rhs, t);
                    cur = cur->next = new_unary(ND_EXPR_STMT, as, t);
                }
                continue;
            }

            if (ty->kind == TY_STRUCT) {
                tok = tok->next->next;

                // Collect positional initializers. Designated ".field ="
                // entries are supported too.
                Node *inits[256];
                Member *targets[256];  // parallel array: which member each init targets
                int count = 0;

                Obj *var = new_lvar(get_ident(ty->name), ty);
                Token *t = ty->name;
                Member *m = ty->members;

                if (!equal(tok, "}")) {
                    for (;;) {
                        if (count >= 256) error_tok(tok, "too many initializers");
                        Member *target;
                        if (equal(tok, ".")) {
                            Token *name = tok->next;
                            target = find_member_opt(ty, name);
                            if (!target) error_tok(name, "unknown struct member");
                            tok = skip(name->next, "=");
                            m = target->next;
                        } else {
                            if (!m) error_tok(tok, "too many struct initializers");
                            target = m;
                            m = m->next;
                        }
                        inits[count] = assign(&tok, tok);
                        targets[count] = target;
                        count++;
                        if (equal(tok, ",") && equal(tok->next, "}")) tok = tok->next;
                        if (!equal(tok, ",")) break;
                        tok = tok->next;
                    }
                }
                tok = skip(tok, "}");

                // Zero-fill the whole struct first (so members without
                // initializers, including when the init list is `{0}`,
                // start at 0).
                for (Member *mm = ty->members; mm; mm = mm->next) {
                    // Build `var.mm = 0`.
                    Node *var_node = new_var_node(var, t);
                    Node *mem = new_unary(ND_MEMBER, var_node, t);
                    mem->member = mm;
                    Node *as = new_binary(ND_ASSIGN, mem, new_num(0, t), t);
                    cur = cur->next = new_unary(ND_EXPR_STMT, as, t);
                }
                // Then apply the explicit initializers (may overwrite zero).
                // If the first (and only) init is just a zero literal and
                // the list is size 1, the zero-fill above already handles
                // the idiomatic `(struct T){0}` case; skip the extra
                // assign to avoid spurious cast-through-zero issues.
                for (int k = 0; k < count; k++) {
                    if (count == 1 && inits[k]->kind == ND_NUM && inits[k]->val == 0)
                        continue;
                    Node *var_node = new_var_node(var, t);
                    Node *mem = new_unary(ND_MEMBER, var_node, t);
                    mem->member = targets[k];
                    Node *as = new_binary(ND_ASSIGN, mem, inits[k], t);
                    cur = cur->next = new_unary(ND_EXPR_STMT, as, t);
                }
                continue;
            }

            error_tok(tok, "brace initializer on unsupported type");
        }

        // `= "literal"` on a char array, `= L"…"` / `= U"…"` on an
        // int-sized array, or `= u"…"` on a short-sized array — copy
        // elements into the array element-by-element. Elements may
        // be 1, 2, or 4 bytes wide and are stored little-endian in
        // the literal buffer.
        if (equal(tok, "=") && tok->next->kind == TK_STR &&
            ty->kind == TY_ARRAY &&
            (ty->base->kind == TY_CHAR || ty->base->kind == TY_SHORT ||
             ty->base->kind == TY_INT) &&
            tok->next->ty->base->kind == ty->base->kind) {
            Token *str = tok->next;
            int n = str->ty->array_len;
            if (ty->array_len == 0) {
                ty->array_len = n;
                ty->size = n * ty->base->size;
            }
            Obj *var = new_lvar(get_ident(ty->name), ty);
            Token *t = ty->name;
            int elem = ty->base->size;
            int k = 0;
            while (k < ty->array_len) {
                Node *elem_node = new_unary(
                    ND_DEREF,
                    new_add(new_var_node(var, t), new_num(k, t), t),
                    t);
                long c = 0;
                if (k < n) {
                    if (elem == 1) {
                        c = (unsigned char)str->str[k];
                    } else if (elem == 2) {
                        c = (unsigned char)str->str[k * 2]
                          | ((unsigned char)str->str[k * 2 + 1] << 8);
                    } else {
                        c = (unsigned char)str->str[k * 4]
                          | ((unsigned char)str->str[k * 4 + 1] << 8)
                          | ((unsigned char)str->str[k * 4 + 2] << 16)
                          | ((unsigned char)str->str[k * 4 + 3] << 24);
                    }
                }
                Node *as = new_binary(ND_ASSIGN, elem_node, new_num(c, t), t);
                cur = cur->next = new_unary(ND_EXPR_STMT, as, t);
                k++;
            }
            tok = str->next;
            continue;
        }

        // C23 `auto` / GCC `__auto_type`: type deduced from initializer.
        if (ty->kind == TY_AUTO) {
            Token *name_tok = ty->name;
            if (!equal(tok, "="))
                error_tok(name_tok, "'auto' requires an initializer");
            Node *rhs = assign(&tok, tok->next);
            add_type(rhs);
            Type *resolved = copy_type(rhs->ty);
            resolved->name = name_tok;
            Obj *var = new_lvar(get_ident(name_tok), resolved);
            Node *lhs = new_var_node(var, name_tok);
            Node *node = new_binary(ND_ASSIGN, lhs, rhs, name_tok);
            cur = cur->next = new_unary(ND_EXPR_STMT, node, name_tok);
            continue;
        }

        Obj *var = new_lvar(get_ident(ty->name), ty);

        if (!equal(tok, "=")) continue;

        Node *lhs = new_var_node(var, ty->name);
        Node *rhs = assign(&tok, tok->next);
        Node *node = new_binary(ND_ASSIGN, lhs, rhs, ty->name);
        cur = cur->next = new_unary(ND_EXPR_STMT, node, ty->name);
    }

    Node *node = new_node(ND_BLOCK, tok);
    node->body = head.next;
    *rest = tok->next;
    return node;
}

static Node *expr_stmt(Token **rest, Token *tok) {
    if (equal(tok, ";")) {
        Node *node = new_node(ND_BLOCK, tok);
        *rest = tok->next;
        return node;
    }
    Node *node = new_unary(ND_EXPR_STMT, expr(&tok, tok), tok);
    *rest = skip(tok, ";");
    return node;
}

static Node *expr(Token **rest, Token *tok) {
    Node *node = assign(&tok, tok);
    if (equal(tok, ",")) {
        Token *op = tok;
        return new_binary(ND_COMMA, node, expr(rest, tok->next), op);
    }
    *rest = tok;
    return node;
}

// Convert "A op= B" into "tmp = &A, *tmp = *tmp op B" so A is evaluated
// exactly once. `binary` is the already-constructed "A op B" node.
static Node *to_assign(Node *binary) {
    add_type(binary->lhs);
    add_type(binary->rhs);
    Token *tok = binary->tok;

    Obj *var = new_lvar("", pointer_to(binary->lhs->ty));

    Node *expr1 = new_binary(
        ND_ASSIGN,
        new_var_node(var, tok),
        new_unary(ND_ADDR, binary->lhs, tok),
        tok);

    Node *expr2 = new_binary(
        ND_ASSIGN,
        new_unary(ND_DEREF, new_var_node(var, tok), tok),
        new_binary(binary->kind,
                   new_unary(ND_DEREF, new_var_node(var, tok), tok),
                   binary->rhs, tok),
        tok);

    return new_binary(ND_COMMA, expr1, expr2, tok);
}

static Node *assign(Token **rest, Token *tok) {
    Node *node = conditional(&tok, tok);
    Token *op = tok;

    if (equal(tok, "="))
        return new_binary(ND_ASSIGN, node, assign(rest, tok->next), op);

    if (equal(tok, "+="))
        return to_assign(new_add(node, assign(rest, tok->next), op));
    if (equal(tok, "-="))
        return to_assign(new_sub(node, assign(rest, tok->next), op));
    if (equal(tok, "*="))
        return to_assign(new_binary(ND_MUL, node, assign(rest, tok->next), op));
    if (equal(tok, "/="))
        return to_assign(new_binary(ND_DIV, node, assign(rest, tok->next), op));
    if (equal(tok, "%="))
        return to_assign(new_binary(ND_MOD, node, assign(rest, tok->next), op));
    if (equal(tok, "&="))
        return to_assign(new_binary(ND_BITAND, node, assign(rest, tok->next), op));
    if (equal(tok, "|="))
        return to_assign(new_binary(ND_BITOR, node, assign(rest, tok->next), op));
    if (equal(tok, "^="))
        return to_assign(new_binary(ND_BITXOR, node, assign(rest, tok->next), op));
    if (equal(tok, "<<="))
        return to_assign(new_binary(ND_SHL, node, assign(rest, tok->next), op));
    if (equal(tok, ">>="))
        return to_assign(new_binary(ND_SHR, node, assign(rest, tok->next), op));

    *rest = tok;
    return node;
}

// conditional = logor ("?" expr ":" conditional)?
static Node *conditional(Token **rest, Token *tok) {
    Node *cond = logor(&tok, tok);
    if (!equal(tok, "?")) {
        *rest = tok;
        return cond;
    }
    Token *qmark = tok;
    Node *node = new_node(ND_COND, qmark);
    node->cond = cond;
    node->then = expr(&tok, tok->next);
    tok = skip(tok, ":");
    node->els = conditional(rest, tok);
    return node;
}

static Node *logor(Token **rest, Token *tok) {
    Node *node = logand(&tok, tok);
    while (equal(tok, "||")) {
        Token *op = tok;
        node = new_binary(ND_LOGOR, node, logand(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

static Node *logand(Token **rest, Token *tok) {
    Node *node = bitor_(&tok, tok);
    while (equal(tok, "&&")) {
        Token *op = tok;
        node = new_binary(ND_LOGAND, node, bitor_(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

static Node *bitor_(Token **rest, Token *tok) {
    Node *node = bitxor(&tok, tok);
    while (equal(tok, "|")) {
        Token *op = tok;
        node = new_binary(ND_BITOR, node, bitxor(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

static Node *bitxor(Token **rest, Token *tok) {
    Node *node = bitand_(&tok, tok);
    while (equal(tok, "^")) {
        Token *op = tok;
        node = new_binary(ND_BITXOR, node, bitand_(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

static Node *bitand_(Token **rest, Token *tok) {
    Node *node = equality(&tok, tok);
    while (equal(tok, "&")) {
        Token *op = tok;
        node = new_binary(ND_BITAND, node, equality(&tok, tok->next), op);
    }
    *rest = tok;
    return node;
}

static Node *equality(Token **rest, Token *tok) {
    Node *node = relational(&tok, tok);
    for (;;) {
        Token *op = tok;
        if (equal(tok, "==")) {
            node = new_binary(ND_EQ, node, relational(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "!=")) {
            node = new_binary(ND_NE, node, relational(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *relational(Token **rest, Token *tok) {
    Node *node = shift(&tok, tok);
    for (;;) {
        Token *op = tok;
        if (equal(tok, "<")) {
            node = new_binary(ND_LT, node, shift(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "<=")) {
            node = new_binary(ND_LE, node, shift(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, ">")) {
            node = new_binary(ND_LT, shift(&tok, tok->next), node, op);
            continue;
        }
        if (equal(tok, ">=")) {
            node = new_binary(ND_LE, shift(&tok, tok->next), node, op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *shift(Token **rest, Token *tok) {
    Node *node = add(&tok, tok);
    for (;;) {
        Token *op = tok;
        if (equal(tok, "<<")) {
            node = new_binary(ND_SHL, node, add(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, ">>")) {
            node = new_binary(ND_SHR, node, add(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *add(Token **rest, Token *tok) {
    Node *node = mul(&tok, tok);
    for (;;) {
        Token *op = tok;
        if (equal(tok, "+")) {
            node = new_add(node, mul(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "-")) {
            node = new_sub(node, mul(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *mul(Token **rest, Token *tok) {
    Node *node = unary(&tok, tok);
    for (;;) {
        Token *op = tok;
        if (equal(tok, "*")) {
            node = new_binary(ND_MUL, node, unary(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "/")) {
            node = new_binary(ND_DIV, node, unary(&tok, tok->next), op);
            continue;
        }
        if (equal(tok, "%")) {
            node = new_binary(ND_MOD, node, unary(&tok, tok->next), op);
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *postfix(Token **rest, Token *tok);
static Node *funcall(Node *fn, Token **rest, Token *tok);

// Parse a compound literal: tok is at '{' and ty is the target type.
// Produces: ( v.m1=e1, v[0]=e0, ..., v )   — a comma chain that ends
// in the anonymous local, so evaluating the expression leaves the
// fresh value (its address) in x0.
static Node *compound_literal(Token **rest, Token *tok, Type *ty) {
    Token *start = tok;
    Obj *var = new_lvar("", ty);

    if (ty->kind == TY_ARRAY) {
        tok = skip(tok, "{");
        Node *exprs[256];
        int count = 0;
        if (!equal(tok, "}")) {
            for (;;) {
                if (count >= 256) error_tok(tok, "too many initializers");
                exprs[count++] = assign(&tok, tok);
                if (equal(tok, ",") && equal(tok->next, "}")) tok = tok->next;
                if (!equal(tok, ",")) break;
                tok = tok->next;
            }
        }
        *rest = skip(tok, "}");

        if (ty->array_len == 0) {
            ty->array_len = count;
            ty->size = ty->base->size * count;
        }

        // Build right-associative comma chain ending in `var`.
        Node *chain = new_var_node(var, start);
        for (int i = ty->array_len - 1; i >= 0; i--) {
            Node *elem = new_unary(
                ND_DEREF,
                new_add(new_var_node(var, start), new_num(i, start), start),
                start);
            Node *rhs = i < count ? exprs[i] : new_num(0, start);
            Node *as = new_binary(ND_ASSIGN, elem, rhs, start);
            chain = new_binary(ND_COMMA, as, chain, start);
        }
        return chain;
    }

    if (ty->kind == TY_STRUCT) {
        tok = skip(tok, "{");

        Member *targets[256];
        Node *inits[256];
        int count = 0;
        Member *m = ty->members;
        if (!equal(tok, "}")) {
            for (;;) {
                if (count >= 256) error_tok(tok, "too many initializers");
                Member *target;
                if (equal(tok, ".")) {
                    Token *name = tok->next;
                    target = find_member_opt(ty, name);
                    if (!target) error_tok(name, "unknown struct member");
                    tok = skip(name->next, "=");
                    m = target->next;
                } else {
                    if (!m) error_tok(tok, "too many struct initializers");
                    target = m;
                    m = m->next;
                }
                inits[count] = assign(&tok, tok);
                targets[count] = target;
                count++;
                if (equal(tok, ",") && equal(tok->next, "}")) tok = tok->next;
                if (!equal(tok, ",")) break;
                tok = tok->next;
            }
        }
        *rest = skip(tok, "}");

        // Zero-fill every member, then apply each init.
        Node *chain = new_var_node(var, start);

        for (int k = count - 1; k >= 0; k--) {
            Node *var_node = new_var_node(var, start);
            Node *mem = new_unary(ND_MEMBER, var_node, start);
            mem->member = targets[k];
            Node *as = new_binary(ND_ASSIGN, mem, inits[k], start);
            chain = new_binary(ND_COMMA, as, chain, start);
        }
        for (Member *mm = ty->members; mm; mm = mm->next) {
            Node *var_node = new_var_node(var, start);
            Node *mem = new_unary(ND_MEMBER, var_node, start);
            mem->member = mm;
            Node *as = new_binary(ND_ASSIGN, mem, new_num(0, start), start);
            chain = new_binary(ND_COMMA, as, chain, start);
        }
        return chain;
    }

    error_tok(tok, "compound literal on unsupported type");
    return NULL;
}

static Node *unary(Token **rest, Token *tok) {
    // C-style cast or compound literal: `(type-name) ...`. We recognise
    // this when `(` is immediately followed by a type keyword or a
    // typedef name. If the `)` is followed by `{`, it's a compound
    // literal; otherwise a normal cast.
    if (equal(tok, "(") && is_typename(tok->next)) {
        Type *ty = typename(&tok, tok->next);
        tok = skip(tok, ")");
        if (equal(tok, "{"))
            return compound_literal(rest, tok, ty);
        Token *start = tok;
        Node *inner = unary(rest, tok);
        add_type(inner);
        // Integer / pointer casts are free — our load/store paths
        // are width-aware through ty->size, and the unsigned flag
        // falls out of the target type. Float / int conversions
        // need real instructions (scvtf / fcvtzs / fcvt), so wrap
        // those in an ND_CAST node that gen_expr turns into the
        // right convert_type() call.
        if (is_flonum(ty) || is_flonum(inner->ty)) {
            Node *cast = new_unary(ND_CAST, inner, start);
            cast->ty = ty;
            return cast;
        }
        inner->ty = ty;
        return inner;
    }
    if (equal(tok, "+")) return unary(rest, tok->next);
    if (equal(tok, "-")) return new_unary(ND_NEG, unary(rest, tok->next), tok);
    // `&&label` — GCC labels-as-values. Produces a `void *` that
    // equals the address of the named label. The label is resolved
    // by resolve_goto_labels, which links this node to the matching
    // ND_LABEL's unique_label.
    if (equal(tok, "&&") && tok->next->kind == TK_IDENT) {
        Node *node = new_node(ND_LABEL_ADDR, tok);
        node->label = get_ident(tok->next);
        node->goto_next = gotos;
        gotos = node;
        *rest = tok->next->next;
        return node;
    }
    if (equal(tok, "&")) return new_unary(ND_ADDR, unary(rest, tok->next), tok);
    if (equal(tok, "*")) return new_unary(ND_DEREF, unary(rest, tok->next), tok);
    if (equal(tok, "!")) return new_unary(ND_NOT, unary(rest, tok->next), tok);
    if (equal(tok, "~")) return new_unary(ND_BITNOT, unary(rest, tok->next), tok);
    if (equal(tok, "++")) {
        Token *op = tok;
        return to_assign(new_add(unary(rest, tok->next), new_num(1, op), op));
    }
    if (equal(tok, "--")) {
        Token *op = tok;
        return to_assign(new_sub(unary(rest, tok->next), new_num(1, op), op));
    }
    if (equal(tok, "sizeof") && equal(tok->next, "(") && is_typename(tok->next->next)) {
        Token *start = tok;
        Type *ty = typename(&tok, tok->next->next);
        *rest = skip(tok, ")");
        return new_num(ty->size, start);
    }
    if (equal(tok, "sizeof")) {
        Node *node = unary(rest, tok->next);
        add_type(node);
        return new_num(node->ty->size, tok);
    }
    // _Alignof(type) / _Alignof(expr) — C11.  alignof and __alignof__
    // are GCC/clang aliases accepted for compatibility.
    if ((equal(tok, "_Alignof") || equal(tok, "alignof") || equal(tok, "__alignof__")) &&
        equal(tok->next, "(") && is_typename(tok->next->next)) {
        Token *start = tok;
        Type *ty = typename(&tok, tok->next->next);
        *rest = skip(tok, ")");
        return new_num(ty->align, start);
    }
    if (equal(tok, "_Alignof") || equal(tok, "alignof") || equal(tok, "__alignof__")) {
        Node *node = unary(rest, tok->next);
        add_type(node);
        return new_num(node->ty->align, tok);
    }
    return postfix(rest, tok);
}

static Member *find_member(Type *ty, Token *tok) {
    Member *m = find_member_opt(ty, tok);
    if (!m) error_tok(tok, "no such member");
    return m;
}

static Node *struct_ref(Node *lhs, Token *ident) {
    add_type(lhs);
    if (lhs->ty->kind != TY_STRUCT)
        error_tok(ident, "not a struct");
    Node *node = new_unary(ND_MEMBER, lhs, ident);
    node->member = find_member(lhs->ty, ident);
    return node;
}

// postfix = primary ("[" expr "]" | "(" args ")"
//                   | "." ident | "->" ident | "++" | "--")*
// a[i] desugars to *(a+i); a->b to (*a).b.
static Node *postfix(Token **rest, Token *tok) {
    Node *node = primary(&tok, tok);
    for (;;) {
        if (equal(tok, "(")) {
            node = funcall(node, &tok, tok);
            continue;
        }
        if (equal(tok, "[")) {
            Token *start = tok;
            Node *idx = expr(&tok, tok->next);
            tok = skip(tok, "]");
            node = new_unary(ND_DEREF, new_add(node, idx, start), start);
            continue;
        }
        if (equal(tok, ".")) {
            node = struct_ref(node, tok->next);
            tok = tok->next->next;
            continue;
        }
        if (equal(tok, "->")) {
            node = new_unary(ND_DEREF, node, tok);
            node = struct_ref(node, tok->next);
            tok = tok->next->next;
            continue;
        }
        if (equal(tok, "++")) {
            Token *op = tok;
            node = new_add(
                to_assign(new_add(node, new_num(1, op), op)),
                new_num(-1, op), op);
            tok = tok->next;
            continue;
        }
        if (equal(tok, "--")) {
            Token *op = tok;
            node = new_sub(
                to_assign(new_sub(node, new_num(1, op), op)),
                new_num(-1, op), op);
            tok = tok->next;
            continue;
        }
        break;
    }
    *rest = tok;
    return node;
}

// Call `fn` with a comma-separated argument list. tok points at "(".
// -Wformat helper: walk a printf format string and count conversion
// specifiers, skipping `%%`. Width/precision/flags/length-modifiers
// between `%` and the conversion letter are tolerated.
static int count_format_specifiers(const char *s) {
    int n = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] != '%') continue;
        if (s[i+1] == '%') { i++; continue; }
        // Skip flags, width, precision, length modifiers until we
        // hit a terminating conversion letter. For an ill-formed
        // spec ending at NUL we still stop counting at that point.
        int j = i + 1;
        while (s[j] && !strchr("diouxXeEfgGaApncsS%", s[j])) j++;
        if (s[j]) n++;
        i = j;
    }
    return n;
}

// Per-function `format argument index` table used by -Wformat.
// Returns -1 if the callee isn't a recognised printf-family function.
static int format_arg_index(const char *name) {
    if (!name) return -1;
    if (!strcmp(name, "printf"))   return 0;
    if (!strcmp(name, "fprintf"))  return 1;
    if (!strcmp(name, "dprintf"))  return 1;
    if (!strcmp(name, "sprintf"))  return 1;
    if (!strcmp(name, "snprintf")) return 2;
    return -1;
}

static Node *funcall(Node *fn, Token **rest, Token *tok) {
    Token *start = tok;
    tok = tok->next;  // skip '('

    Node head = {0};
    Node *cur = &head;
    int nargs = 0;
    while (!equal(tok, ")")) {
        if (cur != &head) tok = skip(tok, ",");
        cur = cur->next = assign(&tok, tok);
        nargs++;
    }

    *rest = skip(tok, ")");

    Node *node = new_node(ND_FUNCALL, start);
    node->lhs = fn;
    node->args = head.next;

    // -Wformat: if this is a printf-family call with a literal format
    // string, count `%…` specifiers and check they match the number
    // of variadic arguments supplied.
    if (warn_format && fn->kind == ND_VAR && fn->var) {
        int fidx = format_arg_index(fn->var->name);
        if (fidx >= 0 && fidx < nargs) {
            Node *fmt_node = head.next;
            for (int i = 0; i < fidx; i++) fmt_node = fmt_node->next;
            if (fmt_node && fmt_node->kind == ND_VAR &&
                fmt_node->var && fmt_node->var->init_data &&
                fmt_node->var->ty && fmt_node->var->ty->kind == TY_ARRAY &&
                fmt_node->var->ty->base &&
                fmt_node->var->ty->base->kind == TY_CHAR) {
                int want = count_format_specifiers(fmt_node->var->init_data);
                int have = nargs - (fidx + 1);
                if (want != have) {
                    warn_tok(start,
                             "format string expects %d argument%s but %d %s supplied",
                             want, (want == 1) ? "" : "s",
                             have, (have == 1) ? "was" : "were");
                }
            }
        }
    }

    return node;
}

// C11 `_Generic(ctrl, T1: e1, T2: e2, default: eN)`. Pick the arm whose
// type matches the controlling expression's type; fall back to
// `default:` if present. The other arms are parsed but discarded.
static int types_compatible(Type *a, Type *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (a->kind != b->kind) return 0;
    if (a->kind == TY_PTR || a->kind == TY_ARRAY)
        return types_compatible(a->base, b->base);
    return 1;  // integer kinds / struct / void compare by kind alone
}

static Node *generic_selection(Token **rest, Token *tok) {
    Token *start = tok;
    tok = skip(tok->next, "(");
    Node *ctrl = assign(&tok, tok);
    add_type(ctrl);
    Type *cty = ctrl->ty;

    Node *match = NULL;
    Node *deflt = NULL;
    tok = skip(tok, ",");
    while (!equal(tok, ")")) {
        if (equal(tok, "default")) {
            tok = skip(tok->next, ":");
            Node *arm = assign(&tok, tok);
            deflt = arm;
        } else {
            Type *aty = typename(&tok, tok);
            tok = skip(tok, ":");
            Node *arm = assign(&tok, tok);
            if (!match && types_compatible(cty, aty)) match = arm;
        }
        if (equal(tok, ",")) tok = tok->next;
    }
    *rest = skip(tok, ")");
    if (!match) match = deflt;
    if (!match) error_tok(start, "_Generic: no matching association");
    return match;
}

static Node *primary(Token **rest, Token *tok) {
    if (equal(tok, "_Generic") && equal(tok->next, "("))
        return generic_selection(rest, tok);
    // GCC __builtin_choose_expr(const_expr, then, else) — select at parse time.
    if (equal(tok, "__builtin_choose_expr") && equal(tok->next, "(")) {
        tok = skip(tok->next, "(");
        long cond = eval(conditional(&tok, tok));
        tok = skip(tok, ",");
        Node *then_arm = assign(&tok, tok);
        tok = skip(tok, ",");
        Node *else_arm = assign(&tok, tok);
        *rest = skip(tok, ")");
        return cond ? then_arm : else_arm;
    }
    // GCC statement expression: ( { stmt-list } )
    if (equal(tok, "(") && equal(tok->next, "{")) {
        Token *start = tok;
        Node *node = new_node(ND_STMT_EXPR, start);
        node->body = compound_stmt(&tok, tok->next->next)->body;
        *rest = skip(tok, ")");
        return node;
    }
    if (equal(tok, "(")) {
        Node *node = expr(&tok, tok->next);
        *rest = skip(tok, ")");
        return node;
    }

    if (tok->kind == TK_IDENT) {
        // Recognized variadic built-ins. They look like function calls
        // in source but have special semantics.
        if (equal(tok, "va_start") && equal(tok->next, "(")) {
            Token *start = tok;
            tok = tok->next->next;                 // past "(" past "va_start"
            Node *ap = assign(&tok, tok);
            tok = skip(tok, ",");
            // Consume and discard the "last named parameter".
            (void)assign(&tok, tok);
            *rest = skip(tok, ")");
            return new_unary(ND_VA_START, ap, start);
        }
        if (equal(tok, "va_end") && equal(tok->next, "(")) {
            Token *start = tok;
            tok = tok->next->next;
            (void)assign(&tok, tok);
            *rest = skip(tok, ")");
            return new_num(0, start);              // no-op
        }
        if (equal(tok, "va_arg") && equal(tok->next, "(")) {
            Token *start = tok;
            tok = tok->next->next;
            Node *ap = assign(&tok, tok);
            tok = skip(tok, ",");
            Type *ty = typename(&tok, tok);
            *rest = skip(tok, ")");
            Node *node = new_unary(ND_VA_ARG, ap, start);
            node->ty = ty;
            return node;
        }

        EnumConst *ec = find_enum_const(tok);
        if (ec) {
            Node *node = new_num(ec->val, tok);
            *rest = tok->next;
            return node;
        }

        // C99 `__func__` — expands to an anonymous string literal
        // holding the enclosing function's name.
        if (tok->len == 8 && !memcmp(tok->loc, "__func__", 8) &&
            current_func_name) {
            char *s = strdup(current_func_name);
            Type *cty = array_of(ty_char, strlen(s) + 1);
            Obj *v = new_string_literal(s, cty);
            *rest = tok->next;
            return new_var_node(v, tok);
        }

        Obj *var = find_var(tok);
        if (!var) {
            // For a not-yet-declared callable name, conjure an implicit
            // `int f()` so `f(1,2)` keeps working without a prototype.
            if (equal(tok->next, "(")) {
                Type *fty = func_type(ty_int);
                var = new_gvar(get_ident(tok), fty);
                var->is_function = 1;
            } else {
                // did-you-mean: walk var_scope looking for the
                // closest name by edit distance; suggest it if the
                // distance is small enough to plausibly be a typo.
                const char *suggestion = find_similar_name(tok);
                if (suggestion)
                    error_tok(tok,
                              "undefined variable '%.*s'; did you mean '%s'?",
                              tok->len, tok->loc, suggestion);
                else
                    error_tok(tok, "undefined variable '%.*s'",
                              tok->len, tok->loc);
            }
        }
        var->is_used = 1;
        Token *ident = tok;
        *rest = tok->next;
        return new_var_node(var, ident);
    }

    if (tok->kind == TK_STR) {
        Obj *var = new_string_literal(tok->str, tok->ty);
        Token *start = tok;
        *rest = tok->next;
        return new_var_node(var, start);
    }

    if (tok->kind == TK_NUM) {
        Node *node;
        if (tok->ty && is_flonum(tok->ty)) {
            node = new_node(ND_NUM, tok);
            node->fval = tok->fval;
            node->ty = tok->ty;
        } else {
            node = new_num(tok->val, tok);
        }
        *rest = tok->next;
        return node;
    }

    error_tok(tok, "expected an expression");
    return NULL;
}

static void assign_lvar_offsets(Obj *fn) {
    int offset = 0;
    for (Obj *v = fn->locals; v; v = v->next) {
        offset += v->ty->size;
        offset = align_to(offset, v->ty->align);
        v->offset = offset;
    }
    fn->stack_size = align_to(offset, 16);
}

// Create one Obj per formal parameter, in declaration order. Recursion
// first hits the list's tail, so `new_lvar` pushes the last param
// first; after we unwind, `locals` reads head-first as [p0, p1, ...].
// An anonymous param (prototype-only) still gets a slot with a
// placeholder name so offsets line up with argreg indices.
static void create_param_lvars(Type *params) {
    if (!params) return;
    create_param_lvars(params->next);
    char *name = params->name ? get_ident(params->name) : new_unique_name();
    Obj *p = new_lvar(name, params);
    p->is_param = 1;
    p->name_tok = params->name;
}

// Lookahead: after consuming the declspec, decide whether the rest of
// the declaration is a function definition or a global variable decl.
// We only care about the *identifier's* trailing `(` — any chain of
// `*` prefixes and `(` / `*` inside grouping parens in front of the
// identifier just carry us closer to it. Legitimate forms this catches:
//
//   name(                        plain function
//   *name(                       prefix-pointer (name is still the ident)
//   (*name)(                     pointer-to-function — NOT a fn def
//                                (ident's following char is `)` here)
//   (*name())[3]                 function returning pointer to array
//
// The predicate is conservative: any declarator whose identifier is
// immediately followed by `(` is treated as a function definition.
static int is_function(Token *tok) {
    while (equal(tok, "*") || equal(tok, "(")) tok = tok->next;
    if (tok->kind != TK_IDENT) return 0;
    return equal(tok->next, "(");
}

static void resolve_goto_labels(void) {
    for (Node *g = gotos; g; g = g->goto_next) {
        for (Node *l = labels; l; l = l->goto_next) {
            if (!strcmp(g->label, l->label)) {
                g->unique_label = l->unique_label;
                break;
            }
        }
        if (!g->unique_label)
            error_tok(g->tok->next, "use of undeclared label");
    }
    labels = gotos = NULL;
}

static Token *function(Token *tok, Type *basety, VarAttr *attr) {
    Type *ty = declarator(&tok, tok, basety);

    Obj *fn = new_gvar(get_ident(ty->name), ty);
    fn->is_function = 1;
    fn->is_static = attr->is_static;

    // Prototype only — no body, no storage emitted. emit_text skips these.
    if (equal(tok, ";")) {
        return tok->next;
    }

    // K&R parameter type declarations live between `)` and `{`.
    // Each declaration refines the matching param's type (names
    // missing from the declarations keep the default `int`). Copy
    // fields that matter for codegen without clobbering ->next /
    // ->name so the param chain stays intact.
    if (ty->is_kr) {
        while (!equal(tok, "{") && !equal(tok, ";")) {
            Type *dbasety = declspec(&tok, tok, NULL);
            int first = 1;
            while (!equal(tok, ";")) {
                if (!first) tok = skip(tok, ",");
                first = 0;
                Type *dty = declarator(&tok, tok, dbasety);
                char *dname = get_ident(dty->name);
                int dlen = (int)strlen(dname);
                for (Type *p = ty->params; p; p = p->next) {
                    if (!p->name || p->name->len != dlen) continue;
                    if (memcmp(p->name->loc, dname, dlen) != 0) continue;
                    p->kind        = dty->kind;
                    p->size        = dty->size;
                    p->align       = dty->align;
                    p->is_unsigned = dty->is_unsigned;
                    p->base        = dty->base;
                    p->array_len   = dty->array_len;
                    p->is_union    = dty->is_union;
                    p->members     = dty->members;
                    p->return_ty   = dty->return_ty;
                    break;
                }
            }
            tok = tok->next;   // consume ';'
        }
    }

    locals = NULL;
    labels = NULL;
    gotos  = NULL;
    saw_return = 0;

    // Snapshot the scope so locals introduced in this function drop
    // out after the body is parsed.
    VarScope *saved_scope = var_scope;

    create_param_lvars(ty->params);
    fn->params = locals;

    // Hand the current function name to primary() so `__func__`
    // inside the body expands to a fresh string literal.
    current_func_name = fn->name;

    tok = skip(tok, "{");
    fn->body = compound_stmt(&tok, tok);
    fn->locals = locals;
    assign_lvar_offsets(fn);
    resolve_goto_labels();

    // -Wunused-variable: warn about named locals that were never
    // referenced. Skip parameters (those live for the call even if
    // ignored), compiler-synthesised anonymous locals (no name_tok),
    // and names that start with '_' (the long-standing "I know this
    // is unused" convention).
    if (warn_unused_variable) {
        for (Obj *v = fn->locals; v; v = v->next) {
            if (v->is_used) continue;
            if (v->is_param) continue;
            if (!v->name_tok) continue;
            if (v->name && v->name[0] == '_') continue;
            warn_tok(v->name_tok, "unused variable '%s'", v->name);
        }
    }

    // -Wreturn-type: if this non-void function never issued a
    // `return`, warn. `main` is exempt (C standard says falling off
    // main is equivalent to `return 0;`).
    if (warn_return_type && !saw_return &&
        ty->return_ty && ty->return_ty->kind != TY_VOID &&
        (!fn->name || strcmp(fn->name, "main") != 0)) {
        warn_tok(ty->name,
                 "control reaches end of non-void function '%s'",
                 fn->name ? fn->name : "?");
    }

    current_func_name = NULL;

    var_scope = saved_scope;
    return tok;
}

// Store `val` as `size` little-endian bytes at `buf`.
static void write_int(char *buf, long val, int size) {
    for (int i = 0; i < size; i++)
        buf[i] = (val >> (8 * i)) & 0xff;
}

// Append a relocation to var->rels, keeping the list sorted by offset.
static void add_reloc(Obj *var, int offset, char *label, long addend) {
    Relocation *r = calloc(1, sizeof(Relocation));
    r->offset = offset;
    r->label = label;
    r->addend = addend;

    Relocation **cur = &var->rels;
    while (*cur && (*cur)->offset < offset) cur = &(*cur)->next;
    r->next = *cur;
    *cur = r;
}

static Member *find_member_opt(Type *ty, Token *tok) {
    for (Member *m = ty->members; m; m = m->next) {
        if (m->name) {
            if (m->name->len == tok->len &&
                !memcmp(m->name->loc, tok->loc, tok->len))
                return m;
            continue;
        }
        // Anonymous nested struct/union: recurse and combine offsets.
        Member *inner = find_member_opt(m->ty, tok);
        if (inner) {
            Member *syn = calloc(1, sizeof(Member));
            *syn = *inner;
            syn->offset = m->offset + inner->offset;
            return syn;
        }
    }
    return NULL;
}

// Fill a region of var's storage starting at `offset` with the value of
// the initializer at *tok, according to `ty`. Advances *rest.
static void gvar_init(Token **rest, Token *tok, Obj *var, Type *ty, int offset) {
    // Array-from-string initialiser — copies element bytes directly
    // out of the literal buffer. Handles narrow `char x[] = "…"`,
    // wide `wchar_t x[] = L"…"`, and the u/U prefixes once their base
    // type matches.
    if (ty->kind == TY_ARRAY && tok->kind == TK_STR &&
        ty->base->kind == tok->ty->base->kind) {
        Token *str = tok;
        int n = str->ty->array_len;
        int elem = ty->base->size;
        int copy = ty->array_len < n ? ty->array_len : n;
        memcpy(var->init_data + offset, str->str, copy * elem);
        *rest = str->next;
        return;
    }

    // Brace-enclosed array initializer.
    if (ty->kind == TY_ARRAY) {
        tok = skip(tok, "{");
        Type *elem = ty->base;
        int i = 0;
        if (!equal(tok, "}")) {
            for (;;) {
                // C99 designator: "[N] =" sets the next index. The
                // GCC range form `[LO ... HI] = expr` repeats the
                // same initialiser across a span of indices.
                int range_lo = -1, range_hi = -1;
                if (equal(tok, "[")) {
                    int idx = eval(conditional(&tok, tok->next));
                    if (equal(tok, "...")) {
                        range_lo = idx;
                        range_hi = eval(conditional(&tok, tok->next));
                    }
                    tok = skip(tok, "]");
                    tok = skip(tok, "=");
                    i = range_lo >= 0 ? range_lo : idx;
                }
                if (range_lo >= 0) {
                    // Parse the rhs once at the starting index, then
                    // replay the same initialiser across each slot.
                    Token *save = tok;
                    for (int k = range_lo; k <= range_hi; k++) {
                        if (k >= ty->array_len)
                            error_tok(tok, "too many array initializers");
                        Token *rep = save;
                        gvar_init(&rep, rep, var, elem, offset + k * elem->size);
                        tok = rep;
                    }
                    i = range_hi + 1;
                } else {
                    if (i >= ty->array_len)
                        error_tok(tok, "too many array initializers");
                    gvar_init(&tok, tok, var, elem, offset + i * elem->size);
                    i++;
                }
                if (equal(tok, ",") && equal(tok->next, "}")) tok = tok->next;
                if (!equal(tok, ",")) break;
                tok = tok->next;
            }
        }
        *rest = skip(tok, "}");
        return;
    }

    // Brace-enclosed struct initializer. Supports both positional
    //   (struct P){1, 2}
    // and designated
    //   (struct P){.y = 2, .x = 1}
    // members not covered stay zero-initialised.
    if (ty->kind == TY_STRUCT && equal(tok, "{")) {
        tok = tok->next;
        Member *m = ty->members;
        if (!equal(tok, "}")) {
            for (;;) {
                if (equal(tok, ".")) {
                    Token *name = tok->next;
                    Member *d = find_member_opt(ty, name);
                    if (!d) error_tok(name, "unknown struct member");
                    tok = skip(name->next, "=");
                    gvar_init(&tok, tok, var, d->ty, offset + d->offset);
                    m = d->next;
                } else {
                    if (!m) error_tok(tok, "too many struct initializers");
                    gvar_init(&tok, tok, var, m->ty, offset + m->offset);
                    m = m->next;
                }
                if (equal(tok, ",") && equal(tok->next, "}")) tok = tok->next;
                if (!equal(tok, ",")) break;
                tok = tok->next;
            }
        }
        *rest = skip(tok, "}");
        return;
    }

    // Scalar leaves: integer or pointer.
    Node *init = assign(rest, tok);
    if (is_integer(ty)) {
        long v = eval(init);
        write_int(var->init_data + offset, v, ty->size);
        return;
    }
    if (ty->kind == TY_PTR) {
        char *label = NULL;
        long addend = eval2(init, &label);
        if (label) {
            add_reloc(var, offset, label, addend);
        } else {
            write_int(var->init_data + offset, addend, ty->size);
        }
        return;
    }
    error_tok(tok, "unsupported initializer target type");
}

// Count top-level brace elements so we can deduce array length. Also
// honours C99 designators `[N] =`: the effective length is
// max(seen_positional_count, largest_designated_index + 1).
static int count_brace_elems(Token *tok) {
    if (!equal(tok, "{")) return 1;
    tok = tok->next;
    if (equal(tok, "}")) return 0;

    int positional = 1;
    int max_index = 0;
    int index = 0;
    int seen_any = 0;
    int depth = 1;

    while (depth > 0 && tok->kind != TK_EOF) {
        if (depth == 1 && equal(tok, "[")) {
            // [N] designator at top level.
            Token *end = tok->next;
            int bdepth = 1;
            int val = 0;
            // Only support a bare integer inside the designator for
            // size-deduction purposes; more complex const-exprs would
            // parse here normally via eval() but we can't touch token
            // pointers during a pre-scan.
            if (end->kind == TK_NUM) val = end->val;
            // Skip to matching ']'.
            while (end->kind != TK_EOF && bdepth > 0) {
                if (equal(end, "[")) bdepth++;
                else if (equal(end, "]")) { bdepth--; if (bdepth == 0) break; }
                end = end->next;
            }
            index = val;
            if (index + 1 > max_index) max_index = index + 1;
            tok = end;
            continue;
        }
        if (equal(tok, "{")) depth++;
        else if (equal(tok, "}")) {
            depth--;
            if (depth == 0) break;
        } else if (depth == 1 && equal(tok, ",") && !equal(tok->next, "}")) {
            positional++;
            index++;
            if (index + 1 > max_index) max_index = index + 1;
        } else if (depth == 1) {
            seen_any = 1;
            if (index + 1 > max_index) max_index = index + 1;
        }
        tok = tok->next;
    }

    (void)seen_any;
    return positional > max_index ? positional : max_index;
}

static Token *global_variable(Token *tok, Type *basety, VarAttr *attr) {
    int first = 1;
    while (!equal(tok, ";")) {
        if (!first) tok = skip(tok, ",");
        first = 0;

        Type *ty = declarator(&tok, tok, basety);
        if (attr->align > ty->align) {
            Type *cloned = calloc(1, sizeof(Type));
            *cloned = *ty;
            cloned->align = attr->align;
            cloned->size = align_to(cloned->size, attr->align);
            ty = cloned;
        }
        Obj *var = new_gvar(get_ident(ty->name), ty);
        var->is_static = attr->is_static;
        if (attr->is_extern) var->is_definition = 0;

        if (!equal(tok, "=")) continue;
        var->is_definition = 1;
        tok = tok->next;

        // Deduce array length if declared as `T x[] = ...`.
        if (ty->kind == TY_ARRAY && ty->array_len == 0) {
            int n;
            if (tok->kind == TK_STR &&
                ty->base->kind == tok->ty->base->kind) {
                n = tok->ty->array_len;
            } else {
                n = count_brace_elems(tok);
            }
            ty->array_len = n;
            ty->size = ty->base->size * n;
        }

        var->init_data = calloc(1, ty->size ? ty->size : 1);
        gvar_init(&tok, tok, var, ty, 0);
    }
    return tok->next;
}

// `_Static_assert ( const-expr , "message" ) ;` — evaluate at parse
// time. Fails with error_tok(message_token) on a 0 expression; the
// message string's contents land verbatim in the diagnostic prefix.
static int consume_static_assert(Token **rest, Token *tok) {
    if (!equal(tok, "_Static_assert") && !equal(tok, "static_assert")) return 0;
    Token *start = tok;
    tok = skip(tok->next, "(");
    long v = eval(conditional(&tok, tok));
    // C23: message is optional
    Token *msg = NULL;
    if (equal(tok, ",")) {
        tok = tok->next;
        if (tok->kind != TK_STR)
            error_tok(tok, "_Static_assert expects a string literal message");
        msg = tok;
        tok = tok->next;
    }
    tok = skip(tok, ")");
    tok = skip(tok, ";");
    *rest = tok;
    if (!v) {
        if (msg) error_tok(start, "static assertion failed: %s", msg->str);
        else      error_tok(start, "static assertion failed");
    }
    return 1;
}

// Skip tokens until we reach a plausible top-level sync point: the
// next `;` at brace-depth 0, or the `}` that just closed the
// outermost brace we entered, whichever comes first. Used by
// parse() to continue after an error_tok() longjmp so one syntax
// error doesn't swallow the rest of the file.
static Token *skip_to_sync(Token *tok) {
    int depth = 0;
    while (tok->kind != TK_EOF) {
        if (equal(tok, "{")) { depth++; tok = tok->next; continue; }
        if (equal(tok, "}")) {
            if (depth > 0) {
                depth--;
                tok = tok->next;
                if (depth == 0) return tok;
                continue;
            }
            // An extraneous `}` at the top level — probably the
            // closer of the enclosing function. Consume it so the
            // next loop iteration sees the following declaration.
            return tok->next;
        }
        if (equal(tok, ";") && depth == 0) return tok->next;
        tok = tok->next;
    }
    return tok;
}

Obj *parse(Token *tok) {
    globals = NULL;
    parse_in_recovery = 1;
    parse_error_count = 0;
    while (tok->kind != TK_EOF) {
        if (tok->kind == TK_PRAGMA_PACK) {
            current_pack_align = (int)tok->val;
            tok = tok->next;
            continue;
        }
        if (consume_static_assert(&tok, tok)) continue;

        // Install a recovery target. If any error_tok() in the
        // decl/function body longjmps back here, skip forward to a
        // sync point and try the next top-level construct.
        Token *decl_start = tok;
        if (setjmp(parse_err_jmp)) {
            tok = skip_to_sync(decl_start);
            continue;
        }

        VarAttr attr = {0};
        Type *basety = declspec(&tok, tok, &attr);

        if (attr.is_typedef) {
            int first = 1;
            while (!equal(tok, ";")) {
                if (!first) tok = skip(tok, ",");
                first = 0;
                Type *ty = declarator(&tok, tok, basety);
                push_typedef(get_ident(ty->name), ty);
            }
            tok = tok->next;
            continue;
        }

        // A `__attribute__((...))` sitting between the declspec and
        // the declarator shouldn't confuse is_function's lookahead.
        tok = skip_attribute(tok);
        if (is_function(tok))
            tok = function(tok, basety, &attr);
        else
            tok = global_variable(tok, basety, &attr);
    }
    parse_in_recovery = 0;
    if (parse_error_count > 0)
        exit(1);
    return globals;
}
