/* vow_app_common.h - what the Linux and Windows app shells share (vow_app_linux.c, vow_app_win.c).
 *
 * The page's files (embedded in the program by vowc build --app, or read from ui/ by vowc run --app), the
 * Content Security Policy, the one Vow thread every page call runs on, and the camera's newest frame.
 * The macOS shell (vow_app_mac.m) does the same with Apple's own classes. Included by one shell file only.
 */
#ifndef VOW_APP_COMMON_H
#define VOW_APP_COMMON_H
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* from the program vowc generated: each page call goes to vow_app_request, which answers through done (on any
   thread, now or later: an app with fn main answers when its loop does) */
typedef void (*VowAppDone)(void *ctx, bool ok, char *out, size_t n);
void vow_app_request(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done);
/* a message named _ws/...: the page's own sockets (vow_page_ws.h), answered past the queue of calls */
void vow_app_socket(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done);
typedef struct { const char *path; const unsigned char *data; unsigned long len; } VowAppFile;
extern const char vow_app_js[];          /* window.vow: one function per pub fn */
extern const char vow_app_ui[];          /* the ui/ folder on disk, read when no files are embedded (vowc run) */
extern const bool vow_app_debug;         /* debug build: inspector, probe, console */
extern const VowAppFile vow_app_files[]; /* ui/, embedded by vowc build */
extern const unsigned long vow_app_nfiles;
extern const unsigned char vow_app_icon[];
extern const unsigned long vow_app_icon_len;
extern const char vow_app_host[];        /* page uses Net("host"): that host (with any path), or "" */
extern const char vow_app_connect[];     /* the same as CSP sources: "https://host wss://host", or "" */
extern const bool vow_app_mic, vow_app_cam, vow_app_screen;     /* page uses Microphone, Camera, Screen */
extern const bool vow_app_rtc;           /* page uses WebRTC: calls to any address, and then no sealed frame */
bool vow_app_media_ok(bool own_page, bool audio, bool video);   /* the one decision, in vow_mcp.h */
bool vow_app_screen_ok(bool own_page);

#define VOW_APP_NO_SIDE "a second page (page \"call.html\" uses ...) opens on macOS only for now"

/* ---------- the shell provides ---------- */
typedef void (*VowUiFn)(void *arg);
static void vow_app_post_ui(VowUiFn fn, void *arg);     /* run fn(arg) soon on the window's thread */

/* ---------- the page ---------- */
/* A request for https on page uses Net's host, which goes to the network as itself (Windows answers every other
   request in the process). The same match as the CSP's: a host alone allows any path, a path that one path or,
   ending in /, what is under it. */
static inline bool vow_app_to_host(const char *uri) {
    size_t n = strlen(vow_app_host);
    if (!n || strncmp(uri, "https://", 8) || strncmp(uri + 8, vow_app_host, n)) return false;
    char c = uri[8 + n];
    bool path = strchr(vow_app_host, '/') != NULL;
    return c == 0 || c == '?' || c == '#' || (!path && c == '/') || vow_app_host[n - 1] == '/';
}

#include "vow_app_sealed.h"
static char *vow_app_csp(const char *self) {   /* the app's own origin, and the host page uses Net names */
    const char *at = !strcmp(self, "vow:") ? "vow://app" : self;            /* a frame's source is a whole address */
    size_t n = 8 * strlen(self) + strlen(vow_app_connect) + 440;
    char *csp = (char *)malloc(n);
    if (!csp) { fprintf(stderr, "vow: out of memory\n"); exit(1); }
    snprintf(csp, n, "default-src %s; script-src %s 'unsafe-inline'; style-src %s 'unsafe-inline'; "
             "img-src %s data: blob:; media-src %s blob: mediastream:; font-src %s data:; connect-src %s%s%s; worker-src %s blob:; "
             "frame-src %s%s; object-src 'none'", self, self, self, self, self, self, self,
             vow_app_connect[0] ? " " : "", vow_app_connect, self, vow_app_rtc ? "'none'" : at, vow_app_rtc ? "" : VOW_APP_SEALED_PATH);
    return csp;
}


static const char *vow_app_mime(const char *path) {
    static const char *m[][2] = {{"html", "text/html"}, {"htm", "text/html"}, {"css", "text/css"}, {"js", "text/javascript"},
        {"mjs", "text/javascript"}, {"json", "application/json"}, {"svg", "image/svg+xml"}, {"png", "image/png"},
        {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"}, {"ico", "image/x-icon"},
        {"woff", "font/woff"}, {"woff2", "font/woff2"}, {"ttf", "font/ttf"}, {"otf", "font/otf"}, {"wasm", "application/wasm"},
        {"mp4", "video/mp4"}, {"webm", "video/webm"}, {"mp3", "audio/mpeg"}, {"wav", "audio/wav"}, {"txt", "text/plain"}};
    const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
    if (!dot || (slash && dot < slash)) return "application/octet-stream";
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
        const char *a = dot + 1, *b = m[i][0];
        while (*a && *b && (*a | 32) == *b) { a++; b++; }
        if (!*a && !*b) return m[i][1];
    }
    return "application/octet-stream";
}

static int vow_app_hex(char c) {
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

/* The URL path ("/css/a.css?x=1") as a file in ui/ ("css/a.css"), or false if it could climb out of ui/. */
static bool vow_app_clean_path(const char *url_path, char *out, size_t n) {
    size_t o = 0;
    const char *p = url_path;
    if (*p != '/') return false;
    p++;
    for (; *p && *p != '?' && *p != '#'; p++) {
        char c = *p;
        if (c == '%') {
            int h = vow_app_hex(p[1]), l = h < 0 ? -1 : vow_app_hex(p[2]);
            if (l < 0) return false;
            c = (char)(h * 16 + l);
            p += 2;
        }
        if (c == 0 || c == '\\' || c == ':' || o + 1 >= n) return false;
        out[o++] = c;
    }
    out[o] = 0;
    if (o == 0 || out[o - 1] == '/') {
        if (o + 11 >= n) return false;
        strcpy(out + o, "index.html");
    }
    for (const char *s = out; *s;) {                    /* no "..", no "." and no empty part */
        const char *e = strchr(s, '/');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        if (len == 0 || (len == 1 && s[0] == '.') || (len == 2 && s[0] == '.' && s[1] == '.')) return false;
        s += len + (e ? 1 : 0);
    }
    return true;
}

/* The file's bytes (malloc'd) or NULL if ui/ has no such file. */
static unsigned char *vow_app_read(const char *rel, size_t *len) {
    if (vow_app_nfiles) {
        for (unsigned long i = 0; i < vow_app_nfiles; i++)
            if (!strcmp(vow_app_files[i].path, rel)) {
                unsigned char *d = (unsigned char *)malloc(vow_app_files[i].len + 1);
                if (d) memcpy(d, vow_app_files[i].data, vow_app_files[i].len);
                *len = vow_app_files[i].len;
                return d;
            }
        return NULL;
    }
    char full[4096];
    snprintf(full, sizeof full, "%s/%s", vow_app_ui, rel);
    FILE *f = fopen(full, "rb");
    if (!f) return NULL;
    unsigned char *d = NULL;
    size_t cap = 0, n = 0, got;
    do {
        if (n + 65536 > cap) {
            unsigned char *g = (unsigned char *)realloc(d, cap = (cap ? cap * 2 : 65536) + 65536);
            if (!g) { free(d); fclose(f); return NULL; }
            d = g;
        }
        got = fread(d + n, 1, cap - n, f);
        n += got;
    } while (got > 0);
    fclose(f);
    *len = n;
    return d;
}

/* "/_vow/camera/frame?after=N": the long-poll for camera frames */
static bool vow_app_is_frame(const char *url_path, uint64_t *after) {
    const char *k = "/_vow/camera/frame";
    size_t kl = strlen(k);
    if (strncmp(url_path, k, kl) || (url_path[kl] && url_path[kl] != '?')) return false;
    const char *a = strstr(url_path, "after=");
    *after = a ? strtoull(a + 6, NULL, 10) : 0;
    return true;
}

/* ---------- the Vow thread: page calls start here, one at a time, so the window never waits ---------- */
typedef struct VowCall {
    char *name, *args;
    size_t nl, al;
    bool ok;
    char *out;
    size_t outl;
    void *ctx;                                           /* the shell's: whom to answer */
    void (*done)(struct VowCall *c);                     /* on the window's thread; frees what it took */
    struct VowCall *next;
} VowCall;
static pthread_mutex_t vow_q_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t vow_q_cv = PTHREAD_COND_INITIALIZER;
static VowCall *vow_q_head, *vow_q_tail;

static void vow_app_call_done(void *arg) { VowCall *c = (VowCall *)arg; c->done(c); }
static void vow_app_answered(void *ctx, bool ok, char *out, size_t n) {
    VowCall *c = (VowCall *)ctx;
    c->ok = ok; c->out = out; c->outl = n;
    if (!c->out) { c->ok = false; c->out = strdup("out of memory"); c->outl = c->out ? strlen(c->out) : 0; }
    vow_app_post_ui(vow_app_call_done, c);
}

static void *vow_app_worker(void *unused) {
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&vow_q_mu);
        while (!vow_q_head) pthread_cond_wait(&vow_q_cv, &vow_q_mu);
        VowCall *c = vow_q_head;
        vow_q_head = c->next;
        if (!vow_q_head) vow_q_tail = NULL;
        pthread_mutex_unlock(&vow_q_mu);
        vow_app_request(c->name, c->nl, c->args, c->al, c, vow_app_answered);
    }
    return NULL;
}

static void vow_app_worker_start(void) {
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64u << 20);           /* Vow code may recurse deeply */
    pthread_create(&t, &at, vow_app_worker, NULL);
    pthread_detach(t);
}

/* takes name and args (malloc'd) */
static void vow_app_call(char *name, size_t nl, char *args, size_t al, void *ctx, void (*done)(VowCall *)) {
    VowCall *c = (VowCall *)calloc(1, sizeof *c);
    if (!c) { free(name); free(args); return; }
    c->name = name; c->nl = nl; c->args = args; c->al = al; c->ctx = ctx; c->done = done;
    if (nl > 4 && !memcmp(name, "_ws/", 4)) { vow_app_socket(name, nl, args, al, c, vow_app_answered); return; }
    if (nl > 6 && !memcmp(name, "_page/", 6)) { vow_app_answered(c, false, strdup(VOW_APP_NO_SIDE), strlen(VOW_APP_NO_SIDE)); return; }
    pthread_mutex_lock(&vow_q_mu);
    if (vow_q_tail) vow_q_tail->next = c; else vow_q_head = c;
    vow_q_tail = c;
    pthread_cond_signal(&vow_q_cv);
    pthread_mutex_unlock(&vow_q_mu);
}

static void vow_app_call_free(VowCall *c) { free(c->name); free(c->args); free(c->out); free(c); }

/* ---------- the camera's newest frame ---------- */
static pthread_mutex_t vow_cam_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t vow_cam_cv = PTHREAD_COND_INITIALIZER;
static unsigned char *vow_cam_data;
static size_t vow_cam_len;
static uint64_t vow_cam_seq;
static bool vow_cam_on;
static const char *vow_cam_type = "image/jpeg";

static void vow_cam_publish(unsigned char *data, size_t len, const char *type) {    /* takes data */
    pthread_mutex_lock(&vow_cam_mu);
    free(vow_cam_data);
    vow_cam_data = data; vow_cam_len = len; vow_cam_type = type; vow_cam_seq++;
    pthread_cond_broadcast(&vow_cam_cv);
    pthread_mutex_unlock(&vow_cam_mu);
}

static void vow_cam_set_on(bool on) {
    pthread_mutex_lock(&vow_cam_mu);
    vow_cam_on = on;
    if (!on) { free(vow_cam_data); vow_cam_data = NULL; vow_cam_len = 0; }
    pthread_cond_broadcast(&vow_cam_cv);
    pthread_mutex_unlock(&vow_cam_mu);
}

typedef struct { int status; const char *type; unsigned char *body; size_t len; char frame[24]; bool on; } VowFrame;

/* Waits up to ms for a frame newer than after: status 200 with a copy of it, or 204 */
static void vow_cam_wait(uint64_t after, int ms, VowFrame *f) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += ms / 1000;
    until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    memset(f, 0, sizeof *f);
    pthread_mutex_lock(&vow_cam_mu);
    while (vow_cam_on && vow_cam_seq <= after)
        if (pthread_cond_timedwait(&vow_cam_cv, &vow_cam_mu, &until)) break;
    f->on = vow_cam_on;
    if (vow_cam_seq > after && vow_cam_data && (f->body = (unsigned char *)malloc(vow_cam_len))) {
        memcpy(f->body, vow_cam_data, vow_cam_len);
        f->len = vow_cam_len; f->type = vow_cam_type; f->status = 200;
        snprintf(f->frame, sizeof f->frame, "%llu", (unsigned long long)vow_cam_seq);
    } else {
        f->status = 204; f->type = "text/plain";
    }
    pthread_mutex_unlock(&vow_cam_mu);
}

/* A top-down 32-bit BMP from BGRX rows: every engine draws it, and making it costs one copy. Opaque. */
static unsigned char *vow_bmp(int w, int h, const unsigned char *bgrx, size_t stride, bool bottom_up, size_t *len) {
    size_t px = (size_t)w * (size_t)h * 4, n = 54 + px;
    unsigned char *b = (unsigned char *)malloc(n);
    if (!b) return NULL;
    memset(b, 0, 54);
    b[0] = 'B'; b[1] = 'M';
    uint32_t v;
    v = (uint32_t)n; memcpy(b + 2, &v, 4);
    v = 54; memcpy(b + 10, &v, 4);
    v = 40; memcpy(b + 14, &v, 4);
    int32_t W = w, H = -h; memcpy(b + 18, &W, 4); memcpy(b + 22, &H, 4);
    b[26] = 1; b[28] = 32;
    v = (uint32_t)px; memcpy(b + 34, &v, 4);
    for (int y = 0; y < h; y++) {
        const unsigned char *src = bgrx + (size_t)(bottom_up ? h - 1 - y : y) * stride;
        unsigned char *dst = b + 54 + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) { dst[4*x] = src[4*x]; dst[4*x+1] = src[4*x+1]; dst[4*x+2] = src[4*x+2]; dst[4*x+3] = 255; }
    }
    *len = n;
    return b;
}

#endif
