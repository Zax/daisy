/* The x86 half of the instruction certifier (tests/arm64/certify.py): runs each case's instruction as real x86 code
   (an Intel Mac, or Rosetta on Apple silicon) from the given register, flag and memory state, and writes the state
   after it. The arm64 half runs the same cases as lifted code, and certify.py compares the two.
     cert_x86 <cases file> <results file>
   Built for x86_64 with a small page zero, so the 32-bit cases' memory can sit at its guest address below 4 GB. */
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define BUF32 0x10000000ull
#define BUF64 0x7100000000ull   /* macOS 27 gives arm64 nothing below 0x7000000000 */
#define CODE64 0x7100100000ull
#define MEM 512
/* x87: top of stack, control word, C0-C3 (status word bits 0x4700), tags by physical register (1 = empty), and the
   registers by physical number as doubles (the lifter keeps doubles; the cases run with 53-bit precision) */
typedef struct { uint64_t r[16], fl; uint32_t mx, pad; uint8_t x[16][16]; uint8_t mem[MEM];
                 uint32_t top; uint16_t fcw, fsw; uint8_t tag[8]; double st[8]; uint8_t yh[16][16]; } state;
_Static_assert(__builtin_offsetof(state, yh) == 992, "the ymm upper halves sit at +992 (the loads below)");
typedef struct { state s; uint32_t fault, path; } result;   /* path: 1 = a branch went to its target */

state g_in, g_out; uint64_t g_host_rsp, g_target; uint32_t g_mx_default = 0x1f80; uint8_t g_taken;
__attribute__((aligned(16))) uint8_t g_fx[512], g_fxo[512];
void run_case(void);
/* load every register from g_in, jump to the case's code; its last instruction jumps back to case_back, which stores
   every register in g_out. Nothing between the load and the store touches flags or registers. */
__asm__(".intel_syntax noprefix\n.text\n.globl _run_case\n_run_case:\n"
        " push rbx\n push rbp\n push r12\n push r13\n push r14\n push r15\n mov [rip + _g_host_rsp], rsp\n"
        " fxrstor [rip + _g_fx]\n ldmxcsr [rip + _g_in + 136]\n"
#define XL(k) " movdqu xmm" #k ", [rip + _g_in + 144 + 16 * " #k "]\n"
        XL(0) XL(1) XL(2) XL(3) XL(4) XL(5) XL(6) XL(7) XL(8) XL(9) XL(10) XL(11) XL(12) XL(13) XL(14) XL(15)
#define YL(k) " vinserti128 ymm" #k ", ymm" #k ", xmmword ptr [rip + _g_in + 992 + 16 * " #k "], 1\n"
        YL(0) YL(1) YL(2) YL(3) YL(4) YL(5) YL(6) YL(7) YL(8) YL(9) YL(10) YL(11) YL(12) YL(13) YL(14) YL(15)
        " push qword ptr [rip + _g_in + 128]\n popfq\n"
        " mov rcx, [rip + _g_in + 8]\n mov rdx, [rip + _g_in + 16]\n mov rbx, [rip + _g_in + 24]\n"
        " mov rbp, [rip + _g_in + 40]\n mov rsi, [rip + _g_in + 48]\n mov rdi, [rip + _g_in + 56]\n"
        " mov r8, [rip + _g_in + 64]\n mov r9, [rip + _g_in + 72]\n mov r10, [rip + _g_in + 80]\n mov r11, [rip + _g_in + 88]\n"
        " mov r12, [rip + _g_in + 96]\n mov r13, [rip + _g_in + 104]\n mov r14, [rip + _g_in + 112]\n mov r15, [rip + _g_in + 120]\n"
        " mov rax, [rip + _g_in + 0]\n mov rsp, [rip + _g_in + 32]\n"
        " jmp qword ptr [rip + _g_target]\n"
        ".globl _case_back\n_case_back:\n"
        " mov [rip + _g_out + 0], rax\n mov [rip + _g_out + 8], rcx\n mov [rip + _g_out + 16], rdx\n mov [rip + _g_out + 24], rbx\n"
        " mov [rip + _g_out + 32], rsp\n mov [rip + _g_out + 40], rbp\n mov [rip + _g_out + 48], rsi\n mov [rip + _g_out + 56], rdi\n"
        " mov [rip + _g_out + 64], r8\n mov [rip + _g_out + 72], r9\n mov [rip + _g_out + 80], r10\n mov [rip + _g_out + 88], r11\n"
        " mov [rip + _g_out + 96], r12\n mov [rip + _g_out + 104], r13\n mov [rip + _g_out + 112], r14\n mov [rip + _g_out + 120], r15\n"
        " mov rsp, [rip + _g_host_rsp]\n pushfq\n pop qword ptr [rip + _g_out + 128]\n stmxcsr [rip + _g_out + 136]\n"
#define XS(k) " movdqu [rip + _g_out + 144 + 16 * " #k "], xmm" #k "\n"
        XS(0) XS(1) XS(2) XS(3) XS(4) XS(5) XS(6) XS(7) XS(8) XS(9) XS(10) XS(11) XS(12) XS(13) XS(14) XS(15)
#define YS(k) " vextracti128 xmmword ptr [rip + _g_out + 992 + 16 * " #k "], ymm" #k ", 1\n"
        YS(0) YS(1) YS(2) YS(3) YS(4) YS(5) YS(6) YS(7) YS(8) YS(9) YS(10) YS(11) YS(12) YS(13) YS(14) YS(15)
        " fxsave [rip + _g_fxo]\n fninit\n cld\n ldmxcsr [rip + _g_mx_default]\n"
        " pop r15\n pop r14\n pop r13\n pop r12\n pop rbp\n pop rbx\n ret\n"
        /* a branch case's target: note it (a store changes no flag or register) and finish as above */
        ".globl _case_taken\n_case_taken:\n mov byte ptr [rip + _g_taken], 1\n jmp _case_back\n.att_syntax\n");
extern uint8_t case_back[], case_taken[];

static void fx_in(const state *s) {
    memset(g_fx, 0, 512);
    *(uint16_t *)g_fx = s->fcw; *(uint16_t *)(g_fx + 2) = (uint16_t)((s->fsw & 0x4700) | (s->top & 7) << 11);
    uint8_t ftw = 0; for (int j = 0; j < 8; j++) if (!s->tag[j]) ftw |= (uint8_t)(1 << j);
    g_fx[4] = ftw; *(uint32_t *)(g_fx + 24) = s->mx; *(uint32_t *)(g_fx + 28) = 0xffff;
    for (int i = 0; i < 8; i++) { long double v = s->st[(s->top + i) & 7]; memcpy(g_fx + 32 + 16 * i, &v, 10); }
}
static void fx_out(state *s) {
    s->fcw = *(uint16_t *)g_fxo; uint16_t sw = *(uint16_t *)(g_fxo + 2);
    s->top = (sw >> 11) & 7; s->fsw = sw & 0x4700;
    for (int j = 0; j < 8; j++) s->tag[j] = !(g_fxo[4] >> j & 1);
    for (int i = 0; i < 8; i++) { long double v = 0; memcpy(&v, g_fxo + 32 + 16 * i, 10); s->st[(s->top + i) & 7] = s->tag[(s->top + i) & 7] ? 0 : (double)v; }
}

static sigjmp_buf g_jb;
static void on_fault(int s, siginfo_t *si, void *uc) { (void)si; (void)uc; siglongjmp(g_jb, s); }

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: cert_x86 <cases> <results>\n"); return 2; }
    FILE *f = fopen(argv[1], "rb"), *o = fopen(argv[2], "wb"); if (!f || !o) { perror("open"); return 2; }
    uint32_t hdr[3]; if (fread(hdr, 4, 3, f) != 3 || hdr[0] != 0x54524543) { fprintf(stderr, "cert_x86: not a cases file\n"); return 2; }
    uint32_t ncase = hdr[1], nst = hdr[2];
    /* hints, never MAP_FIXED: each is checked, so nothing already mapped is replaced */
    uint8_t *m32 = mmap((void *)BUF32, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    uint8_t *m64 = mmap((void *)BUF64, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    uint8_t *code = mmap((void *)CODE64, 1 << 22, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m32 != (void *)BUF32 || m64 != (void *)BUF64 || code != (void *)CODE64) { fprintf(stderr, "cert_x86: the fixed addresses are taken\n"); return 2; }
    stack_t ss = {malloc(1 << 16), 1 << 16, 0}; sigaltstack(&ss, 0);
    struct sigaction a = {0}; a.sa_sigaction = on_fault; a.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&a.sa_mask);
    int sigs[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP}; for (int i = 0; i < 5; i++) sigaction(sigs[i], &a, 0);
    for (uint32_t k = 0; k < ncase; k++) {
        uint32_t h[4]; uint8_t bytes[64];
        if (fread(h, 4, 4, f) != 4 || fread(bytes, 1, 64, f) != 64 || h[1] > 48 || (h[2] && (h[2] < h[1] + 14 || h[2] > 50))) { fprintf(stderr, "cert_x86: short cases file\n"); return 2; }
        uint32_t mode = h[0], len = h[1], taken = h[2];
        uint8_t *at = code + 64 * (uint64_t)k; memcpy(at, bytes, len);
        /* after the instruction (and at a branch's target): jmp [rip + 0] to case_back (case_taken) */
        at[len] = 0xff; at[len + 1] = 0x25; memset(at + len + 2, 0, 4); uint64_t back = (uint64_t)case_back; memcpy(at + len + 6, &back, 8);
        if (taken) { at[taken] = 0xff; at[taken + 1] = 0x25; memset(at + taken + 2, 0, 4); back = (uint64_t)case_taken; memcpy(at + taken + 6, &back, 8); }
        uint8_t *mem = mode == 32 ? m32 : m64;
        for (uint32_t s = 0; s < nst; s++) {
            result r = {0};
            if (fread(&g_in, sizeof g_in, 1, f) != 1) { fprintf(stderr, "cert_x86: short cases file\n"); return 2; }
            memcpy(mem, g_in.mem, MEM); memset(&g_out, 0, sizeof g_out); g_target = (uint64_t)at; g_taken = 0; fx_in(&g_in);
            int sig = sigsetjmp(g_jb, 1);
            if (!sig) { run_case(); r.s = g_out; memcpy(r.s.mem, mem, MEM); fx_out(&r.s); r.path = g_taken; }
            else { __asm__ volatile("fninit\n cld\n ldmxcsr %0" : : "m"(g_mx_default)); r.fault = sig == SIGFPE ? 3 : sig == SIGILL ? 1 : 2; }
            fwrite(&r, sizeof r, 1, o);
        }
    }
    fclose(o);
    return 0;
}
