#!/usr/bin/env python3
"""cbargs.py: floating point arguments of a callback the program gives the 64-bit runtime (arm64).

arm64 numbers integer and floating point arguments separately (x0-x7, d0-d7); Windows x64 gives each argument a
position (rcx/xmm0, rdx/xmm1, ...). tools/a64thunks.py reads which arguments of a callback parameter are floating
point, and w64/a64.h a64_cb_args moves the registers a native caller filled into the Windows positions. Both are
checked here, the second by calling a native function pointer of the same type and reading back the registers it got.
Run on an Apple silicon Mac:  cbargs.py <work dir>"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.dirname(os.path.dirname(HERE))
sys.dont_write_bytecode = True                   # no compiled copy of the tool left in the tree
sys.path.insert(0, os.path.join(R, 'tools'))
from a64thunks import fpmask, tokens  # noqa: E402

fails = 0


def arm(name, ok, got):
    global fails
    print(f'{"ok  " if ok else "FAIL"} {name}: {got}')
    fails += not ok


arm('a comparator has no floating point arguments', fpmask(tokens('int ( * f ) ( const void * , const void * )'), 'f') == 0,
    fpmask(tokens('int ( * f ) ( const void * , const void * )'), 'f'))
m = fpmask(tokens('WINAPI64 double ( * cb ) ( double a , int b , const float c , void * d , double * e , int64_t g , float h )'), 'cb')
arm('double, int, float, pointer, double *, int64, float: arguments 0, 2 and 6', m == 0b1000101, bin(m))

C = r'''
#include <stdio.h>
#include <string.h>
#include "a64.h"
/* what a native caller of this type puts in the registers: capture x0-x7 and d0-d7 as the slot entry does */
uint64_t gx[8], gd[8];                       /* global: the asm below names them */
__attribute__((naked)) static void grab(void) {
    __asm__("adrp x16, _gx@PAGE\n add x16, x16, _gx@PAGEOFF\n stp x0, x1, [x16]\n stp x2, x3, [x16, #16]\n"
            " stp x4, x5, [x16, #32]\n stp x6, x7, [x16, #48]\n adrp x16, _gd@PAGE\n add x16, x16, _gd@PAGEOFF\n"
            " stp d0, d1, [x16]\n stp d2, d3, [x16, #16]\n stp d4, d5, [x16, #32]\n stp d6, d7, [x16, #48]\n ret\n");
}
int main(void) {
    ((void (*)(double, int, float, void *, double *, int64_t, float, int))grab)(1.5, 7, 2.25f, (void *)0x1234, (double *)0x5678, -3, -0.5f, 9);
    for (unsigned mask = 0x45;; mask = 0) {          /* the real mask, then none: the control must come out wrong */
    uint64_t a[8]; a64_cb_args(mask, gx, gd, a);
    double d0; float f2, f6; memcpy(&d0, &a[0], 8); memcpy(&f2, &a[2], 4); memcpy(&f6, &a[6], 4);
    printf("%g %d %g %#llx %#llx %lld %g %d\n", d0, (int)a[1], f2, (unsigned long long)a[3], (unsigned long long)a[4], (long long)a[5], f6, (int)a[7]);
    if (!mask) break; }
    return 0;
}
'''
work = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else 'cbargs'); os.makedirs(work, exist_ok=True)
src, exe = os.path.join(work, 'cbargs.c'), os.path.join(work, 'cbargs')
open(src, 'w').write(C)
r = subprocess.run(['clang', '-arch', 'arm64', '-O1', '-Wno-everything', '-I', os.path.join(R, 'w64'), '-I', os.path.join(R, 'runtime', 'arm64'),
                    src, '-o', exe], capture_output=True, text=True, timeout=120)
if r.returncode:
    arm('the mapping test builds', False, r.stderr[-800:])
else:
    out = subprocess.run([exe], capture_output=True, text=True, timeout=30).stdout.strip().split('\n') + ['', '']
    want = '1.5 7 2.25 0x1234 0x5678 -3 -0.5 9'
    arm('a native call of that type lands in the Windows positions', out[0] == want, out[0])
    arm('control: without the mask the same call lands wrong', out[1] != want and out[1] != '', out[1])
print('PASS' if not fails else f'FAIL {fails}')
sys.exit(1 if fails else 0)
