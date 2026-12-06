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

color_log=build/undefined-name-color.log
if CLICOLOR_FORCE=1 ./gy++ tests/invalid_undefined_name.ysrpp -o "$output" >"$color_log" 2>&1; then
    echo "gy++ accepted an undefined name during color test" >&2
    exit 1
fi
escape="$(printf '\\033')"
grep -Fq "${escape}[1;36m" "$color_log"
grep -Fq "${escape}[1;31m" "$color_log"

if NO_COLOR=1 CLICOLOR_FORCE=1 ./gy++ tests/invalid_undefined_name.ysrpp -o "$output" >"$log" 2>&1; then
    echo "gy++ accepted an undefined name during NO_COLOR test" >&2
    exit 1
fi
if grep -Fq "${escape}[" "$log"; then
    echo "NO_COLOR did not disable diagnostic colors" >&2
    exit 1
fi
./gy++ tests/valid_forward_function.ysrpp -o build/valid-forward-function
actual="$(./build/valid-forward-function)"
test "$actual" = "forward declaration works"
echo "compile-time undefined-name validation: ok"
