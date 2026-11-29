#!/bin/bash
# Build the 32-bit Windows console tests (an x86 toolchain that targets Windows: clang + lld-link + llvm-dlltool).
#   build.sh <outdir>   -> <outdir>/con32_sse.exe, con32_x87.exe, con64.exe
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
# the same program as a 64-bit Windows program (the arm64 lifter's 64-bit mode)
printf 'LIBRARY kernel32.dll\nEXPORTS\nExitProcess\nGetTickCount\n' > "$O/kernel64.def"
"$W/llvm-dlltool" -m i386:x86-64 -d "$O/msvcrt.def" -l "$O/msvcrt64.lib"
"$W/llvm-dlltool" -m i386:x86-64 -d "$O/kernel64.def" -l "$O/kernel64.lib"
"$W/clang" -target x86_64-pc-windows-msvc -O2 -fno-stack-protector -fno-builtin -c con32.c -o "$O/con64.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /subsystem:console /entry:mainCRTStartup /out:"$O/con64.exe" "$O/con64.obj" "$O/msvcrt64.lib" "$O/kernel64.lib"
# the 64-bit runtime test: exceptions, longjmp, a thread, fibers, callbacks and floating point through natives
printf 'LIBRARY msvcrt.dll\nEXPORTS\nprintf\nsprintf\npow\natan2\nfloor\nqsort\n_setjmp\nlongjmp\n__C_specific_handler\n' > "$O/msvcrt_seh.def"
printf 'LIBRARY kernel32.dll\nEXPORTS\nRaiseException\nCreateThread\nWaitForSingleObject\nCloseHandle\nConvertThreadToFiber\nCreateFiber\nSwitchToFiber\nDeleteFiber\nExitProcess\n' > "$O/kernel_seh.def"
"$W/llvm-dlltool" -m i386:x86-64 -d "$O/msvcrt_seh.def" -l "$O/msvcrt_seh.lib"
"$W/llvm-dlltool" -m i386:x86-64 -d "$O/kernel_seh.def" -l "$O/kernel_seh.lib"
"$W/clang" -target x86_64-pc-windows-msvc -O2 -fno-stack-protector -fno-builtin -c seh64.c -o "$O/seh64.obj"
"${LLD_LINK:-lld-link}" /nodefaultlib /subsystem:console /entry:mainCRTStartup /out:"$O/seh64.exe" "$O/seh64.obj" "$O/msvcrt_seh.lib" "$O/kernel_seh.lib"
ls -la "$O"/*.exe
