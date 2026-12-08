#!/bin/sh
set -eu
archive="$HOME/.y++/runtime/libypp_runtime.a"
[ -f "$archive" ] || { echo "persistent Y++ runtime was not installed" >&2; exit 1; }
[ -f build/libypp_runtime.a ] || { echo "build runtime archive is missing" >&2; exit 1; }
cmp build/libypp_runtime.a "$archive"
backup="build/libypp_runtime.a.test-backup"
restore() { if [ -f "$backup" ]; then mv "$backup" build/libypp_runtime.a; fi; }
trap restore EXIT INT TERM
mv build/libypp_runtime.a "$backup"
./gy++ examples/hello.ysrpp -o build/runtime-home-fallback
./build/runtime-home-fallback > build/runtime-home-fallback.txt
./ylang++ examples/hello.ysrpp > build/runtime-expected.txt
diff -u build/runtime-expected.txt build/runtime-home-fallback.txt
restore
trap - EXIT INT TERM
make clean
[ -f "$archive" ] || { echo "make clean removed the installed Y++ runtime" >&2; exit 1; }
echo "Y++ persistent runtime installation and clean test: ok"
