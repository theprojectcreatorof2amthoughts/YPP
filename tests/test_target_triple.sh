#!/bin/sh
set -eu

mkdir -p build
wrapper="build/clang-target-wrapper.sh"
capture="build/gypp-target-check.ll"
log="build/gypp-target-check.log"
cat > "$wrapper" <<'SH'
#!/bin/sh
if [ "$1" = "-dumpmachine" ]; then
    exec clang++ -dumpmachine
fi
for arg do
    case "$arg" in
        *.gypp.ll) cp "$arg" "$GYPP_CAPTURE_IR" ;;
    esac
done
exec clang++ "$@"
SH
chmod +x "$wrapper"

expected=$(clang++ -dumpmachine)
if [ -z "$expected" ]; then
    echo "clang++ -dumpmachine returned an empty target triple" >&2
    exit 1
fi

LLVM_CLANGXX="$wrapper" GYPP_CAPTURE_IR="$capture" \
    ./gy++ tests/native/hello.ysrpp -O2 -o build/target-triple-native >"$log" 2>&1
grep -Fqx "target triple = \"$expected\"" "$capture"
if grep -F "overriding the module target triple" "$log" >/dev/null; then
    cat "$log" >&2
    echo "gy++ emitted a target-triple override warning" >&2
    exit 1
fi
./build/target-triple-native | grep -q 'native-ypp-ok'

# The runtime compatibility IR path must carry the same explicit target.
LLVM_CLANGXX="$wrapper" GYPP_CAPTURE_IR="$capture" \
    ./gy++ examples/hello.ysrpp -O2 -o build/target-triple-fallback >"$log" 2>&1
grep -Fqx "target triple = \"$expected\"" "$capture"
if grep -F "overriding the module target triple" "$log" >/dev/null; then
    cat "$log" >&2
    echo "runtime fallback emitted a target-triple override warning" >&2
    exit 1
fi
./build/target-triple-fallback > build/target-triple-fallback.out
./ylang++ examples/hello.ysrpp > build/target-triple-interpreted.out
diff -u build/target-triple-interpreted.out build/target-triple-fallback.out

echo "LLVM target triple matches the selected Clang target: $expected"
