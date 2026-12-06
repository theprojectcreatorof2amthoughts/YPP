#!/bin/sh
set -eu
mkdir -p build
log=build/entry-validation.log
if ./gy++ -c tests/missing_entry_header.ysrpp -o build/missing-entry.ysro >"$log" 2>&1; then
    echo "gy++ accepted ytd::yout without !#entryuse <inout>" >&2
    exit 1
fi
cat "$log"
grep -q "tests/missing_entry_header.hlypp:2: error: ytd::yout requires !#entryuse <inout>" "$log"
grep -q "|     ytd::yout ||" "$log"
grep -q "|     \^" "$log"
./gy++ -c tests/enabled_entry_header.ysrpp -o build/enabled-entry.ysro
test -f build/enabled-entry.ysro
echo "compile-time entry dependency validation: ok"
