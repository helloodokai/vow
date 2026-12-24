/* vow_app_linux.c - the Linux shell for vowc build --app.
 *
 * A GTK window around WebKitGTK, the engine GNOME's own apps use (webkit2gtk-4.1, 2.40 or later). The page is
 * the app's ui/, served on its own vow:// scheme with a Content Security Policy that allows nothing else, and
 * in a data store that is gone when the app quits. vow.NAME(...) in the page is a message with a reply: it
 * runs on the Vow thread (vow_app_common.h) and answers the page's promise.
 *
 * The camera is Video4Linux: Motion JPEG straight from the camera when it has it (most do), otherwise its raw
 * YUYV frames as BMP. Compiled with the program's C by vowc, never on its own.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include "vow_app_common.h"

static void vow_app_ui_trampoline_free(gpointer p) { free(p); }
typedef struct { VowUiFn fn; void *arg; } VowUiJob;
static gboolean vow_app_ui_run(gpointer p) { VowUiJob *j = (VowUiJob *)p; j->fn(j->arg); return G_SOURCE_REMOVE; }
static void vow_app_post_ui(VowUiFn fn, void *arg) {
    VowUiJob *j = (VowUiJob *)malloc(sizeof *j);
    if (!j) return;
    j->fn = fn; j->arg = arg;
    g_idle_add_full(G_PRIORITY_DEFAULT, vow_app_ui_run, j, vow_app_ui_trampoline_free);
}

static GtkWidget *window;
static WebKitWebView *web;
static char *csp;

/* ---------- camera ---------- */
#define CAM_BUFS 4
static int cam_fd = -1;
static void *cam_map[CAM_BUFS];
static size_t cam_maplen[CAM_BUFS];
static int cam_nbufs, cam_w, cam_h;
static uint32_t cam_fmt;
static pthread_t cam_thread;
static volatile bool cam_stop;

/* Many webcams leave the Huffman tables out of their Motion JPEG (they are always the standard ones from the
   JPEG spec, Annex K.3), and browsers' decoders need them: put them back before the first scan. */
static const unsigned char DHT[] = {
    0xFF, 0xC4, 0x01, 0xA2,
    0x00, 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0, 0,1,2,3,4,5,6,7,8,9,10,11,
    0x10, 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d,
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,
    0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,
    0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,
    0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,
    0x01, 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0, 0,1,2,3,4,5,6,7,8,9,10,11,
    0x11, 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77,
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,
    0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
    0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,
    0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,
    0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
    0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,
};

static unsigned char *mjpeg_frame(const unsigned char *src, size_t n, size_t *len) {
    size_t i = 2, sos = 0;
    bool has_dht = false;
    if (n < 4 || src[0] != 0xFF || src[1] != 0xD8) return NULL;
    while (i + 4 <= n && src[i] == 0xFF) {                  /* walk the markers up to the first scan */
        unsigned char m = src[i + 1];
        if (m == 0xC4) has_dht = true;
        if (m == 0xDA) { sos = i; break; }
        i += 2 + ((size_t)src[i + 2] << 8 | src[i + 3]);
    }
    if (!sos) return NULL;
    unsigned char *out = (unsigned char *)malloc(n + (has_dht ? 0 : sizeof DHT));
    if (!out) return NULL;
    if (has_dht) { memcpy(out, src, n); *len = n; return out; }
    memcpy(out, src, sos);
    memcpy(out + sos, DHT, sizeof DHT);
    memcpy(out + sos + sizeof DHT, src + sos, n - sos);
    *len = n + sizeof DHT;
    return out;
}

static unsigned char *yuyv_frame(const unsigned char *src, int w, int h, size_t *len) {
    size_t stride = (size_t)w * 4;
    unsigned char *bgrx = (unsigned char *)malloc(stride * (size_t)h);
    if (!bgrx) return NULL;
    for (int y = 0; y < h; y++) {
        const unsigned char *s = src + (size_t)y * w * 2;
        unsigned char *d = bgrx + (size_t)y * stride;
        for (int x = 0; x + 1 < w; x += 2, s += 4, d += 8) {
            int u = s[1] - 128, v = s[3] - 128;
            for (int k = 0; k < 2; k++) {
                int c = (s[k * 2] - 16) * 298;
                int r = (c + 409 * v + 128) >> 8, g = (c - 100 * u - 208 * v + 128) >> 8, b = (c + 516 * u + 128) >> 8;
                d[4*k] = (unsigned char)(b < 0 ? 0 : b > 255 ? 255 : b);
                d[4*k+1] = (unsigned char)(g < 0 ? 0 : g > 255 ? 255 : g);
                d[4*k+2] = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r);
            }
        }
    }
    unsigned char *bmp = vow_bmp(w, h, bgrx, stride, false, len);
    free(bgrx);
    return bmp;
}

static void *cam_loop(void *unused) {
    (void)unused;
    while (!cam_stop) {
        struct pollfd p = { cam_fd, POLLIN, 0 };
        if (poll(&p, 1, 200) <= 0) continue;
        struct v4l2_buffer b = {0};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
        if (ioctl(cam_fd, VIDIOC_DQBUF, &b) < 0) { if (errno == EAGAIN) continue; break; }
        size_t len = 0;
        unsigned char *f = cam_fmt == V4L2_PIX_FMT_MJPEG ? mjpeg_frame((unsigned char *)cam_map[b.index], b.bytesused, &len)
                                                         : yuyv_frame((unsigned char *)cam_map[b.index], cam_w, cam_h, &len);
        if (f) vow_cam_publish(f, len, cam_fmt == V4L2_PIX_FMT_MJPEG ? "image/jpeg" : "image/bmp");
        ioctl(cam_fd, VIDIOC_QBUF, &b);
    }
    return NULL;
}

static void cam_close(void) {
    if (cam_fd < 0) return;
    cam_stop = true;
    pthread_join(cam_thread, NULL);
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(cam_fd, VIDIOC_STREAMOFF, &t);
    for (int i = 0; i < cam_nbufs; i++) munmap(cam_map[i], cam_maplen[i]);
    close(cam_fd);
    cam_fd = -1; cam_nbufs = 0;
    vow_cam_set_on(false);
}

static bool cam_try(const char *dev, int64_t w, int64_t h) {
    int fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct v4l2_capability cap = {0};
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) < 0 || !((cap.device_caps ? cap.device_caps : cap.capabilities) & V4L2_CAP_VIDEO_CAPTURE)
        || !(cap.capabilities & V4L2_CAP_STREAMING)) { close(fd); return false; }
    uint32_t fmts[] = { V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_YUYV };
    struct v4l2_format f;
    bool ok = false;
    for (int i = 0; i < 2 && !ok; i++) {
        memset(&f, 0, sizeof f);
        f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        f.fmt.pix.width = (uint32_t)w; f.fmt.pix.height = (uint32_t)h;
        f.fmt.pix.pixelformat = fmts[i]; f.fmt.pix.field = V4L2_FIELD_ANY;
        ok = ioctl(fd, VIDIOC_S_FMT, &f) == 0 && f.fmt.pix.pixelformat == fmts[i];
    }
    if (!ok) { close(fd); return false; }
    struct v4l2_requestbuffers rb = {0};
    rb.count = CAM_BUFS; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) { close(fd); return false; }
    cam_nbufs = rb.count > CAM_BUFS ? CAM_BUFS : (int)rb.count;
    for (int i = 0; i < cam_nbufs; i++) {
        struct v4l2_buffer b = {0};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = (uint32_t)i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0) { close(fd); cam_nbufs = 0; return false; }
        cam_maplen[i] = b.length;
        cam_map[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        if (cam_map[i] == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &b) < 0) { close(fd); cam_nbufs = 0; return false; }
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &t) < 0) { close(fd); cam_nbufs = 0; return false; }
    cam_fd = fd; cam_w = (int)f.fmt.pix.width; cam_h = (int)f.fmt.pix.height; cam_fmt = f.fmt.pix.pixelformat;
    cam_stop = false;
    vow_cam_set_on(true);
    pthread_create(&cam_thread, NULL, cam_loop, NULL);
    return true;
}

bool vow_app_camera_start(int64_t w, int64_t h) {
    if (cam_fd >= 0) return true;
    char dev[32];
    for (int i = 0; i < 10; i++) {
        snprintf(dev, sizeof dev, "/dev/video%d", i);
        if (cam_try(dev, w, h)) return true;
    }
    return false;                                           /* no camera, or no permission (the video group) */
}

void vow_app_camera_stop(void) { cam_close(); }

/* ---------- the page ---------- */
static void finish(WebKitURISchemeRequest *req, int status, const char *type, unsigned char *body, size_t len,
                   const char *xk, const char *xv) {
    GInputStream *in = body ? g_memory_input_stream_new_from_data(body, (gssize)len, free) : g_memory_input_stream_new();
    WebKitURISchemeResponse *r = webkit_uri_scheme_response_new(in, body ? (gint64)len : 0);
    webkit_uri_scheme_response_set_status(r, (guint)status, NULL);
    webkit_uri_scheme_response_set_content_type(r, type);
    SoupMessageHeaders *h = soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
    soup_message_headers_append(h, "Content-Type", type);               /* set_http_headers replaces the type above */
    bool own = xk && !strcmp(xk, "Content-Security-Policy");           /* the sealed frame's policy, not the app's */
    soup_message_headers_append(h, "Content-Security-Policy", own ? xv : csp);
    soup_message_headers_append(h, "Cache-Control", "no-store");
    soup_message_headers_append(h, "X-Content-Type-Options", "nosniff");
    if (xk && !own) soup_message_headers_append(h, xk, xv);
    webkit_uri_scheme_response_set_http_headers(r, h);           /* takes h */
    webkit_uri_scheme_request_finish_with_response(req, r);
    g_object_unref(r);
    g_object_unref(in);
}

typedef struct { WebKitURISchemeRequest *req; uint64_t after; VowFrame f; } FrameJob;
static void frame_reply(void *arg) {
    FrameJob *j = (FrameJob *)arg;
    if (j->f.status == 200) finish(j->req, 200, j->f.type, j->f.body, j->f.len, "X-Vow-Frame", j->f.frame);
    else finish(j->req, 204, "text/plain", NULL, 0, "X-Vow-Camera", j->f.on ? "waiting" : "off");
    g_object_unref(j->req);
    free(j);
}
static void *frame_wait(void *arg) {
    FrameJob *j = (FrameJob *)arg;
    vow_cam_wait(j->after, 2000, &j->f);
    vow_app_post_ui(frame_reply, j);
    return NULL;
}

static void on_scheme(WebKitURISchemeRequest *req, gpointer unused) {
    (void)unused;
    const char *uri = webkit_uri_scheme_request_get_uri(req);       /* vow://app/path?query */
    const char *path = strncmp(uri, "vow://app/", 10) ? NULL : uri + 9;
    uint64_t after;
    char rel[1024];
    if (!path) { finish(req, 404, "text/plain", NULL, 0, NULL, NULL); return; }
    if (vow_app_is_frame(path, &after)) {
        FrameJob *j = (FrameJob *)calloc(1, sizeof *j);
        pthread_t t;
        if (!j) { finish(req, 500, "text/plain", NULL, 0, NULL, NULL); return; }
        j->req = (WebKitURISchemeRequest *)g_object_ref(req); j->after = after;
        pthread_create(&t, NULL, frame_wait, j);
        pthread_detach(t);
        return;
    }
    if (!strcmp(path, VOW_APP_SEALED_PATH)) {
        if (vow_app_rtc) { finish(req, 403, "text/plain", (unsigned char *)strdup(VOW_APP_SEALED_NONE), sizeof VOW_APP_SEALED_NONE - 1, NULL, NULL); return; }
        finish(req, 200, "text/html", (unsigned char *)strdup(vow_app_sealed_page), sizeof vow_app_sealed_page - 1, "Content-Security-Policy", VOW_APP_SEALED_CSP);
        return;
    }
    if (!vow_app_clean_path(path, rel, sizeof rel)) { finish(req, 403, "text/plain", NULL, 0, NULL, NULL); return; }
    size_t len = 0;
    unsigned char *d = vow_app_read(rel, &len);
    if (!d) { finish(req, 404, "text/plain", NULL, 0, NULL, NULL); return; }
    finish(req, 200, vow_app_mime(rel), d, len, NULL, NULL);
}

/* ---------- the bridge ---------- */
typedef struct { WebKitScriptMessageReply *reply; JSCContext *js; } Pending;
static void call_done(VowCall *c) {
    Pending *p = (Pending *)c->ctx;
    WebKitScriptMessageReply *reply = p->reply;
    if (c->ok) {
        GBytes *b = g_bytes_new(c->out, c->outl);
        JSCValue *v = jsc_value_new_string_from_bytes(p->js, b);
        webkit_script_message_reply_return_value(reply, v);
        g_object_unref(v);
        g_bytes_unref(b);
    } else {
        char *msg = g_strndup(c->out, c->outl);
        webkit_script_message_reply_return_error_message(reply, msg);
        g_free(msg);
    }
    webkit_script_message_reply_unref(reply);
    g_object_unref(p->js);
    free(p);
    vow_app_call_free(c);
}

/* page_picture: this shell has none to give yet */
char *vow_app_picture(int w, size_t *n) { (void)w; (void)n; return NULL; }
/* page_send: the page's vow.on handlers get the text */
static void push_ui(void *js) {
    if (web) {
#if WEBKIT_CHECK_VERSION(2, 40, 0)
        webkit_web_view_evaluate_javascript(web, (const char *)js, -1, NULL, NULL, NULL, NULL, NULL);
#else
        webkit_web_view_run_javascript(web, (const char *)js, NULL, NULL, NULL);
#endif
    }
    free(js);
}
/* menubar_icon: no menu bar item on this system yet (vow-menubar makes one on macOS) */
bool vow_app_menubar_icon(const char *name) { (void)name; return false; }

void vow_app_push(const char *quoted, size_t n) {
    char *js = (char *)malloc(n + 64);
    if (!js) return;
    snprintf(js, n + 64, "window.__vowPush && window.__vowPush(%.*s)", (int)n, quoted);
    vow_app_post_ui(push_ui, js);
}

/* WebKit gives the handler to every frame and does not say which one called. The app's own page is told this word before
   any script runs, in a place no other frame can read, and only a message with it is answered. */
static char own_word[33];
static gboolean on_message(WebKitUserContentManager *m, JSCValue *value, WebKitScriptMessageReply *reply, gpointer unused) {
    (void)m; (void)unused;
    if (!jsc_value_is_object(value)) { webkit_script_message_reply_return_error_message(reply, "vow: bad message"); return TRUE; }
    JSCValue *w = jsc_value_object_get_property(value, "own");
    char *said = jsc_value_to_string(w);
    bool ours = said && !strcmp(said, own_word);
    g_free(said); g_object_unref(w);
    if (!ours) { webkit_script_message_reply_return_error_message(reply, "vow: only the app's own page may call its functions"); return TRUE; }
    JSCValue *n = jsc_value_object_get_property(value, "name"), *a = jsc_value_object_get_property(value, "args");
    if (!jsc_value_is_string(n) || !jsc_value_is_string(a)) {
        g_object_unref(n); g_object_unref(a);
        webkit_script_message_reply_return_error_message(reply, "vow: bad message");
        return TRUE;
    }
    char *name = jsc_value_to_string(n), *args = jsc_value_to_string(a);
    g_object_unref(n); g_object_unref(a);
    char *nm = strdup(name), *ar = strdup(args);
    size_t nl = strlen(name), al = strlen(args);
    g_free(name); g_free(args);
    Pending *p = (Pending *)malloc(sizeof *p);
    if (!nm || !ar || !p) { free(nm); free(ar); free(p); webkit_script_message_reply_return_error_message(reply, "out of memory"); return TRUE; }
    p->reply = webkit_script_message_reply_ref(reply);
    p->js = (JSCContext *)g_object_ref(jsc_value_get_context(value));
    vow_app_call(nm, nl, ar, al, p, call_done);
    return TRUE;
}

/* the microphone, camera and screen: each only when the page declares it, only for the app's own page; every other
   permission is refused. The desktop itself then asks which screen or window to share. */
static gboolean on_permission(WebKitWebView *v, WebKitPermissionRequest *req, gpointer unused) {
    (void)unused;
    if (!WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(req)) { webkit_permission_request_deny(req); return TRUE; }
    WebKitUserMediaPermissionRequest *m = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(req);
    const char *uri = webkit_web_view_get_uri(v);
    bool own = uri && !strncmp(uri, "vow://app/", 10);
#if WEBKIT_CHECK_VERSION(2, 34, 0)
    if (webkit_user_media_permission_is_for_display_device(m)) {
        if (vow_app_screen_ok(own)) webkit_permission_request_allow(req); else webkit_permission_request_deny(req);
        return TRUE;
    }
#endif
    if (vow_app_media_ok(own, webkit_user_media_permission_is_for_audio_device(m), webkit_user_media_permission_is_for_video_device(m)))
        webkit_permission_request_allow(req);
    else
        webkit_permission_request_deny(req);
    return TRUE;
}

/* the page stays on vow://app; a link the person clicks opens in their browser */
static gboolean on_policy(WebKitWebView *v, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer unused) {
    (void)v; (void)unused;
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) return FALSE;
    WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
    const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(a));
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && (!strncmp(uri, "vow://app/", 10) || !strcmp(uri, "about:blank"))) {
        webkit_policy_decision_use(d);
        return TRUE;
    }
    if (webkit_navigation_action_is_user_gesture(a) && (!strncmp(uri, "https://", 8) || !strncmp(uri, "http://", 7) || !strncmp(uri, "mailto:", 7)))
        g_app_info_launch_default_for_uri(uri, NULL, NULL);
    webkit_policy_decision_ignore(d);
    return TRUE;
}

/* VOW_APP_PROBE (debug builds only): run this JavaScript once the page loads, print its result as JSON, quit */
static void probe_done(GObject *o, GAsyncResult *res, gpointer unused) {
    (void)unused;
    GError *err = NULL;
    JSCValue *v = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(o), res, &err);
    if (err) {
        char *q = g_strescape(err->message, NULL);
        printf("{\"probe_error\": \"%s\"}\n", q);
        g_free(q);
    } else {
        char *s = jsc_value_is_string(v) ? jsc_value_to_string(v) : g_strdup("null");
        printf("%s\n", s);
        g_free(s);
    }
    fflush(stdout);
    _exit(err ? 1 : 0);
}
static guint probe_timer;     /* the page must load within 30 seconds; the probe itself may take longer */
static void on_load(WebKitWebView *v, WebKitLoadEvent e, gpointer unused) {
    (void)unused;
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (e != WEBKIT_LOAD_FINISHED || !probe || !*probe) return;
    if (probe_timer) { g_source_remove(probe_timer); probe_timer = 0; }
    char *body = g_strdup_printf("return JSON.stringify(await (async () => { %s })());", probe);
    webkit_web_view_call_async_javascript_function(v, body, -1, NULL, NULL, NULL, NULL, probe_done, NULL);
    g_free(body);
}
static gboolean probe_timeout(gpointer unused) {
    (void)unused;
    probe_timer = 0;
    printf("{\"probe_error\": \"the page did not load within 30 seconds\"}\n");
    fflush(stdout);
    _exit(1);
}

static gboolean on_key(GtkWidget *w, GdkEventKey *k, gpointer unused) {
    (void)unused;
    bool ctrl = (k->state & GDK_CONTROL_MASK) != 0;
    if (ctrl && (k->keyval == GDK_KEY_q || k->keyval == GDK_KEY_w)) { gtk_window_close(GTK_WINDOW(w)); return TRUE; }
    if (k->keyval == GDK_KEY_F11) {
        GdkWindow *g = gtk_widget_get_window(w);
        if (g && (gdk_window_get_state(g) & GDK_WINDOW_STATE_FULLSCREEN)) gtk_window_unfullscreen(GTK_WINDOW(w));
        else gtk_window_fullscreen(GTK_WINDOW(w));
        return TRUE;
    }
    if (vow_app_debug && ctrl && k->keyval == GDK_KEY_r) { webkit_web_view_reload(web); return TRUE; }
    return FALSE;
}

static void on_destroy(GtkWidget *w, gpointer unused) { (void)w; (void)unused; cam_close(); gtk_main_quit(); }

int vow_app_run(const char *name) {
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (!gtk_init_check(NULL, NULL)) {
        fprintf(stderr, "%s: cannot open a window: no display (set DISPLAY or WAYLAND_DISPLAY)\n", name);
        return 1;
    }
    g_set_application_name(name);
    g_set_prgname(name);
    csp = vow_app_csp("vow:");
    vow_app_worker_start();

    WebKitWebsiteDataManager *data = webkit_website_data_manager_new_ephemeral();     /* nothing outlives the run */
    WebKitWebContext *ctx = webkit_web_context_new_with_website_data_manager(data);
    webkit_web_context_register_uri_scheme(ctx, "vow", on_scheme, NULL, NULL);
    WebKitSecurityManager *sec = webkit_web_context_get_security_manager(ctx);
    webkit_security_manager_register_uri_scheme_as_secure(sec, "vow");
    webkit_security_manager_register_uri_scheme_as_cors_enabled(sec, "vow");

    WebKitUserContentManager *ucm = webkit_user_content_manager_new();
    g_signal_connect(ucm, "script-message-with-reply-received::vow", G_CALLBACK(on_message), NULL);
    webkit_user_content_manager_register_script_message_handler_with_reply(ucm, "vow", NULL);
    unsigned char rnd[16];
    if (getentropy(rnd, sizeof rnd)) { fprintf(stderr, "%s: no random numbers to be had\n", name); return 1; }
    for (int i = 0; i < 16; i++) snprintf(own_word + 2 * i, 3, "%02x", rnd[i]);
    char tell[80];
    snprintf(tell, sizeof tell, "window.__vowOwn = \"%s\";", own_word);
    webkit_user_content_manager_add_script(ucm, webkit_user_script_new(tell, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                           WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL));
    webkit_user_content_manager_add_script(ucm, webkit_user_script_new(vow_app_js, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                           WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL));

    web = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", ctx, "user-content-manager", ucm, NULL));
    WebKitSettings *s = webkit_web_view_get_settings(web);
    webkit_settings_set_enable_developer_extras(s, vow_app_debug);
    webkit_settings_set_enable_back_forward_navigation_gestures(s, FALSE);
    webkit_settings_set_media_playback_requires_user_gesture(s, FALSE);
    webkit_settings_set_enable_fullscreen(s, TRUE);
    webkit_settings_set_enable_media_stream(s, vow_app_mic || vow_app_cam || vow_app_screen || vow_app_rtc);
#if WEBKIT_CHECK_VERSION(2, 38, 0)
    webkit_settings_set_enable_webrtc(s, vow_app_rtc);   /* page uses WebRTC: a call's media goes where its SDP says, past the CSP */
#endif
    /* VOW_APP_FAKE_MIC (debug builds only): WebKit's own stand-in devices, so tests reach the decision with no microphone */
    if (vow_app_debug && getenv("VOW_APP_FAKE_MIC")) webkit_settings_set_enable_mock_capture_devices(s, TRUE);
    webkit_settings_set_hardware_acceleration_policy(s, WEBKIT_HARDWARE_ACCELERATION_POLICY_ALWAYS);
    if (!vow_app_debug) g_signal_connect(web, "context-menu", G_CALLBACK(gtk_true), NULL);
    GdkRGBA clear = {0, 0, 0, 0};
    webkit_web_view_set_background_color(web, &clear);
    g_signal_connect(web, "decide-policy", G_CALLBACK(on_policy), NULL);
    g_signal_connect(web, "permission-request", G_CALLBACK(on_permission), NULL);
    g_signal_connect(web, "load-changed", G_CALLBACK(on_load), NULL);

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), name);
    gtk_window_set_default_size(GTK_WINDOW(window), 1100, 720);
    gtk_widget_set_size_request(window, 420, 300);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    if (vow_app_icon_len) {
        GdkPixbufLoader *l = gdk_pixbuf_loader_new();
        if (gdk_pixbuf_loader_write(l, vow_app_icon, vow_app_icon_len, NULL) && gdk_pixbuf_loader_close(l, NULL))
            gtk_window_set_icon(GTK_WINDOW(window), gdk_pixbuf_loader_get_pixbuf(l));
        g_object_unref(l);
    }
    gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(web));
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), NULL);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_key), NULL);
    webkit_web_view_load_uri(web, "vow://app/");
    if (probe && *probe) probe_timer = g_timeout_add_seconds(30, probe_timeout, NULL);
    gtk_widget_show_all(window);
    gtk_main();
    fflush(stdout);
    return 0;
}
