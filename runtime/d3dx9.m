/* D3DX 9 text: ID3DXFont (d3dx9_24 ... d3dx9_43 all resolve here, runtime/loader.c). Core Text draws each string into
 * a texture once (kept in a small cache), and the string is drawn as one blended quad through the program's own
 * Direct3D 9 device, with the device's state put back afterwards. */
#import <CoreText/CoreText.h>
#include "d3d9_priv.h"

#define E_NOTIMPL 0x80004001u
typedef struct { int32_t height; uint32_t width, weight, mips, italic; uint8_t cs, op, q, pf; char face[32]; } fdesc;   /* D3DXFONT_DESCA */
typedef struct { uint32_t dev; fdesc d; CTFontRef font; double asc, desc, lead; } xfont;
static xfont *XF(uint32_t o) { return (xfont *)R(o); }   /* the host object rides in CO_RES like every COM object here */

static const char *FONT_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "GetDescA", "GetDescW", "GetTextMetricsA",
    "GetTextMetricsW", "GetDC", "GetGlyphData", "PreloadCharacters", "PreloadGlyphs", "PreloadTextA", "PreloadTextW",
    "DrawTextA", "DrawTextW", "OnLostDevice", "OnResetDevice"};
static uint32_t g_vt_font;

static uint32_t dev_call(const char *iface, const char *m, uint32_t *args) {
    pe2_fn f = pe2_native_fn(iface, m); if (!f) { fprintf(stderr, "d3dx9: %s::%s missing\n", iface, m); return D3DERR_INVALIDCALL; }
    return (uint32_t)f(args);
}

static uint32_t make_font(uint32_t dev, const fdesc *d, uint32_t out) {
    if (!out) return D3DERR_INVALIDCALL;
    if (!g_vt_font) g_vt_font = com_vtable("ID3DXFont", FONT_M, 18);
    uint32_t *o = com_new(g_vt_font, 16); xfont *f = calloc(1, sizeof *f); uint64_t hp = (uint64_t)(uintptr_t)f; memcpy(o + CO_RES, &hp, 8);
    f->dev = dev; f->d = *d;
    /* a negative height is the character height, a positive one the cell height (character + internal leading) */
    double px = d->height < 0 ? -d->height : d->height ? d->height * 0.82 : 16;
    CFStringRef nm = CFStringCreateWithCString(0, d->face[0] ? d->face : "Arial", kCFStringEncodingWindowsLatin1);
    CTFontRef base = CTFontCreateWithName(nm, px, 0); CFRelease(nm);
    CTFontSymbolicTraits tr = (d->weight >= 600 ? kCTFontTraitBold : 0) | (d->italic ? kCTFontTraitItalic : 0);
    CTFontRef styled = tr ? CTFontCreateCopyWithSymbolicTraits(base, px, 0, tr, tr) : 0;
    f->font = styled ? styled : base; if (styled) CFRelease(base);
    f->asc = CTFontGetAscent(f->font); f->desc = CTFontGetDescent(f->font); f->lead = CTFontGetLeading(f->font);
    uint32_t ar[1] = {dev}; dev_call("IDirect3DDevice9.dll", "AddRef", ar);
    *(uint32_t *)P(out) = A32(o); return D3D_OK;
}
static void desc_in(fdesc *d, const uint32_t *a, int wide) {   /* the D3DXCreateFont arguments after the device */
    memset(d, 0, sizeof *d); d->height = (int32_t)a[1]; d->width = a[2]; d->weight = a[3]; d->mips = a[4]; d->italic = a[5];
    d->cs = (uint8_t)a[6]; d->op = (uint8_t)a[7]; d->q = (uint8_t)a[8]; d->pf = (uint8_t)a[9];
    if (a[10]) { if (wide) { const uint16_t *w = P(a[10]); for (int i = 0; i < 31 && w[i]; i++) d->face[i] = w[i] < 128 ? (char)w[i] : '?'; } else snprintf(d->face, 32, "%s", (char *)P(a[10])); }
}
#define CREATE(dll) \
    NATIVE(dll, D3DXCreateFontA, 12) { fdesc d; desc_in(&d, a, 0); return make_font(a[0], &d, a[11]); } \
    NATIVE(dll, D3DXCreateFontW, 12) { fdesc d; desc_in(&d, a, 1); return make_font(a[0], &d, a[11]); } \
    NATIVE(dll, D3DXCreateFontIndirectA, 3) { fdesc d; memcpy(&d, P(a[1]), 24); memcpy(d.face, (char *)P(a[1]) + 24, 32); d.face[31] = 0; return make_font(a[0], &d, a[2]); } \
    NATIVE(dll, D3DXCreateFontIndirectW, 3) { fdesc d; memcpy(&d, P(a[1]), 24); const uint16_t *w = (uint16_t *)((uint8_t *)P(a[1]) + 24); memset(d.face, 0, 32); \
        for (int i = 0; i < 31 && w[i]; i++) d.face[i] = w[i] < 128 ? (char)w[i] : '?'; return make_font(a[0], &d, a[2]); }
CREATE(d3dx9)

COM(ID3DXFont, QueryInterface, 3) { if (a[2]) *(uint32_t *)P(a[2]) = a[0]; ((uint32_t *)P(a[0]))[1]++; return D3D_OK; }
COM(ID3DXFont, AddRef, 1) { return ++((uint32_t *)P(a[0]))[1]; }
static void cache_drop(uint32_t font);
COM(ID3DXFont, Release, 1) {
    uint32_t *o = P(a[0]); if (--o[1]) return o[1];
    xfont *f = XF(a[0]); cache_drop(a[0]); uint32_t ar[1] = {f->dev}; dev_call("IDirect3DDevice9.dll", "Release", ar);
    CFRelease(f->font); free(f); return 0;
}
COM(ID3DXFont, GetDevice, 2) { xfont *f = XF(a[0]); uint32_t ar[1] = {f->dev}; dev_call("IDirect3DDevice9.dll", "AddRef", ar); *(uint32_t *)P(a[1]) = f->dev; return D3D_OK; }
COM(ID3DXFont, GetDescA, 2) { xfont *f = XF(a[0]); memcpy(P(a[1]), &f->d, 24); memcpy((char *)P(a[1]) + 24, f->d.face, 32); return D3D_OK; }
COM(ID3DXFont, GetDescW, 2) { xfont *f = XF(a[0]); memcpy(P(a[1]), &f->d, 24); uint16_t *w = (uint16_t *)((uint8_t *)P(a[1]) + 24); for (int i = 0; i < 32; i++) w[i] = (uint8_t)f->d.face[i]; return D3D_OK; }
static void tm_out(xfont *f, uint8_t *t, int wide) {   /* TEXTMETRIC: the numbers a program lays text out with */
    int32_t asc = (int32_t)ceil(f->asc), dsc = (int32_t)ceil(f->desc), h = asc + dsc, avg = (int32_t)ceil(CTFontGetSize(f->font) * 0.5);
    int32_t v[11] = {h, asc, dsc, (int32_t)ceil(f->lead), 0, avg, avg * 2, (int32_t)f->d.weight, 0, 96, 96};
    memset(t, 0, wide ? 60 : 56); memcpy(t, v, 44);
    if (wide) { uint16_t c[4] = {32, 0xfffc, '?', ' '}; memcpy(t + 44, c, 8); t[52] = (uint8_t)f->d.italic; t[56] = f->d.pf; t[59] = f->d.cs; }
    else { t[44] = 32; t[45] = 255; t[46] = '?'; t[47] = ' '; t[48] = (uint8_t)f->d.italic; t[51] = f->d.pf; t[52] = f->d.cs; }
}
COM(ID3DXFont, GetTextMetricsA, 2) { tm_out(XF(a[0]), P(a[1]), 0); return 1; }
COM(ID3DXFont, GetTextMetricsW, 2) { tm_out(XF(a[0]), P(a[1]), 1); return 1; }
COM(ID3DXFont, GetDC, 1) { return 0; }
COM(ID3DXFont, GetGlyphData, 5) { return E_NOTIMPL; }
COM(ID3DXFont, PreloadCharacters, 3) { return D3D_OK; }
COM(ID3DXFont, PreloadGlyphs, 3) { return D3D_OK; }
COM(ID3DXFont, PreloadTextA, 3) { return D3D_OK; }
COM(ID3DXFont, PreloadTextW, 3) { return D3D_OK; }
COM(ID3DXFont, OnLostDevice, 1) { return D3D_OK; }
COM(ID3DXFont, OnResetDevice, 1) { return D3D_OK; }

/* ---- layout: lines split at line breaks, and at word ends when DT_WORDBREAK asks for it */
enum { DT_CENTER = 1, DT_RIGHT = 2, DT_VCENTER = 4, DT_BOTTOM = 8, DT_WORDBREAK = 0x10, DT_SINGLELINE = 0x20, DT_EXPANDTABS = 0x40,
       DT_NOCLIP = 0x100, DT_CALCRECT = 0x400 };
typedef struct { CTLineRef line; double w; } tline;
static CTLineRef mkline(xfont *f, const uint16_t *s, long n) {
    CFStringRef str = CFStringCreateWithCharacters(0, s, n);
    const void *k[] = {kCTFontAttributeName, kCTForegroundColorFromContextAttributeName}; const void *v[] = {f->font, kCFBooleanTrue};
    CFDictionaryRef at = CFDictionaryCreate(0, k, v, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef as = CFAttributedStringCreate(0, str, at); CTLineRef l = CTLineCreateWithAttributedString(as);
    CFRelease(as); CFRelease(at); CFRelease(str); return l;
}
static int layout(xfont *f, const uint16_t *s, long n, uint32_t fmt, double maxw, tline *out, int cap) {
    int k = 0; long i = 0;
    while (i <= n && k < cap) {
        long e = i; while (e < n && !(fmt & DT_SINGLELINE ? 0 : (s[e] == '\n' || s[e] == '\r'))) e++;
        long st = i;
        for (;;) {   /* one source line, wrapped */
            long cut = e;
            if ((fmt & DT_WORDBREAK) && maxw > 0) {
                CTLineRef l = mkline(f, s + st, e - st); CFIndex fit = CTLineGetStringIndexForPosition(l, CGPointMake(maxw, 0)); CFRelease(l);
                if (fit != kCFNotFound && st + fit < e) {
                    long b = st + fit; while (b > st && s[b] != ' ') b--;
                    cut = b > st ? b : st + (fit > 0 ? fit : 1);
                }
            }
            CTLineRef l = mkline(f, s + st, cut - st); out[k].line = l; out[k].w = CTLineGetTypographicBounds(l, 0, 0, 0); k++;
            st = cut; while (st < e && s[st] == ' ' && cut != e) st++;
            if (st >= e || k >= cap) break;
        }
        if (e >= n) break;
        i = e + (s[e] == '\r' && e + 1 < n && s[e + 1] == '\n' ? 2 : 1);
    }
    return k;
}

/* ---- the cache: one texture per (font, text, format, width) */
typedef struct { uint32_t font, fmt, w32, tex, tw, th; uint64_t hash, used; double bw, bh; } centry;
#define NC 256
static centry g_c[NC]; static uint64_t g_tick;
static void tex_release(uint32_t t) { if (t) { uint32_t ar[1] = {t}; dev_call("D3DTexture.dll", "Release", ar); } }
static void cache_drop(uint32_t font) { for (int i = 0; i < NC; i++) if (g_c[i].font == font) { tex_release(g_c[i].tex); memset(&g_c[i], 0, sizeof g_c[i]); } }
static uint64_t fnv(const uint16_t *s, long n, uint64_t h) { for (long i = 0; i < n; i++) { h ^= s[i]; h *= 1099511628211ull; } return h; }

static uint32_t draw_text(uint32_t self, const uint16_t *s, long n, uint32_t prect, uint32_t fmt, uint32_t color) {
    static int mode = -1; if (mode < 0) { FILE *m = fopen("/tmp/d3dx-mode", "r"); mode = m ? fgetc(m) - '0' : 0; if (m) fclose(m); }   /* a test switch: 1 = measure nothing, draw nothing */
    if (mode == 1) return 16;
    xfont *f = XF(self); int32_t *rc = prect ? P(prect) : 0; int32_t r[4] = {0, 0, 0, 0}; if (rc) memcpy(r, rc, 16);
    double rw = r[2] - r[0], rh = r[3] - r[1];
    tline ln[256]; int nl = layout(f, s, n, fmt, (fmt & DT_WORDBREAK) ? rw : 0, ln, 256);
    double lh = ceil(f->asc + f->desc + f->lead), bw = 0; for (int i = 0; i < nl; i++) if (ln[i].w > bw) bw = ln[i].w;
    bw = ceil(bw); double bh = lh * nl;
    if (fmt & DT_CALCRECT) {
        for (int i = 0; i < nl; i++) CFRelease(ln[i].line);
        if (rc) { rc[2] = r[0] + (int32_t)bw; rc[3] = r[1] + (int32_t)bh; } return (uint32_t)bh;
    }
    if (!nl || bw <= 0 || !g_dev) { for (int i = 0; i < nl; i++) CFRelease(ln[i].line); return (uint32_t)bh; }
    uint64_t h = fnv(s, n, 1469598103934665603ull ^ self ^ ((uint64_t)fmt << 32) ^ ((fmt & DT_WORDBREAK) ? (uint64_t)(int64_t)rw << 20 : 0));
    centry *c = 0, *lru = &g_c[0];
    for (int i = 0; i < NC; i++) { if (g_c[i].tex && g_c[i].hash == h && g_c[i].font == self) { c = &g_c[i]; break; } if (g_c[i].used < lru->used) lru = &g_c[i]; }
    if (!c) {
        tex_release(lru->tex); memset(lru, 0, sizeof *lru); c = lru;
        uint32_t tw = (uint32_t)bw, th = (uint32_t)bh; if (tw > 4096) tw = 4096; if (th > 4096) th = 4096;
        uint32_t *pt = lo_alloc(4, 1), *lr = lo_alloc(8, 1);
        uint32_t ca[9] = {g_dev->obj, tw, th, 1, 0, 21 /* A8R8G8B8 */, 1 /* managed */, A32(pt), 0};
        if (dev_call("IDirect3DDevice9.dll", "CreateTexture", ca) || !*pt) { lo_free(pt); lo_free(lr); for (int i = 0; i < nl; i++) CFRelease(ln[i].line); return (uint32_t)bh; }
        uint32_t tex = *pt, la[5] = {tex, 0, A32(lr), 0, 0};
        if (!dev_call("D3DTexture.dll", "LockRect", la)) {
            uint32_t pitch = lr[0]; uint8_t *bits = P(lr[1]);
            /* coverage only: an alpha-only bitmap takes no colour space */
            uint8_t *g = calloc(tw, th); CGContextRef cg = CGBitmapContextCreate(g, tw, th, 8, tw, NULL, kCGImageAlphaOnly);
            if (cg) { CGContextSetShouldSmoothFonts(cg, false); CGContextSetGrayFillColor(cg, 1, 1); }
            for (int i = 0; cg && i < nl; i++) {   /* lines aligned inside the block the same way the block sits in the rectangle */
                double x = fmt & DT_RIGHT ? bw - ln[i].w : fmt & DT_CENTER ? floor((bw - ln[i].w) / 2) : 0;
                CGContextSetTextPosition(cg, x, th - (i * lh + f->asc)); CTLineDraw(ln[i].line, cg);
            }
            for (uint32_t y = 0; y < th; y++) { uint32_t *row = (uint32_t *)(bits + y * pitch); const uint8_t *src = g + y * tw; for (uint32_t x = 0; x < tw; x++) row[x] = (uint32_t)src[x] << 24 | 0xffffff; }
            if (cg) CGContextRelease(cg); else fprintf(stderr, "d3dx9: no bitmap for text %ux%u\n", tw, th); free(g);
            uint32_t ua[2] = {tex, 0}; dev_call("D3DTexture.dll", "UnlockRect", ua);
        }
        lo_free(pt); lo_free(lr);
        c->tex = tex; c->tw = tw; c->th = th; c->hash = h; c->font = self; c->bw = bw; c->bh = bh;
    }
    c->used = ++g_tick;
    for (int i = 0; i < nl; i++) CFRelease(ln[i].line);
    double x = fmt & DT_RIGHT ? r[2] - bw : fmt & DT_CENTER ? r[0] + floor((rw - bw) / 2) : r[0];
    double y = (fmt & DT_SINGLELINE) && (fmt & DT_BOTTOM) ? r[3] - bh : (fmt & DT_SINGLELINE) && (fmt & DT_VCENTER) ? r[1] + floor((rh - bh) / 2) : r[1];
    /* one quad in screen space, the text's alpha times the colour, over whatever the program drew */
    device *d = g_dev; static dstate saved; saved = d->s; dstate *st = &d->s;
    st->rs[27] = 1; st->rs[19] = 5; st->rs[20] = 6; st->rs[171] = 1; st->rs[206] = 0; st->rs[7] = 0; st->rs[14] = 0; st->rs[22] = 1;
    st->rs[15] = 0; st->rs[137] = 0; st->rs[28] = 0; st->rs[52] = 0; st->rs[174] = 0; st->rs[168] = 0xf; st->rs[194] = 0; st->rs[8] = 3;
    st->tss[0][1] = 4; st->tss[0][2] = 2; st->tss[0][3] = 0; st->tss[0][4] = 4; st->tss[0][5] = 2; st->tss[0][6] = 0; st->tss[0][11] = 0; st->tss[0][24] = 0;
    st->tss[1][1] = 1; st->tss[1][4] = 1;
    st->samp[0][1] = 3; st->samp[0][2] = 3; st->samp[0][5] = 1; st->samp[0][6] = 1; st->samp[0][7] = 0; st->samp[0][11] = 0;
    st->tex[0] = c->tex; st->vs = 0; st->ps = 0; st->decl = 0; st->fvf = 0x144;
    float x0 = (float)x - 0.5f, y0 = (float)y - 0.5f, x1 = x0 + c->tw, y1 = y0 + c->th; uint32_t col = color;
    struct { float x, y, z, w; uint32_t c; float u, v; } q[4] = {{x0, y0, 0, 1, col, 0, 0}, {x1, y0, 0, 1, col, 1, 0}, {x0, y1, 0, 1, col, 0, 1}, {x1, y1, 0, 1, col, 1, 1}};
    if (!(fmt & DT_NOCLIP) && rc && rw > 0 && rh > 0) {   /* clipped to the rectangle, by moving the quad's edges and texture coordinates */
        float cx0 = r[0] - 0.5f, cy0 = r[1] - 0.5f, cx1 = r[2] - 0.5f, cy1 = r[3] - 0.5f;
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (x0 < cx0) { u0 = (cx0 - x0) / c->tw; x0 = cx0; } if (y0 < cy0) { v0 = (cy0 - y0) / c->th; y0 = cy0; }
        if (x1 > cx1) { u1 = 1 - (x1 - cx1) / c->tw; x1 = cx1; } if (y1 > cy1) { v1 = 1 - (y1 - cy1) / c->th; y1 = cy1; }
        if (x1 <= x0 || y1 <= y0) { d->s = saved; return (uint32_t)bh; }
        q[0] = (typeof(q[0])){x0, y0, 0, 1, col, u0, v0}; q[1] = (typeof(q[0])){x1, y0, 0, 1, col, u1, v0};
        q[2] = (typeof(q[0])){x0, y1, 0, 1, col, u0, v1}; q[3] = (typeof(q[0])){x1, y1, 0, 1, col, u1, v1};
    }
    draw_common(d, 5 /* triangle strip */, 2, 0, 0, 0, 0, 0, q, sizeof q[0], 0, 0);
    d->s = saved;
    return (uint32_t)bh;
}
/* DrawText(sprite, text, count, rect, format, colour): count -1 = up to the terminator */
COM(ID3DXFont, DrawTextA, 7) {
    const uint8_t *t = a[2] ? P(a[2]) : (const uint8_t *)""; long n = (int32_t)a[3] < 0 ? (long)strlen((const char *)t) : (long)a[3];
    uint16_t *w = malloc(2 * (n + 1)); for (long i = 0; i < n; i++) w[i] = t[i];   /* code page 1252's Latin-1 range */
    uint32_t r = draw_text(a[0], w, n, a[4], a[5], a[6]); free(w); return r;
}
COM(ID3DXFont, DrawTextW, 7) {
    const uint16_t *t = a[2] ? P(a[2]) : (const uint16_t *)u""; long n = (int32_t)a[3]; if (n < 0) { n = 0; while (t[n]) n++; }
    return draw_text(a[0], t, n, a[4], a[5], a[6]);
}
