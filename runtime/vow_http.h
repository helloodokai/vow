/* HTTP client, in-process. Included by vow_std.h inside its Net section (never in a page).
 *
 * iOS: NSURLSession (vow_app_ios.m). Mac and Linux: libcurl, loaded at run time (every Mac and nearly every Linux has libcurl.so.4), so
 * building a Vow program needs no curl headers. Windows: WinHTTP, part of the OS.
 *
 * Security rules, the same on every platform:
 *   - only http:// and https://; TLS certificates are always checked;
 *   - redirects are followed here, not by the library, and every hop is checked against the
 *     function's uses Net(...) allow-list; a hop to another host or from https to http drops the
 *     caller's headers, so a key never follows a redirect;
 *   - headers may not contain line breaks; the method must be upper-case letters;
 *   - a response larger than VOW_HTTP_MAX bytes is refused rather than filling memory.
 */
#define VOW_HTTP_MAX ((size_t)512 << 20)

typedef struct { long status; VowMB hdr, body; char err[300]; char loc[4096]; } VowHttpRaw;

/* a body sink sees each piece of a response body as it arrives (the AI library streams with it); per thread */
typedef void (*VowHttpSink)(void *ctx, const char *p, size_t n);
static VOW_RX_TLS VowHttpSink vow_http_sink;
static VOW_RX_TLS void *vow_http_sink_ctx;
static void vow_http_raw_free(VowHttpRaw *r) { free(r->hdr.p); free(r->body.p); memset(r, 0, sizeof *r); }

/* ---- URLs ---- */
/* scheme ("http"/"https"), host and the rest ("/path?q"); false if the URL is not http(s) */
static bool vow_url_split(const char *u, char *scheme, size_t sn, char *host, size_t hn, const char **rest) {
    const char *p;
    if (!strncmp(u, "https://", 8)) { snprintf(scheme, sn, "https"); p = u + 8; }
    else if (!strncmp(u, "http://", 7)) { snprintf(scheme, sn, "http"); p = u + 7; }
    else return false;
    const char *e = p;
    while (*e && *e != '/' && *e != '?' && *e != '#') e++;
    size_t l = (size_t)(e - p);
    if (l == 0 || l >= hn) return false;
    memcpy(host, p, l); host[l] = 0;
    if (rest) *rest = e;
    return true;
}
/* loc resolved against base: absolute, //host, /path or relative */
static void vow_url_resolve(const char *base, const char *loc, char *out, size_t n) {
    char sc[8], host[512]; const char *rest;
    if (!strncmp(loc, "http://", 7) || !strncmp(loc, "https://", 8) || !vow_url_split(base, sc, sizeof sc, host, sizeof host, &rest)) {
        snprintf(out, n, "%s", loc); return;
    }
    if (loc[0] == '/' && loc[1] == '/') { snprintf(out, n, "%s:%s", sc, loc); return; }
    if (loc[0] == '/') { snprintf(out, n, "%s://%s%s", sc, host, loc); return; }
    size_t dir = 0;
    for (size_t i = 0; rest[i] && rest[i] != '?' && rest[i] != '#'; i++) if (rest[i] == '/') dir = i + 1;
    snprintf(out, n, "%s://%s%.*s%s", sc, host, (int)dir, rest, loc);
}

/* ---- one request, no redirects: the platform part ---- */
#ifdef _WIN32
#include <winhttp.h>
#ifndef WINHTTP_OPTION_DECOMPRESSION
#define WINHTTP_OPTION_DECOMPRESSION 118
#define WINHTTP_DECOMPRESSION_FLAG_ALL 3
#endif
static HINTERNET vow_winhttp;
static wchar_t *vow_wide(const char *s, int n) {
    int w = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    wchar_t *o = (wchar_t *)calloc((size_t)w + 1, sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, n, o, w); return o;
}
static void vow_winhttp_err(VowHttpRaw *r, const char *what) {
    DWORD e = GetLastError();
    const char *m = e == ERROR_WINHTTP_TIMEOUT ? "timed out" : e == ERROR_WINHTTP_NAME_NOT_RESOLVED ? "could not resolve the host name"
        : e == ERROR_WINHTTP_CANNOT_CONNECT ? "could not connect" : e == ERROR_WINHTTP_SECURE_FAILURE ? "TLS certificate check failed"
        : e == ERROR_WINHTTP_CONNECTION_ERROR ? "connection was reset" : "request failed";
    snprintf(r->err, sizeof r->err, "%s (%s, Windows error %lu)", m, what, (unsigned long)e);
}
/* WinHTTP's own timeouts are per step and some waits ignore them; this deadline covers the whole request,
   as libcurl's does: when it passes, the request handle is closed, which cancels the blocked call */
typedef struct { PVOID volatile req; volatile LONG fired; } VowWinDeadline;
static VOID CALLBACK vow_win_deadline(PVOID p, BOOLEAN t) {
    (void)t; VowWinDeadline *d = (VowWinDeadline *)p;
    HINTERNET h = (HINTERNET)InterlockedExchangePointer(&d->req, NULL);
    if (h) { InterlockedExchange(&d->fired, 1); WinHttpCloseHandle(h); }
}
static void vow_http_warm(void) {
    if (!vow_winhttp) vow_winhttp = WinHttpOpen(L"vow", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
}
static void vow_http_thread_done(void) {}
static int vow_http_once(const char *method, const char *url, const char *const *hdrs, int nh,
                         const uint8_t *body, size_t bl, long timeout, VowHttpRaw *r) {
    if (!vow_winhttp) {
        vow_winhttp = WinHttpOpen(L"vow", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!vow_winhttp) { vow_winhttp_err(r, "open"); return -1; }
    }
    wchar_t *wu = vow_wide(url, -1);
    URL_COMPONENTS c; memset(&c, 0, sizeof c); c.dwStructSize = sizeof c;
    c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wu, 0, 0, &c)) { free(wu); snprintf(r->err, sizeof r->err, "not a valid URL"); return -1; }
    wchar_t *whost = (wchar_t *)calloc(c.dwHostNameLength + 1, sizeof(wchar_t));
    memcpy(whost, c.lpszHostName, c.dwHostNameLength * sizeof(wchar_t));
    wchar_t *wpath = (wchar_t *)calloc(c.dwUrlPathLength + c.dwExtraInfoLength + 2, sizeof(wchar_t));
    memcpy(wpath, c.lpszUrlPath, c.dwUrlPathLength * sizeof(wchar_t));
    memcpy(wpath + c.dwUrlPathLength, c.lpszExtraInfo, c.dwExtraInfoLength * sizeof(wchar_t));
    if (!wpath[0]) wpath[0] = L'/';
    int rc = -1; HINTERNET con = NULL, req = NULL; wchar_t *wm = vow_wide(method, -1), *wh = NULL;
    VowWinDeadline dl = { NULL, 0 }; HANDLE timer = NULL;
    con = WinHttpConnect(vow_winhttp, whost, c.nPort, 0);
    if (!con) { vow_winhttp_err(r, "connect"); goto done; }
    req = WinHttpOpenRequest(con, wm, wpath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             c.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) { vow_winhttp_err(r, "open request"); goto done; }
    { DWORD v = WINHTTP_DISABLE_REDIRECTS; WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &v, sizeof v); }
    { DWORD v = WINHTTP_DECOMPRESSION_FLAG_ALL; WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &v, sizeof v); }
    { int ms = (int)(timeout * 1000); WinHttpSetTimeouts(req, ms, ms, ms, ms);
      dl.req = req;
      if (!CreateTimerQueueTimer(&timer, NULL, vow_win_deadline, &dl, (DWORD)ms, 0, WT_EXECUTEONLYONCE)) timer = NULL; }
    { VowMB h = {0};
      for (int i = 0; i < nh; i++) { vmb_str(&h, hdrs[i]); vmb_put(&h, "\r\n", 2); }
      if (h.n) wh = vow_wide(h.p, (int)h.n + 1);
      free(h.p); }
    if (!WinHttpSendRequest(req, wh ? wh : WINHTTP_NO_ADDITIONAL_HEADERS, wh ? (DWORD)-1L : 0,
                            bl ? (LPVOID)body : WINHTTP_NO_REQUEST_DATA, (DWORD)bl, (DWORD)bl, 0)
        || !WinHttpReceiveResponse(req, NULL)) { vow_winhttp_err(r, "send"); goto done; }
    { DWORD st = 0, sz = sizeof st;
      WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &sz, WINHTTP_NO_HEADER_INDEX);
      r->status = (long)st; }
    { DWORD sz = 0;
      WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &sz, WINHTTP_NO_HEADER_INDEX);
      if (sz) {
          wchar_t *hb = (wchar_t *)malloc(sz + 2);
          if (WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, hb, &sz, WINHTTP_NO_HEADER_INDEX)) {
              int n = WideCharToMultiByte(CP_UTF8, 0, hb, (int)(sz / sizeof(wchar_t)), NULL, 0, NULL, NULL);
              char *u8 = (char *)malloc((size_t)n + 1);
              WideCharToMultiByte(CP_UTF8, 0, hb, (int)(sz / sizeof(wchar_t)), u8, n, NULL, NULL);
              vmb_put(&r->hdr, u8, (size_t)n); free(u8);
          }
          free(hb);
      } }
    { wchar_t lb[4096]; DWORD sz = sizeof lb;
      if (WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, lb, &sz, WINHTTP_NO_HEADER_INDEX))
          WideCharToMultiByte(CP_UTF8, 0, lb, -1, r->loc, (int)sizeof r->loc - 1, NULL, NULL); }
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) { vow_winhttp_err(r, "read"); goto done; }
        if (!avail) break;
        if (r->body.n + avail > VOW_HTTP_MAX) { snprintf(r->err, sizeof r->err, "response is larger than %zu MB", VOW_HTTP_MAX >> 20); goto done; }
        char *tmp = (char *)malloc(avail); DWORD got = 0;
        if (!WinHttpReadData(req, tmp, avail, &got)) { free(tmp); vow_winhttp_err(r, "read"); goto done; }
        vmb_put(&r->body, tmp, got);
        if (vow_http_sink) vow_http_sink(vow_http_sink_ctx, tmp, got);
        free(tmp);
    }
    rc = 0;
done:
    if (timer) DeleteTimerQueueTimer(NULL, timer, INVALID_HANDLE_VALUE);       /* waits for a running deadline */
    if (dl.req || !timer) { HINTERNET h = timer ? (HINTERNET)InterlockedExchangePointer(&dl.req, NULL) : req; if (h) WinHttpCloseHandle(h); }
    if (dl.fired) { rc = -1; snprintf(r->err, sizeof r->err, "timed out after %ld s", timeout); }
    if (con) WinHttpCloseHandle(con);
    free(wu); free(whost); free(wpath); free(wm); free(wh);
    return rc;
}
#else
#include <dlfcn.h>
/* the few libcurl entry points and option numbers used (stable parts of libcurl's ABI) */
typedef void VowCurl;
struct curl_slist;
static struct {
    int tried; void *h;
    int (*global_init)(long);
    VowCurl *(*init)(void);
    int (*setopt)(VowCurl *, int, ...);
    int (*perform)(VowCurl *);
    int (*getinfo)(VowCurl *, int, ...);
    void (*reset)(VowCurl *);
    void (*cleanup)(VowCurl *);
    const char *(*strerror)(int);
    struct curl_slist *(*append)(struct curl_slist *, const char *);
    void (*free_all)(struct curl_slist *);
} vow_cu;
enum { VC_WRITEDATA = 10001, VC_URL = 10002, VC_ERRORBUFFER = 10010, VC_WRITEFUNCTION = 20011, VC_TIMEOUT = 13,
       VC_POSTFIELDS = 10015, VC_USERAGENT = 10018, VC_HTTPHEADER = 10023, VC_HEADERDATA = 10029, VC_CUSTOMREQUEST = 10036,
       VC_NOBODY = 44, VC_FOLLOWLOCATION = 52, VC_CONNECTTIMEOUT = 78, VC_HTTPGET = 80, VC_NOSIGNAL = 99,
       VC_ACCEPT_ENCODING = 10102, VC_HEADERFUNCTION = 20079, VC_POSTFIELDSIZE_LARGE = 30120, VC_PROTOCOLS = 181,
       VC_REDIR_PROTOCOLS = 182, VC_INFO_RESPONSE_CODE = 0x200002, VC_INFO_REDIRECT_URL = 0x100000 + 31 };
#ifdef VOW_IOS
/* iOS has no libcurl: one request goes through NSURLSession, in vow_app_ios.m */
int vow_ios_http(const char *method, const char *url, const char *const *hdrs, int nh, const uint8_t *body, size_t bl,
                 long timeout, void (*sink)(void *, const char *, size_t), void *sink_ctx,
                 long *status, char **hdr, size_t *hdr_n, char **out, size_t *out_n,
                 char *err, size_t errn, char *loc, size_t locn);
static void vow_http_warm(void) {}
static void vow_http_thread_done(void) {}
static const char *vow_curl_load(void) { return "iOS has no libcurl"; }   /* only ws_connect asks, and it stops first */
static int vow_http_once(const char *method, const char *url, const char *const *hdrs, int nh,
                         const uint8_t *body, size_t bl, long timeout, VowHttpRaw *r) {
    char *h, *b; size_t hn, bn;
    int rc = vow_ios_http(method, url, hdrs, nh, body, bl, timeout, vow_http_sink, vow_http_sink_ctx, &r->status,
                          &h, &hn, &b, &bn, r->err, sizeof r->err, r->loc, sizeof r->loc);
    if (rc == 0) { vmb_put(&r->hdr, h, hn); vmb_put(&r->body, b, bn); }
    free(h); free(b);
    return rc;
}
#else
static const char *vow_curl_load(void) {
    if (!vow_cu.tried) {
        vow_cu.tried = 1;
        static const char *names[] = { "/usr/lib/libcurl.4.dylib", "libcurl.4.dylib", "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so", NULL };
        for (int i = 0; names[i] && !vow_cu.h; i++) vow_cu.h = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
        if (vow_cu.h) {
#define VOW_CURL_SYM(f, s) *(void **)(&vow_cu.f) = dlsym(vow_cu.h, s)
            VOW_CURL_SYM(global_init, "curl_global_init"); VOW_CURL_SYM(init, "curl_easy_init"); VOW_CURL_SYM(setopt, "curl_easy_setopt");
            VOW_CURL_SYM(perform, "curl_easy_perform"); VOW_CURL_SYM(getinfo, "curl_easy_getinfo"); VOW_CURL_SYM(reset, "curl_easy_reset"); VOW_CURL_SYM(cleanup, "curl_easy_cleanup");
            VOW_CURL_SYM(strerror, "curl_easy_strerror"); VOW_CURL_SYM(append, "curl_slist_append"); VOW_CURL_SYM(free_all, "curl_slist_free_all");
#undef VOW_CURL_SYM
            if (!vow_cu.global_init || !vow_cu.init || !vow_cu.setopt || !vow_cu.perform || !vow_cu.getinfo || !vow_cu.reset || !vow_cu.cleanup ||
                !vow_cu.strerror || !vow_cu.append || !vow_cu.free_all) vow_cu.h = NULL;
            else vow_cu.global_init(3);
        }
    }
    return vow_cu.h ? NULL : "HTTP needs libcurl, which this machine lacks (Debian/Ubuntu: apt install libcurl4)";
}
static size_t vow_curl_body(char *p, size_t sz, size_t n, void *ud) {
    VowMB *b = (VowMB *)ud;
    if (b->n + sz * n > VOW_HTTP_MAX) return 0;
    vmb_put(b, p, sz * n);
    if (vow_http_sink) vow_http_sink(vow_http_sink_ctx, p, sz * n);
    return sz * n;
}
static size_t vow_curl_header(char *p, size_t sz, size_t n, void *ud) {
    VowMB *b = (VowMB *)ud;
    if (sz * n >= 5 && !memcmp(p, "HTTP/", 5)) b->n = 0;   /* a new response (after 100 Continue): keep only its headers */
    if (b->n + sz * n > (1 << 20)) return 0;
    vmb_put(b, p, sz * n); return sz * n;
}
static _Thread_local VowCurl *vow_curl_easy;   /* one per thread, so connections are reused */
static void vow_http_warm(void) { vow_curl_load(); }   /* load libcurl before threads start */
static void vow_http_thread_done(void) { if (vow_curl_easy) { vow_cu.cleanup(vow_curl_easy); vow_curl_easy = NULL; } }
static int vow_http_once(const char *method, const char *url, const char *const *hdrs, int nh,
                         const uint8_t *body, size_t bl, long timeout, VowHttpRaw *r) {
    const char *why = vow_curl_load();
    if (why) { snprintf(r->err, sizeof r->err, "%s", why); return -1; }
    if (!vow_curl_easy) vow_curl_easy = vow_cu.init();
    VowCurl *c = vow_curl_easy;
    if (!c) { snprintf(r->err, sizeof r->err, "libcurl could not start"); return -1; }
    vow_cu.reset(c);
    char eb[256] = "";
    struct curl_slist *hl = NULL;
    for (int i = 0; i < nh; i++) hl = vow_cu.append(hl, hdrs[i]);
    vow_cu.setopt(c, VC_URL, url);
    vow_cu.setopt(c, VC_PROTOCOLS, 3L);           /* http and https only */
    vow_cu.setopt(c, VC_REDIR_PROTOCOLS, 3L);
    vow_cu.setopt(c, VC_FOLLOWLOCATION, 0L);       /* redirects are checked and followed by vow_http_do */
    vow_cu.setopt(c, VC_NOSIGNAL, 1L);
    vow_cu.setopt(c, VC_TIMEOUT, timeout);
    vow_cu.setopt(c, VC_CONNECTTIMEOUT, timeout < 10 ? timeout : 10L);
    vow_cu.setopt(c, VC_ACCEPT_ENCODING, "");      /* gzip and friends, decoded for you */
    vow_cu.setopt(c, VC_USERAGENT, "vow");
    vow_cu.setopt(c, VC_ERRORBUFFER, eb);
    vow_cu.setopt(c, VC_WRITEFUNCTION, vow_curl_body);
    vow_cu.setopt(c, VC_WRITEDATA, &r->body);
    vow_cu.setopt(c, VC_HEADERFUNCTION, vow_curl_header);
    vow_cu.setopt(c, VC_HEADERDATA, &r->hdr);
    if (hl) vow_cu.setopt(c, VC_HTTPHEADER, hl);
    if (!strcmp(method, "HEAD")) vow_cu.setopt(c, VC_NOBODY, 1L);
    else if (!strcmp(method, "GET") && !bl) vow_cu.setopt(c, VC_HTTPGET, 1L);
    else {
        vow_cu.setopt(c, VC_CUSTOMREQUEST, method);
        if (bl || strcmp(method, "DELETE")) {
            vow_cu.setopt(c, VC_POSTFIELDS, bl ? (const char *)body : "");
            vow_cu.setopt(c, VC_POSTFIELDSIZE_LARGE, (int64_t)bl);
        }
    }
    int rc = vow_cu.perform(c);
    if (hl) vow_cu.free_all(hl);
    if (rc != 0) {
        if (rc == 23 && r->body.n + 16384 > VOW_HTTP_MAX) snprintf(r->err, sizeof r->err, "response is larger than %zu MB", VOW_HTTP_MAX >> 20);
        else snprintf(r->err, sizeof r->err, "%s", eb[0] ? eb : vow_cu.strerror(rc));
        return -1;
    }
    long st = 0; vow_cu.getinfo(c, VC_INFO_RESPONSE_CODE, &st); r->status = st;
    char *loc = NULL; vow_cu.getinfo(c, VC_INFO_REDIRECT_URL, &loc);
    if (loc) snprintf(r->loc, sizeof r->loc, "%s", loc);
    return 0;
}
#endif   /* VOW_IOS */
#endif

/* ---- the request a Vow program makes: checks, redirects, retries ---- */
static void vow_http_sleep_ms(long ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, NULL);
#endif
}
/* set while a model call is on the wire: its prompt is sent as written, stand-ins and all, never filled in */
static VOW_RX_TLS int vow_http_model;
/* a header line with stand-ins from secret() filled in for host; "Authorization: Basic user:password" is
 * base64-encoded after filling in, so a password can stay a stand-in. NULL if the line holds no secret. */
static char *vow_http_secret_header(const char *h, const char *host, size_t *outn, VOW_LOCP) {
    size_t n = strlen(h), en;
    char *e = vow_secret_expand((const uint8_t *)h, n, host, VOW_SECRET_RAW, &en, vf_, vl_);
    if (!e) return NULL;
    const char *basic = "Authorization: Basic ";
    size_t bl = strlen(basic);
    if (en > bl && !strncasecmp(e, basic, bl) && memchr(e + bl, ':', en - bl)) {
        static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const uint8_t *c = (const uint8_t *)e + bl; size_t cn = en - bl;
        size_t on = bl + (cn + 2) / 3 * 4;
        char *o = (char *)malloc(on + 1); memcpy(o, e, bl); size_t k = bl;
        for (size_t i = 0; i < cn; i += 3) {
            uint32_t v = (uint32_t)c[i] << 16 | (i + 1 < cn ? (uint32_t)c[i + 1] << 8 : 0) | (i + 2 < cn ? c[i + 2] : 0);
            o[k++] = T[v >> 18 & 63]; o[k++] = T[v >> 12 & 63];
            o[k++] = i + 1 < cn ? T[v >> 6 & 63] : '='; o[k++] = i + 2 < cn ? T[v & 63] : '=';
        }
        o[k] = 0; vow_secret_free(e, en); *outn = k;
        return o;
    }
    *outn = en;
    return e;
}
/* one request in three steps: prepare on the calling thread (it may stop the program, and fills in secrets),
 * run anywhere (no arena, no globals written, so requests can run side by side), finish on the calling thread */
typedef struct {
    char m[16], shost[512]; char *cur, **hv, *sb; size_t *hvn, sbn; int nh; const uint8_t *bp; size_t bl;
    bool carries; long timeout, retries; const char *hosts; VowHttpRaw r; int64_t ms;
} VowHttpJob;
static void vow_http_prep(VowHttpJob *J, VS_u8 method, VS_u8 url, VowList *headers, VS_u8 body, const char *hosts, VOW_LOCP) {
    memset(J, 0, sizeof *J);
    if (method.len < 1 || method.len >= (int64_t)sizeof J->m) vow_panic("http: method must be GET, POST, PUT, PATCH, DELETE or HEAD", vf_, vl_);
    for (int64_t i = 0; i < method.len; i++) {
        if (method.ptr[i] < 'A' || method.ptr[i] > 'Z') vow_panic("http: method must be GET, POST, PUT, PATCH, DELETE or HEAD", vf_, vl_);
        J->m[i] = (char)method.ptr[i];
    }
    const char *why;
    int grant = vow_url_grant((const char *)url.ptr, (size_t)url.len, hosts, &why);
    if (!grant) vow_panic(why, vf_, vl_);
    if (grant == 1 && !vow_method_reads(J->m)) {
        char m[200]; snprintf(m, sizeof m, "http: %s is sending, and this function may only read from that host "
                                           "(uses Net(read, ...): GET and HEAD); declare Net(write, ...) to send", J->m);
        vow_panic(m, vf_, vl_);
    }
    if (memchr(url.ptr, 0, (size_t)url.len) || memchr(url.ptr, '\n', (size_t)url.len) || memchr(url.ptr, '\r', (size_t)url.len))
        vow_panic("http: a URL may not contain line breaks", vf_, vl_);
    int nh = headers ? (int)headers->len : 0;
    J->nh = nh; J->hosts = hosts;
    J->hv = (char **)calloc((size_t)nh + 1, sizeof(char *));
    J->hvn = (size_t *)calloc((size_t)nh + 1, sizeof(size_t));
    for (int i = 0; i < nh; i++) {
        VS_u8 h = ((VS_u8 *)headers->ptr)[i];
        if (memchr(h.ptr, '\n', (size_t)h.len) || memchr(h.ptr, '\r', (size_t)h.len) || memchr(h.ptr, 0, (size_t)h.len))
            vow_panic("http: a header may not contain a line break", vf_, vl_);
        if (!memchr(h.ptr, ':', (size_t)h.len)) vow_panic("http: a header looks like \"Name: value\"", vf_, vl_);
        J->hv[i] = (char *)malloc((size_t)h.len + 1); memcpy(J->hv[i], h.ptr, (size_t)h.len); J->hv[i][h.len] = 0;
    }
    J->cur = (char *)malloc((size_t)url.len + 1); memcpy(J->cur, url.ptr, (size_t)url.len); J->cur[url.len] = 0;
    { const char *p = J->cur; while (*p == ' ') p++; memmove(J->cur, p, strlen(p) + 1); }
    J->bp = body.ptr; J->bl = (size_t)body.len;
    /* secrets: filled in here, for this host only, and wiped when the request is done */
    vow_secret_url_host(J->cur, J->shost, sizeof J->shost);
    for (int i = 0; i < nh && !vow_http_model; i++) {
        size_t en; char *e = vow_http_secret_header(J->hv[i], J->shost, &en, vf_, vl_);
        if (e) { vow_secret_free(J->hv[i], strlen(J->hv[i])); J->hv[i] = e; J->hvn[i] = en; J->carries = true; }
    }
    size_t sun = 0;
    char *su = vow_http_model ? NULL : vow_secret_expand((const uint8_t *)J->cur, strlen(J->cur), J->shost, VOW_SECRET_URL, &sun, vf_, vl_);
    if (su) { free(J->cur); J->cur = su; J->carries = true; }
    J->sb = vow_http_model ? NULL : vow_secret_expand(J->bp, J->bl, J->shost, VOW_SECRET_RAW, &J->sbn, vf_, vl_);
    if (J->sb) { J->bp = (const uint8_t *)J->sb; J->bl = J->sbn; J->carries = true; }
    J->timeout = vow_net_timeout > 0 ? vow_net_timeout : 30L;
    J->retries = vow_net_retries;
}
static int64_t vow_http_now_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
#endif
}
static void vow_http_run_(VowHttpJob *J);
static void vow_http_run(VowHttpJob *J) {   /* the whole request, redirects and retries included, is timed */
    int64_t t0 = vow_http_now_ms();
    vow_http_run_(J);
    J->ms = vow_http_now_ms() - t0;
}
static void vow_http_run_(VowHttpJob *J) {
    VowHttpRaw *r = &J->r;
    bool send_headers = true, idempotent = !strcmp(J->m, "GET") || !strcmp(J->m, "HEAD");
    for (int hop = 0;; hop++) {
        int tries = idempotent && J->retries > 0 ? (int)J->retries + 1 : 1, rc = 0;
        for (int t = 0; t < tries; t++) {
            vow_http_raw_free(r);
            rc = vow_http_once(J->m, J->cur, (const char *const *)J->hv, send_headers ? J->nh : 0, J->bp, J->bl, J->timeout, r);
            bool again = rc != 0 || r->status == 408 || r->status == 429 || r->status >= 500;
            if (!again || t + 1 == tries) break;
            vow_http_sleep_ms(200L << (t < 5 ? t : 5));
        }
        if (rc != 0) break;
        bool redirect = (r->status == 301 || r->status == 302 || r->status == 303 || r->status == 307 || r->status == 308) && r->loc[0];
        if (!redirect) break;
        if (hop == 10) { snprintf(r->err, sizeof r->err, "more than 10 redirects"); break; }
        char next[4096]; vow_url_resolve(J->cur, r->loc, next, sizeof next);
        char s1[8], h1[512], s2[8], h2[512];
        if (!vow_url_split(next, s2, sizeof s2, h2, sizeof h2, NULL)) { snprintf(r->err, sizeof r->err, "redirect to a URL that is not http or https"); break; }
        const char *why;
        int grant = vow_url_grant(next, strlen(next), J->hosts, &why);
        bool keeps = r->status == 307 || r->status == 308;      /* these resend the same method */
        if (grant == 1 && keeps && !vow_method_reads(J->m)) why = "this function may only read from that host (Net(read))";
        if (why) { snprintf(r->err, sizeof r->err, "redirect to %.200s refused: %s", next, why); break; }
        vow_url_split(J->cur, s1, sizeof s1, h1, sizeof h1, NULL);
        if (strcasecmp(h1, h2) || (!strcmp(s1, "https") && !strcmp(s2, "http"))) {
            if (J->carries) { snprintf(r->err, sizeof r->err, "redirect to %.200s refused: the request carries a secret bound to %s", next, J->shost); break; }
            send_headers = false;
        }
        if (r->status == 303 || ((r->status == 301 || r->status == 302) && strcmp(J->m, "GET") && strcmp(J->m, "HEAD"))) {
            if (strcmp(J->m, "HEAD")) strcpy(J->m, "GET");
            J->bp = NULL; J->bl = 0; idempotent = true;
        }
        vow_secret_free(J->cur, strlen(J->cur)); J->cur = (char *)malloc(strlen(next) + 1); strcpy(J->cur, next);
    }
}
static S_HttpResponse vow_http_finish(VowArena *a, VowHttpJob *J, VOW_LOCP) {
    VowHttpRaw *r = &J->r;
    S_HttpResponse out; memset(&out, 0, sizeof out);
    out.status = r->err[0] ? 0 : r->status;
    out.ok = !r->err[0] && r->status >= 200 && r->status < 300;
    out.ms = J->ms;
    out.body = vow_str_new(a, r->err[0] ? 0 : (int64_t)r->body.n, vf_, vl_);
    if (!r->err[0] && r->body.n) memcpy(out.body.ptr, r->body.p, r->body.n);
    out.headers = vow_str_new(a, r->err[0] ? 0 : (int64_t)r->hdr.n, vf_, vl_);
    if (!r->err[0] && r->hdr.n) memcpy(out.headers.ptr, r->hdr.p, r->hdr.n);
    size_t en = strlen(r->err); out.error = vow_str_new(a, (int64_t)en, vf_, vl_); memcpy(out.error.ptr, r->err, en);
    vow_http_raw_free(r);
    for (int i = 0; i < J->nh; i++) vow_secret_free(J->hv[i], J->hvn[i] ? J->hvn[i] : strlen(J->hv[i]));
    free(J->hv); free(J->hvn); vow_secret_free(J->cur, strlen(J->cur)); vow_secret_free(J->sb, J->sbn);
    return out;
}
static S_HttpResponse vow_http_do(VowArena *a, VS_u8 method, VS_u8 url, VowList *headers, VS_u8 body, const char *hosts, VOW_LOCP) {
    VowHttpJob J; vow_http_prep(&J, method, url, headers, body, hosts, vf_, vl_);
    vow_http_run(&J);
    return vow_http_finish(a, &J, vf_, vl_);
}

/* many requests at once: every request is checked (hosts, secrets, headers) on the calling thread before any
 * is sent, so a bad one stops the program with nothing sent; then up to VOW_HTTP_AT_ONCE run side by side.
 * Responses come back in the order of the requests. */
#include <pthread.h>
#define VOW_HTTP_AT_ONCE 16
typedef struct { VowHttpJob *jobs; size_t n, next; } VowHttpPool;
static void *vow_http_worker(void *p) {
    VowHttpPool *pool = (VowHttpPool *)p;
    for (;;) {
        size_t k = __atomic_fetch_add(&pool->next, 1, __ATOMIC_RELAXED);
        if (k >= pool->n) break;
        vow_http_run(&pool->jobs[k]);
    }
    vow_http_thread_done();
    return NULL;
}
static VowList *vow_http_run_all(VowArena *a, VowHttpJob *jobs, size_t n, VOW_LOCP) {
    vow_http_warm();
    VowHttpPool pool = { jobs, n, 0 };
    size_t nt = n < VOW_HTTP_AT_ONCE ? n : VOW_HTTP_AT_ONCE;
    pthread_t th[VOW_HTTP_AT_ONCE];
    size_t started = 0;
    for (size_t i = 0; i < nt; i++) if (pthread_create(&th[i], NULL, vow_http_worker, &pool) == 0) started++; else break;
    if (!started) vow_http_worker(&pool);   /* no threads to be had: one at a time */
    for (size_t i = 0; i < started; i++) pthread_join(th[i], NULL);
    VowList *L = vow_list_new(a, vf_, vl_);
    for (size_t i = 0; i < n; i++) { S_HttpResponse r = vow_http_finish(a, &jobs[i], vf_, vl_); vow_list_append(L, &r, 1, sizeof r); }
    free(jobs);
    return L;
}
static VowList *vow_http_all(VowArena *a, VowList *reqs, const char *hosts, VOW_LOCP) {
    size_t n = (size_t)reqs->len;
    VowHttpJob *jobs = (VowHttpJob *)calloc(n ? n : 1, sizeof(VowHttpJob));
    for (size_t i = 0; i < n; i++) {
        S_HttpRequest q = ((S_HttpRequest *)reqs->ptr)[i];
        vow_http_prep(&jobs[i], q.method, q.url, q.headers, q.body, hosts, vf_, vl_);
    }
    return vow_http_run_all(a, jobs, n, vf_, vl_);
}
static VowList *vow_http_get_all(VowArena *a, VowList *urls, const char *hosts, VOW_LOCP) {
    size_t n = (size_t)urls->len;
    VowHttpJob *jobs = (VowHttpJob *)calloc(n ? n : 1, sizeof(VowHttpJob));
    for (size_t i = 0; i < n; i++) vow_http_prep(&jobs[i], vow_lit("GET"), ((VS_u8 *)urls->ptr)[i], NULL, vow_lit(""), hosts, vf_, vl_);
    return vow_http_run_all(a, jobs, n, vf_, vl_);
}

static S_HttpResponse vow_http_request(VowArena *a, VS_u8 method, VS_u8 url, VowList *headers, VS_u8 body, const char *hosts, VOW_LOCP) {
    return vow_http_do(a, method, url, headers, body, hosts, vf_, vl_);
}
/* the older text-returning forms: the body, whatever the status; a failure is reported on stderr */
static VS_u8 vow_http_body_or_say(S_HttpResponse r, const char *fn) {
    if (r.error.len) { vow_flush(); fprintf(stderr, "vow: %s: %.*s\n", fn, (int)r.error.len, (const char *)r.error.ptr); }
    return r.body;
}
static VS_u8 vow_http_get(VowArena *a, VS_u8 url, const char *hosts, VOW_LOCP) {
    return vow_http_body_or_say(vow_http_do(a, vow_lit("GET"), url, NULL, vow_lit(""), hosts, vf_, vl_), "http_get");
}
static VS_u8 vow_http_post(VowArena *a, VS_u8 url, VS_u8 ctype, VS_u8 body, const char *hosts, VOW_LOCP) {
    if (memchr(ctype.ptr, '\n', (size_t)ctype.len) || memchr(ctype.ptr, '\r', (size_t)ctype.len))
        vow_panic("http_post: the content type may not contain a line break", vf_, vl_);
    VowList L; memset(&L, 0, sizeof L);
    VS_u8 h = vow_concat(a, vow_lit("Content-Type: "), ctype, vf_, vl_);
    L.ptr = (uint8_t *)&h; L.len = 1;
    return vow_http_body_or_say(vow_http_do(a, vow_lit("POST"), url, &L, body, hosts, vf_, vl_), "http_post");
}
static VS_u8 vow_http_send(VowArena *a, VS_u8 method, VS_u8 url, VowList *headers, VS_u8 body, const char *hosts, VOW_LOCP) {
    return vow_http_body_or_say(vow_http_do(a, method, url, headers, body, hosts, vf_, vl_), "http_send");
}
