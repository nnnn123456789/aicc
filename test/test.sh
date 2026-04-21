#!/bin/sh
# aicc integration tests. Each `assert <expected> <body>` wraps the body
# in "{ ... }", compiles it with aicc, assembles/links the result with
# cc, runs the program and checks the exit status.

set -u

AICC=${AICC:-./aicc}
pass=0
fail=0

assert() {
    expected="$1"
    input="$2"

    wrapped="{ $input }"
    "$AICC" "$wrapped" > tmp.s || { echo "FAIL (aicc errored): $input"; fail=$((fail+1)); return; }
    cc -o tmp tmp.s || { echo "FAIL (link errored): $input"; fail=$((fail+1)); return; }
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

# integer literal
assert 0 '0;'
assert 42 '42;'
assert 255 '255;'

# add/sub/mul/div/paren/unary
assert 21 '5+20-4;'
assert 41 ' 12 + 34 - 5 ;'
assert 47 '5+6*7;'
assert 15 '5*(9-6);'
assert 4  '(3+5)/2;'
assert 10 '(1+2)*3+1;'
assert 2  '100/10/5;'
assert 10 '-10+20;'
assert 10 '- -10;'
assert 12 '-3*-4;'

# comparison / equality
assert 0 '0==1;'
assert 1 '42==42;'
assert 1 '0!=1;'
assert 1 '1<=1;'
assert 1 '1>=1;'

# multiple statements — last value is exit status
assert 3 '1;2;3;'

# local variables with int declarations
assert 3 'int a; a=3; return a;'
assert 8 'int a; int z; a=3; z=5; return a+z;'
assert 6 'int a; int b; a=b=3; return a+b;'
assert 14 'int a; int b; int c; a=3; b=5; c=a*b-1; return c;'
assert 0 'int a; a=1; a=0; return a;'
assert 42 'int the_answer; the_answer=42; return the_answer;'
assert 8 'int foo; int bar; foo=3; bar=5; return foo+bar;'

# initializer in declaration
assert 7 'int a=7; return a;'
assert 30 'int x=10, y=20; return x+y;'
assert 12 'int a=3, b=a*4; return b;'

# multi-decl with pointer
assert 5 'int x=3; int *p=&x; *p=5; return x;'

# return statement
assert 7 'return 7;'
assert 3 'return 1+2;'
assert 1 'return 1; return 2;'

# blocks
assert 3 '{ 1; 2; return 3; }'
assert 55 '{ int i; int j; i=0; j=0; for(i=1;i<=10;i=i+1) j=j+i; return j; }'

# if / else
assert 3 'if (1) return 3; return 4;'
assert 4 'if (0) return 3; return 4;'
assert 2 'if (1==1) return 2; else return 3;'
assert 3 'if (1==2) return 2; else return 3;'
assert 5 'int a=0; if (1) a=5; return a;'

# while / for
assert 10 'int i=0; while (i<10) i=i+1; return i;'
assert 45 'int i=0; int s=0; while (i<10) { s=s+i; i=i+1; } return s;'
assert 55 'int j=0; int i; for (i=1; i<=10; i=i+1) j=j+i; return j;'
assert 3 'for (;;) return 3; return 5;'
assert 10 'int r=0; int i; int j; for (i=0;i<5;i=i+1) for (j=0;j<2;j=j+1) r=r+1; return r;'
assert 2 'if (1) if (1) return 2; else return 3; return 4;'

# pointers
assert 3 'int x=3; int *y=&x; return *y;'
assert 5 'int x=3; int *y=&x; *y=5; return x;'
assert 3 'int x=3; int *y=&x; int **z=&y; return **z;'
assert 9 'int x=3; int *y=&x; int **z=&y; **z=9; return x;'

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
