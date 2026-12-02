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
    CGLContextObj cgl; int core, compat; GLuint vao0;   /* compat: the program asked for a compatibility profile */
    GLuint fbo, rb, tex[3]; IOSurfaceRef surf[3]; int cur, w, h;
    NSView *view; CALayer *ly; void *dc;
    /* client-side vertex arrays (attribute pointers into program memory, no buffer bound): kept here and copied into
       a scratch buffer at each draw, since a core context draws from buffers only */
    struct { const void *p; GLint size; GLenum type; GLboolean norm, integer; GLsizei stride; GLint vao; } ca[16];
    unsigned caon; GLuint cabuf, caibuf;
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
    glc *c = (glc *)calloc(1, sizeof *c); c->core = core != 0; c->compat = core == 2;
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
    if (c->core && !c->vao0) { glGenVertexArrays(1, &c->vao0); glBindVertexArray(c->vao0); }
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
/* A core context has no vertex array 0, which programs written for a compatibility context draw with (Luanti's
   OpenGL 3 renderer refused to start without one). Each core context gets its own default array, bound for 0. */
static void glc_BindVertexArray(GLuint a) { glBindVertexArray(!a && t_glc && t_glc->vao0 ? t_glc->vao0 : a); }
static GLuint glc_fb(GLuint fb) { return !fb && t_glc ? t_glc->fbo : fb; }
static void glc_BindFramebuffer(GLenum t, GLuint fb) { glBindFramebuffer(t, glc_fb(fb)); }
static void glc_BindFramebufferEXT(GLenum t, GLuint fb) { glBindFramebufferEXT(t, glc_fb(fb)); }
static void glc_GetIntegerv(GLenum p, GLint *v) {
    glGetIntegerv(p, v);
    if (!v || !t_glc) return;
    if (p == 0x9126 && t_glc->compat) { *v = 2; return; }                          /* CONTEXT_PROFILE_MASK: compatibility */
    if (p == 0x85B5 && t_glc->vao0 && (GLuint)*v == t_glc->vao0) { *v = 0; return; }  /* VERTEX_ARRAY_BINDING: ours reads 0 */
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
/* A core context compiles GLSL 1.50 and newer only. Shaders written for a compatibility context (GLSL 1.10-1.40, or
   the GLES-style #version 100 Luanti uses) get #version 410 and the old words mapped to the new ones; a shader that
   already says 150 or newer is passed through untouched. */
static void glc_ShaderSource(GLuint sh, GLsizei n, const GLchar *const *str, const GLint *len) {
    if (!t_glc || !t_glc->core || n <= 0 || !str) { glShaderSource(sh, n, str, len); return; }
    size_t tot = 1; for (GLsizei i = 0; i < n; i++) tot += str[i] ? (len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i])) : 0;
    char *src = (char *)malloc(tot), *p = src;
    for (GLsizei i = 0; i < n; i++) if (str[i]) { size_t l = len && len[i] >= 0 ? (size_t)len[i] : strlen(str[i]); memcpy(p, str[i], l); p += l; }
    *p = 0;
    int ver = 110; char *v = strstr(src, "#version");
    if (v) { ver = atoi(v + 8 + strspn(v + 8, " \t")); if (ver >= 150 && !strstr(v, " es") && !t_glc->compat) { free(src); glShaderSource(sh, n, str, len); return; }   /* a compatibility context also takes attribute/varying at 150+ (Luanti) */
             for (char *q = v; *q && *q != '\n'; q++) *q = ' '; }   /* the old #version line is blanked; ours comes first */
    GLint type = 0; glGetShaderiv(sh, 0x8B4F, &type);               /* SHADER_TYPE */
    int frag = type == 0x8B30;
    const char *head = frag
        ? "#version 410\n#define varying in\n#define texture2D texture\n#define texture2DLod textureLod\n#define texture2DProj textureProj\n"
          "#define textureCube texture\n#define textureCubeLod textureLod\n#define texture3D texture\n#define shadow2D texture\n"
        : "#version 410\n#define attribute in\n#define varying out\n#define texture2D texture\n#define texture2DLod textureLod\n"
          "#define texture2DProj textureProj\n#define textureCube texture\n#define textureCubeLod textureLod\n#define texture3D texture\n";
    /* the output is declared only when the shader writes the old built-in: a second, unused output would take
       location 0 from the shader's own */
    const char *out = !frag ? "" : strstr(src, "gl_FragData") ? "out vec4 daisy_FragData[8];\n#define gl_FragData daisy_FragData\n"
                                 : strstr(src, "gl_FragColor") ? "out vec4 daisy_FragColor;\n#define gl_FragColor daisy_FragColor\n" : "";
    const GLchar *parts[3] = { head, out, src };
    if (glc_trace()) fprintf(stderr, "gl: GLSL %d %s shader raised to 4.10 core\n", ver, frag ? "fragment" : "vertex");
    glShaderSource(sh, 3, parts, 0); free(src);
}
/* a shader or program the Mac driver refuses says why in the log, once per object: a refused GUI shader otherwise
   only shows as a menu that never draws */
static void glc_CompileShader(GLuint sh) {
    glCompileShader(sh); GLint ok = 1; glGetShaderiv(sh, 0x8B81, &ok);              /* COMPILE_STATUS */
    if (!ok) { char lg[600] = ""; glGetShaderInfoLog(sh, sizeof lg, 0, lg); fprintf(stderr, "gl: shader %u refused: %.580s\n", sh, lg); }
}
static void glc_LinkProgram(GLuint pr) {
    glLinkProgram(pr); GLint ok = 1; glGetProgramiv(pr, 0x8B82, &ok);               /* LINK_STATUS */
    if (!ok) { char lg[600] = ""; glGetProgramInfoLog(pr, sizeof lg, 0, lg); fprintf(stderr, "gl: program %u refused: %.580s\n", pr, lg); }
}
/* Client-side vertex arrays. GLES 2 and compatibility code (Luanti's GL3 renderer draws every 2D GUI quad this way)
   points attributes and indices at its own memory; a core context ignores that, so the menu never drew. The pointer is
   kept and the bytes the draw reaches are copied into a scratch buffer right before it. */
static GLint glc_tsz(GLenum t) { return t == 0x1400 || t == 0x1401 ? 1 : t == 0x1402 || t == 0x1403 || t == 0x140B ? 2 : t == 0x140A ? 8 : 4; }
static void glc_VertexAttribPointer(GLuint i, GLint sz, GLenum ty, GLboolean nm, GLsizei st, const void *p) {
    glc *c = t_glc;
    if (c && c->core && i < 16) {
        GLint ab = 0; glGetIntegerv(0x8894, &ab);                                    /* ARRAY_BUFFER_BINDING */
        if (!ab && p) { GLint va = 0; glGetIntegerv(0x85B5, &va); c->ca[i].p = p; c->ca[i].size = sz; c->ca[i].type = ty; c->ca[i].norm = nm; c->ca[i].integer = 0; c->ca[i].stride = st; c->ca[i].vao = va; c->caon |= 1u << i; return; }
        c->caon &= ~(1u << i);
    }
    glVertexAttribPointer(i, sz, ty, nm, st, p);
}
static void glc_VertexAttribIPointer(GLuint i, GLint sz, GLenum ty, GLsizei st, const void *p) {
    glc *c = t_glc;
    if (c && c->core && i < 16) {
        GLint ab = 0; glGetIntegerv(0x8894, &ab);
        if (!ab && p) { GLint va = 0; glGetIntegerv(0x85B5, &va); c->ca[i].p = p; c->ca[i].size = sz; c->ca[i].type = ty; c->ca[i].norm = 0; c->ca[i].integer = 1; c->ca[i].stride = st; c->ca[i].vao = va; c->caon |= 1u << i; return; }
        c->caon &= ~(1u << i);
    }
    glVertexAttribIPointer(i, sz, ty, st, p);
}
static void glc_ca_apply(GLint nv) {                       /* nv: vertices the draw reaches (highest index + 1) */
    glc *c = t_glc; if (!c || !c->caon || nv <= 0) return;
    GLint va = 0, ab = 0; glGetIntegerv(0x85B5, &va); glGetIntegerv(0x8894, &ab);
    size_t off[16] = {0}, tot = 0; unsigned use = 0;
    for (int i = 0; i < 16; i++) if (c->caon & 1u << i && c->ca[i].vao == va) {
        GLint en = 0; glGetVertexAttribiv(i, 0x8622, &en); if (!en) continue;     /* VERTEX_ATTRIB_ARRAY_ENABLED */
        GLint es = (c->ca[i].size == 0x80E1 ? 4 : c->ca[i].size) * glc_tsz(c->ca[i].type);
        if (c->ca[i].type == 0x8368 || c->ca[i].type == 0x8D9F || c->ca[i].type == 0x8C3B) es = 4;   /* packed formats */
        GLsizei st = c->ca[i].stride ? c->ca[i].stride : es;
        off[i] = tot; tot += ((size_t)(nv - 1) * st + es + 15) & ~(size_t)15; use |= 1u << i;
    }
    if (!use) return;
    if (!c->cabuf) glGenBuffers(1, &c->cabuf);
    glBindBuffer(0x8892, c->cabuf); glBufferData(0x8892, (GLsizeiptr)tot, 0, 0x88E0);   /* ARRAY_BUFFER, STREAM_DRAW */
    for (int i = 0; i < 16; i++) if (use & 1u << i) {
        GLint es = (c->ca[i].size == 0x80E1 ? 4 : c->ca[i].size) * glc_tsz(c->ca[i].type);
        if (c->ca[i].type == 0x8368 || c->ca[i].type == 0x8D9F || c->ca[i].type == 0x8C3B) es = 4;
        GLsizei st = c->ca[i].stride ? c->ca[i].stride : es;
        glBufferSubData(0x8892, (GLintptr)off[i], (GLsizeiptr)((size_t)(nv - 1) * st + es), c->ca[i].p);
        if (c->ca[i].integer) glVertexAttribIPointer(i, c->ca[i].size, c->ca[i].type, c->ca[i].stride, (const void *)off[i]);
        else glVertexAttribPointer(i, c->ca[i].size, c->ca[i].type, c->ca[i].norm, c->ca[i].stride, (const void *)off[i]);
    }
    glBindBuffer(0x8892, (GLuint)ab);
}
static GLint glc_maxidx(GLsizei n, GLenum ty, const void *ix) {   /* client-memory indices */
    GLint m = -1;
    for (GLsizei k = 0; k < n; k++) { GLint v = ty == 0x1401 ? ((const uint8_t *)ix)[k] : ty == 0x1403 ? ((const uint16_t *)ix)[k] : (GLint)((const uint32_t *)ix)[k]; if (v > m) m = v; }
    return m;
}
static void glc_DrawArrays(GLenum md, GLint f, GLsizei n) { if (t_glc && t_glc->caon) glc_ca_apply(f + n); glDrawArrays(md, f, n); }
static void glc_draw_el(GLenum md, GLsizei n, GLenum ty, const void *ix, GLint nv, int range, GLuint s0, GLuint e0) {
    glc *c = t_glc; GLint eb = 0;
    if (!c || !c->core) { if (range) glDrawRangeElements(md, s0, e0, n, ty, ix); else glDrawElements(md, n, ty, ix); return; }
    glGetIntegerv(0x8895, &eb);                                                       /* ELEMENT_ARRAY_BUFFER_BINDING */
    int cli = !eb && ix && n > 0;
    if (c->caon) { if (nv < 0) { if (cli) nv = glc_maxidx(n, ty, ix) + 1; else { size_t is = ty == 0x1401 ? 1 : ty == 0x1403 ? 2 : 4; void *t = malloc(n * is); glGetBufferSubData(0x8893, (GLintptr)ix, (GLsizeiptr)(n * is), t); nv = glc_maxidx(n, ty, t) + 1; free(t); } } glc_ca_apply(nv); }
    if (cli) {
        size_t is = ty == 0x1401 ? 1 : ty == 0x1403 ? 2 : 4;
        if (!c->caibuf) glGenBuffers(1, &c->caibuf);
        glBindBuffer(0x8893, c->caibuf); glBufferData(0x8893, (GLsizeiptr)(n * is), ix, 0x88E0);
        if (range) glDrawRangeElements(md, s0, e0, n, ty, 0); else glDrawElements(md, n, ty, 0);
        glBindBuffer(0x8893, 0);                                                      /* the program had none bound */
        return;
    }
    if (range) glDrawRangeElements(md, s0, e0, n, ty, ix); else glDrawElements(md, n, ty, ix);
}
static void glc_DrawElements(GLenum md, GLsizei n, GLenum ty, const void *ix) { glc_draw_el(md, n, ty, ix, -1, 0, 0, 0); }
static void glc_DrawRangeElements(GLenum md, GLuint s0, GLuint e0, GLsizei n, GLenum ty, const void *ix) { glc_draw_el(md, n, ty, ix, (GLint)e0 + 1, 1, s0, e0); }
/* glTexStorage (GL 4.2 / ARB_texture_storage) does not exist in Mac OpenGL: each level is made with glTexImage, as the
   storage call promises. LOVE 11 calls it on any context and its pointer was 0 (a jump to address 0). */
static void glc_ts_fmt(GLenum i, GLenum *f, GLenum *t) {
    *f = 0x1908; *t = 0x1401;                                            /* RGBA, UNSIGNED_BYTE */
    if (i == 0x81A5 || i == 0x81A6 || i == 0x81A7 || i == 0x8CAC) { *f = 0x1902; *t = i == 0x8CAC ? 0x1406 : 0x1405; }   /* depth */
    else if (i == 0x88F0 || i == 0x8CAD) { *f = 0x84F9; *t = i == 0x8CAD ? 0x8DAD : 0x84FA; }   /* depth + stencil */
    else if ((i >= 0x822D && i <= 0x8230) || (i >= 0x8814 && i <= 0x881B) || i == 0x8C3A || i == 0x8C3D) *t = 0x1406;   /* float */
    else if (i >= 0x8D70 && i <= 0x8D9F) *f = 0x8D99;                    /* integer formats: RGBA_INTEGER */
    else if (i >= 0x8231 && i <= 0x823C) *f = (i - 0x8231) / 2 % 2 ? 0x8228 : 0x8D94;   /* R/RG integer */
}
static int glc_ts_block(GLenum i) {                                       /* bytes per 4x4 block of a compressed format, else 0 */
    if (i == 0x83F0 || i == 0x83F1 || i == 0x8C4C || i == 0x8C4D || i == 0x8DBB || i == 0x8DBC) return 8;
    if ((i >= 0x83F2 && i <= 0x83F3) || (i >= 0x8C4E && i <= 0x8C4F) || (i >= 0x8DBD && i <= 0x8DBE) || (i >= 0x8E8C && i <= 0x8E8F)) return 16;
    return 0;
}
static void glc_level(GLenum tg, GLint l, GLenum i, GLsizei w, GLsizei h, GLsizei d, int dims) {
    GLenum f, t; glc_ts_fmt(i, &f, &t); int b = glc_ts_block(i);
    GLsizei sz = b ? ((w + 3) / 4) * ((h + 3) / 4) * b * (dims == 3 ? d : 1) : 0;
    if (dims == 1) glTexImage1D(tg, l, (GLint)i, w, 0, f, t, 0);
    else if (dims == 2) { if (b) glCompressedTexImage2D(tg, l, i, w, h, 0, sz, 0); else glTexImage2D(tg, l, (GLint)i, w, h, 0, f, t, 0); }
    else { if (b) glCompressedTexImage3D(tg, l, i, w, h, d, 0, sz, 0); else glTexImage3D(tg, l, (GLint)i, w, h, d, 0, f, t, 0); }
}
static void glc_TexStorage1D(GLenum tg, GLsizei lv, GLenum i, GLsizei w) {
    for (GLint l = 0; l < lv; l++, w = w > 1 ? w / 2 : 1) glc_level(tg, l, i, w, 1, 1, 1);
    glTexParameteri(tg, 0x813D, lv - 1);                                  /* MAX_LEVEL */
}
static void glc_TexStorage2D(GLenum tg, GLsizei lv, GLenum i, GLsizei w, GLsizei h) {
    for (GLint l = 0; l < lv; l++) {
        if (tg == 0x8513) for (GLenum fc = 0; fc < 6; fc++) glc_level(0x8515 + fc, l, i, w, h, 1, 2);   /* cube: every face */
        else glc_level(tg, l, i, w, h, 1, 2);
        w = w > 1 ? w / 2 : 1; if (tg != 0x8C18) h = h > 1 ? h / 2 : 1;   /* a 1D array keeps its layer count */
    }
    glTexParameteri(tg, 0x813D, lv - 1);
}
static void glc_TexStorage3D(GLenum tg, GLsizei lv, GLenum i, GLsizei w, GLsizei h, GLsizei d) {
    for (GLint l = 0; l < lv; l++) {
        glc_level(tg, l, i, w, h, d, 3);
        w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; if (tg == 0x806F) d = d > 1 ? d / 2 : 1;   /* only 3D textures halve depth */
    }
    glTexParameteri(tg, 0x813D, lv - 1);
}
static void glc_Finish(void) { glFinish(); }
static void glc_Flush(void) { glFlush(); }

/* ---- WGL answers both builds give the same way ---- */
static const char *const glc_wgl_ext = "WGL_ARB_extensions_string WGL_EXT_extensions_string WGL_ARB_create_context "
    "WGL_ARB_create_context_profile WGL_ARB_pixel_format WGL_EXT_swap_control WGL_ARB_multisample WGL_ARB_framebuffer_sRGB";
/* WGL_ARB_create_context attributes: 3.0 or newer gets the core context (see glc_create) */
static int glc_wants_core(const int *at) {
    int major = 1, mask = 1;
    for (int i = 0; at && at[i] && i < 64; i += 2) { if (at[i] == 0x2091) major = at[i + 1]; if (at[i] == 0x9126) mask = at[i + 1]; }
    return major < 3 ? 0 : (mask & 2) ? 2 : 1;   /* 2: core underneath, answering as the compatibility profile asked for */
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
