/* OpenGL for converted programs: the part shared by the 64-bit layer (w64/wgl.m) and the 32-bit one (runtime/gl32.m).
   Included by exactly one file of each build; everything here uses the Mac's own types and calling convention.

   A Windows program draws into its window's framebuffer (number 0) and calls SwapBuffers. Here each context draws
   into a framebuffer of ours whose colour is one of three IOSurfaces, and SwapBuffers hands the finished surface to a
   layer on the window, the way the Direct3D layer shows its frames (w64/d9glue.m: drawables a converted program
   presents through CAMetalLayer were never shown; surfaces set as a layer's contents are). Binding framebuffer 0
   binds ours, and asking which framebuffer is bound answers 0 while ours is, so the program never sees the swap. */
#define GL_SILENCE_DEPRECATION 1
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <IOSurface/IOSurface.h>
#include <OpenGL/OpenGL.h>
#include <OpenGL/CGLIOSurface.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gl_protos.h"

enum { G_FRAMEBUFFER = 0x8D40, G_READ_FB = 0x8CA8, G_DRAW_FB = 0x8CA9, G_FB_BINDING = 0x8CA6, G_READ_FB_BINDING = 0x8CAA,
       G_RENDERBUFFER = 0x8D41, G_RB_BINDING = 0x8CA7, G_COLOR0 = 0x8CE0, G_DEPTH_STENCIL_ATT = 0x821A, G_DEPTH24_STENCIL8 = 0x88F0,
       G_TEX_RECT = 0x84F5, G_TEX_RECT_BINDING = 0x84F6, G_BGRA = 0x80E1, G_UINT8888REV = 0x8367, G_RGBA = 0x1908, G_RGBA8 = 0x8058,
       G_NONE = 0, G_FRONT_LEFT = 0x400, G_FRONT_RIGHT = 0x401, G_BACK_LEFT = 0x402, G_BACK_RIGHT = 0x403, G_FRONT = 0x404,
       G_BACK = 0x405, G_LEFT = 0x406, G_RIGHT = 0x407, G_FRONT_AND_BACK = 0x408, G_VERSION = 0x1F02, G_RENDERER = 0x1F01,
       G_DOUBLEBUFFER = 0x0C32 };

typedef struct glc {
    CGLContextObj cgl; int core;
    GLuint fbo, rb, tex[3]; IOSurfaceRef surf[3]; int cur, w, h;
    NSView *view; CALayer *ly; void *dc;
} glc;
static __thread glc *t_glc; static __thread void *t_dc;

static int glc_trace(void) { static int t = -1; if (t < 0) t = getenv("DAISY_GL_TRACE") != 0; return t; }

/* Mac OpenGL offers 2.1 with everything older ("legacy") or 4.1 without it ("core"). A program asking for 3.0 or
   newer gets core: an engine that asks for a version that high draws with buffers and shaders anyway. */
static glc *glc_create(int core, glc *share) {
    int at[] = { kCGLPFAOpenGLProfile, core ? kCGLOGLPVersion_GL4_Core : kCGLOGLPVersion_Legacy,
        kCGLPFAColorSize, 24, kCGLPFAAlphaSize, 8, kCGLPFADepthSize, 24, kCGLPFAStencilSize, 8, kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, 0 };
    CGLPixelFormatObj pf = 0; GLint n = 0;
    if (CGLChoosePixelFormat((CGLPixelFormatAttribute *)at, &pf, &n) != kCGLNoError || !pf) {
        at[10] = kCGLPFAAllowOfflineRenderers; at[11] = 0;   /* no hardware renderer: the software one, rather than nothing */
        if (CGLChoosePixelFormat((CGLPixelFormatAttribute *)at, &pf, &n) != kCGLNoError || !pf) { fprintf(stderr, "gl: no pixel format for a %s context\n", core ? "core" : "legacy"); return 0; }
    }
    glc *c = (glc *)calloc(1, sizeof *c); c->core = core;
    CGLError e = CGLCreateContext(pf, share ? share->cgl : 0, &c->cgl);
    if (e != kCGLNoError && share) e = CGLCreateContext(pf, 0, &c->cgl);   /* a context of the other profile cannot share */
    CGLReleasePixelFormat(pf);
    if (e != kCGLNoError) { fprintf(stderr, "gl: CGLCreateContext failed (%d)\n", (int)e); free(c); return 0; }
    if (glc_trace()) fprintf(stderr, "gl: context %p (%s)\n", (void *)c, core ? "4.1 core" : "2.1 legacy");
    return c;
}

static void glc_view_size(NSView *v, int *w, int *h) {
    __block NSSize s = NSMakeSize(640, 480);
    if (v) { if (pthread_main_np()) s = v.bounds.size; else dispatch_sync(dispatch_get_main_queue(), ^{ s = v.bounds.size; }); }
    *w = s.width < 1 ? 1 : (int)s.width; *h = s.height < 1 ? 1 : (int)s.height;
}

static void glc_attach_layer(glc *c) {
    if (c->ly || !c->view) return;
    NSView *v = c->view; CALayer *ly = [CALayer layer]; c->ly = [ly retain];
    void (^at)(void) = ^{
        [CATransaction begin]; [CATransaction setDisableActions:YES];
        v.wantsLayer = YES; ly.frame = v.layer.bounds; ly.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        ly.contentsGravity = kCAGravityResize; ly.opaque = YES;
        ly.transform = CATransform3DMakeScale(1, -1, 1);   /* GL's first row is the bottom of the picture */
        [v.layer addSublayer:ly]; [CATransaction commit]; [CATransaction flush];
    };
    if (pthread_main_np()) at(); else dispatch_sync(dispatch_get_main_queue(), at);
}

/* our framebuffer at the window's size (made, or remade after the window changed size); the program's bindings stay */
static void glc_size(glc *c) {
    int w, h; glc_view_size(c->view, &w, &h);
    if (c->fbo && w == c->w && h == c->h) return;
    GLint dfb = 0, rfb = 0, rt = 0, rb = 0;
    glGetIntegerv(G_FB_BINDING, &dfb); glGetIntegerv(G_READ_FB_BINDING, &rfb);
    glGetIntegerv(G_TEX_RECT_BINDING, &rt); glGetIntegerv(G_RB_BINDING, &rb);
    if (!c->fbo) { glGenFramebuffers(1, &c->fbo); glGenRenderbuffers(1, &c->rb); glGenTextures(3, c->tex); }
    for (int i = 0; i < 3; i++) {
        if (c->surf[i]) CFRelease(c->surf[i]);
        NSDictionary *p = @{ (id)kIOSurfaceWidth: @(w), (id)kIOSurfaceHeight: @(h), (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA') };
        c->surf[i] = IOSurfaceCreate((CFDictionaryRef)p);
        glBindTexture(G_TEX_RECT, c->tex[i]);
        CGLError e = CGLTexImageIOSurface2D(c->cgl, G_TEX_RECT, G_RGBA, w, h, G_BGRA, G_UINT8888REV, c->surf[i], 0);
        if (e != kCGLNoError) fprintf(stderr, "gl: CGLTexImageIOSurface2D %dx%d failed (%d)\n", w, h, (int)e);
    }
    glBindRenderbuffer(G_RENDERBUFFER, c->rb); glRenderbufferStorage(G_RENDERBUFFER, G_DEPTH24_STENCIL8, w, h);
    glBindFramebuffer(G_FRAMEBUFFER, c->fbo);
    glFramebufferTexture2D(G_FRAMEBUFFER, G_COLOR0, G_TEX_RECT, c->tex[c->cur], 0);
    glFramebufferRenderbuffer(G_FRAMEBUFFER, G_DEPTH_STENCIL_ATT, G_RENDERBUFFER, c->rb);
    GLenum st = glCheckFramebufferStatus(G_FRAMEBUFFER);
    if (st != 0x8CD5) fprintf(stderr, "gl: window framebuffer %dx%d incomplete (%#x)\n", w, h, st);
    if (glc_trace()) fprintf(stderr, "gl: window framebuffer %dx%d (was %dx%d)\n", w, h, c->w, c->h);
    int first = !c->w; c->w = w; c->h = h;
    glBindTexture(G_TEX_RECT, rt); glBindRenderbuffer(G_RENDERBUFFER, rb);
    /* framebuffer 0 (or ours) stays ours; a framebuffer of the program's stays bound */
    glBindFramebuffer(G_DRAW_FB, !dfb || (GLuint)dfb == c->fbo ? c->fbo : (GLuint)dfb);
    glBindFramebuffer(G_READ_FB, !rfb || (GLuint)rfb == c->fbo ? c->fbo : (GLuint)rfb);
    if (first) { glDrawBuffer(G_COLOR0); glReadBuffer(G_COLOR0); glViewport(0, 0, w, h); glScissor(0, 0, w, h); }
}

static int glc_make_current(glc *c, NSView *v, void *dc) {
    if (!c) { CGLSetCurrentContext(0); t_glc = 0; t_dc = 0; return 1; }
    if (CGLSetCurrentContext(c->cgl) != kCGLNoError) return 0;
    t_glc = c; t_dc = dc;
    if (v && v != c->view) { c->view = v; c->dc = dc; glc_attach_layer(c); }
    glc_size(c);
    return 1;
}

static void glc_destroy(glc *c) {
    if (!c) return;
    if (t_glc == c) glc_make_current(0, 0, 0);
    for (int i = 0; i < 3; i++) if (c->surf[i]) CFRelease(c->surf[i]);
    if (c->ly) { CALayer *ly = c->ly; dispatch_async(dispatch_get_main_queue(), ^{ [ly removeFromSuperlayer]; [ly release]; }); }
    CGLDestroyContext(c->cgl); free(c);
}

/* the frame is finished: show its surface, then draw the next one into the next surface */
static int glc_swap(void) {
    glc *c = t_glc; if (!c || !c->fbo) return 0;
    glFinish();
    IOSurfaceRef s = c->surf[c->cur]; CFRetain(s); CALayer *ly = c->ly;
    if (ly) dispatch_async(dispatch_get_main_queue(), ^{ [CATransaction begin]; [CATransaction setDisableActions:YES]; ly.contents = (id)s; [CATransaction commit]; CFRelease(s); });
    else CFRelease(s);
    c->cur = (c->cur + 1) % 3;
    GLint dfb = 0; glGetIntegerv(G_FB_BINDING, &dfb);
    glBindFramebuffer(G_DRAW_FB, c->fbo);
    glFramebufferTexture2D(G_DRAW_FB, G_COLOR0, G_TEX_RECT, c->tex[c->cur], 0);
    glBindFramebuffer(G_DRAW_FB, !dfb ? c->fbo : (GLuint)dfb);
    glc_size(c);
    return 1;
}

/* ---- the functions that see framebuffer 0 ---- */
static GLuint glc_fb(GLuint fb) { return !fb && t_glc ? t_glc->fbo : fb; }
static void glc_BindFramebuffer(GLenum t, GLuint fb) { glBindFramebuffer(t, glc_fb(fb)); }
static void glc_BindFramebufferEXT(GLenum t, GLuint fb) { glBindFramebufferEXT(t, glc_fb(fb)); }
static void glc_GetIntegerv(GLenum p, GLint *v) {
    glGetIntegerv(p, v);
    if (!v || !t_glc) return;
    if ((p == G_FB_BINDING || p == G_READ_FB_BINDING) && (GLuint)*v == t_glc->fbo) *v = 0;
    else if ((p == 0x0C01 /* GL_DRAW_BUFFER */ || p == 0x0C02 /* GL_READ_BUFFER */ || p == 0x8825 /* GL_DRAW_BUFFER0 */) && *v == G_COLOR0) {
        GLint b = 0; glGetIntegerv(p == 0x0C02 ? G_READ_FB_BINDING : G_FB_BINDING, &b);
        if ((GLuint)b == t_glc->fbo) *v = G_BACK;
    } else if (p == G_DOUBLEBUFFER) *v = 1;
}
/* while the window's framebuffer is bound, its back (or front: there is only one here) buffer is our colour */
static GLenum glc_buf(GLenum b, GLenum which) {
    if (!t_glc) return b;
    GLint fb = 0; glGetIntegerv(which, &fb);
    if ((GLuint)fb != t_glc->fbo) return b;
    switch (b) { case G_BACK: case G_FRONT: case G_BACK_LEFT: case G_FRONT_LEFT: case G_LEFT: case G_FRONT_AND_BACK: return G_COLOR0;
                 case G_BACK_RIGHT: case G_FRONT_RIGHT: case G_RIGHT: return G_NONE; }
    return b;
}
static void glc_DrawBuffer(GLenum b) { glDrawBuffer(glc_buf(b, G_FB_BINDING)); }
static void glc_ReadBuffer(GLenum b) { glReadBuffer(glc_buf(b, G_READ_FB_BINDING)); }
static void glc_DrawBuffers(GLsizei n, const GLenum *bs) {
    GLenum m[16]; if (n > 16) n = 16; for (int i = 0; i < n; i++) m[i] = glc_buf(bs[i], G_FB_BINDING); glDrawBuffers(n, m);
}
static void glc_DrawBuffersARB(GLsizei n, const GLenum *bs) { glc_DrawBuffers(n, bs); }
static const GLubyte *glc_GetString(GLenum e) {
    const GLubyte *s = glGetString(e);
    if (glc_trace() && (e == G_VERSION || e == G_RENDERER)) fprintf(stderr, "gl: %s = %s\n", e == G_VERSION ? "version" : "renderer", s ? (const char *)s : "(null)");
    return s;
}
static const GLubyte *glc_GetStringi(GLenum e, GLuint i) { return glGetStringi(e, i); }
static void glc_Finish(void) { glFinish(); }
static void glc_Flush(void) { glFlush(); }

/* ---- WGL answers both builds give the same way ---- */
static const char *const glc_wgl_ext = "WGL_ARB_extensions_string WGL_EXT_extensions_string WGL_ARB_create_context "
    "WGL_ARB_create_context_profile WGL_ARB_pixel_format WGL_EXT_swap_control WGL_ARB_multisample WGL_ARB_framebuffer_sRGB";
/* WGL_ARB_create_context attributes: 3.0 or newer gets the core context (see glc_create) */
static int glc_wants_core(const int *at) {
    int major = 1;
    for (int i = 0; at && at[i] && i < 64; i += 2) if (at[i] == 0x2091) major = at[i + 1];
    return major >= 3;
}
/* wglGetPixelFormatAttribivARB: the one format there is (32-bit colour, 24 depth, 8 stencil, double-buffered) */
static int glc_pf_attr(int a) {
    switch (a) {
    case 0x2000: return 1;                         /* NUMBER_PIXEL_FORMATS */
    case 0x2001: case 0x2010: case 0x2011: return 1;   /* DRAW_TO_WINDOW, SUPPORT_OPENGL, DOUBLE_BUFFER */
    case 0x2003: return 0x2027;                    /* ACCELERATION: full */
    case 0x2013: return 0x202B;                    /* PIXEL_TYPE: RGBA */
    case 0x2014: return 32; case 0x2015: case 0x2017: case 0x2019: case 0x201B: return 8;
    case 0x2016: return 16; case 0x2018: return 8; case 0x201A: return 0; case 0x201C: return 24;
    case 0x2022: return 24; case 0x2023: return 8; case 0x2007: return 0x2028;   /* SWAP_METHOD: exchange */
    }
    return 0;
}
/* PIXELFORMATDESCRIPTOR (40 bytes) of that format */
static void glc_pfd(uint8_t *p) {
    memset(p, 0, 40); p[0] = 40; p[2] = 1;
    uint32_t fl = 0x25; memcpy(p + 4, &fl, 4);     /* DOUBLEBUFFER | DRAW_TO_WINDOW | SUPPORT_OPENGL */
    p[9] = 32; p[10] = 8; p[11] = 16; p[12] = 8; p[13] = 8; p[14] = 8; p[15] = 0; p[16] = 8; p[17] = 24; p[23] = 24; p[24] = 8;
}
