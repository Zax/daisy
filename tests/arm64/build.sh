#!/bin/bash
# Build the 32-bit Windows console tests (an x86 toolchain that targets Windows: clang + lld-link + llvm-dlltool).
#   build.sh <outdir>   -> <outdir>/con32_sse.exe, con32_x87.exe
set -e
cd "$(dirname "$0")"; O=${1:-out}; mkdir -p "$O"
W=${LLVM_WIN:-/opt/homebrew/opt/llvm/bin}
printf 'LIBRARY msvcrt.dll\nEXPORTS\nprintf\nsprintf\nqsort\nmalloc\nfree\nstrlen\nstrcmp\nmemset\nmemcpy\n' > "$O/msvcrt.def"
printf 'LIBRARY kernel32.dll\nEXPORTS\nExitProcess@4\nGetTickCount@0\n' > "$O/kernel32.def"
"$W/llvm-dlltool" -m i386 -d "$O/msvcrt.def" -l "$O/msvcrt.lib"
"$W/llvm-dlltool" -m i386 -k -d "$O/kernel32.def" -l "$O/kernel32.lib"
for v in sse x87; do
  f=""; [ $v = x87 ] && f="-mno-sse -mno-sse2"
  "$W/clang" -target i686-pc-windows-msvc -O2 -fno-stack-protector -fno-builtin $f -c con32.c -o "$O/con32_$v.obj"
  "${LLD_LINK:-lld-link}" /nodefaultlib /subsystem:console /entry:mainCRTStartup /fixed:no /out:"$O/con32_$v.exe" "$O/con32_$v.obj" "$O/msvcrt.lib" "$O/kernel32.lib"
done
ls -la "$O"/*.exe
