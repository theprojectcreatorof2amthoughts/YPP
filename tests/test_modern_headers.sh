#!/bin/sh
set -eu
output="$(./ylang++ tests/modern_headers.ysrpp)"
expected="$(printf '9\n5\nyes\n3\n32\n9\n3\nY++')"
if [ "$output" != "$expected" ]; then
    printf 'unexpected modern header output:\n%s\n' "$output" >&2
    exit 1
fi
./gy++ tests/modern_headers.ysrpp -o build/modern-headers
native_output="$(./build/modern-headers)"
if [ "$native_output" != "$expected" ]; then
    printf 'unexpected native modern header output:\n%s\n' "$native_output" >&2
    exit 1
fi
echo "modern .hlypp syntax, classes and LLVM runtime compatibility: ok"
