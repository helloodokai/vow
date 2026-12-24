/* vow_page_ws.h - ws_to_page: a WebSocket the program opened and the app's page uses. Part of vow_serve.h.

   The program connects (its Net host, its secret() headers), then hands the socket over. A thread of the socket's own
   relays whole text messages both ways, apart from the program's functions and its main loop, so neither waits for the
   other. The page never sees the URL, the headers or the key, only a number.

   The page asks (vowSocket in window.vow's script, vowc/app.py), each question on the window's thread, never waiting:
     _ws/next/ID    answered when there is something to say: {"msgs":[TEXT,...],"end":null or [CODE,"REASON"]}
     _ws/send/ID    the arguments are the message itself
     _ws/close/ID
   Only the app's own page reaches these (each shell checks, as for every call), so a sealed frame cannot.

   What is waiting for the page is bounded: past VOW_PWS_MAX the socket is not read until the page catches up. A page
   that has gone (reloaded, crashed) stops asking, and after VOW_PWS_GONE_MS the socket is closed. */
#define VOW_PWS_MAX ((size_t)8 << 20)
#ifndef VOW_PWS_BEAT_MS
#define VOW_PWS_BEAT_MS 15000          /* a question is answered by then, if only with nothing: a live page asks again */
#define VOW_PWS_GONE_MS 60000
#endif
typedef void (*VowAppDone)(void *ctx, bool ok, char *out, size_t n);
typedef struct VowPageWs {
    int64_t id; VowWsc w;              /* w is the relay thread's alone */
    VowMB out;                         /* to send: a 4-byte length, then the text */
    VowMB in;                          /* for the page: JSON texts with commas between */
    bool closing, ended; int code; char why[124];
    void *ctx; VowAppDone done;        /* the page's question, waiting */
    int64_t since;                     /* when the page last asked or was last answered */
#ifdef _WIN32
    bool news; pthread_cond_t cv;
#else
    int wake[2];
#endif
    struct VowPageWs *next;
} VowPageWs;
static VowPageWs *vow_pws;             /* vow_pws_mu guards the list and every field but w */
static pthread_mutex_t vow_pws_mu = PTHREAD_MUTEX_INITIALIZER;
static VowPageWs *vow_pws_find(int64_t id) {
    VowPageWs *p = vow_pws;
    while (p && p->id != id) p = p->next;
    return p;
}
static void vow_pws_wake(VowPageWs *p) {                        /* holding vow_pws_mu */
#ifdef _WIN32
    p->news = true; pthread_cond_broadcast(&p->cv);
#else
    ssize_t r = write(p->wake[1], "", 1); (void)r;              /* full: it is waking already */
#endif
}
#ifdef _WIN32
static void vow_pws_heard(void *p) { pthread_mutex_lock(&vow_pws_mu); vow_pws_wake((VowPageWs *)p); pthread_mutex_unlock(&vow_pws_mu); }
#endif
/* until something is asked, sent or received, or ms */
static void vow_pws_wait(VowPageWs *p, bool reading, int ms) {
#ifdef _WIN32
    (void)reading;
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += ms / 1000; until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&vow_pws_mu);
    while (!p->news && pthread_cond_timedwait(&p->cv, &vow_pws_mu, &until) == 0) {}
    p->news = false;
    pthread_mutex_unlock(&vow_pws_mu);
#else
    struct pollfd f[2] = { { p->wake[0], POLLIN, 0 }, { reading ? (int)p->w.sock : -1, POLLIN, 0 } };
    if (poll(f, 2, ms) > 0 && f[0].revents) { char b[256]; while (read(p->wake[0], b, sizeof b) > 0) {} }
#endif
}
static void vow_pws_end(VowPageWs *p, int code, const char *why) {
    pthread_mutex_lock(&vow_pws_mu);
    p->ended = true; p->code = code; snprintf(p->why, sizeof p->why, "%s", vow_utf8_ok((const uint8_t *)why, strlen(why)) ? why : "");
    p->out.n = 0;
    pthread_mutex_unlock(&vow_pws_mu);
}
static char *vow_pws_json(const char *msgs, size_t mn, bool ended, int code, const char *why, size_t *n) {
    VowMB b = {0};
    vmb_str(&b, "{\"msgs\":["); if (mn) vmb_put(&b, msgs, mn); vmb_str(&b, "],\"end\":");
    if (ended) { vmb_printf(&b, "[%d,", code); vmb_json(&b, (const uint8_t *)why, (int64_t)strlen(why)); vmb_str(&b, "]"); }
    else vmb_str(&b, "null");
    vmb_str(&b, "}");
    *n = b.n;
    return b.p;
}
/* what has arrived, for the page; the socket's thread only. True while there may be more */
static bool vow_pws_read(VowPageWs *p, VowMB *msg) {
    int r = vow_wsc_recv(&p->w, 0, msg);
    if (r < 0) { vow_pws_end(p, p->w.code, p->w.why); return false; }
    if (r > 0) {
        if (!vow_utf8_ok((const uint8_t *)msg->p, msg->n)) {
            vow_wsc_close(&p->w); vow_pws_end(p, 1003, "a message that is not text"); return false;
        }
        pthread_mutex_lock(&vow_pws_mu);
        if (p->in.n) vmb_put(&p->in, ",", 1);
        vmb_json(&p->in, (const uint8_t *)msg->p, (int64_t)msg->n);
        bool room = p->in.n < VOW_PWS_MAX;
        pthread_mutex_unlock(&vow_pws_mu);
        return room;
    }
#ifdef _WIN32
    return false;                                               /* its receiving thread wakes us */
#else
    size_t had = p->w.in.n;
    if (!vow_wsc_fill(&p->w, 0)) { vow_wsc_shut(&p->w); vow_pws_end(p, 1006, "the connection was lost"); return false; }
    return p->w.in.n > had;
#endif
}
static void *vow_pws_main(void *arg) {
    VowPageWs *p = (VowPageWs *)arg;
    VowMB msg = {0}, send = {0};
    for (;;) {
        pthread_mutex_lock(&vow_pws_mu);
        int64_t now = vow_http_now_ms(), quiet = now - p->since;
        void *ctx = p->ctx; VowAppDone done = p->done;
        char *say = NULL; size_t sn = 0;
        bool last = false, answer = ctx && (p->in.n || p->ended || quiet >= VOW_PWS_BEAT_MS);
        if (answer) {
            say = vow_pws_json(p->in.p, p->in.n, p->ended, p->code, p->why, &sn);
            p->in.n = 0; p->ctx = NULL; p->since = now; quiet = 0; last = p->ended;
        } else if (!ctx && quiet >= VOW_PWS_GONE_MS) last = true;                   /* nobody is asking any more */
        if (last) {
            for (VowPageWs **q = &vow_pws; *q; q = &(*q)->next) if (*q == p) { *q = p->next; break; }
            pthread_mutex_unlock(&vow_pws_mu);
            if (answer) done(ctx, true, say, sn);
            break;
        }
        VowMB t = send; send = p->out; p->out = t; p->out.n = 0;
        bool closing = p->closing, ended = p->ended, full = p->in.n >= VOW_PWS_MAX;
        int64_t left = (p->ctx ? VOW_PWS_BEAT_MS : VOW_PWS_GONE_MS) - quiet;
        pthread_mutex_unlock(&vow_pws_mu);
        if (answer) done(ctx, true, say, sn);
        if (!ended) {
            bool ok = true;
            for (size_t i = 0; ok && i + 4 <= send.n;) {
                uint32_t n; memcpy(&n, send.p + i, 4);
                ok = vow_wsc_send(&p->w, send.p + i + 4, n);
                i += 4 + (size_t)n;
            }
            send.n = 0;
            if (!ok) { vow_wsc_shut(&p->w); vow_pws_end(p, 1006, "the connection was lost"); continue; }
            if (closing) {
                vow_wsc_close(&p->w);
                pthread_mutex_lock(&vow_pws_mu); p->ended = true; pthread_mutex_unlock(&vow_pws_mu);
                continue;
            }
            bool got = false;
            while (!full && vow_pws_read(p, &msg)) got = true;
            pthread_mutex_lock(&vow_pws_mu); got = got || p->ended || (p->ctx && p->in.n); pthread_mutex_unlock(&vow_pws_mu);
            if (got) continue;
        }
        vow_pws_wait(p, !ended && !full, left < 0 ? 0 : (int)left);
    }
    if (p->w.open) vow_wsc_close(&p->w);
#ifdef _WIN32
    pthread_cond_destroy(&p->cv);
#else
    close(p->wake[0]); close(p->wake[1]);
#endif
    vmb_free(&msg); vmb_free(&send); vmb_free(&p->out); vmb_free(&p->in); free(p);
    return NULL;
}
/* queue a message, or the goodbye after what is queued; false if the socket has gone */
static bool vow_pws_send(int64_t id, const void *text, size_t n) {
    pthread_mutex_lock(&vow_pws_mu);
    VowPageWs *p = vow_pws_find(id);
    bool ok = p && !p->ended && !p->closing;
    if (ok && (n > VOW_PWS_MAX || p->out.n + n > VOW_PWS_MAX)) {     /* the network is not keeping up: better to stop than to grow */
        p->closing = true; p->code = 1009; snprintf(p->why, sizeof p->why, "more waiting to be sent than fits (8 MiB)");
        p->out.n = 0; vow_pws_wake(p); ok = false;
    }
    if (ok) { uint32_t len = (uint32_t)n; vmb_put(&p->out, &len, 4); if (n) vmb_put(&p->out, text, n); vow_pws_wake(p); }
    pthread_mutex_unlock(&vow_pws_mu);
    return ok;
}
static bool vow_pws_close(int64_t id) {
    pthread_mutex_lock(&vow_pws_mu);
    VowPageWs *p = vow_pws_find(id);
    if (p && !p->ended && !p->closing) { p->closing = true; p->code = 1000; p->why[0] = 0; vow_pws_wake(p); }
    pthread_mutex_unlock(&vow_pws_mu);
    return p != NULL;
}
static bool vow_pws_has(int64_t id) {
    pthread_mutex_lock(&vow_pws_mu); bool y = vow_pws_find(id) != NULL; pthread_mutex_unlock(&vow_pws_mu); return y;
}
/* The shells send every page message named _ws/... here, on the window's thread and past the queue of calls. */
void vow_app_socket(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done) {
    char nm[48] = "", op[8] = ""; long long id = 0; size_t n = 0;
    if (nl < sizeof nm) { memcpy(nm, name, nl); nm[nl] = 0; }
    if (sscanf(nm, "_ws/%7[a-z]/%lld", op, &id) != 2) { done(ctx, false, vow_pws_text("vowSocket: bad message"), 22); return; }
    if (!strcmp(op, "next")) {
        pthread_mutex_lock(&vow_pws_mu);
        VowPageWs *p = vow_pws_find(id);
        void *old = NULL; VowAppDone old_done = NULL;
        if (p) { old = p->ctx; old_done = p->done; p->ctx = ctx; p->done = done; p->since = vow_http_now_ms(); vow_pws_wake(p); }
        pthread_mutex_unlock(&vow_pws_mu);
        if (old) { char *t = vow_pws_json(NULL, 0, false, 0, "", &n); old_done(old, true, t, n); }
        if (!p) { char *t = vow_pws_json(NULL, 0, true, 1006, "no such connection", &n); done(ctx, true, t, n); }
        return;
    }
    bool ok = !strcmp(op, "send") ? vow_pws_send(id, args, al) : !strcmp(op, "close") && vow_pws_close(id);
    done(ctx, true, vow_pws_text(ok ? "true" : "false"), ok ? 4 : 5);
}
/* ws_to_page(ws): the page's from now on; the same number back, or -1 if the connection has gone */
static int64_t vow_ws_to_page(int64_t id, VOW_LOCP) {
    if (id < 0) return -1;
    if (id < VOW_WSC_BASE) vow_panic("ws_to_page: only a WebSocket from ws_connect or ws_connect_with can be the page's", vf_, vl_);
    if (vow_pws_has(id)) return id;
    VowWsc *w = vow_wsc_find(id);
    if (!w) return -1;
    VowPageWs *p = (VowPageWs *)calloc(1, sizeof *p);
    if (!p) { vow_wsc_close(w); return -1; }
#ifdef _WIN32
    pthread_cond_init(&p->cv, NULL);
#else
    if (pipe(p->wake)) { free(p); vow_wsc_close(w); return -1; }
    for (int i = 0; i < 2; i++) { fcntl(p->wake[i], F_SETFL, O_NONBLOCK); fcntl(p->wake[i], F_SETFD, FD_CLOEXEC); }
#endif
    p->id = id; p->w = *w; p->code = 1006; p->since = vow_http_now_ms();
    memset(w, 0, sizeof *w); w->id = id;                        /* the program's copy is empty and closed */
#ifdef _WIN32
    pthread_mutex_lock(&p->w.rx->mu); p->w.rx->tell = vow_pws_heard; p->w.rx->tell_ctx = p; pthread_mutex_unlock(&p->w.rx->mu);
#endif
    pthread_mutex_lock(&vow_pws_mu); p->next = vow_pws; vow_pws = p; pthread_mutex_unlock(&vow_pws_mu);
    pthread_t t;
    if (pthread_create(&t, NULL, vow_pws_main, p) != 0) {
        pthread_mutex_lock(&vow_pws_mu); vow_pws = p->next; pthread_mutex_unlock(&vow_pws_mu);
        vow_wsc_close(&p->w);
#ifndef _WIN32
        close(p->wake[0]); close(p->wake[1]);
#endif
        free(p); return -1;
    }
    pthread_detach(t);
    return id;
}
