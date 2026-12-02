# Exceptions: the parts that need exact register control. CONTEXT offsets are the Windows x64 ones.
.macro SAVE          # rcx = CONTEXT, all other registers live
    movq %rax,0x78(%rcx); movq %rcx,0x80(%rcx); movq %rdx,0x88(%rcx); movq %rbx,0x90(%rcx); movq %rbp,0xa0(%rcx)
    movq %rsi,0xa8(%rcx); movq %rdi,0xb0(%rcx); movq %r8,0xb8(%rcx); movq %r9,0xc0(%rcx); movq %r10,0xc8(%rcx); movq %r11,0xd0(%rcx)
    movq %r12,0xd8(%rcx); movq %r13,0xe0(%rcx); movq %r14,0xe8(%rcx); movq %r15,0xf0(%rcx)
    fxsave64 0x100(%rcx); stmxcsr 0x34(%rcx); movl $$0x10000f,0x30(%rcx); movl $$0x202,0x44(%rcx)
.endm
.text
.globl _w64_RtlCaptureContext, _w64_RaiseException, _w64_RtlUnwindEx, _w64_restore, _w64_call_handler, _w64_tramp_ret, _w64_setjmp, _w64_longjmp, _w64_fault_entry
_w64_RtlCaptureContext:
    SAVE
    leaq 8(%rsp),%rax; movq %rax,0x98(%rcx); movq (%rsp),%rax; movq %rax,0xf8(%rcx); movq 0x78(%rcx),%rax; ret
.macro ENTER         # capture the Windows caller in a CONTEXT at (%rsp); integer arguments saved at 0x500
    subq $$0x558,%rsp
    movq %rcx,0x500(%rsp); movq %rdx,0x508(%rsp); movq %r8,0x510(%rsp); movq %r9,0x518(%rsp)
    movq %rsp,%rcx
    SAVE
    leaq 0x560(%rsp),%rax; movq %rax,0x98(%rcx); movq 0x558(%rsp),%rax; movq %rax,0xf8(%rcx)
.endm
_w64_RaiseException:
    ENTER
    movq %rsp,%rdi; movl 0x500(%rsp),%esi; movl 0x508(%rsp),%edx; movl 0x510(%rsp),%ecx; movq 0x518(%rsp),%r8
    call _w64_raise
    ud2
_w64_RtlUnwindEx:
    ENTER
    movq %rsp,%rdi; movq 0x500(%rsp),%rsi; movq 0x508(%rsp),%rdx; movq 0x510(%rsp),%rcx; movq 0x518(%rsp),%r8
    call _w64_unwind_ex
    ud2
_w64_fault_entry:    # entered by the signal handler: rdi = CONTEXT, rsi = EXCEPTION_RECORD
    call _w64_dispatch
    ud2
_w64_restore:        # rdi = CONTEXT; continue there
    fxrstor64 0x100(%rdi)
    movq 0x98(%rdi),%rax
    movq 0xf8(%rdi),%rcx; movq %rcx,-8(%rax)
    movl 0x44(%rdi),%ecx; movq %rcx,-16(%rax)
    movq 0xb0(%rdi),%rcx; movq %rcx,-24(%rax)
    movq 0x80(%rdi),%rcx; movq 0x88(%rdi),%rdx; movq 0x90(%rdi),%rbx; movq 0xa0(%rdi),%rbp; movq 0xa8(%rdi),%rsi
    movq 0xb8(%rdi),%r8; movq 0xc0(%rdi),%r9; movq 0xc8(%rdi),%r10; movq 0xd0(%rdi),%r11
    movq 0xd8(%rdi),%r12; movq 0xe0(%rdi),%r13; movq 0xe8(%rdi),%r14; movq 0xf0(%rdi),%r15
    leaq -24(%rax),%rsp; movq 0x78(%rdi),%rax
    popq %rdi; popfq; ret
_w64_call_handler:   # (fn, a, b, c, d, resume CONTEXT): calls Windows code; a frame walk that reaches w64_tramp_ret resumes at CONTEXT
    pushq %rbp; movq %rsp,%rbp; subq $0x40,%rsp
    movq %r9,0x28(%rsp); movq %rdi,%rax; movq %r8,%r9; movq %rcx,%r8; movq %rsi,%rcx
    call *%rax
_w64_tramp_ret:
    leave; ret
_w64_setjmp:         # rcx = buffer (256 bytes)
    movq %rdx,(%rcx); movq %rbx,8(%rcx); leaq 8(%rsp),%rax; movq %rax,16(%rcx); movq %rbp,24(%rcx); movq %rsi,32(%rcx); movq %rdi,40(%rcx)
    movq %r12,48(%rcx); movq %r13,56(%rcx); movq %r14,64(%rcx); movq %r15,72(%rcx); movq (%rsp),%rax; movq %rax,80(%rcx); stmxcsr 88(%rcx); fnstcw 92(%rcx)
    movdqu %xmm6,96(%rcx); movdqu %xmm7,112(%rcx); movdqu %xmm8,128(%rcx); movdqu %xmm9,144(%rcx); movdqu %xmm10,160(%rcx)
    movdqu %xmm11,176(%rcx); movdqu %xmm12,192(%rcx); movdqu %xmm13,208(%rcx); movdqu %xmm14,224(%rcx); movdqu %xmm15,240(%rcx)
    xorl %eax,%eax; ret
_w64_longjmp:        # rcx = buffer, edx = value
    movl %edx,%eax; testl %eax,%eax; jne 1f; incl %eax
1:  movq 8(%rcx),%rbx; movq 24(%rcx),%rbp; movq 32(%rcx),%rsi; movq 40(%rcx),%rdi
    movq 48(%rcx),%r12; movq 56(%rcx),%r13; movq 64(%rcx),%r14; movq 72(%rcx),%r15; ldmxcsr 88(%rcx); fldcw 92(%rcx)
    movdqu 96(%rcx),%xmm6; movdqu 112(%rcx),%xmm7; movdqu 128(%rcx),%xmm8; movdqu 144(%rcx),%xmm9; movdqu 160(%rcx),%xmm10
    movdqu 176(%rcx),%xmm11; movdqu 192(%rcx),%xmm12; movdqu 208(%rcx),%xmm13; movdqu 224(%rcx),%xmm14; movdqu 240(%rcx),%xmm15
    movq 80(%rcx),%rdx; movq 16(%rcx),%rsp; jmp *%rdx
.p2align 4
.globl _w64_missing_tab
_w64_missing_tab:
.set idx, 0
.rept 4096
    pushq %rdi; movl $idx,%edi; jmp 1f
    .p2align 4
    .set idx, idx+1
.endr
1:  pushq %rbp; movq %rsp,%rbp; pushq %rsi; andq $-16,%rsp; call _w64_missing; movq -8(%rbp),%rsi; leave; popq %rdi; ret   # rax: the answer w64_missing chose
