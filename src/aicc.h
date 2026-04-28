#ifndef AICC_H
#define AICC_H

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Type Type;
typedef struct Node Node;
typedef struct Member Member;

// --------------------------------------------------------------- tokenizer

typedef enum {
    TK_PUNCT,
    TK_IDENT,
    TK_KEYWORD,
    TK_NUM,
    TK_STR,
    TK_PRAGMA_PACK,  // synthetic: marks a `#pragma pack(N)` boundary;
                      // `val` carries the new pack value (0 = reset)
    TK_EOF,
} TokenKind;

typedef struct Token Token;
struct Token {
    TokenKind kind;
    Token *next;
    long val;
    double fval;   // TK_NUM when kind is a floating literal
    char *loc;
    int len;
    char at_bol;   // 1 if this token is the first on its line
    int line_no;   // 1-based line number in `file`
    char *file;    // source file path for error/include resolution

    // TK_STR, and TK_NUM carries the literal's declared type here
    // (ty_float / ty_double for floating literals).
    Type *ty;
    char *str;   // decoded bytes including trailing NUL
};

#include <setjmp.h>

void error(char *fmt, ...);
void error_at(char *loc, char *fmt, ...);
void error_tok(Token *tok, char *fmt, ...);
void warn_tok(Token *tok, char *fmt, ...);

// Error recovery: parse() sets parse_in_recovery=1 and installs a
// jmp_buf via setjmp at the top of its outer loop. An error inside
// that loop (fatal=1 call to report_tok) then longjmps back instead
// of exit(1), letting the parser skip to the next top-level sync
// point and continue collecting errors.
extern int parse_in_recovery;
extern jmp_buf parse_err_jmp;
extern int parse_error_count;

// Current `#pragma pack(N)` value, 0 if not in effect. Set by the
// preprocessor and consulted by struct layout in parse.c — limits
// each member's effective alignment to min(member-align, pack).
extern int current_pack_align;

// Warning flags. Configured by main.c via -W… command-line flags and
// consulted throughout parse / codegen when deciding whether to emit
// a given diagnostic.
extern int warn_unused_variable;
extern int warn_shadow;
extern int warn_return_type;
extern int warn_format;
extern int warn_error;          // -Werror: promotes warnings to errors
extern int had_warning;         // 1 if any warning was ever emitted

// -fdiagnostics-format=json: emit one newline-delimited JSON object
// per diagnostic (to stderr). Useful for editor / IDE integrations
// that want structured output instead of the colored text block.
extern int diag_json;

int equal(Token *tok, char *s);
Token *skip(Token *tok, char *s);
Token *tokenize(char *input);
Token *tokenize_file(char *path);

// Dependency-tracking API used by the -M / -MM / -MD family of
// command-line flags. Populated by preprocess() as #include resolves
// filenames.
void   dep_record(const char *path);
char **dep_get_paths(int *count);
int    dep_is_system(const char *path);
void join_adjacent_strings(Token *tok);

// ----------------------------------------------------------- preprocessor

Token *preprocess(Token *tok);
void add_sys_include_path(const char *path);
void init_predefined_macros(void);
void add_macro_from_string(const char *name, const char *body_src);
void undef_macro(const char *name);
void aicc_set_base_file(const char *path);

// ------------------------------------------------------------------ parser

typedef enum {
    ND_ADD,
    ND_SUB,
    ND_MUL,
    ND_DIV,
    ND_MOD,
    ND_BITAND,  // &
    ND_BITOR,   // |
    ND_BITXOR,  // ^
    ND_SHL,     // <<
    ND_SHR,     // >> (arithmetic)
    ND_NEG,
    ND_ADDR,    // unary &
    ND_DEREF,   // unary *
    ND_NOT,     // unary !
    ND_BITNOT,  // unary ~
    ND_EQ,
    ND_NE,
    ND_LT,
    ND_LE,
    ND_LOGAND,  // &&
    ND_LOGOR,   // ||
    ND_ASSIGN,
    ND_COMMA,
    ND_EXPR_STMT,
    ND_RETURN,
    ND_BLOCK,
    ND_STMT_EXPR,  // ({ ... }) — last expression is the block's value
    ND_IF,
    ND_FOR,        // "for" or "while"
    ND_COND,       // cond ? then : els
    ND_SWITCH,
    ND_CASE,
    ND_BREAK,
    ND_CONTINUE,
    ND_GOTO,
    ND_GOTO_EXPR,  // goto *expr  (computed goto)
    ND_LABEL,
    ND_LABEL_ADDR, // &&label     (labels-as-values)
    ND_FUNCALL,   // function call
    ND_MEMBER,    // . / -> member access
    ND_CAST,      // explicit C-style cast
    ND_VA_START,
    ND_VA_ARG,
    ND_VLA_ALLOC,  // runtime stack allocation for a VLA; cond = size expr
    ND_VAR,
    ND_NUM,
} NodeKind;

// A relocation entry for an initialized global: at byte `offset` inside
// the storage, emit the address of `label + addend` instead of raw bytes.
typedef struct Relocation Relocation;
struct Relocation {
    Relocation *next;
    int offset;
    char *label;   // without leading underscore
    long addend;
};

typedef struct Obj Obj;
struct Obj {
    Obj *next;
    char *name;
    Type *ty;
    Token *name_tok;    // declarator's identifier token; used for
                         // diagnostics (warnings, etc.). May be NULL
                         // for compiler-synthesised anon/statics.
    int is_local;     // local var vs global var
    int is_used;      // referenced somewhere in the body

    // local var
    int offset;
    int is_param;     // 1 iff this local came from a function parameter

    // global var / function
    int is_function;

    // function
    Obj *params;
    Node *body;
    Obj *locals;
    int stack_size;
    int ret_ptr_offset;  // x29-relative slot that saves x8 at entry
                         // when the callee returns a struct > 16 B

    // global var
    int is_static;        // don't export
    int is_definition;    // 0 means extern-declaration-only (no storage emit)
    char *init_data;      // raw bytes to place in the object's storage
    Relocation *rels;     // pointer-valued slots at specific offsets
};

struct Node {
    NodeKind kind;
    Node *next;  // next statement in a program / block
    Type *ty;    // assigned by add_type
    Token *tok;  // representative token for diagnostics

    Node *lhs;
    Node *rhs;

    // ND_IF / ND_FOR
    Node *cond;
    Node *then;
    Node *els;
    Node *init;
    Node *inc;

    // ND_BLOCK: body is a linked list (via `next`)
    Node *body;

    // ND_SWITCH / ND_CASE
    Node *case_next;
    Node *default_case;
    int brk_label;
    int cont_label;
    int case_label;
    int is_range;   // GCC `case LO ... HI:`
    long val2;      // upper bound when is_range

    // ND_FOR: 1 iff parsed from `do { ... } while (cond);`
    int is_do_while;

    // ND_GOTO / ND_LABEL
    char *label;
    char *unique_label;
    Node *goto_next;

    // ND_FUNCALL
    Node *args;
    int ret_buf_offset;  // x29-relative byte offset for a struct-return
                         // scratch slot; assigned by codegen's pre-pass

    // ND_MEMBER
    Member *member;

    Obj *var;    // ND_VAR
    long val;    // ND_NUM (integer)
    double fval; // ND_NUM when ty is ty_float/ty_double
};

Obj *parse(Token *tok);

// -------------------------------------------------------------------- type

typedef enum {
    TY_VOID,
    TY_CHAR,
    TY_SHORT,
    TY_INT,
    TY_LONG,
    TY_FLOAT,
    TY_DOUBLE,
    TY_PTR,
    TY_FUNC,
    TY_ARRAY,
    TY_STRUCT,
    TY_AUTO,   // placeholder for C23 `auto` / GCC `__auto_type`; resolved at init
} TypeKind;

struct Member {
    Member *next;
    Type *ty;
    Token *name;
    int offset;
    int is_bitfield;   // 1 iff declared as `T name : W;`
    int bit_offset;    // bit position inside the storage unit
    int bit_width;     // declared width in bits
};

struct Type {
    TypeKind kind;
    int size;          // sizeof(T)
    int align;         // alignof(T)
    int is_unsigned;   // TY_CHAR/SHORT/INT/LONG: declared `unsigned`
    Type *base;        // TY_PTR, TY_ARRAY
    Token *name;       // declarator's identifier token

    // TY_ARRAY
    int array_len;
    // VLA (variable-length array): when vla_size != NULL, this
    // TY_ARRAY's dimension isn't a compile-time constant; the `Node *`
    // holds the runtime size expression. parse.c rewrites such locals
    // into pointer-typed slots backed by runtime stack allocation.
    Node *vla_size;

    // TY_STRUCT
    int is_union;      // 1 iff declared with `union` (all members at offset 0)
    int is_packed;     // 1 iff `__attribute__((packed))` — no member padding
    Member *members;

    // TY_FUNC
    Type *return_ty;
    Type *params;      // linked list threaded on `next`
    int is_variadic;
    int is_kr;         // 1 iff declared K&R-style; param types come
                       // from declarations between `)` and `{`
    Type *next;
};

extern Type *ty_void;
extern Type *ty_auto;
extern Type *ty_char;
extern Type *ty_uchar;
extern Type *ty_ushort;
extern Type *ty_uint;
extern Type *ty_ulong;
extern Type *ty_float;
extern Type *ty_double;
// (ty_short / ty_int / ty_long are declared below.)
extern Type *ty_short;
extern Type *ty_int;
extern Type *ty_long;

int is_integer(Type *ty);
int is_flonum(Type *ty);
int is_numeric(Type *ty);
Type *copy_type(Type *ty);
Type *pointer_to(Type *base);
Type *func_type(Type *return_ty);
Type *array_of(Type *base, int len);
void add_type(Node *node);

// ----------------------------------------------------------------- codegen

void codegen(Obj *prog);

#endif
