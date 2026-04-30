#!/bin/sh
# aicc integration tests. Each `assert <expected> <body>` wraps the body
# in "int main() { ... }" and compiles with aicc, then links against
# test/driver.c (which defines helper functions the tests call).

set -u

AICC=${AICC:-./aicc}
DRIVER=${DRIVER:-test/driver.c}
pass=0
fail=0

assert() {
    expected="$1"
    input="$2"

    wrapped="int main() { $input }"
    "$AICC" -e "$wrapped" > tmp.s || { echo "FAIL (aicc errored): $input"; fail=$((fail+1)); return; }
    cc -o tmp tmp.s "$DRIVER" || { echo "FAIL (link errored): $input"; fail=$((fail+1)); return; }
    ./tmp
    actual=$?

    if [ "$actual" = "$expected" ]; then
        echo "OK: $input => $actual"
        pass=$((pass+1))
    else
        echo "FAIL: $input => $actual, expected $expected"
        fail=$((fail+1))
    fi
}

# assert_raw — used for tests that supply their own top-level (multiple
# function definitions, etc).
assert_raw() {
    expected="$1"
    input="$2"

    "$AICC" -e "$input" > tmp.s || { echo "FAIL (aicc errored): $input"; fail=$((fail+1)); return; }
    cc -o tmp tmp.s "$DRIVER" || { echo "FAIL (link errored): $input"; fail=$((fail+1)); return; }
    ./tmp
    actual=$?

    if [ "$actual" = "$expected" ]; then
        echo "OK (raw): => $actual"
        pass=$((pass+1))
    else
        echo "FAIL (raw): $input => $actual, expected $expected"
        fail=$((fail+1))
    fi
}

# assert_file — compiles a .c file via aicc's file-input path.
assert_file() {
    expected="$1"
    path="$2"

    "$AICC" "$path" > tmp.s || { echo "FAIL (aicc errored): $path"; fail=$((fail+1)); return; }
    cc -o tmp tmp.s "$DRIVER" || { echo "FAIL (link errored): $path"; fail=$((fail+1)); return; }
    ./tmp
    actual=$?

    if [ "$actual" = "$expected" ]; then
        echo "OK (file): $path => $actual"
        pass=$((pass+1))
    else
        echo "FAIL (file): $path => $actual, expected $expected"
        fail=$((fail+1))
    fi
}

# integer literal
assert 0 '0;'
assert 42 '42;'
assert 255 '255;'

# arithmetic
assert 21 '5+20-4;'
assert 47 '5+6*7;'
assert 4  '(3+5)/2;'
assert 10 '-10+20;'
assert 12 '-3*-4;'

# comparison
assert 0 '0==1;'
assert 1 '42==42;'
assert 1 '1<=1;'
assert 1 '1>=1;'

# local variables with int declarations
assert 3 'int a; a=3; return a;'
assert 8 'int a; int b; a=3; b=5; return a+b;'
assert 7 'int a=7; return a;'
assert 30 'int x=10, y=20; return x+y;'
assert 12 'int a=3, b=a*4; return b;'
assert 5 'int x=3; int *p=&x; *p=5; return x;'

# blocks, control flow
assert 3 '{ 1; 2; return 3; }'
assert 3 'if (1) return 3; return 4;'
assert 2 'if (1==1) return 2; else return 3;'
assert 10 'int i=0; while (i<10) i=i+1; return i;'
assert 55 'int j=0; int i; for (i=1; i<=10; i=i+1) j=j+i; return j;'

# pointers
assert 3 'int x=3; int *y=&x; return *y;'
assert 5 'int x=3; int *y=&x; *y=5; return x;'
assert 3 'int x=3; int *y=&x; int **z=&y; return **z;'

# function calls into driver.c
assert 3 'return ret3();'
assert 5 'return ret5();'
assert 8 'return add(3,5);'
assert 2 'return sub(5,3);'
assert 21 'return add6(1,2,3,4,5,6);'
assert 52 'return add6(1,2,add(3,4),5,6,add(add(7,8),16));'

# user-defined functions
assert_raw 7 'int inc(int x) { return x+1; } int main() { return inc(6); }'
assert_raw 55 'int fib(int n) { if (n<=1) return n; return fib(n-1)+fib(n-2); } int main() { return fib(10); }'
assert_raw 32 'int square(int x) { return x*x; } int main() { return square(4)+square(4); }'
assert_raw 22 'int add3(int a, int b, int c) { return a+b+c; } int main() { return add3(1,add3(2,3,4),add3(5,add3(1,1,1),4)); }'

# arrays
assert 3 'int x[3]; *x=3; return *x;'
assert 4 'int x[3]; *x=3; *(x+1)=4; return *(x+1);'
assert 5 'int x[3]; *x=3; *(x+1)=4; *(x+2)=5; return *(x+2);'
assert 7 'int x[3]; *x=3; *(x+1)=4; return *x + *(x+1);'

# array subscripts
assert 3 'int x[3]; x[0]=3; return x[0];'
assert 9 'int x[3]; x[0]=3; x[1]=4; x[2]=2; return x[0]+x[1]+x[2];'
assert 5 'int x[3]; x[0]=3; x[1]=4; x[2]=5; return x[2];'

# 2-D arrays
assert 17 'int x[2][3]; x[0][0]=17; int *y=x; return y[0];'
assert 42 'int x[2][3]; int *y=x; y[0]=42; return x[0][0];'
assert 11 'int x[2][3]; x[1][2]=11; return x[1][2];'

# sizeof
assert 4 'return sizeof(1);'
assert 4 'int x; return sizeof(x);'
assert 8 'int x; int *p=&x; return sizeof(p);'
assert 12 'int x[3]; return sizeof(x);'
assert 24 'int x[2][3]; return sizeof(x);'
assert 12 'int x[2][3]; return sizeof(x[0]);'
assert 4 'int x[2][3]; return sizeof(x[0][0]);'

# pointer arithmetic with array
assert 3 'int x[3]; int *p=x; p[0]=3; return x[0];'
assert 5 'int x[3]; x[0]=3; x[1]=4; x[2]=5; int *p=x; return *(p+2);'

# global variables
assert_raw 3 'int g; int main() { g=3; return g; }'
assert_raw 7 'int g; int bump() { g=g+1; return g; } int main() { g=4; bump(); bump(); bump(); return g; }'
assert_raw 10 'int xs[3]; int main() { xs[0]=2; xs[1]=3; xs[2]=5; return xs[0]+xs[1]+xs[2]; }'
assert_raw 42 'int g1; int g2; int main() { g1=40; g2=2; return g1+g2; }'

# char type
assert 1 'char c; c=1; return c;'
assert 1 'char c; return sizeof(c);'
assert 4 'char c[4]; return sizeof(c);'
assert 65 'char c; c=65; return c;'
assert 5 'char c; int i; c=10; i=15; return i-c;'
assert 9 'char a; char b; a=4; b=5; return a+b;'
assert 3 'char buf[4]; buf[0]=1; buf[1]=2; return buf[0]+buf[1];'

# signed-char semantics (-1 wraps to 255 in exit status)
assert 255 'char c; c=-1; return c;'

# mixed local layout
assert 11 'char c; int i; c=3; i=8; return c+i;'
assert 17 'int i; char c; i=12; c=5; return i+c;'

# char-returning function
assert_raw 66 'char f(char x) { return x+1; } int main() { return f(65); }'

# global char array
assert_raw 99 'char g[4]; int main() { g[0]=33; g[1]=66; g[2]=0; return g[0]+g[1]; }'

# string literals
assert 0 '"hello"; return 0;'
assert 104 'char *s; s="hello"; return s[0];'
assert 101 'char *s; s="hello"; return s[1];'
assert 0 'char *s; s="hello"; return s[5];'
assert 6 'return sizeof("hello");'
assert 12 'return sizeof("hello world");'
assert 100 'char *s; s="dabc"; return s[0];'

# escape sequences
assert 7 'char *s; s="\a"; return s[0];'
assert 8 'char *s; s="\b"; return s[0];'
assert 9 'char *s; s="\t"; return s[0];'
assert 10 'char *s; s="\n"; return s[0];'
assert 92 'char *s; s="\\\\"; return s[0];'

# string passed to driver helper
assert 38 'return strsum("abc", 3);'
assert 1 'return streq("hello", "hello", 5);'
assert 0 'return streq("hello", "world", 5);'

# comments
assert 5 '// comment
return 5;'
assert 7 '/* a block
comment */ return 7;'
assert 3 'int x = 1; /* middle */ x = x + 2; return x;'
assert 8 '// return 99;
return 8;'

# compile a real .c file
assert_file 42 test/programs/simple.c
assert_file 55 test/programs/fib.c
assert_file 30 test/programs/globals.c
assert_file 0 test/programs/hello.c

# simple #define
assert_raw 7 '
#define SEVEN 7
int main() { return SEVEN; }
'

assert_raw 5 '
#define A 2
#define B 3
int main() { return A + B; }
'

# #ifdef branches
assert_raw 1 '
#define DEBUG
int main() {
#ifdef DEBUG
    return 1;
#else
    return 0;
#endif
}
'

assert_raw 0 '
int main() {
#ifdef NOT_DEFINED
    return 1;
#else
    return 0;
#endif
}
'

# #ifndef
assert_raw 42 '
int main() {
#ifndef MISSING
    return 42;
#else
    return 0;
#endif
}
'

# #if 0 / #if 1
assert_raw 10 '
int main() {
#if 1
    return 10;
#else
    return 20;
#endif
}
'

# #undef
assert_raw 3 '
#define X 5
#undef X
#define X 3
int main() { return X; }
'

# Macro used with include guards
assert_file 0 test/programs/hello.c
# <sys.h> include from bundled include/ dir
assert_file 0 test/programs/hello_sys.c

# const is parsed and ignored
assert 7 'const int x = 7; return x;'
assert 42 'int const y = 42; return y;'
# void as a proper type / empty param list
assert_raw 5 '
int get5(void) { return 5; }
int main() { return get5(); }
'

# static local
assert_raw 3 '
int counter(void) {
    static int n;
    n = n + 1;
    return n;
}
int main() { counter(); counter(); return counter(); }
'

# scalar global initializers
assert_raw 42 '
int g = 42;
int main() { return g; }
'

assert_raw 7 '
int a = 3;
int b = 4;
int main() { return a + b; }
'

assert_raw 100 '
const int k = 100;
int main() { return k; }
'

# long global init
assert_raw 99 '
long L = 99;
int main() { return L; }
'

# pointer global init — &x
assert_raw 42 '
int x = 42;
int *p = &x;
int main() { return *p; }
'

# pointer global init — string literal
assert_raw 104 '
char *s = "hello";
int main() { return s[0]; }
'

# integer expression in init
assert_raw 30 '
int g = 1 + 2 * 3 + 4 * 5 + 3;
int main() { return g; }
'

# global array of integers
assert_raw 6 '
int xs[3] = {1, 2, 3};
int main() { return xs[0] + xs[1] + xs[2]; }
'

# global char array from string
assert_raw 104 '
char s[] = "hello";
int main() { return s[0]; }
'

assert_raw 6 '
char s[] = "hello";
int main() { return sizeof(s); }
'

# inferred array length from brace init
assert_raw 3 '
int xs[] = {10, 20, 30};
int main() { return sizeof(xs) / sizeof(xs[0]); }
'

# global array of char pointers (string table)
assert_raw 2 '
char *names[] = {"alice", "bob", "carol"};
int main() { return names[1][0] - 96; }
'

# static file-scope initialized
assert_raw 7 '
static int priv = 7;
int main() { return priv; }
'

# global struct initializer — positional
assert_raw 12 '
struct Point { int x; int y; };
struct Point origin = {5, 7};
int main() { return origin.x + origin.y; }
'

# global struct initializer — designated
assert_raw 12 '
struct Point { int x; int y; };
struct Point origin = {.y = 7, .x = 5};
int main() { return origin.x + origin.y; }
'

# global array of structs
assert_raw 10 '
struct Point { int x; int y; };
struct Point pts[] = {{1,2}, {3,4}};
int main() { return pts[0].x + pts[0].y + pts[1].x + pts[1].y; }
'

# designated init with typedef struct (mimics aicc`s own usage)
assert_raw 4 '
typedef struct Type {
    int kind;
    int size;
    int align;
} Type;
Type ty_int = {.kind = 2, .size = 4, .align = 4};
int main() { return ty_int.size; }
'

# variadic receiver: sum of variadic ints
assert_raw 30 '
#include <stdarg.h>
int sum(int count, ...) {
    va_list ap;
    va_start(ap, count);
    int total = 0;
    int i;
    for (i = 0; i < count; i++) total += va_arg(ap, int);
    va_end(ap);
    return total;
}
int main() { return sum(3, 10, 20) + sum(2, 0, 0); }
'

# forward variadic args to printf
assert_raw 0 '
#include <stdarg.h>
#include <stdio.h>
int vprintf(char *fmt, va_list ap);
void trace(char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}
int main() { trace("hello %d %d\n", 1, 2); return 0; }
'

# char literals
assert 97 "return 'a';"
assert 10 "return '\\n';"
assert 92 "return '\\\\';"
assert 48 "return '0';"

# unary ! (logical not)
assert 1 'return !0;'
assert 0 'return !1;'
assert 0 'return !42;'
assert 1 'return !!0==0;'

# unary ~ (bitwise not). ~0 == -1, which becomes 255 as an exit byte.
assert 255 'return ~0;'
assert 254 'return ~1;'
assert 0 'return ~-1;'

# short-circuit &&, ||
assert 1 'return 1 && 2;'
assert 0 'return 0 && 2;'
assert 0 'return 1 && 0;'
assert 1 'return 1 || 0;'
assert 1 'return 0 || 1;'
assert 0 'return 0 || 0;'
assert 1 'return 1 && 1 && 1;'
assert 1 'return 0 || 0 || 7;'
assert 0 'return 1 && 2 && 0;'

# precedence: && higher than ||
assert 1 'return 0 || 1 && 1;'
assert 1 'return 1 || 0 && 0;'
assert 0 'return (1 || 0) && 0;'

# short-circuit actually skips the RHS side effect
assert 3 'int a=3; 0 && (a=9); return a;'
assert 9 'int a=3; 1 && (a=9); return a;'
assert 3 'int a=3; 1 || (a=9); return a;'
assert 9 'int a=3; 0 || (a=9); return a;'

# modulo
assert 1 'return 10 % 3;'
assert 0 'return 12 % 4;'
assert 7 'return 100 % 93;'
assert 4 'return (-10) % 3 + 5;'

# bitwise binary
assert 12 'return 12 & 14;'
assert 14 'return 12 | 10;'
assert 6  'return 12 ^ 10;'
assert 0  'return 5 & ~5;'

# shifts
assert 8 'return 1 << 3;'
assert 1 'return 8 >> 3;'
assert 32 'return 1 << 5;'
assert 255 'return (-1) >> 0;'   # exit-byte of -1 is 255
assert 4 'return 16 >> 2;'

# combined
assert 7 'return (1<<2) | (1<<1) | 1;'
assert 5 'return (15 & 7) ^ 2;'
assert 3 'return 10 % 7;'

# comma operator
assert 3 'return (1, 2, 3);'
assert 5 'int a=1; int b=2; return (a=3, b=5, b);'
assert 7 'int x; x = (1, 2, 3, 7); return x;'
assert 9 'int a=0; int b=0; a=3, b=6; return a+b;'

# compound assignment
assert 7 'int a=3; a+=4; return a;'
assert 2 'int a=5; a-=3; return a;'
assert 12 'int a=3; a*=4; return a;'
assert 4 'int a=20; a/=5; return a;'
assert 1 'int a=10; a%=3; return a;'
assert 12 'int a=15; a&=12; return a;'
assert 15 'int a=12; a|=3; return a;'
assert 6  'int a=5; a^=3; return a;'
assert 16 'int a=1; a<<=4; return a;'
assert 2  'int a=16; a>>=3; return a;'

# compound assign with pointer scaling
assert 2 'int xs[3]; xs[0]=1; xs[1]=2; xs[2]=3; int *p=xs; p+=1; return *p;'
assert 3 'int xs[3]; xs[0]=1; xs[1]=2; xs[2]=3; int *p=xs; p+=2; return *p;'
assert 1 'int xs[3]; xs[0]=1; xs[1]=2; xs[2]=3; int *p=xs+2; p-=2; return *p;'

# compound assign through indirection (lhs has side effect)
assert 42 'int v=7; int *p=&v; *p += 35; return v;'

# compound assign with array element
assert 17 'int xs[3]; xs[0]=5; xs[1]=7; xs[0]+=xs[1]; xs[0]+=5; return xs[0];'

# pre-increment / decrement
assert 4 'int a=3; return ++a;'
assert 4 'int a=3; ++a; return a;'
assert 2 'int a=3; return --a;'
assert 2 'int a=3; --a; return a;'

# post-increment / decrement: returns old value, then changes a.
assert 3 'int a=3; int b=a++; return b;'
assert 4 'int a=3; a++; return a;'
assert 3 'int a=3; int b=a--; return b;'
assert 2 'int a=3; a--; return a;'

# ++ and -- through pointers (pointer arithmetic scales)
assert 2 'int xs[3]; xs[0]=1; xs[1]=2; xs[2]=3; int *p=xs; ++p; return *p;'
assert 3 'int xs[3]; xs[0]=1; xs[1]=2; xs[2]=3; int *p=xs; p++; p++; return *p;'
assert 1 'int xs[3]; xs[0]=1; xs[1]=2; xs[2]=3; int *p=xs+2; p--; p--; return *p;'

# in a loop
assert 55 'int s=0; int i; for (i=1; i<=10; i++) s+=i; return s;'
assert 15 'int xs[5]; int i; for (i=0;i<5;++i) xs[i]=i+1; int s=0; for (i=0;i<5;i++) s+=xs[i]; return s;'

# sizeof(type-name)
assert 1 'return sizeof(char);'
assert 4 'return sizeof(int);'
assert 8 'return sizeof(int *);'
assert 8 'return sizeof(char *);'
assert 8 'return sizeof(char **);'
assert 12 'return sizeof(int[3]);'
assert 24 'return sizeof(int[2][3]);'
assert 1 'return sizeof(char) + 0;'

# struct basics
assert 1 'struct { int a; int b; } p; p.a=1; p.b=2; return p.a;'
assert 3 'struct { int a; int b; } p; p.a=1; p.b=2; return p.a + p.b;'
assert 8 'struct { int a; int b; } p; return sizeof(p);'
assert 3 'struct { char a; int b; } p; p.a=1; p.b=2; return p.a + p.b;'

# alignment inside a struct (char, then int)
assert 8  'struct { char a; int b; } p; return sizeof(p);'
assert 12 'struct { char a; int b; char c; } p; return sizeof(p);'
assert 8  'struct { char a; char b; int c; } p; return sizeof(p);'

# nested / arrays in structs
assert 16 'struct { int xs[3]; char c; } p; return sizeof(p);'
assert 2 'struct { int xs[3]; } p; p.xs[0]=1; p.xs[1]=2; return p.xs[1];'

# tagged struct, re-used
assert_raw 8 '
struct Point { int x; int y; };
int main() {
    struct Point p;
    p.x = 3;
    p.y = 5;
    return p.x + p.y;
}
'

# pointer to struct + ->
assert 11 'struct { int a; int b; } p; struct { int a; int b; } *q; q = &p; q->a = 4; q->b = 7; return p.a + p.b;'
assert_raw 11 '
typedef int myint;
int main() { myint a = 4; myint b = 7; return a + b; }
'

assert_raw 42 '
typedef int* intptr;
int main() { int x = 42; intptr p = &x; return *p; }
'

assert_raw 30 '
typedef struct Cell Cell;
struct Cell { int v; Cell *next; };
int sum(Cell *c) { int s=0; while (c) { s+=c->v; c=c->next; } return s; }
int main() {
    Cell a, b, c;
    a.v=5; b.v=10; c.v=15;
    a.next=&b; b.next=&c; c.next=0;
    return sum(&a);
}
'

assert_raw 12 '
typedef struct { int a; int b; } Pair;
Pair make(int x, int y) { Pair p; p.a=x; p.b=y; return p; }
int main() { Pair p; p.a=5; p.b=7; return p.a+p.b; }
'

# do-while
assert 5 'int i=0; do { i=i+1; } while (i<5); return i;'
assert 1 'int i=0; do { i=i+1; } while (0); return i;'
assert 55 'int s=0; int i=1; do { s+=i; i++; } while (i<=10); return s;'
assert 3 'int i=0; int c=0; do { c++; if (c>=3) break; } while (i<100); return c;'

# string literal concatenation
assert 10 'return sizeof("hello" " " "bye");'
assert 98 'char *s = "ab" "cd"; return s[1];'
assert 6 'char s[] = "abc" "de"; return sizeof(s);'
assert 100 'return "ab" "c" "d"[3];'

# backslash-newline line continuation
assert_raw 5 '
#define FIVE \
    5
int main() { return FIVE; }
'

assert_raw 15 '
int main() {
    int a = 1 + \
            2 + \
            3 + \
            4 + \
            5;
    return a;
}
'

# predefined macros
assert_raw 1 'int main() { return __APPLE__; }'
assert_raw 1 'int main() { return __aarch64__; }'
assert_raw 1 'int main() { return __AICC__; }'
assert_raw 2 'int main() {
    int line = __LINE__;
    return line;
}
'
assert_raw 4 '
int main() {
    char *f = __FILE__;
    return f[0] ? 4 : 0;
}
'

# #if with full expressions and defined()
assert_raw 5 '
#define LEVEL 5
int main() {
#if LEVEL >= 3 && LEVEL < 10
    return LEVEL;
#else
    return 99;
#endif
}
'

assert_raw 7 '
#define A 2
#define B 3
int main() {
#if A + B == 5
    return A + B + 2;
#else
    return 0;
#endif
}
'

assert_raw 42 '
int main() {
#if defined(__APPLE__) && defined(__aarch64__)
    return 42;
#else
    return 0;
#endif
}
'

# #elif chain
assert_raw 20 '
#define V 2
int main() {
#if V == 1
    return 10;
#elif V == 2
    return 20;
#elif V == 3
    return 30;
#else
    return 99;
#endif
}
'

# #pragma is ignored
assert_raw 8 '
#pragma once
int main() { return 8; }
'

# function-like macros
assert_raw 25 '
#define SQ(x) ((x) * (x))
int main() { return SQ(5); }
'

assert_raw 5 '
#define MIN(a, b) ((a) < (b) ? (a) : (b))
int main() { return MIN(7, 5); }
'

# nested invocations
assert_raw 100 '
#define SQ(x) ((x) * (x))
int main() { return SQ(SQ(10) > 10 ? 10 : 1); }
'

# rescan: object-like inside function-like body
assert_raw 4 '
#define TWO 2
#define DOUBLE(x) ((x) * TWO)
int main() { return DOUBLE(TWO); }
'

# function-like macro used without args stays as an identifier
assert_raw 7 '
#define F(x) ((x) + 1)
int F_value = 7;
int main() { return F_value; }
'

# variadic function-like macros
assert_raw 0 '
#include <stdio.h>
#define LOG(fmt, ...) printf(fmt, __VA_ARGS__)
int main() {
    LOG("x=%d y=%d\n", 10, 20);
    return 0;
}
'

assert_raw 0 '
#include <stdio.h>
#define TRACE(...) printf(__VA_ARGS__)
int main() {
    TRACE("hello from variadic macro\n");
    TRACE("a=%d b=%d c=%d\n", 1, 2, 3);
    return 0;
}
'

# # stringize
assert_raw 104 '
#define STR(x) #x
int main() { char *s = STR(hello); return s[0]; }
'

assert_raw 6 '
#define STR(x) #x
int main() { return sizeof(STR(hello)); }
'

# ## token paste
assert_raw 42 '
#define CONCAT(a, b) a ## b
int main() { int foobar = 42; return CONCAT(foo, bar); }
'

assert_raw 7 '
#define NAME(x) my_ ## x
int main() { int my_count = 7; return NAME(count); }
'

# combine: both # and ##
assert_raw 98 '
#define MAKE(x) my_ ## x
int main() {
    int my_value = 98;
    return MAKE(value);
}
'

# _Bool / bool / <stdbool.h>
assert_raw 1 '
int main() { _Bool b = 5; return b ? 1 : 0; }
'
assert 1 'return sizeof(_Bool);'
assert_raw 7 '
#include <stdbool.h>
int main() {
    bool ok = true;
    if (ok) return 7;
    return 0;
}
'
assert_raw 4 '
#include <stdbool.h>
int main() {
    bool a = true;
    bool b = false;
    return sizeof(a) + sizeof(b) + (a ? 2 : 0);
}
'

# _Atomic qualifier + <stdatomic.h>
assert 42 '_Atomic int x = 42; return x;'
assert 7 '_Atomic(int) x = 7; return x;'
assert 5 'int x = 3; _Atomic int *p = &x; *p = 5; return x;'
assert_raw 30 '
#include <stdatomic.h>
int main() {
    atomic_int counter = 10;
    atomic_store(&counter, 20);
    atomic_fetch_add(&counter, 10);
    return atomic_load(&counter);
}
'
assert_raw 1 '
#include <stdatomic.h>
int main() {
    atomic_int x = 5;
    int expected = 5;
    return atomic_compare_exchange_strong(&x, &expected, 99);
}
'

# union
assert 4 'union U { int i; char c; }; return sizeof(union U);'
assert 8 'union U { int i; long l; char c; }; return sizeof(union U);'
assert_raw 42 '
union U { int i; long l; };
int main() {
    union U u;
    u.i = 42;
    return u.i;
}
'

# write as int, read as char bytes
assert_raw 1 '
union U { int i; char bytes[4]; };
int main() {
    union U u;
    u.i = 1;
    return u.bytes[0];
}
'

# union inside a struct — classic tagged union
assert_raw 7 '
struct V {
    int tag;
    union {
        int i;
        char *s;
    } u;
};
int main() {
    struct V v;
    v.tag = 0;
    v.u.i = 7;
    return v.u.i;
}
'

# volatile / restrict / inline / _Noreturn / _Alignas are accepted
assert 5 'volatile int x = 5; return x;'
assert 3 'int *restrict p; int x = 3; p = &x; return *p;'
assert_raw 9 '
inline int f(int x) { return x + 1; }
int main() { return f(8); }
'
assert_raw 12 '
_Noreturn void die(void);
int f(void) { return 12; }
int main() { return f(); }
'
assert 16 '_Alignas(16) int x = 16; return x;'

# designated array initializers (global)
assert_raw 42 '
int a[10] = {[5] = 42};
int main() { return a[5]; }
'
assert_raw 3 '
int a[10] = {[0] = 1, [9] = 2};
int main() { return a[0] + a[9]; }
'
assert_raw 7 '
int a[] = {[0] = 1, [2] = 2, [4] = 4};
int main() { return a[0] + a[2] + a[4]; }
'

# nested multi-dim array initializers (global)
assert_raw 21 '
int m[2][3] = {{1, 2, 3}, {4, 5, 6}};
int main() { return m[0][0] + m[0][1] + m[0][2] + m[1][0] + m[1][1] + m[1][2]; }
'
assert_raw 6 '
int m[2][3] = {{1, 2, 3}, {4, 5, 6}};
int main() { return m[1][2]; }
'
# partial nested init — missing sub-inits are zero
assert_raw 6 '
int m[3][2] = {{1, 2}, {3}, {}};
int main() { return m[0][0] + m[1][0] + m[2][1] + m[0][1]; }
'

# typeof
assert 42 'int x = 42; typeof(x) y = x; return y;'
assert 7 'int x = 3; typeof(int) y = 4; return x + y;'
assert 8 'long x = 8; typeof(x) y = x; return y;'
# typeof can be used inside a pointer declarator
assert 10 'int x = 10; typeof(x) *p = &x; return *p;'

# compound literals
assert 10 'int *p = (int[]){10, 20, 30}; return p[0];'
assert 30 'int *p = (int[]){10, 20, 30}; return p[2];'
assert 6 'return ((int[]){1, 2, 3})[0] + ((int[]){1, 2, 3})[1] + ((int[]){1, 2, 3})[2];'

assert_raw 12 '
struct Point { int x; int y; };
int sum(struct Point *p) { return p->x + p->y; }
int main() { return sum(&(struct Point){5, 7}); }
'

assert_raw 15 '
struct S { int a; int b; };
int main() {
    struct S s = (struct S){.a = 3, .b = 12};
    return s.a + s.b;
}
'

# statement expressions ({ ... })
assert 5 'int v = ({ int t = 2; t + 3; }); return v;'
assert 42 'return ({ int a = 20; int b = 22; a + b; });'

# classic safe MAX macro using a stmt-expr
assert_raw 20 '
#define MAX(a, b) ({ typeof(a) _a = (a); typeof(b) _b = (b); _a > _b ? _a : _b; })
int main() { return MAX(10, 20); }
'

# anonymous struct / union: fields of the nested aggregate are
# reachable directly on the outer struct.
assert_raw 12 '
struct V {
    int tag;
    union { int i; char *s; };
};
int main() { struct V v; v.tag = 1; v.i = 12; return v.i; }
'
assert_raw 42 '
struct Pair {
    struct { int x; int y; };
    int z;
};
int main() { struct Pair p; p.x = 10; p.y = 12; p.z = 20; return p.x + p.y + p.z; }
'

# bit fields: per-member widths pack into one storage unit; read and
# write go through a read-modify-write of the underlying int; plain
# `int` bit-fields are signed, so values read back sign-extended.
assert_raw 10 '
struct F { int a:3; int b:5; };
int main() { struct F f; f.a = 3; f.b = 7; return f.a + f.b; }
'
assert_raw 4 '
struct F { int a:3; int b:5; };
int main() { return sizeof(struct F); }
'
assert_raw 255 '
struct F { int x:3; };
int main() { struct F f; f.x = 7; return f.x + 256; }  // 7 in 3 bits reads back as -1
'
assert_raw 1 '
struct F { int a:3; int b:29; };
int main() { struct F f; f.a = 1; f.b = 100000; return (f.a == 1) && (f.b == 100000); }
'
# adjacent bit-fields share one storage unit; writing one preserves
# the others (read-modify-write of the underlying int)
assert_raw 1 '
struct F { int a:4; int b:4; int c:4; };
int main() { struct F f; f.a = 1; f.b = 2; f.c = 3; f.b = 5;
             return (f.a == 1) && (f.b == 5) && (f.c == 3); }
'

# -c runs aicc's output through the system assembler and emits a
# Mach-O .o; cc links it like any other object file.
cat > tmp_c.c <<'EOF'
int main() { return 123; }
EOF
if "$AICC" -c tmp_c.c -o tmp_c.o && cc -o tmp_c_prog tmp_c.o; then
    ./tmp_c_prog
    actual=$?
    if [ "$actual" = "123" ]; then
        echo "OK (cli): -c pipeline => $actual"
        pass=$((pass+1))
    else
        echo "FAIL (cli): -c pipeline => $actual, expected 123"
        fail=$((fail+1))
    fi
else
    echo "FAIL (cli): -c pipeline errored"
    fail=$((fail+1))
fi
rm -f tmp_c.c tmp_c.o tmp_c_prog

# #line N "file" remaps subsequent __LINE__ / __FILE__. The token
# immediately after the directive reports as line N.
assert_raw 1 '
int strcmp(char *, char *);
int main() {
#line 999 "fake.c"
    return (__LINE__ == 999) && (strcmp(__FILE__, "fake.c") == 0);
}
'

# __has_include(...) routes through the real include-path search.
assert_raw 1 '
#if __has_include(<stdio.h>) && !__has_include(<nonexistent_xyz.h>)
int main() { return 1; }
#else
int main() { return 0; }
#endif
'

# __has_feature / __has_builtin / __has_attribute always 0 so
# compat shims that branch on them pick the portable path.
assert_raw 0 '
#if __has_builtin(__builtin_totally_fake) || __has_feature(cxx_exceptions)
int main() { return 1; }
#else
int main() { return 0; }
#endif
'

# Wide char/string literals: L'c' → int, L"…" → wchar_t[] with
# one 4-byte element per character.
assert_raw 65 '
int main() { return L'"'"'A'"'"'; }
'
assert_raw 209 '
#include <stddef.h>
int main() {
    wchar_t s[] = L"hi";
    return s[0] + s[1];   // 104 + 105 = 209
}
'
assert_raw 12 '
int main() { return sizeof(L"hi"); }   // 3 wide chars * 4 bytes
'

# UTF-8 / UTF-16 / UTF-32 prefixes: u8 narrow, u → 2-byte elements
# (char16_t / unsigned short), U → 4-byte elements (char32_t /
# unsigned int).
assert_raw 3 '
int main() { return sizeof(u8"hi"); }
'
assert_raw 6 '
int main() { return sizeof(u"hi"); }
'
assert_raw 12 '
int main() { return sizeof(U"hi"); }
'
assert_raw 209 '
int main() {
    unsigned short s[] = u"hi";
    return s[0] + s[1];
}
'
assert_raw 209 '
int main() {
    unsigned int s[] = U"hi";
    return s[0] + s[1];
}
'
assert_raw 104 '
int main() { return u8"hi"[0]; }
'

# Compiler-builtin macros: parse and return sensible values so
# feature-detecting code doesn't fall over.
assert_raw 42 '
struct S { int a; int b; int c; };
int main() {
    if (__builtin_expect(1, 0))
        return 42 + __builtin_constant_p(17) * 100 +
               __builtin_types_compatible_p(int, long) * 100;
    __builtin_unreachable();
    return 0;
}
'
assert_raw 8 '
#include <stddef.h>
struct S { int a; int b; int c; };
int main() { return __builtin_offsetof(struct S, c); }
'

# <math.h> declares the usual libm surface; link-time libm fills in
# the bodies. sqrt(pi^2) ≈ pi, sin(0)+cos(0) = 1 → int trunc = 4.
assert_raw 4 '
#include <math.h>
int main() {
    double r = sqrt(M_PI * M_PI);
    double s = sin(0.0) + cos(0.0);
    return (int)(r + s);
}
'

# <stdint.h> fixed-width typedefs + <inttypes.h> PRI/SCN macros.
# Adjacent string literals after macro expansion must also be fused.
assert_raw 1 '
#include <stdio.h>
#include <inttypes.h>
int main() {
    int32_t a = 100000;
    int64_t b = 2000000000000L;
    uint8_t u = 200;
    printf("a=%" PRId32 " b=%" PRId64 " u=%" PRIu8 "\n", a, b, u);
    return (u > 100) && (a == 100000);
}
'

# __func__ expands to the enclosing function's name as a string.
assert_raw 5 '
int strcmp(char *, char *);
int help() { return strcmp(__func__, "help") == 0; }
int main() {
    return help() + 4;     // 1 + 4 = 5
}
'

# __COUNTER__ yields a fresh integer per expansion.
assert_raw 3 '
int main() { return __COUNTER__ + __COUNTER__ + __COUNTER__; }  // 0+1+2
'

# _Pragma("...") — consumed and thrown away like #pragma.
assert_raw 5 '
_Pragma("GCC diagnostic push")
int main() { return 5; }
'

# __DATE__ and __TIME__ are string literals.
assert_raw 1 '
int strlen(char *);
int main() { return strlen(__DATE__) == 11 && strlen(__TIME__) == 8; }
'

# K&R old-style function definitions: params are bare identifiers
# and their types come from declarations between `)` and `{`.
assert_raw 42 '
int kr_add(a, b)
    int a;
    int b;
{
    return a + b;
}
int main() { return kr_add(17, 25); }
'
assert_raw 42 '
// declaration order differs from param order
long kr_mul(a, b)
    int b;
    long a;
{
    return a * (long)b;
}
int main() { return (int)kr_mul(6L, 7); }
'

# K&R with narrow integer params: default argument promotions say
# the caller passes int-sized, the callee reads the narrow slot
# from the register. "ABC" bytes = 65 + 66 + 67 = 198.
assert_raw 198 '
int kr_sum3(a, b, c)
    char a;
    short b;
    char c;
{
    return (int)a + (int)b + (int)c;
}
int main() { return kr_sum3(65, 66, 67); }
'

# K&R with missing declarations: implicit int still works.
assert_raw 11 '
int kr_implicit(a, b) int b; { return a + b + 1; }
int main() { return kr_implicit(4, 6); }
'

# K&R with float param (promoted to double at call site).
assert_raw 13 '
int kr_fd(x, y)
    double x;
    double y;
{
    return (int)(x + y);
}
int main() { return kr_fd(6.25, 7.0); }
'

# Complex declarators — pointer-to-array, pointer-to-fn-returning-
# pointer, function returning pointer.
assert_raw 6 '
int main() {
    int arr[3] = {1, 2, 3};
    int (*p)[3] = &arr;
    return (*p)[0] + (*p)[1] + (*p)[2];
}
'
assert_raw 42 '
int forty_two() { return 42; }
int *next;          // just to shift scope
int main() {
    int (*fp)();    // pointer to function returning int
    fp = forty_two;
    return fp();
}
'
assert_raw 55 '
int *ret_ptr(int *p) { return p + 1; }
int main() {
    int buf[3] = {10, 55, 99};
    int *(*fp)(int *) = ret_ptr;
    return *fp(buf);
}
'
assert_raw 7 '
int vals[3] = {3, 4, 7};
int (*pick())[3] { return &vals; }
int main() {
    int (*p)[3] = pick();
    return (*p)[2];
}
'

# __attribute__((...)) — consumed but otherwise ignored. Catches
# vendor-header decorations that would otherwise fail to parse.
assert_raw 72 '
__attribute__((noreturn)) void die(int x);
int __attribute__((aligned(16))) g = 42;
struct __attribute__((packed)) S { int a; char b; };
int main() {
    struct S s; s.a = 10; s.b = 20;
    return g + s.a + s.b;
}
'
assert_raw 5 '
int f(int x) __attribute__((always_inline));
int f(int x) { return x + 1; }
int main() { return f(4); }
'

# C23 [[attribute]] syntax — swallowed at declspec, declarator-suffix,
# struct-tag, and statement positions. Same parse-and-forget policy
# as __attribute__((...)).
assert_raw 42 '
[[nodiscard]] int g() { return 42; }
int main() { return g(); }
'
assert_raw 17 '
[[deprecated("old")]] int h = 17;
int main() { return h; }
'
assert_raw 3 '
struct [[deprecated]] S { int a; int b; };
int main() { struct S s; s.a = 1; s.b = 2; return s.a + s.b; }
'
assert_raw 1 '
int main() {
    int x = 0;
    switch (1) {
        case 0: x = 9; break;
        case 1:
            x = 1;
            [[fallthrough]];
        case 2: break;
    }
    return x;
}
'

# C23 #embed: expand a binary file as a byte list. Fixture
# test/programs/embed.bin holds "ABC" (bytes 0x41,0x42,0x43),
# summing to 198 → return 98.
assert_file 98 test/programs/embed_test.c

# Real-program corpus: small self-contained programs that exercise
# multiple language features end-to-end. Both compile and run on
# stage1; selfhost / stage2 also compile them transparently.
assert_file 10 test/programs/bf.c          # brainfuck interp: 7 + 3
assert_file 7  test/programs/quicksort.c   # quicksort 10 ints, verify a[7]

# C23 nullptr: expands to ((void*)0) so it assigns to any pointer
# and compares equal to NULL.
assert_raw 1 '
int main() {
    int *p = nullptr;
    return p == 0;
}
'
assert_raw 7 '
int main() {
    char *s = nullptr;
    if (s) return 99;
    s = "hello";
    return 7;
}
'
assert_raw 5 '
#include <stddef.h>
int main() {
    nullptr_t p = nullptr;
    return p ? 99 : 5;
}
'

# C23 digit separators: apostrophes between digits are skipped in
# decimal, hex, binary, and floating-point literals.
assert 123 'return 1'"'"'23;'
assert 255 'return 0xff'"'"'ff - 0xff'"'"'00;'
assert 10 'return 0b1010'"'"'1010 - 0b1010'"'"'0000;'
assert_raw 40 '
int main() { int x = 1'"'"'000'"'"'000; return x / 25000; }
'
assert_raw 3 '
int main() { return (int)(1'"'"'500.0e-3 + 1.5); }
'

# GCC-style binary literal, hex float, range designator in array
# initializer all parse together.
assert_raw 25 '
int main() {
    int bits = 0b1010;           // 10
    double d = 0x1.8p+2;         // 1.5 * 2^2 = 6.0
    int arr[6] = { [0 ... 4] = 9 };  // [5] stays zero
    return bits + (int)d + arr[2];
}
'

# array initializer: positional + designator + range, mixed.
assert_raw 15 '
int main() {
    int a[5] = { [1] = 3, [2 ... 3] = 5, [4] = 2 };
    return a[0] + a[1] + a[2] + a[3] + a[4];   // 0+3+5+5+2 = 15
}
'

# float / double: arithmetic uses fadd/fsub/fmul/fdiv on d0/d1;
# function args ride in d0-d7 (separate queue from x0-x7); return
# is in d0. Casts between int and double go through scvtf/fcvtzs.
assert_raw 9 '
double f_add(double a, double b) { return a + b; }
double f_mul(double a, double b) { return a * b; }
int main() { return (int)f_add(f_mul(1.5, 4.0), 3.0); }  // 6 + 3 = 9
'
assert_raw 34 '
double sqr(double x) { return x * x; }
int main() { return (int)(sqr(5.0) + sqr(3.0)); }    // 25 + 9 = 34
'
assert_raw 42 '
int main() {
    double d = 42.5;
    return (int)d;     // truncation via fcvtzs
}
'
assert_raw 10 '
int main() {
    int i = 5;
    double d = (double)i + 5.0;   // int-to-double via scvtf
    return (int)d;
}
'

# unsigned semantics: zero-extending loads, udiv / urem, lsr for
# right shift on unsigned, unsigned comparisons (lo/ls).
assert_raw 1 '
int main() {
    unsigned char c = 200;
    return c > -1;   // unsigned-path: 200u > 0xFFFFFFFFu is false,
                     // but usual arithmetic conversions widen c to
                     // signed int, so this is a signed compare -> 1.
}
'
assert_raw 248 '
int main() {
    unsigned int x = 0xFFFFFFF0;
    return x >> 1;   // logical shift: 0x7FFFFFF8, low 8 bits = 248.
}
'
assert_raw 1 '
int main() {
    unsigned int a = 0xFFFFFFFF;
    unsigned int b = 1;
    return a > b;    // unsigned: 0xFFFFFFFF > 1 is true.
}
'
assert_raw 100 '
int main() {
    unsigned long x = 1000;
    unsigned long y = 10;
    return x / y;
}
'
assert_raw 1 '
int main() {
    // Right-shift on signed -1 keeps -1 (arithmetic); same bit
    // pattern as unsigned shifts down to a small positive value.
    int s = -1;
    unsigned int u = -1;
    return (s >> 1) == -1 && (u >> 31) == 1;
}
'

# struct pass-by-value (≤16 bytes): callee receives the struct in
# x0/x1, caller spills return bytes into an x29-relative scratch.
assert_raw 42 '
struct P { int x; int y; };
struct P mk(int a, int b) { struct P p; p.x = a; p.y = b; return p; }
int sum(struct P p) { return p.x + p.y; }
int main() { return sum(mk(10, 32)); }
'
assert_raw 44 '
struct Q { long a; long b; };
struct Q m(long a, long b) { struct Q q; q.a = a; q.b = b; return q; }
long s(struct Q q) { return q.a + q.b; }
int main() { return (int)s(m(100, 200)); }   // 300 & 0xff == 44
'
assert_raw 7 '
struct T { int x; int y; };
struct T swap(struct T t) { struct T r; r.x = t.y; r.y = t.x; return r; }
int main() {
    struct T t; t.x = 5; t.y = 2;
    struct T s = swap(t);
    return s.x + s.y;
}
'
# Large-struct by-value: AAPCS64 hidden-pointer path. Callee writes
# the return value via x8; caller memcpys args > 16 B into a
# scratch and passes &scratch as a plain pointer arg.
assert_raw 60 '
struct R { int a; int b; int c; int d; int e; };   // 20 bytes
struct R mk(int x) { struct R r; r.a = x; r.b = x+1; r.c = x+2; r.d = x+3; r.e = x+4; return r; }
int sum(struct R r) { return r.a + r.b + r.c + r.d + r.e; }
int main() { struct R r = mk(10); return sum(r); }
'
assert_raw 11 '
struct W { long a; long b; long c; };  // 24 bytes
struct W id(struct W w) { return w; }
int main() {
    struct W w; w.a = 2; w.b = 3; w.c = 6;
    struct W v = id(w);
    return (int)(v.a + v.b + v.c);
}
'

# offsetof macro from <stddef.h>: &((T*)0)->m folds to the byte
# offset at codegen time.
assert_raw 12 '
#include <stddef.h>
struct S { int a; int b; int c; int d; };
int main() { return offsetof(struct S, d); }
'

# bundled predefined macros covering the common sizes + LP64.
assert_raw 1 '
int main() {
    return (__SIZEOF_INT__ == 4)
        && (__SIZEOF_LONG__ == 8)
        && (__SIZEOF_POINTER__ == 8)
        && (__LP64__ == 1);
}
'

# _Generic (C11 type-generic selection): the arm whose association
# type matches the controlling expression's type is chosen; the
# other arms are parsed then discarded.
assert_raw 100 '
int main() {
    int x = 42;
    return _Generic(x, int: 100, char: 99, default: 0);
}
'
assert_raw 2 '
int main() {
    char *s = "";
    return _Generic(s, int: 1, char *: 2, default: 3);
}
'
assert_raw 7 '
int main() {
    long y = 0;
    return _Generic(y, int: 1, short: 2, default: 7);
}
'

# computed goto (GCC labels-as-values): &&label is a void* to the
# label, goto *p dispatches to it indirectly.
assert_raw 2 '
int main() {
    void *tbl[3];
    tbl[0] = &&a; tbl[1] = &&b; tbl[2] = &&c;
    int i = 1;
    goto *tbl[i];
a:  return 1;
b:  return 2;
c:  return 3;
}
'
assert_raw 15 '
int dispatch(int n) {
    void *tbl[3];
    tbl[0] = &&x; tbl[1] = &&y; tbl[2] = &&z;
    int sum = 0;
    goto *tbl[n];
x:  sum += 1; goto end;
y:  sum += 5; goto end;
z:  sum += 15; goto end;
end: return sum;
}
int main() { return dispatch(2); }
'

# _Static_assert: passing assertion disappears; failing one would
# stop the compile, which is covered out-of-band by a driver script.
assert_raw 7 '
_Static_assert(sizeof(int) == 4, "int must be 4 bytes");
int main() {
    _Static_assert(1 + 2 * 3 == 7, "math still works");
    return 7;
}
'

# flexible array member: trailing `T xs[];` occupies 0 bytes in the
# struct; indexing it reaches past the declared footprint.
assert_raw 1 '
#include <stdlib.h>
struct S { int n; int xs[]; };
int main() {
    struct S *s = malloc(sizeof(struct S) + 4 * sizeof(int));
    s->n = 4;
    s->xs[0] = 10; s->xs[1] = 20; s->xs[2] = 30; s->xs[3] = 40;
    return (sizeof(struct S) == 4) && (s->xs[2] == 30);
}
'

# enum
assert 0 'enum { A, B, C }; return A;'
assert 1 'enum { A, B, C }; return B;'
assert 2 'enum { A, B, C }; return C;'
assert 5 'enum { A=5, B, C }; return A;'
assert 6 'enum { A=5, B, C }; return B;'
assert 7 'enum { A=5, B, C }; return C;'
assert 42 'enum { RED=1, GREEN=42, BLUE=99 }; return GREEN;'
assert 4 'enum { A, B, C }; enum { D, E, F }; return C + F;'

# enum used as type (effectively int)
assert_raw 7 '
enum Dir { N, S, E, W };
int main() { enum Dir d; d = E; return d + 5; }
'

# break / continue in loops
assert 5 'int i; for (i=0; i<10; i++) if (i==5) break; return i;'
assert 15 'int s=0; int i; for (i=1; i<=10; i++) { if (i>5) break; s+=i; } return s;'
assert 15 'int s=0; int i=0; while (i<10) { i++; if (i>5) break; s+=i; } return s;'
assert 25 'int s=0; int i; for (i=1; i<=10; i++) { if (i%2==0) continue; s+=i; } return s;'
assert 55 'int s=0; int i=0; while (i<10) { i++; s+=i; } return s;'

# nested loops: break only exits the innermost
assert 20 'int s=0; int i; int j; for (i=0;i<5;i++) { for (j=0;j<10;j++) { if (j>=2) break; s+=1; } s+=2; } return s;'

# switch basics
assert 10 'int x=2; switch (x) { case 1: return 1; case 2: return 10; case 3: return 100; } return 0;'
assert 0 'int x=99; switch (x) { case 1: return 1; case 2: return 10; } return 0;'

# switch + break and fallthrough
assert 7 'int x=1; int r=0; switch (x) { case 1: r+=1; case 2: r+=2; break; case 3: r+=10; } return r+4;'
assert 2 'int x=2; int r=0; switch (x) { case 1: r+=1; break; case 2: r+=2; break; case 3: r+=3; } return r;'

# default
assert 99 'int x=42; switch (x) { case 1: return 1; case 2: return 2; default: return 99; }'

# switch inside a loop — break in switch should not exit the loop
assert 19 'int s=0; int i; for (i=0;i<10;i++) { switch (i) { case 0: s+=1; break; case 5: s+=10; break; default: s+=1; } } return s;'

# goto / labels
assert 3 'int i=0; loop: i++; if (i<3) goto loop; return i;'
assert 7 'goto mid; return 1; mid: return 7;'
assert 15 'int s=0; int i=1; top: s+=i; i++; if (i<=5) goto top; return s;'
assert 42 'int x=0; goto done; x=99; done: x=42; return x;'

# int is now 4 bytes, long is 8
assert 4 'return sizeof(int);'
assert 8 'return sizeof(long);'
assert 4 'int x; return sizeof(x);'
assert 8 'long x; return sizeof(x);'
assert 16 'int a[4]; return sizeof(a);'
assert 32 'long a[4]; return sizeof(a);'
assert 8 'int a[2]; long b; return sizeof(a);'

# _Alignof / alignof / __alignof__ — C11 alignment query
assert 1 'return _Alignof(char);'
assert 2 'return _Alignof(short);'
assert 4 'return _Alignof(int);'
assert 8 'return _Alignof(long);'
assert 8 'return _Alignof(double);'
assert 4 'int x; return _Alignof(x);'
assert 4 'return alignof(int);'
assert 8 'return __alignof__(long);'
assert_raw 4 'int main() { struct { char a; int b; } s; return _Alignof(s); }'

# C23 auto type inference and GCC __auto_type
assert_raw 42 'int main() { int x = 42; auto y = x; return y; }'
assert_raw 5  'int main() { int x = 5; __auto_type y = x; return y; }'
assert_raw 3  'int main() { double x = 3.7; auto y = x; return (int)y; }'
assert_raw 101 'int main() { char *s = "hello"; auto p = s; return p[1]; }'
assert_raw 8  'int main() { long n = 8; auto m = n; return (int)sizeof(m); }'

# GCC/clang bit-counting and utility builtins
assert 3 'return __builtin_popcount(7);'
assert 0 'return __builtin_popcount(0);'
assert 8 'return __builtin_popcount(255);'
assert 31 'return __builtin_clz(1);'
assert 0  'return __builtin_clz(0x80000000);'
assert 3  'return __builtin_ctz(8);'
assert 0  'return __builtin_ctz(1);'
assert 5  'return __builtin_abs(-5);'
assert 1  'return __builtin_bswap32(0x01000000);'

# basic long arithmetic
assert 7 'long a = 3; long b = 4; return a + b;'
assert 12 'long x = 1000; long y = x / 1000; return y + 11;'
assert 5 'int a = 2; long b = 3; return a + b;'
assert 50 'long a = 25; int b = 2; return a * b;'

# assignment from larger to smaller (truncate)
assert 42 'long x = 42; int y = x; return y;'
# and smaller to larger (sign-extend)
assert 42 'int x = 42; long y = x; return y;'

# struct with mixed sizes — now actually reflects proper packing
assert 16 'struct { char a; int b; long c; } p; return sizeof(p);'
assert 12 'struct { int a; int b; char c; } p; return sizeof(p);'

# short, combined specifiers
assert 2 'return sizeof(short);'
assert 2 'return sizeof(short int);'
assert 4 'return sizeof(int);'
assert 2 'return sizeof(int short);'
assert 8 'return sizeof(long long);'
assert 8 'return sizeof(long long int);'
assert 8 'return sizeof(long int);'

# short arithmetic
assert 7 'short a = 3; short b = 4; return a + b;'
assert 255 'short a = -1; return a;'
assert 42 'short x = 42; int y = x; return y;'

# short array packing
assert 6 'short a[3]; return sizeof(a);'
assert 2 'short a[3]; a[0]=7; a[1]=8; a[2]=9; return a[1] - a[2] + 3;'

# struct with short
assert 4 'struct { char a; short b; } p; return sizeof(p);'
assert 16 'struct { char a; short b; long c; } p; return sizeof(p);'

# short function param
assert_raw 11 '
int use(short x) { return x + 1; }
int main() { return use(10); }
'

# static global variable
assert_raw 42 '
static int g;
int main() { g = 42; return g; }
'

# static functions (file-local)
assert_raw 42 '
static int helper(int x) { return x + 2; }
int main() { return helper(40); }
'

# mix of static and non-static
assert_raw 30 '
static int private_data;
int public_get() { return private_data; }
int main() { private_data = 30; return public_get(); }
'

# typedef still works through the unified declspec path
assert_raw 100 '
typedef int T;
T main() { T x = 100; return x; }
'

# array initializers — explicit size
assert 6 'int xs[3] = {1, 2, 3}; return xs[0] + xs[1] + xs[2];'
assert 5 'int xs[3] = {5}; return xs[0];'
assert 0 'int xs[3] = {5}; return xs[1] + xs[2];'
assert 3 'int xs[5] = {1, 2, 3}; return xs[2];'
assert 0 'int xs[5] = {1, 2, 3}; return xs[3] + xs[4];'

# array initializers — inferred size
assert 3 'int xs[] = {1, 2, 3}; return sizeof(xs) / sizeof(xs[0]);'
assert 20 'int xs[] = {10, 20, 30}; return xs[1];'
assert 24 'int xs[] = {1, 2, 3}; return sizeof(xs) * 2;'

# char string init
assert 104 'char s[] = "hello"; return s[0];'
assert 111 'char s[] = "hello"; return s[4];'
assert 6 'char s[] = "hello"; return sizeof(s);'
assert 10 'char s[10] = "hi"; return sizeof(s);'
assert 104 'char s[10] = "hi"; return s[0];'
assert 0 'char s[10] = "hi"; return s[2];'

# function pointers
assert_raw 42 '
int sq(int x) { return x*x; }
int main() {
    int (*f)(int);
    f = sq;
    return f(6) + 6;
}
'

assert_raw 17 '
int my_add(int a, int b) { return a+b; }
int my_mul(int a, int b) { return a*b; }
int apply(int (*op)(int, int), int x, int y) { return op(x, y); }
int main() { return apply(my_add, 2, 3) + apply(my_mul, 2, 6); }
'

assert_raw 30 '
int my_add(int a, int b) { return a+b; }
int main() {
    int (*fp)(int, int) = my_add;
    return fp(10, 20);
}
'

# array of function pointers
assert_raw 25 '
int a(int x) { return x+1; }
int b(int x) { return x*2; }
int c(int x) { return x-3; }
int main() {
    int (*fs[3])(int);
    fs[0] = a; fs[1] = b; fs[2] = c;
    return fs[0](4) + fs[1](10) + fs[2](3);
}
'

# variadic call — printf from libc, linked by cc on Darwin
assert_raw 0 '
int printf(char *fmt, ...);
int main() { printf("hello from aicc\n"); return 0; }
'

assert_raw 0 '
int printf(char *fmt, ...);
int main() { printf("answer = %d\n", 42); return 0; }
'

assert_raw 0 '
int printf(char *fmt, ...);
int main() {
    int xs[4];
    xs[0]=10; xs[1]=20; xs[2]=30; xs[3]=40;
    printf("[%d %d %d %d]\n", xs[0], xs[1], xs[2], xs[3]);
    return 0;
}
'

# nested/arrays-of-arrays not supported by the simple initializer yet.

assert_raw 30 '
struct Cell { int v; struct Cell *next; };
int sum(struct Cell *c) {
    int s = 0;
    while (c) { s += c->v; c = c->next; }
    return s;
}
int main() {
    struct Cell a, b, c;
    a.v = 5; b.v = 10; c.v = 15;
    a.next = &b; b.next = &c; c.next = 0;
    return sum(&a);
}
'

# CLI combo: -Wall / -O2 / -g / -std= are swallowed silently so a
# Makefile pass them without aicc erroring out.
if "$AICC" -Wall -Wno-unused -O2 -g -std=c11 -e 'int main() { return 13; }' -o tmp_cli2.s \
    && cc -o tmp_cli2 tmp_cli2.s; then
    ./tmp_cli2
    actual=$?
    if [ "$actual" = "13" ]; then
        echo "OK (cli): Makefile-noise flags => $actual"
        pass=$((pass+1))
    else
        echo "FAIL (cli): Makefile-noise flags => $actual"
        fail=$((fail+1))
    fi
else
    echo "FAIL (cli): Makefile-noise flags errored"
    fail=$((fail+1))
fi
rm -f tmp_cli2.s tmp_cli2

# -E mode: preprocess only and print the token stream.
if "$AICC" -E -e '#define X 42
int main() { return X; }' > tmp_pp.txt \
    && grep -q "return 42" tmp_pp.txt; then
    echo "OK (cli): -E preprocess-only"
    pass=$((pass+1))
else
    echo "FAIL (cli): -E preprocess-only"
    fail=$((fail+1))
fi
rm -f tmp_pp.txt

# -o <file> writes assembly to a file instead of stdout;
# -I <path> adds a search directory for `#include <...>`.
mkdir -p tmp_incdir
echo '#define ANSWER 42' > tmp_incdir/bundle.h
if "$AICC" -I tmp_incdir -o tmp_cli.s -e '#include <bundle.h>
int main() { return ANSWER; }' && cc -o tmp_cli tmp_cli.s; then
    ./tmp_cli
    actual=$?
    if [ "$actual" = "42" ]; then
        echo "OK (cli): -o + -I => $actual"
        pass=$((pass+1))
    else
        echo "FAIL (cli): -o + -I => $actual, expected 42"
        fail=$((fail+1))
    fi
else
    echo "FAIL (cli): aicc -o / -I pipeline errored"
    fail=$((fail+1))
fi
rm -rf tmp_incdir tmp_cli.s tmp_cli

# -Wunused-variable: a named local never referenced emits a warning
# (non-fatal). -Werror upgrades that warning to an error.
if "$AICC" -Wunused-variable -e 'int main() { int unused = 5; return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && grep -q "unused variable 'unused'" tmp_warn.txt; then
    echo "OK (cli): -Wunused-variable emits warning"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wunused-variable emits warning"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wunused-variable + -Werror = hard error (non-zero exit).
if "$AICC" -Wunused-variable -Werror \
       -e 'int main() { int x = 5; return 0; }' \
       > /dev/null 2>/dev/null; then
    echo "FAIL (cli): -Werror did not fail on unused variable"
    fail=$((fail+1))
else
    echo "OK (cli): -Werror promotes to hard failure"
    pass=$((pass+1))
fi

# Used variable is silent under -Wunused-variable.
if "$AICC" -Wunused-variable \
       -e 'int main() { int a = 5; return a; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q warning tmp_warn.txt; then
    echo "OK (cli): -Wunused-variable silent on used"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wunused-variable silent on used"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# Leading-underscore convention opts the local out of the warning.
if "$AICC" -Wunused-variable \
       -e 'int main() { int _tmp = 99; return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q warning tmp_warn.txt; then
    echo "OK (cli): -Wunused-variable skips _prefixed names"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wunused-variable skips _prefixed names"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wshadow: a local shadowing a global or outer-scope binding warns.
if "$AICC" -Wshadow \
       -e 'int x = 1; int main() { int x = 2; return x; }' \
       > /dev/null 2> tmp_warn.txt \
    && grep -q "shadows" tmp_warn.txt; then
    echo "OK (cli): -Wshadow catches global shadow"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wshadow catches global shadow"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wshadow: a local inside a block shadowing an outer local warns.
if "$AICC" -Wshadow \
       -e 'int main() { int a = 1; { int a = 2; return a; } }' \
       > /dev/null 2> tmp_warn.txt \
    && grep -q "shadows" tmp_warn.txt; then
    echo "OK (cli): -Wshadow catches block-inner shadow"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wshadow catches block-inner shadow"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wshadow: no warning when names are distinct.
if "$AICC" -Wshadow \
       -e 'int x = 1; int main() { int y = 2; return y; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q warning tmp_warn.txt; then
    echo "OK (cli): -Wshadow silent when no shadow"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wshadow silent when no shadow"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wreturn-type: non-void function falling through without return.
if "$AICC" -Wreturn-type \
       -e 'int f() { int x = 5; } int main() { return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && grep -q "non-void" tmp_warn.txt; then
    echo "OK (cli): -Wreturn-type catches missing return"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wreturn-type catches missing return"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wreturn-type: main falling through is exempt (C standard).
if "$AICC" -Wreturn-type \
       -e 'int main() { int x = 5; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q "non-void" tmp_warn.txt; then
    echo "OK (cli): -Wreturn-type exempts main"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wreturn-type exempts main"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wreturn-type: void function with no return is silent.
if "$AICC" -Wreturn-type \
       -e 'void f() { int x = 5; } int main() { f(); return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q "non-void" tmp_warn.txt; then
    echo "OK (cli): -Wreturn-type silent on void"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wreturn-type silent on void"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wformat: printf with literal format, wrong argument count.
if "$AICC" -Wformat \
       -e '#include <stdio.h>
int main() { printf("%d %d\n", 1); return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && grep -q "format string expects" tmp_warn.txt; then
    echo "OK (cli): -Wformat catches missing arg"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wformat catches missing arg"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wformat: too many args also warns.
if "$AICC" -Wformat \
       -e '#include <stdio.h>
int main() { printf("%d\n", 1, 2); return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && grep -q "format string expects" tmp_warn.txt; then
    echo "OK (cli): -Wformat catches extra arg"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wformat catches extra arg"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wformat: %% literal is not counted.
if "$AICC" -Wformat \
       -e '#include <stdio.h>
int main() { printf("%% done\n"); return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q "format string" tmp_warn.txt; then
    echo "OK (cli): -Wformat ignores %% literal"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wformat ignores %% literal"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# -Wformat: correct count is silent.
if "$AICC" -Wformat \
       -e '#include <stdio.h>
int main() { printf("%s=%d\n", "x", 42); return 0; }' \
       > /dev/null 2> tmp_warn.txt \
    && ! grep -q "format string" tmp_warn.txt; then
    echo "OK (cli): -Wformat silent on match"
    pass=$((pass+1))
else
    echo "FAIL (cli): -Wformat silent on match"
    fail=$((fail+1))
fi
rm -f tmp_warn.txt

# Error recovery: two broken top-level constructs should both get
# reported (not just the first). After each one, parse() skips to
# the next `;` or `}` and resumes.
"$AICC" -e 'int f() { return notdefined; } int g() { return stillnotdefined; }' \
        > /dev/null 2> tmp_errs.txt
actual=$?
errcount=$(grep -c "error:" tmp_errs.txt)
if [ "$actual" != "0" ] && [ "$errcount" -ge 2 ]; then
    echo "OK (cli): error recovery reports >=2 errors"
    pass=$((pass+1))
else
    echo "FAIL (cli): error recovery reports >=2 errors (got $errcount)"
    fail=$((fail+1))
fi
rm -f tmp_errs.txt

# did-you-mean: close typo suggests the in-scope name.
"$AICC" -e 'int main() { int counter = 0; return countr; }' \
        > /dev/null 2> tmp_errs.txt
if grep -q "did you mean 'counter'" tmp_errs.txt; then
    echo "OK (cli): did-you-mean suggests counter"
    pass=$((pass+1))
else
    echo "FAIL (cli): did-you-mean suggests counter"
    fail=$((fail+1))
fi
rm -f tmp_errs.txt

# did-you-mean: far-away name does not trigger a bogus suggestion.
"$AICC" -e 'int main() { int counter = 0; return something_totally_different; }' \
        > /dev/null 2> tmp_errs.txt
if ! grep -q "did you mean" tmp_errs.txt; then
    echo "OK (cli): did-you-mean silent on wildly different names"
    pass=$((pass+1))
else
    echo "FAIL (cli): did-you-mean silent on wildly different names"
    fail=$((fail+1))
fi
rm -f tmp_errs.txt

# -MM dependency generation: emit a Makefile-style rule listing
# source + non-system headers the file includes.
mkdir -p tmp_depdir
cat > tmp_depdir/bundle.h <<'EOF'
#define ANSWER 42
EOF
cat > tmp_depdir/main.c <<'EOF'
#include "bundle.h"
int main() { return ANSWER; }
EOF
if "$AICC" -MM tmp_depdir/main.c > tmp_dep.txt 2> /dev/null \
    && grep -q "main.o:" tmp_dep.txt \
    && grep -q "bundle.h" tmp_dep.txt; then
    echo "OK (cli): -MM emits deps"
    pass=$((pass+1))
else
    echo "FAIL (cli): -MM emits deps"
    fail=$((fail+1))
fi
rm -rf tmp_depdir tmp_dep.txt

# -MT overrides the target name in the emitted rule.
mkdir -p tmp_depdir
cat > tmp_depdir/x.c <<'EOF'
int main() { return 0; }
EOF
if "$AICC" -MM -MT custom_target tmp_depdir/x.c > tmp_dep.txt 2> /dev/null \
    && grep -q "^custom_target:" tmp_dep.txt; then
    echo "OK (cli): -MT overrides target"
    pass=$((pass+1))
else
    echo "FAIL (cli): -MT overrides target"
    fail=$((fail+1))
fi
rm -rf tmp_depdir tmp_dep.txt

# -fdiagnostics-format=json emits structured diagnostics.
"$AICC" -fdiagnostics-format=json \
        -e 'int main() { return oops; }' \
        > /dev/null 2> tmp_json.txt
if grep -q '"kind":"error"' tmp_json.txt \
    && grep -q '"message":"undefined variable' tmp_json.txt; then
    echo "OK (cli): -fdiagnostics-format=json emits JSON"
    pass=$((pass+1))
else
    echo "FAIL (cli): -fdiagnostics-format=json emits JSON"
    fail=$((fail+1))
fi
rm -f tmp_json.txt

# -o - writes to stdout (no freopen). Pipe a tiny program through
# aicc and check we got assembly back on stdout.
if out=$("$AICC" -e 'int main() { return 7; }' -o - 2>/dev/null) \
    && echo "$out" | grep -q "_main"; then
    echo "OK (cli): -o - writes to stdout"
    pass=$((pass+1))
else
    echo "FAIL (cli): -o - writes to stdout"
    fail=$((fail+1))
fi

# @response-file: splice a file full of flags into argv.
cat > tmp_resp.txt <<'EOF'
-e
int main() { return 11; }
EOF
if out=$("$AICC" @tmp_resp.txt -o - 2>/dev/null) \
    && echo "$out" | grep -q "mov x0, #11"; then
    echo "OK (cli): @response-file expands"
    pass=$((pass+1))
else
    echo "FAIL (cli): @response-file expands"
    fail=$((fail+1))
fi
rm -f tmp_resp.txt

# VLA: `T arr[n]` with runtime n allocates on the stack, user code
# writes/reads normally, and the allocation is freed at function exit
# (x29-relative epilogue restores sp).
assert_raw 30 '
int main() {
    int n = 5;
    int a[n];
    for (int i = 0; i < n; i++) a[i] = i * 10;
    return a[3];
}
'
assert_raw 84 '
int sum_vla(int n) {
    int buf[n];
    for (int i = 0; i < n; i++) buf[i] = i * 3;
    int total = 0;
    for (int i = 0; i < n; i++) total += buf[i];
    return total;
}
int main() { return sum_vla(8); }  /* 3 * (0+1+...+7) = 3 * 28 = 84 */
'

# Variably-modified type in a function parameter list: `int a[n]`
# with n naming a previous parameter. aicc decays it to `int *a`
# and binds earlier parameters in the param list scope so `n` is
# visible when parsing the bracketed dimension.
assert_raw 10 '
int sum(int n, int a[n]) {
    int t = 0;
    for (int i = 0; i < n; i++) t += a[i];
    return t;
}
int main() {
    int n = 4;
    int xs[n];
    for (int i = 0; i < n; i++) xs[i] = i + 1;
    return sum(n, xs);   /* 1+2+3+4 = 10 */
}
'

# Struct bit-fields — C99 integer bit-fields in structs.
assert 13 'struct { int x:3; int y:5; } s; s.x=3; s.y=10; return s.x+s.y;'
assert 4  'struct { int a:4; int b:4; } s; return sizeof(s);'
assert 15 'struct { unsigned x:4; } s; s.x=15; return s.x;'
assert 8  'struct { unsigned a:4; unsigned b:4; } s; s.a=15; s.b=7; return s.a-s.b;'
assert 255 'struct { int x:3; } s; s.x=-1; return s.x & 0xff;'
assert 108 'struct { int a:4; int b:4; int c:8; } s; s.a=3; s.b=5; s.c=100; return s.a+s.b+s.c;'
assert 4  'struct { int a:8; int b:8; int c:8; int d:8; } s; return sizeof(s);'
assert 13 'struct { int a:4; int b:4; int c; } s; s.a=1; s.b=2; s.c=10; return s.a+s.b+s.c;'
assert_raw 10 'struct S { int x:4; int y:4; }; struct S g; int main() { g.x=3; g.y=7; return g.x+g.y; }'

# GCC keyword aliases — __const__, __volatile__, __restrict__, __signed__,
# __inline__, __extension__, and asm / __asm__ statement skipping.
assert 42 '__const__ int x = 42; return x;'
assert 42 '__extension__ __const__ int x = 42; return x;'
assert_raw 42 '__signed__ int f(__signed__ int x) { return x; } int main() { return f(42); }'
assert_raw 42 'int foo(__restrict__ int * __volatile__ p) { return *p; } int main() { int x=42; return foo(&x); }'
assert_raw 42 '__extension__ typedef unsigned long mysize_t; mysize_t f(void) { return 42; } int main() { return (int)f(); }'
assert_raw 7 'int main() { int x = 3; __asm__ volatile ("" : : : "memory"); return x + 4; }'
assert_raw 7 'int main() { int x = 3; asm ("nop"); return x + 4; }'

# __VA_OPT__ — C23/GCC: expand optional tokens when __VA_ARGS__ is non-empty.
assert_raw 42 '
#define OPT(x, ...) (x __VA_OPT__(+) __VA_ARGS__)
int main() { return OPT(42); }
'
assert_raw 42 '
#define OPT(x, ...) (x __VA_OPT__(+) __VA_ARGS__)
int main() { return OPT(10, 32); }
'
assert_raw 1 '
#define HAS_ARGS(...) (0 __VA_OPT__(+ 1))
int main() { return HAS_ARGS(x); }
'
assert_raw 0 '
#define HAS_ARGS(...) (0 __VA_OPT__(+ 1))
int main() { return HAS_ARGS(); }
'

# Stage 129: GCC case-range expressions `case LO ... HI:`
assert_raw 1 'int classify(int c) { switch(c){case 65 ... 90:return 1;case 97 ... 122:return 2;default:return 0;} } int main(){ return classify(77); }'
assert_raw 2 'int classify(int c) { switch(c){case 65 ... 90:return 1;case 97 ... 122:return 2;default:return 0;} } int main(){ return classify(122); }'
assert_raw 0 'int classify(int c) { switch(c){case 65 ... 90:return 1;case 97 ... 122:return 2;default:return 0;} } int main(){ return classify(33); }'
assert_raw 18 'int main(){ int x=0,i; for(i=1;i<=9;i++) switch(i){case 1 ... 3:x+=1;break;case 4 ... 6:x+=2;break;default:x+=3;break;} return x; }'
assert_raw 1 'int main(){ switch(5){case 1 ... 5: return 1; case 6 ... 10: return 2;} return 0; }'

# Stage 130: __builtin_choose_expr, _Static_assert no-message, static_assert alias
assert_raw 42 'int main() { return __builtin_choose_expr(1, 42, 0); }'
assert_raw 7  'int main() { return __builtin_choose_expr(0, 99, 7); }'
assert_raw 30 'int main() { int x=10,y=20; return __builtin_choose_expr(1, x+y, "bad"); }'
assert_raw 0  '_Static_assert(sizeof(int) == 4); int main() { return 0; }'
assert_raw 0  'static_assert(sizeof(int) == 4, "int is 4"); int main() { return 0; }'
assert_raw 0  'static_assert(1+1 == 2); int main() { return 0; }'
assert_raw 5  'int main() { int x = __builtin_choose_expr(sizeof(long) == 8, 5, "wrong"); return x; }'

# Stage 131: more GCC builtins (bswap16, *ll, ffs*, parity*) + hex literal fix
# 0x8000000000000000ul previously rounded to LONG_MAX in the tokenizer.
assert_raw 1  'int main() { unsigned long m=0x8000000000000000ul; return (m>>63)==1; }'
assert_raw 63 'int main() { return __builtin_clzll(1ul); }'
assert_raw 63 'int main() { return __builtin_clzl(1ul); }'
assert_raw 31 'int main() { return __builtin_clz(1u); }'
assert_raw 3  'int main() { return __builtin_ctzll(8ul); }'
assert_raw 3  'int main() { return __builtin_popcountll(7ul); }'
assert_raw 4  'int main() { return __builtin_ffs(8); }'
assert_raw 0  'int main() { return __builtin_ffs(0); }'
assert_raw 1  'int main() { return __builtin_parity(7); }'
assert_raw 0  'int main() { return __builtin_parity(15); }'
assert_raw 18 'int main() { return (int)(__builtin_bswap16(0x1234) & 0xff); }'  # 0x12 = 18

# Stage 132: __thread and thread_local keyword aliases (treated as static).
assert_raw 5 '__thread int x = 5; int main() { return x; }'
assert_raw 7 'thread_local int x = 7; int main() { return x; }'
assert_raw 12 '__thread int a = 5; thread_local int b = 7; int main() { return a + b; }'

# Stage 133: __attribute__((packed)) and __attribute__((aligned(N))) on structs.
assert_raw 12 'struct A { char a; int b; char c; }; int main() { return (int)sizeof(struct A); }'
assert_raw 6  'struct __attribute__((packed)) A { char a; int b; char c; }; int main() { return (int)sizeof(struct A); }'
assert_raw 6  'struct A { char a; int b; char c; } __attribute__((packed)); int main() { return (int)sizeof(struct A); }'
assert_raw 1  'struct __attribute__((packed)) A { char a; int b; char c; }; int main() { return _Alignof(struct A); }'
assert_raw 16 'struct __attribute__((aligned(16))) A { char a; }; int main() { return (int)sizeof(struct A); }'
assert_raw 16 'struct A { char a; } __attribute__((aligned(16))); int main() { return _Alignof(struct A); }'
assert_raw 18 'struct __attribute__((packed)) S { char a; int b; char c; }; int main() { struct S s; s.a=1; s.b=12; s.c=5; return s.a+s.b+s.c; }'

# Stage 134: _Alignas(N) on variables and #pragma pack
assert_raw 0 '_Alignas(64) int g; int main() { return (int)((long)&g % 64); }'
assert_raw 0 '__attribute__((aligned(32))) int g; int main() { return (int)((long)&g % 32); }'
assert_raw 0 'int main() { _Alignas(16) char buf[5]; return (int)((long)buf % 16); }'
assert_raw 5 '
#pragma pack(1)
struct S { char a; int b; };
int main() { return (int)sizeof(struct S); }
'
assert_raw 13 '
#pragma pack(push,1)
struct A { char a; int b; };
#pragma pack(pop)
struct B { char a; int b; };
int main() { return (int)sizeof(struct A) + (int)sizeof(struct B); }  /* 5+8 */
'

# Stage 135: K&R-style function declarations (already supported, regression tests).
assert_raw 7  'int kr_add(a, b) int a; int b; { return a + b; } int main() { return kr_add(3, 4); }'
assert_raw 17 'int kr_func(a, b) long a; int b; { return (int)a + b; } int main() { return kr_func(10L, 7); }'
assert_raw 6  'int kr_p(a, b) char *a; int b; { return *a + b; } int main() { char buf[2]; buf[0]=1; buf[1]=0; return kr_p(buf, 5); }'

# --help prints help and exits 0.
if out=$("$AICC" --help 2>&1) \
    && echo "$out" | grep -q "USAGE" \
    && echo "$out" | grep -q "DIAGNOSTICS"; then
    echo "OK (cli): --help prints help with exit 0"
    pass=$((pass+1))
else
    echo "FAIL (cli): --help prints help with exit 0"
    fail=$((fail+1))
fi

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
