#!/bin/sh
set -eu
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT

./ylang++ --check tests/braces.ysrpp
output="$(./ylang++ tests/braces.ysrpp)"
test "$output" = "3"

./gy++ tests/braces.ysrpp -o build/braces-native
native_output="$(./build/braces-native)"
test "$native_output" = "3"

check_rejected() {
    source="$1"
    message="$2"
    if ./ylang++ --check "$source" >"$tmp" 2>&1; then
        echo "expected $source to be rejected for invalid block syntax" >&2
        exit 1
    fi
    grep -q "$message" "$tmp"
}

check_rejected tests/invalid_unbraced_function.ysrpp "modern Y++ functions require braces"
check_rejected tests/invalid_unbraced_when.ysrpp "use braces instead of doit/done"
check_rejected tests/invalid_unbraced_loop.ysrpp "use braces instead of execute/done"
check_rejected tests/invalid_unbraced_header.ysrpp "modern Y++ functions require braces"
check_rejected tests/invalid_missing_function_semicolon.ysrpp "expected ';' after function body"
check_rejected tests/invalid_missing_when_semicolon.ysrpp "expected ';' after when block"
grep -q "invalid_unbraced_header.hlypp:1: error:" "$tmp"
grep -q "| define old_header_helper()" "$tmp"
grep -q "| *\\^" "$tmp"

echo "Y++ mandatory brace syntax: ok"
