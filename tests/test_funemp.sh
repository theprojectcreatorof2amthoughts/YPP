#!/bin/sh
set -eu
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT

./ylang++ --check tests/funemp.ysrpp
output="$(./ylang++ tests/funemp.ysrpp)"
printf '%s\n' "$output" | grep -qx 'header-ok'
printf '%s\n' "$output" | grep -qx 'local-ok'

./gy++ tests/funemp.ysrpp -o build/funemp-native
native_output="$(./build/funemp-native)"
printf '%s\n' "$native_output" | grep -qx 'header-ok'
printf '%s\n' "$native_output" | grep -qx 'local-ok'

if ./ylang++ --check tests/invalid_funemp_return.ysrpp >"$tmp" 2>&1; then
    echo "expected a value return from funemp to fail" >&2
    exit 1
fi
grep -q "funemp functions cannot return a value" "$tmp"

if ./ylang++ --check tests/invalid_top_level_define.ysrpp >"$tmp" 2>&1; then
    echo "expected a file-scope define in .ysrpp to fail" >&2
    exit 1
fi
grep -q "define is only allowed" "$tmp"
