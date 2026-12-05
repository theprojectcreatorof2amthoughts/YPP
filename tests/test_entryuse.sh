#!/bin/sh
set -eu
output="$(./ylang++ examples/entryuse.ysrpp)"
printf '%s\n' "$output" | grep -q '5! = 120'
printf '%s\n' "$output" | grep -q 'Reverse: ++Y'
echo "Y++ standard entry packages: ok"
