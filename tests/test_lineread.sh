#!/bin/sh
set -eu
output="$(printf '26\n' | ./ylang++ examples/lineread.ysrpp)"
printf '%s\n' "$output" | grep -q 'Captured age: 26'
echo "Y++ lineread capture: ok"
