/* The Steam bridge: a Windows game's Steam calls answered by Steam for Mac, the way Proton answers them on Linux.

   The game's own steam_api.dll stays and is converted with the game. It finds "steamclient.dll" (steamclient64.dll)
   through the registry values Steam sets on Windows (Software\Valve\Steam\ActiveProcess), and that library is this
   bridge: every interface it hands out is a Windows-shaped object whose methods call the same method on the object
   that the Mac's steamclient.dylib hands out. The player's own Steam for Mac does all the work (sign-in, ownership,
   achievements, cloud saves, friends), so a game runs only for an account that owns it, as it does on Windows.

   The per-method thunks and the callback layout converters are generated (tools/gen_steam.py, steam_gen.h).
   Shared by the 64-bit runtime (steam64.m) and the 32-bit one (runtime/steam32.c). */
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>

typedef struct { void *vt; void *u; } st_obj;                       /* a 64-bit game's view of an interface */
typedef struct { const char *ver; void *const *vt; int n; } st_table;
typedef struct { const char *ver; const char *dll; const char *const *names; int n; } st_table32;
typedef struct { int id, wsz, usz; void (*cv)(void *, const void *); } st_cb;
#define ST_VT(o, slot) ((*(void ***)(o)->u)[slot])

#pragma pack(push, 4)
typedef struct { int32_t user, id; uint8_t *param; int32_t size; } st_maccb;   /* CallbackMsg_t on the Mac */
#pragma pack(pop)

static int st_tracing(void) { static int t = -1; if (t < 0) t = getenv("DAISY_STEAM_TRACE") != 0; return t; }
#define ST_TRACE(v, m) do { if (st_tracing()) fprintf(stderr, "steam: %s::%s\n", v, m); } while (0)

static pthread_mutex_t st_mu = PTHREAD_MUTEX_INITIALIZER;
static void st_unsup(const char *ver, const char *m) {
    static const char *seen[256]; static int n;
    pthread_mutex_lock(&st_mu);
    for (int i = 0; i < n; i++) if (seen[i] == m) { pthread_mutex_unlock(&st_mu); return; }
    if (n < 256) seen[n++] = m;
    pthread_mutex_unlock(&st_mu);
    fprintf(stderr, "steam: %s::%s is not bridged yet (it returns nothing)\n", ver, m);
}

static struct {
    int tried; void *h;
    void *(*create)(const char *, int *);
    int8_t (*bget)(int32_t, st_maccb *, int32_t *);
    void (*free_last)(int32_t);
    int8_t (*apires)(int32_t, uint64_t, void *, int32_t, int32_t, int8_t *);
    void (*release_tls)(int32_t);
    int8_t (*known)(const char *);
    void (*missing)(int32_t, const char *);
} st_mac;

const char *st_exe_dir(void);     /* the program's folder on the Mac (each runtime gives it) */

/* the game's app id: Steam for Mac needs it in the environment to know which game is asking */
static void st_appid(void) {
    if (getenv("SteamAppId")) return;
    const char *d = st_exe_dir(); char p[1200], id[32] = {0};
    for (int up = 0; d && up < 3 && !id[0]; up++) {   /* the program's folder, or a folder above it (bin\game.exe) */
        snprintf(p, sizeof p, "%s", d);
        for (int k = 0; k < up; k++) { char *s = strrchr(p, '/'); if (s && s != p) *s = 0; }
        strlcat(p, "/steam_appid.txt", sizeof p);
        FILE *f = fopen(p, "r"); if (!f) continue;
        if (fgets(id, sizeof id, f)) id[strcspn(id, "\r\n \t")] = 0; fclose(f);
    }
    if (id[0]) { setenv("SteamAppId", id, 1); setenv("SteamGameId", id, 1); fprintf(stderr, "steam: app id %s\n", id); }
    else fprintf(stderr, "steam: no steam_appid.txt beside the program; Steam may not know which game this is\n");
}

/* Steam for Mac must be running and signed in. If it is not, start it in the background and wait for it. */
static int st_pipe_ok(void) {
    void *c = st_mac.create("SteamClient017", 0); if (!c) return 0;
    int32_t (*mk)(void *) = (int32_t (*)(void *))(*(void ***)c)[0]; int8_t (*rel)(void *, int32_t) = (int8_t (*)(void *, int32_t))(*(void ***)c)[1];
    int32_t p = mk(c); if (p) rel(c, p);
    return p != 0;
}
static void st_load(void) {
    pthread_mutex_lock(&st_mu);
    if (st_mac.tried) { pthread_mutex_unlock(&st_mu); return; }
    st_mac.tried = 1;
    st_appid();
    char path[1200]; const char *e = getenv("DAISY_STEAMCLIENT");
    if (e) snprintf(path, sizeof path, "%s", e);
    else snprintf(path, sizeof path, "%s/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamclient.dylib", getenv("HOME") ? getenv("HOME") : "");
    st_mac.h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!st_mac.h) {
        fprintf(stderr, "steam: Steam for Mac is not installed (%s). Install it from store.steampowered.com and sign in.\n", dlerror());
        pthread_mutex_unlock(&st_mu); return;
    }
    #define SYM(f, n) *(void **)&st_mac.f = dlsym(st_mac.h, n)
    SYM(create, "CreateInterface"); SYM(bget, "Steam_BGetCallback"); SYM(free_last, "Steam_FreeLastCallback");
    SYM(apires, "Steam_GetAPICallResult"); SYM(release_tls, "Steam_ReleaseThreadLocalMemory");
    SYM(known, "Steam_IsKnownInterface"); SYM(missing, "Steam_NotifyMissingInterface");
    #undef SYM
    if (!st_mac.create) { fprintf(stderr, "steam: steamclient.dylib has no CreateInterface\n"); st_mac.h = 0; pthread_mutex_unlock(&st_mu); return; }
    if (!st_pipe_ok()) {
        fprintf(stderr, "steam: Steam for Mac is not running; starting it\n");
        extern char **environ; pid_t pid; char *av[] = {(char *)"/usr/bin/open", (char *)"-g", (char *)"-b", (char *)"com.valvesoftware.steam", 0};
        if (!posix_spawn(&pid, av[0], 0, 0, av, environ)) waitpid(pid, 0, 0);
        int ok = 0;
        for (int i = 0; i < 90 && !(ok = st_pipe_ok()); i++) sleep(1);
        fprintf(stderr, ok ? "steam: Steam for Mac is ready\n" : "steam: Steam for Mac did not answer in 90 s (is it signed in?)\n");
    }
    pthread_mutex_unlock(&st_mu);
}

static const st_cb *st_conv(const st_cb *t, int id, int usz, int wsz) {
    for (; t->id; t++) if (t->id == id && (usz < 0 || t->usz == usz) && (wsz < 0 || t->wsz == wsz)) return t;
    return 0;
}

/* ---- what Steam sets in the registry on Windows: how steam_api.dll finds a running Steam and its steamclient ---- */
static int st_regkey(const char *k) {                   /* 1 = Software\Valve\Steam, 2 = ...\ActiveProcess, 0 = other */
    char b[300]; size_t n = 0;
    for (const char *q = k; *q && n < sizeof b - 1; q++) b[n++] = (char)(*q >= 'A' && *q <= 'Z' ? *q + 32 : (*q == '/' ? '\\' : *q));
    b[n] = 0;
    char *s = strstr(b, "software\\"); if (!s) return 0;
    s += 9; if (!strncmp(s, "wow6432node\\", 12)) s += 12;
    if (!strcmp(s, "valve\\steam")) return 1;
    if (!strcmp(s, "valve\\steam\\activeprocess")) return 2;
    return 0;
}
static int st_regval(int key, const char *name, uint32_t *type, uint8_t *buf, uint32_t *len) {
    char n[64] = {0}; for (int i = 0; name && name[i] && i < 63; i++) n[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
    uint32_t dw = 0; const char *sz = 0;
    if (key == 2 && !strcmp(n, "pid")) dw = (uint32_t)getpid();
    else if (key == 2 && !strcmp(n, "activeuser")) dw = 1;
    else if (key == 2 && !strcmp(n, "steamclientdll")) sz = "C:\\Program Files (x86)\\Steam\\steamclient.dll";
    else if (key == 2 && !strcmp(n, "steamclientdll64")) sz = "C:\\Program Files (x86)\\Steam\\steamclient64.dll";
    else if (key == 2 && !strcmp(n, "universe")) sz = "Public";
    else if (key == 1 && (!strcmp(n, "steampath") || !strcmp(n, "installpath"))) sz = "C:\\Program Files (x86)\\Steam";
    else if (key == 1 && !strcmp(n, "steamexe")) sz = "C:\\Program Files (x86)\\Steam\\steam.exe";
    else return 2;
    uint32_t need = sz ? (uint32_t)strlen(sz) + 1 : 4;
    if (type) *type = sz ? 1 : 4;                          /* REG_SZ, REG_DWORD */
    if (!len) return 0;
    int r = 0;
    if (buf && *len < need) r = 234; else if (buf) { if (sz) memcpy(buf, sz, need); else memcpy(buf, &dw, 4); }
    *len = need; return r;
}

/* ---- the struct layouts the callback converters use ---- */
#define U64_ARRAY(t, c, n) t n[c]
#define U32_ARRAY(t, c, n) t n[c]
#define W64_ARRAY(t, c, n) t n[c]
#define W32_ARRAY(t, c, n) t n[c]
#define U64_PTR(decl, name, type) decl
#define U32_PTR(decl, name, type) uint32_t name
#define W64_PTR(decl, name, type) decl
#define W32_PTR(decl, name, type) struct ptr32 name
#define W_CDECL
#define W_STDCALL
#define U_CDECL
#define U_STDCALL
struct ptr32 { uint32_t value; };
typedef struct { uint8_t _[8]; } CSteamID;
typedef struct { uint8_t _[8]; } CGameID;
typedef struct { uint8_t _[20]; } SteamIPAddress_t;
typedef struct { uint8_t _[120]; } ScePadTriggerEffectParam;
typedef char *SteamNetworkingErrMsg;
typedef struct SteamDatagramRelayAuthTicket SteamDatagramRelayAuthTicket;
typedef struct SteamDatagramHostedAddress SteamDatagramHostedAddress;
typedef struct SteamDatagramGameCoordinatorServerLogin SteamDatagramGameCoordinatorServerLogin;
#include "steam_structs.h"
