#!/bin/sh
set -eu

GYPP_BIN="$1"
YLANG_BIN="$2"
mkdir -p build

expected="$("$YLANG_BIN" examples/hello.ysrpp)"
"$GYPP_BIN" examples/hello.ysrpp -o build/native-runtime-fallback
actual="$(./build/native-runtime-fallback)"
if [ "$actual" != "$expected" ]; then
    printf 'runtime fallback output differs from ylang++\nexpected:\n%s\nactual:\n%s\n' "$expected" "$actual" >&2
    exit 1
fi

compat_dir="build/native-import-compat"
mkdir -p "$compat_dir"
cat > "$compat_dir/main.ysrpp" <<'YPP'
!#entryuse <inout>
!#libinc "build/native-import-compat/module.hlypp"
!#adeq "build/native-import-compat/tool.yaq"
module_start()
tool_start()
YPP
cat > "$compat_dir/module.hlypp" <<'YPP'
stash module_state = "loaded"
define module_start()
    when module_state == "loaded" doit
        ytd::yout || "external-import-ok" || finl
    else
        ytd::yout || "external-import-failed" || finl
    done
    give yes
done
YPP
cat > "$compat_dir/tool.yaq" <<'YPP'
define tool_start()
    ytd::yout || "adeq-import-ok" || finl
    give yes
done
YPP

expected="$("$YLANG_BIN" "$compat_dir/main.ysrpp")"
"$GYPP_BIN" "$compat_dir/main.ysrpp" -o build/native-import-compat
actual="$(./build/native-import-compat)"
if [ "$actual" != "$expected" ]; then
    printf 'import fallback output differs from ylang++\nexpected:\n%s\nactual:\n%s\n' "$expected" "$actual" >&2
    exit 1
fi
echo "LLVM runtime compatibility fallback: ok"
