/* Windows .ini files (GetPrivateProfileString and friends): read and written on the Mac side through the program's
   path mapping. Sections and keys compare without case, as on Windows. Values are UTF-8 on disk. */
#include "w64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
int w64_hpath(const char *w, char *o, int n); int w64_wide(const uint16_t *, char *, int);
static void err(uint32_t e) { *(uint32_t *)(w64_teb() + 0x68) = e; }

static char *slurp(const char *p) { FILE *f = fopen(p, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc(n + 1); n = (long)fread(b, 1, n, f); fclose(f); b[n] = 0;
    if ((uint8_t)b[0] == 0xff && (uint8_t)b[1] == 0xfe) { char *u = malloc(n * 2 + 1); w64_wide((uint16_t *)(b + 2), u, (int)n * 2 + 1); free(b); return u; }   /* UTF-16 file */
    return b; }
static int file(const uint16_t *w, char *o) { char a[1024]; if (!w || !w64_wide(w, a, 1024)) return 0; if (!strchr(a, '\\') && !strchr(a, '/')) { char t[1100]; snprintf(t, sizeof t, "C:\\Windows\\%s", a); strcpy(a, t); } return w64_hpath(a, o, 1024); }
static void trim(char **s, char **e) { while (*s < *e && (**s == ' ' || **s == '\t')) (*s)++; while (*e > *s && ((*e)[-1] == ' ' || (*e)[-1] == '\t' || (*e)[-1] == '\r')) (*e)--; }

/* walk the file: list sections (sec 0), keys of a section (key 0) or find one value; out is a double-NUL list or a value */
static int lookup(const char *text, const char *sec, const char *key, char *out, int n) {
    int in = 0, k = 0; const char *p = text;
    while (p && *p) {
        const char *e = strchr(p, '\n'), *le = e ? e : p + strlen(p); char *s = (char *)p, *t = (char *)le; trim(&s, &t);
        if (s < t && *s == '[') { char *c = memchr(s, ']', t - s); if (c) { if (!sec) { int m = (int)(c - s - 1); if (k + m + 1 < n) { memcpy(out + k, s + 1, m); k += m; out[k++] = 0; } }
            else in = (int)(c - s - 1) == (int)strlen(sec) && !strncasecmp(s + 1, sec, c - s - 1); } }
        else if (in && s < t && *s != ';') { char *q = memchr(s, '=', t - s); if (q) { char *ks = s, *ke = q, *vs = q + 1, *ve = t; trim(&ks, &ke); trim(&vs, &ve);
            if (!key) { int m = (int)(ke - ks); if (k + m + 1 < n) { memcpy(out + k, ks, m); k += m; out[k++] = 0; } }
            else if ((int)(ke - ks) == (int)strlen(key) && !strncasecmp(ks, key, ke - ks)) { if (ve - vs >= 2 && (*vs == '"' || *vs == '\'') && ve[-1] == *vs) { vs++; ve--; }
                int m = (int)(ve - vs); if (m > n - 1) m = n - 1; memcpy(out, vs, m); out[m] = 0; return m; } } }
        p = e ? e + 1 : 0;
    }
    if (!key || !sec) { out[k] = 0; return k; }
    return -1; }

static int towide(const char *s, int len, uint16_t *o, int n) { int i = 0, j = 0; while (j < len && i < n) { uint8_t c = s[j]; uint32_t u = c; int l = 1;
        if (c >= 0xf0) { u = c & 7; l = 4; } else if (c >= 0xe0) { u = c & 15; l = 3; } else if (c >= 0xc0) { u = c & 31; l = 2; }
        for (int q = 1; q < l && j + q < len; q++) u = u << 6 | (s[j + q] & 63); j += l;
        if (u > 0xffff) { if (i + 1 >= n) break; u -= 0x10000; o[i++] = 0xd800 | u >> 10; o[i++] = 0xdc00 | (u & 1023); } else o[i++] = (uint16_t)u; }
    return i; }

W64(KERNEL32, GetPrivateProfileStringW, uint32_t, const uint16_t *sec, const uint16_t *key, const uint16_t *def, uint16_t *out, uint32_t n, const uint16_t *fn) {
    if (!out || !n) return 0; char p[1024], s[512] = {0}, k[512] = {0}, v[32768]; char *t = file(fn, p) ? slurp(p) : 0;
    if (sec) w64_wide(sec, s, sizeof s); if (key) w64_wide(key, k, sizeof k);
    int m = t ? lookup(t, sec ? s : 0, key ? k : 0, v, sizeof v) : (sec && key ? -1 : 0); free(t);
    if (!sec || !key) {   /* a list: names separated by NUL, ending in two NULs; truncated lists return n - 2 */
        int w = towide(v, m, out, (int)n - 1); if (w > (int)n - 2) { w = (int)n - 2; out[w] = 0; out[w + 1] = 0; return n - 2; } out[w] = 0; if (w + 1 < (int)n) out[w + 1] = 0; return w; }
    if (m < 0) { if (!def) { out[0] = 0; err(2); return 0; } char d[4096]; w64_wide(def, d, sizeof d); char *a = d, *b = d + strlen(d); trim(&a, &b); m = (int)(b - a); memcpy(v, a, m); }
    int w = towide(v, m, out, (int)n - 1); out[w] = 0; return w; }

W64(KERNEL32, GetPrivateProfileSectionNamesW, uint32_t, uint16_t *out, uint32_t n, const uint16_t *fn) { return w_KERNEL32_GetPrivateProfileStringW(0, 0, 0, out, n, fn); }
W64(KERNEL32, GetPrivateProfileIntW, uint32_t, const uint16_t *sec, const uint16_t *key, int def, const uint16_t *fn) {
    uint16_t b[64]; WINAPI64 uint32_t w_KERNEL32_GetPrivateProfileStringW(const uint16_t *, const uint16_t *, const uint16_t *, uint16_t *, uint32_t, const uint16_t *);
    if (!w_KERNEL32_GetPrivateProfileStringW(sec, key, 0, b, 64, fn)) return def; char a[64]; w64_wide(b, a, 64); return (uint32_t)strtol(a, 0, 0); }
/* the old per-user settings file: win.ini, kept with the program's other .ini files (WinMerge reads it at start) */
W64(KERNEL32, GetProfileIntW, uint32_t, const uint16_t *sec, const uint16_t *key, int def) { static const uint16_t win[] = u"win.ini"; return w_KERNEL32_GetPrivateProfileIntW(sec, key, def, win); }

/* write or delete one value (val 0) or a whole section (key 0), rewriting the file through a temporary copy */
W64(KERNEL32, WritePrivateProfileStringW, int, const uint16_t *sec, const uint16_t *key, const uint16_t *val, const uint16_t *fn) {
    char p[1024]; if (!sec || !file(fn, p)) { err(87); return 0; } char s[512], k[512] = {0}, v[8192] = {0}; w64_wide(sec, s, sizeof s); if (key) w64_wide(key, k, sizeof k); if (val) w64_wide(val, v, sizeof v);
    char *t = slurp(p); if (!t) t = strdup(""); size_t cap = strlen(t) + strlen(s) + strlen(k) + strlen(v) + 64; char *o = malloc(cap), *w = o; *w = 0;
    int in = 0, done = 0, hadsec = 0; const char *q = t;
    while (*q) { const char *e = strchr(q, '\n'), *le = e ? e + 1 : q + strlen(q); char *a = (char *)q, *b = (char *)(e ? e : le); trim(&a, &b);
        int drop = 0;
        if (a < b && *a == '[') { char *c = memchr(a, ']', b - a);
            if (in && !done && key && val) { w += sprintf(w, "%s=%s\n", k, v); done = 1; }
            in = c && (int)(c - a - 1) == (int)strlen(s) && !strncasecmp(a + 1, s, c - a - 1); if (in) hadsec = 1; if (in && !key) drop = 1; }
        else if (in) { if (!key) drop = 1; else { char *eq = memchr(a, '=', b - a); if (eq) { char *ks = a, *ke = eq; trim(&ks, &ke);
                if ((int)(ke - ks) == (int)strlen(k) && !strncasecmp(ks, k, ke - ks)) { drop = 1; if (val && !done) { w += sprintf(w, "%s=%s\n", k, v); done = 1; } } } } }
        if (!drop) { memcpy(w, q, le - q); w += le - q; if (!e && le > q && w[-1] != '\n') *w++ = '\n'; *w = 0; }
        q = le; }
    if (key && val && !done) { if (!hadsec) w += sprintf(w, "[%s]\n", s); else if (!in) { /* the section was not last: append a new copy at the end */ w += sprintf(w, "[%s]\n", s); } w += sprintf(w, "%s=%s\n", k, v); }
    free(t); char tmp[1100]; snprintf(tmp, sizeof tmp, "%s.w64tmp", p); FILE *f = fopen(tmp, "wb"); if (!f) { free(o); err(5); return 0; }
    fwrite(o, 1, w - o, f); fclose(f); free(o); if (rename(tmp, p)) { unlink(tmp); err(5); return 0; } return 1; }
