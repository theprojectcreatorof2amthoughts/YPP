#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

cat >"$tmp/timeo.ysrpp" <<'EOF'
!#entryuse <timeo>
!#entryuse <inout>

funemp pausebriefly() {
    ytd::yout || "before" || finl;
    ytd::timeo || 1;
    ytd::yout || "after" || finl;
};

dodef main() {
    pausebriefly();
    stat 0;
};
EOF

start=$(date +%s)
"$root/ylang++" "$tmp/timeo.ysrpp" >"$tmp/interpreter.out"
elapsed=$(($(date +%s) - start))
test "$elapsed" -ge 1
test "$(cat "$tmp/interpreter.out")" = "$(printf 'before\nafter')"

start=$(date +%s)
"$root/gy++" "$tmp/timeo.ysrpp" -o "$tmp/timeo-native"
"$tmp/timeo-native" >"$tmp/native.out"
elapsed=$(($(date +%s) - start))
test "$elapsed" -ge 1
test "$(cat "$tmp/native.out")" = "$(printf 'before\nafter')"

cat >"$tmp/missing-entry.ysrpp" <<'EOF'
dodef main() {
    ytd::timeo || 0.01;
};
EOF
if "$root/gy++" -c "$tmp/missing-entry.ysrpp" -o "$tmp/missing.ysro" >"$tmp/missing.log" 2>&1; then
    echo "gy++ accepted ytd::timeo without !#entryuse <timeo>" >&2
    exit 1
fi
grep -q "ytd::timeo requires !#entryuse <timeo>" "$tmp/missing.log"

cat >"$tmp/negative.ysrpp" <<'EOF'
!#entryuse <timeo>
dodef main() {
    ytd::timeo || -1;
};
EOF
if "$root/ylang++" "$tmp/negative.ysrpp" >"$tmp/negative.out" 2>"$tmp/negative.log"; then
    echo "Y++ accepted a negative timeo duration" >&2
    exit 1
fi
grep -q "duration from 0 to 86400 seconds" "$tmp/negative.log"
echo "Y++ timeo entry (interpreter, gy++, entry validation, duration validation): ok"
