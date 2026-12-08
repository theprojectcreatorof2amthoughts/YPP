#!/bin/sh
set -eu

mkdir -p build
source_file="build/unused-variable-warning.ysrpp"
object_file="build/unused-variable-warning.ysro"
warning_output="build/unused-variable-warning.txt"
quiet_output="build/unused-variable-quiet.txt"

cat > "$source_file" <<'YPP'
!#entryuse <inout>
dodef main() {
    stash unused_value = 10;
    stash used_value = 20;
    ytd::yout || used_value || finl;
    stat 0;
}
YPP

./gy++ -c "$source_file" -o "$object_file" >"$quiet_output" 2>&1
if grep -F "unused variable 'unused_value'" "$quiet_output" >/dev/null; then
    echo "unused-variable warning appeared without --xx-warn-all" >&2
    exit 1
fi

./gy++ --xx-warn-all -c "$source_file" -o "$object_file" >"$warning_output" 2>&1
grep -F "$source_file:2:11: warning: unused variable 'unused_value'" "$warning_output" >/dev/null
if grep -F "unused variable 'used_value'" "$warning_output" >/dev/null; then
    echo "used variable was incorrectly reported as unused" >&2
    exit 1
fi

echo "unused variable warnings: ok"
