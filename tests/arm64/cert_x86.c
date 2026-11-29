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
#define BUF64 0x300000000ull
#define CODE64 0x300100000ull
#define MEM 512
typedef struct { uint64_t r[16], fl; uint32_t mx, pad; uint8_t x[16][16]; uint8_t mem[MEM]; } state;
typedef struct { state s; uint32_t fault, pad; } result;

state g_in, g_out; uint64_t g_host_rsp, g_target; uint32_t g_mx_default = 0x1f80;
void run_case(void);
/* load every register from g_in, jump to the case's code; its last instruction jumps back to case_back, which stores
   every register in g_out. Nothing between the load and the store touches flags or registers. */
__asm__(".intel_syntax noprefix\n.text\n.globl _run_case\n_run_case:\n"
        " push rbx\n push rbp\n push r12\n push r13\n push r14\n push r15\n mov [rip + _g_host_rsp], rsp\n"
        " ldmxcsr [rip + _g_in + 136]\n"
#define XL(k) " movdqu xmm" #k ", [rip + _g_in + 144 + 16 * " #k "]\n"
        XL(0) XL(1) XL(2) XL(3) XL(4) XL(5) XL(6) XL(7) XL(8) XL(9) XL(10) XL(11) XL(12) XL(13) XL(14) XL(15)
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
        " cld\n ldmxcsr [rip + _g_mx_default]\n"
        " pop r15\n pop r14\n pop r13\n pop r12\n pop rbp\n pop rbx\n ret\n.att_syntax\n");
extern uint8_t case_back[];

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
        uint32_t mode, len; uint8_t bytes[64];
        if (fread(&mode, 4, 1, f) != 1 || fread(&len, 4, 1, f) != 1 || fread(bytes, 1, 64, f) != 64 || len > 48) { fprintf(stderr, "cert_x86: short cases file\n"); return 2; }
        uint8_t *at = code + 64 * (uint64_t)k; memcpy(at, bytes, len);
        at[len] = 0xff; at[len + 1] = 0x25; memset(at + len + 2, 0, 4); uint64_t back = (uint64_t)case_back; memcpy(at + len + 6, &back, 8);
        uint8_t *mem = mode == 32 ? m32 : m64;
        for (uint32_t s = 0; s < nst; s++) {
            result r = {0};
            if (fread(&g_in, sizeof g_in, 1, f) != 1) { fprintf(stderr, "cert_x86: short cases file\n"); return 2; }
            memcpy(mem, g_in.mem, MEM); memset(&g_out, 0, sizeof g_out); g_target = (uint64_t)at;
            int sig = sigsetjmp(g_jb, 1);
            if (!sig) { run_case(); r.s = g_out; memcpy(r.s.mem, mem, MEM); }
            else { __asm__ volatile("cld\n ldmxcsr %0" : : "m"(g_mx_default)); r.fault = sig == SIGFPE ? 3 : sig == SIGILL ? 1 : 2; }
            fwrite(&r, sizeof r, 1, o);
        }
    }
    fclose(o);
    return 0;
}
