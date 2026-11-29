/* A small loader for checking the lifter's 64-bit mode on its own, before DAISY's 64-bit runtime runs on arm64.
   It maps a lifted 64-bit console program at its own base, points each import at a stub address, and runs the lifted
   blocks; the few C runtime functions the test imports are done here with the Windows x64 convention (rcx, rdx, r8,
   r9, then the stack above 32 bytes of shadow space). Only what tests/arm64/con32.c needs. Built by diff.sh with the
   lifted module:  clang run64.c <lifted .c files> -I <lift dir> -I runtime/arm64 -I runtime
     run64 <program.exe>                                                                                          */
#define GUEST64 1
#include "x86cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

extern const a64_mod64 g_con64_mod;
uint8_t *pe2_mem;                       /* the 32-bit window; a 64-bit program does not use it */

#define STUBS    0x7e0000000000ull      /* import stubs: never mapped, so a stray jump there is caught here */
#define SENTINEL 0x7e00fffffff0ull      /* the return address of a call from here into the program */
#define NSTUB    64
static const char *stub_name[NSTUB];
static int nstub;
static cpu_t cpu;

static uint64_t arg(cpu_t *c, int k) {
    static const int reg[4] = {1, 2, 8, 9};             /* rcx rdx r8 r9 */
    return k < 4 ? c->r[reg[k]] : LD64(0, c->r[4] + 8 + 8 * (uint64_t)k);
}

static void (*lookup(uint64_t a))(cpu_t *) {
    const a64_entry64 *m = g_con64_mod.map; uint32_t lo = 0, hi = g_con64_mod.count;
    while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (m[mid].orig < a) lo = mid + 1; else hi = mid; }
    return lo < g_con64_mod.count && m[lo].orig == a ? m[lo].fn : 0;
}

/* a call from here into the program: shadow space and a sentinel return address below the current rsp; the
   program's registers are put back after it returns, except rax */
static uint64_t call_guest(uint64_t fn, uint64_t a0, uint64_t a1) {
    cpu_t save = cpu;
    cpu.r[4] = ((cpu.r[4] - 256) & ~15ull) - 32 - 8;
    ST64(0, cpu.r[4], SENTINEL);
    cpu.r[1] = a0; cpu.r[2] = a1; cpu.eip = fn;
    a64_go(&cpu);
    uint64_t rax = cpu.r[0];
    cpu = save;
    return rax;
}

static uint64_t g_cmp;
static int cmp_thunk(const void *a, const void *b) { return (int)call_guest(g_cmp, (uint64_t)a, (uint64_t)b); }

/* printf's arguments by position: every variadic argument is one 8-byte slot (a double travels as its bits) */
static int format(char *out, size_t n, const char *f, cpu_t *c, int k) {
    size_t o = 0;
    while (*f) {
        if (*f != '%' || f[1] == '%') { if (o + 1 < n) out[o++] = *f; f += *f == '%' ? 2 : 1; continue; }
        char spec[32]; int s = 0; int l = 0;
        spec[s++] = *f++;
        while (*f && strchr("-+ #0123456789.lhzI", *f) && s < 28) { if (*f == 'l') l++; spec[s++] = *f++; }
        char conv = *f++; spec[s++] = conv; spec[s] = 0;
        uint64_t v = arg(c, k++); char tmp[512]; double d;
        switch (conv) {
        case 'f': case 'e': case 'g': case 'E': case 'G': memcpy(&d, &v, 8); snprintf(tmp, sizeof tmp, spec, d); break;
        case 's': snprintf(tmp, sizeof tmp, spec, (const char *)v); break;
        case 'c': snprintf(tmp, sizeof tmp, spec, (int)v); break;
        default:
            if (l >= 2) snprintf(tmp, sizeof tmp, spec, (long long)v);
            else snprintf(tmp, sizeof tmp, spec, (int)v);   /* int, and Windows' 32-bit long (the test prints no %ld) */
        }
        for (char *t = tmp; *t; t++) if (o + 1 < n) out[o++] = *t;
    }
    out[o] = 0;
    return (int)o;
}

static uint64_t native(int idx, cpu_t *c) {
    const char *nm = stub_name[idx];
    char buf[4096];
    if (!strcmp(nm, "printf")) { int r = format(buf, sizeof buf, (const char *)arg(c, 0), c, 1); fputs(buf, stdout); return r; }
    if (!strcmp(nm, "sprintf")) return format((char *)arg(c, 0), 4096, (const char *)arg(c, 1), c, 2);
    if (!strcmp(nm, "qsort")) { g_cmp = arg(c, 3); qsort((void *)arg(c, 0), arg(c, 1), arg(c, 2), cmp_thunk); return 0; }
    if (!strcmp(nm, "malloc")) return (uint64_t)malloc(arg(c, 0));
    if (!strcmp(nm, "free")) { free((void *)arg(c, 0)); return 0; }
    if (!strcmp(nm, "strlen")) return strlen((const char *)arg(c, 0));
    if (!strcmp(nm, "strcmp")) return (uint64_t)(int64_t)strcmp((const char *)arg(c, 0), (const char *)arg(c, 1));
    if (!strcmp(nm, "memset")) return (uint64_t)memset((void *)arg(c, 0), (int)arg(c, 1), arg(c, 2));
    if (!strcmp(nm, "memcpy")) return (uint64_t)memcpy((void *)arg(c, 0), (const void *)arg(c, 1), arg(c, 2));
    if (!strcmp(nm, "GetTickCount")) return 0;
    if (!strcmp(nm, "ExitProcess")) { fflush(stdout); exit((int)arg(c, 0)); }
    fprintf(stderr, "run64: no native %s\n", nm); exit(75);
}

void a64_go(cpu_t *c) {
    for (;;) {
        uint64_t a = c->eip;
        void (*fn)(cpu_t *) = lookup(a);
        if (fn) MUSTTAIL return fn(c);
        if (a == SENTINEL) return;                       /* a call from call_guest has returned */
        if (a >= STUBS && a < STUBS + 16 * NSTUB) {
            c->r[0] = native((int)((a - STUBS) / 16), c);
            c->eip = LD64(0, c->r[4]); c->r[4] += 8;     /* the native's ret */
            continue;
        }
        fprintf(stderr, "run64: no block at %#llx\n", (unsigned long long)a); exit(73);
    }
}
void a64_unimpl(cpu_t *c, greg_t a, const char *w) { (void)c; fprintf(stderr, "run64: unlifted %s at %#llx\n", w, (unsigned long long)a); exit(74); }
void a64_trap(cpu_t *c, greg_t a, int k) { (void)c; fprintf(stderr, "run64: trap %d at %#llx\n", k, (unsigned long long)a); exit(72); }
void a64_cpuid(cpu_t *c) { c->r[0] = c->r[1] = c->r[2] = c->r[3] = 0; }
uint64_t a64_rdtsc(void) { return 0; }
void a64_fx(cpu_t *c, int op) { (void)op; a64_unimpl(c, 0, "x87 operation"); }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: run64 <program.exe>\n"); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
    static uint8_t b[1 << 22]; size_t len = fread(b, 1, sizeof b, f); fclose(f);
    uint32_t pe = *(uint32_t *)(b + 0x3c), o = pe + 24;
    uint16_t nsec = *(uint16_t *)(b + pe + 6), osz = *(uint16_t *)(b + pe + 20);
    uint64_t base = *(uint64_t *)(b + o + 24); uint32_t size = *(uint32_t *)(b + o + 56), hdr = *(uint32_t *)(b + o + 60);
    if (base != g_con64_mod.base) { fprintf(stderr, "run64: lifted for %#llx, program base %#llx\n", (unsigned long long)g_con64_mod.base, (unsigned long long)base); return 2; }
    /* the lifted code holds the program's own addresses, so the image goes exactly at its base */
    /* a hint, not MAP_FIXED: a fixed mapping would silently replace whatever is there already */
    uint8_t *img = mmap((void *)base, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (img != (uint8_t *)base) { fprintf(stderr, "run64: the image base %#llx is taken\n", (unsigned long long)base); return 2; }
    memcpy(img, b, hdr);
    for (int k = 0; k < nsec; k++) {
        uint8_t *s = b + o + osz + 40 * k; uint32_t va = *(uint32_t *)(s + 12), rs = *(uint32_t *)(s + 16), rp = *(uint32_t *)(s + 20);
        if (rp + rs <= len) memcpy(img + va, b + rp, rs);
    }
    uint32_t ir = *(uint32_t *)(b + o + 112 + 8);        /* data directory 1: imports */
    for (uint8_t *d = img + ir; ir && *(uint32_t *)(d + 12); d += 20) {
        uint32_t ilt = *(uint32_t *)d ? *(uint32_t *)d : *(uint32_t *)(d + 16), iat = *(uint32_t *)(d + 16);
        for (int k = 0; *(uint64_t *)(img + ilt + 8 * k); k++) {
            uint64_t e = *(uint64_t *)(img + ilt + 8 * k);
            if ((e >> 63) || nstub == NSTUB) { fprintf(stderr, "run64: import by ordinal or too many\n"); return 2; }
            stub_name[nstub] = (const char *)(img + (uint32_t)e + 2);
            *(uint64_t *)(img + iat + 8 * k) = STUBS + 16 * (uint64_t)nstub++;
        }
    }
    static uint8_t teb[0x2000], stack[1 << 20];
    cpu.fsbase = (uint64_t)teb;
    cpu.mxcsr = 0x1f80; cpu.fcw = 0x27f;
    cpu.r[4] = ((uint64_t)(stack + sizeof stack) & ~15ull) - 8;   /* as after the call that started the program */
    ST64(0, cpu.r[4], SENTINEL);
    cpu.eip = base + *(uint32_t *)(b + o + 16);
    a64_go(&cpu);
    fflush(stdout);
    return (int)cpu.r[0];
}
