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
    ND_EQ,
    ND_NE,
    ND_LT,
    ND_LE,
    ND_ASSIGN,
    ND_EXPR_STMT,
    ND_VAR,
    ND_NUM,
} NodeKind;

typedef struct Node Node;
struct Node {
    NodeKind kind;
    Node *next;  // next statement in a program
    Node *lhs;
    Node *rhs;
    char name;   // ND_VAR (single-letter identifier)
    long val;    // ND_NUM
};

Node *parse(Token *tok);

// ----------------------------------------------------------------- codegen

void codegen(Node *prog);

#endif
