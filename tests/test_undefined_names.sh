#!/bin/sh
set -eu
mkdir -p build
log=build/undefined-name.log
output=build/undefined-name-must-not-exist
rm -f "$output"
if ./gy++ tests/invalid_undefined_name.ysrpp -o "$output" >"$log" 2>&1; then
    echo "gy++ accepted an undefined function name" >&2
    exit 1
fi
cat "$log"
grep -q "tests/invalid_undefined_name.ysrpp:5: error: use of undefined variable 'mainfunc'" "$log"
grep -q "|     mainfunc()" "$log"
grep -q "|     ^" "$log"
test ! -e "$output"
./gy++ tests/valid_forward_function.ysrpp -o build/valid-forward-function
actual="$(./build/valid-forward-function)"
test "$actual" = "forward declaration works"
echo "compile-time undefined-name validation: ok"
