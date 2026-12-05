#!/bin/sh
set -eu
output="$(./ylang++ tests/classes.ysrpp)"
expected="$(printf '15\n15\n11\nobject')"
if [ "$output" != "$expected" ]; then
    printf 'unexpected class test output:\n%s\n' "$output" >&2
    exit 1
fi
echo "Y++ classes, constructors, methods and inheritance: ok"
