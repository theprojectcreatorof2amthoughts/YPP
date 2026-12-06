#!/bin/sh
set -eu

mkdir -p build
source_file="build/native-diagnostic-error.ysrpp"
output_file="build/native-diagnostic-output.txt"
cat > "$source_file" <<'YPP'
!#entryuse <inout>
!#libinc "not-supported-yet.hlypp"
YPP

if ./gy++ "$source_file" -o build/native-diagnostic-output >"$output_file" 2>&1; then
    echo "expected gy++ to reject the unsupported directive" >&2
    exit 1
fi

grep -F "$source_file:2:1: error: native LLVM backend currently supports only !#entryuse <inout>" "$output_file" >/dev/null
grep -F '2 | !#libinc "not-supported-yet.hlypp"' "$output_file" >/dev/null
grep -F '| ^~~~~~~' "$output_file" >/dev/null
echo "native source diagnostics: ok"
