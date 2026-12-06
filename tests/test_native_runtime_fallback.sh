#!/bin/sh
set -eu

expected="$(./ylang++ examples/hello.ysrpp)"
./gy++ examples/hello.ysrpp -o build/native-runtime-fallback
actual="$(./build/native-runtime-fallback)"
if [ "$actual" != "$expected" ]; then
    printf 'runtime fallback output differs from ylang++\nexpected:\n%s\nactual:\n%s\n' "$expected" "$actual" >&2
    exit 1
fi
echo "LLVM runtime compatibility fallback: ok"
