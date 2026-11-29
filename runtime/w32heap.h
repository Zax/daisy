/* Included by the 32-bit window layer after the system headers: every allocation the window, menu, control and
   drawing code makes comes from the heap below 4 GB, so each object handed to the program (window, DC, brush,
   menu, image list) is its own 32-bit handle. A pointer the system allocated (above 4 GB) is still freed or
   resized by the system allocator. */
#pragma once
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
void *lo_alloc(uint32_t size, int zero);
void  lo_free(void *p);
void *lo_realloc(void *p, uint32_t size, int zero);
#ifdef __aarch64__
extern uint8_t *pe2_mem;   /* arm64: the low heap is the guest window (runtime/pe2.h) */
static inline int w32h_low(const void *p) { return (uintptr_t)p - (uintptr_t)pe2_mem < 0x100000000ull; }
#else
static inline int w32h_low(const void *p) { return (uintptr_t)p < 0x100000000ull; }
#endif
static inline void *w32h_malloc(size_t n) { return n >= 0xf0000000u ? 0 : lo_alloc((uint32_t)(n ? n : 1), 0); }
static inline void *w32h_calloc(size_t a, size_t b) { size_t n = a * b; if (b && n / b != a) return 0; return n >= 0xf0000000u ? 0 : lo_alloc((uint32_t)(n ? n : 1), 1); }
static inline void w32h_free(void *p) { if (!p) return; if (w32h_low(p)) lo_free(p); else free(p); }
static inline void *w32h_realloc(void *p, size_t n) {
    if (p && !w32h_low(p)) return realloc(p, n);
    return n >= 0xf0000000u ? 0 : lo_realloc(p, (uint32_t)(n ? n : 1), 0);
}
static inline char *w32h_strdup(const char *s) { size_t n = strlen(s) + 1; char *d = w32h_malloc(n); if (d) memcpy(d, s, n); return d; }
#define malloc(n) w32h_malloc(n)
#define calloc(a, b) w32h_calloc(a, b)
#define realloc(p, n) w32h_realloc(p, n)
#define free(p) w32h_free(p)
#define strdup(s) w32h_strdup(s)
