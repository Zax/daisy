/* A 32-bit Windows console program for the arm64 path: every line it prints is a computed value, so the same exe
   through the x86-64 path and through the arm64 path must print the same text, and a native build of this file is the
   third, independent answer. Built twice: with SSE2 floating point and with x87 only (-mno-sse). */
#ifdef _WIN32
typedef __SIZE_TYPE__ size_t;   /* the same source builds the 32-bit and the 64-bit test */
int printf(const char *, ...);
int sprintf(char *, const char *, ...);
void qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *malloc(size_t);
void free(void *);
size_t strlen(const char *);
int strcmp(const char *, const char *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) unsigned __stdcall GetTickCount(void);
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

typedef unsigned int u32;
typedef int i32;
typedef unsigned long long u64;
typedef long long i64;

/* volatile inputs: the compiler cannot fold the work away */
static volatile i32 vin[8] = {7, -13, 1000003, -2147483647 - 1, 0x7fffffff, 255, -1, 46341};
static volatile double vd[4] = {3.25, -0.5, 1e10, 2.0};

static u32 crc32(const unsigned char *p, u32 n) {
    u32 c = 0xffffffffu;
    for (u32 i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}

static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

static int cmp_int(const void *a, const void *b) { i32 x = *(const i32 *)a, y = *(const i32 *)b; return x < y ? -1 : x > y; }

static int op_add(int a, int b) { return a + b; }
static int op_sub(int a, int b) { return a - b; }
static int op_mul(int a, int b) { return a * b; }
static int op_xor(int a, int b) { return a ^ b; }

__attribute__((noinline)) static const char *classify(int v) {
    switch (v) {   /* dense: a jump table */
    case 0: return "zero"; case 1: return "one"; case 2: return "two"; case 3: return "three"; case 4: return "four";
    case 5: return "five"; case 6: return "six"; case 7: return "seven"; case 8: return "eight"; case 9: return "nine";
    default: return v < 0 ? "negative" : "big";
    }
}

struct shape { int (*area)(const struct shape *); int w, h; };
static int rect_area(const struct shape *s) { return s->w * s->h; }
static int tri_area(const struct shape *s) { return s->w * s->h / 2; }

__attribute__((noinline)) static double poly(double x) { return ((x * 2.5 - 1.25) * x + 0.75) * x - 3.0; }
__attribute__((noinline)) static float fpoly(float x) { return (x * x - 2.0f) / (x + 0.5f); }
__attribute__((noinline)) static double newton_sqrt(double v) { double x = v; for (int i = 0; i < 30; i++) x = 0.5 * (x + v / x); return x; }

__attribute__((noinline)) static u64 mix64(u64 a, u64 b) { return (a << 13 | a >> 51) + b * 3 - (a >> 7); }

#ifdef BENCH
/* the same kernels, BENCH rounds, for timing (tests/arm64/speed.py): integer and floating point work, calls through a
   pointer, and qsort calling back into the program; one checksum line */
__attribute__((noinline)) static int bench(void) {
    static unsigned char buf[4096]; i32 arr[64]; u32 c = 0; double s = 0; u64 m = 1; int f = 0;
    for (int i = 0; i < 4096; i++) buf[i] = (unsigned char)(i * 7 + vin[0]);
    for (int r = 0; r < BENCH; r++) {
        c ^= crc32(buf, 4096);
        s += newton_sqrt(vd[2] + r) + poly(r * 0.001) + fpoly((float)(r & 1023));
        m = mix64(m, (u64)r);
        for (int i = 0; i < 64; i++) arr[i] = (i32)((u32)(m >> (i & 31)) ^ (u32)i * 2654435761u);
#ifndef BENCH_NOSORT   /* without it: no callback from a native into the program */
        qsort(arr, 64, 4, cmp_int);
#endif
        f += fib(15) + arr[r & 63];
    }
    printf("bench %08x %.6f %016llx %d\n", c, s, m, f);
    return 0;
}
#endif

int main(void) {
#ifdef BENCH
    return bench();
#endif
    i32 a = vin[0], b = vin[1], big = vin[2], mn = vin[3], mx = vin[4], m1 = vin[6];
    printf("arith %d %d %d %d %d %d\n", a + b, a - b, a * b, b / a, b % a, big * a);
    printf("unsigned %u %u %u %u\n", (u32)b / (u32)a, (u32)b % (u32)a, (u32)mn >> 3, (u32)m1 / 10u);
    printf("shifts %d %d %u %d %08x\n", b >> 2, b << 5, (u32)b >> 5, mn >> 31, (u32)big << 11);
    printf("overflow %d %d %d\n", mx + 1 == mn, mn - 1 == mx, (i32)((u32)mx * 2u));
    printf("bits %08x %08x %08x %08x\n", (u32)big & 0xf0f0f0u, (u32)big | 0x80000001u, (u32)big ^ 0x55aa55aau, ~(u32)big);
    u32 r = (u32)big; r = r << 7 | r >> 25;
    printf("rotate %08x\n", r);
    i32 s8 = (signed char)vin[5], s16 = (short)(vin[4] >> 1);
    unsigned char u8 = (unsigned char)(vin[5] + 3); unsigned short u16 = (unsigned short)(vin[2] * 3);
    printf("narrow %d %d %u %u\n", s8, s16, u8, u16);
    printf("compare %d %d %d %d %d %d\n", a < b, a > b, (u32)a < (u32)b, mn < mx, a == 7, b != -13);
    int mxv = a > b ? a : b, mnv = a < b ? a : b;
    printf("minmax %d %d\n", mxv, mnv);
    u64 x = (u64)(u32)big * (u32)mx, y = (u64)0x123456789abcdefull;
    printf("wide %08x%08x %08x%08x\n", (u32)(x >> 32), (u32)x, (u32)(mix64(y, x) >> 32), (u32)mix64(y, x));
    i64 sx = (i64)mn * 3 + (i64)big;
    printf("wide signed %d %08x %d\n", (int)(sx >> 32), (u32)sx, sx < 0);
    printf("fib %d %d\n", fib(10), fib(20));
    int (*ops[4])(int, int) = {op_add, op_sub, op_mul, op_xor};
    int acc = 1;
    for (int i = 0; i < 16; i++) acc = ops[i & 3](acc, i + vin[0]);
    printf("calls %d\n", acc);
    for (int i = -1; i <= 11; i += 3) printf("switch %d %s\n", i, classify(i));
    struct shape sh[2] = {{rect_area, 6, 7}, {tri_area, 9, 5}};
    printf("vtable %d %d\n", sh[0].area(&sh[0]), sh[1].area(&sh[1]));
    unsigned char buf[256];
    for (int i = 0; i < 256; i++) buf[i] = (unsigned char)(i * 7 + 3);
    printf("crc %08x\n", crc32(buf, 256));
    i32 arr[12] = {5, -3, 99, 0, 42, -100, 7, 7, 1000, -1, 13, 2};
    qsort(arr, 12, 4, cmp_int);
    printf("sorted");
    for (int i = 0; i < 12; i++) printf(" %d", arr[i]);
    printf("\n");
    char *heap = (char *)malloc(64);
    sprintf(heap, "%s-%d-%x", "daisy", 42, 0xbeef);
    printf("string %s %u %d\n", heap, (unsigned)strlen(heap), strcmp(heap, "daisy-42-beef"));
    free(heap);
    double d = vd[0], e = vd[1];
    printf("double %.6f %.6f %.6f %.6f\n", d + e, d * e, d / e, poly(d));
    printf("float %.5f\n", (double)fpoly((float)vd[3]));
    printf("sqrt %.9f\n", newton_sqrt(vd[2]));
    printf("convert %d %d %d %u\n", (int)(d * 100.0), (int)(e * 7.0), (int)(vd[2] / 1e5), (u32)(d * 1e8));
    printf("fcompare %d %d %d\n", d > e, d < e, d == 3.25);
    double sum = 0; for (int i = 1; i <= 100; i++) sum += 1.0 / (double)i;
    printf("harmonic %.9f\n", sum);
    printf("done\n");
    return 0;
}

#ifdef _WIN32
int _fltused = 0x9875;   /* the marker a floating point program links against (no C runtime library here) */
void mainCRTStartup(void) { ExitProcess((unsigned)main()); }
#endif
