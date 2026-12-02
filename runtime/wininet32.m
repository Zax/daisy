/* wininet: the HTTP client of WinINet on NSURLSession. A request is sent and its whole answer read when HttpSendRequest
   (or InternetOpenUrl) is called, then InternetReadFile hands it out. Every call completes before it returns, which a
   program in asynchronous mode accepts too (WinINet may complete any call at once). Without these TrackMania Nations
   Forever said "You are not online". FTP and Gopher are not here. */
#include "pe2.h"
#import <Foundation/Foundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

enum { H_SESSION = 1, H_CONNECT, H_REQUEST };
typedef struct {
    int kind, used, async;
    uint32_t cb, ctx, flags;
    char host[256]; uint16_t port; int https;
    char verb[16]; char *path; char *hdrs;
    NSData *body; uint32_t pos; int status; char *status_text; char *raw;   /* raw: "HTTP/1.1 200 OK\r\nName: v\r\n...\r\n" */
} inet;
#define NI 256
#define HBASE 0x00cc0000u
static inet g_in[NI]; static pthread_mutex_t g_inl = PTHREAD_MUTEX_INITIALIZER;
static uint32_t in_new(int kind) {
    pthread_mutex_lock(&g_inl);
    for (uint32_t i = 1; i < NI; i++) if (!g_in[i].used) { memset(&g_in[i], 0, sizeof g_in[i]); g_in[i].used = 1; g_in[i].kind = kind; pthread_mutex_unlock(&g_inl); return HBASE + i; }
    pthread_mutex_unlock(&g_inl); set_last_error(8); return 0;
}
static inet *in_get(uint32_t h) { uint32_t i = h - HBASE; return h > HBASE && i < NI && g_in[i].used ? &g_in[i] : 0; }
static void in_free(inet *r) { free(r->path); free(r->hdrs); free(r->status_text); free(r->raw); [r->body release]; memset(r, 0, sizeof *r); }
static char *dupn(const char *s, int32_t n) { if (!s) return 0; size_t l = n < 0 ? strlen(s) : (size_t)n; char *d = malloc(l + 1); memcpy(d, s, l); d[l] = 0; return d; }
static char *wdup(uint32_t p, int32_t n) {   /* a UTF-16 argument (n chars, or -1 = to its NUL) as UTF-8 */
    if (!p) return 0;
    if (n < 0) return w2u(P(p));
    uint16_t *t = calloc((size_t)n + 1, 2); memcpy(t, P(p), 2 * (size_t)n); char *u = w2u(t); free(t); return u;
}
static void addhdr(inet *r, const char *h) {
    if (!h || !*h) return;
    size_t a = r->hdrs ? strlen(r->hdrs) : 0, b = strlen(h); r->hdrs = realloc(r->hdrs, a + b + 3);
    memcpy(r->hdrs + a, h, b); r->hdrs[a + b] = 0;
    if (b < 2 || strcmp(h + b - 2, "\r\n")) strcat(r->hdrs, "\r\n");
}

/* the program's status callback (h, context, status, info, length), as WinINet calls it: only with a context */
static void notify(uint32_t h, inet *r, uint32_t status, uint32_t res, uint32_t err) {
    if (!r->cb || r->cb == 0xffffffffu || !r->ctx) return;
    uint32_t *info = lo_alloc(8, 1); info[0] = res; info[1] = err;
    uint32_t ar[5] = {h, r->ctx, status, A32(info), status == 70 ? 4u : 8u};   /* HANDLE_CLOSING passes the handle itself */
    pe2_callback(r->cb, ar, 5); lo_free(info);
}
/* send r's request and read the whole answer */
static int in_send(inet *r, const void *data, uint32_t n) { @autoreleasepool {
    char url[4096]; snprintf(url, sizeof url, "%s://%s:%u%s%s", r->https ? "https" : "http", r->host, r->port ? r->port : (r->https ? 443 : 80),
                             r->path && r->path[0] == '/' ? "" : "/", r->path ? r->path : "");
    NSURL *u = [NSURL URLWithString:[NSString stringWithUTF8String:url]];
    if (!u) { set_last_error(12005); return 0; }   /* ERROR_INTERNET_INVALID_URL */
    NSMutableURLRequest *q = [NSMutableURLRequest requestWithURL:u cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:30];
    q.HTTPMethod = [NSString stringWithUTF8String:r->verb[0] ? r->verb : "GET"];
    if (r->hdrs) for (NSString *l in [[NSString stringWithUTF8String:r->hdrs] componentsSeparatedByString:@"\r\n"]) {
        NSRange c = [l rangeOfString:@":"]; if (c.location == NSNotFound) continue;
        NSString *k = [[l substringToIndex:c.location] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        NSString *v = [[l substringFromIndex:c.location + 1] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (k.length) [q setValue:v forHTTPHeaderField:k];
    }
    if (data && n) q.HTTPBody = [NSData dataWithBytes:data length:n];
    __block NSData *body = nil; __block NSHTTPURLResponse *resp = nil; __block NSError *err = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    NSURLSessionDataTask *t = [NSURLSession.sharedSession dataTaskWithRequest:q completionHandler:^(NSData *d, NSURLResponse *rs, NSError *e) {
        body = [d retain]; resp = (NSHTTPURLResponse *)[rs retain]; err = [e retain]; dispatch_semaphore_signal(sem); }];
    [t resume];
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 40 * NSEC_PER_SEC));
    if (!resp || ![resp isKindOfClass:NSHTTPURLResponse.class]) {
        [t cancel];
        long c = err ? err.code : NSURLErrorTimedOut;
        set_last_error(c == NSURLErrorTimedOut ? 12002 : c == NSURLErrorCannotFindHost || c == NSURLErrorDNSLookupFailed ? 12007 : 12029);
        if (getenv("PE2_TRACE")) fprintf(stderr, "pe2: wininet %s failed: %s\n", url, err ? err.localizedDescription.UTF8String : "timed out");
        [body release]; [resp release]; [err release];   /* a late answer after a timeout leaks its three objects */
        return 0;
    }
    [r->body release]; r->body = body ? body : [[NSData alloc] init]; r->pos = 0; r->status = (int)resp.statusCode;
    free(r->status_text); r->status_text = strdup([NSHTTPURLResponse localizedStringForStatusCode:resp.statusCode].UTF8String ?: "");
    NSMutableString *raw = [NSMutableString stringWithFormat:@"HTTP/1.1 %d %s\r\n", r->status, r->status_text];
    for (NSString *k in resp.allHeaderFields) [raw appendFormat:@"%@: %@\r\n", k, resp.allHeaderFields[k]];
    [raw appendString:@"\r\n"];
    free(r->raw); r->raw = strdup(raw.UTF8String);
    [resp release]; [err release]; dispatch_release(sem);   /* answered: the handler has signalled for the last time */
    return 1;
} }
/* parse "http(s)://host[:port]/path" into a request handle */
static uint32_t open_url(const char *url, const char *hdrs, uint32_t flags, uint32_t ctx) {
    const char *p = strstr(url, "://"); if (!p) { set_last_error(12006); return 0; }   /* ERROR_INTERNET_UNRECOGNIZED_SCHEME */
    int https = !strncasecmp(url, "https", 5); if (strncasecmp(url, "http", 4)) { set_last_error(12006); return 0; }
    p += 3; const char *sl = strchr(p, '/'); size_t hl = sl ? (size_t)(sl - p) : strlen(p);
    uint32_t h = in_new(H_REQUEST); inet *r = in_get(h); if (!r) return 0;
    snprintf(r->host, sizeof r->host, "%.*s", (int)hl, p); char *c = strchr(r->host, ':'); if (c) { *c = 0; r->port = (uint16_t)atoi(c + 1); }
    r->https = https; strcpy(r->verb, "GET"); r->path = strdup(sl ? sl : "/"); r->flags = flags; r->ctx = ctx; addhdr(r, hdrs);
    if (!in_send(r, 0, 0)) { in_free(r); return 0; }
    return h;
}

NATIVE(wininet, InternetOpenA, 5) { uint32_t h = in_new(H_SESSION); inet *r = in_get(h); if (r) { r->flags = a[4]; r->async = (a[4] & 0x10000000) != 0; } return h; }   /* INTERNET_FLAG_ASYNC */
NATIVE(wininet, InternetOpenW, 5) { uint32_t h = in_new(H_SESSION); inet *r = in_get(h); if (r) { r->flags = a[4]; r->async = (a[4] & 0x10000000) != 0; } return h; }
static uint32_t connect_(uint32_t s, const char *host, uint32_t port, uint32_t service, uint32_t flags, uint32_t ctx) {
    if (!in_get(s) || !host) { set_last_error(6); return 0; }
    if (service != 3) { set_last_error(12011); return 0; }   /* INTERNET_SERVICE_HTTP only; ERROR_INTERNET_INCORRECT_HANDLE_TYPE */
    uint32_t h = in_new(H_CONNECT); inet *r = in_get(h); if (!r) return 0;
    snprintf(r->host, sizeof r->host, "%s", host); r->port = (uint16_t)port; r->flags = flags; r->ctx = ctx; r->cb = in_get(s)->cb; r->async = in_get(s)->async;
    notify(h, r, 60, h, 0);   /* INTERNET_STATUS_HANDLE_CREATED */
    return h;
}
NATIVE(wininet, InternetConnectA, 8) { return connect_(a[0], a[1] ? P(a[1]) : 0, a[2], a[5], a[6], a[7]); }
NATIVE(wininet, InternetConnectW, 8) { char *h = wdup(a[1], -1); uint32_t r = connect_(a[0], h, a[2], a[5], a[6], a[7]); free(h); return r; }
static uint32_t open_req(uint32_t c, const char *verb, const char *path, uint32_t flags, uint32_t ctx) {
    inet *cn = in_get(c); if (!cn || cn->kind != H_CONNECT) { set_last_error(6); return 0; }
    uint32_t h = in_new(H_REQUEST); inet *r = in_get(h); if (!r) return 0;
    memcpy(r->host, cn->host, sizeof r->host); r->port = cn->port; r->https = (flags & 0x00800000) != 0 || cn->port == 443;   /* INTERNET_FLAG_SECURE */
    snprintf(r->verb, sizeof r->verb, "%s", verb && *verb ? verb : "GET"); r->path = strdup(path && *path ? path : "/"); r->flags = flags; r->ctx = ctx;
    r->cb = cn->cb; r->async = cn->async;
    notify(h, r, 60, h, 0);
    return h;
}
NATIVE(wininet, HttpOpenRequestA, 8) { return open_req(a[0], a[1] ? P(a[1]) : 0, a[2] ? P(a[2]) : 0, a[6], a[7]); }
NATIVE(wininet, HttpOpenRequestW, 8) { char *v = wdup(a[1], -1), *p = wdup(a[2], -1); uint32_t r = open_req(a[0], v, p, a[6], a[7]); free(v); free(p); return r; }
NATIVE(wininet, HttpAddRequestHeadersA, 4) { inet *r = in_get(a[0]); if (!r) { set_last_error(6); return 0; } char *h = dupn(a[1] ? P(a[1]) : 0, (int32_t)a[2]); addhdr(r, h); free(h); return 1; }
NATIVE(wininet, HttpAddRequestHeadersW, 4) { inet *r = in_get(a[0]); if (!r) { set_last_error(6); return 0; } char *h = wdup(a[1], (int32_t)a[2]); addhdr(r, h); free(h); return 1; }
/* in asynchronous mode the request runs on a thread of its own and the call answers ERROR_IO_PENDING; the program
   learns the result from INTERNET_STATUS_REQUEST_COMPLETE, as with WinINet (TrackMania waits for that) */
typedef struct { uint32_t h; void *data; uint32_t n; } sendjob;
static void *send_main(void *x) {
    sendjob *j = x; pe2_teb = pe2_new_teb(256 << 10); *teb32(TEB_TID) = (uint32_t)pthread_mach_thread_np(pthread_self()); pe2_thread_attach(1);
    inet *r = in_get(j->h);
    if (r) { int ok = in_send(r, j->data, j->n); notify(j->h, r, 100, (uint32_t)ok, ok ? 0 : *teb32(TEB_LASTERR)); }   /* REQUEST_COMPLETE */
    free(j->data); free(j); return 0;
}
static uint32_t send_req(uint32_t h, const char *hdr, uint32_t data, uint32_t n) {
    inet *r = in_get(h); if (!r || r->kind != H_REQUEST) { set_last_error(6); return 0; }
    addhdr(r, hdr);
    if (!r->async || !r->cb || !r->ctx) return (uint32_t)in_send(r, data ? P(data) : 0, n);
    sendjob *j = calloc(1, sizeof *j); j->h = h; j->n = data ? n : 0; if (j->n) { j->data = malloc(n); memcpy(j->data, P(data), n); }
    pthread_t th; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1 << 20); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_create(&th, &at, send_main, j); pthread_attr_destroy(&at);
    set_last_error(997); return 0;   /* ERROR_IO_PENDING */
}
NATIVE(wininet, HttpSendRequestA, 5) { char *h = dupn(a[1] ? P(a[1]) : 0, (int32_t)a[2]); uint32_t r = send_req(a[0], h, a[3], a[4]); free(h); return r; }
NATIVE(wininet, HttpSendRequestW, 5) { char *h = wdup(a[1], (int32_t)a[2]); uint32_t r = send_req(a[0], h, a[3], a[4]); free(h); return r; }
NATIVE(wininet, InternetOpenUrlA, 6) { if (!in_get(a[0])) { set_last_error(6); return 0; } char *h = dupn(a[2] ? P(a[2]) : 0, (int32_t)a[3]); uint32_t r = open_url(P(a[1]), h, a[4], a[5]); free(h); return r; }
NATIVE(wininet, InternetOpenUrlW, 6) { if (!in_get(a[0])) { set_last_error(6); return 0; } char *u = wdup(a[1], -1), *h = wdup(a[2], (int32_t)a[3]); uint32_t r = u ? open_url(u, h, a[4], a[5]) : 0; free(u); free(h); return r; }
NATIVE(wininet, InternetReadFile, 4) {
    inet *r = in_get(a[0]); if (!r || !r->body) { set_last_error(6); return 0; }
    uint32_t left = (uint32_t)r->body.length - r->pos, n = a[2] < left ? a[2] : left;
    memcpy(P(a[1]), (const uint8_t *)r->body.bytes + r->pos, n); r->pos += n; *(uint32_t *)P(a[3]) = n; return 1;
}
NATIVE(wininet, InternetQueryDataAvailable, 4) {
    inet *r = in_get(a[0]); if (!r || !r->body) { set_last_error(6); return 0; }
    if (a[1]) *(uint32_t *)P(a[1]) = (uint32_t)r->body.length - r->pos; return 1;
}
/* the answer's headers: by number (status, length) or as text */
static int query(inet *r, uint32_t level, char *out, size_t cap, const char *custom) {
    uint32_t q = level & 0xffff; const char *name = 0;
    if (q == 19) return snprintf(out, cap, "%d", r->status);                  /* HTTP_QUERY_STATUS_CODE */
    if (q == 20) return snprintf(out, cap, "%s", r->status_text ? r->status_text : "");
    if (q == 22) return snprintf(out, cap, "%s", r->raw);                     /* RAW_HEADERS_CRLF */
    if (q == 18) return snprintf(out, cap, "HTTP/1.1");                       /* VERSION */
    if (q == 5) name = "Content-Length"; else if (q == 1) name = "Content-Type"; else if (q == 9) name = "Date"; else if (q == 11) name = "Last-Modified";
    else if (q == 33) name = "Location"; else if (q == 43) name = "Set-Cookie"; else if (q == 29) name = "Content-Encoding"; else if (q == 65535) name = custom;
    if (!name) return -1;
    size_t nl = strlen(name);
    for (const char *l = strstr(r->raw, "\r\n"); l && l[2] && l[2] != '\r'; l = strstr(l + 2, "\r\n")) {
        const char *s = l + 2;
        if (!strncasecmp(s, name, nl) && s[nl] == ':') { s += nl + 1; while (*s == ' ') s++; const char *e = strstr(s, "\r\n"); return snprintf(out, cap, "%.*s", (int)(e - s), s); }
    }
    return -1;
}
static uint32_t query_out(uint32_t h, uint32_t level, uint32_t buf, uint32_t lenp, int wide) {
    inet *r = in_get(h); if (!r || !r->raw) { set_last_error(12019); return 0; }   /* ERROR_INTERNET_INCORRECT_HANDLE_STATE */
    char custom[256] = ""; if ((level & 0xffff) == 65535 && buf) { if (wide) { char *c = w2u(P(buf)); snprintf(custom, sizeof custom, "%s", c); free(c); } else snprintf(custom, sizeof custom, "%s", (char *)P(buf)); }
    char v[16384]; int n = query(r, level, v, sizeof v, custom);
    if (n < 0) { set_last_error(12150); return 0; }   /* ERROR_HTTP_HEADER_NOT_FOUND */
    uint32_t *len = P(lenp);
    if (level & 0x20000000) {                          /* HTTP_QUERY_FLAG_NUMBER */
        if (*len < 4) { *len = 4; set_last_error(122); return 0; }
        *(uint32_t *)P(buf) = (uint32_t)strtoul(v, 0, 10); *len = 4; return 1;
    }
    if (wide) {
        uint16_t w[16384]; uint32_t k = u2w(v, w, 16384);
        if (*len < 2 * (k + 1)) { *len = 2 * (k + 1); set_last_error(122); return 0; }
        memcpy(P(buf), w, 2 * k); ((uint16_t *)P(buf))[k] = 0; *len = 2 * k; return 1;
    }
    if (*len < (uint32_t)n + 1) { *len = (uint32_t)n + 1; set_last_error(122); return 0; }
    memcpy(P(buf), v, (size_t)n + 1); *len = (uint32_t)n; return 1;
}
NATIVE(wininet, HttpQueryInfoA, 5) { return query_out(a[0], a[1], a[2], a[3], 0); }
NATIVE(wininet, HttpQueryInfoW, 5) { return query_out(a[0], a[1], a[2], a[3], 1); }
NATIVE(wininet, InternetCloseHandle, 1) { inet *r = in_get(a[0]); if (!r) { set_last_error(6); return 0; } notify(a[0], r, 70, a[0], 0); pthread_mutex_lock(&g_inl); in_free(r); pthread_mutex_unlock(&g_inl); return 1; }
NATIVE(wininet, InternetSetStatusCallback, 2) { inet *r = in_get(a[0]); if (!r) return 0xffffffffu; uint32_t old = r->cb; r->cb = a[1]; return old; }   /* INTERNET_INVALID_STATUS_CALLBACK */
NATIVE(wininet, InternetSetStatusCallbackA, 2) { inet *r = in_get(a[0]); if (!r) return 0xffffffffu; uint32_t old = r->cb; r->cb = a[1]; return old; }
NATIVE(wininet, InternetSetStatusCallbackW, 2) { inet *r = in_get(a[0]); if (!r) return 0xffffffffu; uint32_t old = r->cb; r->cb = a[1]; return old; }
NATIVE(wininet, InternetSetOptionA, 4) { return 1; }
NATIVE(wininet, InternetSetOptionW, 4) { return 1; }
/* timeouts (2, 5, 6, 7 and the rest) read as 30 s; security flags as none; other options are not kept */
static uint32_t qopt(uint32_t opt, uint32_t buf, uint32_t lenp) {
    uint32_t *len = P(lenp), v;
    if ((opt >= 2 && opt <= 8) || opt == 12) v = 30000; else if (opt == 31) v = 0; else { set_last_error(12009); return 0; }   /* ERROR_INTERNET_INVALID_OPTION */
    if (!len || *len < 4) { if (len) *len = 4; set_last_error(122); return 0; }
    *(uint32_t *)P(buf) = v; *len = 4; return 1;
}
NATIVE(wininet, InternetQueryOptionA, 4) { return qopt(a[1], a[2], a[3]); }
NATIVE(wininet, InternetQueryOptionW, 4) { return qopt(a[1], a[2], a[3]); }
NATIVE(wininet, InternetAttemptConnect, 1) { return 0; }                                   /* ERROR_SUCCESS */
NATIVE(wininet, InternetCheckConnectionA, 3) { return 1; }
NATIVE(wininet, InternetCheckConnectionW, 3) { return 1; }
NATIVE(wininet, InternetGetConnectedState, 2) { if (a[0]) *(uint32_t *)P(a[0]) = 2; return 1; }   /* INTERNET_CONNECTION_LAN */
