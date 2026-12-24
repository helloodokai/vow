/* Vow HTTP server and WebSockets: one thread, no callbacks.

   http_listen opens the port; http_next waits for the next thing to answer and returns it as an HttpEvent:
     "request"     a complete HTTP/1.1 request: answer it with http_respond or a stream, or ws_accept it
     "ws_message"  a whole WebSocket message from a connection you accepted
     "ws_close"    that WebSocket connection has gone
     "shutdown"    SIGTERM or Ctrl-C: nothing is in flight any more; leave the loop and exit
   The runtime does the sockets for every connection side by side (poll), so slow or idle clients never hold
   up the others: keep-alive, pipelining, chunked request bodies, Expect: 100-continue, size limits, timeouts
   for slow senders, ping/pong and fragments for WebSockets. The program sees one finished thing at a time.

   Limits (environment): VOW_HTTP_MAX_BODY (bytes, default 10 MiB), VOW_HTTP_MAX_CONNS (default 4096),
   VOW_WS_MAX_MESSAGE (bytes, default 1 MiB). Headers are capped at 16 KiB and must arrive within 10 s; an idle
   keep-alive connection is closed after 60 s.

   Security: requests with both Content-Length and Transfer-Encoding, repeated different Content-Lengths,
   obsolete header folding, bad method tokens or a missing Host are refused (smuggling); response headers with
   CR or LF are dropped (header injection); text WebSocket messages must be valid UTF-8; client frames must be
   masked. TLS is left to the load balancer or reverse proxy in front, as is usual. */

/* the program's lasting text: keep(s) copies s out of the arena, once per distinct value */
static struct { VS_u8 *v; size_t n, cap; } vow_kept;
static uint64_t vow_keep_hash(const uint8_t *p, int64_t n) { uint64_t h = 1469598103934665603ULL; for (int64_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h; }
static VS_u8 vow_keep(VS_u8 s, VOW_LOCP) {
    if (s.len == 0) return s;
    if (vow_kept.n * 2 >= vow_kept.cap) {                         /* open addressing, kept under half full */
        size_t nc = vow_kept.cap ? vow_kept.cap * 2 : 256;
        VS_u8 *nv = (VS_u8 *)calloc(nc, sizeof *nv);
        if (!nv) vow_panic("keep: out of memory", vf_, vl_);
        for (size_t i = 0; i < vow_kept.cap; i++) if (vow_kept.v[i].ptr) {
            size_t j = vow_keep_hash(vow_kept.v[i].ptr, vow_kept.v[i].len) & (nc - 1);
            while (nv[j].ptr) j = (j + 1) & (nc - 1);
            nv[j] = vow_kept.v[i];
        }
        free(vow_kept.v); vow_kept.v = nv; vow_kept.cap = nc;
    }
    size_t j = vow_keep_hash(s.ptr, s.len) & (vow_kept.cap - 1);
    while (vow_kept.v[j].ptr) {
        if (vow_kept.v[j].len == s.len && memcmp(vow_kept.v[j].ptr, s.ptr, (size_t)s.len) == 0) return vow_kept.v[j];
        j = (j + 1) & (vow_kept.cap - 1);
    }
    uint8_t *p = (uint8_t *)malloc((size_t)s.len + 1);
    if (!p) vow_panic("keep: out of memory", vf_, vl_);
    memcpy(p, s.ptr, (size_t)s.len); p[s.len] = 0;
    vow_kept.v[j] = (VS_u8){ p, s.len }; vow_kept.n++;
    return vow_kept.v[j];
}
/* routes like "/bookmarks/:id": path_match says whether path fits; path_param gives one named part */
static bool vow_route_walk(VS_u8 pat, VS_u8 path, VS_u8 name, VS_u8 *out) {
    size_t i = 0, j = 0, pn = (size_t)pat.len, qn = (size_t)path.len;
    while (qn > 1 && path.ptr[qn - 1] == '/') qn--;              /* a trailing slash is the same route */
    while (pn > 1 && pat.ptr[pn - 1] == '/') pn--;
    for (;;) {
        if (i == pn || j == qn) return i == pn && j == qn;
        if (pat.ptr[i] == ':' && i > 0 && pat.ptr[i - 1] == '/') {
            size_t ne = i + 1; while (ne < pn && pat.ptr[ne] != '/') ne++;
            size_t ve = j; while (ve < qn && path.ptr[ve] != '/') ve++;
            if (ve == j) return false;                             /* a parameter is never empty */
            if (out && (int64_t)(ne - i - 1) == name.len && memcmp(pat.ptr + i + 1, name.ptr, (size_t)name.len) == 0)
                *out = (VS_u8){ path.ptr + j, (int64_t)(ve - j) };
            i = ne; j = ve; continue;
        }
        if (pat.ptr[i] == '*' && i + 1 == pn) return true;          /* "/static/*" takes the rest */
        if (pat.ptr[i] != path.ptr[j]) return false;
        i++; j++;
    }
}
static bool vow_path_match(VS_u8 pat, VS_u8 path, VOW_LOCP) { (void)vf_; (void)vl_; return vow_route_walk(pat, path, (VS_u8){0}, NULL); }
static VS_u8 vow_path_param(VowArena *a, VS_u8 pat, VS_u8 path, VS_u8 name, VOW_LOCP) {
    VS_u8 v = { (uint8_t *)"", 0 };
    if (!vow_route_walk(pat, path, name, &v)) v = (VS_u8){ (uint8_t *)"", 0 };
    VS_u8 o = vow_str_new(a, v.len, vf_, vl_); if (v.len) memcpy(o.ptr, v.ptr, (size_t)v.len); return o;
}
/* one value from a query string or form body ("a=1&b=x%20y"), decoded; dflt when absent. Pure: works in a page too. */
static VS_u8 vow_query_value(VowArena *a, VS_u8 q, VS_u8 name, VS_u8 dflt, VOW_LOCP) {
    size_t n = (size_t)q.len, i = 0;
    while (i <= n) {
        size_t e = i; while (e < n && q.ptr[e] != '&') e++;
        size_t eq = i; while (eq < e && q.ptr[eq] != '=') eq++;
        if ((int64_t)(eq - i) == name.len && memcmp(q.ptr + i, name.ptr, (size_t)name.len) == 0) {
            size_t vs = eq < e ? eq + 1 : e;
            VS_u8 o = vow_str_new(a, (int64_t)(e - vs), vf_, vl_); size_t k = 0;
            for (size_t j = vs; j < e; j++) {
                uint8_t c = q.ptr[j];
                if (c == '+') c = ' ';
                else if (c == '%' && j + 2 < e) {
                    int hi = vow_hexval(q.ptr[j+1]), lo = vow_hexval(q.ptr[j+2]);
                    if (hi >= 0 && lo >= 0) { c = (uint8_t)(hi * 16 + lo); j += 2; }
                }
                o.ptr[k++] = c;
            }
            o.len = (int64_t)k; return o;
        }
        i = e + 1;
    }
    return dflt;
}
#ifndef VOW_WASM
#include <stdarg.h>
static void vow_sleep_ms(int64_t ms, VOW_LOCP);
#ifndef _WIN32
#include <poll.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#define VOW_POLL poll
#define VOW_SOCK_AGAIN() (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
#else
#define VOW_POLL WSAPoll
#define VOW_SOCK_AGAIN() (WSAGetLastError() == WSAEWOULDBLOCK || WSAGetLastError() == WSAEINTR)
#endif

/* ---- SHA-1, only for the WebSocket handshake (RFC 6455 fixes it; it is not used for security) */
static void vow_sha1(const uint8_t *m, size_t n, uint8_t out[20]) {
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    size_t total = ((n + 8) / 64 + 1) * 64;
    uint8_t *b = (uint8_t *)calloc(total, 1);
    if (!b) return;
    memcpy(b, m, n); b[n] = 0x80;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) b[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (size_t off = 0; off < total; off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)b[off + 4*i] << 24 | (uint32_t)b[off + 4*i + 1] << 16 | (uint32_t)b[off + 4*i + 2] << 8 | b[off + 4*i + 3];
        for (int i = 16; i < 80; i++) { uint32_t x = w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16]; w[i] = x << 1 | x >> 31; }
        uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (bb & c) | (~bb & d); k = 0x5A827999; }
            else if (i < 40) { f = bb ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (bb & c) | (bb & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = bb ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = (a << 5 | a >> 27) + f + e + k + w[i];
            e = d; d = c; c = bb << 30 | bb >> 2; bb = a; a = t;
        }
        h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e;
    }
    free(b);
    for (int i = 0; i < 5; i++) { out[4*i] = (uint8_t)(h[i] >> 24); out[4*i+1] = (uint8_t)(h[i] >> 16); out[4*i+2] = (uint8_t)(h[i] >> 8); out[4*i+3] = (uint8_t)h[i]; }
}
static void vow_b64_raw(const uint8_t *s, size_t n, char *out) {   /* out has room for 4*ceil(n/3)+1 */
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)s[i] << 16 | (i + 1 < n ? (uint32_t)s[i+1] << 8 : 0) | (i + 2 < n ? s[i+2] : 0);
        out[o++] = T[v >> 18 & 63]; out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
}
static void vow_ws_accept_key(const char *key, size_t kl, char out[32]) {
    char buf[128]; uint8_t d[20];
    if (kl > 60) kl = 60;
    memcpy(buf, key, kl); memcpy(buf + kl, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
    vow_sha1((const uint8_t *)buf, kl + 36, d);
    vow_b64_raw(d, 20, out);
}
static bool vow_utf8_ok(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        size_t k; uint32_t cp;
        if ((c & 0xE0) == 0xC0) { k = 1; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { k = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { k = 3; cp = c & 0x07; }
        else return false;
        if (i + k >= n) return false;
        for (size_t j = 1; j <= k; j++) { if (i + j >= n || (s[i + j] & 0xC0) != 0x80) return false; cp = cp << 6 | (s[i + j] & 0x3F); }
        if ((k == 1 && cp < 0x80) || (k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += k + 1;
    }
    return true;
}
static int64_t vow_env_i64(const char *name, int64_t dflt, int64_t lo, int64_t hi) {
    const char *v = getenv(name);
    if (!v || !*v) return dflt;
    char *e; long long x = strtoll(v, &e, 10);
    if (*e || x < lo || x > hi) return dflt;
    return x;
}
static void vmb_drop(VowMB *b, size_t n) {   /* drop the first n bytes */
    if (n >= b->n) { b->n = 0; return; }
    memmove(b->p, b->p + n, b->n - n); b->n -= n;
}
static void vmb_free(VowMB *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }
static void vmb_printf(VowMB *b, const char *fmt, ...) {
    char tmp[512]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    if (n > 0) vmb_put(b, tmp, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1));
}

/* ---- connections */
enum { VC_READ, VC_APP, VC_STREAM, VC_WS, VC_CLOSING };
typedef struct {
    int64_t id; int64_t fd; int state;
    VowMB in, out, body, frag;        /* bytes read; bytes to send; the request body (decoded); a WebSocket message so far */
    size_t head_len, used;            /* the request's header block; bytes of `in` the request took */
    int64_t first_byte, seen, out_since;
    bool keep, head_req, chunked_out, http10, cont_sent, ws_ping_sent;
    int frag_op;
    char remote[64]; char path[512];
} VowConn;
static struct {
    int64_t lfd, handle; bool on; VowConn *c; size_t n, cap; int64_t next_id;
    int64_t max_body, max_conns, max_ws;
    struct { int kind; int64_t id; char *data; size_t n; } *q; size_t qn, qcap;   /* events ready for the program */
} vow_srv = { -1 };
static volatile sig_atomic_t vow_srv_stop;
enum { VE_REQ, VE_WSMSG, VE_WSCLOSE };

#ifndef _WIN32
static void vow_srv_on_signal(int s) { (void)s; vow_srv_stop = 1; }
#else
static BOOL WINAPI vow_srv_on_ctrl(DWORD t) { (void)t; vow_srv_stop = 1; return TRUE; }
#endif
static void vow_nonblock(int64_t fd) {
#ifndef _WIN32
    int fl = fcntl((int)fd, F_GETFL, 0); fcntl((int)fd, F_SETFL, fl | O_NONBLOCK);
    int one = 1; setsockopt((int)fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt((int)fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
#else
    u_long one = 1; ioctlsocket((SOCKET)fd, FIONBIO, &one);
    BOOL nd = TRUE; setsockopt((SOCKET)fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&nd, sizeof nd);
#endif
}
static void vow_srv_push(int kind, int64_t id, const void *data, size_t n) {
    if (vow_srv.qn == vow_srv.qcap) {
        vow_srv.qcap = vow_srv.qcap ? vow_srv.qcap * 2 : 16;
        vow_srv.q = realloc(vow_srv.q, vow_srv.qcap * sizeof *vow_srv.q);
    }
    char *d = NULL;
    if (n) { d = (char *)malloc(n); memcpy(d, data, n); }
    vow_srv.q[vow_srv.qn].kind = kind; vow_srv.q[vow_srv.qn].id = id; vow_srv.q[vow_srv.qn].data = d; vow_srv.q[vow_srv.qn].n = n;
    vow_srv.qn++;
}
static VowConn *vow_srv_find(int64_t id) {
    for (size_t i = 0; i < vow_srv.n; i++) if (vow_srv.c[i].id == id) return &vow_srv.c[i];
    return NULL;
}
static void vow_srv_drop(VowConn *c) {   /* close now; a WebSocket's program is told */
    if (c->fd >= 0) VOW_CLOSESOCK(c->fd);
    if (c->state == VC_WS) vow_srv_push(VE_WSCLOSE, c->id, NULL, 0);
    vmb_free(&c->in); vmb_free(&c->out); vmb_free(&c->body); vmb_free(&c->frag);
    c->fd = -1; c->id = 0;
}
static void vow_srv_flush(VowConn *c) {
    while (c->out.n) {
        ssize_t w = send((int)c->fd, c->out.p, (int)(c->out.n > (1 << 20) ? (1 << 20) : c->out.n), 0);
        if (w > 0) { vmb_drop(&c->out, (size_t)w); c->out_since = vow_http_now_ms(); continue; }
        if (w < 0 && VOW_SOCK_AGAIN()) return;
        vow_srv_drop(c); return;
    }
    if (c->state == VC_CLOSING) vow_srv_drop(c);
}

/* ---- responses */
static void vow_http_date(char out[40]) {
    time_t t = time(NULL); struct tm g;
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    strftime(out, 40, "%a, %d %b %Y %H:%M:%S GMT", &g);
}
static bool vow_hdr_is(const char *h, size_t n, const char *name) {
    size_t l = strlen(name);
    return n > l && h[l] == ':' && strncasecmp(h, name, l) == 0;
}
/* the status line and headers; the caller adds the body. false: the header block was refused */
static void vow_srv_head(VowConn *c, int64_t status, VowList *headers, int64_t body_len, bool stream) {
    char date[40]; vow_http_date(date);
    vmb_printf(&c->out, "HTTP/1.1 %lld %s\r\nDate: %s\r\nX-Content-Type-Options: nosniff\r\n", (long long)status, vow_http_reason(status), date);
    bool has_type = false;
    for (int64_t i = 0; headers && i < headers->len; i++) {
        VS_u8 h = ((VS_u8 *)headers->ptr)[i];
        const char *p = (const char *)h.ptr; size_t n = (size_t)h.len;
        const char *colon = memchr(p, ':', n);
        bool bad = !colon || colon == p || memchr(p, '\r', n) || memchr(p, '\n', n) || memchr(p, 0, n);
        for (const char *q = p; !bad && q < colon; q++) if (*q <= ' ' || *q >= 127) bad = true;
        if (bad) { fprintf(stderr, "vow: response header dropped (not 'Name: value', or has a line break)\n"); continue; }
        if (vow_hdr_is(p, n, "Content-Length") || vow_hdr_is(p, n, "Transfer-Encoding") || vow_hdr_is(p, n, "Connection") ||
            vow_hdr_is(p, n, "Date")) continue;                       /* the server sets these itself */
        if (vow_hdr_is(p, n, "Content-Type")) has_type = true;
        vmb_put(&c->out, p, n); vmb_put(&c->out, "\r\n", 2);
    }
    bool no_body = status < 200 || status == 204 || status == 304;
    if (!has_type && !no_body && (body_len > 0 || stream)) vmb_printf(&c->out, "Content-Type: text/plain; charset=utf-8\r\n");
    if (stream) {
        if (c->http10) c->keep = false; else { vmb_printf(&c->out, "Transfer-Encoding: chunked\r\n"); c->chunked_out = true; }
    } else if (!no_body) vmb_printf(&c->out, "Content-Length: %lld\r\n", (long long)body_len);
    if (vow_srv_stop) c->keep = false;
    vmb_printf(&c->out, c->keep ? (c->http10 ? "Connection: keep-alive\r\n\r\n" : "\r\n") : "Connection: close\r\n\r\n");
}
static void vow_srv_done(VowConn *c) {   /* the request is answered: next one, or close */
    vmb_drop(&c->in, c->used); c->used = 0; c->head_len = 0; c->body.n = 0; c->cont_sent = false; c->chunked_out = false;
    c->state = c->keep ? VC_READ : VC_CLOSING;
    c->first_byte = 0; c->seen = vow_http_now_ms();
}
static void vow_srv_error(VowConn *c, int status) {   /* a bad request: say why, then close */
    c->keep = false;
    const char *why = vow_http_reason(status); VS_u8 b = { (uint8_t *)why, (int64_t)strlen(why) };
    vow_srv_head(c, status, NULL, b.len, false);
    vmb_put(&c->out, b.ptr, (size_t)b.len);
    c->state = VC_CLOSING;
    vow_srv_flush(c);
}

/* ---- request parsing: 1 = a whole request; 0 = need more; else the status to refuse it with */
static bool vow_tchar(uint8_t ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || (ch && strchr("!#$%&'*+-.^_`|~", ch));
}
static const char *vow_find_hdr(const char *h, size_t hl, const char *name, size_t *vl) {
    size_t nl = strlen(name);
    const char *p = memchr(h, '\n', hl);
    while (p && (size_t)(p - h) + 1 < hl) {
        p++;
        size_t rest = hl - (size_t)(p - h);
        if (rest > nl && p[nl] == ':' && strncasecmp(p, name, nl) == 0) {
            const char *v = p + nl + 1;
            while (*v == ' ' || *v == '\t') v++;
            const char *e = memchr(v, '\r', hl - (size_t)(v - h));
            if (!e) return NULL;
            while (e > v && (e[-1] == ' ' || e[-1] == '\t')) e--;
            *vl = (size_t)(e - v); return v;
        }
        p = memchr(p, '\n', rest);
    }
    return NULL;
}
static bool vow_has_token(const char *v, size_t vl, const char *tok) {   /* "keep-alive, Upgrade" has "upgrade" */
    size_t tl = strlen(tok);
    for (size_t i = 0; i + tl <= vl; i++)
        if (strncasecmp(v + i, tok, tl) == 0 && (i == 0 || v[i-1] == ' ' || v[i-1] == ',') &&
            (i + tl == vl || v[i+tl] == ',' || v[i+tl] == ' ')) return true;
    return false;
}
static int vow_srv_parse(VowConn *c) {
    const char *b = c->in.p; size_t n = c->in.n;
    if (!c->head_len) {
        size_t e = 0;
        while (e < n && (b[e] == '\r' || b[e] == '\n')) e++;              /* stray line breaks between requests */
        if (e) { vmb_drop(&c->in, e); b = c->in.p; n = c->in.n; }
        const char *end = NULL;
        for (size_t i = 3; i < n; i++) if (b[i] == '\n' && b[i-1] == '\r' && b[i-2] == '\n' && b[i-3] == '\r') { end = b + i + 1; break; }
        if (!end) {
            const char *nl = memchr(b, '\n', n);
            if (!nl && n > 8192) return 414;
            return n > 16384 ? 431 : 0;
        }
        size_t hl = (size_t)(end - b);
        if (hl > 16384) return 431;
        /* request line: METHOD SP target SP HTTP/1.x */
        size_t i = 0;
        while (i < hl && vow_tchar((uint8_t)b[i])) i++;
        if (i == 0 || i > 32 || b[i] != ' ') return 400;
        size_t ts = ++i;
        while (i < hl && b[i] != ' ' && b[i] > ' ' && (uint8_t)b[i] < 127) i++;
        if (b[i] != ' ' || i == ts) return 400;
        if (i - ts > 8192) return 414;
        if (b[ts] != '/' && !(b[ts] == '*' && i - ts == 1)) return 400;    /* origin-form, or * for OPTIONS */
        if (hl - i < 11 || memcmp(b + i, " HTTP/1.", 8) != 0 || (b[i+8] != '1' && b[i+8] != '0') || b[i+9] != '\r') return b[i+1] == 'H' ? 505 : 400;
        c->http10 = b[i+8] == '0';
        /* header lines: name ":" value; no folding, no spaces before the colon, no bare CR or NUL */
        size_t ln = i + 11, count = 0;
        while (ln < hl - 2) {
            const char *le = memchr(b + ln, '\n', hl - ln);
            if (!le || le[-1] != '\r') return 400;
            size_t k = ln;
            while (k < (size_t)(le - b) && vow_tchar((uint8_t)b[k])) k++;
            if (k == ln || b[k] != ':') return 400;
            for (size_t m = k; m < (size_t)(le - b) - 1; m++) if (b[m] == '\r' || b[m] == 0 || (b[m] < ' ' && b[m] != '\t') || b[m] == 127) return 400;
            if (++count > 100) return 431;
            ln = (size_t)(le - b) + 1;
        }
        size_t vl; const char *v;
        if (!c->http10 && !vow_find_hdr(b, hl, "Host", &vl)) return 400;
        const char *te = vow_find_hdr(b, hl, "Transfer-Encoding", &vl);
        bool chunked = false;
        if (te) {
            if (vl != 7 || strncasecmp(te, "chunked", 7) != 0) return 501;
            chunked = true;
        }
        /* every Content-Length line must agree */
        int64_t clen = -1;
        for (const char *p = b; (p = memchr(p, '\n', hl - (size_t)(p - b))) && (size_t)(p - b) + 1 < hl; ) {
            p++;
            if ((size_t)(hl - (size_t)(p - b)) > 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
                const char *q = p + 15; while (*q == ' ' || *q == '\t') q++;
                if (*q < '0' || *q > '9') return 400;
                int64_t x = 0;
                while (*q >= '0' && *q <= '9') { if (x > (INT64_MAX - 9) / 10) return 413; x = x * 10 + (*q - '0'); q++; }
                while (*q == ' ' || *q == '\t') q++;
                if (*q != '\r') return 400;
                if (clen >= 0 && clen != x) return 400;
                clen = x;
            }
        }
        if (chunked && clen >= 0) return 400;
        if (clen > vow_srv.max_body) return 413;
        c->head_len = hl;
        c->keep = !c->http10;
        if ((v = vow_find_hdr(b, hl, "Connection", &vl))) {
            if (vow_has_token(v, vl, "close")) c->keep = false;
            else if (c->http10 && vow_has_token(v, vl, "keep-alive")) c->keep = true;
        }
        c->head_req = memcmp(b, "HEAD ", 5) == 0;
        size_t pl = 0; while (b[ts + pl] != ' ' && b[ts + pl] != '?' && pl < sizeof c->path - 1) pl++;
        memcpy(c->path, b + ts, pl); c->path[pl] = 0;
        c->used = hl + (clen > 0 ? (size_t)clen : 0);
        c->body.n = 0;
        if (chunked) c->used = 0;                                     /* found while decoding */
        else if (clen < 0) c->used = hl;
        c->frag_op = chunked ? 1 : 0;                                  /* reused below: 1 = decoding chunks */
        if (!c->cont_sent && (v = vow_find_hdr(b, hl, "Expect", &vl)) && vl == 12 && strncasecmp(v, "100-continue", 12) == 0
            && (chunked || clen > 0) && n < (size_t)(hl + (clen > 0 ? clen : 1))) {
            vmb_printf(&c->out, "HTTP/1.1 100 Continue\r\n\r\n"); c->cont_sent = true;
        }
    }
    if (c->frag_op == 1) {   /* chunked body: hex size [;ext] CRLF data CRLF ... 0 CRLF [trailers] CRLF */
        size_t p = c->head_len; c->body.n = 0;
        for (;;) {
            const char *le = memchr(b + p, '\n', n - p);
            if (!le) return n - p > 1024 ? 400 : 0;
            size_t sz = 0, k = p; int digits = 0;
            while (k < (size_t)(le - b) && isxdigit((unsigned char)b[k])) {
                if (++digits > 15) return 413;
                sz = sz * 16 + (size_t)(isdigit((unsigned char)b[k]) ? b[k] - '0' : (tolower((unsigned char)b[k]) - 'a' + 10)); k++;
            }
            if (!digits || le[-1] != '\r') return 400;
            p = (size_t)(le - b) + 1;
            if (sz == 0) {                                             /* trailers, then the empty line */
                for (;;) {
                    const char *te2 = memchr(b + p, '\n', n - p);
                    if (!te2) return n - p > 8192 ? 431 : 0;
                    bool empty = te2 == b + p + 1 && b[p] == '\r';
                    p = (size_t)(te2 - b) + 1;
                    if (empty) { c->used = p; return 1; }
                }
            }
            if (c->body.n + sz > (size_t)vow_srv.max_body) return 413;
            if (n - p < sz + 2) return 0;
            if (b[p + sz] != '\r' || b[p + sz + 1] != '\n') return 400;
            vmb_put(&c->body, b + p, sz);
            p += sz + 2;
        }
    }
    if (n < c->used) return 0;
    c->body.n = 0;
    if (c->used > c->head_len) vmb_put(&c->body, b + c->head_len, c->used - c->head_len);
    return 1;
}

/* ---- WebSocket frames, both directions */
static void vow_ws_frame(VowMB *out, int op, const void *data, size_t n, bool mask) {
    uint8_t h[14]; size_t hl = 2;
    h[0] = (uint8_t)(0x80 | op);
    if (n < 126) h[1] = (uint8_t)n;
    else if (n < 65536) { h[1] = 126; h[2] = (uint8_t)(n >> 8); h[3] = (uint8_t)n; hl = 4; }
    else { h[1] = 127; for (int i = 0; i < 8; i++) h[2 + i] = (uint8_t)((uint64_t)n >> (56 - 8 * i)); hl = 10; }
    uint8_t key[4] = {0};
    if (mask) { h[1] |= 0x80; vow_os_random(key, 4, "vow_serve.h", 0); memcpy(h + hl, key, 4); hl += 4; }
    vmb_put(out, h, hl);
    size_t at = out->n;
    vmb_put(out, data, n);
    if (mask) for (size_t i = 0; i < n; i++) out->p[at + i] ^= key[i & 3];
}
/* one frame from in: 1 = a frame (op, payload at pl, pn bytes, used consumed), 0 = need more, -code = close with that code */
static int vow_ws_parse(const uint8_t *b, size_t n, bool want_mask, int64_t max, int *op, bool *fin,
                        const uint8_t **pl, size_t *pn, size_t *used, uint8_t *scratch_unused) {
    (void)scratch_unused;
    if (n < 2) return 0;
    *fin = b[0] & 0x80; *op = b[0] & 0x0F;
    if (b[0] & 0x70) return -1002;                                 /* no extensions were agreed */
    bool masked = b[1] & 0x80;
    if (masked != want_mask) return -1002;
    uint64_t len = b[1] & 0x7F; size_t hl = 2;
    if (len == 126) { if (n < 4) return 0; len = (uint64_t)b[2] << 8 | b[3]; hl = 4; }
    else if (len == 127) { if (n < 10) return 0; len = 0; for (int i = 0; i < 8; i++) len = len << 8 | b[2 + i]; hl = 10; }
    if (*op >= 8 && (len > 125 || !*fin)) return -1002;
    if (len > (uint64_t)max) return -1009;
    if (masked) hl += 4;
    if (n < hl + len) return 0;
    uint8_t *p = (uint8_t *)b + hl;
    if (masked) { const uint8_t *k = b + hl - 4; for (uint64_t i = 0; i < len; i++) p[i] ^= k[i & 3]; }
    *pl = p; *pn = (size_t)len; *used = hl + (size_t)len;
    return 1;
}
static void vow_ws_close_with(VowMB *out, int code, bool mask) {
    uint8_t cb[2] = { (uint8_t)(code >> 8), (uint8_t)code };
    vow_ws_frame(out, 8, cb, 2, mask);
}
/* the server side of a WebSocket: read frames, answer pings, queue whole messages */
static void vow_srv_ws_read(VowConn *c) {
    for (;;) {
        int op; bool fin; const uint8_t *pl; size_t pn, used;
        int r = vow_ws_parse((const uint8_t *)c->in.p, c->in.n, true, vow_srv.max_ws, &op, &fin, &pl, &pn, &used, NULL);
        if (r == 0) return;
        if (r < 0) { vow_ws_close_with(&c->out, -r, false); vow_srv_push(VE_WSCLOSE, c->id, NULL, 0); c->state = VC_CLOSING; return; }
        int bad = 0;
        if (op == 9) vow_ws_frame(&c->out, 10, pl, pn, false);         /* ping: pong */
        else if (op == 10) {}                                           /* pong */
        else if (op == 8) {                                             /* close: answer it, then go */
            int code = pn >= 2 ? (pl[0] << 8 | pl[1]) : 1000;
            vow_ws_close_with(&c->out, pn >= 2 ? code : 1000, false);
            vmb_drop(&c->in, used);
            vow_srv_push(VE_WSCLOSE, c->id, NULL, 0); c->state = VC_CLOSING; return;
        } else if (op == 1 || op == 2 || op == 0) {
            if ((op == 0) != (c->frag_op != 0)) bad = 1002;            /* continuation with nothing to continue, or a new message mid-way */
            else {
                if (op) c->frag_op = op;
                if (c->frag.n + pn > (size_t)vow_srv.max_ws) bad = 1009;
                else {
                    vmb_put(&c->frag, pl, pn);
                    if (fin) {
                        if (c->frag_op == 1 && !vow_utf8_ok((const uint8_t *)c->frag.p, c->frag.n)) bad = 1007;
                        else { vow_srv_push(VE_WSMSG, c->id, c->frag.p, c->frag.n); c->frag.n = 0; c->frag_op = 0; }
                    }
                }
            }
        } else bad = 1002;
        vmb_drop(&c->in, used);
        if (bad) { vow_ws_close_with(&c->out, bad, false); vow_srv_push(VE_WSCLOSE, c->id, NULL, 0); c->state = VC_CLOSING; return; }
    }
}

/* ---- the loop */
static int64_t vow_http_listen(int64_t port, const char *hosts, VOW_LOCP) {
    if (vow_srv.on) vow_panic("http_listen: this program already has a server; one per program", vf_, vl_);
    if (port < 0 || port > 65535) vow_panic("http_listen: port must be 0..65535", vf_, vl_);
    int64_t fd = vow_tcp_listen(port, hosts, vf_, vl_);
    if (fd < 0) return -1;
    vow_nonblock(fd);
    vow_srv.lfd = fd; vow_srv.handle = fd; vow_srv.on = true; vow_srv.next_id = 1;
    vow_srv.max_body = vow_env_i64("VOW_HTTP_MAX_BODY", 10 << 20, 0, (int64_t)1 << 40);
    vow_srv.max_conns = vow_env_i64("VOW_HTTP_MAX_CONNS", 4096, 1, 1000000);
    vow_srv.max_ws = vow_env_i64("VOW_WS_MAX_MESSAGE", 1 << 20, 125, (int64_t)1 << 32);
#ifndef _WIN32
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = vow_srv_on_signal;   /* no SA_RESTART: poll wakes */
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
#else
    SetConsoleCtrlHandler(vow_srv_on_ctrl, TRUE);
#endif
    return fd;
}
static VS_u8 vow_srv_copy(VowArena *a, const void *p, size_t n, VOW_LOCP) {
    VS_u8 o = vow_str_new(a, (int64_t)n, vf_, vl_); if (n) memcpy(o.ptr, p, n); return o;
}
static S_HttpEvent vow_srv_event(VowArena *a, int kind, int64_t id, const char *data, size_t dn, VOW_LOCP) {
    S_HttpEvent ev; memset(&ev, 0, sizeof ev); ev.ok = true;
    VS_u8 empty = vow_srv_copy(a, "", 0, vf_, vl_);
    ev.method = ev.path = ev.query = ev.headers = ev.body = ev.remote = empty;
    ev.id = id;
    VowConn *c = vow_srv_find(id);
    if (c) { ev.remote = vow_srv_copy(a, c->remote, strlen(c->remote), vf_, vl_); ev.path = vow_srv_copy(a, c->path, strlen(c->path), vf_, vl_); }
    if (kind == VE_REQ && c) {
        ev.kind = vow_lit("request");
        const char *b = c->in.p; size_t m = 0; while (b[m] != ' ') m++;
        ev.method = vow_srv_copy(a, b, m, vf_, vl_);
        const char *t = b + m + 1, *te = strchr(t, ' '), *qm = memchr(t, '?', (size_t)(te - t));
        if (qm) ev.query = vow_srv_copy(a, qm + 1, (size_t)(te - qm - 1), vf_, vl_);
        ev.headers = vow_srv_copy(a, b, c->head_len, vf_, vl_);
        ev.body = vow_srv_copy(a, c->body.p, c->body.n, vf_, vl_);
    } else if (kind == VE_WSMSG) { ev.kind = vow_lit("ws_message"); ev.method = vow_lit("WS"); ev.body = vow_srv_copy(a, data, dn, vf_, vl_); }
    else { ev.kind = vow_lit("ws_close"); ev.method = vow_lit("WS"); }
    return ev;
}
static int vow_job_take(VowArena *a, int64_t *id, VS_u8 *kind, VS_u8 *text, bool *ok, int64_t *code, VOW_LOCP);   /* vow_jobs.h */
static bool vow_jobs_waiting(void);
static int64_t vow_timer_take(int64_t *wait);   /* vow_desktop.h */
static S_HttpEvent vow_http_next(VowArena *a, int64_t srv, VOW_LOCP) {
    if (!vow_srv.on || srv != vow_srv.handle) vow_panic("http_next: not a server from http_listen", vf_, vl_);
    vow_flush();
    for (;;) {
        /* requests already buffered (pipelined, or left after a response) */
        for (size_t i = 0; i < vow_srv.n; i++) {
            VowConn *c = &vow_srv.c[i];
            if (c->id && c->state == VC_READ && c->in.n) {
                int r = vow_srv_parse(c);
                if (r == 1) { c->state = VC_APP; vow_srv_push(VE_REQ, c->id, NULL, 0); }
                else if (r > 1) vow_srv_error(c, r);
                else if (c->out.n) vow_srv_flush(c);                     /* 100 Continue */
            } else if (c->id && c->state == VC_WS && c->in.n) vow_srv_ws_read(c);
        }
        if (vow_srv.qn) {
            int kind = vow_srv.q[0].kind; int64_t id = vow_srv.q[0].id; char *d = vow_srv.q[0].data; size_t dn = vow_srv.q[0].n;
            memmove(vow_srv.q, vow_srv.q + 1, (vow_srv.qn - 1) * sizeof *vow_srv.q); vow_srv.qn--;
            S_HttpEvent ev = vow_srv_event(a, kind, id, d, dn, vf_, vl_);
            free(d);
            return ev;
        }
        int64_t now = vow_http_now_ms();
        bool busy = false;
        if (vow_srv_stop) {                                           /* graceful: finish what is in flight, then say so */
            if (vow_srv.lfd >= 0) { VOW_CLOSESOCK(vow_srv.lfd); vow_srv.lfd = -2; }
            for (size_t i = 0; i < vow_srv.n; i++) {
                VowConn *c = &vow_srv.c[i];
                if (!c->id) continue;
                if (c->state == VC_READ && !c->head_len) vow_srv_drop(c);
                else if (c->state == VC_WS) { vow_ws_close_with(&c->out, 1001, false); vow_srv_push(VE_WSCLOSE, c->id, NULL, 0); c->state = VC_CLOSING; vow_srv_flush(c); }
                else if (c->id) busy = true;
            }
            if (vow_ai_streams_open()) busy = true;                     /* a model is still answering someone */
            if (!busy && !vow_srv.qn) {
                S_HttpEvent ev; memset(&ev, 0, sizeof ev);
                VS_u8 e = vow_srv_copy(a, "", 0, vf_, vl_);
                ev.method = ev.path = ev.query = ev.headers = ev.body = ev.remote = e; ev.kind = vow_lit("shutdown");
                return ev;
            }
            if (vow_srv.qn) continue;
        }
        /* timeouts */
        for (size_t i = 0; i < vow_srv.n; i++) {
            VowConn *c = &vow_srv.c[i];
            if (!c->id) continue;
            if (c->out.n && now - c->out_since > 30000) { vow_srv_drop(c); continue; }   /* not reading what we send */
            if (c->state == VC_READ && c->in.n && c->first_byte && now - c->first_byte > 10000) { vow_srv_error(c, 408); continue; }
            if (c->state == VC_READ && !c->in.n && now - c->seen > 60000) { vow_srv_drop(c); continue; }
            if (c->state == VC_WS && now - c->seen > 30000 && !c->ws_ping_sent) { vow_ws_frame(&c->out, 9, "", 0, false); c->ws_ping_sent = true; vow_srv_flush(c); }
            else if (c->state == VC_WS && now - c->seen > 75000) { vow_srv_drop(c); }
        }
        if (vow_srv.qn) continue;
        {   /* model streams started with chat_stream arrive here too, so one loop serves people and models */
            int64_t sid; VS_u8 txt; int k = vow_ai_stream_ready(a, &sid, &txt, vf_, vl_);
            if (k) {
                S_HttpEvent ev; memset(&ev, 0, sizeof ev);
                VS_u8 e = vow_srv_copy(a, "", 0, vf_, vl_);
                ev.method = ev.path = ev.query = ev.headers = ev.remote = e;
                ev.kind = k == 1 ? vow_lit("model") : vow_lit("model_end"); ev.id = sid; ev.body = txt; ev.ok = true;
                return ev;
            }
        }
        {   /* and timers */
            int64_t tid = vow_timer_take(NULL);
            if (tid) {
                S_HttpEvent ev; memset(&ev, 0, sizeof ev);
                VS_u8 e = vow_srv_copy(a, "", 0, vf_, vl_);
                ev.method = ev.path = ev.query = ev.headers = ev.body = ev.remote = e;
                ev.kind = vow_lit("timer"); ev.id = tid; ev.ok = true;
                return ev;
            }
        }
        {   /* so do the results of ask_start, http_start, redirect_wait and the rest */
            S_HttpEvent ev; memset(&ev, 0, sizeof ev);
            if (vow_job_take(a, &ev.id, &ev.kind, &ev.body, &ev.ok, &ev.code, vf_, vl_)) {
                VS_u8 e = vow_srv_copy(a, "", 0, vf_, vl_);
                ev.method = ev.path = ev.query = ev.headers = ev.remote = e;
                return ev;
            }
        }
        /* wait for something to happen */
        size_t live = 0;
        for (size_t i = 0; i < vow_srv.n; i++) if (vow_srv.c[i].id) live++;
        struct pollfd *pf = (struct pollfd *)calloc(live + 1, sizeof *pf);
        VowConn **who = (VowConn **)calloc(live + 1, sizeof *who);
        size_t np = 0;
        if (vow_srv.lfd >= 0 && (int64_t)live < vow_srv.max_conns) { pf[np].fd = (int)vow_srv.lfd; pf[np].events = POLLIN; np++; }
        for (size_t i = 0; i < vow_srv.n; i++) {
            VowConn *c = &vow_srv.c[i];
            if (!c->id) continue;
            short ev = 0;
            if (c->state == VC_READ || c->state == VC_WS) ev |= POLLIN;
            if (c->out.n) ev |= POLLOUT;
            if (!ev) continue;
            pf[np].fd = (int)c->fd; pf[np].events = ev; who[np] = c; np++;
        }
        int64_t until = vow_ai_streams_open() || vow_jobs_waiting() ? 15 : 1000; vow_timer_take(&until);
        int wait_ms = (int)until, r = 0;
        if (np) r = VOW_POLL(pf, (unsigned long)np, wait_ms);
        else vow_sleep_ms(wait_ms, vf_, vl_);                         /* WSAPoll refuses an empty set */
        now = vow_http_now_ms();
        if (r > 0) {
            for (size_t k = 0; k < np; k++) {
                if (!pf[k].revents) continue;
                VowConn *c = who[k];
                if (!c) {                                             /* new connections */
                    for (int tries = 0; tries < 64; tries++) {
                        struct sockaddr_storage sa; socklen_t sl = sizeof sa;
                        int64_t fd = (int64_t)accept((int)vow_srv.lfd, (struct sockaddr *)&sa, &sl);
                        if (fd < 0) break;
                        vow_nonblock(fd);
                        size_t slot = vow_srv.n;
                        for (size_t j = 0; j < vow_srv.n; j++) if (!vow_srv.c[j].id) { slot = j; break; }
                        if (slot == vow_srv.n) {
                            if (vow_srv.n == vow_srv.cap) {
                                size_t nc = vow_srv.cap ? vow_srv.cap * 2 : 64;
                                VowConn *grown = (VowConn *)realloc(vow_srv.c, nc * sizeof *grown);
                                if (!grown) { VOW_CLOSESOCK(fd); break; }
                                /* who[] holds pointers into the old array: fix them */
                                for (size_t w = 0; w < np; w++) if (who[w]) who[w] = grown + (who[w] - vow_srv.c);
                                vow_srv.c = grown; vow_srv.cap = nc;
                            }
                            vow_srv.n++;
                        }
                        VowConn *nc2 = &vow_srv.c[slot]; memset(nc2, 0, sizeof *nc2);
                        nc2->id = vow_srv.next_id++; nc2->fd = fd; nc2->state = VC_READ; nc2->seen = now;
                        if (sa.ss_family == AF_INET) inet_ntop(AF_INET, &((struct sockaddr_in *)&sa)->sin_addr, nc2->remote, sizeof nc2->remote);
                        else if (sa.ss_family == AF_INET6) inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&sa)->sin6_addr, nc2->remote, sizeof nc2->remote);
                    }
                    continue;
                }
                if (!c->id) continue;
                if (pf[k].revents & POLLOUT) { vow_srv_flush(c); if (!c->id) continue; }
                if (pf[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                    char buf[16384];
                    ssize_t got = recv((int)c->fd, buf, sizeof buf, 0);
                    if (got > 0) {
                        if (c->state == VC_READ && !c->in.n) c->first_byte = now;
                        c->seen = now; c->ws_ping_sent = false;
                        vmb_put(&c->in, buf, (size_t)got);
                        if (c->state == VC_READ && c->in.n > (size_t)vow_srv.max_body + 65536) { vow_srv_error(c, 413); continue; }
                    } else if (got == 0 || !VOW_SOCK_AGAIN()) vow_srv_drop(c);
                }
            }
        }
        free(pf); free(who);
    }
}
static VowConn *vow_srv_answering(int64_t id) {
    VowConn *c = vow_srv_find(id);
    return c && c->state == VC_APP ? c : NULL;
}
static bool vow_http_respond(int64_t id, int64_t status, VowList *headers, VS_u8 body, VOW_LOCP) {
    if (status < 200 || status > 599) vow_panic("http_respond: status must be 200..599", vf_, vl_);
    VowConn *c = vow_srv_answering(id);
    if (!c) return false;
    bool no_body = status == 204 || status == 304;
    vow_srv_head(c, status, headers, no_body ? 0 : body.len, false);
    if (!c->head_req && !no_body) vmb_put(&c->out, body.ptr, (size_t)body.len);
    vow_srv_done(c);
    c->out_since = vow_http_now_ms();
    vow_srv_flush(c);
    return true;
}
static bool vow_http_stream_start(int64_t id, int64_t status, VowList *headers, VOW_LOCP) {
    if (status < 200 || status > 599 || status == 204 || status == 304) vow_panic("http_stream_start: status must be 200..599 with a body", vf_, vl_);
    VowConn *c = vow_srv_answering(id);
    if (!c) return false;
    vow_srv_head(c, status, headers, 0, true);
    c->state = VC_STREAM; c->out_since = vow_http_now_ms();
    vow_srv_flush(c);
    return true;
}
static bool vow_http_stream_send(int64_t id, VS_u8 chunk, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowConn *c = vow_srv_find(id);
    if (!c || c->state != VC_STREAM) return false;
    if (c->out.n > (8u << 20)) { vow_srv_drop(c); return false; }   /* the client is not keeping up */
    if (!chunk.len) return true;
    if (c->head_req) return true;
    if (c->chunked_out) vmb_printf(&c->out, "%llx\r\n", (unsigned long long)chunk.len);
    vmb_put(&c->out, chunk.ptr, (size_t)chunk.len);
    if (c->chunked_out) vmb_put(&c->out, "\r\n", 2);
    vow_srv_flush(c);
    return c->id != 0;
}
static bool vow_http_stream_end(int64_t id, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowConn *c = vow_srv_find(id);
    if (!c || c->state != VC_STREAM) return false;
    if (c->chunked_out && !c->head_req) vmb_put(&c->out, "0\r\n\r\n", 5);
    if (!c->chunked_out) c->keep = false;
    vow_srv_done(c);
    vow_srv_flush(c);
    return true;
}
/* the text for one server-sent event: each line of data gets its own "data: " */
static VS_u8 vow_sse_event(VowArena *a, VS_u8 data, VOW_LOCP) {
    VowMB m = {0};
    size_t s = 0, n = (size_t)data.len;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || data.ptr[i] == '\n') {
            size_t e = i; if (e > s && data.ptr[e-1] == '\r') e--;
            vmb_put(&m, "data: ", 6); vmb_put(&m, data.ptr + s, e - s); vmb_put(&m, "\n", 1);
            s = i + 1;
        }
    }
    vmb_put(&m, "\n", 1);
    VS_u8 o = vow_srv_copy(a, m.p, m.n, vf_, vl_); free(m.p); return o;
}
static bool vow_ws_accept(int64_t id, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowConn *c = vow_srv_answering(id);
    if (!c) return false;
    const char *h = c->in.p; size_t hl = c->head_len, vl;
    const char *v, *key = NULL; size_t kl = 0;
    bool ok = hl > 4 && memcmp(h, "GET ", 4) == 0 && !c->http10 &&
              (v = vow_find_hdr(h, hl, "Upgrade", &vl)) && vow_has_token(v, vl, "websocket") &&
              (v = vow_find_hdr(h, hl, "Connection", &vl)) && vow_has_token(v, vl, "upgrade") &&
              (v = vow_find_hdr(h, hl, "Sec-WebSocket-Version", &vl)) && vl == 2 && memcmp(v, "13", 2) == 0 &&
              (key = vow_find_hdr(h, hl, "Sec-WebSocket-Key", &kl)) && kl == 24;
    if (!ok) {
        VS_u8 b = vow_lit("expected a WebSocket upgrade");
        c->keep = false; vow_srv_head(c, 400, NULL, b.len, false); vmb_put(&c->out, b.ptr, (size_t)b.len);
        vow_srv_done(c); vow_srv_flush(c);
        return false;
    }
    char acc[32]; vow_ws_accept_key(key, kl, acc);
    vmb_printf(&c->out, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
    vmb_drop(&c->in, c->used); c->used = 0; c->head_len = 0; c->body.n = 0;
    c->state = VC_WS; c->frag_op = 0; c->seen = vow_http_now_ms();
    vow_srv_flush(c);
    return c->id != 0;
}

/* ---- WebSocket client: ws:// and wss://, checked against the function's Net allow-list.
   POSIX: libcurl connects (TCP and TLS) and Vow does the WebSocket protocol on top; Windows: WinHTTP. */
#define VOW_WSC_BASE ((int64_t)1 << 40)
#ifdef _WIN32
/* WinHTTP's WebSocket receive ignores timeouts, so a thread receives and ws_next waits on it with a deadline */
typedef struct {
    HINTERNET ws; pthread_t th; pthread_mutex_t mu; pthread_cond_t cv;
    VowMB q;                       /* complete messages: 4-byte length, then the bytes */
    bool closed;
    void (*tell)(void *); void *tell_ctx;   /* ws_to_page: called after each message and at the end */
} VowWscRx;
static void *vow_wsc_rx_main(void *p) {
    VowWscRx *r = (VowWscRx *)p; VowMB frag = {0}; char buf[16384];
    for (;;) {
        DWORD got = 0; WINHTTP_WEB_SOCKET_BUFFER_TYPE bt;
        DWORD rc = WinHttpWebSocketReceive(r->ws, buf, sizeof buf, &got, &bt);
        if (rc == ERROR_WINHTTP_TIMEOUT) continue;
        if (rc || bt == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE || frag.n + got > (8u << 20)) break;
        vmb_put(&frag, buf, got);
        if (bt == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || bt == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
            uint32_t n = (uint32_t)frag.n;
            pthread_mutex_lock(&r->mu);
            vmb_put(&r->q, &n, 4); vmb_put(&r->q, frag.p, frag.n);
            pthread_cond_broadcast(&r->cv);
            void (*tell)(void *) = r->tell; pthread_mutex_unlock(&r->mu);
            if (tell) tell(r->tell_ctx);
            frag.n = 0;
        }
    }
    vmb_free(&frag);
    pthread_mutex_lock(&r->mu); r->closed = true; pthread_cond_broadcast(&r->cv);
    void (*tell)(void *) = r->tell; pthread_mutex_unlock(&r->mu);
    if (tell) tell(r->tell_ctx);
    return NULL;
}
#endif
typedef struct {
    int64_t id; bool open; VowMB in, frag; int frag_op;
    int code; char why[124];       /* why it ended, once it has: the other side's close code and reason, or 1006 */
#ifdef _WIN32
    HINTERNET ses, con, req, ws; VowWscRx *rx;
#else
    VowCurl *cu; int64_t sock;
#endif
} VowWsc;
static VowWsc *vow_wsc; static size_t vow_wsc_n;
static VowWsc *vow_wsc_find(int64_t id) {
    for (size_t i = 0; i < vow_wsc_n; i++) if (vow_wsc[i].id == id && vow_wsc[i].open) return &vow_wsc[i];
    return NULL;
}
static S_HttpEvent vow_wsc_event(VowArena *a, const char *kind, int64_t id, const void *d, size_t n, VOW_LOCP) {
    S_HttpEvent ev; memset(&ev, 0, sizeof ev);
    VS_u8 e = vow_srv_copy(a, "", 0, vf_, vl_);
    ev.method = ev.path = ev.query = ev.headers = ev.body = ev.remote = e;
    ev.kind = (VS_u8){ (uint8_t *)kind, (int64_t)strlen(kind) }; ev.id = id; ev.method = vow_lit("WS");
    if (n) ev.body = vow_srv_copy(a, d, n, vf_, vl_);
    return ev;
}
/* ws://h/p -> http://h/p for the allow-list and the connection */
static bool vow_ws_as_http(VS_u8 url, char *out, size_t cap) {
    const char *u = (const char *)url.ptr; size_t n = (size_t)url.len;
    if (n > 5 && strncmp(u, "ws://", 5) == 0) return (size_t)snprintf(out, cap, "http://%.*s", (int)(n - 5), u + 5) < cap;
    if (n > 6 && strncmp(u, "wss://", 6) == 0) return (size_t)snprintf(out, cap, "https://%.*s", (int)(n - 6), u + 6) < cap;
    return false;
}
#ifndef _WIN32
enum { VC_CONNECT_ONLY = 141, VC_INFO_ACTIVESOCKET = 0x500000 + 44 };
static int (*vow_cu_send)(VowCurl *, const void *, size_t, size_t *);
static int (*vow_cu_recv)(VowCurl *, void *, size_t, size_t *);
static bool vow_wsc_write(VowWsc *w, const void *p, size_t n) {
    const char *q = (const char *)p;
    while (n) {
        size_t sent = 0; int rc = vow_cu_send(w->cu, q, n, &sent);
        if (rc == 81) { struct pollfd pf = { (int)w->sock, POLLOUT, 0 }; if (poll(&pf, 1, 10000) <= 0) return false; continue; }
        if (rc) return false;
        q += sent; n -= sent;
    }
    return true;
}
/* read what is there, waiting up to ms; false when the connection is gone */
static bool vow_wsc_fill(VowWsc *w, int ms) {
    char buf[16384]; size_t got = 0;
    int rc = vow_cu_recv(w->cu, buf, sizeof buf, &got);
    if (rc == 81) {
        struct pollfd pf = { (int)w->sock, POLLIN, 0 };
        int r = poll(&pf, 1, ms);
        if (r <= 0) return r == 0 || errno == EINTR;
        rc = vow_cu_recv(w->cu, buf, sizeof buf, &got);
        if (rc == 81) return true;
    }
    if (rc || got == 0) return false;
    vmb_put(&w->in, buf, got);
    return true;
}
#endif
/* open a WebSocket to hu (its http:// or https:// form), sending header ("Name: value" lines, \r\n between them) if not
   NULL. A server that answers with a redirect is not followed: the new place is not one the program named. */
static bool vow_wsc_open(const char *hu, const char *header, VowWsc *wp) {
    VowWsc w; memset(&w, 0, sizeof w);
    const char *p = strstr(hu, "://") + 3;
    const char *slash = strchr(p, '/');
    char hostport[300]; size_t hpl = slash ? (size_t)(slash - p) : strlen(p);
    if (hpl >= sizeof hostport) return false;
    memcpy(hostport, p, hpl); hostport[hpl] = 0;
    const char *path = slash ? slash : "/";
#ifdef _WIN32
    URL_COMPONENTS uc; memset(&uc, 0, sizeof uc); uc.dwStructSize = sizeof uc;
    wchar_t whost[300], wpath[4096], wextra[4096], wurl[4096], *whdr = NULL;
    MultiByteToWideChar(CP_UTF8, 0, hu, -1, wurl, 4096);
    uc.lpszHostName = whost; uc.dwHostNameLength = 300; uc.lpszUrlPath = wpath; uc.dwUrlPathLength = 4096;
    uc.lpszExtraInfo = wextra; uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc) || wcslen(wpath) + wcslen(wextra) >= 4096) return false;
    wcscat(wpath, wextra);                                   /* the query: ?model=... */
    w.ses = WinHttpOpen(L"vow", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!w.ses) return false;
    WinHttpSetTimeouts(w.ses, 10000, 10000, 10000, 0);
    w.con = WinHttpConnect(w.ses, whost, uc.nPort, 0);
    w.req = w.con ? WinHttpOpenRequest(w.con, L"GET", wpath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : NULL;
    DWORD noredir = WINHTTP_DISABLE_REDIRECTS;
    if (header) {
        int hn = MultiByteToWideChar(CP_UTF8, 0, header, -1, NULL, 0);
        whdr = (wchar_t *)calloc((size_t)hn + 1, sizeof *whdr);
        if (whdr) MultiByteToWideChar(CP_UTF8, 0, header, -1, whdr, hn);
    }
    bool sent = w.req && (whdr || !header) && WinHttpSetOption(w.req, WINHTTP_OPTION_DISABLE_FEATURE, &noredir, sizeof noredir) &&
                WinHttpSetOption(w.req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0) &&
                WinHttpSendRequest(w.req, whdr ? whdr : WINHTTP_NO_ADDITIONAL_HEADERS, whdr ? (DWORD)-1L : 0, NULL, 0, 0, 0) &&
                WinHttpReceiveResponse(w.req, NULL);
    if (whdr) { SecureZeroMemory(whdr, wcslen(whdr) * sizeof *whdr); free(whdr); }
    if (!sent) {
        if (w.req) WinHttpCloseHandle(w.req); if (w.con) WinHttpCloseHandle(w.con); WinHttpCloseHandle(w.ses); return false;
    }
    w.ws = WinHttpWebSocketCompleteUpgrade(w.req, 0);
    WinHttpCloseHandle(w.req); w.req = NULL;
    if (!w.ws) { WinHttpCloseHandle(w.con); WinHttpCloseHandle(w.ses); return false; }
    DWORD forever = 0; WinHttpSetOption(w.ws, WINHTTP_OPTION_RECEIVE_TIMEOUT, &forever, sizeof forever);
    w.rx = (VowWscRx *)calloc(1, sizeof *w.rx);
    if (!w.rx) { WinHttpCloseHandle(w.ws); WinHttpCloseHandle(w.con); WinHttpCloseHandle(w.ses); return false; }
    w.rx->ws = w.ws; pthread_mutex_init(&w.rx->mu, NULL); pthread_cond_init(&w.rx->cv, NULL);
    if (pthread_create(&w.rx->th, NULL, vow_wsc_rx_main, w.rx) != 0) {
        free(w.rx); WinHttpCloseHandle(w.ws); WinHttpCloseHandle(w.con); WinHttpCloseHandle(w.ses); return false;
    }
    (void)path;
#else
    if (vow_curl_load()) return false;
    if (!vow_cu_send) {
        *(void **)(&vow_cu_send) = dlsym(vow_cu.h, "curl_easy_send");
        *(void **)(&vow_cu_recv) = dlsym(vow_cu.h, "curl_easy_recv");
        if (!vow_cu_send || !vow_cu_recv) return false;
    }
    w.cu = vow_cu.init();
    if (!w.cu) return false;
    char base[400]; snprintf(base, sizeof base, "%.*s%s/", (int)(p - hu), hu, hostport);
    vow_cu.setopt(w.cu, VC_URL, base);
    vow_cu.setopt(w.cu, VC_PROTOCOLS, 3L);
    vow_cu.setopt(w.cu, VC_CONNECT_ONLY, 1L);
    vow_cu.setopt(w.cu, 84 /* CURLOPT_HTTP_VERSION */, 2L /* 1.1: the upgrade is an HTTP/1.1 thing, so ALPN must not pick h2 */);
    vow_cu.setopt(w.cu, VC_CONNECTTIMEOUT, 10L);
    vow_cu.setopt(w.cu, VC_NOSIGNAL, 1L);
    int sock = -1;                                 /* curl_socket_t */
    if (vow_cu.perform(w.cu) || vow_cu.getinfo(w.cu, VC_INFO_ACTIVESOCKET, &sock) || sock < 0) { vow_cu.cleanup(w.cu); return false; }
    w.sock = sock;
    uint8_t rk[16]; char key[32]; vow_os_random(rk, 16, "ws", 0); vow_b64_raw(rk, 16, key);
    VowMB rq = {0};
    vmb_printf(&rq, "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                    "Sec-WebSocket-Version: 13\r\nUser-Agent: vow\r\n%s%s\r\n", path, hostport, key, header ? header : "", header ? "\r\n" : "");
    bool ok = vow_wsc_write(&w, rq.p, rq.n); vmb_free(&rq);
    int64_t until = vow_http_now_ms() + 10000;
    const char *end = NULL;
    while (ok && !end && vow_http_now_ms() < until) {
        ok = vow_wsc_fill(&w, 500);
        for (size_t i = 3; i < w.in.n; i++) if (!memcmp(w.in.p + i - 3, "\r\n\r\n", 4)) { end = w.in.p + i + 1; break; }
        if (w.in.n > 16384) ok = false;
    }
    char want[32]; vow_ws_accept_key(key, strlen(key), want);
    size_t vl; const char *acc = end ? vow_find_hdr(w.in.p, (size_t)(end - w.in.p), "Sec-WebSocket-Accept", &vl) : NULL;
    if (!ok || !end || w.in.n < 12 || memcmp(w.in.p, "HTTP/1.1 101", 12) != 0 || !acc || vl != strlen(want) || memcmp(acc, want, vl) != 0) {
        vow_cu.cleanup(w.cu); vmb_free(&w.in); return false;
    }
    vmb_drop(&w.in, (size_t)(end - w.in.p));
#endif
    w.open = true;
    *wp = w;
    return true;
}
/* headers: "Name: value" lines as http_request takes them, or NULL. Stand-ins from secret() in the URL and the headers are
   filled in for the URL's own host only. The handshake's own headers are not the caller's to set. */
static int64_t vow_ws_connect_with(VS_u8 url, VowList *headers, const char *hosts, VOW_LOCP) {
    char hu[4096];
    if (!vow_ws_as_http(url, hu, sizeof hu)) vow_panic("ws_connect: the URL must start with ws:// or wss://", vf_, vl_);
    vow_check_host(hu, strlen(hu), hosts, vf_, vl_);
    char host[512]; vow_secret_url_host(hu, host, sizeof host);
    VowMB h = {0};
    for (int64_t i = 0; headers && i < headers->len; i++) {
        VS_u8 v = ((VS_u8 *)headers->ptr)[i];
        if (memchr(v.ptr, '\n', (size_t)v.len) || memchr(v.ptr, '\r', (size_t)v.len) || memchr(v.ptr, 0, (size_t)v.len))
            vow_panic("ws_connect_with: a header may not contain a line break", vf_, vl_);
        const uint8_t *colon = (const uint8_t *)memchr(v.ptr, ':', (size_t)v.len);
        if (!colon || colon == v.ptr) vow_panic("ws_connect_with: a header looks like \"Name: value\"", vf_, vl_);
        static const char *own[] = { "Host", "Upgrade", "Connection", "Content-Length", "Transfer-Encoding", "Sec-WebSocket-Key",
                                     "Sec-WebSocket-Version", "Sec-WebSocket-Accept", "Sec-WebSocket-Extensions", "Sec-WebSocket-Protocol" };
        size_t nl = (size_t)(colon - v.ptr);
        while (nl && (v.ptr[nl - 1] == ' ' || v.ptr[nl - 1] == '\t')) nl--;
        for (size_t k = 0; k < sizeof own / sizeof *own; k++) if (nl == strlen(own[k]) && !strncasecmp((const char *)v.ptr, own[k], nl)) {
            char m[160]; snprintf(m, sizeof m, "ws_connect_with: %s belongs to the WebSocket handshake and is not yours to set", own[k]);
            vow_panic(m, vf_, vl_);
        }
        char *line = (char *)malloc((size_t)v.len + 1); memcpy(line, v.ptr, (size_t)v.len); line[v.len] = 0;
        size_t en = (size_t)v.len; char *e = vow_http_secret_header(line, host, &en, vf_, vl_);
        if (h.n) vmb_str(&h, "\r\n");
        vmb_put(&h, e ? e : line, en);
        if (e) vow_secret_free(e, en);
        free(line);
    }
    vmb_put(&h, "", 1);                                      /* ends the text */
    size_t un = 0; char *su = vow_secret_expand((const uint8_t *)hu, strlen(hu), host, VOW_SECRET_URL, &un, vf_, vl_);
    for (const char *u = su ? su : hu; *u; u++) if ((uint8_t)*u <= ' ' || *u == 127)      /* it goes on the request line */
        vow_panic("ws_connect: a URL may not contain spaces or line breaks (url_encode a value first)", vf_, vl_);
#ifdef VOW_IOS
    bool ok = false; VowWsc w;                               /* not on iOS yet: ws_connect says it could not connect */
    (void)w;
#else
    VowWsc w; bool ok = un < 4096 && vow_wsc_open(su ? su : hu, h.n > 1 ? h.p : NULL, &w);
#endif
    if (su) vow_secret_free(su, un);
    { volatile char *z = h.p; for (size_t i = 0; i < h.n; i++) z[i] = 0; }
    vmb_free(&h);
    if (!ok) return -1;
    w.id = VOW_WSC_BASE + (int64_t)vow_wsc_n + 1;
    vow_wsc = (VowWsc *)realloc(vow_wsc, (vow_wsc_n + 1) * sizeof *vow_wsc);
    vow_wsc[vow_wsc_n++] = w;
    return w.id;
}
static int64_t vow_ws_connect(VS_u8 url, const char *hosts, VOW_LOCP) { return vow_ws_connect_with(url, NULL, hosts, vf_, vl_); }
static void vow_wsc_shut(VowWsc *w) {
#ifdef _WIN32
    WinHttpWebSocketShutdown(w->ws, 1000, NULL, 0);       /* say goodbye without waiting for the reply */
    WinHttpCloseHandle(w->ws);                            /* ends the receive the thread is waiting in */
    pthread_join(w->rx->th, NULL);
    pthread_mutex_destroy(&w->rx->mu); pthread_cond_destroy(&w->rx->cv); vmb_free(&w->rx->q); free(w->rx); w->rx = NULL;
    WinHttpCloseHandle(w->con); WinHttpCloseHandle(w->ses);
#else
    vow_cu.cleanup(w->cu);
#endif
    vmb_free(&w->in); vmb_free(&w->frag); w->open = false;
}
/* the next whole message into msg (replacing what it held), waiting up to ms: 1 a message, 0 none yet,
   -1 the connection has ended (and is shut) */
static int vow_wsc_recv(VowWsc *w, int64_t ms, VowMB *msg) {
    if (ms < 0) ms = 0;
#ifdef _WIN32
    VowWscRx *r = w->rx;
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (time_t)(ms / 1000); until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&r->mu);
    while (!r->q.n && !r->closed && pthread_cond_timedwait(&r->cv, &r->mu, &until) == 0) {}
    if (r->q.n) {
        uint32_t n; memcpy(&n, r->q.p, 4);
        msg->n = 0; vmb_put(msg, r->q.p + 4, n);
        memmove(r->q.p, r->q.p + 4 + n, r->q.n - 4 - n); r->q.n -= 4 + (size_t)n;
        pthread_mutex_unlock(&r->mu); return 1;
    }
    bool closed = r->closed;
    pthread_mutex_unlock(&r->mu);
    if (closed) {
        USHORT code = 0; DWORD got = 0;
        w->code = 1006;
        if (WinHttpWebSocketQueryCloseStatus(w->ws, &code, w->why, sizeof w->why - 1, &got) == 0 && code) { w->code = code; w->why[got] = 0; }
        vow_wsc_shut(w); return -1;
    }
    return 0;
#else
    int64_t until = vow_http_now_ms() + ms;
    for (;;) {
        int op; bool fin; const uint8_t *pl; size_t pn, used;
        int r = vow_ws_parse((const uint8_t *)w->in.p, w->in.n, false, 8 << 20, &op, &fin, &pl, &pn, &used, NULL);
        w->code = 1006;
        if (r == 1 && op < 8 && w->frag.n + pn > (8u << 20)) r = -1009;                  /* many pieces, one message too long */
        if (r < 0) { w->code = -r; VowMB o = {0}; vow_ws_close_with(&o, -r, true); vow_wsc_write(w, o.p, o.n); vmb_free(&o);
                     vow_wsc_shut(w); return -1; }
        if (r == 1) {
            VowMB o = {0};
            if (op == 9) { vow_ws_frame(&o, 10, pl, pn, true); vow_wsc_write(w, o.p, o.n); }
            else if (op == 8) { w->code = pn >= 2 ? pl[0] << 8 | pl[1] : 1005;
                                if (pn > 2) { memcpy(w->why, pl + 2, pn - 2); w->why[pn - 2] = 0; }
                                vow_ws_close_with(&o, 1000, true); vow_wsc_write(w, o.p, o.n); vmb_free(&o);
                                vow_wsc_shut(w); return -1; }
            else if (op == 0 || op == 1 || op == 2) {
                if (op) w->frag_op = op;
                vmb_put(&w->frag, pl, pn);
                if (fin) {
                    vmb_drop(&w->in, used); vmb_free(&o);
                    msg->n = 0; vmb_put(msg, w->frag.p, w->frag.n);
                    w->frag.n = 0; w->frag_op = 0; return 1;
                }
            }
            vmb_free(&o);
            vmb_drop(&w->in, used);
            continue;
        }
        int64_t left = until - vow_http_now_ms();
        if (left <= 0) return 0;
        if (!vow_wsc_fill(w, (int)(left > 1000 ? 1000 : left))) { vow_wsc_shut(w); return -1; }
    }
#endif
}
/* send one text message */
static bool vow_wsc_send(VowWsc *w, const void *p, size_t n) {
#ifdef _WIN32
    return WinHttpWebSocketSend(w->ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)p, (DWORD)n) == 0;
#else
    VowMB o = {0}; vow_ws_frame(&o, 1, p, n, true);
    bool ok = vow_wsc_write(w, o.p, o.n); vmb_free(&o); return ok;
#endif
}
/* say goodbye and close */
static void vow_wsc_close(VowWsc *w) {
#ifndef _WIN32
    VowMB o = {0}; vow_ws_close_with(&o, 1000, true); vow_wsc_write(w, o.p, o.n); vmb_free(&o);
#endif
    vow_wsc_shut(w);
}
#ifdef VOW_APP
static char *vow_pws_text(const char *s) { size_t n = strlen(s) + 1; char *t = (char *)malloc(n); if (t) memcpy(t, s, n); return t; }
#include "vow_page_ws.h"
#else
/* there is no page to use it (vowc run without --app, --mcp, a test) */
static int64_t vow_ws_to_page(int64_t id, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowWsc *w = vow_wsc_find(id);
    if (w) vow_wsc_close(w);
    return -1;
}
#endif
/* the next message from a WebSocket you connected to: kind "ws_message", "ws_close", or "timeout" after ms */
static S_HttpEvent vow_ws_next(VowArena *a, int64_t id, int64_t ms, VOW_LOCP) {
#ifdef VOW_APP
    if (vow_pws_has(id)) vow_panic("ws_next: this WebSocket is the page's now (ws_to_page); its messages go to vowSocket there", vf_, vl_);
#endif
    VowWsc *w = vow_wsc_find(id);
    if (!w) return vow_wsc_event(a, "ws_close", id, NULL, 0, vf_, vl_);
    vow_flush();
    VowMB msg = {0};
    int r = vow_wsc_recv(w, ms, &msg);
    S_HttpEvent ev = vow_wsc_event(a, r > 0 ? "ws_message" : r < 0 ? "ws_close" : "timeout", id, msg.p, r > 0 ? msg.n : 0, vf_, vl_);
    vmb_free(&msg);
    return ev;
}
static bool vow_ws_send(int64_t id, VS_u8 text, VOW_LOCP) {
    (void)vf_; (void)vl_;
    if (id >= VOW_WSC_BASE) {
#ifdef VOW_APP
        if (vow_pws_has(id)) return vow_pws_send(id, text.ptr, (size_t)text.len);
#endif
        VowWsc *w = vow_wsc_find(id);
        return w && vow_wsc_send(w, text.ptr, (size_t)text.len);
    }
    VowConn *c = vow_srv_find(id);
    if (!c || c->state != VC_WS) return false;
    if (c->out.n > (8u << 20)) { vow_srv_drop(c); return false; }
    vow_ws_frame(&c->out, 1, text.ptr, (size_t)text.len, false);
    if (!c->out_since || !c->out.n) c->out_since = vow_http_now_ms();
    vow_srv_flush(c);
    return c->id != 0;
}
static void vow_ws_close(int64_t id, VOW_LOCP) {
    (void)vf_; (void)vl_;
    if (id >= VOW_WSC_BASE) {
#ifdef VOW_APP
        if (vow_pws_close(id)) return;
#endif
        VowWsc *w = vow_wsc_find(id);
        if (w) vow_wsc_close(w);
        return;
    }
    VowConn *c = vow_srv_find(id);
    if (!c || c->state != VC_WS) return;
    vow_ws_close_with(&c->out, 1000, false);
    c->state = VC_CLOSING;            /* no ws_close event: the program closed it */
    vow_srv_flush(c);
}
#endif
