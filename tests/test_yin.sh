#!/bin/sh
set -eu
output="$(printf 'Y++\n26\n' | ./ylang++ examples/yin.ysrpp)"
printf '%s\n' "$output" | grep -q 'Enter your name: Hello, Y++'
printf '%s\n' "$output" | grep -q 'Age: 26'
echo "Y++ yin prompt and plain input: ok"
