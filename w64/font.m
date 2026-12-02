/* Windows fonts and text on Core Text. A font's glyph numbers are the Mac font's own. */
#include "w64.h"
#import <Cocoa/Cocoa.h>
#import <CoreText/CoreText.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gdi.h"
#define G(n, r, ...) W64(gdi32, n, r, __VA_ARGS__)
static NSString *u16s(const uint16_t *s, int n) { if (n < 0) { n = 0; while (s[n]) n++; } return [NSString stringWithCharacters:s length:n]; }
static NSString *face(NSString *f) { static NSDictionary *m; if (!m) m = [@{@"ms shell dlg": @"Arial", @"ms shell dlg 2": @"Arial", @"ms sans serif": @"Arial", @"segoe ui": @"Arial", @"tahoma": @"Tahoma", @"system": @"Arial", @"consolas": @"Menlo", @"courier": @"Courier New", @"lucida console": @"Menlo", @"calibri": @"Arial", @"cambria": @"Times New Roman", @"ms serif": @"Times New Roman", @"": @"Arial"} retain]; NSString *r = m[f.lowercaseString]; return r ? r : f; }
static gobj *mkfont(int height, int weight, int italic, const uint16_t *fc) { @autoreleasepool { gobj *o = calloc(1, sizeof *o); o->kind = 4; int n = 0; while (fc && n < 31 && fc[n]) n++; NSString *req = fc ? u16s(fc, n) : @""; memcpy(o->face, fc ? fc : (const uint16_t *)"", n * 2); o->weight = weight ? weight : 400; o->italic = italic; o->height = height; NSString *fam = face(req);
    NSFontManager *fm = [NSFontManager sharedFontManager]; NSFont *f = [fm fontWithFamily:fam traits:(italic ? NSItalicFontMask : 0) | (o->weight >= 600 ? NSBoldFontMask : 0) weight:o->weight >= 600 ? 9 : 5 size:100]; if (!f) f = [fm fontWithFamily:fam traits:0 weight:5 size:100]; if (!f) f = [NSFont fontWithName:fam size:100]; if (!f) f = [fm fontWithFamily:@"Arial" traits:o->weight >= 600 ? NSBoldFontMask : 0 weight:5 size:100]; if (!f) f = [NSFont systemFontOfSize:100];
    CTFontRef c = (CTFontRef)f; double a = CTFontGetAscent(c) / 100, d = CTFontGetDescent(c) / 100; double em = height < 0 ? -height : height > 0 ? height / (a + d) : 12; CTFontRef r = CTFontCreateCopyWithAttributes(c, em, NULL, NULL); o->ct = (void *)r; o->em = em; o->asc = ceil(a * em); o->desc = ceil(d * em); o->lead = CTFontGetLeading(r); return o; } }
static gobj *cur(gdc *d) { static gobj *def; if (!def) { static const uint16_t a[] = {'A', 'r', 'i', 'a', 'l', 0}; def = mkfont(-12, 400, 0, a); } return d && d->font ? d->font : def; }
/* fonts a program carries (in its resources or beside it): registered for this process, then found by family name
   like an installed font */
G(AddFontMemResourceEx, void *, const void *p, uint32_t n, void *res, uint32_t *count) { @autoreleasepool {
    (void)res; if (count) *count = 0; if (!p || !n) return NULL;
    CFDataRef d = CFDataCreate(NULL, p, n); CGDataProviderRef dp = CGDataProviderCreateWithCFData(d); CGFontRef f = CGFontCreateWithDataProvider(dp);
    CGDataProviderRelease(dp); CFRelease(d); if (!f) return NULL;
    CFErrorRef e = NULL; int ok = CTFontManagerRegisterGraphicsFont(f, &e) || (e && CFErrorGetCode(e) == kCTFontManagerErrorAlreadyRegistered);
    if (e) CFRelease(e);
    static uintptr_t next = 0x4600; if (!ok) { CGFontRelease(f); return NULL; }
    if (count) *count = 1; return (void *)next++; } }
G(RemoveFontMemResourceEx, int, void *h) { (void)h; return 1; }       /* it stays registered: drawn text may still use it */
static int add_font_file(const char *path) { @autoreleasepool { CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false); if (!u) return 0; CFErrorRef e = NULL; int ok = CTFontManagerRegisterFontsForURL(u, kCTFontManagerScopeProcess, &e) || (e && CFErrorGetCode(e) == kCTFontManagerErrorAlreadyRegistered); if (e) CFRelease(e); CFRelease(u); return ok; } }
#ifdef DAISY_W32
extern char *win2host(const char *);              /* the 32-bit runtime's path map */
static int font_path(const char *w, char *o, int n) { char *h = win2host(w); if (!h) return 0; snprintf(o, n, "%s", h); free(h); return 1; }
#else
int w64_hpath(const char *w, char *o, int n);       /* the 64-bit layer's (k32.c) */
static int font_path(const char *w, char *o, int n) { return w64_hpath(w, o, n) > 0; }
#endif
/* A font file is registered for a plug-in's editor only. A program that finds its own font files usable lays its
   text out with Uniscribe (usp10), which this layer does not have (measured: OpenTTD 14 stopped in ScriptItemize);
   told no, it draws with its own fonts as before. */
extern int w64_plugin_mode;
G(AddFontResourceExW, int, const uint16_t *f, uint32_t fl, void *r) { (void)fl; (void)r; if (!f || !w64_plugin_mode) return 0; char w[1024], h[2048]; int i = 0; for (; f[i] && i < 1023; i++) w[i] = f[i] < 128 ? (char)f[i] : '_'; w[i] = 0; return font_path(w, h, sizeof h) && add_font_file(h); }
G(AddFontResourceW, int, const uint16_t *f) { return w_gdi32_AddFontResourceExW(f, 0, NULL); }
G(CreateFontIndirectW, void *, const uint8_t *l) { int32_t v[5]; memcpy(v, l, 20); return mkfont(v[0], v[4], l[20], (const uint16_t *)(l + 28)); }
G(CreateFontIndirectA, void *, const uint8_t *l) { int32_t v[5]; memcpy(v, l, 20); uint16_t f[32] = {0}; for (int i = 0; i < 31 && l[28 + i]; i++) f[i] = l[28 + i]; return mkfont(v[0], v[4], l[20], f); }
G(CreateFontW, void *, int h, int w, int e, int o, int wt, uint32_t it, uint32_t u, uint32_t s, uint32_t cs, uint32_t op, uint32_t cp, uint32_t q, uint32_t pf, const uint16_t *f) { return mkfont(h, wt, it != 0, f); }
G(CreateFontA, void *, int h, int w, int e, int o, int wt, uint32_t it, uint32_t u, uint32_t s, uint32_t cs, uint32_t op, uint32_t cp, uint32_t q, uint32_t pf, const char *c) { uint16_t f[32] = {0}; for (int i = 0; c && i < 31 && c[i]; i++) f[i] = (uint8_t)c[i]; return mkfont(h, wt, it != 0, f); }
static void logfont(const gobj *o, uint8_t *l) { memset(l, 0, 92); int32_t v[5] = {o->height ? o->height : -12, 0, 0, 0, o->weight}; memcpy(l, v, 20); l[20] = o->italic; l[27] = CTFontGetSymbolicTraits(o->ct) & kCTFontTraitMonoSpace ? 0x31 : 0x22; memcpy(l + 28, o->face, 62); }
static void tm(const gobj *o, uint8_t *t) { int32_t v[11] = {o->asc + o->desc, o->asc, o->desc, o->asc + o->desc - o->em > 0 ? o->asc + o->desc - o->em : 0, o->lead, o->em * 0.5, CTFontGetBoundingBox(o->ct).size.width, o->weight, 0, 96, 96}; UniChar x = 'x'; CGGlyph g; if (CTFontGetGlyphsForCharacters(o->ct, &x, &g, 1)) v[5] = lround(CTFontGetAdvancesForGlyphs(o->ct, kCTFontOrientationHorizontal, &g, NULL, 1)); memset(t, 0, 60); memcpy(t, v, 44); uint16_t c[4] = {32, 0xfffc, 31, 32}; memcpy(t + 44, c, 8); t[52] = o->italic; t[55] = (CTFontGetSymbolicTraits(o->ct) & kCTFontTraitMonoSpace ? 0 : 1) | 2 | 4 | 0x20; }
G(GetTextMetricsW, int, gdc *d, uint8_t *t) { tm(cur(d), t); return 1; }
G(GetTextMetricsA, int, gdc *d, uint8_t *t) { uint8_t w[60]; tm(cur(d), w); memcpy(t, w, 44); t[44] = 32; t[45] = 255; t[46] = 31; t[47] = 32; memcpy(t + 48, w + 52, 5); return 1; }
G(GetOutlineTextMetricsW, uint32_t, gdc *d, uint32_t n, uint8_t *o) { @autoreleasepool { gobj *f = cur(d); NSString *nm = [(NSFont *)f->ct familyName]; int k = (int)nm.length; uint32_t need = 232 + (k + 1) * 2 * 3 + 16; if (!o) return need; if (n < 232) return 0; uint8_t b[232] = {0}; uint32_t sz = n < need ? n : need; memcpy(b, &sz, 4); tm(f, b + 4);
    int32_t v[] = {(int)f->em >= 0 ? (int)CTFontGetUnitsPerEm(f->ct) : 0, f->asc, -f->desc, f->lead, CTFontGetCapHeight(f->ct), CTFontGetXHeight(f->ct)}; memcpy(b + 96, v, 24); CGRect r = CTFontGetBoundingBox(f->ct); int32_t bx[4] = {r.origin.x, r.origin.y + r.size.height, r.origin.x + r.size.width, r.origin.y}; memcpy(b + 120, bx, 16); int32_t mac[3] = {f->asc, -f->desc, f->lead}; memcpy(b + 136, mac, 12); int32_t us[4] = {f->em / 14 + 1, f->em / 4, f->em / 14 + 1, CTFontGetUnderlinePosition(f->ct)}; memcpy(b + 184, us, 16); b[76] = f->weight >= 600 ? 0x20 : 0x40;
    if (n >= need) { uint16_t *q = (uint16_t *)(o + 232); uint64_t of[4] = {232, 232 + (k + 1) * 2, 232 + (k + 1) * 4, 232}; for (int j = 0; j < 2; j++) { [nm getCharacters:q + j * (k + 1) range:NSMakeRange(0, k)]; q[j * (k + 1) + k] = 0; } uint16_t *st = q + 2 * (k + 1); const char *rs = f->weight >= 600 ? "Bold" : "Regular"; int z = 0; for (; rs[z]; z++) st[z] = rs[z]; st[z] = 0; memcpy(b + 200, of, 32); } memcpy(o, b, 232); return sz; } }
G(GetTextFaceW, int, gdc *d, int n, uint16_t *o) { gobj *f = cur(d); int k = 0; while (f->face[k]) k++; if (o) { if (k > n - 1) k = n - 1; memcpy(o, f->face, k * 2); o[k] = 0; } return k + 1; }
G(EnumFontFamiliesExW, int, gdc *d, const uint8_t *lf, WINAPI64 int (*cb)(const uint8_t *, const uint8_t *, uint32_t, int64_t), int64_t lp, uint32_t fl) { @autoreleasepool { const uint16_t *want = (const uint16_t *)(lf + 28); NSArray *all = want[0] ? @[u16s(want, -1)] : [(NSArray *)CTFontManagerCopyAvailableFontFamilyNames() autorelease]; int r = 1;
    for (NSString *fam in all) { if ([fam hasPrefix:@"."]) continue; if (want[0] && ![[NSFontManager sharedFontManager] availableMembersOfFontFamily:face(fam)].count) continue; uint16_t fc[32] = {0}; NSUInteger k = fam.length > 31 ? 31 : fam.length; [fam getCharacters:fc range:NSMakeRange(0, k)]; for (int bold = 0; bold < (want[0] ? 2 : 1); bold++) { gobj *o = mkfont(-32, bold ? 700 : 400, 0, fc); uint8_t e[348], t[100]; memset(e, 0, 348); logfont(o, e); memcpy(e + 92, fc, 64); const char *st = bold ? "Bold" : "Regular"; for (int i = 0; st[i]; i++) e[220 + 2 * i] = st[i]; const char *sc = "Western"; for (int i = 0; sc[i]; i++) e[284 + 2 * i] = sc[i]; memset(t, 0, 100); tm(o, t); uint32_t nt[4] = {bold ? 0x20 : 0x40, CTFontGetUnitsPerEm(o->ct), CTFontGetUnitsPerEm(o->ct), CTFontGetUnitsPerEm(o->ct) / 2}; memcpy(t + 60, nt, 16); uint32_t sig[6] = {0x3, 0, 0, 0, 0x1, 0}; memcpy(t + 76, sig, 24); r = GCALL(int, cb, 4, W32_LOW(e, sizeof e), W32_LOW(t, sizeof t), 4, lp); CFRelease(o->ct); free(o); if (!r) return r; } } return r; } }
static int glyphs(gobj *f, const uint16_t *s, int n, CGGlyph *g) { CTFontGetGlyphsForCharacters(f->ct, s, g, n); return n; }
static int adv(gobj *f, CGGlyph g) { if (g == 0xffff) return 0; return (int)lround(CTFontGetAdvancesForGlyphs(f->ct, kCTFontOrientationHorizontal, &g, NULL, 1)); }
G(GetGlyphIndicesW, uint32_t, gdc *d, const uint16_t *s, int n, uint16_t *o, uint32_t fl) { glyphs(cur(d), s, n, o); if (fl & 1) for (int i = 0; i < n; i++) if (!o[i]) o[i] = 0xffff; return n; }
static int ext(gdc *d, const uint16_t *s, int n, int32_t *o) { gobj *f = cur(d); if (n < 0) { n = 0; while (s[n]) n++; } CGGlyph *g = malloc(n * 2 + 2); glyphs(f, s, n, g); int w = 0; for (int i = 0; i < n; i++) w += adv(f, g[i]); free(g); o[0] = w; o[1] = f->asc + f->desc; return 1; }
G(GetTextExtentPoint32W, int, gdc *d, const uint16_t *s, int n, int32_t *o) { return ext(d, s, n, o); }
G(GetTextExtentPoint32A, int, gdc *d, const char *s, int n, int32_t *o) { uint16_t *w = malloc(n * 2 + 2); for (int i = 0; i < n; i++) w[i] = (uint8_t)s[i]; int r = ext(d, w, n, o); free(w); return r; }
G(GetTextExtentExPointW, int, gdc *d, const uint16_t *s, int n, int mx, int32_t *fit, int32_t *dx, int32_t *o) { gobj *f = cur(d); int w = 0, k = 0, done = 0; for (int i = 0; i < n; i++) { CGGlyph g; CTFontGetGlyphsForCharacters(f->ct, &s[i], &g, 1); w += adv(f, g); if (dx) dx[i] = w; if (w <= mx && !done) k = i + 1; else done = 1; } if (fit) *fit = k; o[0] = w; o[1] = f->asc + f->desc; return 1; }
static void abc(gobj *f, CGGlyph g, int32_t *o) { CGRect r = CTFontGetBoundingRectsForGlyphs(f->ct, kCTFontOrientationHorizontal, &g, NULL, 1); int a = floor(r.origin.x), b = ceil(r.origin.x + r.size.width) - a; if (b < 1) b = 1; o[0] = a; o[1] = b; o[2] = adv(f, g) - a - b; }
G(GetCharABCWidthsI, int, gdc *d, uint32_t first, uint32_t n, const uint16_t *gi, int32_t *o) { for (uint32_t i = 0; i < n; i++) abc(cur(d), gi ? gi[i] : first + i, o + 3 * i); return 1; }
G(GetCharABCWidthsW, int, gdc *d, uint32_t a, uint32_t z, int32_t *o) { for (uint32_t c = a; c <= z; c++) { UniChar u = c; CGGlyph g; CTFontGetGlyphsForCharacters(cur(d)->ct, &u, &g, 1); abc(cur(d), g, o + 3 * (c - a)); } return 1; }
G(GetCharABCWidthsFloatW, int, gdc *d, uint32_t a, uint32_t z, float *o) { for (uint32_t c = a; c <= z; c++) { UniChar u = c; CGGlyph g; CTFontGetGlyphsForCharacters(cur(d)->ct, &u, &g, 1); int32_t v[3]; abc(cur(d), g, v); for (int k = 0; k < 3; k++) o[3 * (c - a) + k] = v[k]; } return 1; }
G(GetCharWidth32W, int, gdc *d, uint32_t a, uint32_t z, int32_t *o) { for (uint32_t c = a; c <= z; c++) { UniChar u = c; CGGlyph g; CTFontGetGlyphsForCharacters(cur(d)->ct, &u, &g, 1); o[c - a] = adv(cur(d), g); } return 1; }
/* the A and older forms PuTTY calls: one code per character here, so the same widths */
G(GetCharWidth32A, int, gdc *d, uint32_t a, uint32_t z, int32_t *o) { return w_gdi32_GetCharWidth32W(d, a, z, o); }
G(GetCharWidthA, int, gdc *d, uint32_t a, uint32_t z, int32_t *o) { return w_gdi32_GetCharWidth32W(d, a, z, o); }
G(GetCharWidthW, int, gdc *d, uint32_t a, uint32_t z, int32_t *o) { return w_gdi32_GetCharWidth32W(d, a, z, o); }
G(GetCharABCWidthsFloatA, int, gdc *d, uint32_t a, uint32_t z, float *o) { return w_gdi32_GetCharABCWidthsFloatW(d, a, z, o); }
G(GetTextExtentPointA, int, gdc *d, const char *s, int n, int32_t *o) { return w_gdi32_GetTextExtentPoint32A(d, s, n, o); }
G(GetFontData, uint32_t, gdc *d, uint32_t tag, uint32_t off, void *o, uint32_t n) { if (!tag) return ~0u; CFDataRef t = CTFontCopyTable(cur(d)->ct, __builtin_bswap32(tag), kCTFontTableOptionNoOptions); if (!t) return ~0u; uint32_t l = (uint32_t)CFDataGetLength(t), r = ~0u; if (!o) r = l; else if (off <= l) { r = n < l - off ? n : l - off; memcpy(o, CFDataGetBytePtr(t) + off, r); } CFRelease(t); return r; }
/* glyph shapes: metrics, grey bitmaps and outlines */
typedef struct { uint8_t *o, *b; uint32_t n, cap, poly; int open; CGPoint p0, p; } path;
static void put(path *q, const void *d, uint32_t n) { if (q->o && q->n + n <= q->cap) memcpy(q->o + q->n, d, n); q->n += n; }
static void fx(path *q, CGPoint p) { int32_t v[2] = {lround(p.x * 65536), lround(p.y * 65536)}; put(q, v, 8); }
static void fin(path *q) { if (q->open && q->o && q->poly + 4 <= q->cap) { uint32_t k = q->n - q->poly; memcpy(q->o + q->poly, &k, 4); } q->open = 0; }
static void walk(void *u, const CGPathElement *e) { path *q = u; uint16_t h[2]; switch (e->type) { case kCGPathElementMoveToPoint: { fin(q); q->poly = q->n; q->open = 1; uint32_t hd[2] = {0, 24}; put(q, hd, 8); fx(q, e->points[0]); q->p = q->p0 = e->points[0]; break; } case kCGPathElementAddLineToPoint: h[0] = 1; h[1] = 1; put(q, h, 4); fx(q, e->points[0]); q->p = e->points[0]; break; case kCGPathElementAddQuadCurveToPoint: h[0] = 2; h[1] = 2; put(q, h, 4); fx(q, e->points[0]); fx(q, e->points[1]); q->p = e->points[1]; break;
    case kCGPathElementAddCurveToPoint: { CGPoint a = q->p, b = e->points[0], c = e->points[1], z = e->points[2]; CGPoint m = {(a.x + 3 * b.x + 3 * c.x + z.x) / 8, (a.y + 3 * b.y + 3 * c.y + z.y) / 8}, c1 = {(-a.x + 9 * b.x + 3 * c.x - 3 * z.x / 1 + 2 * a.x - 2 * b.x + 2 * z.x) / 10, 0}; c1 = CGPointMake((3 * b.x - a.x) / 2 * 0.5 + (m.x) * 0.5, (3 * b.y - a.y) / 2 * 0.5 + m.y * 0.5); CGPoint c2 = CGPointMake((3 * c.x - z.x) / 2 * 0.5 + m.x * 0.5, (3 * c.y - z.y) / 2 * 0.5 + m.y * 0.5); h[0] = 2; h[1] = 4; put(q, h, 4); fx(q, c1); fx(q, m); fx(q, c2); fx(q, z); q->p = z; break; } default: break; } }
G(GetGlyphOutlineW, uint32_t, gdc *d, uint32_t ch, uint32_t fmt, uint8_t *gm, uint32_t cap, uint8_t *o, void *m2) { gobj *f = cur(d); CGGlyph g = ch; if (!(fmt & 0x80)) { UniChar u = ch; CTFontGetGlyphsForCharacters(f->ct, &u, &g, 1); } fmt &= 0x7f; CGRect r = CTFontGetBoundingRectsForGlyphs(f->ct, kCTFontOrientationHorizontal, &g, NULL, 1); int x0 = floor(r.origin.x), x1 = ceil(r.origin.x + r.size.width), y0 = floor(r.origin.y), y1 = ceil(r.origin.y + r.size.height); int w = x1 - x0 < 1 ? 1 : x1 - x0, h = y1 - y0 < 1 ? 1 : y1 - y0; int32_t v[4] = {w, h, x0, y1}; memcpy(gm, v, 16); int16_t c[2] = {adv(f, g), 0}; memcpy(gm + 16, c, 4);
    if (fmt == 0) return 0; if (fmt == 2) { path q = {o, 0, 0, o ? cap : 0}; CGPathRef p = CTFontCreatePathForGlyph(f->ct, g, NULL); if (p) { CGPathApply(p, &q, walk); CGPathRelease(p); } fin(&q); return q.n; }
    if (fmt == 1 || (fmt >= 4 && fmt <= 6)) { if (r.size.width <= 0) return 0; int st = fmt == 1 ? ((w + 31) / 32) * 4 : (w + 3) & ~3; if (!o) return st * h; if (cap < (uint32_t)(st * h)) return ~0u; uint8_t *b = calloc(w * h, 1); CGContextRef cx = CGBitmapContextCreate(b, w, h, 8, w, NULL, kCGImageAlphaOnly); CGPoint p = {-x0, -y0}; CTFontDrawGlyphs(f->ct, &g, &p, 1, cx); CGContextRelease(cx); int lv = fmt == 4 ? 4 : fmt == 5 ? 16 : 64; memset(o, 0, st * h); for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { uint8_t a = b[y * w + x]; if (fmt == 1) { if (a > 127) o[y * st + x / 8] |= 0x80 >> (x & 7); } else o[y * st + x] = (a * lv + 127) / 255; } free(b); return st * h; } return ~0u; }
#import <QuartzCore/QuartzCore.h>
#include <pthread.h>
#include "draw.h"
G(GetObjectW, int, gobj *o, int n, uint8_t *p) { if (!o || (uint64_t)o < 0x10000) return 0; if (o->kind == 4) { uint8_t l[92]; logfont(o, l); if (p) memcpy(p, l, n < 92 ? n : 92); return 92; } if (o->kind == 1) { uint8_t b[104] = {0}; int32_t v[4] = {0, o->w, abs(o->h), o->stride}; memcpy(b, v, 16); uint16_t pb[2] = {1, o->bpp}; memcpy(b + 16, pb, 4); memcpy(b + 24, &o->bits, 8); uint32_t hd[10] = {40, o->w, o->h, o->bpp << 16 | 1, 0, o->stride * abs(o->h)}; memcpy(b + 32, hd, 40); int k = n >= 104 ? 104 : 32; if (p) memcpy(p, b, n < k ? n : k); return k; } if (o->kind == 2) { uint32_t b[4] = {0, o->color, 0, 0}; if (p) memcpy(p, b, n < 16 ? n : 16); return 16; } return 0; }
G(GetCharWidthI, int, gdc *d, uint32_t first, uint32_t n, const uint16_t *gi, int32_t *o) { for (uint32_t i = 0; i < n; i++) o[i] = adv(cur(d), gi ? gi[i] : first + i); return 1; }
G(GetObjectA, int, gobj *o, int n, uint8_t *p) {   /* a font's LOGFONTA is LOGFONTW with a byte face name */
    uint8_t w[92]; int r = w_gdi32_GetObjectW(o, sizeof w, w);
    if (r != 92) return w_gdi32_GetObjectW(o, n, p);
    if (!p) return 60;
    uint8_t a[60]; memcpy(a, w, 28); for (int i = 0; i < 32; i++) { uint16_t c; memcpy(&c, w + 28 + 2 * i, 2); a[28 + i] = c < 128 ? (uint8_t)c : '?'; }
    a[59] = 0; memcpy(p, a, n < 60 ? n : 60); return n < 60 ? n : 60;
}
/* ---- GDI+ flat API, the part SumatraPDF draws its frame with: solid fills, lines and string formats over GDI */
typedef struct { gdc *dc; } gpg;
typedef struct { uint32_t argb; float w; } gpb;
static uint32_t argb_ref(uint32_t c) { return (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff); }
W64(gdiplus, GdipAlloc, void *, uint64_t n) { return malloc(n ? n : 1); }
W64(gdiplus, GdipFree, void, void *p) { free(p); }
/* GDI+ bitmaps are not drawn yet: NotImplemented (6) lets the program take its plain GDI path instead of stopping */
W64(gdiplus, GdipCreateBitmapFromScan0, int, int w, int h, int stride, int fmt, void *bits, void **o) { if (o) *o = 0; return 6; }
W64(gdiplus, GdipGetImageGraphicsContext, int, void *img, void **o) { if (o) *o = 0; return img ? 6 : 2; }
W64(gdiplus, GdipCreateFontFromLogfontA, int, void *dc, const void *lf, void **o) { if (o) *o = 0; return 6; }
W64(gdiplus, GdipCreateFromHDC, int, gdc *d, gpg **o) { if (!o) return 2; gpg *g = calloc(1, sizeof *g); g->dc = d; *o = g; return 0; }
W64(gdiplus, GdipCreateFromHWND, int, void *w, gpg **o) { if (!o) return 2; *o = calloc(1, sizeof(gpg)); return 0; }
W64(gdiplus, GdipDeleteGraphics, int, gpg *g) { free(g); return 0; }
W64(gdiplus, GdipGetDC, int, gpg *g, gdc **d) { if (d) *d = g ? g->dc : 0; return 0; }
W64(gdiplus, GdipReleaseDC, int, gpg *g, gdc *d) { return 0; }
W64(gdiplus, GdipCreateSolidFill, int, uint32_t c, gpb **o) { if (!o) return 2; gpb *b = calloc(1, sizeof *b); b->argb = c; *o = b; return 0; }
W64(gdiplus, GdipCreatePen1, int, uint32_t c, float w, int unit, gpb **o) { if (!o) return 2; gpb *b = calloc(1, sizeof *b); b->argb = c; b->w = w; *o = b; return 0; }
W64(gdiplus, GdipDeleteBrush, int, gpb *b) { free(b); return 0; }
W64(gdiplus, GdipDeletePen, int, gpb *b) { free(b); return 0; }
W64(gdiplus, GdipFillRectangleI, int, gpg *g, gpb *b, int x, int y, int w, int h) {
    if (!g || !b || !g->dc) return 2; if ((b->argb >> 24) == 0) return 0;
    int32_t r[4] = {x, y, x + w, y + h}; gobj *br = w_gdi32_CreateSolidBrush(argb_ref(b->argb)); w_user32_FillRect(g->dc, r, br); w_gdi32_DeleteObject(br); return 0;
}
W64(gdiplus, GdipFillRectangle, int, gpg *g, gpb *b, float x, float y, float w, float h) { return w_gdiplus_GdipFillRectangleI(g, b, (int)x, (int)y, (int)(w + .5f), (int)(h + .5f)); }
W64(gdiplus, GdipDrawLineI, int, gpg *g, gpb *p, int x1, int y1, int x2, int y2) {
    if (!g || !p || !g->dc) return 2;
    gobj *pen = w_gdi32_CreatePen(0, p->w < 1 ? 1 : (int)(p->w + .5f), argb_ref(p->argb)), *old = w_gdi32_SelectObject(g->dc, pen);
    w_gdi32_MoveToEx(g->dc, x1, y1, 0); w_gdi32_LineTo(g->dc, x2, y2); w_gdi32_SelectObject(g->dc, old); w_gdi32_DeleteObject(pen); return 0;
}
W64(gdiplus, GdipDrawRectangleI, int, gpg *g, gpb *p, int x, int y, int w, int h) {
    w_gdiplus_GdipDrawLineI(g, p, x, y, x + w, y); w_gdiplus_GdipDrawLineI(g, p, x + w, y, x + w, y + h);
    w_gdiplus_GdipDrawLineI(g, p, x + w, y + h, x, y + h); return w_gdiplus_GdipDrawLineI(g, p, x, y + h, x, y);
}
/* rendering hints change nothing GDI draws */
W64(gdiplus, GdipSetCompositingMode, int, gpg *g, int m) { return 0; }
W64(gdiplus, GdipSetCompositingQuality, int, gpg *g, int m) { return 0; }
W64(gdiplus, GdipSetPageUnit, int, gpg *g, int m) { return 0; }
W64(gdiplus, GdipSetSmoothingMode, int, gpg *g, int m) { return 0; }
W64(gdiplus, GdipSetTextRenderingHint, int, gpg *g, int m) { return 0; }
W64(gdiplus, GdipSetPixelOffsetMode, int, gpg *g, int m) { return 0; }
W64(gdiplus, GdipSetInterpolationMode, int, gpg *g, int m) { return 0; }
typedef struct { int flags, align, line, trim; } gpsf;
W64(gdiplus, GdipStringFormatGetGenericDefault, int, gpsf **o) { static gpsf d; if (o) *o = &d; return 0; }
W64(gdiplus, GdipStringFormatGetGenericTypographic, int, gpsf **o) { static gpsf d; if (o) *o = &d; return 0; }
W64(gdiplus, GdipCreateStringFormat, int, int fl, uint16_t lang, gpsf **o) { if (!o) return 2; *o = calloc(1, sizeof(gpsf)); (*o)->flags = fl; return 0; }
W64(gdiplus, GdipCloneStringFormat, int, gpsf *f, gpsf **o) { if (!o) return 2; *o = malloc(sizeof(gpsf)); if (f) **o = *f; else memset(*o, 0, sizeof(gpsf)); return 0; }
W64(gdiplus, GdipDeleteStringFormat, int, gpsf *f) { return 0; }   /* the generic defaults are static: freeing one would break the next */
W64(gdiplus, GdipSetStringFormatFlags, int, gpsf *f, int v) { if (f) f->flags = v; return 0; }
W64(gdiplus, GdipSetStringFormatAlign, int, gpsf *f, int v) { if (f) f->align = v; return 0; }
W64(gdiplus, GdipSetStringFormatLineAlign, int, gpsf *f, int v) { if (f) f->line = v; return 0; }
W64(gdiplus, GdipSetStringFormatTrimming, int, gpsf *f, int v) { if (f) f->trim = v; return 0; }
typedef struct { gobj *f; } gpf;
W64(gdiplus, GdipCreateFontFromDC, int, gdc *d, gpf **o) { if (!o) return 2; gpf *f = calloc(1, sizeof *f); f->f = d ? w_gdi32_GetCurrentObject(d, 6) : 0; *o = f; return 0; }
W64(gdiplus, GdipDeleteFont, int, gpf *f) { free(f); return 0; }
