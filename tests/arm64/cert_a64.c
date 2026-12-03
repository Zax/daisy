/* The arm64 half of the instruction certifier (tests/arm64/certify.py): runs each case as code lifted by
   pe2mac/lift_a64.py, from the same register, flag and memory state the x86 half (cert_x86.c) used, and writes the
   state after it in the same layout. Built once per guest width with the lifted cases (cert_cases.h names them).
     cert_a64 <cases file> <results file> */
#include "cert_cases.h"
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#define BUF32 0x10000000ull
#define BUF64 0x7100000000ull   /* macOS 27 gives arm64 nothing below 0x7000000000 */
#define MEM 512
typedef struct { uint64_t r[16], fl; uint32_t mx, pad; uint8_t x[16][16]; uint8_t mem[MEM];
                 uint32_t top; uint16_t fcw, fsw; uint8_t tag[8]; double st[8]; uint8_t yh[16][16]; } state;   /* as cert_x86.c */
typedef struct { state s; uint32_t fault, path; } result;
enum { F_NONE, F_ILL, F_SEGV, F_DIV, F_UNLIFTED = 9, F_TRAP = 10, F_WRONG_NEXT = 20 };

uint8_t *pe2_mem;
static sigjmp_buf g_jb;
static __thread int g_fault;
/* the lifted case ends with a transfer to the next guest address, which comes here; it returns to the harness */
void a64_go(cpu_t *c) { (void)c; }
void a64_unimpl(cpu_t *c, greg_t a, const char *what) { (void)c; (void)a; (void)what; g_fault = F_UNLIFTED; siglongjmp(g_jb, 1); }
void a64_trap(cpu_t *c, greg_t a, int kind) { (void)c; (void)a; g_fault = kind == 3 ? F_DIV : F_TRAP + kind; siglongjmp(g_jb, 1); }
void a64_fx(cpu_t *c, int op) { (void)op; a64_unimpl(c, 0, "x87"); }
void a64_cpuid(cpu_t *c) { a64_unimpl(c, 0, "cpuid"); }
uint64_t a64_rdtsc(void) { return 0; }
static void on_fault(int s, siginfo_t *si, void *uc) { (void)si; (void)uc; g_fault = s == SIGILL ? F_ILL : F_SEGV; siglongjmp(g_jb, 1); }

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: cert_a64 <cases> <results>\n"); return 2; }
    FILE *f = fopen(argv[1], "rb"), *o = fopen(argv[2], "wb"); if (!f || !o) { perror("open"); return 2; }
    uint32_t hdr[3]; if (fread(hdr, 4, 3, f) != 3 || hdr[0] != 0x54524543) { fprintf(stderr, "cert_a64: not a cases file\n"); return 2; }
    uint32_t ncase = hdr[1], nst = hdr[2];
#ifdef GUEST64
    uint8_t *mem = mmap((void *)BUF64, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);   /* a hint, checked */
    if (mem != (void *)BUF64) { fprintf(stderr, "cert_a64: %#llx is taken\n", BUF64); return 2; }
    const uint32_t mode = 64;
#else
    uint8_t *mem = mmap(0, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    pe2_mem = mem - BUF32;   /* guest address x is pe2_mem + x; only the buffer's addresses are ever used */
    const uint32_t mode = 32;
#endif
    stack_t ss = {malloc(1 << 16), 1 << 16, 0}; sigaltstack(&ss, 0);
    struct sigaction a = {0}; a.sa_sigaction = on_fault; a.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&a.sa_mask);
    sigaction(SIGSEGV, &a, 0); sigaction(SIGBUS, &a, 0); sigaction(SIGILL, &a, 0);
    uint32_t j = 0;
    for (uint32_t k = 0; k < ncase; k++) {
        uint32_t h[4]; uint8_t bytes[64];
        if (fread(h, 4, 4, f) != 4 || fread(bytes, 1, 64, f) != 64) { fprintf(stderr, "cert_a64: short cases file\n"); return 2; }
        uint32_t m = h[0];
        if (m != mode) { fseek(f, (long)(sizeof(state) * nst), SEEK_CUR); continue; }
        if (j >= CERT_N) { fprintf(stderr, "cert_a64: more cases than were lifted\n"); return 2; }
        void (*fn)(cpu_t *) = cert_fn[j]; uint64_t next = cert_next[j], taken = cert_taken[j]; j++;
        for (uint32_t s = 0; s < nst; s++) {
            state in; result r = {0}; static cpu_t c;
            if (fread(&in, sizeof in, 1, f) != 1) { fprintf(stderr, "cert_a64: short cases file\n"); return 2; }
            memset(&c, 0, sizeof c);
            for (int i = 0; i < NGREG; i++) c.r[i] = (greg_t)in.r[i];
            c.fop = FOP(F_RAW, 2); c.fres = in.fl & FL_ARITH; c.df = (in.fl >> 10) & 1;
            c.mxcsr = in.mx; for (int i = 0; i < NXMM; i++) { memcpy(&c.x[i], in.x[i], 16); memcpy(&c.yh[i], in.yh[i], 16); }
            c.top = in.top & 7; c.fcw = in.fcw; c.fsw = in.fsw & 0x4700; memcpy(c.ftag, in.tag, 8); memcpy(c.st, in.st, 64);
            memcpy(mem, in.mem, MEM);
            g_fault = 0;
            if (!sigsetjmp(g_jb, 1)) {
                fn(&c);
                r.s = in;   /* registers this guest width does not have keep their input values */
                for (int i = 0; i < NGREG; i++) r.s.r[i] = c.r[i];
                r.s.fl = f_all(c.fop, c.fres, c.fa, c.fb, c.fcf) | 0x202u | c.df << 10;
                r.s.mx = c.mxcsr; for (int i = 0; i < NXMM; i++) { memcpy(r.s.x[i], &c.x[i], 16); memcpy(r.s.yh[i], &c.yh[i], 16); }
                memcpy(r.s.mem, mem, MEM);
                r.s.top = c.top & 7; r.s.fcw = c.fcw; r.s.fsw = c.fsw & 0x4700; memcpy(r.s.tag, c.ftag, 8);
                for (int k = 0; k < 8; k++) r.s.st[k] = c.ftag[k] ? 0 : c.st[k];
                /* where it went: past the instruction, or (a branch) to its target; a lifted target is a one-byte
                   instruction, so the transfer arrives at it (an indirect one) or just past it (a direct one) */
                if (taken && (c.eip == (greg_t)taken || c.eip == (greg_t)taken + 1)) r.path = 1;
                else if (!(c.eip == (greg_t)next || (taken && c.eip == (greg_t)next + 1))) r.fault = F_WRONG_NEXT;
            } else r.fault = g_fault;
            fwrite(&r, sizeof r, 1, o);
        }
    }
    fclose(o);
    return j == CERT_N ? 0 : (fprintf(stderr, "cert_a64: %u cases in the file, %u lifted\n", j, CERT_N), 2);
}
