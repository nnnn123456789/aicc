#!/bin/sh
# aicc integration tests. Each `assert <expected> <aicc-input>` compiles
# the input with aicc, links the resulting program, runs it and checks
# that the exit status matches <expected>.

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

# add/sub
assert 21 '5+20-4;'
assert 41 ' 12 + 34 - 5 ;'

# mul/div/paren
assert 47 '5+6*7;'
assert 15 '5*(9-6);'
assert 4  '(3+5)/2;'
assert 10 '(1+2)*3+1;'
assert 2  '100/10/5;'

# unary +/-
assert 10 '-10+20;'
assert 10 '- -10;'
assert 12 '-3*-4;'

# comparison / equality
assert 0 '0==1;'
assert 1 '42==42;'
assert 1 '0!=1;'
assert 0 '42!=42;'
assert 1 '0<1;'
assert 0 '1<1;'
assert 1 '1<=1;'
assert 1 '1>0;'
assert 1 '1>=1;'

# multiple statements — last value becomes exit status
assert 3 '1;2;3;'
assert 5 '1+2;3+4;2+3;'

# single-letter variables
assert 3 'a=3;a;'
assert 8 'a=3;z=5;a+z;'
assert 6 'a=b=3;a+b;'
assert 14 'a=3;b=5;c=a*b-1;c;'
assert 0 'a=1;a=0;a;'

# multi-character identifiers
assert 3 'foo=3;foo;'
assert 8 'foo=3;bar=5;foo+bar;'
assert 6 'x_1=2;x_2=3;x_1*x_2;'
assert 42 'the_answer=42;the_answer;'

# return statement
assert 7 'return 7;'
assert 3 'return 1+2;'
assert 5 'a=5;return a;'
assert 1 'return 1; return 2;'
assert 4 'a=1;a=a+1;return a*2;a=99;'

# blocks
assert 3 '{ 1; 2; return 3; }'
assert 5 '{ a=5; return a; }'
assert 55 '{ i=0; j=0; for(i=1;i<=10;i=i+1) j=j+i; return j; }'

# if / else
assert 3 'if (1) return 3; return 4;'
assert 4 'if (0) return 3; return 4;'
assert 2 'if (1==1) return 2; else return 3;'
assert 3 'if (1==2) return 2; else return 3;'
assert 5 'a=0; if (1) a=5; return a;'
assert 7 'a=7; if (0) a=1; else a=a; return a;'

# while
assert 10 'i=0; while (i<10) i=i+1; return i;'
assert 45 'i=0; s=0; while (i<10) { s=s+i; i=i+1; } return s;'

# for
assert 55 'j=0; for (i=1; i<=10; i=i+1) j=j+i; return j;'
assert 3 'for (;;) return 3; return 5;'

# nested
assert 10 'r=0; for (i=0;i<5;i=i+1) for (j=0;j<2;j=j+1) r=r+1; return r;'
assert 2 'if (1) if (1) return 2; else return 3; return 4;'

# pointers: read and write through &, *
assert 3 'x=3; y=&x; return *y;'
assert 5 'x=3; y=&x; *y=5; return x;'
assert 3 'x=3; y=&x; z=&y; return **z;'
assert 9 'x=3; y=&x; z=&y; **z=9; return x;'

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
