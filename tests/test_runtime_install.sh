#!/bin/sh
set -eu
tmp="build/runtime-install-test"
rm -rf "$tmp"
mkdir -p "$tmp"
trap 'rm -rf "$tmp"' EXIT INT TERM
make install DESTDIR="$tmp"
archive="$tmp/usr/ylib/runtime/libypp_runtime.a"
[ -f "$archive" ] || { echo "system Y++ runtime was not installed under /usr/ylib/runtime" >&2; exit 1; }
[ -x "$tmp/usr/bin/gy++" ] || { echo "gy++ was not installed" >&2; exit 1; }
[ -x "$tmp/usr/bin/ylang++" ] || { echo "ylang++ was not installed" >&2; exit 1; }
GYPP_RUNTIME_LIBRARY="$archive" "$tmp/usr/bin/gy++" examples/hello.ysrpp -o "$tmp/runtime-probe"
"$tmp/runtime-probe" > "$tmp/native.out"
./ylang++ examples/hello.ysrpp > "$tmp/expected.out"
diff -u "$tmp/expected.out" "$tmp/native.out"
echo "Y++ system runtime installation test: ok"
