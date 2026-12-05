#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
(
    cd "$tmp"
    "$root/ylang++" "$root/examples/ytd_entries.ysrpp" >stdout.txt 2>stderr.txt
    echo '--- ytd example stdout ---'; cat stdout.txt
    echo '--- ytd example stderr ---'; cat stderr.txt
    echo '--- created file ---'; ls -l main.txt 2>&1; cat main.txt 2>&1
    grep -q 'main.txt has been saved' stdout.txt
    grep -q 'This is an error message' stderr.txt
    test "$(cat main.txt)" = 'Saved from Y++'
)
cat >"$tmp/error.ysrpp" <<'EOF'
!#entryuse <err>
define main() {
    ytd::yerr || "failure";
    stat 1;
}
main();
EOF
set +e
"$root/ylang++" "$tmp/error.ysrpp" >"$tmp/status-out.txt" 2>"$tmp/status-err.txt"
status=$?
set -e
test "$status" -eq 1
grep -q '^failure$' "$tmp/status-err.txt"
echo "Y++ ytd entries (filsv, inout, err, explicit status): ok"

# lineread is a standalone capture construct; only the nested input stream is ytd::-qualified.
cat >"$tmp/lineread.ysrpp" <<'EOF'
!#entryuse <inout>
define main() {
    lineread(ytd::yin || "What is your name?: " || name;);
    ytd::yout || "Hello, " || name || finl;
    stat 0;
}
main();
EOF
printf 'Ada\n' | "$root/ylang++" "$tmp/lineread.ysrpp" >"$tmp/lineread-out.txt"
grep -q '^What is your name?: Hello, Ada$' "$tmp/lineread-out.txt"
