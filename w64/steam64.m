/* The Steam bridge for 64-bit games: steamclient64.dll answered by Steam for Mac (steamcore.h explains).
   The build leaves this file out unless the game has steam_api64.dll. */
#include "w64.h"
#include "steamcore.h"
#include <wchar.h>

const char *w64_exedir(void); int w64_hpath(const char *w, char *o, int n);
const char *st_exe_dir(void) { static char b[1100]; if (!b[0] && !w64_hpath(w64_exedir(), b, sizeof b)) b[0] = 0; return b; }

static void *st_wrap(const char *ver, void *u);
#define STEAM_BRIDGE_64
#include "steam_gen.h"

static st_obj *st_cache[1024]; static int st_ncache;
static void *st_wrap(const char *ver, void *u) {
    if (!u || !ver) return 0;
    pthread_mutex_lock(&st_mu);
    for (int i = 0; i < st_ncache; i++) if (st_cache[i]->u == u) { st_obj *o = st_cache[i]; pthread_mutex_unlock(&st_mu); return o; }
    pthread_mutex_unlock(&st_mu);
    const st_table *t = 0;
    for (size_t i = 0; i < sizeof st_tables / sizeof *st_tables; i++) if (!strcmp(st_tables[i].ver, ver)) { t = &st_tables[i]; break; }
    if (!t) { fprintf(stderr, "steam: interface %s is not bridged\n", ver); return 0; }
    st_obj *o = calloc(1, sizeof *o); o->vt = (void *)t->vt; o->u = u;
    pthread_mutex_lock(&st_mu); if (st_ncache < 1024) st_cache[st_ncache++] = o; pthread_mutex_unlock(&st_mu);
    return o;
}

W64(steamclient64, CreateInterface, void *, const char *ver, int *err) {
    st_load(); if (!st_mac.create) { if (err) *err = 1; return 0; }
    void *u = st_mac.create(ver, err); void *r = st_wrap(ver, u);
    if (st_tracing() || !r) fprintf(stderr, "steam: CreateInterface(%s) = %p\n", ver, r);
    if (u && !r && err) *err = 1;
    return r;
}
typedef struct { int32_t user, id; uint8_t *param; int32_t size; } w64_cbmsg;
static __thread uint8_t *st_cbbuf; static __thread int st_cbcap;
W64(steamclient64, Steam_BGetCallback, int8_t, int32_t pipe, w64_cbmsg *w, int32_t *call) {
    st_load(); st_maccb u; if (!st_mac.bget || !st_mac.bget(pipe, &u, call)) return 0;
    w->user = u.user; w->id = u.id; w->param = u.param; w->size = u.size;
    const st_cb *c = st_conv(st_cb64, u.id, u.size, -1);
    if (c) {
        if (st_cbcap < c->wsz) { free(st_cbbuf); st_cbbuf = calloc(1, (size_t)c->wsz); st_cbcap = c->wsz; }
        memset(st_cbbuf, 0, (size_t)c->wsz); c->cv(st_cbbuf, u.param); w->param = st_cbbuf; w->size = c->wsz;
    }
    if (st_tracing()) fprintf(stderr, "steam: callback %d (%d bytes%s)\n", u.id, u.size, c ? ", converted" : "");
    return 1;
}
W64(steamclient64, Steam_FreeLastCallback, int8_t, int32_t pipe) { if (st_mac.free_last) st_mac.free_last(pipe); return 1; }
W64(steamclient64, Steam_GetAPICallResult, int8_t, int32_t pipe, uint64_t call, void *cb, int32_t cub, int32_t expect, int8_t *failed) {
    st_load(); if (!st_mac.apires) return 0;
    const st_cb *c = st_conv(st_cb64, expect, -1, cub);
    if (!c) return st_mac.apires(pipe, call, cb, cub, expect, failed);
    void *ub = calloc(1, (size_t)c->usz); int8_t r = st_mac.apires(pipe, call, ub, c->usz, expect, failed);
    if (r) c->cv(cb, ub);
    free(ub); return r;
}
W64(steamclient64, Steam_ReleaseThreadLocalMemory, void, int32_t b) { if (st_mac.release_tls) st_mac.release_tls(b); }
W64(steamclient64, Steam_IsKnownInterface, int8_t, const char *v) { st_load(); return st_mac.known ? st_mac.known(v) : 0; }
W64(steamclient64, Steam_NotifyMissingInterface, void, int32_t pipe, const char *v) { fprintf(stderr, "steam: the game asked for missing interface %s\n", v ? v : "?"); if (st_mac.missing) st_mac.missing(pipe, v); }
W64(steamclient64, Breakpad_SteamMiniDumpInit, void, uint32_t a, const char *b, const char *c) {}
W64(steamclient64, Breakpad_SteamSetAppID, void, uint32_t a) {}
W64(steamclient64, Breakpad_SteamSetSteamID, void, uint64_t a) {}
W64(steamclient64, Breakpad_SteamWriteMiniDumpSetComment, void, const char *a) {}
W64(steamclient64, Breakpad_SteamWriteMiniDumpUsingExceptionInfoWithBuildId, void, uint32_t a, uint32_t b) {}

/* the registry, as the k32.c functions ask it (they have no registry of their own) */
int w64_steam_regkey(const char *k) { return st_regkey(k); }
int w64_steam_regval(int key, const char *name, uint32_t *type, uint8_t *buf, uint32_t *len) { return st_regval(key, name, type, buf, len); }
