#!/bin/sh
set -eu
output_file="$(mktemp)"
status=0
./ylang++ tests/ypp_identity.ysrpp >"$output_file" || status=$?
test "$status" -eq 23
grep -q '^Y++ stream output works$' "$output_file"
test "$(cat "$output_file")" = "$(printf 'Y++ stream output works\nno-final-newline')"
rm -f "$output_file"
echo "Y++ identity syntax: ok"
