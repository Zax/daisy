/* w64/wapi.h (SHLWAPI paths and strings, GDI mapping-mode answers, USER32 tabbed text and DDE pieces) built for
   32-bit programs with a window. Registrations are weak: a 32-bit runtime function of the same name still wins. */
#import <Cocoa/Cocoa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#define DAISY_W32 1
#include "w32heap.h"
#include "../w64/w64.h"
typedef uint64_t (*pe2_fn32)(uint32_t *a);
void *pe2_native_fn(const char *dll, const char *name);
void *w64_native_fn(const char *dll, const char *name);   /* the 64-bit window layer's own entry (runtime/w32glue.m) */
/* the 32-bit runtime's own function, called with the program's 32-bit arguments */
static uint64_t k32call(const char *name, uint32_t *a) { pe2_fn32 f = (pe2_fn32)pe2_native_fn("kernel32.dll", name); return f ? f(a) : 0; }
static void err(uint32_t e) { uint32_t a[1] = {e}; k32call("SetLastError", a); }
static void nar(const uint16_t *w, char *b, int n) { int i = 0; for (; w[i] && i < n - 1; i++) b[i] = (char)w[i]; b[i] = 0; }
static WINAPI64 uint32_t w_KERNEL32_GetFileAttributesW(const uint16_t *p) { uint32_t a[1] = {(uint32_t)(uintptr_t)p}; return (uint32_t)k32call("GetFileAttributesW", a); }   /* p is the program's string: its low 32 bits are its address */
#include "../w64/wapi.h"
