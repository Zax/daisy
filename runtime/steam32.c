/* The Steam bridge for 32-bit games: steamclient.dll answered by Steam for Mac (w64/steamcore.h explains).
   Interface methods are thiscall: the object is in ecx, which the native bridge leaves in the TEB (TEB_ECX).
   The build leaves this file out unless the game has steam_api.dll. */
#include "pe2.h"
#include <dlfcn.h>
#include "w32heap.h"
#include "../w64/steamcore.h"

pe2_fn pe2_native_fn(const char *dll, const char *name);
uint32_t com_vtable(const char *iface, const char *const *methods, uint32_t n);
void *com_new(uint32_t vtbl, uint32_t size);
int daisy_steam_bridge = 1;   /* the registry (win_misc.c) gives Steam's values when this is linked in */

const char *st_exe_dir(void) {
    static char b[1100];
    if (b[0]) return b;
    pe2_fn gm = pe2_native_fn("kernel32.dll", "GetModuleFileNameA"); if (!gm) return 0;
    char *w = lo_alloc(600, 1); uint32_t a[3] = {0, A32(w), 600}; gm(a);
    char *s = strrchr(w, '\\'); if (s) *s = 0;
    char *h = win2host(w); lo_free(w);
    if (h) { snprintf(b, sizeof b, "%s", h); free(h); }
    return b;
}
static uint32_t *st_self32(void) { return P(*teb32(TEB_ECX)); }
/* Every bridge call checks that its object (ecx) is one DAISY handed out. A call on anything else goes to an object
   whose every method returns 0, and the log says so once, instead of following a pointer that is not Steam's. */
static uint32_t g_stobj[1024]; static int g_nstobj;
static uint64_t st_nop(void) { return 0; }
static void *g_st_nopvt[256]; static void *g_st_nopobj[1] = {g_st_nopvt};
static void *st_u32(void) {
    uint32_t self = *teb32(TEB_ECX);
    for (int i = 0; i < g_nstobj; i++) if (g_stobj[i] == self) { void *u; memcpy(&u, st_self32() + CO_RES, sizeof u); return u; }
    static uint32_t said[16]; static int nsaid; int seen = 0; for (int i = 0; i < nsaid; i++) if (said[i] == self) seen = 1;
    if (!seen && nsaid < 16) { said[nsaid++] = self; fprintf(stderr, "steam: a Steam method was called on %#x, which is not a Steam object (it returns 0)\n", self); }
    if (!g_st_nopvt[0]) for (int i = 0; i < 256; i++) g_st_nopvt[i] = (void *)st_nop;
    return g_st_nopobj;
}
/* a method Steam for Mac leaves empty in its table (its HTML surface has some) returns 0, said once */
static int st_vt_ok(void **vt) {   /* a real method table lies inside a loaded library */
    static void **good[64]; static int ng; for (int i = 0; i < ng; i++) if (good[i] == vt) return 1;
    Dl_info di; if (!vt || !dladdr(vt, &di)) return 0; if (ng < 64) good[ng++] = vt; return 1;
}
static void *st_slot32(int slot) {
    void *u = st_u32(); void **vt = *(void ***)u;
    if (u != (void *)g_st_nopobj && !st_vt_ok(vt)) {
        static int said; if (said++ < 8) fprintf(stderr, "steam: object %#x holds %p, whose method table %p is in no library (the call returns 0)\n", *teb32(TEB_ECX), u, (void *)vt);
        return (void *)st_nop;
    }
    void *f = vt[slot]; if (f) return f;
    static uint8_t said[256]; if (slot < 256 && !said[slot]) { said[slot] = 1; fprintf(stderr, "steam: Steam for Mac has no method in slot %d of this interface (it returns 0)\n", slot); }
    return (void *)st_nop;
}
#define ST_VT32(slot) (st_slot32(slot))

/* strings from Steam live above 4 GB: the game gets a copy it can address, kept while the text is unchanged */
static uint32_t st_lowstr(const char *s) {
    if (!s) return 0;
    static struct { const char *src; char *low; } t[2048]; static int n;
    pthread_mutex_lock(&st_mu);
    for (int i = 0; i < n; i++) if (t[i].src == s && !strcmp(t[i].low, s)) { uint32_t r = A32(t[i].low); pthread_mutex_unlock(&st_mu); return r; }
    char *l = lo_strdup(s);
    int i = 0; for (; i < n; i++) if (t[i].src == s) break;
    if (i == n && n < 2048) n++;
    if (i < 2048) { t[i].src = s; t[i].low = l; }
    pthread_mutex_unlock(&st_mu);
    return A32(l);
}
static uint32_t st_low32(void *p) {
    if (!p) return 0;
#ifdef __aarch64__
    if ((uintptr_t)p - (uintptr_t)pe2_mem < 0x100000000ull) return A32(p);
#else
    if ((uintptr_t)p < 0x100000000ull) return A32(p);
#endif
    fprintf(stderr, "steam: a pointer the 32-bit game cannot address was returned as 0\n"); return 0;
}
static uint32_t st_wrap32(const char *ver, void *u);
#define STEAM_BRIDGE_32
#include "../w64/steam_gen.h"

static uint32_t st_wrap32(const char *ver, void *u) {
    if (!u || !ver) return 0;
    static struct { void *u; uint32_t o; } c[1024]; static int nc; static uint32_t vts[512];
    pthread_mutex_lock(&st_mu);
    for (int i = 0; i < nc; i++) if (c[i].u == u) { uint32_t r = c[i].o; pthread_mutex_unlock(&st_mu); return r; }
    pthread_mutex_unlock(&st_mu);
    int ti = -1;
    for (size_t i = 0; i < sizeof st_tables32 / sizeof *st_tables32; i++) if (!strcmp(st_tables32[i].ver, ver)) { ti = (int)i; break; }
    if (ti < 0) { fprintf(stderr, "steam: interface %s is not bridged\n", ver); return 0; }
    pthread_mutex_lock(&st_mu);
    if (ti < 512 && !vts[ti]) vts[ti] = com_vtable(st_tables32[ti].dll, st_tables32[ti].names, (uint32_t)st_tables32[ti].n);
    uint32_t *o = com_new(vts[ti < 512 ? ti : 0], 16); memcpy(o + CO_RES, &u, sizeof u);
    if (nc < 1024) { c[nc].u = u; c[nc].o = A32(o); nc++; }
    if (g_nstobj < 1024) g_stobj[g_nstobj++] = A32(o);
    pthread_mutex_unlock(&st_mu);
    return A32(o);
}

CDECL(steamclient, CreateInterface) {
    st_load(); const char *ver = a[0] ? P(a[0]) : 0; int *err = a[1] ? P(a[1]) : 0;
    if (!st_mac.create || !ver) { if (err) *err = 1; return 0; }
    void *u = st_mac.create(ver, err); uint32_t r = st_wrap32(ver, u);
    if (st_tracing() || !r) fprintf(stderr, "steam: CreateInterface(%s) = %#x\n", ver, r);
    if (u && !r && err) *err = 1;
    return r;
}
static __thread uint32_t st_cbbuf, st_cbcap;
CDECL(steamclient, Steam_BGetCallback) {
    st_load(); st_maccb u; int32_t call = 0;
    if (!st_mac.bget || !st_mac.bget((int32_t)a[0], &u, &call)) return 0;
    const st_cb *c = st_conv(st_cb32, u.id, u.size, -1);
    uint32_t sz = c ? (uint32_t)c->wsz : (uint32_t)u.size;
    if (st_cbcap < sz) { if (st_cbbuf) lo_free(P(st_cbbuf)); st_cbbuf = A32(lo_alloc(sz ? sz : 4, 1)); st_cbcap = sz; }
    void *d = P(st_cbbuf); memset(d, 0, sz);
    if (c) c->cv(d, u.param); else if (u.param && sz) memcpy(d, u.param, sz);
    uint32_t *w = P(a[1]); w[0] = (uint32_t)u.user; w[1] = (uint32_t)u.id; w[2] = st_cbbuf; w[3] = sz;
    if (a[2]) *(int32_t *)P(a[2]) = call;
    if (st_tracing()) fprintf(stderr, "steam: callback %d (%d bytes%s)\n", u.id, u.size, c ? ", converted" : "");
    return 1;
}
CDECL(steamclient, Steam_FreeLastCallback) { if (st_mac.free_last) st_mac.free_last((int32_t)a[0]); return 1; }
CDECL(steamclient, Steam_GetAPICallResult) {
    st_load(); if (!st_mac.apires) return 0;
    uint64_t call; memcpy(&call, &a[1], 8); void *cb = a[3] ? P(a[3]) : 0; int32_t cub = (int32_t)a[4], expect = (int32_t)a[5];
    int8_t *failed = a[6] ? P(a[6]) : 0;
    const st_cb *c = st_conv(st_cb32, expect, -1, cub);
    if (!c) return (uint32_t)st_mac.apires((int32_t)a[0], call, cb, cub, expect, failed);
    void *ub = calloc(1, (size_t)c->usz); int8_t r = st_mac.apires((int32_t)a[0], call, ub, c->usz, expect, failed);
    if (r && cb) c->cv(cb, ub);
    free(ub); return (uint32_t)r;
}
CDECL(steamclient, Steam_ReleaseThreadLocalMemory) { if (st_mac.release_tls) st_mac.release_tls((int32_t)a[0]); return 0; }
CDECL(steamclient, Steam_IsKnownInterface) { st_load(); return st_mac.known && a[0] ? (uint32_t)st_mac.known(P(a[0])) : 0; }
CDECL(steamclient, Steam_NotifyMissingInterface) { const char *v = a[1] ? P(a[1]) : "?"; fprintf(stderr, "steam: the game asked for missing interface %s\n", v); if (st_mac.missing) st_mac.missing((int32_t)a[0], v); return 0; }
CDECL(steamclient, Breakpad_SteamMiniDumpInit) { return 0; }
CDECL(steamclient, Breakpad_SteamSetAppID) { return 0; }
CDECL(steamclient, Breakpad_SteamSetSteamID) { return 0; }
CDECL(steamclient, Breakpad_SteamWriteMiniDumpSetComment) { return 0; }
CDECL(steamclient, Breakpad_SteamWriteMiniDumpUsingExceptionInfoWithBuildId) { return 0; }

/* the registry (win_misc.c) asks these */
int pe2_steam_regkey(const char *k) { return st_regkey(k); }
int pe2_steam_regval(int key, const char *name, uint32_t *type, uint8_t *buf, uint32_t *len) { return st_regval(key, name, type, buf, len); }
