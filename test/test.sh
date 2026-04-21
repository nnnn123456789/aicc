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

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
