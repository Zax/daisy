/* Further Windows calls on the Mac: clipboard, BSTR strings, security tokens, small kernel32 pieces. A device the Mac build does not have answers "not present". */
#include "w64.h"
#import <Cocoa/Cocoa.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
void *w64_native_fn(const char *, const char *); int w64_wide(const uint16_t *, char *, int);
#ifdef DAISY_W32
static void err(uint32_t e) { *(uint32_t *)(w64_teb() + 0x34) = e; }   /* a 32-bit program's TEB keeps it at 0x34 */
#else
static void err(uint32_t e) { *(uint32_t *)(w64_teb() + 0x68) = e; }
#endif
#define K(n, r, ...) W64(KERNEL32, n, r, __VA_ARGS__)
#ifdef DAISY_W32
/* not for 32-bit programs: a stub declared without its parameters would pop none of a stdcall caller's arguments;
   the loader's own stub for a missing function knows each one's argument size (tools/apiargs.json.gz) */
#define NO(d, n, code, val)
#else
#define NO(d, n, code, val) W64(d, n, uint64_t, void) { err(code); return val; }
#endif
/* kernel32 */
typedef struct { int kind; pthread_t t; int done; uint32_t code; } thr;
K(GetExitCodeProcess, int, void *p, uint32_t *c) { *c = 259; return 1; }
K(GetProcessId, uint32_t, void *p) { return getpid(); }
K(IsDBCSLeadByte, int, uint8_t c) { return 0; }
K(IsThreadAFiber, int, void) { return 0; }
K(HeapCompact, uint64_t, void *h, uint32_t f) { return 1 << 20; }
K(DebugBreak, void, void) { fprintf(stderr, "w64: DebugBreak\n"); abort(); }
K(FreeConsole, int, void) { return 1; }
K(GetLargePageMinimum, uint64_t, void) { return 0; }
K(IsValidLocale, int, uint32_t l, uint32_t f) { return l == 0x409 || l == 0x400 || l == 0x7f; }
K(GetThreadLocale, uint32_t, void) { return 0x409; }
K(EnumSystemLocalesW, int, WINAPI64 int (*f)(const uint16_t *), uint32_t fl) { static const uint16_t l[] = {'0','0','0','0','0','4','0','9',0}; GCALL(int, f, 1, l); return 1; }   /* GCALL: a 32-bit program's procedure too */
K(DosDateTimeToFileTime, int, uint16_t d, uint16_t t, uint64_t *o) { struct tm m = {0}; m.tm_year = (d >> 9) + 80; m.tm_mon = ((d >> 5) & 15) - 1; m.tm_mday = d & 31; m.tm_hour = t >> 11; m.tm_min = (t >> 5) & 63; m.tm_sec = (t & 31) * 2; *o = ((uint64_t)timegm(&m) + 11644473600ull) * 10000000ull; return 1; }
K(GetDateFormatW, int, uint32_t l, uint32_t f, const uint16_t *st, const uint16_t *fm, uint16_t *o, int n) { char b[32]; time_t t = time(0); struct tm m; localtime_r(&t, &m); int y = m.tm_year + 1900, mo = m.tm_mon + 1, d = m.tm_mday; if (st) { y = st[0]; mo = st[1]; d = st[3]; } int k = snprintf(b, 32, "%d/%d/%d", mo, d, y) + 1; if (n) for (int i = 0; i < k && i < n; i++) o[i] = b[i]; return k; }
K(GetTimeFormatW, int, uint32_t l, uint32_t f, const uint16_t *st, const uint16_t *fm, uint16_t *o, int n) { char b[32]; time_t t = time(0); struct tm m; localtime_r(&t, &m); int h = m.tm_hour, mi = m.tm_min, s = m.tm_sec; if (st) { h = st[4]; mi = st[5]; s = st[6]; } int k = snprintf(b, 32, "%d:%02d:%02d %s", h % 12 ? h % 12 : 12, mi, s, h < 12 ? "AM" : "PM") + 1; if (n) for (int i = 0; i < k && i < n; i++) o[i] = b[i]; return k; }
K(GetLogicalDriveStringsW, uint32_t, uint32_t n, uint16_t *o) { static const uint16_t s[] = {'C', ':', '\\', 0, 0}; if (n >= 5) memcpy(o, s, 10); return n >= 5 ? 4 : 5; }
K(GetDriveTypeA, uint32_t, const char *n) { return 3; }
K(QueryDosDeviceW, uint32_t, void *a, void *b, uint32_t n) { err(2); return 0; }
K(MoveFileExA, int, const char *a, const char *b, uint32_t f) { uint16_t x[1024], y[1024]; int i; for (i = 0; a[i] && i < 1023; i++) x[i] = (uint8_t)a[i]; x[i] = 0; for (i = 0; b && b[i] && i < 1023; i++) y[i] = (uint8_t)b[i]; y[i] = 0; return ((WINAPI64 int (*)(void *, void *, uint32_t))w64_native_fn("KERNEL32.dll", "MoveFileExW"))(x, b ? y : 0, f); }
K(MoveFileWithProgressW, int, void *a, void *b, void *cb, void *d, uint32_t f) { return ((WINAPI64 int (*)(void *, void *, uint32_t))w64_native_fn("KERNEL32.dll", "MoveFileExW"))(a, b, f); }
K(CreateToolhelp32Snapshot, void *, uint32_t f, uint32_t p) { return calloc(1, 16); }
K(GetDynamicTimeZoneInformation, uint32_t, int32_t *o) { memset(o, 0, 432); o[0] = -(int32_t)([NSTimeZone localTimeZone].secondsFromGMT / 60); return 0; }
NO(KERNEL32, Module32First, 18, 0) NO(KERNEL32, Module32Next, 18, 0)
NO(KERNEL32, OpenEventW, 2, 0) NO(KERNEL32, OpenFileMappingW, 2, 0) NO(KERNEL32, FindFirstStreamW, 38, ~0ull) NO(KERNEL32, FindNextStreamW, 38, 0) NO(KERNEL32, GetOverlappedResult, 6, 0)
NO(KERNEL32, WaitNamedPipeA, 2, 0) NO(KERNEL32, WaitNamedPipeW, 2, 0) NO(KERNEL32, CreateSymbolicLinkW, 1314, 0) NO(KERNEL32, CancelIo, 6, 0) NO(KERNEL32, GetCommState, 6, 0) NO(KERNEL32, SetCommState, 6, 0)
/* security: the Mac decides; there are no Windows privileges to raise */
NO(advapi32, LookupPrivilegeValueW, 1313, 0) NO(advapi32, AdjustTokenPrivileges, 1300, 0) NO(advapi32, GetFileSecurityW, 5, 0) NO(advapi32, SetFileSecurityW, 5, 0) NO(advapi32, RegSetValueExW, 5, 5)
/* no devices of these kinds */
NO(winmm, midiOutOpen, 0, 2) NO(winmm, midiStreamOpen, 0, 2) NO(winmm, midiOutGetDevCapsA, 0, 2) NO(winmm, midiOutGetDevCapsW, 0, 2) NO(winmm, waveInOpen, 0, 2) NO(winmm, waveInGetDevCapsW, 0, 2) NO(winmm, timeSetEvent, 0, 0) NO(winmm, timeKillEvent, 0, 97)
NO(winmm, midiOutClose, 0, 5) NO(winmm, midiOutReset, 0, 5) NO(winmm, midiOutShortMsg, 0, 5) NO(winmm, midiOutLongMsg, 0, 5) NO(winmm, midiOutPrepareHeader, 0, 5) NO(winmm, midiOutUnprepareHeader, 0, 5) NO(winmm, midiStreamClose, 0, 5) NO(winmm, midiStreamStop, 0, 5)
NO(imm32, ImmNotifyIME, 0, 0) NO(imm32, ImmSetCompositionWindow, 0, 0) NO(imm32, ImmSetCandidateWindow, 0, 0) NO(imm32, ImmGetCompositionStringW, 0, 0) NO(imm32, ImmSetCompositionStringW, 0, 0) NO(imm32, ImmGetCandidateListW, 0, 0) NO(imm32, ImmGetProperty, 0, 0)
NO(setupapi, SetupDiGetDeviceRegistryPropertyA, 13, 0) NO(setupapi, SetupDiGetDeviceInterfaceDetailA, 13, 0) NO(user32, GetRawInputDeviceInfoA, 0, 0xffffffff)
NO(version, GetFileVersionInfoA, 1812, 0) NO(version, VerQueryValueA, 1812, 0) NO(dbghelp, StackWalk64, 0, 0) NO(dbghelp, SymFromAddr, 487, 0) NO(dbghelp, SymFunctionTableAccess64, 0, 0) NO(dbghelp, SymGetLineFromAddr64, 487, 0) NO(dbghelp, SymGetModuleBase64, 0, 0) NO(avrt, AvSetMmThreadCharacteristicsW, 1552, 0) NO(avrt, AvRevertMmThreadCharacteristics, 6, 0)
NO(shell32, DragFinish, 0, 0) NO(shell32, DragQueryFileW, 0, 0) NO(shell32, SHAddToRecentDocs, 0, 0)
/* palettes: a 32-bit screen has none */
W64(gdi32, CreatePalette, void *, const void *l) { return calloc(1, 4096); }   /* kind 0: a handle that draws nothing */
NO(gdi32, RealizePalette, 0, 0) NO(gdi32, SelectPalette, 0, 1) NO(gdi32, SetMapMode, 0, 1)
/* oleaut32 strings: byte length sits before the text */
static uint16_t *bs(const void *s, uint32_t n) { uint8_t *p = malloc(n + 8 + 6); if (!p) return 0; *(uint32_t *)(p + 4) = n; if (s) memcpy(p + 8, s, n); else memset(p + 8, 0, n); memset(p + 8 + n, 0, 6); return (uint16_t *)(p + 8); }
static uint32_t wl(const uint16_t *s) { uint32_t n = 0; while (s[n]) n++; return n; }
static void bfree(void *b) { if (b) free((uint8_t *)b - 8); }
static uint32_t blen(void *b) { return b ? ((uint32_t *)b)[-1] : 0; }
W64(oleaut32, SysAllocString, void *, const uint16_t *s) { return s ? bs(s, wl(s) * 2) : 0; }
W64(oleaut32, SysAllocStringLen, void *, const uint16_t *s, uint32_t n) { return bs(s, n * 2); }
W64(oleaut32, SysFreeString, void, void *b) { bfree(b); }
W64(oleaut32, SysStringLen, uint32_t, void *b) { return blen(b) / 2; }
W64(oleaut32, SysStringByteLen, uint32_t, void *b) { return blen(b); }
W64(oleaut32, SysAllocStringByteLen, void *, const void *s, uint32_t n) { return bs(s, n); }
W64(oleaut32, VariantClear, uint32_t, uint16_t *v) { if (v[0] == 8) bfree(*(void **)(v + 4)); memset(v, 0, 24); return 0; }
W64(oleaut32, VariantCopy, uint32_t, uint16_t *d, const uint16_t *s) { if (d == s) return 0; if (d[0] == 8) bfree(*(void **)(d + 4)); memcpy(d, s, 24); if (s[0] == 8) { void *b = *(void **)(s + 4); *(void **)(d + 4) = b ? bs(b, blen(b)) : 0; } return 0; }
W64(user32, CharPrevExA, const char *, uint16_t cp, const char *s, const char *p, uint32_t f) { return p > s ? p - 1 : s; }
/* clipboard: text on the Mac pasteboard. GlobalAlloc memory is plain memory here. */
static void *g_clip;
/* dialogs from templates are not drawn yet; say so and answer cancel */
W64(user32, ChangeDisplaySettingsW, int, void *m, uint32_t f) { return 0; }

/* C library */
W64(msvcrt, _j0, double, double x) { return j0(x); }
W64(msvcrt, _j1, double, double x) { return j1(x); }
W64(msvcrt, _jn, double, int n, double x) { return jn(n, x); }
W64(msvcrt, _y0, double, double x) { return y0(x); }
W64(msvcrt, _y1, double, double x) { return y1(x); }
W64(msvcrt, _yn, double, int n, double x) { return yn(n, x); }
#ifndef DAISY_W32   /* 64-bit C++ names */
static WINAPI64 void ti_dtor(void *t) {} static WINAPI64 void cxx_term(void) { fprintf(stderr, "w64: terminate\n"); abort(); }
__attribute__((used, section("__DATA,w64nat"))) static const w64_native r_ti = {"msvcrt.dll", "??1type_info@@UEAA@XZ", (void *)ti_dtor}, r_tm = {"msvcrt.dll", "?terminate@@YAXXZ", (void *)cxx_term};
#endif
W64(userenv, GetUserProfileDirectoryW, int, void *t, uint16_t *o, uint32_t *n) { static const char p[] = "C:\\daisy"; if (!o || *n < sizeof p) { *n = sizeof p; err(122); return 0; } for (unsigned i = 0; i < sizeof p; i++) o[i] = p[i]; *n = sizeof p; return 1; }
NO(winhttp, WinHttpOpen, 12029, 0)
static uint32_t ntio(const char *fn, void *h, uint64_t *iosb, void *b, uint32_t n) { uint32_t k = 0; int r = ((WINAPI64 int (*)(void *, void *, uint32_t, uint32_t *, void *))w64_native_fn("KERNEL32.dll", fn))(h, b, n, &k, 0); uint32_t st = r ? (*fn == 'R' && n && !k ? 0xc0000011u : 0) : 0xc0000008u; if (iosb) { iosb[0] = st; iosb[1] = k; } return st; }
K(NtReadFile, uint32_t, void *h, void *e, void *a, void *c, uint64_t *io, void *b, uint32_t n, void *off, void *key) { return ntio("ReadFile", h, io, b, n); }
K(NtWriteFile, uint32_t, void *h, void *e, void *a, void *c, uint64_t *io, void *b, uint32_t n, void *off, void *key) { return ntio("WriteFile", h, io, b, n); }
NO(winhttp, WinHttpCloseHandle, 12029, 0)
NO(winhttp, WinHttpConnect, 12029, 0)
NO(winhttp, WinHttpCrackUrl, 12029, 0)
NO(winhttp, WinHttpOpenRequest, 12029, 0)
NO(winhttp, WinHttpQueryDataAvailable, 12029, 0)
NO(winhttp, WinHttpQueryHeaders, 12029, 0)
NO(winhttp, WinHttpReadData, 12029, 0)
NO(winhttp, WinHttpReceiveResponse, 12029, 0)
NO(winhttp, WinHttpSendRequest, 12029, 0)
NO(winhttp, WinHttpSetStatusCallback, 12029, ~0ull)
NO(winhttp, WinHttpWriteData, 12029, 0)
NO(winhttp, WinHttpSetOption, 12029, 0)
NO(winhttp, WinHttpAddRequestHeaders, 12029, 0)
NO(winhttp, WinHttpSetTimeouts, 12029, 0)
NO(KERNEL32, TerminateThread, 5, 0) NO(KERNEL32, SuspendThread, 5, 0xffffffff)
K(lstrcpyA, char *, char *d, const char *s) { return strcpy(d, s); }
K(lstrcatA, char *, char *d, const char *s) { return strcat(d, s); }
K(lstrcmpA, int, const char *a, const char *b) { return strcmp(a, b); }
K(lstrcpynA, char *, char *d, const char *s, int n) { if (n > 0) { strncpy(d, s, n - 1); d[n - 1] = 0; } return d; }
