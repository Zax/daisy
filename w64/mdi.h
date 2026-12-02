/* MDI for 64-bit programs (MFC's CMDIFrameWnd: WinMerge): the client window ("MDIClient") holds the document windows,
   the frame's default procedure is DefFrameProc and each document's is DefMDIChildProc. Documents are always shown
   maximized and one at a time, as a tabbed MDI program shows them; the active one fills the client area.
   32-bit programs get the same through runtime/w32glue.m, which converts the messages; their structs are read here. */
typedef struct { w64win *client, *active; void *winmenu; uint32_t first; } mdist;
static mdist g_mdi[16]; static pthread_mutex_t g_mdim = PTHREAD_MUTEX_INITIALIZER;
static mdist *mdi_of(w64win *c, int make) {
    pthread_mutex_lock(&g_mdim); mdist *r = 0, *fr = 0;
    for (int i = 0; i < 16; i++) { if (g_mdi[i].client == c) { r = &g_mdi[i]; break; } if (!g_mdi[i].client && !fr) fr = &g_mdi[i]; }
    if (!r && make && fr) { memset(fr, 0, sizeof *fr); fr->client = c; r = fr; }
    pthread_mutex_unlock(&g_mdim); return r;
}
static int mdi_kid(w64win *c, w64win *k) { if (!k) return 0; for (w64win *q = c->kid; q; q = q->next) if (q == k && (q->ex & 0x40)) return 1; return 0; }
/* the active document; 0 once it is gone */
static w64win *mdi_active(mdist *s) { if (s && !mdi_kid(s->client, s->active)) s->active = 0; return s ? s->active : 0; }
static void mdi_fill(w64win *c, w64win *k) { int cw, ch; csize(c, &cw, &ch); setpos(k, 0, 0, 0, cw, ch, 0x14); }
static void mdi_activate(mdist *s, w64win *k) {
    w64win *o = mdi_active(s); if (!mdi_kid(s->client, k) || o == k) { if (k && W(k)) setfocus(k); return; }
    s->active = k;
    if (o) { wsend(o, 0x86, 0, 0); wsend(o, 0x222, (uint64_t)o, (int64_t)k); showwin(o, 0); }
    mdi_fill(s->client, k); showwin(k, 5); wsend(k, 0x86, 1, 0); wsend(k, 0x222, (uint64_t)o, (int64_t)k); wsend(k, 0x22, 0, 0);
    if (W(k)) setfocus(k);
}
static w64win *mdi_next(mdist *s, w64win *from, int back) {   /* the document after (or before) one, wrapping */
    w64win *first = 0, *prev = 0, *after = 0; int seen = 0;
    for (w64win *q = s->client->kid; q; q = q->next) { if (!(q->ex & 0x40) || q->dying) continue; if (!first) first = q; if (seen && !after) after = q; if (q == from) { seen = 1; if (back && prev) return prev; } prev = q; }
    if (back) return prev != from ? prev : 0;
    return after ? after : first != from ? first : 0;
}
CTL(p_mdiclient) {
    /* wParam is a window only for these; WM_PARENTNOTIFY's (WM_CREATE | id << 16 = 0xff000001) was read as one and faulted */
    mdist *s = mdi_of(w, m == 1); w64win *k = m == 0x221 || m == 0x222 || m == 0x224 ? W((void *)wp) : 0;
    switch (m) {
    case 1: if (s && lp) { const uint64_t *cs = (const uint64_t *)lp; const uint8_t *cc = (const uint8_t *)cs[0]; if (cc) {   /* CLIENTCREATESTRUCT { window menu, first child id } */
#ifdef DAISY_W32
        s->winmenu = (void *)(uintptr_t)w32_px(*(const uint32_t *)cc); s->first = *(const uint32_t *)(cc + 4);   /* the program's 32-bit layout */
#else
        s->winmenu = *(void **)cc; s->first = *(const uint32_t *)(cc + 8);
#endif
        } } return 0;
    case 2: { pthread_mutex_lock(&g_mdim); if (s) s->client = 0; pthread_mutex_unlock(&g_mdim); return 0; }
    case 5: if (s) for (w64win *q = w->kid; q; q = q->next) if (q->ex & 0x40) mdi_fill(w, q); return 0;
    case 0x220: { if (!s || !lp) return 0; const uint8_t *mc = (const uint8_t *)lp;   /* MDICREATESTRUCT: class, title, owner, x, y, cx, cy, style, lParam */
        int n = 0; for (w64win *q = w->kid; q; q = q->next) if (q->ex & 0x40) n++; int cw, ch; csize(w, &cw, &ch);
#ifdef DAISY_W32   /* the program's 32-bit MDICREATESTRUCT, passed on as it is: MFC reads its lParam back from lpCreateParams */
#define MC_P(o) ((void *)(uintptr_t)w32_px(*(const uint32_t *)(mc + (o))))
        uint32_t st0 = *(const uint32_t *)(mc + 28); void *mcls = MC_P(0), *mtit = MC_P(4), *mown = MC_P(8);
#undef MC_P
#else
        uint32_t st0 = *(const uint32_t *)(mc + 40); void *mcls = *(void *const *)mc, *mtit = *(void *const *)(mc + 8), *mown = *(void *const *)(mc + 16);
#endif
        uint32_t st = (st0 | 0x40000000 | 0x04000000 | 0x01000000) & ~(0x10000000u | 0x00c00000u | 0x00040000u);   /* a child, clipped by its siblings, maximized; no caption or sizing frame */
        w64win *c = mkwin(mcls, 0, mtit, 0x40, st, 0, 0, cw, ch, w, (void *)(uint64_t)(s->first + n), mown, (void *)mc);   /* lpCreateParams = the MDICREATESTRUCT, as MFC expects */
        if (c) mdi_activate(s, c); return (int64_t)c; }
    case 0x221: if (s && mdi_kid(w, k)) { w64win *nx = mdi_next(s, k, 0); if (s->active == k) s->active = 0; destroywin(k); if (nx && nx != k) mdi_activate(s, nx); } return 0;
    case 0x222: if (s) mdi_activate(s, k); return 0;
    case 0x224: if (s) { w64win *from = k ? k : mdi_active(s), *nx = from ? mdi_next(s, from, (int)lp != 0) : 0; if (nx) mdi_activate(s, nx); } return 0;
    case 0x229: if (lp) *(int32_t *)lp = mdi_active(s) != 0; return (int64_t)mdi_active(s);   /* the active document; *lParam = it is maximized */
    case 0x223: case 0x225: case 0x226: case 0x227: case 0x228: if (s && mdi_active(s)) mdi_fill(w, s->active); return 1;
    case 0x230: { w64win *f = w->parent; void *old = f ? f->menu : 0; if (f && wp) setmenu(f, M((void *)wp)); if (s && lp) s->winmenu = (void *)lp; return (int64_t)old; }   /* WM_MDISETMENU: the frame's menu, the old one back */
    case 0x234: return w->parent ? (int64_t)w->parent->menu : 0;
    case 7: if (s && mdi_active(s)) setfocus(s->active); return 0;
    case 0x14: { gobj *ob = w->br; w->br = w_user32_GetSysColorBrush(12); paintbg(w, (gdc *)wp); w->br = ob; return 1; }   /* COLOR_APPWORKSPACE: left unpainted it showed black */
    }
    return m >= 0x400 ? 0 : defp(w, m, wp, lp);
}
/* the frame's default: the client fills its client area; focus goes to the active document; a "window" menu command
   (ids from the client's first child id) activates that document */
static int64_t mdi_frame(w64win *f, w64win *c, uint32_t m, uint64_t wp, int64_t lp) {
    mdist *s = c ? mdi_of(c, 0) : 0;
    switch (m) {
    case 5: if (c && wp != 1) { int cw, ch; csize(f, &cw, &ch); setpos(c, 0, c->rx, c->ry, cw - c->rx, ch - c->ry, 0x14); } break;   /* MFC places the client beside its bars itself; this covers a frame without them */
    case 7: if (s && mdi_active(s)) { setfocus(s->active); return 0; } if (c) { setfocus(c); return 0; } break;
    case 0x111: if (s && (uint16_t)wp >= s->first && (uint16_t)wp < s->first + 1000 && !(wp >> 16)) { int i = (uint16_t)wp - s->first; for (w64win *q = c->kid; q; q = q->next) if ((q->ex & 0x40) && q->id == (uint64_t)(s->first + i)) { mdi_activate(s, q); return 0; } } break;
    }
    return defp(f, m, wp, lp);
}
U(DefFrameProcW, int64_t, void *h, void *c, uint32_t m, uint64_t wp, int64_t lp) { return mdi_frame(W(h), W(c), m, wp, lp); }
U(DefFrameProcA, int64_t, void *h, void *c, uint32_t m, uint64_t wp, int64_t lp) { return mdi_frame(W(h), W(c), m, wp, lp); }
/* a document's default: closing it asks the client to destroy it; being clicked or focused makes it the active one */
static int64_t mdi_child(w64win *w, uint32_t m, uint64_t wp, int64_t lp) {
    mdist *s = w && w->parent ? mdi_of(w->parent, 0) : 0;
    switch (m) {
    case 0x10: if (s) { wsend(w->parent, 0x221, (uint64_t)w, 0); return 0; } break;
    case 0x22: return 0;
    case 0x21: if (s && mdi_active(s) != w) mdi_activate(s, w); break;
    case 0x112: if (s && (wp & 0xfff0) == 0xf060) { wsend(w, 0x10, 0, 0); return 0; } if (s && ((wp & 0xfff0) == 0xf030 || (wp & 0xfff0) == 0xf120 || (wp & 0xfff0) == 0xf020)) return 0; break;
    }
    return defp(w, m, wp, lp);
}
U(DefMDIChildProcW, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return mdi_child(W(h), m, wp, lp); }
U(DefMDIChildProcA, int64_t, void *h, uint32_t m, uint64_t wp, int64_t lp) { return mdi_child(W(h), m, wp, lp); }
U(TranslateMDISysAccel, int, void *c, void *msg) { return 0; }   /* Ctrl+F4 / Ctrl+F6 reach the program's own accelerators */
U(CreateMDIWindowW, void *, const uint16_t *cls, const uint16_t *t, uint32_t st, int x, int y, int cx, int cy, void *client, void *inst, int64_t lp) {
    uint8_t mc[56] = {0}; memcpy(mc, &cls, 8); memcpy(mc + 8, &t, 8); memcpy(mc + 16, &inst, 8); int32_t v[4] = {x, y, cx, cy}; memcpy(mc + 24, v, 16); memcpy(mc + 40, &st, 4); memcpy(mc + 48, &lp, 8);
    return (void *)wsend(W(client), 0x220, 0, (int64_t)mc); }
