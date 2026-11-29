# DAISY on arm64: native Apple silicon output

Today DAISY emits x86-64 code, so a converted app runs on Apple silicon only through Rosetta. This note is the plan
and the current state of native arm64 output. Status at the end.

## 1. The route: lift each basic block to C, compile with clang

The x86-64 path can re-emit most 32-bit instructions unchanged because the host CPU runs them. On arm64 every guest
instruction needs its meaning spelled out, so the rewriter's emitter is replaced by a lifter. Three routes were weighed:

| route | for | against |
|---|---|---|
| emit arm64 assembly directly | full control of registers | a register allocator, instruction selection and flag tricks written by hand; no optimizer |
| emit LLVM IR | the optimizer, exact types | IR is verbose to generate, version-sensitive (opaque pointers, intrinsics), hard to read when debugging |
| **emit C, compile with clang** | the same optimizer as IR; readable output; clang is already required (DAISY builds every app with it); `musttail` gives guaranteed tail calls | C's rules (aliasing, shifts) need care; compile time on big programs |

C was chosen. The output of `pe2mac/lift_a64.py` can be read next to the disassembly (each instruction is a comment
followed by its C), and the optimizer gets the same chance it would with hand-written IR.

**Discovery is shared.** The lifter imports the x86-64 rewriter's `PE` and `Rewriter` and runs the same `discover()`:
recursive descent, relocation candidates, Delphi tables, prologue scan. Both paths see exactly the same code, so a fix
to discovery helps both, and the two outputs can be compared instruction for instruction.

**One C function per basic block.** A block is `void B_<addr>(cpu_t *c)`. It loads the eight guest registers into C
locals, runs its instructions, stores them back and ends in a guaranteed tail call (`__attribute__((musttail))`):
to the next block for a direct branch, or to the dispatcher `a64_go` for a return or an indirect branch. A guest call is
a push of the return address and a jump, and a guest return is a pop and a dispatch, so the host stack never grows with
guest calls, recursion included. Inside a block the registers stay in arm64 registers; across blocks they go through
`cpu_t` (see 6 for the next step).

**Code addresses stay the original guest addresses.** A call pushes the original return address, vtables and callback
tables keep their values, `push offset func` pushes the original. Every indirect transfer looks its target up in the
block map (a hash table built at startup from each module's sorted map). There are no fixups, and code that inspects
its own return addresses (SEH, Delphi exception tables, `GetModuleHandleEx(FROM_ADDRESS)`) sees real addresses, which
is closer to Windows than the x86-64 path, where those are new code addresses.

**Flags are lazy.** A flag-setting instruction records `(op, result, a, b, carry-in)` in locals; a reader (`jcc`,
`setcc`, `cmovcc`, `adc`, `pushfd`) asks for one condition through `f_cond`. `op` is a compile-time constant at nearly
every reader, so clang folds `cmp eax, ebx; jl` into one signed compare. `inc`/`dec` keep CF by saving the previous
carry; shifts by zero leave the flags alone; `popfd`, `sahf`, `bt`, rotates and float compares write a raw flag word.
The rules come from the arm2x86 work in the other direction: the carry of `adc`/`sbb` is derived with the carry-in
(`res < a` is only valid for a two-input add), and every flag is computed at the operation's width.

## 2. Guest memory, the stack, x87/SSE, the native bridge

**The 4 GB window.** Measured on Apple silicon (macOS 26): an arm64 binary with a page zero smaller than 4 GB is killed
at exec, and with the normal page zero nothing can be mapped below 4 GB (`mmap` fixed fails, `mach_vm_allocate` fails).
The x86-64 path's identity mapping is impossible natively. So guest memory is a 4 GB window at `pe2_mem`, 4 GB aligned
(guest address `x` is host `pe2_mem + x`). Generated code addresses memory as `M + (uint32_t)addr`, which arm64 encodes
as one `ldr w, [xM, wA, uxtw]`, and 32-bit wraparound is exact. The first 64 KB of the window is inaccessible, so a null
pointer faults as on Windows. The layout inside the window is the x86-64 path's: modules from 0x01000000, stubs at
0x1f000000, the heap 0x20000000-0x9f000000.

**The runtime sees the same addresses.** `runtime/pe2.h` keeps its two macros: `P(x)` (guest to host) becomes
`pe2_mem + x`, and `A32(p)` (host to guest) stays a truncation for any pointer into the window, because the window is
4 GB aligned. The runtime already funnels guest pointers through these (about 940 `P()` uses), so it ports without
touching the Windows API code.

**Runtime statics stay guest-visible.** On x86-64 the runtime binary is linked at 0xa0000000, so a pointer to a static
(`&g_iob[1]`, `&g_argc`, a ctype table) can be handed to the program as is. arm64 binaries are always position
independent and `-image_base` is ignored, so instead the runtime's own image is aliased into the window at 0xa0000000
with `mach_vm_remap(copy = FALSE)`: the same physical pages at a second address. A write through either address is seen
through the other (measured). `A32()` maps an image pointer to its alias; any other pointer outside the window is
reported once per call site (`pe2_a32_bad`) rather than silently truncated.

**The stack.** The guest stack lives in the window (the TEB's stack, from the low heap). `esp` is an ordinary 32-bit
local; `push`/`pop` are a 4-byte store or load and an add, so a 16-bit push, `pop [esp+x]` and `push esp` keep their x86
meaning.

**x87** is a stack of 8 doubles with `top`, tags, control and status words. arm64 has no 80-bit type, so precision is
double (as MSVC itself uses with its default 53-bit precision control); `fld`/`fstp tbyte` convert to and from the 80-bit
memory format. Rounding follows the control word's RC field for `fistp` and `frndint`. Float compares set C0/C2/C3 for
`fnstsw ax; sahf`, and `fcomi` writes ZF/PF/CF directly. **SSE/SSE2** registers are 16-byte unions in `cpu_t`; scalar
and packed float, integer, shuffle, pack/unpack and conversion instructions are plain C on the lanes, which clang turns
into NEON where it can. Out-of-range float to int conversion gives 0x80000000 as on x86, not arm64's saturation.

**The native bridge.** Import address table entries point into the stub range (0x1f000000 + 16 x index), not at code.
When the dispatcher meets an address there it does what `glue.s`'s `_pe2_bridge` does: stores ecx for thiscall natives,
moves x87 or SSE arguments into the TEB for natives that take them, calls `pe2_dispatch(index, esp + 4)` (the arguments
in guest memory, read through the unchanged `uint32_t *a` convention), puts edx:eax and any float result back, pops the
return address and the stdcall bytes, and dispatches to the return address. Missing functions return 0 and keep the
stack right, as before.

**Native to guest.** `pe2_call_game` keeps its signature. It builds the call on the guest stack with a sentinel return
address and runs the dispatcher until a return reaches the sentinel, which ends the tail-call chain. A nested call (a
native the program called, calling back: a window procedure, a `qsort` comparator) runs below the program's current
`esp` and restores the caller's registers afterwards. Thread starts use the new thread's own stack. Each thread has its
own `cpu_t`.

**Threads and atomics.** `lock` instructions, `xchg` with memory, `xadd` and `cmpxchg`/`cmpxchg8b` use C11 atomics
(sequentially consistent); arm64's weaker memory order is otherwise not hidden. Lock-free code that relies on x86 store
ordering without `lock` needs barriers: see 6.

## 3. What in runtime/ is portable

Measured by compiling every file with `-target arm64-apple-macos13` (before any change, only two errors):

- **Portable as is**: every Windows API file (k32, files, threads, sync, user32/gui32, GDI, Direct3D 9, DirectDraw,
  OpenGL, DirectSound, XAudio2, Steam, the C runtime). They see guest memory through `P()`/`A32()`.
- **x86-only, replaced**: `glue.s` (by `runtime/arm64/glue.c`), the crash handler's register dump (`loader.c`, now per
  architecture), the "host code below 4 GB" check, and the low-memory reservations (`pe2_claim`, the heap scan in
  `lowheap.c`), which the window replaces.
- **Adjusted for the window**: "is this pointer in low memory" tests that compared with 4 GB (`w32heap.h`,
  `steam32.c`, `w32glue.m`'s `w32_low`).
- **Still to review**: `w32glue.m`'s `is_guest` (it mixes host text addresses and guest addresses), the 15 places that
  cast a guest address to a pointer without `P()`, and `long double` callers (arm64's `long double` is `double`).

## 4. Building

```sh
python3 tools/build.py <game folder> <output folder> <program.exe> --auto --arch arm64      # or universal
DAISY_ARCH=arm64 app/convert.sh <game>                                                     # the app's path
```

`--arch universal` lifts and links both and joins them with `lipo`. The default stays `x86_64` until the arm64 path is
proven on real programs. Each module's arm64 object is cached beside the x86-64 one (`<module>.a64.o`).

## 5. Checking it

`tests/arm64/build.sh` builds `con32.c` as a 32-bit Windows console program twice (SSE2 floating point, and x87 only).
`tests/arm64/diff.sh <exe dir>` converts each through both paths on an Apple silicon Mac, runs both (x86-64 under
Rosetta), and requires identical output; `con32.c` built natively is the third answer, and a deliberately changed line
must be caught.

## 6. Next

1. **64-bit programs in the DAISY runtime.** The lifter's 64-bit mode exists (see Status); memory is easier than
   32-bit (a 64-bit program's pointers are host pointers, no window). What remains is the bridge: 64-bit natives are typed `ms_abi` C functions called directly by the program, and arm64 has no `ms_abi`, so
   each native needs a thunk that reads rcx/rdx/r8/r9/xmm0-3 and the stack by position and calls the C function with
   the arm64 convention. The `W64(dll, name, ret, args...)` declarations carry every prototype; a generator can parse
   them and emit the thunks at build time.
2. **An instruction certifier**, as `ops/risu` did for arm2x86: one instance of every instruction form a program uses,
   many register and flag states each, run natively on x86 and lifted on arm64, every register, flag and memory byte
   compared.
3. **Exceptions**: SEH dispatch from a hardware fault (the x86-64 path's crash handler walks the guest's SEH chain);
   on arm64 the fault happens in lifted code, so the guest state has to be recovered at the faulting block.
4. **Speed**: registers across blocks through `cpu_t` cost a load and store per block. Passing them as arguments
   with `preserve_none` keeps them in arm64 registers across tail calls; block merging and direct calls for
   functions that return normally would remove most dispatches.
5. **Self-modifying and run-time-made code** (Delphi window procedure thunks are handled by pattern, as on x86-64):
   anything else needs a fallback interpreter.
6. **Windowed and graphics programs**: the window layer and Direct3D 9 compile for arm64; they need the remaining
   pointer review above and a windowed test through `diff.sh`.

## Status

Run on an Apple silicon Mac (macOS 26.5), `tests/arm64/diff.sh <32-bit exes> <work> <dir with con64.exe>`:

```
ok   con32_sse: 29 lines, the same on x86-64 and arm64
ok   con32_x87: 29 lines, the same on x86-64 and arm64
ok   con64: 29 lines, the 64-bit lift on arm64 prints what the native build does
ok   control: a changed line is caught
PASS 3 programs
```

- **32-bit programs**: lifted and linked with the full DAISY runtime by `tools/build.py --arch arm64` into a native
  arm64 Mach-O; output identical to the x86-64 path (run under Rosetta) and to a native build of the source.
- **64-bit programs**: the lifter has a 64-bit mode (16 registers, 64-bit operations and flags, RIP-relative and gs:
  operands, 128-bit multiply and divide, `.pdata`-driven discovery). Proven with `tests/arm64/run64.c`, a small loader
  that maps the image at its base and supplies the test's C runtime functions in the x64 convention. DAISY's own 64-bit
  runtime is not yet built for arm64: its natives are `ms_abi` C functions called directly by the program, which needs
  the generated per-native thunks described in 6.1, plus `k32.c`, `seh.c` and `pro.c`'s x86 thread-state and `rdtsc`
  code. `tools/daisy64.py` refuses `--arch arm64` until then.
- **Not yet run**: windowed or graphics programs, real games, and lift coverage on large real 64-bit programs.
