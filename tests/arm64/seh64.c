/* A 64-bit Windows console program for the parts of the 64-bit runtime that the arm64 path does differently: Windows
   exceptions (RaiseException, a division fault, __finally during an unwind), setjmp/longjmp, a thread the runtime
   starts, fibers, a callback from the C runtime, and floating point arguments and results through natives. Its output
   must be the same through the x86-64 path and the arm64 path (tests/arm64/diff.sh). */
typedef __SIZE_TYPE__ size_t;
int printf(const char *, ...);
int sprintf(char *, const char *, ...);
double pow(double, double);
double atan2(double, double);
double floor(double);
void qsort(void *, size_t, size_t, int (*)(const void *, const void *));
__attribute__((returns_twice)) int _setjmp(void *);
__attribute__((noreturn)) void longjmp(void *, int);
unsigned long _exception_code(void);
#define GetExceptionCode _exception_code
void *_exception_info(void);
#define GetExceptionInformation _exception_info
__declspec(dllimport) void __stdcall RaiseException(unsigned, unsigned, unsigned, const unsigned long long *);
__declspec(dllimport) void *__stdcall CreateThread(void *, size_t, unsigned long (*)(void *), void *, unsigned, unsigned *);
__declspec(dllimport) unsigned __stdcall WaitForSingleObject(void *, unsigned);
__declspec(dllimport) int __stdcall CloseHandle(void *);
__declspec(dllimport) void *__stdcall ConvertThreadToFiber(void *);
__declspec(dllimport) void *__stdcall CreateFiber(size_t, void (*)(void *), void *);
__declspec(dllimport) void __stdcall SwitchToFiber(void *);
__declspec(dllimport) void __stdcall DeleteFiber(void *);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);

static volatile int vzero = 0, vseven = 7;

__attribute__((noinline)) static int raise_and_catch(unsigned code) {
    __try { RaiseException(code, 0, 0, 0); return -1; }
    __except (GetExceptionCode() == code ? 1 : 0) { return (int)(GetExceptionCode() & 0xffff); }
}

__attribute__((noinline)) static int divide(int a, int b) { return a / b; }

/* EXCEPTION_RECORD (the first pointer in EXCEPTION_POINTERS) */
typedef struct { unsigned code, flags; void *rec, *addr; unsigned n; unsigned long long info[15]; } exrec;
static unsigned long long g_av[3];
static int av_filter(void *ep) { exrec *r = *(exrec **)ep; g_av[0] = r->code; g_av[1] = r->info[0]; g_av[2] = r->info[1]; return r->code == 0xc0000005; }
__attribute__((noinline)) static void poke(volatile int *p, int v) { *p = v; }
__attribute__((noinline)) static int peek(volatile int *p) { return *p; }

static int g_order[8], g_n;
__attribute__((noinline)) static void inner(void) {
    __try { g_order[g_n++] = 1; RaiseException(0xe0000002, 0, 0, 0); g_order[g_n++] = 99; }
    __finally { g_order[g_n++] = 2; }
}

static long long g_jb[32];
__attribute__((noinline)) static void jump_out(int v) { longjmp(g_jb, v); }

static unsigned long thread_main(void *p) { int *x = p; int s = 0; for (int i = 1; i <= 1000; i++) s += i * *x; *x = s; return 0; }

static void *g_main_fiber, *g_fiber; static int g_fib_steps[6], g_nfs;
static void fiber_main(void *p) {
    for (int i = 0; i < 3; i++) { g_fib_steps[g_nfs++] = 10 + i + (int)(size_t)p; SwitchToFiber(g_main_fiber); }
    for (;;) SwitchToFiber(g_main_fiber);
}

static int cmp_desc(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? 1 : x > y ? -1 : 0; }

int main(void) {
    printf("raise %x %x\n", raise_and_catch(0xe0001234), raise_and_catch(0xe000beef));
    int div = -1;
    /* in a function of its own: the compiler's exception scopes cover calls, not a faulting instruction inline */
    __try { div = divide(vseven, vzero); } __except (GetExceptionCode() == 0xc0000094 ? 1 : 0) { div = 94; }
    printf("divide %d\n", div);
    /* hardware faults: a write and a read through bad pointers, and one in the middle of a loop */
    int got = -1;
    __try { poke((volatile int *)0x40, 5); got = 0; } __except (av_filter(GetExceptionInformation())) { got = 1; }
    printf("access write %d %llx %llu %llx\n", got, g_av[0], g_av[1], g_av[2]);
    __try { got = peek((volatile int *)0x88); } __except (av_filter(GetExceptionInformation())) { got = 2; }
    printf("access read %d %llx %llu %llx\n", got, g_av[0], g_av[1], g_av[2]);
    __try { inner(); } __except (1) { g_order[g_n++] = 3; }
    printf("unwind");
    for (int i = 0; i < g_n; i++) printf(" %d", g_order[i]);
    printf("\n");
    volatile int rounds = 0;
    int r = _setjmp(g_jb);
    rounds++;
    if (r < 3) jump_out(r + 1);
    printf("longjmp %d %d\n", r, (int)rounds);
    int t = 3; void *h = CreateThread(0, 0, thread_main, &t, 0, 0);
    WaitForSingleObject(h, 0xffffffffu); CloseHandle(h);
    printf("thread %d\n", t);
    g_main_fiber = ConvertThreadToFiber(0);
    g_fiber = CreateFiber(0, fiber_main, (void *)5);
    for (int i = 0; i < 3; i++) { SwitchToFiber(g_fiber); g_fib_steps[g_nfs++] = i; }
    DeleteFiber(g_fiber);
    printf("fibers");
    for (int i = 0; i < g_nfs; i++) printf(" %d", g_fib_steps[i]);
    printf("\n");
    printf("math %.6f %.6f %.1f\n", pow(1.5, 3.25), atan2(-1.0, 2.0), floor(-2.5));
    double v[6] = {3.5, -1.0, 2.25, 9.0, 0.5, -7.75};
    qsort(v, 6, sizeof v[0], cmp_desc);
    char buf[128]; sprintf(buf, "%.2f %.2f %.2f %.2f %.2f %.2f", v[0], v[1], v[2], v[3], v[4], v[5]);
    printf("sorted %s\n", buf);
    printf("done\n");
    return 0;
}
int _fltused = 0x9875;   /* the marker a floating point program links against (no C runtime library here) */
void mainCRTStartup(void) { ExitProcess((unsigned)main()); }
