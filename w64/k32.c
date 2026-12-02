#include "w64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/sysctl.h>
#include <mach/mach_time.h>
#include <malloc/malloc.h>
extern const w64_mod *w64_main;
void *w64_module(const char *), *w64_proc(void *, const char *);
#define K(nm, ret, ...) W64(KERNEL32, nm, ret, __VA_ARGS__)
static void err(uint32_t e) { *(uint32_t *)(w64_teb() + 0x68) = e; }
/* handles: 0x100+fd = file; pointers below are objects */
typedef struct { int kind; pthread_t t; int done; uint32_t code; int susp, nsusp; uint32_t tid; pthread_mutex_t m; pthread_cond_t c; void *f, *arg; int fd; uint64_t size; } obj;
void w64_wake(void);
static __thread obj *g_self;
void w64_tend(uint32_t r) { obj *o = g_self; if (!o) return; pthread_mutex_lock(&o->m); o->done = 1; o->code = r; pthread_cond_broadcast(&o->c); pthread_mutex_unlock(&o->m); w64_wake(); }
K(ExitThread, void, uint32_t r) { w64_tend(r); pthread_exit(0); }
K(FreeLibraryAndExitThread, void, void *h, uint32_t r) { w64_tend(r); pthread_exit(0); }
static obj *g_th[1024]; static pthread_mutex_t g_thm = PTHREAD_MUTEX_INITIALIZER;
static void reg(obj *o) { uint64_t t; pthread_threadid_np(0, &t); o->tid = (uint32_t)t; pthread_mutex_lock(&g_thm); for (int i = 0; i < 1024; i++) if (!g_th[i] || g_th[i]->done) { g_th[i] = o; break; } pthread_mutex_unlock(&g_thm); }
static void *trun(void *p) { obj *o = p; g_self = o; w64_thread_attach(); reg(o); pthread_mutex_lock(&o->m); while (o->susp) pthread_cond_wait(&o->c, &o->m); pthread_mutex_unlock(&o->m); uint32_t r = ((WINAPI64 uint32_t (*)(void *))A64_FN(o->f))(o->arg); pthread_mutex_lock(&o->m); o->done = 1; o->code = r; pthread_cond_broadcast(&o->c); pthread_mutex_unlock(&o->m); w64_wake(); return 0; }
static uint64_t thr(void *f, void *arg, uint32_t *id, uint64_t stk, int susp) {
    obj *o = calloc(1, sizeof *o); o->susp = susp; o->kind = 1; o->f = f; o->arg = arg; pthread_mutex_init(&o->m, 0); pthread_cond_init(&o->c, 0);
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, stk < (1 << 20) ? 1 << 20 : (stk + 0xffff) & ~0xffffull); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&o->t, &a, trun, o)) { free(o); return 0; }
    uint64_t t; pthread_threadid_np(o->t, &t); if (id) *id = (uint32_t)t; return (uint64_t)o; }
uint64_t w64_thread(void *f, void *arg, uint32_t *id, uint64_t stk) { return thr(f, arg, id, stk, 0); }
uint64_t w64_thread_fl(void *f, void *arg, uint32_t *id, uint64_t stk, uint32_t fl) { return thr(f, arg, id, stk, fl >> 2 & 1); }
K(CreateThread, uint64_t, void *sa, uint64_t stk, void *f, void *arg, uint32_t fl, uint32_t *id) { return w64_thread_fl(f, arg, id, stk, fl); }
uint32_t w64_wait1(void *, uint32_t); void w64_wake(void);
K(WaitForSingleObject, uint32_t, void *o, uint32_t ms) { return w64_wait1(o, ms); }
void w64_timer_close(void *);
void w64_unname(uint64_t);
K(CloseHandle, int, uint64_t h) { if (h > 0x10000) w64_unname(h); w64_timer_close((void *)h); if (h >= 0x100 && h < 0x10000) return !close((int)h - 0x100); return 1; }
/* condition variables live in the program's 8-byte slot as a pointer */
static pthread_cond_t *cvp(void **v) { static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; if (!__atomic_load_n(v, __ATOMIC_ACQUIRE)) { pthread_mutex_lock(&m); if (!*v) { pthread_cond_t *c = malloc(sizeof *c); pthread_cond_init(c, 0); __atomic_store_n(v, c, __ATOMIC_RELEASE); } pthread_mutex_unlock(&m); } return *v; }
K(InitializeConditionVariable, void, void **v) { *v = 0; }
K(WakeConditionVariable, void, void **v) { pthread_cond_signal(cvp(v)); }
K(WakeAllConditionVariable, void, void **v) { pthread_cond_broadcast(cvp(v)); }
K(SleepConditionVariableCS, int, void **v, pthread_mutex_t **cs, uint32_t ms) {
    if (ms == 0xffffffff) return !pthread_cond_wait(cvp(v), *cs);
    struct timespec ts = {ms / 1000, ms % 1000 * 1000000}; if (pthread_cond_timedwait_relative_np(cvp(v), *cs, &ts)) { err(1460); return 0; } return 1; }
K(InitializeCriticalSectionAndSpinCount, int, pthread_mutex_t **c, uint32_t n) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); *c = malloc(sizeof **c); pthread_mutex_init(*c, &a); return 1; }
static uint8_t g_tlsu[1088];   /* 64 slots in the thread block, the rest behind its expansion pointer */
static uint64_t *tlsp(uint32_t i, int make) { uint8_t *t = w64_teb(); if (i < 64) return (uint64_t *)(t + 0x1480) + i; uint64_t **x = (uint64_t **)(t + 0x1780); if (!*x && make) *x = calloc(1024, 8); return *x ? *x + (i - 64) : 0; }
int w64_jit(void);
K(TlsAlloc, uint32_t, void) { for (uint32_t i = 0; i < 1088; i++) if (!__sync_lock_test_and_set(&g_tlsu[i], 1)) { *tlsp(i, 1) = 0; return i; } err(259); return 0xffffffff; }
K(TlsFree, int, uint32_t i) { if (i >= 1088) return 0; g_tlsu[i] = 0; return 1; }
K(TlsGetValue, uint64_t, uint32_t i) { if (i >= 1088) { err(87); return 0; } err(0); uint64_t *p = tlsp(i, 0); return p ? *p : 0; }
K(TlsSetValue, int, uint32_t i, uint64_t v) { if (i >= 1088) { err(87); return 0; } *tlsp(i, 1) = v; 
#ifndef __aarch64__
    if (i < 64 && w64_jit()) { uint64_t o = 0x1480 + i * 8; __asm__ volatile("movq %0, %%gs:(%1)" : : "r"(v), "r"(o)); }
#endif
    return 1; }
K(SetLastError, void, uint32_t e) { err(e); }
K(EncodePointer, void *, void *p) { return p; }
K(DecodePointer, void *, void *p) { return p; }
K(GetCurrentProcessId, uint32_t, void) { return getpid(); }
K(GetCurrentThreadId, uint32_t, void) { return *(uint32_t *)(w64_teb() + 0x48); }
K(GetSystemTimeAsFileTime, void, uint64_t *t) { struct timeval v; gettimeofday(&v, 0); *t = (v.tv_sec * 1000000ull + v.tv_usec) * 10 + 116444736000000000ull; }
K(QueryPerformanceCounter, int, int64_t *v) { *v = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 100; return 1; }
K(QueryPerformanceFrequency, int, int64_t *v) { *v = 10000000; return 1; }
K(GetTickCount, uint32_t, void) { return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000); }
K(GetTickCount64, uint64_t, void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000; }
K(TerminateProcess, int, void *p, uint32_t c) { fprintf(stderr, "w64: TerminateProcess(%u) from %p\n", c, __builtin_return_address(0)); fflush(0); _exit(c); }
/* lock-free list: one lock is enough for correctness */
static pthread_mutex_t g_sl = PTHREAD_MUTEX_INITIALIZER;
K(InterlockedPushEntrySList, void *, void **h, void **e) { pthread_mutex_lock(&g_sl); void *o = h[1]; *e = o; h[1] = e; pthread_mutex_unlock(&g_sl); return o; }
K(InterlockedFlushSList, void *, void **h) { pthread_mutex_lock(&g_sl); void *o = h[1]; h[1] = 0; pthread_mutex_unlock(&g_sl); return o; }
K(InitializeSListHead, void, void **h) { h[0] = h[1] = 0; }
/* the program's own folder (W64_SUB below C:\\daisy), the current folder, and full names with . and .. taken out */
const char *w64_exedir(void) { static char b[512]; if (!b[0]) { const char *s = getenv("W64_SUB"); snprintf(b, 512, "C:\\daisy%s%s", s && *s ? "\\" : "", s ? s : ""); for (char *q = b; *q; q++) if (*q == '/') *q = '\\'; } return b; }
const char *w64_cwdwin(void) { static __thread char b[1100]; char c[1024], r[1024]; const char *e = getenv("W64_ROOT"); if (!getcwd(c, 1024)) return "C:\\daisy"; if (e && realpath(e, r)) { size_t n = strlen(r); if (!strncmp(c, r, n) && (!c[n] || c[n] == '/')) snprintf(b, 1100, "C:\\daisy%s", c + n); else snprintf(b, 1100, "C:%s", c); } else snprintf(b, 1100, "C:\\daisy"); for (char *q = b; *q; q++) if (*q == '/') *q = '\\'; return b; }
int w64_fullpath(const char *n, char *o, int c) { char t[2300]; if (!strncmp(n, "\\\\", 2) || !strncmp(n, "//", 2)) { int k = snprintf(o, c, "%s", n); return k; } if (n[0] && n[1] == ':') snprintf(t, sizeof t, "%s", n); else if (n[0] == '\\' || n[0] == '/') snprintf(t, sizeof t, "C:%s", n); else snprintf(t, sizeof t, "%s\\%s", w64_cwdwin(), n); int slash = 0, k = 0; for (char *q = t; *q; q++) if (*q == '/') *q = '\\'; size_t tl = strlen(t); slash = tl > 3 && t[tl - 1] == '\\';
    o[0] = t[0]; o[1] = ':'; k = 2; char *p = t + 2, *seg; while ((seg = strsep(&p, "\\"))) { if (!*seg || !strcmp(seg, ".")) continue; if (!strcmp(seg, "..")) { while (k > 2 && o[--k] != '\\') ; if (k < 2) k = 2; continue; } if (k + (int)strlen(seg) + 2 >= c) break; o[k++] = '\\'; strcpy(o + k, seg); k += strlen(seg); } if (k == 2 || slash) o[k++] = '\\'; o[k] = 0; return k; }
static void nar(const uint16_t *w, char *b, int n) { int i = 0; for (; w[i] && i < n - 1; i++) b[i] = (char)w[i]; b[i] = 0; }
K(GetModuleHandleW, void *, const uint16_t *n) { if (!n) return (void *)(w64_main ? w64_main->base : 0); char b[128]; nar(n, b, 128); return w64_module(b); }
K(LoadLibraryExW, void *, const uint16_t *n, void *f, uint32_t fl) { char b[1024]; nar(n, b, 1024); void *h = w64_module(b); if (!h) err(126); return h; }
K(LoadLibraryExA, void *, const char *n, void *f, uint32_t fl) { void *h = w64_module(n); if (!h) err(126); return h; }
K(FreeLibrary, int, void *h) { return 1; }
K(GetModuleFileNameA, uint32_t, void *h, char *b, uint32_t n) { const char *nm = w64_main ? w64_main->name : "app.exe"; const w64_mod *w64_mod_at(uint64_t), *q = h ? w64_mod_at((uint64_t)h) : 0; if (q) nm = q->name; else if (h && (uint64_t)h > 0x10000) nm = h; char s[512]; int k = snprintf(s, 512, "%s\\%s", w64_exedir(), nm); for (int i = 0; i <= k && i < (int)n; i++) b[i] = s[i]; if (k >= (int)n) { if (n) b[n - 1] = 0; err(122); return n; } return k; }
K(GetModuleFileNameW, uint32_t, void *h, uint16_t *b, uint32_t n) { const char *nm = w64_main ? w64_main->name : "app.exe"; const w64_mod *w64_mod_at(uint64_t), *q = h ? w64_mod_at((uint64_t)h) : 0; if (q) nm = q->name; else if (h && (uint64_t)h > 0x10000) nm = h; char s[512]; int k = snprintf(s, 512, "%s\\%s", w64_exedir(), nm); for (int i = 0; i <= k && i < (int)n; i++) b[i] = s[i]; if (k >= (int)n) { if (n) b[n - 1] = 0; err(122); return n; } return k; }
K(GetSystemInfo, void, uint32_t *s) { memset(s, 0, 48); s[0] = 9; s[1] = 4096; ((uint64_t *)s)[1] = 0x10000; ((uint64_t *)s)[2] = 0x7ffffffeffffull; int n = 1; size_t z = 4; sysctlbyname("hw.logicalcpu", &n, &z, 0, 0); ((uint64_t *)s)[3] = n >= 64 ? ~0ull : (1ull << n) - 1; s[8] = n; s[9] = 8664; s[10] = 0x10000; ((uint16_t *)s)[22] = 6; }
K(GlobalMemoryStatusEx, int, uint32_t *s) { uint64_t m = 0; size_t z = 8; sysctlbyname("hw.memsize", &m, &z, 0, 0); uint64_t *q = (uint64_t *)s; s[1] = 50; q[1] = m; q[2] = m / 2; q[3] = m * 2; q[4] = m; q[5] = 0x7ffffffe0000ull; q[6] = q[5] / 2; return 1; }
K(GetCPInfo, int, uint32_t cp, uint32_t *i) { memset(i, 0, 20); i[0] = 1; ((uint8_t *)i)[4] = '?'; return 1; }
K(GetConsoleMode, int, void *h, uint32_t *m) { err(6); return 0; }
K(GetFileType, uint32_t, uint64_t h) { struct stat s; if (h < 0x100 || fstat((int)h - 0x100, &s)) return 0; return S_ISREG(s.st_mode) ? 1 : S_ISCHR(s.st_mode) ? 2 : 3; }
static uint64_t wft(struct timespec t) { return ((uint64_t)t.tv_sec + 11644473600ull) * 10000000ull + t.tv_nsec / 100; }
static uint32_t wattr(const struct stat *s) { return S_ISDIR(s->st_mode) ? 0x10 : s->st_mode & 0222 ? 0x80 : 1; }
K(GetFileInformationByHandle, int, uint64_t h, uint8_t *o) { struct stat s; if (h < 0x100 || h > 0xffff || fstat((int)h - 0x100, &s)) { err(6); return 0; } memset(o, 0, 52); uint32_t v = wattr(&s); memcpy(o, &v, 4); uint64_t t[3] = {wft(s.st_birthtimespec), wft(s.st_atimespec), wft(s.st_mtimespec)}; memcpy(o + 4, t, 24); v = s.st_dev; memcpy(o + 28, &v, 4); v = (uint32_t)(s.st_size >> 32); memcpy(o + 32, &v, 4); v = (uint32_t)s.st_size; memcpy(o + 36, &v, 4); v = s.st_nlink; memcpy(o + 40, &v, 4); v = (uint32_t)(s.st_ino >> 32); memcpy(o + 44, &v, 4); v = (uint32_t)s.st_ino; memcpy(o + 48, &v, 4); return 1; }
K(GetFileInformationByHandleEx, int, uint64_t h, int c, uint8_t *o, uint32_t n) { struct stat s; if (h < 0x100 || h > 0xffff || fstat((int)h - 0x100, &s)) { err(6); return 0; } static const uint8_t need[] = {40, 24, 0, 0, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 24}; if (c < 0 || c > 18 || !need[c]) { err(87); return 0; } if (n < need[c]) { err(24); return 0; } memset(o, 0, need[c]); uint64_t t[4] = {wft(s.st_birthtimespec), wft(s.st_atimespec), wft(s.st_mtimespec), wft(s.st_ctimespec)}; uint32_t at = wattr(&s), ln = s.st_nlink;
    if (c == 0) { memcpy(o, t, 32); memcpy(o + 32, &at, 4); } else if (c == 1) { uint64_t z[2] = {(uint64_t)s.st_blocks * 512, s.st_size}; memcpy(o, z, 16); memcpy(o + 16, &ln, 4); o[21] = S_ISDIR(s.st_mode) != 0; } else if (c == 9) memcpy(o, &at, 4); else { uint64_t z[2] = {s.st_dev, s.st_ino}; memcpy(o, z, 16); } return 1; }
K(SetConsoleCtrlHandler, int, void *f, int a) { return 1; }
K(SetPriorityClass, int, void *p, uint32_t c) { return 1; }
K(FormatMessageA, uint32_t, uint32_t f, void *s, uint32_t e, uint32_t l, char *b, uint32_t n, void *a) { return f & 0x100 ? 0 : snprintf(b, n, "Windows error %u", e); }
K(GetTempPathA, uint32_t, uint32_t n, char *b) { return snprintf(b, n, "/tmp/"); }
K(MultiByteToWideChar, int, uint32_t cp, uint32_t fl, const uint8_t *s, int n, uint16_t *o, int cap) {
    int k = 0; if (n < 0) n = (int)strlen((char *)s) + 1;
    for (int i = 0; i < n;) { uint32_t c = s[i++]; int x = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0; if (x) { c &= 0x3f >> x; while (x-- && i < n) c = c << 6 | (s[i++] & 63); }
        int u = c > 0xffff ? 2 : 1; if (cap) { if (k + u > cap) { err(122); return 0; } if (u == 2) { o[k] = 0xd800 + ((c - 0x10000) >> 10); o[k + 1] = 0xdc00 + ((c - 0x10000) & 0x3ff); } else o[k] = c; } k += u; }
    return k; }
K(WideCharToMultiByte, int, uint32_t cp, uint32_t fl, const uint16_t *s, int n, uint8_t *o, int cap, void *d, int *used) {
    int k = 0; if (n < 0) { n = 0; while (s[n]) n++; n++; }
    for (int i = 0; i < n; i++) { uint32_t c = s[i]; if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00); uint8_t b[4]; int u;
        if (c < 0x80) { b[0] = c; u = 1; } else if (c < 0x800) { b[0] = 0xc0 | c >> 6; b[1] = 0x80 | (c & 63); u = 2; } else if (c < 0x10000) { b[0] = 0xe0 | c >> 12; b[1] = 0x80 | (c >> 6 & 63); b[2] = 0x80 | (c & 63); u = 3; } else { b[0] = 0xf0 | c >> 18; b[1] = 0x80 | (c >> 12 & 63); b[2] = 0x80 | (c >> 6 & 63); b[3] = 0x80 | (c & 63); u = 4; }
        if (cap) { if (k + u > cap) { err(122); return 0; } memcpy(o + k, b, u); } k += u; }
    if (used) *used = 0; return k; }
K(GetProcessHeap, void *, void) { return (void *)0x7000; }
K(HeapCreate, void *, uint32_t f, uint64_t a, uint64_t b) { return (void *)0x7010; }
K(HeapDestroy, int, void *h) { return 1; }
K(HeapAlloc, void *, void *h, uint32_t f, uint64_t n) { return calloc(1, n ? n : 1); }   /* always zeroed: see msvcrt malloc */
K(HeapReAlloc, void *, void *h, uint32_t f, void *p, uint64_t n) { size_t old = malloc_size(p); if (f & 0x10) return n <= old ? p : 0; uint8_t *q = realloc(p, n ? n : 1); if (q && (f & 8) && n > old) memset(q + old, 0, n - old); return q; }
K(HeapFree, int, void *h, uint32_t f, void *p) { free(p); return 1; }
K(LocalAlloc, void *, uint32_t f, uint64_t n) { return f & 0x40 ? calloc(1, n) : malloc(n); }
K(LocalFree, void *, void *p) { free(p); return 0; }
/* reserve and commit are the same here: memory is only used when touched. Placement at 64 KB like Windows. */
static struct { uint64_t a, n; } g_va[16384]; static pthread_mutex_t g_vam = PTHREAD_MUTEX_INITIALIZER;
/* a program whose own engine makes code (Unity with Mono) is built with --jit; nothing else may have writable code */
int w64_jit(void) { static int v = -1; if (v < 0) v = getenv("W64_JIT") && atoi(getenv("W64_JIT")); return v; }
int w64_is_code(uint64_t a);
/* On arm64 the program's code runs as lifted blocks, never from its own pages: they are never executable, so a jump into
   them faults and is handled (a64glue.c). Executable requests become readable ones there. */
#if defined(__aarch64__)
#define PX 0
#else
#define PX PROT_EXEC
#endif
static int prot(uint32_t p) { switch (p & 0xff) { case 1: return PROT_NONE; case 2: return PROT_READ; case 4: case 8: return PROT_READ | PROT_WRITE; case 0x10: case 0x20: return PROT_READ | PX; case 0x40: case 0x80: if (w64_jit()) return PROT_READ | PROT_WRITE | PX; return -1; default: return -1; } }
/* Windows pages are 4 KB; Apple silicon pages are 16 KB. hp_lo/hp_hi widen a range to whole host pages (equal on Intel). */
static uint64_t hp_lo(uint64_t a) { uint64_t ps = (uint64_t)getpagesize(); return a & ~(ps - 1); }
static uint64_t hp_hi(uint64_t a) { uint64_t ps = (uint64_t)getpagesize(); return (a + ps - 1) & ~(ps - 1); }
int w64_has_luajit(void);
K(VirtualAlloc, void *, uint64_t a, uint64_t n, uint32_t t, uint32_t p) {
    if ((t & 0x100000) && w64_has_luajit()) {   /* LuaJIT's code memory: refused, so it keeps running Lua in its interpreter */
        static int once; if (!once++) fprintf(stderr, "w64: LuaJIT found: its compiler stays off and Lua runs in its interpreter\n");
        err(8); return 0;
    }
    int pr = prot(p); if (pr < 0) { static int once; if (!once++) fprintf(stderr, "w64: memory for run-time code refused; the program must use its built-in path\n"); err(5); return 0; }
    if (!n || n > 1ull << 46 || a > 1ull << 47) { err(87); return 0; }
    if (a && (t & 0x2000)) { n += a & 0xffff; a &= ~0xffffull; }   /* a reservation starts on the 64 KB allocation granularity, as on Windows */
    n = ((a & 4095) + n + 4095) & ~4095ull; a &= ~4095ull; pthread_mutex_lock(&g_vam); void *r = 0;
    for (int i = 0; a && i < 16384; i++) if (g_va[i].n && a >= g_va[i].a && a + n <= g_va[i].a + g_va[i].n) { if (t & 0x2000) { pthread_mutex_unlock(&g_vam); err(487); return 0; } if (t & 0x1000) { uint64_t lo = hp_lo(a), hi = hp_hi(a + n);   /* a host page shared with other Windows pages keeps read+write */
        if (mprotect((void *)lo, hi - lo, (lo != a || hi != a + n) ? pr | PROT_READ | PROT_WRITE : pr) == 0) r = (void *)a; } pthread_mutex_unlock(&g_vam); return r; }
    if (a) { uint64_t w = hp_lo(a), wn = hp_hi(a + n) - w; void *q = mmap((void *)w, wn, t & 0x1000 ? pr : PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (q != (void *)w) { if (q != MAP_FAILED) munmap(q, wn); r = 0; } else { r = (void *)a; n = a + n - w; a = w; } }
    else { /* well above 4 GB, where Windows puts them: engines compress pointers on that assumption */ static uint64_t hint = 0x20000000000ull; uint8_t *m = mmap((void *)hint, n + 0x10000, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0); if (m != MAP_FAILED) { if ((uint64_t)m >= hint && (uint64_t)m < hint + (1ull << 40)) hint = (uint64_t)m + n + 0x10000; uint64_t b = ((uint64_t)m + 0xffff) & ~0xffffull; if (b > (uint64_t)m) munmap(m, b - (uint64_t)m); uint64_t e = (uint64_t)m + n + 0x10000; if (e > b + n) munmap((void *)(b + n), e - b - n); if (t & 0x1000) mprotect((void *)b, n, pr); r = (void *)b; } }
    if (r) { int i = 0; while (i < 16384 && g_va[i].n) i++; if (i < 16384) { g_va[i].a = a ? a : (uint64_t)r; g_va[i].n = hp_hi(n); } } else err(8);
    if (getenv("W64_VA")) fprintf(stderr, "VA %llx+%llx t%x p%x -> %p\n", a, n, t, p, r);
    pthread_mutex_unlock(&g_vam); return r; }
int w64_is_code(uint64_t a) { if (!w64_jit()) return 0; for (int i = 0; i < 16384; i++) if (g_va[i].n && a - g_va[i].a < g_va[i].n) return 1; return 0; }
K(VirtualFree, int, uint64_t a, uint64_t n, uint32_t t) { if (getenv("W64_VA")) fprintf(stderr, "VF %llx+%llx t%x\n", a, n, t); int ok = 0; pthread_mutex_lock(&g_vam); for (int i = 0; i < 16384; i++) if (g_va[i].n && a >= g_va[i].a && a < g_va[i].a + g_va[i].n) { if (t & 0x8000) { munmap((void *)g_va[i].a, g_va[i].n); g_va[i].n = 0; } else { uint64_t end = g_va[i].a + g_va[i].n, s = a & ~4095ull, e; if (!n) { s = g_va[i].a; e = end; } else { if (n > end - a) break; e = (a + n + 4095) & ~4095ull; } s = hp_hi(s); e = hp_lo(e);   /* only whole host pages are dropped: a shared one still holds committed Windows pages */
            if (e > s && mmap((void *)s, e - s, PROT_NONE, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0) == MAP_FAILED) break; } ok = 1; break; } pthread_mutex_unlock(&g_vam); return ok; }
K(DisableThreadLibraryCalls, int, void *h) { return 1; }
const char *w64_pgetenv(const char *); char **w64_penv(void); void w64_penv_changed(void);
K(GetEnvironmentVariableA, uint32_t, const char *n, char *b, uint32_t c) { const char *v = w64_pgetenv(n); if (!v) { err(203); return 0; } return snprintf(b, c, "%s", v); }
K(OutputDebugStringA, void, const char *s) { fprintf(stderr, "%s", s); }
K(GetVersion, uint32_t, void) { return 0x4a61000a; }
K(lstrcmpiA, int, const char *a, const char *b) { return strcasecmp(a, b); }
/* There is no registry, except the values Steam sets on Windows, which the Steam bridge (steam64.m) gives when a
   game has it; these weak definitions answer "missing" for every other program. */
__attribute__((weak)) int w64_steam_regkey(const char *k) { return 0; }
__attribute__((weak)) int w64_steam_regval(int key, const char *name, uint32_t *type, uint8_t *buf, uint32_t *len) { return 2; }
#define ST_KEY0 0x5700   /* handles: ST_KEY0 + 1 = Software\Valve\Steam, + 2 = its ActiveProcess */
static int reg_open(void *k, const char *s, void **h) {
    char p[300]; uintptr_t kk = (uintptr_t)k;
    if (kk == ST_KEY0 + 1) snprintf(p, sizeof p, "software\\valve\\steam\\%s", s ? s : ""); else snprintf(p, sizeof p, "%s", s ? s : "");
    size_t n = strlen(p); while (n && p[n - 1] == '\\') p[--n] = 0;
    int r = (kk == ST_KEY0 + 1 && (!s || !*s)) ? 1 : w64_steam_regkey(p);
    if (!r) return 2;
    if (h) *h = (void *)(uintptr_t)(ST_KEY0 + r); return 0;
}
W64(advapi32, RegOpenKeyExA, int, void *k, const char *s, uint32_t o, uint32_t a, void **h) { return reg_open(k, s, h); }
W64(advapi32, RegOpenKeyExW, int, void *k, const uint16_t *s, uint32_t o, uint32_t a, void **h) { char b[300]; int i = 0; for (; s && s[i] && i < 299; i++) b[i] = (char)s[i]; b[i] = 0; return reg_open(k, b, h); }
W64(advapi32, RegOpenKeyA, int, void *k, const char *s, void **h) { return reg_open(k, s, h); }
W64(advapi32, RegCloseKey, int, void *k) { return 0; }
W64(advapi32, RegQueryValueExA, int, void *k, const char *n, void *r, uint32_t *t, uint8_t *d, uint32_t *s) {
    uintptr_t kk = (uintptr_t)k; if (kk != ST_KEY0 + 1 && kk != ST_KEY0 + 2) return 2;
    return w64_steam_regval((int)(kk - ST_KEY0), n, t, d, s);
}
W64(advapi32, RegQueryValueExW, int, void *k, const uint16_t *n, void *r, uint32_t *t, uint8_t *d, uint32_t *s) {
    uintptr_t kk = (uintptr_t)k; if (kk != ST_KEY0 + 1 && kk != ST_KEY0 + 2) return 2;
    char nb[64]; int i = 0; for (; n && n[i] && i < 63; i++) nb[i] = (char)n[i]; nb[i] = 0;
    uint8_t v[600]; uint32_t ty = 0, len = sizeof v; int e = w64_steam_regval((int)(kk - ST_KEY0), nb, &ty, v, &len); if (e) return e;
    uint32_t need = ty == 1 ? 2 * len : len;            /* REG_SZ is given back in UTF-16 */
    if (t) *t = ty; if (!s) return 0;
    if (d && *s < need) { *s = need; return 234; }
    if (d) { if (ty == 1) for (uint32_t j = 0; j < len; j++) ((uint16_t *)d)[j] = v[j]; else memcpy(d, v, len); }
    *s = need; return 0;
}
K(GetFullPathNameA, uint32_t, const char *n, uint32_t c, char *b, char **fp) { char t[1100]; int k = w64_fullpath(n, t, 1100); if (!b || c <= (uint32_t)k) return k + 1; strcpy(b, t); if (fp) { char *r = strrchr(b, '\\'); *fp = r ? r + 1 : b; } return k; }
K(LCMapStringW, int, uint32_t l, uint32_t f, const uint16_t *s, int n, uint16_t *o, int c) { if (n < 0) { n = 0; while (s[n]) n++; n++; } if (!c) return n; if (c < n) { err(122); return 0; } for (int i = 0; i < n && i < c; i++) o[i] = s[i] < 128 ? (f & 0x100 ? tolower(s[i]) : f & 0x200 ? toupper(s[i]) : s[i]) : s[i]; return n; }
/* files: C:\daisy is the program's folder (W64_ROOT, default the current directory); handles are 0x100 + descriptor */
static int hpath(const char *w, char *o, int n) { const char *r = getenv("W64_ROOT"); int k; if (!strncmp(w, "\\\\?\\", 4)) w += 4; if ((!strncasecmp(w, "C:\\daisy", 8) || !strncasecmp(w, "C:/daisy", 8)) && !w[8]) k = snprintf(o, n, "%s", r ? r : "."); else if (!strncasecmp(w, "C:\\daisy\\", 9) || !strncasecmp(w, "C:/daisy/", 9)) k = snprintf(o, n, "%s/%s", r ? r : ".", w + 9); else k = snprintf(o, n, "%s", w[0] && w[1] == ':' ? w + 2 : w); if (k < 0 || k >= n) { err(206); return 0; } for (char *q = o; *q; q++) if (*q == '\\') *q = '/'; return 1; }
int w64_hpath(const char *w, char *o, int n) { return hpath(w, o, n); }
static int wide(const uint16_t *w, char *o, int n) { if (!w || !w_KERNEL32_WideCharToMultiByte(65001, 0, w, -1, (uint8_t *)o, n, 0, 0)) { err(206); return 0; } return 1; }
static void herr(void) { err(errno == ENOENT ? 2 : errno == EACCES ? 5 : errno == EEXIST ? 80 : errno == ENOTDIR ? 3 : 31); }
static uint64_t cfile(const char *w, uint32_t acc, uint32_t disp) {
    char p[1024]; if (!hpath(w, p, 1024)) return ~0ull; int fl = (acc & 0x40000000) || (acc & 2) ? ((acc & 0x80000000) || (acc & 1) ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (acc & 0x10000000) fl = O_RDWR;
    int had = access(p, F_OK) == 0; if (disp == 1) fl |= O_CREAT | O_EXCL; else if (disp == 2) fl |= O_CREAT | O_TRUNC; else if (disp == 4) fl |= O_CREAT; else if (disp == 5) fl |= O_TRUNC;
    int d = open(p, fl, 0644); if (d < 0) { herr(); return ~0ull; } err(had && (disp == 2 || disp == 4) ? 183 : 0); return 0x100 + d; }
K(CreateFileA, uint64_t, const char *n, uint32_t acc, uint32_t sh, void *sa, uint32_t disp, uint32_t fl, void *t) { return cfile(n, acc, disp); }
K(CreateFileW, uint64_t, const uint16_t *n, uint32_t acc, uint32_t sh, void *sa, uint32_t disp, uint32_t fl, void *t) { char b[1024]; if (!wide(n, b, 1024)) return ~0ull; return cfile(b, acc, disp); }
#define FD(h) ((int)(h) - 0x100)
K(ReadFile, int, uint64_t h, void *b, uint32_t n, uint32_t *got, uint64_t *ov) { ssize_t r = ov ? pread(FD(h), b, n, ov[2]) : read(FD(h), b, n); if (got) *got = r < 0 ? 0 : (uint32_t)r; if (r < 0) { herr(); return 0; } if (ov) { ov[0] = 0; ov[1] = r; if (!r && n) { err(38); return 0; } } return 1; }
K(WriteFile, int, uint64_t h, const void *b, uint32_t n, uint32_t *got, uint64_t *ov) { ssize_t r = ov ? pwrite(FD(h), b, n, ov[2]) : write(FD(h), b, n); if (got) *got = r < 0 ? 0 : (uint32_t)r; if (r < 0) { herr(); return 0; } return 1; }
K(GetFileSizeEx, int, uint64_t h, int64_t *o) { struct stat s; if (fstat(FD(h), &s)) { herr(); return 0; } *o = s.st_size; return 1; }
K(GetFileSize, uint32_t, uint64_t h, uint32_t *hi) { struct stat s; if (fstat(FD(h), &s)) { herr(); return ~0u; } if (hi) *hi = (uint32_t)(s.st_size >> 32); err(0); return (uint32_t)s.st_size; }
K(SetFilePointer, uint32_t, uint64_t h, int32_t lo, int32_t *hi, uint32_t m) { int64_t o = hi ? (int64_t)*hi << 32 | (uint32_t)lo : lo; off_t r = lseek(FD(h), o, m); if (r < 0) { err(131); return ~0u; } if (hi) *hi = (int32_t)(r >> 32); err(0); return (uint32_t)r; }
K(SetFilePointerEx, int, uint64_t h, int64_t o, int64_t *n, uint32_t m) { off_t r = lseek(FD(h), o, m); if (r < 0) { err(131); return 0; } if (n) *n = r; return 1; }
K(DeleteFileW, int, const uint16_t *n) { char b[1024], p[1024]; if (!wide(n, b, 1024) || !hpath(b, p, 1024)) return 0; if (unlink(p)) { herr(); return 0; } return 1; }
typedef struct { int kind, fd; uint64_t size; uint32_t prot; } mapobj;
static uint64_t cmap(uint64_t h, uint32_t p, uint64_t n) { mapobj *o = calloc(1, sizeof *o); o->kind = 5; o->prot = p & 0xff; if (h == ~0ull) { char t[] = "/tmp/w64mapXXXXXX"; o->fd = mkstemp(t); unlink(t); if (ftruncate(o->fd, n)) { close(o->fd); free(o); err(8); return 0; } } else { struct stat s; o->fd = dup(FD(h)); fstat(o->fd, &s); if (!n) n = s.st_size; else if (n > (uint64_t)s.st_size && p == 4 && ftruncate(o->fd, n)) { herr(); return 0; } if (!n) { close(o->fd); free(o); err(1006); return 0; } } o->size = n; err(0); return (uint64_t)o; }
K(CreateFileMappingA, uint64_t, uint64_t h, void *sa, uint32_t p, uint32_t hi, uint32_t lo, const void *n) { return cmap(h, p, (uint64_t)hi << 32 | lo); }
K(CreateFileMappingW, uint64_t, uint64_t h, void *sa, uint32_t p, uint32_t hi, uint32_t lo, const void *n) { return cmap(h, p, (uint64_t)hi << 32 | lo); }
static struct { void *p; uint64_t n; } g_mv[1024]; static pthread_mutex_t g_mvm = PTHREAD_MUTEX_INITIALIZER;
static void *mview(mapobj *o, uint32_t acc, uint64_t off, uint64_t n) { if (off & 0xffff) { err(1132); return 0; } if (!n) n = o->size - off; void *r = mmap(0, n, acc & 3 ? PROT_READ | PROT_WRITE : PROT_READ, acc & 1 ? MAP_PRIVATE : MAP_SHARED, o->fd, off); if (r == MAP_FAILED) { err(8); return 0; } pthread_mutex_lock(&g_mvm); for (int i = 0; i < 1024; i++) if (!g_mv[i].p) { g_mv[i].p = r; g_mv[i].n = n; break; } pthread_mutex_unlock(&g_mvm); return r; }
K(MapViewOfFile, void *, mapobj *o, uint32_t acc, uint32_t hi, uint32_t lo, uint64_t n) { return mview(o, acc, (uint64_t)hi << 32 | lo, n); }
K(MapViewOfFileEx, void *, mapobj *o, uint32_t acc, uint32_t hi, uint32_t lo, uint64_t n, void *at) { return mview(o, acc, (uint64_t)hi << 32 | lo, n); }
K(UnmapViewOfFile, int, void *p) { int ok = 0; pthread_mutex_lock(&g_mvm); for (int i = 0; i < 1024; i++) if (g_mv[i].p == p) { munmap(p, g_mv[i].n); g_mv[i].p = 0; ok = 1; break; } pthread_mutex_unlock(&g_mvm); return ok; }
K(FlushViewOfFile, int, void *p, uint64_t n) { return !msync(p, n, MS_SYNC); }
/* events, semaphores, mutexes and waiting on any mix of them: one lock, one condition */
typedef struct { int kind, manual, sig, max; pthread_t owner; int depth; } sobj;
/* named objects: one name is one object inside this program; the second creation says ERROR_ALREADY_EXISTS */
static struct { char n[260]; int kind, refs; uint64_t h; } g_nm[256]; static pthread_mutex_t g_nmm = PTHREAD_MUTEX_INITIALIZER;
static const char *nmkey(const void *n, int wide, char *b) { if (!n) return 0; int i = 0; if (wide) for (const uint16_t *s = n; s[i] && i < 259; i++) b[i] = (char)(s[i] > 126 ? '?' : s[i]); else for (const char *s = n; s[i] && i < 259; i++) b[i] = s[i]; b[i] = 0; if (!strncmp(b, "Local\\", 6)) return b + 6; if (!strncmp(b, "Global\\", 7)) return b + 7; return i ? b : 0; }
static uint64_t named(int kind, const void *n, int wide, uint64_t (^make)(void)) { char b[260]; const char *k = nmkey(n, wide, b); if (!k) { uint64_t h = make ? make() : 0; err(h ? 0 : 2); return h; }
    pthread_mutex_lock(&g_nmm); int fr = -1; uint64_t h = 0; for (int i = 0; i < 256; i++) { if (!g_nm[i].refs) { if (fr < 0) fr = i; continue; } if (strcmp(g_nm[i].n, k)) continue; if (g_nm[i].kind != kind) { pthread_mutex_unlock(&g_nmm); err(6); return 0; } g_nm[i].refs++; h = g_nm[i].h; pthread_mutex_unlock(&g_nmm); err(make ? 183 : 0); return h; }
    if (make) { h = make(); if (fr >= 0 && h) { snprintf(g_nm[fr].n, 260, "%s", k); g_nm[fr].kind = kind; g_nm[fr].refs = 1; g_nm[fr].h = h; } err(0); } else err(2); pthread_mutex_unlock(&g_nmm); return h; }
void w64_unname(uint64_t h) { pthread_mutex_lock(&g_nmm); for (int i = 0; i < 256; i++) if (g_nm[i].refs && g_nm[i].h == h) { g_nm[i].refs--; break; } pthread_mutex_unlock(&g_nmm); }
static pthread_mutex_t g_sm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_sc = PTHREAD_COND_INITIALIZER;
#define EV 10
static uint64_t mkev(int man, int init) { sobj *o = calloc(1, sizeof *o); o->kind = EV; o->manual = man; o->sig = init; err(0); return (uint64_t)o; }
static int known(void *h) { uint64_t v = (uint64_t)h; return v > 0x10000 && v != ~0ull; }
static int tryw(void *h) { sobj *s = h; if (s->kind == 1) return ((obj *)h)->done; if (s->kind == EV) { if (!s->sig) return 0; if (!s->manual) s->sig = 0; return 1; } if (s->kind == EV + 1) { if (!s->sig) return 0; s->sig--; return 1; } if (s->kind == EV + 2) { if (s->depth && !pthread_equal(s->owner, pthread_self())) return 0; s->owner = pthread_self(); s->depth++; return 1; } return 0; }
static int peekw(void *h) { sobj *s = h; if (s->kind == 1) return ((obj *)h)->done; if (s->kind == EV + 2) return !s->depth || pthread_equal(s->owner, pthread_self()); return s->sig > 0; }
static uint32_t waitn(uint32_t n, void **h, int all, uint32_t ms) {
    for (uint32_t i = 0; i < n; i++) if (!known(h[i])) { err(6); return ~0u; }
    uint64_t end = ms == ~0u ? ~0ull : clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + ms * 1000000ull; pthread_mutex_lock(&g_sm);
    for (;;) { if (all) { uint32_t i = 0; while (i < n && peekw(h[i])) i++; if (i == n) { for (i = 0; i < n; i++) tryw(h[i]); pthread_mutex_unlock(&g_sm); return 0; } } else for (uint32_t i = 0; i < n; i++) if (tryw(h[i])) { pthread_mutex_unlock(&g_sm); return i; }
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); if (now >= end) { pthread_mutex_unlock(&g_sm); return 258; } uint64_t d = end - now; if (d > 100000000) d = 100000000; struct timespec ts = {0, (long)d}; pthread_cond_timedwait_relative_np(&g_sc, &g_sm, &ts); } }
void w64_wake(void) { pthread_mutex_lock(&g_sm); pthread_cond_broadcast(&g_sc); pthread_mutex_unlock(&g_sm); }
uint32_t w64_wait1(void *h, uint32_t ms) { return waitn(1, &h, 0, ms); }
K(WaitForMultipleObjects, uint32_t, uint32_t n, void **h, int all, uint32_t ms) { return waitn(n, h, all, ms); }
K(WaitForSingleObjectEx, uint32_t, void *h, uint32_t ms, int al) { return waitn(1, &h, 0, ms); }
K(CreateEventA, uint64_t, void *s, int m, int i, const void *n) { return named(1, n, 0, ^{ return mkev(m, i); }); }
K(CreateEventW, uint64_t, void *s, int m, int i, const void *n) { return named(1, n, 1, ^{ return mkev(m, i); }); }
K(SetEvent, int, sobj *o) { pthread_mutex_lock(&g_sm); o->sig = 1; pthread_cond_broadcast(&g_sc); pthread_mutex_unlock(&g_sm); return 1; }
K(ResetEvent, int, sobj *o) { pthread_mutex_lock(&g_sm); o->sig = 0; pthread_mutex_unlock(&g_sm); return 1; }
static uint64_t mksem(int i, int m) { sobj *o = calloc(1, sizeof *o); o->kind = EV + 1; o->sig = i; o->max = m; err(0); return (uint64_t)o; }
K(CreateSemaphoreA, uint64_t, void *s, int i, int m, const void *n) { return named(2, n, 0, ^{ return mksem(i, m); }); }
K(CreateSemaphoreW, uint64_t, void *s, int i, int m, const void *n) { return named(2, n, 1, ^{ return mksem(i, m); }); }
K(ReleaseSemaphore, int, sobj *o, int n, int32_t *p) { pthread_mutex_lock(&g_sm); int ok = o->sig + n <= o->max; if (p) *p = o->sig; if (ok) { o->sig += n; pthread_cond_broadcast(&g_sc); } pthread_mutex_unlock(&g_sm); if (!ok) err(298); return ok; }
static uint64_t mkmtx(int own) { sobj *o = calloc(1, sizeof *o); o->kind = EV + 2; if (own) { o->owner = pthread_self(); o->depth = 1; } err(0); return (uint64_t)o; }
K(CreateMutexA, uint64_t, void *s, int own, const void *n) { return named(3, n, 0, ^{ return mkmtx(own); }); }
K(CreateMutexW, uint64_t, void *s, int own, const void *n) { return named(3, n, 1, ^{ return mkmtx(own); }); }
K(ReleaseMutex, int, sobj *o) { pthread_mutex_lock(&g_sm); int ok = o->depth && pthread_equal(o->owner, pthread_self()); if (ok && !--o->depth) pthread_cond_broadcast(&g_sc); pthread_mutex_unlock(&g_sm); if (!ok) err(288); return ok; }
K(InitializeCriticalSectionEx, int, pthread_mutex_t **c, uint32_t n, uint32_t f) { return w_KERNEL32_InitializeCriticalSectionAndSpinCount(c, n); }
K(TryEnterCriticalSection, int, pthread_mutex_t **c) { return !pthread_mutex_trylock(*c); }
/* slim locks: the program's 8 bytes hold a pointer, made on first use */
static pthread_rwlock_t *srw(void **v) { static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; if (!__atomic_load_n(v, __ATOMIC_ACQUIRE)) { pthread_mutex_lock(&m); if (!*v) { pthread_rwlock_t *r = malloc(sizeof *r); pthread_rwlock_init(r, 0); __atomic_store_n(v, r, __ATOMIC_RELEASE); } pthread_mutex_unlock(&m); } return *v; }
K(InitializeSRWLock, void, void **v) { *v = 0; }
K(AcquireSRWLockExclusive, void, void **v) { pthread_rwlock_wrlock(srw(v)); }
K(ReleaseSRWLockExclusive, void, void **v) { pthread_rwlock_unlock(srw(v)); }
K(AcquireSRWLockShared, void, void **v) { pthread_rwlock_rdlock(srw(v)); }
K(ReleaseSRWLockShared, void, void **v) { pthread_rwlock_unlock(srw(v)); }
K(SwitchToThread, int, void) { sched_yield(); return 1; }
K(SetThreadPriority, int, void *t, int p) { return 1; }
K(GetCurrentThread, void *, void) { return (void *)-2; }
K(GetModuleHandleExW, int, uint32_t f, const void *n, void **o) { const w64_mod *w64_mod_at(uint64_t); if (!(f & 4) && n) { char b[1024]; nar(n, b, 1024); *o = w64_module(b); if (!*o) err(126); return *o != 0; } const w64_mod *m = f & 4 ? w64_mod_at((uint64_t)n) : w64_main; *o = m ? (void *)m->base : 0; return m != 0; }

/* ---- second group for whole games */
int w64_wide(const uint16_t *w, char *o, int n) { return wide(w, o, n); }
static uint32_t attrs(const char *p) { struct stat s; if (stat(p, &s)) { herr(); return ~0u; } return S_ISDIR(s.st_mode) ? 0x10 : 0x80; }
K(GetFileAttributesW, uint32_t, const uint16_t *n) { char b[1024], p[1024]; return wide(n, b, 1024) && hpath(b, p, 1024) ? attrs(p) : ~0u; }
K(GetFileAttributesA, uint32_t, const char *n) { char p[1024]; return hpath(n, p, 1024) ? attrs(p) : ~0u; }
static uint64_t ft(time_t t) { return t * 10000000ull + 116444736000000000ull; }
K(GetFileAttributesExW, int, const uint16_t *n, int l, uint8_t *o) { char b[1024], p[1024]; struct stat s; if (!wide(n, b, 1024) || !hpath(b, p, 1024)) return 0; if (stat(p, &s)) { herr(); return 0; } uint32_t a = S_ISDIR(s.st_mode) ? 0x10 : 0x80, hi = (uint32_t)(s.st_size >> 32), lo = (uint32_t)s.st_size; uint64_t t[3] = {ft(s.st_ctime), ft(s.st_atime), ft(s.st_mtime)}; memcpy(o, &a, 4); memcpy(o + 4, t, 24); memcpy(o + 28, &hi, 4); memcpy(o + 32, &lo, 4); return 1; }
static int mkd(const char *p) { if (mkdir(p, 0755)) { if (errno == EEXIST) err(183); else herr(); return 0; } return 1; }
K(CreateDirectoryA, int, const char *n, void *s) { char p[1024]; return hpath(n, p, 1024) && mkd(p); }
K(CreateDirectoryW, int, const uint16_t *n, void *s) { char b[1024], p[1024]; return wide(n, b, 1024) && hpath(b, p, 1024) && mkd(p); }
K(RemoveDirectoryA, int, const char *n) { char p[1024]; return hpath(n, p, 1024) && !rmdir(p); }
K(RemoveDirectoryW, int, const uint16_t *n) { char b[1024], p[1024]; return wide(n, b, 1024) && hpath(b, p, 1024) && !rmdir(p); }
K(DeleteFileA, int, const char *n) { char p[1024]; if (!hpath(n, p, 1024) || unlink(p)) { herr(); return 0; } return 1; }
static int mv(const uint16_t *a, const uint16_t *b) { char x[1024], y[1024], p[1024], q[1024]; if (!wide(a, x, 1024) || !wide(b, y, 1024) || !hpath(x, p, 1024) || !hpath(y, q, 1024)) return 0; if (rename(p, q)) { herr(); return 0; } return 1; }
K(MoveFileW, int, const uint16_t *a, const uint16_t *b) { return mv(a, b); }
K(MoveFileExW, int, const uint16_t *a, const uint16_t *b, uint32_t f) { return mv(a, b); }
#include <copyfile.h>
K(CopyFileW, int, const uint16_t *a, const uint16_t *b, int f) { char x[1024], y[1024], p[1024], q[1024]; if (!wide(a, x, 1024) || !wide(b, y, 1024) || !hpath(x, p, 1024) || !hpath(y, q, 1024)) return 0; if ((f && access(q, F_OK) == 0) || copyfile(p, q, 0, COPYFILE_DATA)) { herr(); return 0; } return 1; }
K(SetEndOfFile, int, uint64_t h) { off_t o = lseek(FD(h), 0, SEEK_CUR); return o >= 0 && !ftruncate(FD(h), o); }
K(FlushFileBuffers, int, uint64_t h) { return 1; }
K(GetStdHandle, uint64_t, uint32_t n) { return 0x100 + (n == 0xfffffff6u ? 0 : n == 0xfffffff5u ? 1 : 2); }
static void putwide(const uint16_t *w, uint32_t n) { for (uint32_t i = 0; i < n; i++) fputc(w[i] < 128 ? w[i] : '?', stderr); }
K(WriteConsoleW, int, void *h, const uint16_t *s, uint32_t n, uint32_t *g, void *r) { putwide(s, n); if (g) *g = n; return 1; }
K(WriteConsoleA, int, void *h, const char *s, uint32_t n, uint32_t *g, void *r) { fwrite(s, 1, n, stderr); if (g) *g = n; return 1; }
K(OutputDebugStringW, void, const uint16_t *s) { uint32_t n = 0; while (s[n]) n++; putwide(s, n); }
K(AttachConsole, int, uint32_t p) { err(6); return 0; }
/* find files in one folder with a * or ? pattern */
#include <fnmatch.h>
#include <dirent.h>
typedef struct { int kind; DIR *d; char pat[256], dir[1024]; } fobj;
static int fnext(fobj *f, uint8_t *o, int w) { struct dirent *e; while ((e = readdir(f->d))) { if (fnmatch(f->pat, e->d_name, FNM_CASEFOLD)) continue; char p[2048]; struct stat s; snprintf(p, 2048, "%s/%s", f->dir, e->d_name); if (stat(p, &s)) continue; memset(o, 0, w ? 592 : 320); uint32_t a = S_ISDIR(s.st_mode) ? 0x10 : 0x80, hi = (uint32_t)(s.st_size >> 32), lo = (uint32_t)s.st_size; uint64_t t[3] = {ft(s.st_ctime), ft(s.st_atime), ft(s.st_mtime)}; memcpy(o, &a, 4); memcpy(o + 4, t, 24); memcpy(o + 28, &hi, 4); memcpy(o + 32, &lo, 4); if (w) w_KERNEL32_MultiByteToWideChar(65001, 0, (uint8_t *)e->d_name, -1, (uint16_t *)(o + 44), 260); else strncpy((char *)o + 44, e->d_name, 259); return 1; } err(18); return 0; }
static uint64_t ffirst(const char *n, uint8_t *o, int w) { char p[1024]; if (!hpath(n, p, 1024)) return ~0ull; fobj *f = calloc(1, sizeof *f); char *s = strrchr(p, '/'); snprintf(f->pat, 256, "%s", s ? s + 1 : p); if (s) { *s = 0; snprintf(f->dir, 1024, "%s", p); } else strcpy(f->dir, "."); if (!strcmp(f->pat, "*.*")) strcpy(f->pat, "*"); f->d = opendir(f->dir); if (!f->d) { free(f); err(3); return ~0ull; } if (!fnext(f, o, w)) { closedir(f->d); free(f); err(2); return ~0ull; } return (uint64_t)f; }
K(FindFirstFileA, uint64_t, const char *n, uint8_t *o) { return ffirst(n, o, 0); }
K(FindFirstFileW, uint64_t, const uint16_t *n, uint8_t *o) { char b[1024]; return wide(n, b, 1024) ? ffirst(b, o, 1) : ~0ull; }
K(FindNextFileA, int, fobj *f, uint8_t *o) { return fnext(f, o, 0); }
K(FindNextFileW, int, fobj *f, uint8_t *o) { return fnext(f, o, 1); }
K(FindClose, int, fobj *f) { closedir(f->d); free(f); return 1; }
K(GetFullPathNameW, uint32_t, const uint16_t *n, uint32_t c, uint16_t *o, uint16_t **fp) { char b[1024], t[1100]; if (!wide(n, b, 1024)) return 0; int k = w64_fullpath(b, t, 1100); if (!o || c <= (uint32_t)k) return k + 1; w_KERNEL32_MultiByteToWideChar(65001, 0, (uint8_t *)t, -1, o, c); if (fp) { uint16_t *r = o; for (uint16_t *q = o; *q; q++) if (*q == '\\') r = q + 1; *fp = r; } return k; }
K(GetTempPathW, uint32_t, uint32_t n, uint16_t *o) { return w_KERNEL32_MultiByteToWideChar(65001, 0, (uint8_t *)"C:\\tmp\\", -1, o, n) - 1; }
K(GetCurrentDirectoryW, uint32_t, uint32_t n, uint16_t *o) { return w_KERNEL32_MultiByteToWideChar(65001, 0, (uint8_t *)w64_cwdwin(), -1, o, n) - 1; }
extern int w64_argc; extern char **w64_argv; static uint16_t g_cmdw[4096]; static char g_cmda[4096];
const char *w64_cmdline(void) { if (!g_cmda[0]) { int k = snprintf(g_cmda, 4096, "\"%s\\%s\"", w64_exedir(), w64_main ? w64_main->name : "app.exe"); for (int i = 1; i < w64_argc && k < 4000; i++) k += snprintf(g_cmda + k, 4096 - k, strchr(w64_argv[i], ' ') ? " \"%s\"" : " %s", w64_argv[i]); for (int i = 0; i <= k; i++) g_cmdw[i] = (uint8_t)g_cmda[i]; } return g_cmda; }
K(GetCommandLineA, const char *, void) { return w64_cmdline(); }
K(GetCommandLineW, const uint16_t *, void) { w64_cmdline(); return g_cmdw; }
K(GetStartupInfoA, void, uint8_t *o) { memset(o, 0, 104); o[0] = 104; }
K(GetStartupInfoW, void, uint8_t *o) { memset(o, 0, 104); o[0] = 104; }
K(GetNativeSystemInfo, void, uint32_t *s) { w_KERNEL32_GetSystemInfo(s); }
K(ExitProcess, void, uint32_t c) { fprintf(stderr, "w64: ExitProcess(%u) from %p\n", c, __builtin_return_address(0)); exit(c); }   /* a quiet exit names its caller */
K(IsDebuggerPresent, int, void) { return 0; }
K(SetErrorMode, uint32_t, uint32_t m) { return 0; }
K(SetHandleCount, uint32_t, uint32_t n) { return n; }   /* the old C runtime asks for file handles; there is no limit to raise */
K(MulDiv, int, int a, int b, int c) { if (!c) return -1; int64_t p = (int64_t)a * b; return (int)((p + (p < 0 ? -1 : 1) * (c < 0 ? -c : c) / 2) / c); }
K(LoadLibraryA, void *, const char *n) { void *h = w64_module(n); if (!h) err(126); return h; }
K(SetThreadExecutionState, uint32_t, uint32_t f) { return 0x80000000u; }
K(GetSystemPowerStatus, int, uint8_t *o) { memset(o, 0, 12); o[0] = 1; o[1] = 128; o[2] = 255; return 1; }
K(VerSetConditionMask, uint64_t, uint64_t m, uint32_t t, uint8_t c) { return m | c; }
K(VerifyVersionInfoA, int, void *i, uint32_t t, uint64_t m) { return 1; }
K(VerifyVersionInfoW, int, void *i, uint32_t t, uint64_t m) { return 1; }
K(VirtualLock, int, void *p, uint64_t n) { return !mlock(p, n); }
K(VirtualUnlock, int, void *p, uint64_t n) { return !munlock(p, n); }
K(GlobalAlloc, void *, uint32_t f, uint64_t n) { return f & 0x40 ? calloc(1, n) : malloc(n); }
K(GlobalLock, void *, void *p) { return p; }
K(GlobalUnlock, int, void *p) { return 1; }
K(GlobalFree, void *, void *p) { free(p); return 0; }
K(GetExitCodeThread, int, obj *o, uint32_t *c) { *c = o->done ? o->code : 259; return 1; }
K(SleepEx, uint32_t, uint32_t ms, int a) { usleep(ms * 1000); return 0; }
K(EnumResourceNamesW, int, void *m, void *t, void *f, int64_t l) { err(1813); return 0; }
K(SetEnvironmentVariableA, int, const char *n, const char *v) { int r = v ? !setenv(n, v, 1) : !unsetenv(n); w64_penv_changed(); return r; }
K(GetLocaleInfoA, int, uint32_t l, uint32_t t, char *o, int n) { const char *v = (t & 0xffff) == 0x59 ? "en" : (t & 0xffff) == 0x5a ? "US" : "en"; if (n) snprintf(o, n, "%s", v); return (int)strlen(v) + 1; }
K(GetTimeZoneInformation, uint32_t, uint8_t *o) { memset(o, 0, 172); time_t t = time(0); struct tm *l = localtime(&t); int32_t b = (int32_t)(-l->tm_gmtoff / 60); memcpy(o, &b, 4); return 0; }
K(GetSystemTime, void, uint16_t *o) { struct timeval v; gettimeofday(&v, 0); struct tm *t = gmtime(&v.tv_sec); o[0] = t->tm_year + 1900; o[1] = t->tm_mon + 1; o[2] = t->tm_wday; o[3] = t->tm_mday; o[4] = t->tm_hour; o[5] = t->tm_min; o[6] = t->tm_sec; o[7] = v.tv_usec / 1000; }
K(SystemTimeToFileTime, int, const uint16_t *s, uint64_t *f) { struct tm t = {0}; t.tm_year = s[0] - 1900; t.tm_mon = s[1] - 1; t.tm_mday = s[3]; t.tm_hour = s[4]; t.tm_min = s[5]; t.tm_sec = s[6]; *f = ft(timegm(&t)) + s[7] * 10000ull; return 1; }
K(FormatMessageW, uint32_t, uint32_t f, void *s, uint32_t e, uint32_t l, uint16_t *b, uint32_t n, void *a) { char t[64]; int k = snprintf(t, 64, "Windows error %u", e); if (f & 0x100) { uint16_t *q = calloc(64, 2); for (int i = 0; i <= k; i++) q[i] = t[i]; *(uint16_t **)b = q; return k; } if ((uint32_t)k >= n) return 0; for (int i = 0; i <= k; i++) b[i] = t[i]; return k; }
K(GetDiskFreeSpaceExW, int, const void *p, uint64_t *a, uint64_t *b, uint64_t *c) { uint64_t v = 8ull << 30; if (a) *a = v; if (b) *b = v * 4; if (c) *c = v; return 1; }
K(CreateWaitableTimerA, uint64_t, void *s, int m, const void *n) { return mkev(m, 0); }
/* waitable timers: a Mac timer sets the event when due, then every period */
#include <dispatch/dispatch.h>
static struct { void *h; dispatch_source_t t; } g_wt[256]; static pthread_mutex_t g_wtm = PTHREAD_MUTEX_INITIALIZER;
static void wtstop(void *h) { for (int i = 0; i < 256; i++) if (g_wt[i].h == h) { dispatch_source_cancel(g_wt[i].t); dispatch_release(g_wt[i].t); g_wt[i].h = 0; } }
K(SetWaitableTimer, int, void *h, const int64_t *d, int p, void *f, void *a, int r) { pthread_mutex_lock(&g_wtm); wtstop(h); int i = 0; while (i < 256 && g_wt[i].h) i++; if (i == 256) { pthread_mutex_unlock(&g_wtm); err(8); return 0; }
    int64_t ns; if (*d <= 0) ns = -*d * 100; else { uint64_t now; w_KERNEL32_GetSystemTimeAsFileTime(&now); ns = (*d - (int64_t)now) * 100; if (ns < 0) ns = 0; } ((sobj *)h)->sig = 0; dispatch_source_t t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0)); dispatch_source_set_timer(t, dispatch_time(DISPATCH_TIME_NOW, ns), p > 0 ? (uint64_t)p * 1000000 : DISPATCH_TIME_FOREVER, 100000); dispatch_source_set_event_handler(t, ^{ w_KERNEL32_SetEvent(h); }); g_wt[i].h = h; g_wt[i].t = t; dispatch_resume(t); pthread_mutex_unlock(&g_wtm); return 1; }
void w64_timer_close(void *h) { if ((uint64_t)h > 0x10000) { pthread_mutex_lock(&g_wtm); wtstop(h); pthread_mutex_unlock(&g_wtm); } }
K(CancelWaitableTimer, int, void *h) { pthread_mutex_lock(&g_wtm); wtstop(h); pthread_mutex_unlock(&g_wtm); return 1; }
K(SetWaitableTimerEx, int, void *h, const int64_t *d, int p, void *f, void *a, void *c, uint32_t tol) { return w_KERNEL32_SetWaitableTimer(h, d, p, f, a, 0); }
K(CreateIoCompletionPort, uint64_t, uint64_t f, uint64_t p, uint64_t k, uint32_t n) { return p ? p : mkev(0, 0); }
K(PostQueuedCompletionStatus, int, sobj *o, uint32_t n, uint64_t k, void *v) { return w_KERNEL32_SetEvent(o); }
K(CompareStringA, int, uint32_t l, uint32_t f, const char *a, int n, const char *b, int m) { int la = n < 0 ? (int)strlen(a) : n, lb = m < 0 ? (int)strlen(b) : m, k = la < lb ? la : lb, r = f & 1 ? strncasecmp(a, b, k) : strncmp(a, b, k); if (!r) r = la - lb; return r < 0 ? 1 : r > 0 ? 3 : 2; }

/* ---- third group */
static void *g_flsf[128]; static uint8_t g_flsu[128]; static __thread void *g_flsv[128];
K(FlsAlloc, uint32_t, void *f) { for (int i = 0; i < 128; i++) if (!__sync_lock_test_and_set(&g_flsu[i], 1)) { g_flsf[i] = f; return i; } return ~0u; }
K(FlsFree, int, uint32_t i) { if (i < 128) g_flsu[i] = 0; return i < 128; }
K(FlsGetValue, void *, uint32_t i) { err(0); return i < 128 ? g_flsv[i] : 0; }
K(FlsSetValue, int, uint32_t i, void *v) { if (i >= 128) return 0; g_flsv[i] = v; return 1; }
K(GetACP, uint32_t, void) { return 65001; }
K(GetOEMCP, uint32_t, void) { return 65001; }
K(GetConsoleCP, uint32_t, void) { return 65001; }
K(GetConsoleOutputCP, uint32_t, void) { return 65001; }
K(SetConsoleOutputCP, int, uint32_t c) { return 1; }
K(IsValidCodePage, int, uint32_t c) { return 1; }
K(SetConsoleMode, int, void *h, uint32_t m) { err(6); return 0; }
K(GetConsoleScreenBufferInfo, int, void *h, void *o) { err(6); return 0; }
K(SetConsoleTextAttribute, int, void *h, uint16_t a) { return 1; }
K(SetStdHandle, int, uint32_t n, uint64_t h) { return 1; }
K(lstrlenW, int, const uint16_t *s) { int n = 0; while (s && s[n]) n++; return n; }
K(lstrlenA, int, const char *s) { return s ? (int)strlen(s) : 0; }
K(GetEnvironmentStringsW, uint16_t *, void) { char **environ = w64_penv(); size_t n = 1; for (int i = 0; environ[i]; i++) n += strlen(environ[i]) + 1; uint16_t *o = calloc(n + 1, 2), *p = o; for (int i = 0; environ[i]; i++) { for (char *c = environ[i]; *c; c++) *p++ = (uint8_t)*c; *p++ = 0; } return o; }
K(FreeEnvironmentStringsW, int, void *p) { free(p); return 1; }
K(GetEnvironmentVariableW, uint32_t, const uint16_t *n, uint16_t *o, uint32_t c) { char b[256]; if (!wide(n, b, 256)) return 0; const char *v = w64_pgetenv(b); if (!v) { err(203); return 0; } uint32_t l = (uint32_t)strlen(v); if (l >= c) return l + 1; for (uint32_t i = 0; i <= l; i++) o[i] = (uint8_t)v[i]; return l; }
K(SetEnvironmentVariableW, int, const uint16_t *n, const uint16_t *v) { char a[256], b[2048]; if (!wide(n, a, 256)) return 0; int r = !v ? !unsetenv(a) : wide(v, b, 2048) && !setenv(a, b, 1); w64_penv_changed(); return r; }
K(ExpandEnvironmentStringsW, uint32_t, const uint16_t *s, uint16_t *o, uint32_t n) { uint32_t l = w_KERNEL32_lstrlenW(s); if (o && l < n) memcpy(o, s, l * 2 + 2); return l + 1; }
K(SetCurrentDirectoryW, int, const uint16_t *p) { char b[1024], q[1024]; return wide(p, b, 1024) && hpath(b, q, 1024) && !chdir(q); }
K(FindFirstFileExW, uint64_t, const uint16_t *n, int l, uint8_t *o, int s, void *f, uint32_t fl) { return w_KERNEL32_FindFirstFileW(n, o); }
K(GetFileTime, int, uint64_t h, uint64_t *a, uint64_t *b, uint64_t *c) { struct stat s; if (fstat(FD(h), &s)) { herr(); return 0; } if (a) *a = ft(s.st_ctime); if (b) *b = ft(s.st_atime); if (c) *c = ft(s.st_mtime); return 1; }
K(SetFileTime, int, uint64_t h, void *a, void *b, const uint64_t *c) { if (c) { struct timeval t[2]; t[0].tv_sec = t[1].tv_sec = (time_t)((*c - 116444736000000000ull) / 10000000); t[0].tv_usec = t[1].tv_usec = 0; futimes(FD(h), t); } return 1; }
K(SetFileAttributesW, int, const uint16_t *n, uint32_t a) { return 1; }
K(SetFileInformationByHandle, int, uint64_t h, int c, void *p, uint32_t n) { if (c == 6) { return !ftruncate(FD(h), *(int64_t *)p); } return 1; }
K(GetFinalPathNameByHandleW, uint32_t, uint64_t h, uint16_t *o, uint32_t n, uint32_t f) { char b[1100] = "\\\\?\\C:", p[1024]; if (fcntl(FD(h), F_GETPATH, p) < 0) { herr(); return 0; } strncat(b, p, 1000); for (char *q = b; *q; q++) if (*q == '/') *q = '\\'; uint32_t l = (uint32_t)strlen(b); if (l >= n) return l + 1; for (uint32_t i = 0; i <= l; i++) o[i] = (uint8_t)b[i]; return l; }
static void fts(uint64_t f, uint16_t *o) { time_t t = (time_t)((f - 116444736000000000ull) / 10000000); struct tm k; gmtime_r(&t, &k); o[0] = k.tm_year + 1900; o[1] = k.tm_mon + 1; o[2] = k.tm_wday; o[3] = k.tm_mday; o[4] = k.tm_hour; o[5] = k.tm_min; o[6] = k.tm_sec; o[7] = f / 10000 % 1000; }
K(FileTimeToSystemTime, int, const uint64_t *f, uint16_t *o) { fts(*f, o); return 1; }
K(FileTimeToLocalFileTime, int, const uint64_t *f, uint64_t *o) { time_t t = (time_t)((*f - 116444736000000000ull) / 10000000); struct tm k; localtime_r(&t, &k); *o = *f + k.tm_gmtoff * 10000000ll; return 1; }
K(LocalFileTimeToFileTime, int, const uint64_t *f, uint64_t *o) { time_t t = time(0); struct tm k; localtime_r(&t, &k); *o = *f - k.tm_gmtoff * 10000000ll; return 1; }
K(SystemTimeToTzSpecificLocalTime, int, void *z, const uint16_t *s, uint16_t *o) { uint64_t f, g; w_KERNEL32_SystemTimeToFileTime(s, &f); w_KERNEL32_FileTimeToLocalFileTime(&f, &g); fts(g, o); return 1; }
K(GetLocalTime, void, uint16_t *o) { uint64_t f, g; w_KERNEL32_GetSystemTimeAsFileTime(&f); w_KERNEL32_FileTimeToLocalFileTime(&f, &g); fts(g, o); }
K(GetSystemTimePreciseAsFileTime, void, uint64_t *t) { w_KERNEL32_GetSystemTimeAsFileTime(t); }
K(CompareFileTime, int, const uint64_t *a, const uint64_t *b) { return *a < *b ? -1 : *a > *b; }
K(FileTimeToDosDateTime, int, const uint64_t *f, uint16_t *d, uint16_t *t) { uint16_t s[8]; fts(*f, s); *d = (s[0] - 1980) << 9 | s[1] << 5 | s[3]; *t = s[4] << 11 | s[5] << 5 | s[6] / 2; return 1; }
K(GetProcessTimes, int, void *p, uint64_t *c, uint64_t *e, uint64_t *k, uint64_t *u) { *c = *e = 0; *k = 0; *u = clock() * 10ull; return 1; }
K(GetProcessAffinityMask, int, void *p, uint64_t *a, uint64_t *b) { int n = 1; size_t z = 4; sysctlbyname("hw.logicalcpu", &n, &z, 0, 0); *a = *b = n >= 64 ? ~0ull : (1ull << n) - 1; return 1; }
K(SetProcessAffinityMask, int, void *p, uint64_t m) { return 1; }
K(SetThreadAffinityMask, uint64_t, void *t, uint64_t m) { return 1; }
K(GetThreadPriority, int, void *t) { return 0; }
#include <mach/mach.h>
static obj *cur(void) { if (!g_self) { obj *o = calloc(1, sizeof *o); o->kind = 1; o->t = pthread_self(); pthread_mutex_init(&o->m, 0); pthread_cond_init(&o->c, 0); g_self = o; reg(o); } return g_self; }
static obj *tobj(obj *o) { return (uint64_t)o == (uint64_t)-2 ? cur() : (uint64_t)o > 0x10000 && (int64_t)o > 0 && o->kind == 1 ? o : 0; }
K(ResumeThread, uint32_t, obj *h) { obj *o = tobj(h); if (!o) { err(6); return ~0u; } pthread_mutex_lock(&o->m); int s = o->susp; if (s) { o->susp = 0; pthread_cond_broadcast(&o->c); pthread_mutex_unlock(&o->m); return 1; } pthread_mutex_unlock(&o->m); if (o->done) return ~0u; int p = o->nsusp; if (p) { o->nsusp--; thread_resume(pthread_mach_thread_np(o->t)); } return p; }
K(SuspendThread, uint32_t, obj *h) { obj *o = tobj(h); if (!o || o->done) { err(6); return ~0u; } int p = o->nsusp; if (thread_suspend(pthread_mach_thread_np(o->t))) { err(5); return ~0u; } o->nsusp++; return p; }
#ifdef __aarch64__
/* another thread's registers are the program's register file on that thread, not reachable from here yet */
K(GetThreadContext, int, obj *h, uint8_t *c) { err(50); return 0; }
K(SetThreadContext, int, obj *h, const uint8_t *c) { err(50); return 0; }
#else
K(GetThreadContext, int, obj *h, uint8_t *c) { obj *o = tobj(h); if (!o || o->done || o == g_self) { err(6); return 0; } x86_thread_state64_t t; mach_msg_type_number_t n = x86_THREAD_STATE64_COUNT; if (thread_get_state(pthread_mach_thread_np(o->t), x86_THREAD_STATE64, (thread_state_t)&t, &n)) { err(5); return 0; }
    uint64_t v[17] = {t.__rax, t.__rcx, t.__rdx, t.__rbx, t.__rsp, t.__rbp, t.__rsi, t.__rdi, t.__r8, t.__r9, t.__r10, t.__r11, t.__r12, t.__r13, t.__r14, t.__r15, t.__rip}; memcpy(c + 0x78, v, 136); uint32_t f = (uint32_t)t.__rflags; memcpy(c + 0x44, &f, 4); return 1; }
K(SetThreadContext, int, obj *h, const uint8_t *c) { obj *o = tobj(h); if (!o || o->done || o == g_self) { err(6); return 0; } x86_thread_state64_t t; mach_msg_type_number_t n = x86_THREAD_STATE64_COUNT; if (thread_get_state(pthread_mach_thread_np(o->t), x86_THREAD_STATE64, (thread_state_t)&t, &n)) return 0; uint64_t v[17]; memcpy(v, c + 0x78, 136);
    t.__rax = v[0]; t.__rcx = v[1]; t.__rdx = v[2]; t.__rbx = v[3]; t.__rsp = v[4]; t.__rbp = v[5]; t.__rsi = v[6]; t.__rdi = v[7]; t.__r8 = v[8]; t.__r9 = v[9]; t.__r10 = v[10]; t.__r11 = v[11]; t.__r12 = v[12]; t.__r13 = v[13]; t.__r14 = v[14]; t.__r15 = v[15]; t.__rip = v[16]; return !thread_set_state(pthread_mach_thread_np(o->t), x86_THREAD_STATE64, (thread_state_t)&t, n); }
#endif
K(OpenThread, void *, uint32_t a, int i, uint32_t t) { obj *r = 0; if (t == *(uint32_t *)(w64_teb() + 0x48)) return cur(); pthread_mutex_lock(&g_thm); for (int k = 0; k < 1024; k++) if (g_th[k] && !g_th[k]->done && g_th[k]->tid == t) r = g_th[k]; pthread_mutex_unlock(&g_thm); if (!r) err(87); return r; }
K(DuplicateHandle, int, void *a, uint64_t h, void *b, uint64_t *o, uint32_t x, int i, uint32_t f) { if (h >= 0x100 && h < 0x10000) { int d = dup(FD(h)); if (d < 0) return 0; *o = 0x100 + d; } else if (h == (uint64_t)-2) *o = (uint64_t)cur(); else *o = h; return 1; }
K(GetVersionExA, int, uint32_t *o) { o[1] = 10; o[2] = 0; o[3] = 19045; o[4] = 2; return 1; }
K(GetVersionExW, int, uint32_t *o) { o[1] = 10; o[2] = 0; o[3] = 19045; o[4] = 2; return 1; }
K(GetWindowsDirectoryW, uint32_t, uint16_t *o, uint32_t n) { const char *s = "C:\\Windows"; for (int i = 0; i < 11; i++) o[i] = s[i]; return 10; }
K(GetSystemDirectoryW, uint32_t, uint16_t *o, uint32_t n) { const char *s = "C:\\Windows\\System32"; int i = 0; for (; s[i]; i++) o[i] = s[i]; o[i] = 0; return i; }
K(GetSystemDirectoryA, uint32_t, char *o, uint32_t n) { return snprintf(o, n, "C:\\Windows\\System32"); }
K(GetDriveTypeW, uint32_t, const void *p) { return 3; }
K(GetLogicalDrives, uint32_t, void) { return 4; }
K(AreFileApisANSI, int, void) { return 1; }
K(GetStringTypeW, int, uint32_t t, const uint16_t *s, int n, uint16_t *o) { if (n < 0) n = w_KERNEL32_lstrlenW(s) + 1; for (int i = 0; i < n; i++) { uint16_t c = s[i]; o[i] = c > 127 ? (t == 1 ? 0x100 : 0) : t != 1 ? 0 : (isupper(c) ? 1 : 0) | (islower(c) ? 2 : 0) | (isdigit(c) ? 4 : 0) | (isspace(c) ? 8 : 0) | (ispunct(c) ? 16 : 0) | (iscntrl(c) ? 32 : 0) | (c == ' ' ? 64 : 0) | (isxdigit(c) ? 128 : 0) | (isalpha(c) ? 256 : 0); } return 1; }
K(LCMapStringEx, int, void *l, uint32_t f, const uint16_t *s, int n, uint16_t *o, int c, void *a, void *b, int64_t d) { return w_KERNEL32_LCMapStringW(0, f, s, n, o, c); }
static int cmpw(const uint16_t *a, int n, const uint16_t *b, int m, int ic) { if (n < 0) n = w_KERNEL32_lstrlenW(a); if (m < 0) m = w_KERNEL32_lstrlenW(b); for (int i = 0; i < n && i < m; i++) { int x = a[i], y = b[i]; if (ic && x < 128) x = tolower(x); if (ic && y < 128) y = tolower(y); if (x != y) return x < y ? 1 : 3; } return n < m ? 1 : n > m ? 3 : 2; }
K(CompareStringW, int, uint32_t l, uint32_t f, const uint16_t *a, int n, const uint16_t *b, int m) { return cmpw(a, n, b, m, f & 1); }
K(CompareStringEx, int, void *l, uint32_t f, const uint16_t *a, int n, const uint16_t *b, int m, void *x, void *y, int64_t z) { return cmpw(a, n, b, m, f & 1); }
K(CompareStringOrdinal, int, const uint16_t *a, int n, const uint16_t *b, int m, int i) { return cmpw(a, n, b, m, i); }
K(GetLocaleInfoW, int, uint32_t l, uint32_t t, uint16_t *o, int n) { const char *v = (t & 0xffff) == 0x59 ? "en" : (t & 0xffff) == 0x5a ? "US" : "en"; if (n > 2) { o[0] = v[0]; o[1] = v[1]; o[2] = 0; } return 3; }
K(GetLocaleInfoEx, int, void *l, uint32_t t, uint16_t *o, int n) { return w_KERNEL32_GetLocaleInfoW(0, t, o, n); }
K(GetUserDefaultLCID, uint32_t, void) { return 0x409; }
K(GetUserDefaultUILanguage, uint16_t, void) { return 0x409; }
K(GetUserDefaultLangID, uint16_t, void) { return 0x409; }
K(GetUserDefaultLocaleName, int, uint16_t *o, int n) { const char *s = "en-US"; for (int i = 0; i < 6 && i < n; i++) o[i] = s[i]; return 6; }


K(TryAcquireSRWLockExclusive, int, void **v) { return !pthread_rwlock_trywrlock(srw(v)); }
K(TryAcquireSRWLockShared, int, void **v) { return !pthread_rwlock_tryrdlock(srw(v)); }
/* a condition variable with a slim lock: bounded re-checks keep it simple; wake-ups may be spurious, as Windows allows */
K(SleepConditionVariableSRW, int, void **v, void **l, uint32_t ms, uint32_t f) { pthread_rwlock_unlock(srw(l)); pthread_mutex_lock(&g_sm); uint32_t d = ms > 2 ? 2 : ms; struct timespec ts = {0, d * 1000000}; pthread_cond_timedwait_relative_np(cvp(v), &g_sm, &ts); pthread_mutex_unlock(&g_sm); if (f & 1) pthread_rwlock_rdlock(srw(l)); else pthread_rwlock_wrlock(srw(l)); return 1; }
K(WaitOnAddress, int, const void *a, const void *c, uint64_t n, uint32_t ms) { uint64_t end = ms == ~0u ? ~0ull : clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + ms * 1000000ull; while (!memcmp(a, c, n)) { if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) > end) { err(1460); return 0; } pthread_mutex_lock(&g_sm); struct timespec ts = {0, 1000000}; pthread_cond_timedwait_relative_np(&g_sc, &g_sm, &ts); pthread_mutex_unlock(&g_sm); } return 1; }
K(WakeByAddressSingle, void, void *a) { w64_wake(); }
K(WakeByAddressAll, void, void *a) { w64_wake(); }
K(InitOnceExecuteOnce, int, void **o, WINAPI64 int (*f)(void *, void *, void **), void *p, void **c) { static pthread_mutex_t m = PTHREAD_RECURSIVE_MUTEX_INITIALIZER; pthread_mutex_lock(&m); int ok = 1; if (!*o) { void *x = 0; ok = f(o, p, &x); if (ok) *o = (void *)((uint64_t)x | 2); } if (c) *c = (void *)((uint64_t)*o & ~3ull); pthread_mutex_unlock(&m); return ok; }
K(InitOnceBeginInitialize, int, void **o, uint32_t f, int *p, void **c) { *p = !*o; return 1; }
K(InitOnceComplete, int, void **o, uint32_t f, void *c) { *o = (void *)2; return 1; }
K(CreateEventExW, uint64_t, void *s, const void *n, uint32_t f, uint32_t a) { return named(1, n, 1, ^{ return mkev(f & 1, f >> 1 & 1); }); }
K(CreateEventExA, uint64_t, void *s, const void *n, uint32_t f, uint32_t a) { return named(1, n, 0, ^{ return mkev(f & 1, f >> 1 & 1); }); }
K(CreateMutexExW, uint64_t, void *s, const void *n, uint32_t f, uint32_t a) { return named(3, n, 1, ^{ return mkmtx(f & 1); }); }
K(CreateMutexExA, uint64_t, void *s, const void *n, uint32_t f, uint32_t a) { return named(3, n, 0, ^{ return mkmtx(f & 1); }); }
K(OpenEventA, uint64_t, uint32_t a, int i, const void *n) { return named(1, n, 0, 0); }
K(OpenEventW, uint64_t, uint32_t a, int i, const void *n) { return named(1, n, 1, 0); }
K(OpenSemaphoreA, uint64_t, uint32_t a, int i, const void *n) { return named(2, n, 0, 0); }
K(OpenSemaphoreW, uint64_t, uint32_t a, int i, const void *n) { return named(2, n, 1, 0); }
K(OpenMutexA, uint64_t, uint32_t a, int i, const void *n) { return named(3, n, 0, 0); }
K(OpenMutexW, uint64_t, uint32_t a, int i, const void *n) { return named(3, n, 1, 0); }
K(CreateSemaphoreExW, uint64_t, void *s, int i, int m, const void *n, uint32_t f, uint32_t a) { return named(2, n, 1, ^{ return mksem(i, m); }); }
K(CreateWaitableTimerExW, uint64_t, void *s, const void *n, uint32_t f, uint32_t a) { return mkev(f & 1, 0); }
K(SignalObjectAndWait, uint32_t, sobj *a, void *b, uint32_t ms, int al) { w_KERNEL32_SetEvent(a); return waitn(1, &b, 0, ms); }
K(GetThreadId, uint32_t, obj *o) { uint64_t t = 0; if (o->kind == 1) pthread_threadid_np(o->t, &t); return (uint32_t)t; }
K(GetCurrentProcessorNumber, uint32_t, void) { return 0; }
/* the machine's real topology from sysctl: one entry per physical core (mask = its logical CPUs), caches, one package,
   one NUMA node. Returning no entries made the Final Fantasy XIV benchmark count 0 cores and divide by it. 32 bytes each. */
static uint64_t sysv(const char *k, uint64_t d) { uint64_t v = 0; size_t z = sizeof v; return sysctlbyname(k, &v, &z, 0, 0) || !v ? d : v; }
K(GetLogicalProcessorInformation, int, void *b, uint32_t *n) {
    int lg = (int)sysv("hw.logicalcpu", 1), ph = (int)sysv("hw.physicalcpu", 1); if (lg > 64) lg = 64; if (ph > lg) ph = lg; if (ph < 1) ph = 1; int per = lg / ph;
    uint64_t all = lg == 64 ? ~0ull : (1ull << lg) - 1, line = sysv("hw.cachelinesize", 64);
    uint32_t cnt = ph * 4 + 3, need = cnt * 32; if (!n) { err(87); return 0; } if (!b || *n < need) { *n = need; err(122); return 0; }
    uint8_t *e = b; memset(e, 0, need);
#define ENT(mask, rel) (*(uint64_t *)e = (mask), *(uint32_t *)(e + 8) = (rel), e += 32, e - 32)
#define CACHE(mask, lvl, assoc, size, type) do { uint8_t *c = ENT(mask, 2); c[16] = (lvl); c[17] = (assoc); *(uint16_t *)(c + 18) = (uint16_t)line; *(uint32_t *)(c + 20) = (uint32_t)(size); *(uint32_t *)(c + 24) = (type); } while (0)
    for (int c = 0; c < ph; c++) {
        uint64_t m = (per >= 64 ? ~0ull : ((1ull << per) - 1)) << (c * per); uint8_t *k = ENT(m, 0); k[16] = per > 1;   /* RelationProcessorCore, flags = SMT */
        CACHE(m, 1, 8, sysv("hw.l1dcachesize", 32768), 2); CACHE(m, 1, 8, sysv("hw.l1icachesize", 32768), 1); CACHE(m, 2, 8, sysv("hw.l2cachesize", 262144), 0);
    }
    CACHE(all, 3, 16, sysv("hw.l3cachesize", 8 << 20), 0); ENT(all, 3); ENT(all, 1);   /* L3, package, NUMA node 0 */
#undef ENT
#undef CACHE
    *n = need; return 1; }
K(SetThreadStackGuarantee, int, uint32_t *n) { return 1; }
K(SetHandleInformation, int, void *h, uint32_t m, uint32_t f) { return 1; }
K(SetDllDirectoryW, int, const void *p) { return 1; }
K(SetDefaultDllDirectories, int, uint32_t f) { return 1; }
K(FlushInstructionCache, int, void *p, void *a, uint64_t n) { return 1; }
K(FlushProcessWriteBuffers, void, void) { __sync_synchronize(); }
K(RaiseFailFastException, void, void *a, void *b, uint32_t f) { fprintf(stderr, "w64: fail fast\n"); abort(); }
K(HeapSetInformation, int, void *h, int c, void *p, uint64_t n) { return 1; }
K(HeapValidate, int, void *h, uint32_t f, void *p) { return 1; }
K(InterlockedPopEntrySList, void *, void **h) { pthread_mutex_lock(&g_sl); void *o = h[1]; if (o) h[1] = *(void **)o; pthread_mutex_unlock(&g_sl); return o; }
W64(bcryptprimitives, ProcessPrng, int, void *p, uint64_t n) { arc4random_buf(p, n); return 1; }
K(RtlNtStatusToDosError, uint32_t, uint32_t s) { return 31; }
K(RtlGetVersion, uint32_t, uint32_t *o) { o[1] = 10; o[2] = 0; o[3] = 19045; return 0; }

K(GetHandleInformation, int, void *h, uint32_t *f) { *f = 0; return 1; }
K(LockFileEx, int, uint64_t h, uint32_t f, uint32_t r, uint32_t a, uint32_t b, void *o) { return 1; }
K(UnlockFileEx, int, uint64_t h, uint32_t r, uint32_t a, uint32_t b, void *o) { return 1; }
K(LockFile, int, uint64_t h, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return 1; }
K(UnlockFile, int, uint64_t h, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return 1; }
K(SetFileApisToOEM, void, void) {}
K(AllocConsole, int, void) { return 0; }
K(SetConsoleTitleW, int, void *t) { return 1; }
K(SetConsoleTitleA, int, void *t) { return 1; }
K(lstrcatW, uint16_t *, uint16_t *d, const uint16_t *s) { uint16_t *p = d; while (*p) p++; while ((*p++ = *s++)) ; return d; }
K(lstrcpyW, uint16_t *, uint16_t *d, const uint16_t *s) { uint16_t *p = d; while ((*p++ = *s++)) ; return d; }
K(lstrcmpW, int, const uint16_t *a, const uint16_t *b) { return cmpw(a, -1, b, -1, 0) - 2; }
K(lstrcmpiW, int, const uint16_t *a, const uint16_t *b) { return cmpw(a, -1, b, -1, 1) - 2; }
K(GetComputerNameExW, int, int t, uint16_t *o, uint32_t *n) { const char *c = "MAC"; if (!o || *n < 4) { *n = 4; err(234); return 0; } for (int i = 0; i < 4; i++) o[i] = c[i]; *n = 3; return 1; }
K(GetComputerNameW, int, uint16_t *o, uint32_t *n) { return w_KERNEL32_GetComputerNameExW(0, o, n); }
K(NtQueryVolumeInformationFile, uint32_t, void *h, void *io, void *b, uint32_t n, int c) { return 0xc0000002u; }
K(GetTickCountPrecise, uint64_t, void) { return 0; }

K(GetDiskFreeSpaceW, int, const void *p, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) { *a = 8; *b = 512; *c = *d = 2000000; return 1; }
K(GetVolumeInformationW, int, const void *r, uint16_t *n, uint32_t nn, uint32_t *s, uint32_t *m, uint32_t *f, uint16_t *fs, uint32_t fn) { if (n && nn) n[0] = 0; if (s) *s = 1; if (m) *m = 255; if (f) *f = 6; return 1; }
K(DeviceIoControl, int, void *h, uint32_t c, void *a, uint32_t b, void *d, uint32_t e, uint32_t *r, void *o) { err(1); return 0; }
K(CreateHardLinkW, int, const void *a, const void *b, void *s) { err(1); return 0; }
K(GetSystemDefaultLangID, uint16_t, void) { return 0x409; }
K(IsWow64Process, int, void *p, int *o) { *o = 0; return 1; }
K(GetModuleHandleExA, int, uint32_t f, const void *n, void **o) { if (!(f & 4) && n) { *o = w64_module(n); if (!*o) err(126); return *o != 0; } return w_KERNEL32_GetModuleHandleExW(f, n, o); }
K(SetFilePointerExDummy, int, void) { return 0; }
K(GetNumberOfProcessorsDummy, int, void) { return 0; }
K(SetUnhandledExceptionFilterDummy, int, void) { return 0; }
K(CreateFile2, uint64_t, const uint16_t *n, uint32_t a, uint32_t s, uint32_t d, void *p) { return w_KERNEL32_CreateFileW(n, a, s, 0, d, 0, 0); }
K(GetFileAttributesExA, int, const char *n, int l, uint8_t *o) { uint16_t w[1024]; w_KERNEL32_MultiByteToWideChar(65001, 0, (const uint8_t *)n, -1, w, 1024); return w_KERNEL32_GetFileAttributesExW(w, l, o); }
K(PeekNamedPipe, int, void *h, void *b, uint32_t n, uint32_t *r, uint32_t *a, uint32_t *l) { if (a) *a = 0; return 1; }
K(CreateProcessW, int, void *a, void *b, void *c, void *d, int e, uint32_t f, void *g, void *h, void *i, void *j) { err(50); return 0; }
K(OpenProcess, void *, uint32_t a, int i, uint32_t p) { if (p == (uint32_t)getpid()) return (void *)-1; err(5); return 0; }   /* this process: steam_api.dll checks "Steam" is alive this way */
K(ReadConsoleW, int, void *h, uint16_t *o, uint32_t n, uint32_t *r, void *c) { char b[512]; if (!fgets(b, n < 512 ? n : 512, stdin)) { *r = 0; return 1; } int k = 0; for (; b[k]; k++) o[k] = (uint8_t)b[k]; *r = k; return 1; }

/* SHGetValue (SumatraPDF) = open the key, read the value, close */
W64(SHLWAPI, SHGetValueW, int, void *k, const uint16_t *sub, const uint16_t *v, uint32_t *t, uint8_t *d, uint32_t *s) {
    void *h = 0; int r = w_advapi32_RegOpenKeyExW(k, sub, 0, 0x20019, &h); if (r) return r;
    r = w_advapi32_RegQueryValueExW(h, v, 0, t, d, s); w_advapi32_RegCloseKey(h); return r;
}
