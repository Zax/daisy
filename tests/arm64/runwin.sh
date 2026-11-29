#!/bin/bash
# Run the windowed tests that `NORUN=1 WINDOWED=1 diff.sh` built (on a headless Mac) and compare them, without
# building anything. Run on an Apple silicon Mac with a display and Rosetta: each test opens a window for about a
# second, draws with GDI and Direct3D 9, and quits by itself.
#   runwin.sh <the work dir diff.sh used>
set -u
W=${1:?usage: runwin.sh <work dir>}; LIMIT=${LIMIT:-60}; fail=0; n=0
run() { (cd "$1" && perl -e "alarm $LIMIT; exec @ARGV" "./$2" > out.txt 2> err.txt); echo $?; }
for t in win32:win32 wingui32:wingui32 w64:win64; do
    kind=${t%%:*}; name=${t#*:}
    for a in x86_64 arm64; do
        if [ "$kind" = w64 ]; then d="$W/w64_$a/$name"; b=bin; else d="$W/$a/$name"; b=$name; fi
        [ -x "$d/$b" ] || { echo "FAIL $name: $d/$b was not built"; fail=1; continue 2; }
        rc=$(run "$d" "$b"); [ "$rc" = 0 ] || { echo "FAIL $name ($a) exited with $rc"; tail -5 "$d/err.txt"; fail=1; }
    done
    n=$((n + 1))
    if [ "$kind" = w64 ]; then x="$W/w64_x86_64/$name/out.txt"; y="$W/w64_arm64/$name/out.txt"; else x="$W/x86_64/$name/out.txt"; y="$W/arm64/$name/out.txt"; fi
    if diff -u "$x" "$y" > "$W/$name.diff"; then echo "ok   $name: $(wc -l < "$y" | tr -d ' ') lines, the same on x86-64 and arm64"; sed 's/^/       /' "$y"
    else echo "FAIL $name: arm64 and x86-64 print different text"; cat "$W/$name.diff"; fail=1; fi
done
[ $fail = 0 ] && echo "PASS $n windowed programs" || echo "FAILED"
exit $fail
