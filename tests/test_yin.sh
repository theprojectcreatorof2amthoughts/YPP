#!/bin/sh
set -eu
output="$(printf 'Y++\n' | ./ylang++ examples/yin.ysrpp)"
printf '%s\n' "$output" | grep -q 'Enter your name: Hello, Y++'
echo "Y++ yin prompt/input: ok"
