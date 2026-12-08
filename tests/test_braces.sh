#!/bin/sh
set -eu
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

./ylang++ --check tests/braces.ysrpp
output="$(./ylang++ tests/braces.ysrpp)"
test "$output" = "3"

./gy++ tests/braces.ysrpp -o build/braces-native
native_output="$(./build/braces-native)"
test "$native_output" = "3"

check_rejected() {
    source="$1"
    message="$2"
    if ./ylang++ --check "$source" >"$tmp/check.log" 2>&1; then
        echo "expected $source to be rejected for invalid block syntax" >&2
        exit 1
    fi
    grep -q "$message" "$tmp/check.log"
}

check_rejected tests/invalid_unbraced_function.ysrpp "modern Y++ functions require braces"
check_rejected tests/invalid_unbraced_when.ysrpp "use braces instead of doit/done"
check_rejected tests/invalid_unbraced_loop.ysrpp "use braces instead of execute/done"
check_rejected tests/invalid_unbraced_header.ysrpp "modern Y++ functions require braces"
grep -q "invalid_unbraced_header.hlypp:1: error:" "$tmp/check.log"
grep -q "| define old_header_helper()" "$tmp/check.log"
grep -q "| *\\^" "$tmp/check.log"
./ylang++ --check tests/invalid_missing_function_semicolon.ysrpp
check_rejected tests/invalid_missing_when_semicolon.ysrpp "expected ';' after when block"

cat >"$tmp/nested-blocks.ysrpp" <<'EOF'
!#entryuse <inout>
dodef main() {
    when yes {
        ytd::yout || "nested-ok" || finl;
    };
    define helper() {
        when yes {
            ytd::yout || "helper-ok" || finl;
        };
    }
    helper();
    stat 0;
}
EOF
./ylang++ --check "$tmp/nested-blocks.ysrpp"
./gy++ "$tmp/nested-blocks.ysrpp" -o build/nested-blocks-native
native_nested_output="$(./build/nested-blocks-native)"
test "$native_nested_output" = "$(printf 'nested-ok\nhelper-ok')"

cat >"$tmp/missing-nested-semicolon.ysrpp" <<'EOF'
funemp main() {
    when yes {
        stat 0;
    }
}
EOF
if ./ylang++ --check "$tmp/missing-nested-semicolon.ysrpp" >"$tmp/missing-nested.log" 2>&1; then
    echo "accepted a nested function block without its required semicolon" >&2
    exit 1
fi
grep -q "expected ';' after when block inside a function" "$tmp/missing-nested.log"

cat >"$tmp/top-level-blocks.ysrpp" <<'EOF'
when yes {
    stash outside = 1;
}
EOF
./ylang++ --check "$tmp/top-level-blocks.ysrpp"

echo "Y++ function-scoped block semicolons: ok"
