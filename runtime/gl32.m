/* opengl32.dll and the gdi32 pixel-format functions for 32-bit programs (the drawing is w64/glcore.h).
   The program's values are 32 bits: contexts are small handles, and what GL hands back as a pointer (strings, mapped
   buffers, sync objects) is copied or kept below 4 GB where the program can reach it. */
#include "pe2.h"
#include "w32heap.h"
#include "../w64/glcore.h"
uint32_t pe2_native_find(const char *dll, const char *name);
#ifdef PE2_GUI32
NSView *w64_dc_view(void *dc);
static NSView *dc_view(uint32_t dc) { return w64_dc_view((void *)(uintptr_t)dc); }
#else
NSView *pe2_dc_view(uint32_t dc);
static NSView *dc_view(uint32_t dc) { return pe2_dc_view(dc); }
#endif

static inline float gl32_f(const uint32_t *p) { float f; memcpy(&f, p, 4); return f; }
static inline double gl32_d(const uint32_t *p) { double d; memcpy(&d, p, 8); return d; }

/* strings GL returns live in the driver, above 4 GB: each is copied once */
static uint32_t gl32_lowstr(const char *s) {
    static struct { const char *h; uint32_t lo; } t[8192]; static int n; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    if (!s) return 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < n; i++) if (t[i].h == s) { uint32_t r = t[i].lo; pthread_mutex_unlock(&mu); return r; }
    size_t k = strlen(s) + 1; char *lo = lo_alloc((uint32_t)k, 0); memcpy(lo, s, k);
    if (n < 8192) { t[n].h = s; t[n].lo = (uint32_t)(uintptr_t)lo; n++; }
    pthread_mutex_unlock(&mu);
    return (uint32_t)(uintptr_t)lo;
}

/* a mapped buffer: the program gets a copy below 4 GB, written back when it unmaps */
static __thread struct { GLenum target; void *host; uint8_t *lo; int32_t len; } g_map[16];
static uint32_t gl32_map(GLenum target, int32_t off, int32_t len, GLbitfield access, void *host) {
    if (!host) return 0;
    if (len < 0) { GLint sz = 0; glGetBufferParameteriv(target, 0x8764 /* GL_BUFFER_SIZE */, &sz); len = sz; }
    int i = 0; while (i < 16 && g_map[i].host && g_map[i].target != target) i++;
    if (i == 16) { fprintf(stderr, "gl: more than 16 buffers mapped at once\n"); return 0; }
    uint8_t *lo = lo_alloc((uint32_t)(len ? len : 1), 0);
    memcpy(lo, host, (size_t)len);          /* always: a range the program does not write must come back unchanged */
    g_map[i].target = target; g_map[i].host = host; g_map[i].lo = lo; g_map[i].len = len;
    return (uint32_t)(uintptr_t)lo;
}
static void gl32_unmap(GLenum target) {
    for (int i = 0; i < 16; i++) if (g_map[i].host && g_map[i].target == target) {
        memcpy(g_map[i].host, g_map[i].lo, (size_t)g_map[i].len); lo_free(g_map[i].lo); g_map[i].host = 0; return;
    }
}
static GLsync g_sync[1024];
static uint32_t gl32_sync_put(GLsync s) { if (!s) return 0; for (int i = 0; i < 1024; i++) if (!g_sync[i]) { g_sync[i] = s; return (uint32_t)i + 1; } fprintf(stderr, "gl: more than 1024 sync objects\n"); return 0; }
static GLsync gl32_sync_get(uint32_t h) { return h && h <= 1024 ? g_sync[h - 1] : 0; }
static void gl32_sync_drop(uint32_t h) { if (h && h <= 1024) g_sync[h - 1] = 0; }

/* contexts: handle i + 1 */
static glc *g_ctx[256];
static uint32_t ctx_put(glc *c) { if (!c) return 0; for (int i = 0; i < 256; i++) if (!g_ctx[i]) { g_ctx[i] = c; return (uint32_t)i + 1; } return 0; }
static glc *ctx_get(uint32_t h) { return h && h <= 256 ? g_ctx[h - 1] : 0; }
static __thread uint32_t t_hglrc;
static uint32_t g_wgl_ext_lo;

NATIVE(opengl32, wglCreateContext, 1) { return ctx_put(glc_create(0, 0)); }
NATIVE(opengl32, wglCreateContextAttribsARB, 3) { return ctx_put(glc_create(glc_wants_core((const int *)P(a[2])), ctx_get(a[1]))); }
NATIVE(opengl32, wglDeleteContext, 1) { glc *c = ctx_get(a[0]); if (!c) return 0; if (t_hglrc == a[0]) t_hglrc = 0; glc_destroy(c); g_ctx[a[0] - 1] = 0; return 1; }
NATIVE(opengl32, wglMakeCurrent, 2) {
    glc *c = ctx_get(a[1]); if (a[1] && !c) return 0;
    int ok = glc_make_current(c, c ? dc_view(a[0]) : nil, (void *)(uintptr_t)a[0]); if (ok) t_hglrc = c ? a[1] : 0; return ok;
}
NATIVE(opengl32, wglGetCurrentContext, 0) { return t_hglrc; }
NATIVE(opengl32, wglGetCurrentDC, 0) { return (uint32_t)(uintptr_t)t_dc; }
NATIVE(opengl32, wglShareLists, 2) { return 1; }
NATIVE(opengl32, glTexStorage1D, 4) { glc_TexStorage1D(a[0], (GLsizei)a[1], a[2], (GLsizei)a[3]); return 0; }
NATIVE(opengl32, glTexStorage2D, 5) { glc_TexStorage2D(a[0], (GLsizei)a[1], a[2], (GLsizei)a[3], (GLsizei)a[4]); return 0; }
NATIVE(opengl32, glTexStorage3D, 6) { glc_TexStorage3D(a[0], (GLsizei)a[1], a[2], (GLsizei)a[3], (GLsizei)a[4], (GLsizei)a[5]); return 0; }
NATIVE(opengl32, wglGetProcAddress, 1) {
    const char *n = P(a[0]); uint32_t f = n ? pe2_native_find("opengl32.dll", n) : 0;
    if (glc_trace() && !f) fprintf(stderr, "gl: wglGetProcAddress(%s) = 0\n", n ? n : "(null)");
    return f;
}
NATIVE(opengl32, wglSwapIntervalEXT, 1) { return 1; }
NATIVE(opengl32, wglGetSwapIntervalEXT, 0) { return 1; }
NATIVE(opengl32, wglGetExtensionsStringARB, 1) { if (!g_wgl_ext_lo) g_wgl_ext_lo = gl32_lowstr(glc_wgl_ext); return g_wgl_ext_lo; }
NATIVE(opengl32, wglGetExtensionsStringEXT, 0) { if (!g_wgl_ext_lo) g_wgl_ext_lo = gl32_lowstr(glc_wgl_ext); return g_wgl_ext_lo; }
NATIVE(opengl32, wglChoosePixelFormatARB, 6) { int *f = P(a[4]); uint32_t *n = P(a[5]); if (f && a[3]) f[0] = 1; if (n) *n = 1; return 1; }
NATIVE(opengl32, wglGetPixelFormatAttribivARB, 6) { const int *at = P(a[4]); int *v = P(a[5]); for (uint32_t i = 0; i < a[3]; i++) v[i] = glc_pf_attr(at[i]); return 1; }
NATIVE(opengl32, wglGetPixelFormatAttribfvARB, 6) { const int *at = P(a[4]); float *v = P(a[5]); for (uint32_t i = 0; i < a[3]; i++) v[i] = (float)glc_pf_attr(at[i]); return 1; }
NATIVE(opengl32, wglSwapLayerBuffers, 2) { return glc_swap(); }
NATIVE(opengl32, wglUseFontBitmapsA, 4) { return 1; }
NATIVE(opengl32, wglUseFontBitmapsW, 4) { return 1; }
NATIVE(opengl32, wglChoosePixelFormat, 2) { return 1; }
NATIVE(opengl32, wglSetPixelFormat, 3) { return 1; }
NATIVE(opengl32, wglDescribePixelFormat, 4) { if (a[3] && a[2] >= 40) glc_pfd(P(a[3])); return 1; }
NATIVE(opengl32, wglSwapBuffers, 1) { return glc_swap(); }
NATIVE(gdi32, ChoosePixelFormat, 2) { return 1; }
NATIVE(gdi32, SetPixelFormat, 3) { return 1; }
NATIVE(gdi32, GetPixelFormat, 1) { return 1; }
NATIVE(gdi32, DescribePixelFormat, 4) { if (a[3] && a[2] >= 40) glc_pfd(P(a[3])); return 1; }
NATIVE(gdi32, SwapBuffers, 1) { return glc_swap(); }

#include "gl32_gen.h"
