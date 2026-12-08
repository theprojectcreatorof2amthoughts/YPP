#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

cat >"$tmp/numeric-types.ysrpp" <<'EOF'
!#entryuse <inout>
!#entryuse <extlib>
dodef main() {
    num count = 3;
    dec ratio = 2.5;
    ytd::yout || count || finl;
    ytd::yout || ratio || finl;
    lpdo (num index = 1; index < 4; index = index + 1) {
        ytd::yout || index || finl;
    };
    stat 0;
}
EOF
expected=$(printf '3\n2.5\n1\n2\n3')
"$root/ylang++" "$tmp/numeric-types.ysrpp" >"$tmp/interpreter.out"
test "$(cat "$tmp/interpreter.out")" = "$expected"
"$root/gy++" "$tmp/numeric-types.ysrpp" -o "$tmp/numeric-types-native"
"$tmp/numeric-types-native" >"$tmp/native.out"
test "$(cat "$tmp/native.out")" = "$expected"

cat >"$tmp/decimal-loop.ysrpp" <<'EOF'
!#entryuse <inout>
!#entryuse <extlib>
dodef main() {
    lpdo (dec value = 0.5; value < 2.0; value = value + 0.5) {
        ytd::yout || value || finl;
    };
    stat 0;
}
EOF
decimal_expected=$(printf '0.5\n1\n1.5')
"$root/ylang++" "$tmp/decimal-loop.ysrpp" >"$tmp/decimal-interpreter.out"
test "$(cat "$tmp/decimal-interpreter.out")" = "$decimal_expected"
"$root/gy++" "$tmp/decimal-loop.ysrpp" -o "$tmp/decimal-native"
"$tmp/decimal-native" >"$tmp/decimal-native.out"
test "$(cat "$tmp/decimal-native.out")" = "$decimal_expected"

echo "Y++ num/dec declarations (interpreter and gy++): ok"
