#ifndef AICC_H
#define AICC_H

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --------------------------------------------------------------- tokenizer

typedef enum {
    TK_PUNCT,
    TK_IDENT,
    TK_KEYWORD,
    TK_NUM,
    TK_EOF,
} TokenKind;

typedef struct Token Token;
struct Token {
    TokenKind kind;
    Token *next;
    long val;
    char *loc;
    int len;
};

void error(char *fmt, ...);
void error_at(char *loc, char *fmt, ...);
void error_tok(Token *tok, char *fmt, ...);

int equal(Token *tok, char *s);
Token *skip(Token *tok, char *s);
Token *tokenize(char *input);

// ------------------------------------------------------------------ parser

typedef enum {
    ND_ADD,
    ND_SUB,
    ND_MUL,
    ND_DIV,
    ND_NEG,
    ND_ADDR,   // unary &
    ND_DEREF,  // unary *
    ND_EQ,
    ND_NE,
    ND_LT,
    ND_LE,
    ND_ASSIGN,
    ND_EXPR_STMT,
    ND_RETURN,
    ND_BLOCK,
    ND_IF,
    ND_FOR,     // "for" or "while"
    ND_VAR,
    ND_NUM,
} NodeKind;

typedef struct Type Type;

typedef struct Obj Obj;
struct Obj {
    Obj *next;
    char *name;
    Type *ty;
    int offset;  // from frame pointer
};

typedef struct Node Node;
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

    Obj *var;    // ND_VAR
    long val;    // ND_NUM
};

typedef struct Function Function;
struct Function {
    Node *body;
    Obj *locals;
    int stack_size;
};

Function *parse(Token *tok);

// -------------------------------------------------------------------- type

typedef enum {
    TY_INT,
    TY_PTR,
} TypeKind;

struct Type {
    TypeKind kind;
    Type *base;  // TY_PTR
};

extern Type *ty_int;

int is_integer(Type *ty);
Type *pointer_to(Type *base);
void add_type(Node *node);

// ----------------------------------------------------------------- codegen

void codegen(Function *prog);

#endif
