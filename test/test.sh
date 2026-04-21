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

    "$AICC" "$input" > tmp.s || { echo "FAIL (aicc errored): $input"; fail=$((fail+1)); return; }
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

assert 0 0
assert 42 42
assert 123 123
assert 255 255
assert 21 "5+20-4"
assert 41 " 12 + 34 - 5 "
assert 100 "50+50"
assert 0 "10-10"
assert 47 "5+6*7"
assert 15 "5*(9-6)"
assert 4  "(3+5)/2"
assert 10 "(1+2)*3+1"
assert 2  "100/10/5"
assert 10 "-10+20"
assert 10 "- -10"
assert 10 "- - +10"
assert 12 "-3*-4"
assert 12 "-(3+5)+20"
assert 0 "0==1"
assert 1 "42==42"
assert 1 "0!=1"
assert 0 "42!=42"
assert 1 "0<1"
assert 0 "1<1"
assert 0 "2<1"
assert 1 "0<=1"
assert 1 "1<=1"
assert 0 "2<=1"
assert 1 "1>0"
assert 0 "1>1"
assert 0 "1>2"
assert 1 "1>=0"
assert 1 "1>=1"
assert 0 "1>=2"
assert 2 "(3==3)+(4<5)"

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
