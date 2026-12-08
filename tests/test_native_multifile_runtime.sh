#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

cat >"$tmp/main.ysrpp" <<'EOF'
!#entryuse <inout>
!#entryuse <extlib>
dodef main() {
    mainlp();
    stat 0;
}
EOF

cat >"$tmp/loop.ysrpp" <<'EOF'
!#entryuse <inout>
!#entryuse <extlib>
funemp mainlp() {
    num t = 5;
    lpdo (num u = 3; u <= t; u = u + 1) {
        ytd::yout || u || finl;
    };
}
EOF

"$root/gy++" --xx-warn-all --xx-warn-extra -O2 -c "$tmp/main.ysrpp" -o "$tmp/main.ysro"
"$root/gy++" --xx-warn-all --xx-warn-extra -O2 -c "$tmp/loop.ysrpp" -o "$tmp/loop.ysro"
"$root/gy++" --xx-warn-all --xx-warn-extra -O2 -o "$tmp/multifile" "$tmp/main.ysro" "$tmp/loop.ysro"
"$tmp/multifile" >"$tmp/output"
expected=$(printf '3\n4\n5')
test "$(cat "$tmp/output")" = "$expected"
echo "gy++ multi-file runtime objects: ok"
