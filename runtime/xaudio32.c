/* XAudio2 (2.0-2.7 through CoCreateInstance, 2.8 and 2.9 through XAudio2Create) and X3DAudio for 32-bit programs, on
 * Core Audio: a software mixer like the 64-bit one (w64/game.m). Source voices play PCM (8, 16, 24, 32-bit or float)
 * at any rate and frequency ratio, with volume, channel volumes and output matrices, into submix voices (by stage)
 * and the mastering voice, which Core Audio plays as 48 kHz stereo float. The program's voice and engine callbacks
 * run on the mixer thread, which has a Windows thread block of its own, as they do on Windows.
 * Effects and filters are accepted and not applied (the sound plays dry); ADPCM and xWMA voices play silence and say so.
 */
#include "pe2.h"
#include <AudioToolbox/AudioToolbox.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mach/mach.h>

#define MAXV 512
#define QN 480                                   /* frames per mixer pass: 10 ms at 48 kHz */
#define RATE 48000
#define E_INVALIDARG 0x80070057u
#define XAUDIO2_E_INVALID_CALL 0x88960001u

typedef struct { uint32_t fl, len; const uint8_t *d; uint32_t pb, pl, lb, ll, lc, ctx; int started; } xbuf;
typedef struct voice voice;
typedef struct xa {
    uint32_t obj; int v27, ver; pthread_mutex_t m; voice *v[MAXV]; int nv; voice *master; AudioQueueRef q; int run; uint32_t ecb[4];
} xa;
struct voice {
    uint32_t obj; int kind, dead; xa *x; uint32_t ch, rate, stage, flags, tag, bits, al, cb; float ratio, vol, chv[16];
    int play, nd; voice *dst[8]; float *mat[8]; xbuf q[64]; int qn; double pos; uint64_t played; float mix[QN * 8]; int warned;
};

static const char *X27_M[] = {"QueryInterface", "AddRef", "Release", "GetDeviceCount", "GetDeviceDetails", "Initialize",
    "RegisterForCallbacks", "UnregisterForCallbacks", "CreateSourceVoice", "CreateSubmixVoice", "CreateMasteringVoice",
    "StartEngine", "StopEngine", "CommitChanges", "GetPerformanceData", "SetDebugConfiguration"};
static const char *X28_M[] = {"QueryInterface", "AddRef", "Release", "RegisterForCallbacks", "UnregisterForCallbacks",
    "CreateSourceVoice", "CreateSubmixVoice", "CreateMasteringVoice", "StartEngine", "StopEngine", "CommitChanges",
    "GetPerformanceData", "SetDebugConfiguration"};
#define VOICE_M "GetVoiceDetails", "SetOutputVoices", "SetEffectChain", "EnableEffect", "DisableEffect", "GetEffectState", \
    "SetEffectParameters", "GetEffectParameters", "SetFilterParameters", "GetFilterParameters", "SetOutputFilterParameters", \
    "GetOutputFilterParameters", "SetVolume", "GetVolume", "SetChannelVolumes", "GetChannelVolumes", "SetOutputMatrix", \
    "GetOutputMatrix", "DestroyVoice"
#define VOICE23_M "GetVoiceDetails", "SetOutputVoices", "SetEffectChain", "EnableEffect", "DisableEffect", "GetEffectState", \
    "SetEffectParameters", "GetEffectParameters", "SetFilterParameters", "GetFilterParameters", "SetVolume", "GetVolume", \
    "SetChannelVolumes", "GetChannelVolumes", "SetOutputMatrix", "GetOutputMatrix", "DestroyVoice"
static const char *SUB23_M[] = {VOICE23_M};
static const char *SRC23_M[] = {VOICE23_M, "Start", "Stop", "SubmitSourceBuffer", "FlushSourceBuffers", "Discontinuity", "ExitLoop",
    "GetState", "SetFrequencyRatio", "GetFrequencyRatio"};
static const char *SUB_M[] = {VOICE_M};
static const char *MST27_M[] = {VOICE_M};
static const char *MST28_M[] = {VOICE_M, "GetChannelMask"};
static const char *SRC27_M[] = {VOICE_M, "Start", "Stop", "SubmitSourceBuffer", "FlushSourceBuffers", "Discontinuity", "ExitLoop",
    "GetState", "SetFrequencyRatio", "GetFrequencyRatio"};
static const char *SRC28_M[] = {VOICE_M, "Start", "Stop", "SubmitSourceBuffer", "FlushSourceBuffers", "Discontinuity", "ExitLoop",
    "GetState", "SetFrequencyRatio", "GetFrequencyRatio", "SetSourceSampleRate"};
static uint32_t vt_sub23, vt_s23, vt_x27, vt_x28, vt_sub27, vt_sub28, vt_m27, vt_m28, vt_s27, vt_s28;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static void mkvt(void) {
    vt_x27 = com_vtable("IXAudio2_27", X27_M, 16); vt_x28 = com_vtable("IXAudio2_28", X28_M, 13);
    vt_sub27 = com_vtable("IXAudio2Voice27", SUB_M, 19); vt_sub28 = com_vtable("IXAudio2Voice28", SUB_M, 19);
    vt_m27 = com_vtable("IXAudio2Voice27", MST27_M, 19); vt_m28 = com_vtable("IXAudio2Master28", MST28_M, 20);
    vt_s27 = com_vtable("IXAudio2Source27", SRC27_M, 28);
    vt_sub23 = com_vtable("IXAudio2Voice27", SUB23_M, 17); vt_s23 = com_vtable("IXAudio2Source27", SRC23_M, 26); vt_s28 = com_vtable("IXAudio2Source28", SRC28_M, 29);
}

/* the host object behind a program's object (CO_RES holds it) */
static void *host(uint32_t o) { return o ? *(void **)((uint32_t *)P(o) + CO_RES) : 0; }
static uint32_t wrap(uint32_t vt, void *h) { uint32_t *o = com_new(vt, 32); *(void **)(o + CO_RES) = h; return A32(o); }
static float f32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }

/* the program's callbacks: run with the engine unlocked, on a thread the program can run on */
static __thread int t_ready;
static void guest_thread(void) {
    if (t_ready) return; t_ready = 1;
    if (!pe2_teb) { pe2_teb = pe2_new_teb(1u << 20); *teb32(TEB_TID) = (uint32_t)pthread_mach_thread_np(pthread_self()); pe2_thread_attach(1); }
}
static void gcall(xa *x, uint32_t obj, int slot, uint32_t a1, uint32_t a2, int n) {
    if (!obj) return;
    uint32_t fn = ((uint32_t *)P(*(uint32_t *)P(obj)))[slot]; if (!fn) return;
    uint32_t args[3] = {obj, a1, a2};
    pthread_mutex_unlock(&x->m); pe2_callback(fn, args, (uint32_t)n); pthread_mutex_lock(&x->m);
}

static void fetch(voice *v, const xbuf *b, uint32_t i, float *o) {
    const uint8_t *p = b->d + (size_t)i * v->al;
    for (uint32_t c = 0; c < v->ch && c < 8; c++) switch (v->tag == 3 ? 33 : v->bits) {
        case 33: memcpy(&o[c], p + 4 * c, 4); break;
        case 16: { int16_t s; memcpy(&s, p + 2 * c, 2); o[c] = s / 32768.f; break; }
        case 8: o[c] = (p[c] - 128) / 128.f; break;
        case 24: { int32_t s = p[3 * c] << 8 | p[3 * c + 1] << 16 | p[3 * c + 2] << 24; o[c] = (s >> 8) / 8388608.f; break; }
        case 32: { int32_t s; memcpy(&s, p + 4 * c, 4); o[c] = s / 2147483648.f; break; }
        default: o[c] = 0;
    }
}
static void defmat(voice *v, int d) {
    voice *t = v->dst[d]; free(v->mat[d]); uint32_t s = v->ch, o = t->ch; float *m = v->mat[d] = calloc(s * o, 4);
    if (s == 1) { for (uint32_t i = 0; i < o && i < 2; i++) m[i * s] = 1; }
    else for (uint32_t i = 0; i < s && i < o; i++) m[i * s + i] = 1;
}
static void setdst(voice *v, uint32_t sends) {
    for (int i = 0; i < v->nd; i++) { free(v->mat[i]); v->mat[i] = 0; } v->nd = 0;
    if (!sends) { if (v->x->master && v->kind < 2) { v->dst[0] = v->x->master; v->nd = 1; defmat(v, 0); } return; }
    uint32_t *s = P(sends), n = s[0], *d = P(s[1]); int st = v->x->ver <= 3 ? 1 : 2;
    for (uint32_t i = 0; i < n && i < 8; i++) { voice *t = host(d[st * i + st - 1]); if (!t) continue; v->dst[v->nd] = t; defmat(v, v->nd); v->nd++; }
}
static void vsend(voice *v, float *in) {
    uint32_t ch = v->ch;
    for (uint32_t c = 0; c < ch && c < 16; c++) { float g = v->vol * v->chv[c]; if (g != 1) for (int i = 0; i < QN; i++) in[i * ch + c] *= g; }
    for (int d = 0; d < v->nd; d++) {
        voice *t = v->dst[d]; if (!t || t->dead) continue; float *m = v->mat[d]; uint32_t tc = t->ch;
        for (uint32_t o = 0; o < tc && o < 8; o++) for (uint32_t c = 0; c < ch; c++) {
            float g = m[o * ch + c]; if (g == 0) continue;
            for (int i = 0; i < QN; i++) t->mix[i * tc + o] += in[i * ch + c] * g;
        }
    }
}
static void srcmix(xa *x, voice *v) {
    if (!v->play) return;
    gcall(x, v->cb, 0, QN * v->al, 0, 2);                                  /* OnVoiceProcessingPassStart */
    float out[QN * 8]; memset(out, 0, sizeof out); double step = (double)v->rate * v->ratio / RATE; int i = 0, any = 0;
    if (v->tag != 1 && v->tag != 3 && !v->warned) { v->warned = 1; fprintf(stderr, "xaudio2: a voice in format %u plays silence (not supported yet)\n", v->tag); }
    while (i < QN && !v->dead && v->play && v->qn) {
        xbuf *b = &v->q[0];
        if (!b->started) { b->started = 1; v->pos = b->pb; gcall(x, v->cb, 3, b->ctx, 0, 2); if (v->dead || !v->qn) break; b = &v->q[0]; }
        uint32_t tot = v->al ? b->len / v->al : 0, end = b->pl ? b->pb + b->pl : tot; if (end > tot) end = tot;
        int loop = b->lc > 0; uint32_t le = b->ll ? b->lb + b->ll : end; if (le > tot) le = tot; uint32_t lim = loop ? le : end;
        while (i < QN && v->pos < lim) {
            float a[8] = {0}, z[8] = {0}; uint32_t k = (uint32_t)v->pos; float f = (float)(v->pos - k);
            if (v->tag == 1 || v->tag == 3) { fetch(v, b, k, a); if (f > 0 && k + 1 < lim) fetch(v, b, k + 1, z); else memcpy(z, a, sizeof a); }
            for (uint32_t c = 0; c < v->ch && c < 8; c++) out[i * v->ch + c] = a[c] + (z[c] - a[c]) * f;
            i++; any = 1; v->pos += step; v->played++;
        }
        if (v->pos >= lim) {
            if (loop && le > b->lb) { if (b->lc != 255) b->lc--; v->pos = b->lb + fmod(v->pos - lim, le - b->lb); gcall(x, v->cb, 5, b->ctx, 0, 2); }
            else {
                uint32_t c = b->ctx; int eos = b->fl & 0x40; memmove(v->q, v->q + 1, sizeof(xbuf) * --v->qn);
                gcall(x, v->cb, 4, c, 0, 2);                                /* OnBufferEnd */
                if (eos) gcall(x, v->cb, 2, 0, 0, 1);                       /* OnStreamEnd */
            }
        }
    }
    if (any && !v->dead) vsend(v, out);
    if (!v->dead) gcall(x, v->cb, 1, 0, 0, 1);                             /* OnVoiceProcessingPassEnd */
}
static int bystage(const void *a, const void *b) { return (int)(*(voice **)a)->stage - (int)(*(voice **)b)->stage; }
static void xcb(void *u, AudioQueueRef q, AudioQueueBufferRef b) {
    xa *x = u; guest_thread(); float *d = b->mAudioData; memset(d, 0, b->mAudioDataByteSize = QN * 8);
    pthread_mutex_lock(&x->m);
    if (x->run && x->master) {
        for (int k = 0; k < 4; k++) gcall(x, x->ecb[k], 0, 0, 0, 1);       /* OnProcessingPassStart */
        voice *src[MAXV], *sm[MAXV]; int n = 0, ns = 0;
        for (int k = 0; k < x->nv; k++) { voice *v = x->v[k]; memset(v->mix, 0, sizeof v->mix); if (v->kind == 0) src[n++] = v; else if (v->kind == 1) sm[ns++] = v; }
        for (int k = 0; k < n; k++) if (!src[k]->dead) srcmix(x, src[k]);
        qsort(sm, ns, sizeof *sm, bystage);
        for (int k = 0; k < ns; k++) if (!sm[k]->dead) vsend(sm[k], sm[k]->mix);
        voice *m = x->master;
        if (m) for (int k = 0; k < QN; k++) {
            float *s = m->mix + k * m->ch, L = s[0], R = m->ch > 1 ? s[1] : s[0];
            if (m->ch >= 6) { L += .7f * (s[2] + s[4]); R += .7f * (s[2] + s[5]); }
            d[2 * k] = L * m->vol; d[2 * k + 1] = R * m->vol;
        }
        for (int k = 0; k < 4; k++) gcall(x, x->ecb[k], 1, 0, 0, 1);       /* OnProcessingPassEnd */
    }
    pthread_mutex_unlock(&x->m);
    AudioQueueEnqueueBuffer(q, b, 0, NULL);
}

static voice *newv(xa *x, int kind, uint32_t ch, uint32_t rate) {
    if (x->nv >= MAXV) return 0;
    voice *v = calloc(1, sizeof *v); v->x = x; v->kind = kind; v->ch = ch ? (ch > 8 ? 8 : ch) : 2; v->rate = rate ? rate : RATE;
    v->ratio = 1; v->vol = 1; for (int i = 0; i < 16; i++) v->chv[i] = 1; x->v[x->nv++] = v; return v;
}
static xa *engine(uint32_t *a) { return host(a[0]); }
#define VX(a) ((voice *)host((a)[0]))

/* ---- the engine: the 2.7 and 2.8 tables differ only by the device methods in front and the master's category */
static uint64_t x_src(uint32_t *a) {
    xa *x = engine(a); uint8_t *w = P(a[2]); uint16_t f[8]; memcpy(f, w, 16); uint32_t rate; memcpy(&rate, w + 4, 4);
    uint32_t tag = f[0]; if (tag == 0xfffe) { uint32_t g; memcpy(&g, w + 24, 4); tag = g & 0xffff; }
    pthread_mutex_lock(&x->m); voice *v = newv(x, 0, f[1], rate);
    if (!v) { pthread_mutex_unlock(&x->m); return E_INVALIDARG; }
    v->tag = tag; v->al = f[6]; v->bits = f[7]; v->flags = a[3]; v->cb = a[5]; setdst(v, a[6]);
    v->obj = wrap(x->ver <= 3 ? vt_s23 : x->v27 ? vt_s27 : vt_s28, v); pthread_mutex_unlock(&x->m);
    *(uint32_t *)P(a[1]) = v->obj; return 0;
}
static uint64_t x_sub(uint32_t *a) {
    xa *x = engine(a); pthread_mutex_lock(&x->m); voice *v = newv(x, 1, a[2], a[3]);
    if (!v) { pthread_mutex_unlock(&x->m); return E_INVALIDARG; }
    v->flags = a[4]; v->stage = a[5]; setdst(v, a[6]); v->obj = wrap(x->ver <= 3 ? vt_sub23 : x->v27 ? vt_sub27 : vt_sub28, v); pthread_mutex_unlock(&x->m);
    *(uint32_t *)P(a[1]) = v->obj; return 0;
}
static uint64_t x_mst(uint32_t *a) {
    xa *x = engine(a); if (x->master) return XAUDIO2_E_INVALID_CALL;
    pthread_mutex_lock(&x->m); voice *v = newv(x, 2, a[2] ? a[2] : 2, a[3] ? a[3] : RATE); x->master = v;
    v->obj = wrap(x->ver <= 3 ? vt_sub23 : x->v27 ? vt_m27 : vt_m28, v); pthread_mutex_unlock(&x->m);
    if (!x->q) {
        AudioStreamBasicDescription d = {RATE, kAudioFormatLinearPCM, kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, 8, 1, 8, 2, 32, 0};
        if (AudioQueueNewOutput(&d, xcb, x, NULL, NULL, 0, &x->q)) { fprintf(stderr, "xaudio2: no sound output\n"); x->q = 0; }
        else {
            for (int i = 0; i < 3; i++) { AudioQueueBufferRef b; AudioQueueAllocateBuffer(x->q, QN * 8, &b); memset(b->mAudioData, 0, b->mAudioDataByteSize = QN * 8); AudioQueueEnqueueBuffer(x->q, b, 0, NULL); }
            AudioQueueStart(x->q, NULL); fprintf(stderr, "xaudio2: sound out %u Hz, %u channels mixed to stereo\n", RATE, v->ch);
        }
    }
    *(uint32_t *)P(a[1]) = v->obj; return 0;
}
static uint64_t x_reg(uint32_t *a) { xa *x = engine(a); pthread_mutex_lock(&x->m); for (int i = 0; i < 4; i++) if (!x->ecb[i]) { x->ecb[i] = a[1]; break; } pthread_mutex_unlock(&x->m); return 0; }
static uint64_t x_unreg(uint32_t *a) { xa *x = engine(a); pthread_mutex_lock(&x->m); for (int i = 0; i < 4; i++) if (x->ecb[i] == a[1]) x->ecb[i] = 0; pthread_mutex_unlock(&x->m); return 0; }
static uint64_t x_release(uint32_t *a) {
    uint32_t *o = P(a[0]); if (--o[CO_REF]) return o[CO_REF];
    xa *x = host(a[0]); x->run = 0; if (x->q) AudioQueueStop(x->q, true); return 0;
}
static uint64_t x_qi(uint32_t *a) { *(uint32_t *)P(a[2]) = a[0]; ((uint32_t *)P(a[0]))[CO_REF]++; return 0; }
static uint64_t x_addref(uint32_t *a) { return ++((uint32_t *)P(a[0]))[CO_REF]; }

NATIVE(IXAudio2_27, QueryInterface, 3) { return x_qi(a); }
NATIVE(IXAudio2_27, AddRef, 1) { return x_addref(a); }
NATIVE(IXAudio2_27, Release, 1) { return x_release(a); }
NATIVE(IXAudio2_27, GetDeviceCount, 2) { *(uint32_t *)P(a[1]) = 1; return 0; }
NATIVE(IXAudio2_27, GetDeviceDetails, 3) {
    if (a[1]) return E_INVALIDARG;
    uint8_t *o = P(a[2]); memset(o, 0, 1068); static const char s[] = "Mac speakers";
    for (int k = 0; s[k]; k++) { ((uint16_t *)o)[k] = s[k]; ((uint16_t *)(o + 512))[k] = s[k]; }
    uint32_t role = 0xf; memcpy(o + 1024, &role, 4);
    uint16_t h[8] = {0xfffe, 2, 0, 0, 0, 0, 8, 32}; memcpy(o + 1028, h, 4); uint32_t r = RATE, bs = RATE * 8; memcpy(o + 1032, &r, 4); memcpy(o + 1036, &bs, 4);
    memcpy(o + 1040, h + 6, 4); uint16_t cb = 22, vb = 32; memcpy(o + 1044, &cb, 2); memcpy(o + 1046, &vb, 2); uint32_t mask = 3; memcpy(o + 1048, &mask, 4);
    static const uint8_t flt[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}; memcpy(o + 1052, flt, 16);
    return 0;
}
NATIVE(IXAudio2_27, Initialize, 3) { return 0; }
NATIVE(IXAudio2_27, RegisterForCallbacks, 2) { return x_reg(a); }
NATIVE(IXAudio2_27, UnregisterForCallbacks, 2) { x_unreg(a); return 0; }
NATIVE(IXAudio2_27, CreateSourceVoice, 8) { return x_src(a); }
NATIVE(IXAudio2_27, CreateSubmixVoice, 8) { return x_sub(a); }
NATIVE(IXAudio2_27, CreateMasteringVoice, 7) { return x_mst(a); }
NATIVE(IXAudio2_27, StartEngine, 1) { engine(a)->run = 1; return 0; }
NATIVE(IXAudio2_27, StopEngine, 1) { engine(a)->run = 0; return 0; }
NATIVE(IXAudio2_27, CommitChanges, 2) { return 0; }
NATIVE(IXAudio2_27, GetPerformanceData, 2) { memset(P(a[1]), 0, 64); return 0; }
NATIVE(IXAudio2_27, SetDebugConfiguration, 3) { return 0; }

NATIVE(IXAudio2_28, QueryInterface, 3) { return x_qi(a); }
NATIVE(IXAudio2_28, AddRef, 1) { return x_addref(a); }
NATIVE(IXAudio2_28, Release, 1) { return x_release(a); }
NATIVE(IXAudio2_28, RegisterForCallbacks, 2) { return x_reg(a); }
NATIVE(IXAudio2_28, UnregisterForCallbacks, 2) { x_unreg(a); return 0; }
NATIVE(IXAudio2_28, CreateSourceVoice, 8) { return x_src(a); }
NATIVE(IXAudio2_28, CreateSubmixVoice, 8) { return x_sub(a); }
NATIVE(IXAudio2_28, CreateMasteringVoice, 8) { return x_mst(a); }
NATIVE(IXAudio2_28, StartEngine, 1) { engine(a)->run = 1; return 0; }
NATIVE(IXAudio2_28, StopEngine, 1) { engine(a)->run = 0; return 0; }
NATIVE(IXAudio2_28, CommitChanges, 2) { return 0; }
NATIVE(IXAudio2_28, GetPerformanceData, 2) { memset(P(a[1]), 0, 64); return 0; }
NATIVE(IXAudio2_28, SetDebugConfiguration, 3) { return 0; }

/* ---- voices: one implementation per method, registered under each table that has it */
static uint64_t v_details(uint32_t *a, int v27) { voice *v = VX(a); uint32_t *o = P(a[1]); if (v27) { o[0] = v->flags; o[1] = v->ch; o[2] = v->rate; } else { o[0] = v->flags; o[1] = v->flags; o[2] = v->ch; o[3] = v->rate; } return 0; }
static uint64_t v_out(uint32_t *a) { voice *v = VX(a); pthread_mutex_lock(&v->x->m); setdst(v, a[1]); pthread_mutex_unlock(&v->x->m); return 0; }
static uint64_t v_svol(uint32_t *a) { VX(a)->vol = f32(a[1]); return 0; }
static uint64_t v_gvol(uint32_t *a) { memcpy(P(a[1]), &VX(a)->vol, 4); return 0; }
static uint64_t v_scv(uint32_t *a) { voice *v = VX(a); const float *f = P(a[2]); for (uint32_t i = 0; i < a[1] && i < 16; i++) v->chv[i] = f[i]; return 0; }
static uint64_t v_gcv(uint32_t *a) { voice *v = VX(a); float *f = P(a[2]); for (uint32_t i = 0; i < a[1] && i < 16; i++) f[i] = v->chv[i]; return 0; }
static uint64_t v_smat(uint32_t *a) {
    voice *v = VX(a), *d = host(a[1]); uint32_t r = XAUDIO2_E_INVALID_CALL; pthread_mutex_lock(&v->x->m);
    for (int i = 0; i < v->nd; i++) if (!d || v->dst[i] == d) { if (a[2] == v->ch && a[3] == v->dst[i]->ch) { memcpy(v->mat[i], P(a[4]), a[2] * a[3] * 4); r = 0; } break; }
    pthread_mutex_unlock(&v->x->m); return r;
}
static uint64_t v_gmat(uint32_t *a) {
    voice *v = VX(a), *d = host(a[1]); pthread_mutex_lock(&v->x->m);
    for (int i = 0; i < v->nd; i++) if (!d || v->dst[i] == d) { if (a[2] == v->ch && a[3] == v->dst[i]->ch) memcpy(P(a[4]), v->mat[i], a[2] * a[3] * 4); break; }
    pthread_mutex_unlock(&v->x->m); return 0;
}
static uint64_t v_destroy(uint32_t *a) {
    voice *v = VX(a); xa *x = v->x; pthread_mutex_lock(&x->m); v->dead = 1;
    for (int i = 0; i < x->nv; i++) if (x->v[i] == v) { x->v[i] = x->v[--x->nv]; break; }
    for (int i = 0; i < x->nv; i++) { voice *w = x->v[i]; for (int k = 0; k < w->nd; k++) if (w->dst[k] == v) { free(w->mat[k]); w->nd--; w->dst[k] = w->dst[w->nd]; w->mat[k] = w->mat[w->nd]; k--; } }
    if (x->master == v) x->master = 0;
    for (int i = 0; i < v->nd; i++) free(v->mat[i]); v->nd = 0; v->qn = 0;
    pthread_mutex_unlock(&x->m);   /* the record stays allocated: a mixer pass may still hold it */
    return 0;
}
static uint64_t v_gfil(uint32_t *a) { uint32_t *p = P(a[1]); float one = 1; p[0] = 0; memcpy(p + 1, &one, 4); memcpy(p + 2, &one, 4); return 0; }
static uint64_t v_gofil(uint32_t *a) { uint32_t *p = P(a[2]); float one = 1; p[0] = 0; memcpy(p + 1, &one, 4); memcpy(p + 2, &one, 4); return 0; }
static uint64_t s_start(uint32_t *a) { VX(a)->play = 1; return 0; }
static uint64_t s_stop(uint32_t *a) { VX(a)->play = 0; return 0; }
static uint64_t s_submit(uint32_t *a) {
    voice *v = VX(a); const uint32_t *p = P(a[1]); if (!p[1] || !p[2]) return E_INVALIDARG;
    pthread_mutex_lock(&v->x->m);
    if (v->qn >= 64) { pthread_mutex_unlock(&v->x->m); return XAUDIO2_E_INVALID_CALL; }
    xbuf *b = &v->q[v->qn++]; memset(b, 0, sizeof *b);
    b->fl = p[0]; b->len = p[1]; b->d = P(p[2]); b->pb = p[3]; b->pl = p[4]; b->lb = p[5]; b->ll = p[6]; b->lc = p[7]; b->ctx = p[8];
    pthread_mutex_unlock(&v->x->m); return 0;
}
static uint64_t s_flush(uint32_t *a) {
    voice *v = VX(a); xa *x = v->x; pthread_mutex_lock(&x->m);
    int keep = v->play && v->qn && v->q[0].started; uint32_t c[64]; int n = 0;
    for (int i = keep; i < v->qn; i++) c[n++] = v->q[i].ctx;
    v->qn = keep; for (int i = 0; i < n; i++) gcall(x, v->cb, 4, c[i], 0, 2);
    pthread_mutex_unlock(&x->m); return 0;
}
static uint64_t s_disc(uint32_t *a) { voice *v = VX(a); if (v->qn) v->q[v->qn - 1].fl |= 0x40; return 0; }
static uint64_t s_exit(uint32_t *a) { voice *v = VX(a); if (v->qn) v->q[0].lc = 0; return 0; }
static uint64_t s_state(uint32_t *a) {
    voice *v = VX(a); uint32_t *o = P(a[1]); pthread_mutex_lock(&v->x->m);
    o[0] = v->qn ? v->q[0].ctx : 0; o[1] = (uint32_t)v->qn; memcpy(o + 2, &v->played, 8); pthread_mutex_unlock(&v->x->m); return 0;
}
static uint64_t s_sfr(uint32_t *a) { float r = f32(a[1]); VX(a)->ratio = r < .0009765625f ? .0009765625f : r; return 0; }
static uint64_t s_gfr(uint32_t *a) { memcpy(P(a[1]), &VX(a)->ratio, 4); return 0; }

#define VOICE_NATIVES(T, V27) \
    NATIVE(T, GetVoiceDetails, 2) { return v_details(a, V27); } \
    NATIVE(T, SetOutputVoices, 2) { return v_out(a); } \
    NATIVE(T, SetEffectChain, 2) { return 0; } \
    NATIVE(T, EnableEffect, 3) { return 0; } \
    NATIVE(T, DisableEffect, 3) { return 0; } \
    NATIVE(T, GetEffectState, 3) { *(uint32_t *)P(a[2]) = 0; return 0; } \
    NATIVE(T, SetEffectParameters, 5) { return 0; } \
    NATIVE(T, GetEffectParameters, 4) { memset(P(a[2]), 0, a[3]); return 0; } \
    NATIVE(T, SetFilterParameters, 3) { return 0; } \
    NATIVE(T, GetFilterParameters, 2) { return v_gfil(a); } \
    NATIVE(T, SetOutputFilterParameters, 4) { return 0; } \
    NATIVE(T, GetOutputFilterParameters, 3) { return v_gofil(a); } \
    NATIVE(T, SetVolume, 3) { return v_svol(a); } \
    NATIVE(T, GetVolume, 2) { return v_gvol(a); } \
    NATIVE(T, SetChannelVolumes, 4) { return v_scv(a); } \
    NATIVE(T, GetChannelVolumes, 3) { return v_gcv(a); } \
    NATIVE(T, SetOutputMatrix, 6) { return v_smat(a); } \
    NATIVE(T, GetOutputMatrix, 5) { return v_gmat(a); } \
    NATIVE(T, DestroyVoice, 1) { return v_destroy(a); }
#define SOURCE_NATIVES(T) \
    NATIVE(T, Start, 3) { return s_start(a); } \
    NATIVE(T, Stop, 3) { return s_stop(a); } \
    NATIVE(T, SubmitSourceBuffer, 3) { return s_submit(a); } \
    NATIVE(T, FlushSourceBuffers, 1) { return s_flush(a); } \
    NATIVE(T, Discontinuity, 1) { return s_disc(a); } \
    NATIVE(T, ExitLoop, 2) { return s_exit(a); } \
    NATIVE(T, SetFrequencyRatio, 3) { return s_sfr(a); } \
    NATIVE(T, GetFrequencyRatio, 2) { return s_gfr(a); }
VOICE_NATIVES(IXAudio2Voice27, 1)
VOICE_NATIVES(IXAudio2Voice28, 0)
VOICE_NATIVES(IXAudio2Master28, 0)
VOICE_NATIVES(IXAudio2Source27, 1)
VOICE_NATIVES(IXAudio2Source28, 0)
SOURCE_NATIVES(IXAudio2Source27)
SOURCE_NATIVES(IXAudio2Source28)
NATIVE(IXAudio2Source27, GetState, 2) { return s_state(a); }
NATIVE(IXAudio2Source28, GetState, 3) { return s_state(a); }
NATIVE(IXAudio2Source28, SetSourceSampleRate, 2) { VX(a)->rate = a[1]; return 0; }
NATIVE(IXAudio2Master28, GetChannelMask, 2) { voice *v = VX(a); *(uint32_t *)P(a[1]) = v->ch == 8 ? 0x63f : v->ch == 6 ? 0x3f : v->ch == 1 ? 4 : 3; return 0; }

static uint32_t mkxa(int v27, int ver) {
    pthread_once(&g_once, mkvt); xa *x = calloc(1, sizeof *x); x->v27 = v27; x->ver = ver; x->run = 1; pthread_mutex_init(&x->m, 0);
    return x->obj = wrap(v27 ? vt_x27 : vt_x28, x);
}
/* CoCreateInstance: the CLSIDs of XAudio2 2.0 to 2.7 (and their debug engines) */
uint32_t pe2_xaudio2_object(const uint32_t *g) {
    static const uint32_t c[] = {0xfac23f48, 0xe21a7345, 0xb802058a, 0x4c5e637a, 0x03219e78, 0x4c9b6dde, 0x3eda9b49, 0x5a508685},
                          dbg[] = {0xfac23f49, 0xf7a76c21, 0x97dfb7e7, 0xef0aa05d, 0x2e3ddc69, 0xa7288fd7, 0x47199894, 0xdb05ea35};
    for (int i = 0; i < 8; i++) if (g[0] == c[i] || g[0] == dbg[i]) return mkxa(1, i);
    return 0;
}
static uint64_t xa_create(uint32_t *a) { *(uint32_t *)P(a[0]) = mkxa(0, 8); return 0; }
NATIVE(XAudio2_8, XAudio2Create, 3) { return xa_create(a); }
NATIVE(XAudio2_9, XAudio2Create, 3) { return xa_create(a); }
NATIVE(XAudio2_9, XAudio2CreateWithVersionInfo, 4) { return xa_create(a); }
NATIVE(xaudio2_9redist, XAudio2CreateWithVersionInfo, 4) { return xa_create(a); }
NATIVE(xaudio2_9redist, XAudio2Create, 3) { return xa_create(a); }

/* ---- X3DAudio: pan and distance for the first channels; Doppler and reverb levels are neutral */
static void x3init(uint32_t mask, float speed, uint8_t *h) { memset(h, 0, 20); memcpy(h, &mask, 4); memcpy(h + 16, &speed, 4); }
static void x3calc(const uint8_t *L, const uint8_t *E, uint32_t fl, uint8_t *o) {
    const float *lf = (const float *)L, *lt = (const float *)(L + 12), *lp = (const float *)(L + 24), *ep = (const float *)(E + 28);
    float r[3] = {lt[1] * lf[2] - lt[2] * lf[1], lt[2] * lf[0] - lt[0] * lf[2], lt[0] * lf[1] - lt[1] * lf[0]};
    float d[3] = {ep[0] - lp[0], ep[1] - lp[1], ep[2] - lp[2]}, D = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float x = D > 1e-6f ? (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / D : 0;
    float cs; memcpy(&cs, E + 92, 4); float att = cs > 0 && D > cs ? cs / D : 1;
    uint32_t mp, sc, dc; memcpy(&mp, o, 4); memcpy(&sc, o + 8, 4); memcpy(&dc, o + 12, 4);
    float *m = P(mp);
    if ((fl & 1) && m) for (uint32_t c = 0; c < sc; c++) {
        float a = (x + 1) * .25f * (float)M_PI, l = cosf(a) * att, rr = sinf(a) * att;
        for (uint32_t k = 0; k < dc; k++) m[c * dc + k] = k == 0 ? l : k == 1 ? rr : 0;
    }
    float one = 1; if (fl & 0x20) memcpy(o + 28, &one, 4);   /* DopplerFactor */
}
CDECL(X3DAudio1_7, X3DAudioInitialize) { x3init(a[0], f32(a[1]), P(a[2])); return 0; }
CDECL(X3DAudio1_7, X3DAudioCalculate) { x3calc(P(a[1]), P(a[2]), a[3], P(a[4])); return 0; }
CDECL(XAudio2_8, X3DAudioInitialize) { x3init(a[0], f32(a[1]), P(a[2])); return 0; }
CDECL(XAudio2_8, X3DAudioCalculate) { x3calc(P(a[1]), P(a[2]), a[3], P(a[4])); return 0; }
CDECL(XAudio2_9, X3DAudioInitialize) { x3init(a[0], f32(a[1]), P(a[2])); return 0; }
CDECL(XAudio2_9, X3DAudioCalculate) { x3calc(P(a[1]), P(a[2]), a[3], P(a[4])); return 0; }
