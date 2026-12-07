#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
output=$("$root/ylang++" "$root/tests/math_entry.ysrpp")
printf '%s\n' "$output"
printf '%s\n' "$output" | grep -q '^5$'
printf '%s\n' "$output" | grep -q '^2$'
printf '%s\n' "$output" | grep -q '^10$'
printf '%s\n' "$output" | grep -q '^20$'
echo "Y++ math entry test: ok"
