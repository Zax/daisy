# Native <-> rewritten-code glue. Rewritten code: r15 = TEB, r10/r11 scratch, 32-bit stack
# below 4 GB. r13 holds the native stack pointer while game code runs.
.intel_syntax noprefix
.text

# uint64_t pe2_call_game(uint64_t newaddr, const uint32_t *args, uint32_t nargs,
#                        uint64_t stacktop, uint64_t ecx, uint64_t teb)          returns edx:eax
.globl _pe2_call_game
_pe2_call_game:
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 8
    mov r13, rsp
    mov r15, r9
    mov r12, rdi
    mov rsp, rcx
    mov eax, edx
1:  test eax, eax
    jz 2f
    dec eax
    mov r11d, dword ptr [rsi + rax*4]
    lea esp, [esp - 4]
    mov dword ptr [esp], r11d
    jmp 1b
2:  lea r11, [rip + 3f]
    lea esp, [esp - 4]
    mov dword ptr [esp], r11d
    # record {native rsp, game esp} in the TEB call chain (TEB+0x1000: count, entries of 16 bytes at +0x1008)
    mov eax, dword ptr [r15 + 0x1000]
    mov r11d, eax
    shl r11, 4
    mov qword ptr [r15 + r11 + 0x1008], r13
    mov dword ptr [r15 + r11 + 0x1010], esp
    inc eax
    mov dword ptr [r15 + 0x1000], eax
    xor ebx, ebx
    mov ecx, r8d               # ecx for the callee: 0, or the data pointer a window-procedure thunk passes
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    cld
    jmp r12
3:  # An exception handler can jump out of a callback past native frames (a C++ catch, a Delphi except block), so
    # the chain can hold abandoned entries both above and below this call's. This call's entry is the one whose game
    # esp (recorded with the return address pushed) is the current esp - 4; it and everything above it are popped.
    mov r10d, dword ptr [r15 + 0x1000]
    lea r9d, [esp - 4]
4:  test r10d, r10d
    jz 6f
    dec r10d
    mov r11d, r10d
    shl r11, 4
    cmp dword ptr [r15 + r11 + 0x1010], r9d
    jne 4b
    jmp 5f
6:  mov r10d, dword ptr [r15 + 0x1000]   # no entry matches (should not happen): the top one, as before
    dec r10d
5:  mov dword ptr [r15 + 0x1000], r10d
    shl r10, 4
    mov rsp, qword ptr [r15 + r10 + 0x1008]
    mov edx, edx
    shl rdx, 32
    mov eax, eax
    or rax, rdx
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

# Native function bridge, entered from a stub with r10d = native index, [esp] = return address, args above.
# Preserves the game's ebx/esi/edi/ebp (SysV preserves rbx/rbp; rsi/rdi are saved here). Pops 4 + argbytes.
.globl _pe2_bridge
_pe2_bridge:
    mov dword ptr [r15 + 0xffc], ecx      # TEB_ECX: thiscall natives read their object here
    lea r11, [rip + _pe2_argbytes]        # bits 31/30: x87 arguments (st0, st1), bit 29: SSE arguments
    mov r11d, dword ptr [r11 + r10*4]
    test r11d, 0xe0000000
    jz 3f
    bt r11d, 29
    jnc 2f
    movsd qword ptr [r15 + 0xfe8], xmm0
    movsd qword ptr [r15 + 0xfe0], xmm1
    jmp 3f
2:  fstp qword ptr [r15 + 0xfe8]
    bt r11d, 30
    jnc 3f
    fstp qword ptr [r15 + 0xfe0]
3:  push rsi
    push rdi
    mov rsi, rsp
    and rsp, -16
    push r10
    push rsi
    mov edi, r10d
    add rsi, 20
    call _pe2_dispatch
    pop rsi
    pop r10
    mov rsp, rsi
    pop rdi
    pop rsi
    mov rdx, rax
    shr rdx, 32
    mov eax, eax
    cmp dword ptr [r15 + 0xff8], 0
    je 1f
    mov dword ptr [r15 + 0xff8], 0
    fld qword ptr [r15 + 0xff0]
1:  lea r11, [rip + _pe2_argbytes]
    mov r11d, dword ptr [r11 + r10*4]
    bt r11d, 29
    jnc 4f
    movsd xmm0, qword ptr [r15 + 0xff0]
4:  and r11d, 0x1fffffff
    mov r10d, dword ptr [esp]
    lea esp, [esp + r11d + 4]
    jmp r10

# An indirect call or jump to an address below the runtime (an original program address the program computed, such
# as a Delphi exception handler + 5): \reg is replaced by the rewritten code for it. Every register but \reg,
# the flags and the SSE registers are kept.
.macro fixtarget name, reg, other
.globl \name
\name:
    # a cache of original address -> rewritten code (loader.c fills it): programs that keep their code pointers
    # original take this path on every virtual call, and the full lookup below costs hundreds of cycles
    pushfq
    push rax
    push rcx
    push rdx
    mov ecx, \reg\()d
    # a call through a null pointer: an empty cache slot (all zero) "matched" address 0 and the program jumped to 0
    # with no word of why (WinMerge: signal 11 rip=0); the full lookup below names the branch
    test ecx, ecx
    jz 2f
    mov eax, ecx
    shr eax, 2
    movzx eax, ax
    lea rdx, [rip + _pe2_fixcache]
    mov rdx, qword ptr [rdx + rax * 8]
    mov rax, rdx
    shr rax, 32
    cmp eax, ecx
    jne 2f
    mov \reg\()d, edx
    pop rdx
    pop rcx
    pop rax
    popfq
    ret
2:
    pop rdx
    pop rcx
    pop rax
    popfq
    pushfq
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r10
    push \other
    mov rsi, rsp
    and rsp, -16
    sub rsp, 272
    movdqu [rsp], xmm0
    movdqu [rsp + 16], xmm1
    movdqu [rsp + 32], xmm2
    movdqu [rsp + 48], xmm3
    movdqu [rsp + 64], xmm4
    movdqu [rsp + 80], xmm5
    movdqu [rsp + 96], xmm6
    movdqu [rsp + 112], xmm7
    movdqu [rsp + 128], xmm8
    movdqu [rsp + 144], xmm9
    movdqu [rsp + 160], xmm10
    movdqu [rsp + 176], xmm11
    movdqu [rsp + 192], xmm12
    movdqu [rsp + 208], xmm13
    movdqu [rsp + 224], xmm14
    movdqu [rsp + 240], xmm15
    mov [rsp + 256], rsi
    mov rsi, qword ptr [rsi + 72]      # where the branch is (for the error message)
    cld
    mov edi, \reg\()d
    call _pe2_fix_target
    mov \reg, rax
    bt rdx, 32                         # a window-procedure thunk: it also sets ecx
    jnc 1f
    mov rcx, [rsp + 256]
    mov dword ptr [rcx + 48], edx
    mov dword ptr [rcx + 52], 0
1:
    movdqu xmm0, [rsp]
    movdqu xmm1, [rsp + 16]
    movdqu xmm2, [rsp + 32]
    movdqu xmm3, [rsp + 48]
    movdqu xmm4, [rsp + 64]
    movdqu xmm5, [rsp + 80]
    movdqu xmm6, [rsp + 96]
    movdqu xmm7, [rsp + 112]
    movdqu xmm8, [rsp + 128]
    movdqu xmm9, [rsp + 144]
    movdqu xmm10, [rsp + 160]
    movdqu xmm11, [rsp + 176]
    movdqu xmm12, [rsp + 192]
    movdqu xmm13, [rsp + 208]
    movdqu xmm14, [rsp + 224]
    movdqu xmm15, [rsp + 240]
    mov rsp, [rsp + 256]
    pop \other
    pop r10
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    popfq
    ret
.endm
fixtarget _pe2_fix_r9, r9, r11
fixtarget _pe2_fix_r11, r11, r9

# Unresolved import: r10d = index into the missing-name table.
.globl _pe2_missing
_pe2_missing:                             # returns eax = result, high half = argument bytes to pop
    push rsi
    push rdi
    mov rsi, rsp
    and rsp, -16
    push r10
    push rsi
    mov edi, r10d
    call _pe2_missing_c
    pop rsi
    pop r10
    mov rsp, rsi
    pop rdi
    pop rsi
    mov r11, rax
    shr r11, 32
    mov eax, eax
    xor edx, edx
    mov r10d, dword ptr [esp]
    lea esp, [esp + r11d + 4]
    jmp r10

.macro stubs name, count, target
.globl \name
.p2align 4
\name:
.set idx, 0
.rept \count
    .byte 0x41, 0xba
    .long idx
    jmp \target
    .p2align 4
    .set idx, idx+1
.endr
.endm
stubs _pe2_native_tab, 16384, _pe2_bridge
stubs _pe2_missing_tab, 4096, _pe2_missing

# Rewritten code calls this at a DWARF unwinder's entry (pe2mac/rewrite.py unw_hooks): every register and the flags
# are kept, the guest stack starts above the return address this call pushed.
.globl _pe2_guestify
_pe2_guestify:
    pushfq
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx
    lea rdi, [rsp + 96]
    mov rbx, rsp
    and rsp, -16
    call _pe2_guestify_c
    mov rsp, rbx
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    popfq
    ret

# msvcrt's _setjmp / _setjmp3 / longjmp for a 32-bit program. They cannot be natives: the bridge hides the program's
# registers and return address, which are exactly what setjmp saves. The import table holds these addresses (above
# 0xa0000000), so rewritten code calls them directly: esp is the program's stack, [esp] the 4-byte return address
# (a rewritten-code address), ebx/esi/edi/ebp the program's own. The buffer is Microsoft's layout: ebp, ebx, edi,
# esi, esp, return address, SEH registration, try level, 'VC20', unwind function.
.globl _pe2_setjmp32
_pe2_setjmp32:                            # int _setjmp(jmp_buf) / _setjmp3(jmp_buf, count, ...), cdecl
    mov r11d, dword ptr [esp + 4]
    mov dword ptr [r11d], ebp
    mov dword ptr [r11d + 4], ebx
    mov dword ptr [r11d + 8], edi
    mov dword ptr [r11d + 12], esi
    mov dword ptr [r11d + 16], esp
    mov r10d, dword ptr [esp]
    mov dword ptr [r11d + 20], r10d
    mov r10d, dword ptr [r15]             # fs:[0], the SEH chain head
    mov dword ptr [r11d + 24], r10d
    mov dword ptr [r11d + 28], -1
    mov dword ptr [r11d + 32], 0x30324356 # 'VC20'
    mov dword ptr [r11d + 36], 0
    xor eax, eax
    mov r11d, dword ptr [esp]
    lea esp, [esp + 4]
    cmp r11d, 0xa0000000
    jae 1f
    call _pe2_fix_r11
1:  jmp r11

.globl _pe2_longjmp32
_pe2_longjmp32:                           # void longjmp(jmp_buf, int value), cdecl: setjmp returns again
    mov r11d, dword ptr [esp + 4]
    mov eax, dword ptr [esp + 8]
    test eax, eax
    jnz 1f
    mov eax, 1                            # longjmp(b, 0) makes setjmp return 1
1:  # The SEH chain goes back to where it was at setjmp. Handlers registered since are dropped, not run: C code has
    # none, and this pair serves msvcrt C programs (a program with Microsoft's C++ runtime gets that runtime's own).
    mov r10d, dword ptr [r11d + 24]
    mov dword ptr [r15], r10d
    mov ebp, dword ptr [r11d]
    mov ebx, dword ptr [r11d + 4]
    mov edi, dword ptr [r11d + 8]
    mov esi, dword ptr [r11d + 12]
    mov r10d, dword ptr [r11d + 16]
    mov r11d, dword ptr [r11d + 20]
    lea esp, [r10d + 4]                   # the stack as the setjmp call left it after returning
    cmp r11d, 0xa0000000
    jae 2f
    call _pe2_fix_r11
2:  jmp r11
