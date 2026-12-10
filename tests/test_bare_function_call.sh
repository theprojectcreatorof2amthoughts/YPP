#!/bin/sh
set -eu
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

cat > "$tmp/bare_call.ysrpp" <<'EOF'
!#entryuse <inout>
dodef main() {
    define helper() {
        ytd::yout || "bare-call-ok" || finl;
    };
    helper;
};
EOF

./ylang++ --check "$tmp/bare_call.ysrpp"
output="$(./ylang++ "$tmp/bare_call.ysrpp")"
printf '%s\n' "$output" | grep -qx 'bare-call-ok'

./gy++ "$tmp/bare_call.ysrpp" -o "$tmp/bare_call"
native_output="$("$tmp/bare_call")"
printf '%s\n' "$native_output" | grep -qx 'bare-call-ok'

echo "PASS: zero-argument functions can be called with or without parentheses"
