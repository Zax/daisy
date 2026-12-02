/* Windows, messages, keyboard, mouse and raw input of 64-bit programs, on Cocoa. The program's main thread is the Mac main thread. */
#include "w64.h"
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
typedef WINAPI64 int64_t (*wndproc)(void *, uint32_t, uint64_t, int64_t);
typedef struct { void *h; uint32_t m, pad; uint64_t w; int64_t l; uint32_t t; int32_t x, y; } msg64;
typedef struct { int min, max, page, pos, track, drag; } sbar; struct gobj; struct gdc;
typedef struct w64win { uint32_t magic; NSWindow *win; wndproc proc; uint32_t style, ex, cs; char cls[64]; int shown; uint32_t tid; int msgonly; struct w64win *parent, *owner, *kid, *next, *lastf; int rx, ry, rw, rh; uint16_t *t16; uint64_t id; void *inst; uint8_t *xb; int nx, klass, ansi; int64_t ud; struct gobj *br; struct gobj *font; struct gdc *ownDC; int dirty, erase, ncdirty, whole, dying, clear, trk, extra, cblis; int32_t dr[4]; sbar sb[2]; int sbon[2]; void *ctl; struct hm *menu; void *subs, *subold; } w64win;
#define NWIN 8192
#include <wctype.h>
#include <ctype.h>
void *w64_native_fn(const char *, const char *); extern const w64_mod *w64_main; static const uint8_t *w_base(void) { return (const uint8_t *)(w64_main ? w64_main->base : 0); }
static w64win *g_w[NWIN]; static int g_nw; static msg64 g_q[4096]; static uint32_t g_qr, g_qw; static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER; static int g_quit = -1; static uint8_t g_key[256]; static double g_mx, g_my; static int g_hide, g_raw; static w64win *g_focus;
static struct { int32_t dx, dy; uint32_t btn, wheel, vk, scan, up, kind; } g_rawq[256]; static uint32_t g_rawn;
#define U(n, r, ...) W64(user32, n, r, __VA_ARGS__)
#define BOTH(n, r, args, body) W64(user32, n##A, r, args) body W64(user32, n##W, r, args) body
extern int w64_plugin_mode;   /* plugwin.h */
static uint32_t g_qt[4096]; static pthread_cond_t g_qc = PTHREAD_COND_INITIALIZER; static uint32_t g_quit_t;
static uint32_t self(void) { uint8_t *t = w64_teb(); return t ? *(uint32_t *)(t + DAISY_W32_TID) : 0; }
/* Cocoa lives on the Mac main thread; the program runs on its own threads */
static void on_main(void (^b)(void)) { if (pthread_main_np()) b(); else dispatch_sync(dispatch_get_main_queue(), b); }
static void postt(uint32_t tid, w64win *w, uint32_t m, uint64_t wp, int64_t lp) { pthread_mutex_lock(&g_m); if (g_qw - g_qr < 4096) { g_qt[g_qw % 4096] = tid; msg64 *x = &g_q[g_qw++ % 4096]; x->h = w; x->m = m; x->w = wp; x->l = lp; x->t = (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000); x->x = (int)g_mx; x->y = (int)g_my; } else fprintf(stderr, "user32: message queue full\n"); pthread_cond_broadcast(&g_qc); pthread_mutex_unlock(&g_m); void w64_wake(void); w64_wake(); }
static void post(w64win *w, uint32_t m, uint64_t wp, int64_t lp) { if (w && m == 0x200) { pthread_mutex_lock(&g_m); for (uint32_t i = g_qr; i != g_qw; i++) { msg64 *x = &g_q[i % 4096]; if (x->h == w && x->m == m && (i + 1 == g_qw)) { x->w = wp; x->l = lp; x->x = (int)g_mx; x->y = (int)g_my; pthread_mutex_unlock(&g_m); return; } } pthread_mutex_unlock(&g_m); } postt(w ? w->tid : self(), w, m, wp, lp); }
/* a message sent to another thread's window runs on that thread, when it next looks at its messages */
typedef struct sreq { struct sreq *next; w64win *w; uint32_t m; uint64_t wp; int64_t lp, res; int done; } sreq; static sreq *g_sr;
static void drain(void) { uint32_t me = self(); for (;;) { pthread_mutex_lock(&g_m); sreq **p = &g_sr; while (*p && (*p)->w->tid != me) p = &(*p)->next; sreq *q = *p; if (q) *p = q->next; pthread_mutex_unlock(&g_m); if (!q) return; q->res = q->w->proc ? WCALL(q->w->proc, q->w, q->m, q->wp, q->lp) : 0; pthread_mutex_lock(&g_m); q->done = 1; pthread_cond_broadcast(&g_qc); pthread_mutex_unlock(&g_m); } }
static void qwait(int ms) { struct timespec ts = {0, ms * 1000000}; pthread_cond_timedwait_relative_np(&g_qc, &g_m, &ts); }
static int64_t wsend(w64win *w, uint32_t m, uint64_t wp, int64_t lp) { if (!w || !w->proc) return 0; uint32_t me = self(); if (!w->tid || w->tid == me) return WCALL(w->proc, w, m, wp, lp); if (!me) { postt(w->tid, w, m, wp, lp); return 0; }
    sreq q = {0, w, m, wp, lp}; pthread_mutex_lock(&g_m); sreq **p = &g_sr; while (*p) p = &(*p)->next; *p = &q; pthread_cond_broadcast(&g_qc); while (!q.done) { pthread_mutex_unlock(&g_m); drain(); pthread_mutex_lock(&g_m); if (!q.done) qwait(10); } pthread_mutex_unlock(&g_m); return q.res; }
@interface W64View : NSView @end
@implementation W64View
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (void)keyDown:(NSEvent *)e {}
@end
@interface W64Win : NSWindow @end
@implementation W64Win
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end
@interface W64Del : NSObject <NSWindowDelegate> { @public w64win *w; } @end
@implementation W64Del
- (BOOL)windowShouldClose:(id)s { post(w, 0x10, 0, 0); return NO; }
- (void)windowDidBecomeKey:(id)n { void w64_bar(w64win *); w64_bar(w); post(w, 0x7fe0, 0, 0); }
- (void)quitw:(id)s { post(w, 0x10, 0, 0); }
- (void)windowDidResignKey:(id)n { memset(g_key, 0, 256); post(w, 6, 0, 0); if (![NSApp isActive]) post(w, 0x1c, 0, 0); }
- (void)moved { NSRect c = [w->win contentRectForFrameRect:w->win.frame]; int x = c.origin.x, y = w64_screen().height - c.origin.y - c.size.height; post(w, 0x7fe1, (uint64_t)(uint32_t)x << 32 | (uint32_t)y, (int64_t)((uint64_t)(uint32_t)(int)c.size.width << 32 | (uint32_t)(int)c.size.height)); }
- (void)windowDidResize:(id)n { [self moved]; }
- (void)windowDidMove:(id)n { [self moved]; }
@end
/* Mac key code -> {virtual key, scan code}; scan bit 0x100 = extended */
static const uint16_t km[128][2] = {[0]={'A',0x1e},[1]={'S',0x1f},[2]={'D',0x20},[3]={'F',0x21},[4]={'H',0x23},[5]={'G',0x22},[6]={'Z',0x2c},[7]={'X',0x2d},[8]={'C',0x2e},[9]={'V',0x2f},[11]={'B',0x30},[12]={'Q',0x10},[13]={'W',0x11},[14]={'E',0x12},[15]={'R',0x13},[16]={'Y',0x15},[17]={'T',0x14},[18]={'1',2},[19]={'2',3},[20]={'3',4},[21]={'4',5},[22]={'6',7},[23]={'5',6},[24]={0xbb,0xd},[25]={'9',0xa},[26]={'7',8},[27]={0xbd,0xc},[28]={'8',9},[29]={'0',0xb},[30]={0xdd,0x1b},[31]={'O',0x18},[32]={'U',0x16},[33]={0xdb,0x1a},[34]={'I',0x17},[35]={'P',0x19},[36]={0xd,0x1c},[37]={'L',0x26},[38]={'J',0x24},[39]={0xde,0x28},[40]={'K',0x25},[41]={0xba,0x27},[42]={0xdc,0x2b},[43]={0xbc,0x33},[44]={0xbf,0x35},[45]={'N',0x31},[46]={'M',0x32},[47]={0xbe,0x34},[48]={9,0xf},[49]={0x20,0x39},[50]={0xc0,0x29},[51]={8,0xe},[53]={0x1b,1},[54]={0x5c,0x15c},[55]={0x5b,0x15b},[56]={0xa0,0x2a},[57]={0x14,0x3a},[58]={0xa4,0x38},[59]={0xa2,0x1d},[60]={0xa1,0x36},[61]={0xa5,0x138},[62]={0xa3,0x11d},[65]={0x6e,0x53},[67]={0x6a,0x37},[69]={0x6b,0x4e},[75]={0x6f,0x135},[76]={0xd,0x11c},[78]={0x6d,0x4a},[82]={0x60,0x52},[83]={0x61,0x4f},[84]={0x62,0x50},[85]={0x63,0x51},[86]={0x64,0x4b},[87]={0x65,0x4c},[88]={0x66,0x4d},[89]={0x67,0x47},[91]={0x68,0x48},[92]={0x69,0x49},[96]={0x74,0x3f},[97]={0x75,0x40},[98]={0x76,0x41},[99]={0x72,0x3d},[100]={0x77,0x42},[101]={0x78,0x43},[103]={0x7a,0x57},[109]={0x79,0x44},[111]={0x7b,0x58},[114]={0x2d,0x152},[115]={0x24,0x147},[116]={0x21,0x149},[117]={0x2e,0x153},[118]={0x73,0x3e},[119]={0x23,0x14f},[120]={0x71,0x3c},[121]={0x22,0x151},[122]={0x70,0x3b},[123]={0x25,0x14b},[124]={0x27,0x14d},[125]={0x28,0x150},[126]={0x26,0x148}};
static void rawpush(int kind, int dx, int dy, uint32_t btn, uint32_t wheel, uint32_t vk, uint32_t sc, int up) { if (!(g_raw & (kind ? 2 : 1))) return; uint32_t i = g_rawn++ % 256; g_rawq[i].kind = kind; g_rawq[i].dx = dx; g_rawq[i].dy = dy; g_rawq[i].btn = btn; g_rawq[i].wheel = wheel; g_rawq[i].vk = vk; g_rawq[i].scan = sc; g_rawq[i].up = up; post(g_focus, 0xff, 0, 0x1000 + i); }
static uint8_t g_code[256]; static void keyev(w64win *w, int code, int down, int rep) { uint32_t vk = km[code & 127][0], sc = km[code & 127][1]; if (!vk) return; g_code[vk & 255] = code & 127; uint32_t g = vk >= 0xa0 && vk <= 0xa1 ? 0x10 : vk >= 0xa2 && vk <= 0xa3 ? 0x11 : vk >= 0xa4 && vk <= 0xa5 ? 0x12 : vk; g_key[vk] = g_key[g] = down ? 0x80 : 0; int sys = g == 0x12 || (g_key[0x12] && g != 0x11); rawpush(1, 0, 0, 0, 0, g, sc, !down); post(w, (sys ? 0x104 : 0x100) + !down, g, 1 | (int64_t)(sc & 0xff) << 16 | (int64_t)(sc >> 8) << 24 | (rep ? 1ll << 30 : 0) | (down ? 0 : 3ll << 30)); }
static void mouse(w64win *w, uint32_t m, int vk, int down, uint32_t rbtn, uint64_t extra) { if (vk) g_key[vk] = down ? 0x80 : 0; uint64_t k = (g_key[1] ? 1 : 0) | (g_key[2] ? 2 : 0) | (g_key[0x10] ? 4 : 0) | (g_key[0x11] ? 8 : 0) | (g_key[4] ? 16 : 0); post(w, m, k | extra, ((int64_t)(int)g_my & 0xffff) << 16 | ((int)g_mx & 0xffff)); if (rbtn) rawpush(0, 0, 0, rbtn, (uint32_t)(extra >> 16), 0, 0, 0); }
static void poschanged(w64win *w) { uint8_t b[40] = {0}; memcpy(b, &w, 8); int32_t v[5] = {w->rx, w->ry, w->rw, w->rh, 3}; memcpy(b + 16, v, 20); wsend(w, 0x47, 0, (int64_t)b); }
static w64win *of(NSWindow *n) { for (int i = 0; i < g_nw; i++) if (g_w[i] && g_w[i]->win == n) return g_w[i]; return 0; }
static int g_app; static unichar g_chars; static uint16_t g_typed[128];
/* W64_CLICK="secs:x,y secs:x,y": clicks in the window's client area, for test runs */
static void autoclick(void) { static const char *c; static int init; static double t0; if (!init) { init = 1; c = getenv("W64_CLICK"); t0 = CFAbsoluteTimeGetCurrent(); } if (!c || !*c) return;
    int s, x, y, n = 0; if (sscanf(c, "%d:%d,%d %n", &s, &x, &y, &n) != 3) { c = 0; return; } double t = CFAbsoluteTimeGetCurrent() - t0; w64win *w = g_focus; if (t < s || !w || !w->win) return; static int st; static double tn; if (t < tn) return;
    NSRect f = w->win.contentView.bounds; NSPoint p = {x, f.size.height - y}, g = [w->win convertPointToScreen:p]; CGPoint q = {g.x, w64_screen().height - g.y}; NSEventType ty[4] = {NSEventTypeMouseMoved, NSEventTypeMouseMoved, NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp};
    if (!st) CGWarpMouseCursorPosition(q); [NSApp postEvent:[NSEvent mouseEventWithType:ty[st] location:p modifierFlags:0 timestamp:0 windowNumber:w->win.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1] atStart:NO];
    tn = t + .3; if (++st == 4) { st = 0; c += n; } }
/* The mouse is the game's only while it is the active app and the player has not reached for Command, as with a Mac
   game: switching away (Cmd-Tab, a click on another app) or holding Command gives the pointer back, and a click in the
   game's window takes it again. Games re-centre the pointer every frame, which otherwise froze it for the whole Mac. */
static int g_clip, g_letgo, g_cursor_hidden; static volatile int g_owned = 1;
static void mouse_apply(void) {   /* main thread */
    int own = NSApp.isActive && !g_letgo; if (own != g_owned && getenv("W64_TRACE")) fprintf(stderr, "w64: mouse %s\n", own ? "taken by the game" : "given back"); g_owned = own;
    CGAssociateMouseAndMouseCursorPosition(!(own && g_clip));
    int hide = own && g_hide; if (hide != g_cursor_hidden) { if (hide) [NSCursor hide]; else [NSCursor unhide]; g_cursor_hidden = hide; }
}
static void mouse_watch(void) {   /* main thread, once */
    static int once; if (once) return; once = 1; NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    [nc addObserverForName:NSApplicationDidResignActiveNotification object:nil queue:nil usingBlock:^(NSNotification *n) { (void)n; mouse_apply(); }];
    [nc addObserverForName:NSApplicationDidBecomeActiveNotification object:nil queue:nil usingBlock:^(NSNotification *n) { (void)n; g_letgo = 0; mouse_apply(); }];
}
static void events(int wait) {
    @autoreleasepool { autoclick(); mouse_watch(); NSEvent *e; NSDate *until = wait ? [NSDate dateWithTimeIntervalSinceNow:0.5] : nil;
    while ((e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until inMode:NSDefaultRunLoopMode dequeue:YES])) { until = nil; w64win *w = of(e.window); if (!w) w = g_focus; int fwd = 1;
        if (w) { NSPoint p = e.window == w->win ? e.locationInWindow : [w->win convertPointFromScreen:[NSEvent mouseLocation]]; double H = w->win.contentView.bounds.size.height;
            switch (e.type) {
            case NSEventTypeKeyDown: { int cmd = (e.modifierFlags & NSEventModifierFlagCommand) != 0, desk = w->kid || w->menu || w->owner; if (cmd && desk && e.keyCode != 12 && e.keyCode != 4) { g_key[0x11] = 0x80; keyev(w, e.keyCode, 1, e.isARepeat); keyev(w, e.keyCode, 0, 0); fwd = 0; } else if (!cmd) { keyev(w, e.keyCode, 1, e.isARepeat); g_chars = e.characters.length ? [e.characters characterAtIndex:0] : 0; if (desk && g_chars >= 32 && g_chars < 0xf700 && g_chars != 127 && !(e.modifierFlags & NSEventModifierFlagControl)) g_typed[e.keyCode & 127] = (uint16_t)g_chars; else g_typed[e.keyCode & 127] = 0; fwd = 0; } break; }
            case NSEventTypeKeyUp: keyev(w, e.keyCode, 0, 0); fwd = 0; break;
            case NSEventTypeFlagsChanged: if ((e.modifierFlags & NSEventModifierFlagCommand) && (g_clip || g_hide) && !g_letgo) { g_letgo = 1; mouse_apply(); }   /* Command gives the pointer back */
                { uint32_t vk = km[e.keyCode & 127][0]; if ((vk == 0x5b || vk == 0x5c) && (w->kid || w->menu || w->owner)) { int dn = (e.modifierFlags & NSEventModifierFlagCommand) != 0; g_key[0x11] = g_key[0xa2] = dn ? 0x80 : 0; post(w, dn ? 0x100 : 0x101, 0x11, 1 | 0x1dll << 16 | (dn ? 0 : 3ll << 30)); } else if (vk) keyev(w, e.keyCode, !g_key[vk], 0); break; }
            case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged: case NSEventTypeRightMouseDragged: case NSEventTypeOtherMouseDragged: g_mx = p.x; g_my = H - p.y; { static double fx, fy; fx += e.deltaX; fy += e.deltaY; int ix = (int)fx, iy = (int)fy; fx -= ix; fy -= iy; if (ix || iy) rawpush(0, ix, iy, 0, 0, 0, 0, 0); } mouse(w, 0x200, 0, 0, 0, 0); break;
            case NSEventTypeLeftMouseDown: if (g_letgo) { g_letgo = 0; mouse_apply(); }   /* a click in the game takes it again */
                g_mx = p.x; g_my = H - p.y; mouse(w, e.clickCount == 2 ? 0x203 : 0x201, 1, 1, 1, 0); break; case NSEventTypeLeftMouseUp: g_mx = p.x; g_my = H - p.y; mouse(w, 0x202, 1, 0, 2, 0); break;
            case NSEventTypeRightMouseDown: g_mx = p.x; g_my = H - p.y; mouse(w, 0x204, 2, 1, 4, 0); break; case NSEventTypeRightMouseUp: mouse(w, 0x205, 2, 0, 8, 0); break; case NSEventTypeOtherMouseDown: mouse(w, 0x207, 4, 1, 0x10, 0); break; case NSEventTypeOtherMouseUp: mouse(w, 0x208, 4, 0, 0x20, 0); break;
            case NSEventTypeScrollWheel: { int d = (int)(e.hasPreciseScrollingDeltas ? e.scrollingDeltaY * 12 : e.scrollingDeltaY * 120); g_mx = p.x; g_my = H - p.y; if (d) mouse(w, 0x20a, 0, 0, 0x400, (uint64_t)(uint16_t)d << 16); break; }
            default: break; } }
        if (fwd) [NSApp sendEvent:e]; } } }
/* Core Animation sends the main thread's layer changes to the screen when the run loop goes to sleep; this loop polls for
   events and may never sleep, so it flushes them itself. Without it a Metal layer added for a game never reached the
   screen and every frame presented into it was dropped (presentedTime 0). */
void w64_main_loop(void) { for (;;) @autoreleasepool { if (g_app) events(1); else CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.2, true); [CATransaction flush]; } }
static void plug_wait_hook(void);   /* plugwin.h */
static void pump(int wait) { drain(); if (wait) { pthread_mutex_lock(&g_m); qwait(10); pthread_mutex_unlock(&g_m); plug_wait_hook(); drain(); } }
typedef struct { w64win *w; uint64_t id; uint32_t ms, tid; uint64_t due; void *f; } tmr; static tmr g_tm[256]; static uint64_t g_tid = 1000;
static uint64_t nowms(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000; }
static int due(msg64 *o, w64win *w) { uint32_t me = self(); uint64_t t = nowms(); for (int i = 0; i < 256; i++) if (g_tm[i].ms && g_tm[i].tid == me && (!w || g_tm[i].w == w) && t >= g_tm[i].due) { g_tm[i].due = t + g_tm[i].ms; memset(o, 0, sizeof *o); o->h = g_tm[i].w; o->m = 0x113; o->w = g_tm[i].id; o->l = (int64_t)g_tm[i].f; o->t = (uint32_t)t; return 1; } return 0; }
static const char *nrw(const uint16_t *w, char *b, int n) { int i = 0; for (; w && w[i] && i < n - 1; i++) b[i] = (char)w[i]; b[i] = 0; return b; }
#define CX1 ((int)w64_screen().width)
#define CY1 ((int)w64_screen().height)
static int mine(void) { uint32_t me = self(); int r = 0; pthread_mutex_lock(&g_m); for (uint32_t i = g_qr; i != g_qw; i++) if (!g_qt[i % 4096] || g_qt[i % 4096] == me) { r = 1; break; } if (g_quit >= 0 && g_quit_t == me) r = 1; for (sreq *q = g_sr; q; q = q->next) if (q->w->tid == me) r = 1; uint64_t t = nowms(); for (int i = 0; i < 256; i++) if (g_tm[i].ms && g_tm[i].tid == me && t >= g_tm[i].due) r = 1; pthread_mutex_unlock(&g_m); return r; }
U(TranslateMessage, int, msg64 *m) { if (m->m != 0x100 || (g_key[0x11] && !(g_key[0x12]))) { if (m->m == 0x100 && g_key[0x11] && m->w >= 'A' && m->w <= 'Z') post(m->h, 0x102, m->w - 64, m->l); return m->m == 0x100; } { uint16_t ty = g_typed[g_code[m->w & 255]]; if (ty) { post(m->h, 0x102, ty, m->l); return 1; } } uint32_t k = (uint32_t)m->w; int sh = g_key[0x10] != 0; uint32_t c = k >= 'A' && k <= 'Z' ? (sh ? k : k + 32) : k >= '0' && k <= '9' ? (sh ? ")!@#$%^&*("[k - '0'] : k) : k == 0x20 || k == 8 || k == 13 || k == 27 || k == 9 ? k : 0; if (!c) { static const char *t = "\xba;:\xbb=+\xbc,<\xbd-_\xbe.>\xbf/?\xc0`~\xdb[{\xdc\\|\xdd]}\xde'\""; for (int i = 0; t[i]; i += 3) if ((uint8_t)t[i] == k) c = t[i + 1 + sh]; } if (c) post(m->h, 0x102, c, m->l); return c != 0; }
static void *w_user32_CopyImage_(void *b, int x, int y) { WINAPI64 void *(*f)(void *, uint32_t, int, int, uint32_t) = w64_native_fn("user32.dll", "CopyImage"); return f(b, 0, x, y, 0); }
static WINAPI64 void *w_user32_SetCursor(void *);
#include "win.h"
void w64_bar(w64win *w) { showbar(w); }
/* Windows activates a window when its program shows it; macOS may delay or refuse focus, and then no key event arrives */
U(PostQuitMessage, void, int c) { g_quit_t = self(); g_quit = c; }
U(GetAsyncKeyState, int16_t, int k) { pump(0); return g_key[k & 255] ? (int16_t)0x8000 : 0; }
U(GetKeyState, int16_t, int k) { return g_key[k & 255] ? (int16_t)0x8000 : 0; }
U(GetKeyboardState, int, uint8_t *o) { memcpy(o, g_key, 256); return 1; }
U(GetCursorPos, int, int32_t *p) { NSPoint m = [NSEvent mouseLocation]; p[0] = m.x; p[1] = w64_screen().height - m.y; return 1; }
U(SetCursorPos, int, int x, int y) { { static int n; if (getenv("W64_TRACE") && n++ < 3) fprintf(stderr, "w64: SetCursorPos %d,%d owned %d\n", x, y, g_owned); } if (!g_owned) return 1; CGWarpMouseCursorPosition(CGPointMake(x, y)); return 1; }
U(ShowCursor, int, int s) { static int c; c += s ? 1 : -1; int h = c < 0; if (h != g_hide) { g_hide = h; on_main(^{ mouse_apply(); }); } return c; }
U(ClipCursor, int, const int32_t *r) { int k = r != 0; if (k != g_clip) { g_clip = k; on_main(^{ mouse_apply(); }); } return 1; }
U(GetDesktopWindow, void *, void) { return 0; }
U(GetSystemMetrics, int, int i) { NSSize s = w64_screen(); return i == 0 || i == 78 ? s.width : i == 1 || i == 79 ? s.height : i == 80 ? 1 : i == 19 ? 1 : i == 43 ? 3 : 0; }
U(RegisterRawInputDevices, int, const uint8_t *d, uint32_t n, uint32_t sz) { for (uint32_t i = 0; i < n; i++, d += sz) { uint16_t u = *(uint16_t *)(d + 2); uint32_t rm = *(uint32_t *)(d + 4) & 1; int b = u == 2 ? 1 : u == 6 ? 2 : 0; if (rm) g_raw &= ~b; else g_raw |= b; } return 1; }
U(GetRawInputData, uint32_t, uint64_t h, uint32_t cmd, uint8_t *o, uint32_t *n, uint32_t hs) { uint32_t i = (uint32_t)(h - 0x1000) & 255, k = g_rawq[i].kind, need = cmd == 0x10000005 ? 24 : k ? 40 : 48; if (!o) { *n = need; return 0; } if (*n < need) return ~0u; memset(o, 0, need); uint32_t hd[2] = {k ? 1 : 0, k ? 40 : 48}; memcpy(o, hd, 8); o[8] = 1; if (need == 24) return 24;
    if (k) { uint16_t v[4] = {g_rawq[i].scan & 0xff, (g_rawq[i].up ? 1 : 0) | (g_rawq[i].scan >> 8 ? 2 : 0), 0, g_rawq[i].vk}; memcpy(o + 24, v, 8); uint32_t m = g_rawq[i].up ? 0x101 : 0x100; memcpy(o + 32, &m, 4); } else { uint16_t f[2] = {g_rawq[i].btn, g_rawq[i].wheel}; memcpy(o + 28, f, 4); memcpy(o + 36, &g_rawq[i].dx, 4); memcpy(o + 40, &g_rawq[i].dy, 4); } return need; }
/* ---- second group: displays, properties, cursors, clipboard, timers */
U(EnumDisplayMonitors, int, void *dc, void *clip, WINAPI64 int (*f)(void *, void *, int32_t *, int64_t), int64_t l) { int32_t r[4] = {0, 0, CX1, CY1}; return GCALL(int, f, 4, (void *)0x77, (void *)0, W32_LOW(r, 16), l); }
static void minfo(uint8_t *o, int wide) { int32_t r[4] = {0, 0, CX1, CY1}; memcpy(o + 4, r, 16); memcpy(o + 20, r, 16); uint32_t one = 1; memcpy(o + 36, &one, 4); uint32_t n; memcpy(&n, o, 4); if (wide && n >= 104) { const char *s = "\\\\.\\DISPLAY1"; uint16_t *d = (uint16_t *)(o + 40); while ((*d++ = *s++)) ; } else if (!wide && n >= 72) strcpy((char *)o + 40, "\\\\.\\DISPLAY1"); }
U(GetMonitorInfoW, int, void *m, uint8_t *o) { minfo(o, 1); return 1; }
U(GetMonitorInfoA, int, void *m, uint8_t *o) { minfo(o, 0); return 1; }
U(MonitorFromWindow, void *, void *w, uint32_t f) { return (void *)0x77; }
U(MonitorFromPoint, void *, uint64_t p, uint32_t f) { return (void *)0x77; }
U(MonitorFromRect, void *, void *r, uint32_t f) { return (void *)0x77; }
U(EnumDisplayDevicesW, int, const void *d, uint32_t i, uint8_t *o, uint32_t f) { if (i) return 0; memset(o + 4, 0, 836); const char *s = "\\\\.\\DISPLAY1"; for (int k = 0; s[k]; k++) ((uint16_t *)(o + 4))[k] = s[k]; s = "Mac display"; for (int k = 0; s[k]; k++) ((uint16_t *)(o + 68))[k] = s[k]; uint32_t st = 5; memcpy(o + 324, &st, 4); return 1; }
static int devmode(uint32_t i, uint8_t *o) { static const int m[][2] = {{0, 0}, {640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 1024}, {1600, 900}, {1920, 1080}}; int w = CX1, h = CY1; if (i < 0xfffffffe && i) { if (i > 7) return 0; w = m[i][0]; h = m[i][1]; } memset(o, 0, 220); uint16_t z = 220; memcpy(o + 68, &z, 2); uint32_t fl = 0x5c0000; memcpy(o + 72, &fl, 4); uint32_t v[5] = {32, (uint32_t)w, (uint32_t)h, 0, 60}; memcpy(o + 168, v, 20); return 1; }
U(EnumDisplaySettingsW, int, const void *d, uint32_t i, uint8_t *o) { return devmode(i, o); }
U(EnumDisplaySettingsExW, int, const void *d, uint32_t i, uint8_t *o, uint32_t f) { return devmode(i, o); }
U(ChangeDisplaySettingsExW, int, const void *d, void *m, void *w, uint32_t f, void *l) { return 0; }
#if DAISY_W32   /* 32-bit programs with a window: the A forms (64-bit programs get them from gap.c). A mode change always
                  "succeeds": the game runs in a window or fills the screen as it is */
U(ChangeDisplaySettingsA, int, void *m, uint32_t f) { return 0; }
U(ChangeDisplaySettingsExA, int, const char *d, void *m, void *w, uint32_t f, void *l) { return 0; }
U(EnumDisplaySettingsA, int, const char *d, uint32_t i, uint8_t *m) {
    uint8_t w[220] = {0}; *(uint16_t *)(w + 68) = 220; if (!devmode(i, w)) return 0;
    for (int k = 0; k < 32; k++) m[k] = (uint8_t)((uint16_t *)w)[k]; memcpy(m + 32, w + 64, 38);
    for (int k = 0; k < 32; k++) m[70 + k] = (uint8_t)((uint16_t *)(w + 102))[k]; memcpy(m + 102, w + 166, 54); *(uint16_t *)(m + 36) = 156; return 1; }
#endif
/* window properties: an atom (a value below 0x10000, as VCL programs use) is named "#<atom>"; the table grows as
   needed (a program with many windows set more than the 64 it used to hold) */
typedef struct { void *w; char n[48]; void *v; } wprop; static wprop *g_prop; static int g_nprop, g_cprop; static pthread_mutex_t g_pm = PTHREAD_MUTEX_INITIALIZER;
static void propname(const uint16_t *n, char *b) { if ((uintptr_t)n < 0x10000) snprintf(b, 48, "#%u", (unsigned)(uintptr_t)n); else nrw(n, b, 48); }
static int propfind(void *w, const char *b) { for (int i = 0; i < g_nprop; i++) if (g_prop[i].w == w && !strcmp(g_prop[i].n, b)) return i; return -1; }
U(SetPropW, int, void *w, const uint16_t *n, void *v) { char b[48]; propname(n, b); pthread_mutex_lock(&g_pm); int i = propfind(w, b);
    if (i < 0) { for (i = 0; i < g_nprop && g_prop[i].w; i++) {} if (i == g_nprop) { if (g_nprop == g_cprop) { int c = g_cprop ? 2 * g_cprop : 256; wprop *q = realloc(g_prop, c * sizeof *q); if (!q) { pthread_mutex_unlock(&g_pm); return 0; } g_prop = q; g_cprop = c; } g_nprop++; } g_prop[i].w = w; strcpy(g_prop[i].n, b); }
    g_prop[i].v = v; pthread_mutex_unlock(&g_pm); return 1; }
U(GetPropW, void *, void *w, const uint16_t *n) { char b[48]; propname(n, b); pthread_mutex_lock(&g_pm); int i = propfind(w, b); void *v = i < 0 ? 0 : g_prop[i].v; pthread_mutex_unlock(&g_pm); return v; }
U(RemovePropW, void *, void *w, const uint16_t *n) { char b[48]; propname(n, b); pthread_mutex_lock(&g_pm); int i = propfind(w, b); void *v = 0; if (i >= 0) { g_prop[i].w = 0; v = g_prop[i].v; } pthread_mutex_unlock(&g_pm); return v; }
U(MapVirtualKeyW, uint32_t, uint32_t c, uint32_t t) { for (int i = 0; i < 128; i++) { if (t == 0 && km[i][0] == c) return km[i][1] & 0xff; if ((t == 1 || t == 3) && (km[i][1] & 0xff) == c && !(km[i][1] >> 8)) return km[i][0]; } return t == 2 ? c : 0; }
U(GetKeyboardLayout, void *, uint32_t t) { return (void *)0x4090409; }
U(ToUnicode, int, uint32_t k, uint32_t s, void *st, uint16_t *o, int n, uint32_t f) { if (n < 1) return 0; if (k >= 'A' && k <= 'Z') o[0] = k + 32; else if (k >= '0' && k <= '9') o[0] = k; else { o[0] = 0; return 0; } return 1; }
static void lfont(uint8_t *l) { memset(l, 0, 92); int32_t v[5] = {-12, 0, 0, 0, 400}; memcpy(l, v, 20); l[27] = 0x22; static const char a[] = "Arial"; for (int i = 0; i < 5; i++) l[28 + 2 * i] = a[i]; }
U(SystemParametersInfoW, int, uint32_t a, uint32_t b, uint8_t *p, uint32_t f) { if (!p) return 0; int32_t w = w64_screen().width, h = w64_screen().height; switch (a) { case 0x30: { int32_t r[4] = {0, 25, w, h}; memcpy(p, r, 16); return 1; } case 0x1f: lfont(p); return 1; case 0x29: { int32_t v[6] = {504, 1, 17, 17, 36, 22}; uint32_t n; memcpy(&n, p, 4); if (n < 500) return 0; memset(p + 4, 0, n - 4); memcpy(p + 4, v + 1, 20); int32_t sm[2] = {22, 22}; memcpy(p + 116, sm, 8); memcpy(p + 216, sm, 8); lfont(p + 24); lfont(p + 124); lfont(p + 224); lfont(p + 316); lfont(p + 408); return 1; } case 0x68: { uint32_t v = 3; memcpy(p, &v, 4); return 1; } case 0x46: case 0x42: return 0; } return 0; }
static uint32_t regmsg(const char *n) { static char *t[512]; static int k; pthread_mutex_lock(&g_m); int i = 0; for (; i < k; i++) if (!strcmp(t[i], n)) break; if (i == k && k < 512) t[k++] = strdup(n); pthread_mutex_unlock(&g_m); return 0xc100 + i; }
U(RegisterWindowMessageA, uint32_t, const char *n) { return regmsg(n); }
U(RegisterWindowMessageW, uint32_t, const uint16_t *n) { char b[256]; return regmsg(nrw(n, b, 256)); }
U(GetCaretBlinkTime, uint32_t, void) { return 530; }
U(GetKeyboardLayoutList, int, int n, void **o) { if (n > 0) o[0] = (void *)0x04090409; return 1; }
#define NON(n) U(n, uint64_t, void) { return 0; }
#define YES1(n) U(n, uint64_t, void) { return 1; }
 NON(SetClipboardViewer) NON(ChangeClipboardChain)                NON(IsHungAppWindow) NON(IsTouchWindow) NON(RegisterTouchWindow) NON(UnregisterTouchWindow) NON(GetTouchInputInfo) NON(CloseTouchInputHandle) NON(RegisterPowerSettingNotification) NON(UnregisterPowerSettingNotification)  NON(GetCursorInfo)   NON(FindWindowA)   NON(ToAscii) 
     YES1(ChangeWindowMessageFilterEx) YES1(CreateCursor)
void *w64_native_fn(const char *, const char *);
U(SystemParametersInfoA, int, uint32_t a, uint32_t b, void *p, uint32_t f) { WINAPI64 int (*g)(uint32_t, uint32_t, void *, uint32_t) = (void *)w64_native_fn("USER32.dll", "SystemParametersInfoW"); return g && a != 0x29 && a != 0x73 && a != 0x1f ? g(a, b, p, f) : 0; }
U(RegisterDeviceNotificationW, void *, void *w, void *f, uint32_t n) { return (void *)1; }
U(UnregisterDeviceNotification, int, void *h) { return 1; }
U(GetWindowThreadProcessId, uint32_t, w64win *w, uint32_t *p) { if (p) *p = getpid(); return w ? w->tid : 0; }
U(AttachThreadInput, int, uint32_t a, uint32_t b, int c) { return 1; }
U(GetMessageTime, int, void) { return (int)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000); }
U(GetMessageExtraInfo, int64_t, void) { return 0; }
U(GetDoubleClickTime, uint32_t, void) { return 500; }
U(GetClipboardSequenceNumber, uint32_t, void) { return (uint32_t)[NSPasteboard generalPasteboard].changeCount; }
U(SetTimer, uint64_t, w64win *w, uint64_t i, uint32_t ms, void *f) { pthread_mutex_lock(&g_m); int k = -1; for (int j = 0; j < 256; j++) { if (g_tm[j].ms && w && g_tm[j].w == w && g_tm[j].id == i) { k = j; break; } if (!g_tm[j].ms && k < 0) k = j; } if (k < 0) { pthread_mutex_unlock(&g_m); return 0; } if (!w) i = ++g_tid; if (ms < 10) ms = 10; g_tm[k].w = w; g_tm[k].id = i; g_tm[k].tid = w ? w->tid : self(); g_tm[k].f = f; g_tm[k].due = nowms() + ms; g_tm[k].ms = ms; pthread_mutex_unlock(&g_m); return i ? i : 1; }
U(KillTimer, int, w64win *w, uint64_t i) { pthread_mutex_lock(&g_m); int n = 0; for (int j = 0; j < 256; j++) if (g_tm[j].ms && g_tm[j].w == w && g_tm[j].id == i) { g_tm[j].ms = 0; n = 1; } pthread_mutex_unlock(&g_m); return n; }
U(GetClipCursor, int, int32_t *r) { r[0] = r[1] = 0; r[2] = CX1; r[3] = CY1; return 1; }
U(PtInRect, int, const int32_t *r, uint64_t p) { int x = (int)p, y = (int)(p >> 32); return x >= r[0] && x < r[2] && y >= r[1] && y < r[3]; }
U(IntersectRect, int, int32_t *o, const int32_t *a, const int32_t *b) { o[0] = a[0] > b[0] ? a[0] : b[0]; o[1] = a[1] > b[1] ? a[1] : b[1]; o[2] = a[2] < b[2] ? a[2] : b[2]; o[3] = a[3] < b[3] ? a[3] : b[3]; return o[0] < o[2] && o[1] < o[3]; }
U(SetWindowsHookExW, void *, int i, void *f, void *m, uint32_t t) { return (void *)1; }
U(UnhookWindowsHookEx, int, void *h) { return 1; }
U(CallNextHookEx, int64_t, void *h, int c, uint64_t w, int64_t l) { return 0; }
U(GetRawInputDeviceList, uint32_t, void *l, uint32_t *n, uint32_t s) { *n = 0; return 0; }
U(DestroyCursor, int, void *i) { return 1; }
U(SetLayeredWindowAttributes, int, w64win *w, uint32_t c, uint8_t a, uint32_t f) { if (f & 2) on_main(^{ w->win.alphaValue = a / 255.0; }); return 1; }
U(SetWindowRgn, int, void *w, void *r, int d) { return 1; }
U(FlashWindowEx, int, void *i) { return 0; }
static uint32_t msgwait(uint32_t n, void **h, int all, uint32_t ms) { void *w64_native_fn(const char *, const char *); WINAPI64 uint32_t (*wf)(uint32_t, void **, int, uint32_t) = w64_native_fn("KERNEL32.dll", "WaitForMultipleObjects"); uint64_t t = ms == ~0u ? ~0ull : nowms() + ms; for (;;) { if (mine()) return n; if (n) { uint32_t r = wf(n, h, all, 5); if (r != 258) return r; } else { pthread_mutex_lock(&g_m); qwait(5); pthread_mutex_unlock(&g_m); } plug_wait_hook(); if (nowms() >= t) return mine() ? n : 258; } }
U(MsgWaitForMultipleObjects, uint32_t, uint32_t n, void **h, int a, uint32_t ms, uint32_t m) { return msgwait(n, h, a, ms); }
U(MsgWaitForMultipleObjectsEx, uint32_t, uint32_t n, void **h, uint32_t ms, uint32_t m, uint32_t f) { return msgwait(n, h, f & 1, ms); }
U(GetQueueStatus, uint32_t, uint32_t f) { return mine() ? f << 16 | f : 0; }
U(PostThreadMessageW, int, uint32_t t, uint32_t m, uint64_t a, int64_t b) { postt(t, 0, m, a, b); return 1; }
U(PostThreadMessageA, int, uint32_t t, uint32_t m, uint64_t a, int64_t b) { postt(t, 0, m, a, b); return 1; }
U(IsWindowUnicode, int, void *w) { return 1; }
U(SetCursorA, int, void *c) { return 0; }

U(GetWindowPlacement, int, w64win *w, uint8_t *o) { memset(o + 4, 0, 40); o[8] = 1; int32_t q[4]; w_user32_GetWindowRect(w, q); memcpy(o + 28, q, 16); return 1; }
U(SetWindowPlacement, int, w64win *w, const uint8_t *p) { int32_t sc, q[4]; memcpy(&sc, p + 8, 4); memcpy(q, p + 28, 16); if (q[2] > q[0] && q[3] > q[1]) w_user32_SetWindowPos(w, 0, q[0], q[1], q[2] - q[0], q[3] - q[1], 4); w_user32_ShowWindow(w, sc); return 1; }
U(SetRect, int, int32_t *r, int a, int b, int c, int d) { r[0] = a; r[1] = b; r[2] = c; r[3] = d; return 1; }
U(SetRectEmpty, int, int32_t *r) { memset(r, 0, 16); return 1; }
U(IsRectEmpty, int, const int32_t *r) { return r[2] <= r[0] || r[3] <= r[1]; }
U(SetProcessDPIAware, int, void) { return 1; }
U(GetDpiForWindow, uint32_t, void *w) { return 96; }
U(GetDpiForSystem, uint32_t, void) { return 96; }
U(MapVirtualKeyA, uint32_t, uint32_t c, uint32_t t) { return w_user32_MapVirtualKeyW(c, t); }
U(MessageBeep, int, uint32_t t) { return 1; }
