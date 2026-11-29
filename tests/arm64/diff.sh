#!/bin/bash
# The arm64 path against the x86-64 path: each test program is converted twice (tools/build.py --arch x86_64 and
# --arch arm64), both run, and their output must be the same text. A native build of the test's C source is the third
# answer, made without DAISY at all. Run on an Apple silicon Mac with Rosetta (the x86-64 build runs under it).
#   diff.sh <dir with the 32-bit .exe files from build.sh> [work dir] [dir with con64.exe]
# With the third argument, the 64-bit build of the same test is lifted too and run by run64.c (a small loader for the
# lifter's 64-bit mode; DAISY's own 64-bit runtime does not run on arm64 yet) and must print what the native build does.
# Every run has a time limit; a program that hangs counts as a failure.
set -u
cd "$(dirname "$0")"; T=$(pwd); R=$(cd ../.. && pwd)
EXES=${1:?usage: diff.sh <exe dir> [work dir]}; W=${2:-$T/work}; mkdir -p "$W"
PY=${PYTHON:-python3}
LIMIT=${LIMIT:-30}
run() { (cd "$1" && perl -e "alarm $LIMIT; exec @ARGV" "./$2" > out.txt 2> err.txt); echo $?; }
fail=0; n=0
clang -O1 -w -o "$W/oracle" "$T/con32.c" && "$W/oracle" > "$W/oracle.txt" || { echo "FAIL the native oracle did not build or run"; exit 1; }
for exe in "$EXES"/*.exe; do
    name=$(basename "$exe" .exe); n=$((n + 1))
    mkdir -p "$W/g/$name"; cp "$exe" "$W/g/$name/"
    for a in x86_64 arm64; do
        o="$W/$a/$name"; rm -rf "$o"; mkdir -p "$o/data"; cp "$exe" "$o/data/"
        $PY -I "$R/tools/build.py" "$W/g/$name" "$o" "$name.exe" --arch $a > "$o/build.log" 2>&1 || { echo "FAIL $name: the $a build failed (see $o/build.log)"; fail=1; continue 2; }
        rc=$(run "$o" "$name")
        [ "$rc" = 0 ] || { echo "FAIL $name: the $a build exited with $rc"; tail -5 "$o/err.txt"; fail=1; }
    done
    if ! diff -u "$W/x86_64/$name/out.txt" "$W/arm64/$name/out.txt" > "$W/$name.diff"; then
        echo "FAIL $name: arm64 and x86-64 print different text ($W/$name.diff)"; head -20 "$W/$name.diff"; fail=1
    elif [ "${name%%_*}" = con32 ] && ! diff -q "$W/oracle.txt" "$W/arm64/$name/out.txt" > /dev/null; then
        echo "FAIL $name: both paths agree but differ from the native build"; diff "$W/oracle.txt" "$W/arm64/$name/out.txt" | head; fail=1
    else
        echo "ok   $name: $(wc -l < "$W/arm64/$name/out.txt" | tr -d ' ') lines, the same on x86-64 and arm64"
    fi
done
# the 64-bit test: lifted, run by run64, compared with the native build
if [ -n "${3:-}" ]; then
    n=$((n + 1)); L="$W/lift64"; rm -rf "$L"
    if ! $PY -I "$R/pe2mac/lift_a64.py" "$3/con64.exe" g_con64 "$L" > "$W/lift64.log" 2>&1 || ! grep -q "unlifted instructions: 0" "$W/lift64.log"; then
        echo "FAIL con64: the lift failed or left instructions unlifted"; tail -5 "$W/lift64.log"; fail=1
    elif ! clang -target arm64-apple-macos13 -O2 -w -fno-strict-aliasing -I "$L" -I "$R/runtime/arm64" -I "$R/runtime" "$T/run64.c" "$L"/*.c -o "$W/run64" 2> "$W/run64.log"; then
        echo "FAIL con64: run64 did not build"; head -5 "$W/run64.log"; fail=1
    else
        (cd "$W" && perl -e "alarm $LIMIT; exec @ARGV" ./run64 "$3/con64.exe" > out64.txt 2> err64.txt); rc=$?
        if [ $rc != 0 ]; then echo "FAIL con64: exited with $rc"; tail -5 "$W/err64.txt"; fail=1
        elif ! diff -q "$W/oracle.txt" "$W/out64.txt" > /dev/null; then echo "FAIL con64: differs from the native build"; diff "$W/oracle.txt" "$W/out64.txt" | head; fail=1
        else echo "ok   con64: $(wc -l < "$W/out64.txt" | tr -d ' ') lines, the 64-bit lift on arm64 prints what the native build does"; fi
    fi
fi
# the negative control: a deliberately wrong arm64 output must be caught by the same comparison
cp "$W/arm64/con32_sse/out.txt" "$W/control.txt" 2>/dev/null && sed -i '' 's/^fib 55/fib 56/' "$W/control.txt" && \
    if diff -q "$W/x86_64/con32_sse/out.txt" "$W/control.txt" > /dev/null; then echo "FAIL the control was not caught"; fail=1; else echo "ok   control: a changed line is caught"; fi
[ $fail = 0 ] && echo "PASS $n programs" || echo "FAILED"
exit $fail
