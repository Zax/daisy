#!/bin/bash
# The arm64 path against the x86-64 path: each test program is converted twice (tools/build.py --arch x86_64 and
# --arch arm64), both run, and their output must be the same text. A native build of the test's C source is the third
# answer, made without DAISY at all. Run on an Apple silicon Mac with Rosetta (the x86-64 build runs under it).
#   diff.sh <dir with the 32-bit .exe files from build.sh> [work dir] [dir with the 64-bit .exe files]
# With the third argument, each 64-bit program is converted by tools/daisy64.py for both arches (the whole 64-bit
# runtime), and both must print the same; con64 must also print what the native build does.
# Every run has a time limit; a program that hangs counts as a failure.
# Programs named win* open a window and use the GPU: they are left out unless WINDOWED=1 (a Mac with a display).
# NORUN=1 converts everything and runs nothing (a build-only check on a headless Mac).
set -u
cd "$(dirname "$0")"; T=$(pwd); R=$(cd ../.. && pwd)
EXES=${1:?usage: diff.sh <exe dir> [work dir]}; W=${2:-$T/work}; mkdir -p "$W"
PY=${PYTHON:-python3}
LIMIT=${LIMIT:-30}
run() { (cd "$1" && perl -e "alarm $LIMIT; exec @ARGV" "./$2" > out.txt 2> err.txt); echo $?; }
fail=0; n=0
skip() { case "$1" in win*) [ "${WINDOWED:-0}" = 1 ] && return 1; echo "skip $1: opens a window (WINDOWED=1 on a Mac with a display)"; return 0;; esac; return 1; }
clang -O1 -w -o "$W/oracle" "$T/con32.c" && "$W/oracle" > "$W/oracle.txt" || { echo "FAIL the native oracle did not build or run"; exit 1; }
for exe in "$EXES"/*.exe; do
    name=$(basename "$exe" .exe); skip "$name" && continue; n=$((n + 1))
    mkdir -p "$W/g/$name"; cp "$exe" "$W/g/$name/"
    for a in x86_64 arm64; do
        o="$W/$a/$name"; rm -rf "$o"; mkdir -p "$o/data"; cp "$exe" "$o/data/"
        unset DAISY_GUI32; case "$name" in wingui*) export DAISY_GUI32=1;; esac   # the same exe, full 32-bit window layer
        $PY -I "$R/tools/build.py" "$W/g/$name" "$o" "$name.exe" --arch $a > "$o/build.log" 2>&1 || { echo "FAIL $name: the $a build failed (see $o/build.log)"; fail=1; continue 2; }
        [ "${NORUN:-0}" = 1 ] && { echo "built $name ($a): $o/$name"; continue; }
        rc=$(run "$o" "$name")
        [ "$rc" = 0 ] || { echo "FAIL $name: the $a build exited with $rc"; tail -5 "$o/err.txt"; fail=1; }
    done
    [ "${NORUN:-0}" = 1 ] && continue
    if ! diff -u "$W/x86_64/$name/out.txt" "$W/arm64/$name/out.txt" > "$W/$name.diff"; then
        echo "FAIL $name: arm64 and x86-64 print different text ($W/$name.diff)"; head -20 "$W/$name.diff"; fail=1
    elif [ "${name%%_*}" = con32 ] && ! diff -q "$W/oracle.txt" "$W/arm64/$name/out.txt" > /dev/null; then
        echo "FAIL $name: both paths agree but differ from the native build"; diff "$W/oracle.txt" "$W/arm64/$name/out.txt" | head; fail=1
    else
        echo "ok   $name: $(wc -l < "$W/arm64/$name/out.txt" | tr -d ' ') lines, the same on x86-64 and arm64"
    fi
done
# the 64-bit tests: converted by tools/daisy64.py for both arches with the whole 64-bit runtime, both run
if [ -n "${3:-}" ]; then
    mkdir -p "$W/sys64" "$W/data64"
    export DAISY_SYS=${DAISY_SYS:-$W/sys64} DAISY_DATA=${DAISY_DATA:-$W/data64}
    for exe in "$3"/*.exe; do
        name=$(basename "$exe" .exe); skip "$name" && continue; n=$((n + 1)); mkdir -p "$W/g64/$name"; cp "$exe" "$W/g64/$name/"
        for a in x86_64 arm64; do
            o="$W/w64_$a/$name"; rm -rf "$o"
            DAISY_OUT="$o" $PY -I "$R/tools/daisy64.py" "$W/g64/$name" "$name.exe" "$name" --arch $a > "$W/w64_$a.$name.log" 2>&1 || { echo "FAIL $name: the $a build failed (see $W/w64_$a.$name.log)"; fail=1; continue 2; }
            [ "${NORUN:-0}" = 1 ] && { echo "built $name ($a): $o/bin"; continue; }
            rc=$(run "$o" bin)
            [ "$rc" = 0 ] || { echo "FAIL $name: the $a build exited with $rc"; tail -5 "$o/err.txt"; fail=1; }
        done
        [ "${NORUN:-0}" = 1 ] && continue
        ex="$R/tests/arm64/$name.expect"
        if [ -f "$ex" ]; then   # a program with the output Windows gives: each path must print exactly that
            for a in x86_64 arm64; do
                if diff -q "$ex" "$W/w64_$a/$name/out.txt" > /dev/null; then echo "ok   $name ($a): prints what Windows does"
                else echo "FAIL $name ($a): differs from $name.expect:"; diff "$ex" "$W/w64_$a/$name/out.txt" | head -5; fail=1; fi
            done
            continue
        fi
        if ! diff -u "$W/w64_x86_64/$name/out.txt" "$W/w64_arm64/$name/out.txt" > "$W/$name.diff"; then
            echo "FAIL $name: arm64 and x86-64 print different text ($W/$name.diff)"; head -20 "$W/$name.diff"; fail=1
        elif [ "$name" = con64 ] && ! diff -q "$W/oracle.txt" "$W/w64_arm64/$name/out.txt" > /dev/null; then
            echo "FAIL $name: both paths agree but differ from the native build"; fail=1
        else
            echo "ok   $name: $(wc -l < "$W/w64_arm64/$name/out.txt" | tr -d ' ') lines, the same on x86-64 and arm64 (64-bit runtime)"
        fi
    done
fi
[ "${NORUN:-0}" = 1 ] && { [ $fail = 0 ] && echo "BUILT $n programs" || echo "FAILED"; exit $fail; }
# the negative control: a deliberately wrong arm64 output must be caught by the same comparison
cp "$W/arm64/con32_sse/out.txt" "$W/control.txt" 2>/dev/null && sed -i '' 's/^fib 55/fib 56/' "$W/control.txt" && \
    if diff -q "$W/x86_64/con32_sse/out.txt" "$W/control.txt" > /dev/null; then echo "FAIL the control was not caught"; fail=1; else echo "ok   control: a changed line is caught"; fi
[ $fail = 0 ] && echo "PASS $n programs" || echo "FAILED"
exit $fail
