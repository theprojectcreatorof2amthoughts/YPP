#!/bin/sh
set -eu
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

cat > "$tmp/bare_call.ysrpp" <<'EOF'
!#entryuse <inout>
dodef helper() {
    ytd::yout || "bare-call-ok" || finl;
};
dodef main() {
    helper;
};
EOF

./ylang++ --check "$tmp/bare_call.ysrpp"
output="$(./ylang++ "$tmp/bare_call.ysrpp")"
printf '%s\n' "$output" | grep -qx 'bare-call-ok'

./gy++ "$tmp/bare_call.ysrpp" -o "$tmp/bare_call"
native_output="$("$tmp/bare_call")"
printf '%s\n' "$native_output" | grep -qx 'bare-call-ok'

# A bare call may target a function defined in a separately compiled source unit.
cat > "$tmp/main.ysrpp" <<'EOF'
!#entryuse <inout>
dodef main() {
    mainlp;
};
EOF

cat > "$tmp/loop.ysrpp" <<'EOF'
!#entryuse <extlib>
!#entryuse <inout>
dodef mainlp() {
    num t = 8;
    lpdo (num u = 3; u < t; u = u + 1) {
        ytd::yout || u || finl;
    };
};
EOF

./gy++ "$tmp/main.ysrpp" -c -o "$tmp/main.ysro"
./gy++ "$tmp/loop.ysrpp" -c -o "$tmp/loop.ysro"
./gy++ "$tmp/main.ysro" "$tmp/loop.ysro" -o "$tmp/multi-file"
multi_output="$("$tmp/multi-file")"
printf '%s\n' "$multi_output" | grep -qx '3'
printf '%s\n' "$multi_output" | grep -qx '4'
printf '%s\n' "$multi_output" | grep -qx '5'
printf '%s\n' "$multi_output" | grep -qx '6'
printf '%s\n' "$multi_output" | grep -qx '7'

echo "PASS: zero-argument functions work locally and across separately compiled source files"
