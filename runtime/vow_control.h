/* vow_control.h - seeing the screen and controlling the computer: windows, screenshots, the mouse and keyboard, and
   buttons found by name. Compiled in only for programs that use it (the driver defines VOW_CONTROL).

   Two effects, each optionally scoped to named apps like Net is to hosts:
     Screen("Notes")   see Notes' windows and buttons; plain Screen also sees the whole screen and every window
     Control("Notes")  type, click and press only while Notes is in front; plain Control works in any app
   The compiler checks the effects; this file enforces the named apps at run time, on every call.

   Built in for every program, nothing to turn on:
     - you always win: while the person is using the mouse or keyboard, actions wait until they stop for 1.5 s
     - the stop key: pressing Escape stops a program that controls the computer (exit 130). One with a loop may take it
       as a "stop" event instead (stop_events): it lives on, but every action does nothing until control_resume()
     - VOW_AUDIT logs every action (typed text never, only its length); VOW_CONFIRM=1 asks before each one

   Backends: macOS (vow_control_mac.m: ScreenCaptureKit, CGEvent, Accessibility), Windows (GDI, SendInput, UI
   Automation), Linux on X11 (Xlib, XTest and AT-SPI, loaded at run time, so building needs no X headers). Wayland
   lets no program see or drive others, so there it says so. Coordinates are the screen's own: points on macOS,
   pixels elsewhere; screen_shot with max_width 0 is the same size, so a pixel in it is a place to click. */
#ifndef VOW_CONTROL_H
#define VOW_CONTROL_H
#if defined(VOW_CONTROL) && !defined(VOW_WASM)

#define VOW_CTL_WINDOWS 512
#define VOW_CTL_ELEMENTS 500

typedef struct { char app[128], title[256]; uint64_t id; int pid, x, y, w, h; bool focused; } VowCtlWin;      /* id: the system's own window id */
enum { VOW_MOD_CMD = 1, VOW_MOD_CTRL = 2, VOW_MOD_ALT = 4, VOW_MOD_SHIFT = 8 };

/* ---------- the platform: each fills why (at most 300 bytes) when it fails ---------- */
static bool vow_ctl_list(VowCtlWin *out, int *n, char *why);              /* front to back */
static bool vow_ctl_grab(const VowCtlWin *w, uint8_t **rgba, int *pw, int *ph, char *why);   /* NULL: the screen */
static bool vow_ctl_size(int *w, int *h, char *why);
static bool vow_ctl_raise(const VowCtlWin *w, char *why);
/* app's front ordinary window (not a panel or popover), this program's own included: moved and sized to r (x, y, width,
   height), true when it got there or as near as its own size limits allow; and the usable area of the screen it is mostly on */
static bool vow_ctl_place(const char *app, const int r[4], char *why);
static bool vow_ctl_room(const char *app, int r[4], char *why);
static bool vow_ctl_click_at(int x, int y, char *why);
static bool vow_ctl_type_utf8(const char *s, char *why);
static bool vow_ctl_key(int mods, const char *key, char *why);
static int64_t vow_ctl_idle_ms(void);                                     /* since the last input, -1 if unknown */
static bool vow_ctl_escape_down(void);
static bool vow_ctl_find(const VowCtlWin *w, const char *text, VowMB *json, int *count, char *why);
/* 1 pressed; 2 found but it has no press action, so r is where to click; 0 not found or failed (why says) */
static int vow_ctl_press(const VowCtlWin *w, const char *name, int r[4], char *why);
/* the readable text of w, each piece given to vow_ctl_line in reading order; password fields are never read */
typedef struct VowCtlText VowCtlText;
static bool vow_ctl_text(const VowCtlWin *w, VowCtlText *out, char *why);
/* scroll w's main scroll area by pages (negative: up) without moving the pointer or bringing it forward */
static bool vow_ctl_scroll(const VowCtlWin *w, int pages, char *why);

/* ---------- the text of a window: lines in reading order, each once, at most VOW_CTL_TEXT bytes ---------- */
#define VOW_CTL_TEXT (60 * 1024)
#define VOW_CTL_SEEN 8192
struct VowCtlText { VowMB b; uint64_t seen[VOW_CTL_SEEN]; int lines; bool full; };
/* one piece of text (a label, a paragraph, a field's value): each line of it, trimmed, unless already given.
   false once the text is full, so the walk can stop. */
static bool vow_ctl_line(VowCtlText *t, const char *s, size_t n) {
    while (n > 0 && !t->full) {
        size_t k = 0;
        while (k < n && s[k] != '\n' && s[k] != '\r') k++;
        const char *a = s; size_t m = k;
        while (m && (unsigned char)*a <= ' ') { a++; m--; }
        while (m && (unsigned char)a[m - 1] <= ' ') m--;
        if (m) {
            uint64_t h = 1469598103934665603ULL;
            for (size_t i = 0; i < m; i++) { h ^= (unsigned char)a[i]; h *= 1099511628211ULL; }
            if (!h) h = 1;
            size_t i = (size_t)(h % VOW_CTL_SEEN), tries = 0;
            while (t->seen[i] && t->seen[i] != h && tries++ < VOW_CTL_SEEN) i = (i + 1) % VOW_CTL_SEEN;
            if (t->seen[i] != h) {
                if (t->b.n + m + 1 > VOW_CTL_TEXT) { t->full = true; break; }
                if (tries < VOW_CTL_SEEN) t->seen[i] = h;
                VowMB *b = &t->b;
                if (b->n) vmb_str(b, "\n");
                VS_u8 piece = { (uint8_t *)a, (int64_t)m };
                vmb_raw(b, piece);
                t->lines++;
            }
        }
        while (k < n && (s[k] == '\n' || s[k] == '\r')) k++;
        s += k; n -= k;
    }
    return !t->full;
}


/* ---------- the key names press_keys takes ---------- */
static const char *const vow_ctl_keys[] = {
    "a","b","c","d","e","f","g","h","i","j","k","l","m","n","o","p","q","r","s","t","u","v","w","x","y","z",
    "0","1","2","3","4","5","6","7","8","9","enter","tab","space","escape","backspace","delete","home","end",
    "pageup","pagedown","left","right","up","down","f1","f2","f3","f4","f5","f6","f7","f8","f9","f10","f11","f12",
    "-","=","[","]",";","'",",",".","/","\\","`", NULL };

/* "mod+shift+s" -> modifiers and the key; mod is cmd on macOS and ctrl elsewhere */
static bool vow_ctl_parse_keys(const char *combo, int *mods, char key[16]) {
    *mods = 0; key[0] = 0;
    char part[32]; size_t n = 0;
    for (const char *p = combo;; p++) {
        if (*p && *p != '+') { if (n >= sizeof part - 1) return false; char c = *p; part[n++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; continue; }
        if (!*p && n == 0 && p > combo && p[-1] == '+') { strcpy(part, "+"); n = 1; }
        part[n] = 0;
        if (n == 0) return false;
        bool last = !*p;
        if (!last) {
            if (!strcmp(part, "cmd") || !strcmp(part, "command") || !strcmp(part, "win") || !strcmp(part, "super")) *mods |= VOW_MOD_CMD;
            else if (!strcmp(part, "ctrl") || !strcmp(part, "control")) *mods |= VOW_MOD_CTRL;
            else if (!strcmp(part, "alt") || !strcmp(part, "option")) *mods |= VOW_MOD_ALT;
            else if (!strcmp(part, "shift")) *mods |= VOW_MOD_SHIFT;
            else if (!strcmp(part, "mod")) {
#ifdef __APPLE__
                *mods |= VOW_MOD_CMD;
#else
                *mods |= VOW_MOD_CTRL;
#endif
            } else return false;
            n = 0; continue;
        }
        if (!strcmp(part, "return")) strcpy(part, "enter");
        if (!strcmp(part, "esc")) strcpy(part, "escape");
        for (int i = 0; vow_ctl_keys[i]; i++) if (!strcmp(part, vow_ctl_keys[i])) { strcpy(key, part); return true; }
        return false;
    }
}

/* ---------- the named apps a function may see or control (from its effects; "" means any) ---------- */
static bool vow_ctl_app_is(const char *app, const char *want) {
    for (; *app && *want; app++, want++) { char a = *app, b = *want; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) return false; }
    return !*app && !*want;
}
static bool vow_ctl_in(const char *apps, const char *app) {
    if (!*apps) return true;
    char one[128];
    for (const char *p = apps; *p; ) {
        const char *c = strchr(p, ','); size_t n = c ? (size_t)(c - p) : strlen(p);
        if (n < sizeof one) { memcpy(one, p, n); one[n] = 0; if (vow_ctl_app_is(app, one)) return true; }
        p += n; if (*p == ',') p++;
    }
    return false;
}
static void vow_ctl_refuse(const char *fn, const char *what, const char *app, const char *effect, const char *apps, VOW_LOCP) {
    char m[700];
    snprintf(m, sizeof m, "%s: %s %s is not allowed: this function's %s effect names only %s; add it there if it should", fn, what, app, effect, apps);
    vow_panic(m, vf_, vl_);
}
static void vow_ctl_say(const char *fn, const char *why) { vow_flush(); fprintf(stderr, "%s: %s\n", fn, why); }

/* ---------- you always win, and the stop key ---------- */
static int64_t vow_ctl_last;            /* when this program last acted (vow_ev_now) */
static int64_t vow_ctl_last_escape;     /* when it last pressed Escape itself */
static bool vow_ctl_watching;
static int vow_ctl_stop_heard;          /* stop_events(): Escape is an event, not the end (atomic, as the next) */
static int vow_ctl_stopped;             /* it was pressed: nothing acts until control_resume() */
bool vow_ctl_is_stopped(void) { return __atomic_load_n(&vow_ctl_stopped, __ATOMIC_SEQ_CST) != 0; }
#ifdef _WIN32
static DWORD WINAPI vow_ctl_watch(LPVOID unused)
#else
static void *vow_ctl_watch(void *unused)
#endif
{
    (void)unused;
    bool held = false;
    for (;;) {
        bool down = vow_ctl_escape_down(), fresh = down && !held;       /* held down it is one press */
        held = down;
        if (fresh && vow_ev_now() - vow_ctl_last_escape > 500 && __atomic_load_n(&vow_ctl_stop_heard, __ATOMIC_SEQ_CST)) {
            __atomic_store_n(&vow_ctl_stopped, 1, __ATOMIC_SEQ_CST);
            __atomic_store_n(&vow_stop_due, 1, __ATOMIC_SEQ_CST);
            pthread_mutex_lock(&vow_job_mu); vow_ev_news++; pthread_cond_broadcast(&vow_ev_cv); pthread_mutex_unlock(&vow_job_mu);
            fprintf(stderr, "stopped: Escape was pressed: nothing is typed or clicked until the program is asked for more\n");
            vow_dt_audit("stop", "Escape", "ok");
        } else if (fresh && vow_ev_now() - vow_ctl_last_escape > 500) {
            vow_flush();
            fprintf(stderr, "stopped: Escape was pressed (the stop key for programs that control the computer)\n");
            vow_dt_audit("stop", "Escape", "ok");
            fflush(stderr);
            _exit(130);
        }
#ifdef _WIN32
        Sleep(40);
#else
        struct timespec t = { 0, 40 * 1000000L }; nanosleep(&t, NULL);
#endif
    }
#ifndef _WIN32
    return NULL;
#endif
}
static void vow_ctl_start_watch(void) {
    if (vow_ctl_watching) return;
    vow_ctl_watching = true;
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, vow_ctl_watch, NULL, 0, NULL); if (h) CloseHandle(h);
#else
    pthread_t t; if (pthread_create(&t, NULL, vow_ctl_watch, NULL) == 0) pthread_detach(t);
#endif
}
/* waits while the person is using the computer: input newer than this program's own last action */
static void vow_ctl_yield(void) {
    bool said = false;
    while (!vow_ctl_is_stopped()) {
        int64_t idle = vow_ctl_idle_ms();
        if (idle < 0) return;
        int64_t ours = vow_ctl_last ? vow_ev_now() - vow_ctl_last : INT64_MAX;
        if (idle >= 1500 || idle + 150 >= ours) return;
        if (!said) { said = true; vow_ctl_say("control", "waiting: you are using the computer (it goes on 1.5 s after you stop)"); }
#ifdef _WIN32
        Sleep(100);
#else
        struct timespec t = { 0, 100 * 1000000L }; nanosleep(&t, NULL);
#endif
    }
}
/* before each action: the stop key is watched, the person goes first, VOW_CONFIRM may say no */
static bool vow_ctl_begin(const char *action, const char *detail) {
    vow_ctl_start_watch();
    vow_ctl_yield();
    if (vow_ctl_is_stopped()) { vow_ctl_say(action, "not done: Escape was pressed"); vow_dt_audit(action, detail, "stopped"); return false; }
    return vow_dt_allow(action, detail);
}
/* stop_events(): from now on Escape is a "stop" event; control_resume(): the person asked for more, so actions work again */
static void vow_ctl_stop_events(const char *apps, VOW_LOCP) { (void)apps; (void)vf_; (void)vl_; __atomic_store_n(&vow_ctl_stop_heard, 1, __ATOMIC_SEQ_CST); }
static void vow_ctl_control_resume(const char *apps, VOW_LOCP) {
    (void)apps; (void)vf_; (void)vl_;
    __atomic_store_n(&vow_ctl_stopped, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&vow_stop_due, 0, __ATOMIC_SEQ_CST);      /* what they ask for now is newer than that press */
}
static bool vow_ctl_end(const char *action, const char *detail, bool ok) { vow_ctl_last = vow_ev_now(); return vow_dt_done(action, detail, ok); }

/* ---------- windows ---------- */
static VowCtlWin *vow_ctl_wins(int *n, char *why) {
    VowCtlWin *w = (VowCtlWin *)calloc(VOW_CTL_WINDOWS, sizeof *w);
    *n = 0;
    if (!w) { snprintf(why, 300, "out of memory"); return NULL; }
    if (!vow_ctl_list(w, n, why)) { free(w); return NULL; }
    return w;
}
/* the front window of an app, or NULL: the first one with room to work in. An app may keep a button or a badge floating
   over everything, which is a window too and always first; it is the app's window only when there is no other */
#define VOW_CTL_SMALL 100
static const VowCtlWin *vow_ctl_front_of(const VowCtlWin *w, int n, const char *app) {
    const VowCtlWin *small = NULL;
    for (int i = 0; i < n; i++) {
        if (!vow_ctl_app_is(w[i].app, app)) continue;
        if (w[i].w >= VOW_CTL_SMALL && w[i].h >= VOW_CTL_SMALL) return &w[i];
        if (!small) small = &w[i];
    }
    return small;
}
static const VowCtlWin *vow_ctl_focused(const VowCtlWin *w, int n) {
    for (int i = 0; i < n; i++) if (w[i].focused) return &w[i];
    return NULL;
}

static VS_u8 vow_ctl_windows(VowArena *a, const char *apps, VOW_LOCP) {
    char why[300] = ""; int n;
    VowCtlWin *w = vow_ctl_wins(&n, why);
    if (!w) { vow_ctl_say("windows", why); vow_dt_audit("windows", "", "failed"); VS_u8 e = vow_str_new(a, 2, vf_, vl_); memcpy(e.ptr, "[]", 2); return e; }
    VowMB b = {0}; vmb_str(&b, "["); int shown = 0;
    for (int i = 0; i < n; i++) {
        if (!vow_ctl_in(apps, w[i].app)) continue;
        char num[160];
        if (shown++) vmb_str(&b, ",");
        VS_u8 ap = { (uint8_t *)w[i].app, (int64_t)strlen(w[i].app) }, ti = { (uint8_t *)w[i].title, (int64_t)strlen(w[i].title) };
        vmb_str(&b, "{\"app\":"); vmb_q(&b, ap); vmb_str(&b, ",\"title\":"); vmb_q(&b, ti);
        snprintf(num, sizeof num, ",\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"focused\":%s}", w[i].x, w[i].y, w[i].w, w[i].h, w[i].focused ? "true" : "false");
        vmb_str(&b, num);
    }
    vmb_str(&b, "]"); free(w);
    char d[32]; snprintf(d, sizeof d, "%d windows", shown); vow_dt_audit("windows", d, "ok");
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(r.ptr, b.p, b.n); free(b.p); return r;
}

static VS_u8 vow_ctl_screen_size(VowArena *a, VOW_LOCP) {
    int w = 0, h = 0; char why[300] = "", out[80];
    if (!vow_ctl_size(&w, &h, why)) vow_ctl_say("screen_size", why);
    int n = snprintf(out, sizeof out, "{\"width\":%d,\"height\":%d}", w, h);
    VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, out, (size_t)n); return r;
}

/* ---------- PNG: pixels scaled down by averaging, rows filtered with Sub, then zlib (vow_zip.h's deflate) ---------- */
static void vow_png_be(VowRxB *b, uint32_t v) { uint8_t q[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; vow_rxb(b, (const char *)q, 4); }
static void vow_png_chunk(VowRxB *b, const char *type, const uint8_t *d, size_t n) {
    vow_png_be(b, (uint32_t)n);
    size_t at = b->n; vow_rxb(b, (const char *)type, 4); if (n) vow_rxb(b, (const char *)d, n);
    vow_png_be(b, vow_crc32((const uint8_t *)b->p + at, n + 4));
}
static VowRxB vow_png(const uint8_t *rgba, int w, int h) {
    size_t row = (size_t)w * 4 + 1;
    uint8_t *f = (uint8_t *)malloc(row * (size_t)h);
    VowRxB out = { NULL, 0, 0 };
    if (!f) return out;
    for (int y = 0; y < h; y++) {
        uint8_t *d = f + row * (size_t)y; const uint8_t *s = rgba + (size_t)w * 4 * (size_t)y;
        d[0] = 1;                                                                 /* Sub: each byte minus the one to its left */
        for (int i = 0; i < w * 4; i++) d[1 + i] = (uint8_t)(s[i] - (i >= 4 ? s[i - 4] : 0));
    }
    VowRxB z = { NULL, 0, 0 };
    uint8_t zh[2] = { 0x78, 0x01 }; vow_rxb(&z, (const char *)zh, 2);
    vow_deflate(f, row * (size_t)h, &z);
    uint32_t a1 = 1, a2 = 0;
    for (size_t i = 0; i < row * (size_t)h; i++) { a1 = (a1 + f[i]) % 65521; a2 = (a2 + a1) % 65521; }
    vow_png_be(&z, (a2 << 16) | a1);
    free(f);
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    vow_rxb(&out, (const char *)sig, 8);
    uint8_t ih[13] = { 0 };
    ih[0] = (uint8_t)(w >> 24); ih[1] = (uint8_t)(w >> 16); ih[2] = (uint8_t)(w >> 8); ih[3] = (uint8_t)w;
    ih[4] = (uint8_t)(h >> 24); ih[5] = (uint8_t)(h >> 16); ih[6] = (uint8_t)(h >> 8); ih[7] = (uint8_t)h;
    ih[8] = 8; ih[9] = 6;                                                         /* 8 bits, RGBA */
    vow_png_chunk(&out, "IHDR", ih, 13);
    vow_png_chunk(&out, "IDAT", (const uint8_t *)z.p, z.n);
    vow_png_chunk(&out, "IEND", NULL, 0);
    free(z.p);
    return out;
}
/* box-average down to nw x nh */
static uint8_t *vow_ctl_shrink(const uint8_t *s, int w, int h, int nw, int nh) {
    uint8_t *d = (uint8_t *)malloc((size_t)nw * (size_t)nh * 4);
    if (!d) return NULL;
    for (int y = 0; y < nh; y++) {
        int y0 = (int)((int64_t)y * h / nh), y1 = (int)((int64_t)(y + 1) * h / nh); if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < nw; x++) {
            int x0 = (int)((int64_t)x * w / nw), x1 = (int)((int64_t)(x + 1) * w / nw); if (x1 <= x0) x1 = x0 + 1;
            uint32_t acc[4] = { 0 }, cnt = 0;
            for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
                const uint8_t *p = s + ((size_t)yy * (size_t)w + (size_t)xx) * 4;
                acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; acc[3] += p[3]; cnt++;
            }
            uint8_t *q = d + ((size_t)y * (size_t)nw + (size_t)x) * 4;
            for (int c = 0; c < 4; c++) q[c] = (uint8_t)(acc[c] / cnt);
        }
    }
    return d;
}

/* screen_shot(app, max_width): a PNG of the whole screen (app "") or of app's front window; max_width 0 keeps the
   screen's own size, so its pixels are places to click */
static VS_u8 vow_ctl_screen_shot(VowArena *a, VS_u8 app, int64_t max_width, const char *apps, VOW_LOCP) {
    if (max_width < 0 || max_width > 16384) vow_panic("screen_shot: max_width is 0 (the screen's own size) up to 16384", vf_, vl_);
    if (app.len > 120 || vow_dt_has_nul(app)) vow_panic("screen_shot: the app name is at most 120 bytes", vf_, vl_);
    char *nm = vow_dt_cstr(app), why[300] = "", detail[160];
    if (!*nm && *apps) vow_ctl_refuse("screen_shot", "the whole screen", "(app \"\")", "Screen", apps, vf_, vl_);
    if (*nm && !vow_ctl_in(apps, nm)) vow_ctl_refuse("screen_shot", "app", nm, "Screen", apps, vf_, vl_);
    snprintf(detail, sizeof detail, "%s", *nm ? nm : "the whole screen");
    VS_u8 r = { (uint8_t *)"", 0 };
    uint8_t *px = NULL; int w = 0, h = 0; bool ok = false;
    if (*nm) {
        int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
        const VowCtlWin *t = ws ? vow_ctl_front_of(ws, n, nm) : NULL;
        if (ws && !t) snprintf(why, sizeof why, "%s has no window on screen", nm);
        if (t) ok = vow_ctl_grab(t, &px, &w, &h, why);
        free(ws);
    } else ok = vow_ctl_grab(NULL, &px, &w, &h, why);
    if (ok && max_width > 0 && w > max_width) {
        int nh = (int)((int64_t)h * max_width / w); if (nh < 1) nh = 1;
        uint8_t *s = vow_ctl_shrink(px, w, h, (int)max_width, nh);
        free(px); px = s; w = (int)max_width; h = nh; ok = px != NULL;
    }
    if (ok) {
        VowRxB png = vow_png(px, w, h);
        if (png.p) { r = vow_str_new(a, (int64_t)png.n, vf_, vl_); memcpy(r.ptr, png.p, png.n); free(png.p); }
        else { ok = false; snprintf(why, sizeof why, "out of memory"); }
    }
    free(px);
    if (!ok) vow_ctl_say("screen_shot", why);
    vow_dt_done("screen_shot", detail, ok);
    free(nm);
    return r;
}

/* ---------- acting ---------- */
/* front_app: the app the person is using, not counting this program: the frontmost window of another process.
   While this program's own window or menu bar popover is in front, that is the app they came from. "" if there is
   none, or if this function may not see it (Screen("app") names others). */
static VS_u8 vow_ctl_front_app(VowArena *a, const char *apps, VOW_LOCP) {
    char why[300] = ""; int n;
    VowCtlWin *w = vow_ctl_wins(&n, why);
    const char *got = "";
#ifdef _WIN32
    int me = (int)GetCurrentProcessId();
#else
    int me = (int)getpid();
#endif
    for (int i = 0; w && i < n; i++) if (w[i].pid != me && w[i].app[0]) { got = w[i].app; break; }
    if (!w) vow_ctl_say("front_app", why);
    if (*got && !vow_ctl_in(apps, got)) got = "";
    vow_dt_audit("front_app", got, w ? "ok" : "failed");
    VS_u8 r = vow_str_new(a, (int64_t)strlen(got), vf_, vl_);
    memcpy(r.ptr, got, strlen(got));
    free(w);
    return r;
}

static bool vow_ctl_window_focus(VS_u8 app, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("window_focus: the app name is 1 to 120 bytes", vf_, vl_);
    char *nm = vow_dt_cstr(app), why[300] = "";
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("window_focus", "app", nm, "Control", apps, vf_, vl_);
    bool ok = false;
    if (vow_ctl_begin("window_focus", nm)) {
        int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
        const VowCtlWin *t = ws ? vow_ctl_front_of(ws, n, nm) : NULL;
        if (ws && !t) snprintf(why, sizeof why, "%s has no window on screen", nm);
        if (t) ok = vow_ctl_raise(t, why);
        free(ws);
        if (ok) {                                   /* a window just brought forward takes a moment to take keys */
#ifdef _WIN32
            Sleep(300);
#else
            struct timespec st = { 0, 300 * 1000000L }; nanosleep(&st, NULL);
#endif
        }
        if (!ok) vow_ctl_say("window_focus", why);
        vow_ctl_end("window_focus", nm, ok);
    }
    free(nm);
    return ok;
}
static bool vow_ctl_window_place(VS_u8 app, int64_t x, int64_t y, int64_t width, int64_t height, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("window_place: the app name is 1 to 120 bytes", vf_, vl_);
    if (x < -100000 || x > 100000 || y < -100000 || y > 100000) vow_panic("window_place: x and y are screen coordinates", vf_, vl_);
    if (width < 1 || width > 100000 || height < 1 || height > 100000) vow_panic("window_place: width and height are 1 to 100000", vf_, vl_);
    char *nm = vow_dt_cstr(app), why[300] = "", detail[200];
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("window_place", "app", nm, "Control", apps, vf_, vl_);
    const int r[4] = { (int)x, (int)y, (int)width, (int)height };
    snprintf(detail, sizeof detail, "%s: %d,%d %dx%d", nm, r[0], r[1], r[2], r[3]);
    bool ok = false;
    if (vow_ctl_begin("window_place", detail)) {
        ok = vow_ctl_place(nm, r, why);
        if (!ok) vow_ctl_say("window_place", why);
        vow_ctl_end("window_place", detail, ok);
    }
    free(nm);
    return ok;
}
static VS_u8 vow_ctl_screen_room(VowArena *a, VS_u8 app, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("screen_room: the app name is 1 to 120 bytes", vf_, vl_);
    char *nm = vow_dt_cstr(app), why[300] = "", out[120];
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("screen_room", "app", nm, "Screen", apps, vf_, vl_);
    int r[4] = { 0, 0, 0, 0 }, n = 0;
    bool ok = vow_ctl_room(nm, r, why);
    if (ok) n = snprintf(out, sizeof out, "{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}", r[0], r[1], r[2], r[3]);
    else vow_ctl_say("screen_room", why);
    vow_dt_done("screen_room", nm, ok);
    free(nm);
    VS_u8 o = vow_str_new(a, n, vf_, vl_); memcpy(o.ptr, out, (size_t)n); return o;
}
/* with named apps, the app in front must be one of them (and a click must land in its window) */
static bool vow_ctl_front_ok(const char *fn, const char *apps, bool point, int x, int y, char *front, size_t fn_n) {
    char why[300] = ""; int n;
    VowCtlWin *ws = vow_ctl_wins(&n, why);
    if (!ws) { vow_ctl_say(fn, why); return false; }
    const VowCtlWin *f = vow_ctl_focused(ws, n);
    snprintf(front, fn_n, "%s", f ? f->app : "");
    bool ok = true;
    if (*apps) {
        if (!f || !vow_ctl_in(apps, f->app)) {
            char m[500]; snprintf(m, sizeof m, "refused: %s is in front, and this function may only control %s (window_focus brings one forward)", f ? f->app : "no app", apps);
            vow_ctl_say(fn, m); ok = false;
        } else if (point && !(x >= f->x && y >= f->y && x < f->x + f->w && y < f->y + f->h)) {
            char m[300]; snprintf(m, sizeof m, "refused: %d,%d is outside %s's window", x, y, f->app);
            vow_ctl_say(fn, m); ok = false;
        }
    }
    free(ws);
    return ok;
}
static bool vow_ctl_mouse_click(int64_t x, int64_t y, const char *apps, VOW_LOCP) {
    if (x < -100000 || x > 100000 || y < -100000 || y > 100000) vow_panic("mouse_click: x and y are screen coordinates", vf_, vl_);
    char detail[200], front[128], why[300] = "";
    bool ok = false;
    if (!vow_ctl_front_ok("mouse_click", apps, true, (int)x, (int)y, front, sizeof front)) {
        snprintf(detail, sizeof detail, "%lld,%lld", (long long)x, (long long)y); vow_dt_audit("mouse_click", detail, "refused"); return false;
    }
    snprintf(detail, sizeof detail, "%lld,%lld in %s", (long long)x, (long long)y, *front ? front : "the screen");
    if (vow_ctl_begin("mouse_click", detail)) {
        ok = vow_ctl_click_at((int)x, (int)y, why);
        if (!ok) vow_ctl_say("mouse_click", why);
        vow_ctl_end("mouse_click", detail, ok);
    }
    return ok;
}
static bool vow_ctl_type_text(VS_u8 text, const char *apps, VOW_LOCP) {
    if (text.len > 65536 || vow_dt_has_nul(text)) vow_panic("type_text: at most 64 KB of text, with no zero byte", vf_, vl_);
    char detail[200], front[128], why[300] = "";
    if (!vow_ctl_front_ok("type_text", apps, false, 0, 0, front, sizeof front)) { vow_dt_audit("type_text", "", "refused"); return false; }
    snprintf(detail, sizeof detail, "%lld bytes in %s", (long long)text.len, *front ? front : "the front app");
    bool ok = false;
    if (vow_ctl_begin("type_text", detail)) {
        char *t = vow_dt_cstr(text);
        ok = t && vow_ctl_type_utf8(t, why);
        free(t);
        if (!ok) vow_ctl_say("type_text", why);
        vow_ctl_end("type_text", detail, ok);
    }
    return ok;
}
static bool vow_ctl_press_keys(VS_u8 keys, const char *apps, VOW_LOCP) {
    char combo[64], key[16]; int mods;
    if (keys.len < 1 || keys.len > 60 || vow_dt_has_nul(keys)) vow_panic("press_keys: give keys like \"enter\", \"mod+s\" or \"ctrl+shift+t\"", vf_, vl_);
    memcpy(combo, keys.ptr, (size_t)keys.len); combo[keys.len] = 0;
    if (!vow_ctl_parse_keys(combo, &mods, key)) {
        char m[300]; snprintf(m, sizeof m, "press_keys: \"%s\" is not a key: use letters, digits, enter, tab, space, escape, backspace, "
                                           "delete, arrows (left...), home, end, pageup, pagedown, f1-f12, joined by + to cmd, ctrl, alt, shift or mod", combo);
        vow_panic(m, vf_, vl_);
    }
    char detail[200], front[128], why[300] = "";
    if (!vow_ctl_front_ok("press_keys", apps, false, 0, 0, front, sizeof front)) { vow_dt_audit("press_keys", combo, "refused"); return false; }
    snprintf(detail, sizeof detail, "%s in %s", combo, *front ? front : "the front app");
    bool ok = false;
    if (vow_ctl_begin("press_keys", detail)) {
        if (!strcmp(key, "escape")) vow_ctl_last_escape = vow_ev_now();
        ok = vow_ctl_key(mods, key, why);
        if (!strcmp(key, "escape")) vow_ctl_last_escape = vow_ev_now();
        if (!ok) vow_ctl_say("press_keys", why);
        vow_ctl_end("press_keys", detail, ok);
    }
    return ok;
}

/* ---------- buttons and fields by name (Accessibility, UI Automation, AT-SPI) ---------- */
static VS_u8 vow_ctl_ui_find(VowArena *a, VS_u8 app, VS_u8 text, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("ui_find: the app name is 1 to 120 bytes", vf_, vl_);
    if (text.len > 200 || vow_dt_has_nul(text)) vow_panic("ui_find: the text is at most 200 bytes", vf_, vl_);
    char *nm = vow_dt_cstr(app), *tx = vow_dt_cstr(text), why[300] = "", detail[200];
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("ui_find", "app", nm, "Screen", apps, vf_, vl_);
    VowMB b = {0}; int count = 0; bool ok = false;
    vmb_str(&b, "[");
    int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
    const VowCtlWin *t = ws ? vow_ctl_front_of(ws, n, nm) : NULL;
    if (ws && !t) snprintf(why, sizeof why, "%s has no window on screen", nm);
    if (t) ok = vow_ctl_find(t, tx, &b, &count, why);
    free(ws);
    vmb_str(&b, "]");
    if (!ok) { vow_ctl_say("ui_find", why); b.n = 0; vmb_str(&b, "[]"); }
    snprintf(detail, sizeof detail, "%s: %d found", nm, count);
    vow_dt_done("ui_find", detail, ok);
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(r.ptr, b.p, b.n);
    free(b.p); free(nm); free(tx);
    return r;
}
static bool vow_ctl_ui_press(VS_u8 app, VS_u8 name, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("ui_press: the app name is 1 to 120 bytes", vf_, vl_);
    if (name.len < 1 || name.len > 200 || vow_dt_has_nul(name)) vow_panic("ui_press: the name is 1 to 200 bytes", vf_, vl_);
    char *nm = vow_dt_cstr(app), *bt = vow_dt_cstr(name), why[300] = "", detail[400];
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("ui_press", "app", nm, "Control", apps, vf_, vl_);
    snprintf(detail, sizeof detail, "%s: %s", nm, bt);
    bool ok = false;
    if (vow_ctl_begin("ui_press", detail)) {
        int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
        const VowCtlWin *t = ws ? vow_ctl_front_of(ws, n, nm) : NULL;
        if (ws && !t) snprintf(why, sizeof why, "%s has no window on screen", nm);
        int r[4] = { 0, 0, 0, 0 }, got = t ? vow_ctl_press(t, bt, r, why) : 0;
        free(ws);
        if (got == 2 && r[2] > 0 && r[3] > 0) got = vow_ctl_click_at(r[0] + r[2] / 2, r[1] + r[3] / 2, why) ? 1 : 0;   /* as a person would */
        ok = got == 1;
        if (!ok) vow_ctl_say("ui_press", why);
        vow_ctl_end("ui_press", detail, ok);
    }
    free(nm); free(bt);
    return ok;
}

/* ---------- reading and scrolling another app's window, without bringing it forward ---------- */
static VS_u8 vow_ctl_ui_text(VowArena *a, VS_u8 app, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("ui_text: the app name is 1 to 120 bytes", vf_, vl_);
    char *nm = vow_dt_cstr(app), why[300] = "", detail[200];
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("ui_text", "app", nm, "Screen", apps, vf_, vl_);
    VowCtlText *t = (VowCtlText *)calloc(1, sizeof *t);
    bool ok = false;
    int n; VowCtlWin *ws = t ? vow_ctl_wins(&n, why) : NULL;
    const VowCtlWin *w = ws ? vow_ctl_front_of(ws, n, nm) : NULL;
    if (!t) snprintf(why, sizeof why, "out of memory");
    else if (ws && !w) snprintf(why, sizeof why, "%s has no window on screen", nm);
    if (w) ok = vow_ctl_text(w, t, why);
    free(ws);
    if (!ok) vow_ctl_say("ui_text", why);
    snprintf(detail, sizeof detail, "%s: %d lines%s", nm, t && ok ? t->lines : 0, t && t->full ? " (cut at 60 KB)" : "");
    vow_dt_done("ui_text", detail, ok);
    size_t len = t && ok ? t->b.n : 0;
    VS_u8 r = vow_str_new(a, (int64_t)len, vf_, vl_);
    if (len) memcpy(r.ptr, t->b.p, len);
    if (t) { free(t->b.p); free(t); }
    free(nm);
    return r;
}
static bool vow_ctl_ui_scroll(VS_u8 app, int64_t pages, const char *apps, VOW_LOCP) {
    if (app.len < 1 || app.len > 120 || vow_dt_has_nul(app)) vow_panic("ui_scroll: the app name is 1 to 120 bytes", vf_, vl_);
    if (pages < -100 || pages > 100) vow_panic("ui_scroll: pages is -100 to 100 (negative scrolls up)", vf_, vl_);
    char *nm = vow_dt_cstr(app), why[300] = "", detail[200];
    if (!vow_ctl_in(apps, nm)) vow_ctl_refuse("ui_scroll", "app", nm, "Control", apps, vf_, vl_);
    snprintf(detail, sizeof detail, "%s: %lld pages", nm, (long long)pages);
    bool ok = pages == 0;
    if (pages && vow_ctl_begin("ui_scroll", detail)) {
        int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
        const VowCtlWin *w = ws ? vow_ctl_front_of(ws, n, nm) : NULL;
        if (ws && !w) snprintf(why, sizeof why, "%s has no window on screen", nm);
        if (w) ok = vow_ctl_scroll(w, (int)pages, why);
        free(ws);
        if (!ok) vow_ctl_say("ui_scroll", why);
        vow_ctl_end("ui_scroll", detail, ok);
    }
    free(nm);
    return ok;
}

/* ---------- element JSON, shared by the backends ---------- */
static void vow_ctl_elem(VowMB *b, int *count, const char *role, const char *name, int x, int y, int w, int h) {
    char num[120];
    if ((*count)++) vmb_str(b, ",");
    VS_u8 r = { (uint8_t *)role, (int64_t)strlen(role) }, n = { (uint8_t *)name, (int64_t)strlen(name) };
    vmb_str(b, "{\"role\":"); vmb_q(b, r); vmb_str(b, ",\"name\":"); vmb_q(b, n);
    snprintf(num, sizeof num, ",\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}", x, y, w, h);
    vmb_str(b, num);
}
/* does name have text in it, any case ("" matches every named element) */
static bool vow_ctl_has(const char *name, const char *text) {
    if (!*name) return false;
    size_t tn = strlen(text);
    for (const char *p = name; *p; p++) {
        size_t k = 0;
        while (k < tn && p[k]) { char a = p[k], c = text[k]; if (a >= 'A' && a <= 'Z') a += 32; if (c >= 'A' && c <= 'Z') c += 32; if (a != c) break; k++; }
        if (k == tn) return true;
    }
    return tn == 0;
}

/* =============================== macOS: runtime/vow_control_mac.m =============================== */
#if defined(__APPLE__) && !defined(VOW_IOS)
bool vow_mac_list(VowCtlWin *out, int *n, int max, char *why);
bool vow_mac_grab(const VowCtlWin *w, uint8_t **rgba, int *pw, int *ph, char *why);
bool vow_mac_size(int *w, int *h);
bool vow_mac_raise(const VowCtlWin *w, char *why);
bool vow_mac_place(const char *app, const int r[4], char *why);
bool vow_mac_room(const char *app, int r[4], char *why);
bool vow_mac_click(int x, int y, char *why);
bool vow_mac_type(const char *s, char *why);
bool vow_mac_key(int mods, const char *key, char *why);
int64_t vow_mac_idle_ms(void);
bool vow_mac_escape_down(void);
bool vow_mac_find(const VowCtlWin *w, const char *text, VowMB *json, int *count, char *why);
int vow_mac_press(const VowCtlWin *w, const char *name, int r[4], char *why);
/* the .m file builds its answers with these */
void vow_mac_elem(VowMB *b, int *count, const char *role, const char *name, int x, int y, int w, int h) { vow_ctl_elem(b, count, role, name, x, y, w, h); }
bool vow_mac_has(const char *name, const char *text) { return vow_ctl_has(name, text); }
static bool vow_ctl_list(VowCtlWin *out, int *n, char *why) { return vow_mac_list(out, n, VOW_CTL_WINDOWS, why); }
static bool vow_ctl_grab(const VowCtlWin *w, uint8_t **rgba, int *pw, int *ph, char *why) { return vow_mac_grab(w, rgba, pw, ph, why); }
static bool vow_ctl_size(int *w, int *h, char *why) { (void)why; return vow_mac_size(w, h); }
static bool vow_ctl_raise(const VowCtlWin *w, char *why) { return vow_mac_raise(w, why); }
static bool vow_ctl_place(const char *app, const int r[4], char *why) { return vow_mac_place(app, r, why); }
static bool vow_ctl_room(const char *app, int r[4], char *why) { return vow_mac_room(app, r, why); }
static bool vow_ctl_click_at(int x, int y, char *why) { return vow_mac_click(x, y, why); }
static bool vow_ctl_type_utf8(const char *s, char *why) { return vow_mac_type(s, why); }
static bool vow_ctl_key(int mods, const char *key, char *why) { return vow_mac_key(mods, key, why); }
static int64_t vow_ctl_idle_ms(void) { return vow_mac_idle_ms(); }
static bool vow_ctl_escape_down(void) { return vow_mac_escape_down(); }
static bool vow_ctl_find(const VowCtlWin *w, const char *text, VowMB *json, int *count, char *why) { return vow_mac_find(w, text, json, count, why); }
static int vow_ctl_press(const VowCtlWin *w, const char *name, int r[4], char *why) { return vow_mac_press(w, name, r, why); }
bool vow_mac_text(const VowCtlWin *w, void *out, int *lines, char *why);
bool vow_mac_scroll(const VowCtlWin *w, int pages, char *why);
bool vow_mac_line(void *out, const char *s, size_t n) { return vow_ctl_line((VowCtlText *)out, s, n); }
static bool vow_ctl_text(const VowCtlWin *w, VowCtlText *out, char *why) { return vow_mac_text(w, out, &out->lines, why); }
static bool vow_ctl_scroll(const VowCtlWin *w, int pages, char *why) { return vow_mac_scroll(w, pages, why); }

/* =============================== Windows =============================== */
#elif defined(_WIN32)
#define COBJMACROS
#include <initguid.h>
#include <uiautomation.h>

static void vow_win_ready(void) {
    static bool done;
    if (done) return;
    done = true;
    SetProcessDPIAware();                       /* coordinates and screenshots in real pixels */
}
static void vow_win_utf8(const wchar_t *w, char *out, int n) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL)) out[0] = 0;
}
typedef struct { VowCtlWin *out; int n, max; HWND front; } VowWinEnum;
static BOOL CALLBACK vow_win_each(HWND h, LPARAM lp) {
    VowWinEnum *e = (VowWinEnum *)lp;
    if (e->n >= e->max || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) || (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    wchar_t title[256]; if (GetWindowTextW(h, title, 256) <= 0) return TRUE;
    RECT r; if (!GetWindowRect(h, &r) || r.right <= r.left || r.bottom <= r.top) return TRUE;
    VowCtlWin *w = &e->out[e->n];
    memset(w, 0, sizeof *w);
    vow_win_utf8(title, w->title, sizeof w->title);
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p) {
        wchar_t path[MAX_PATH]; DWORD len = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &len)) {
            wchar_t *base = wcsrchr(path, L'\\'); base = base ? base + 1 : path;
            wchar_t *dot = wcsrchr(base, L'.'); if (dot && !_wcsicmp(dot, L".exe")) *dot = 0;
            vow_win_utf8(base, w->app, sizeof w->app);
        }
        CloseHandle(p);
    }
    w->id = (uint64_t)(uintptr_t)h; w->pid = (int)pid; w->x = r.left; w->y = r.top; w->w = r.right - r.left; w->h = r.bottom - r.top;
    w->focused = h == e->front;
    e->n++;
    return TRUE;
}
static bool vow_ctl_list(VowCtlWin *out, int *n, char *why) {
    (void)why; vow_win_ready();
    VowWinEnum e = { out, 0, VOW_CTL_WINDOWS, GetForegroundWindow() };
    EnumWindows(vow_win_each, (LPARAM)&e);                /* top to bottom */
    *n = e.n;
    return true;
}
static bool vow_ctl_size(int *w, int *h, char *why) { (void)why; vow_win_ready(); *w = GetSystemMetrics(SM_CXSCREEN); *h = GetSystemMetrics(SM_CYSCREEN); return *w > 0; }
static bool vow_ctl_grab(const VowCtlWin *t, uint8_t **rgba, int *pw, int *ph, char *why) {
    vow_win_ready();
    int w, h; if (t) { w = t->w; h = t->h; } else if (!vow_ctl_size(&w, &h, why)) { snprintf(why, 300, "no screen"); return false; }
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    HBITMAP bm = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    bool ok = t ? PrintWindow((HWND)(uintptr_t)t->id, mem, 2 /* PW_RENDERFULLCONTENT */) : BitBlt(mem, 0, 0, w, h, screen, 0, 0, SRCCOPY | CAPTUREBLT);
    uint8_t *px = ok ? (uint8_t *)malloc((size_t)w * (size_t)h * 4) : NULL;
    if (px) {
        BITMAPINFO bi; memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;   /* top-down */
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        ok = GetDIBits(mem, bm, 0, (UINT)h, px, &bi, DIB_RGB_COLORS) == h;
        for (size_t i = 0; ok && i < (size_t)w * (size_t)h; i++) { uint8_t b = px[i * 4]; px[i * 4] = px[i * 4 + 2]; px[i * 4 + 2] = b; px[i * 4 + 3] = 255; }
    }
    SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem); ReleaseDC(NULL, screen);
    if (!ok || !px) { free(px); snprintf(why, 300, "could not capture the screen (is this a desktop session?)"); return false; }
    *rgba = px; *pw = w; *ph = h;
    return true;
}
static bool vow_ctl_raise(const VowCtlWin *t, char *why) {
    HWND h = (HWND)(uintptr_t)t->id;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    INPUT alt[2]; memset(alt, 0, sizeof alt);            /* Windows lets the program that last had input bring a window forward */
    alt[0].type = alt[1].type = INPUT_KEYBOARD; alt[0].ki.wVk = alt[1].ki.wVk = VK_MENU; alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, alt, sizeof(INPUT));
    SetForegroundWindow(h);
    for (int i = 0; i < 20 && GetForegroundWindow() != h; i++) Sleep(25);
    if (GetForegroundWindow() != h) { snprintf(why, 300, "Windows would not bring %s forward", t->app); return false; }
    return true;
}
/* the front window of app, minimised ones included: the list leaves out owned and tool windows */
static HWND vow_win_of(const char *app, char *why) {
    int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
    const VowCtlWin *t = ws ? vow_ctl_front_of(ws, n, app) : NULL;
    if (ws && !t) snprintf(why, 300, "%s has no window", app);
    HWND h = t ? (HWND)(uintptr_t)t->id : NULL;
    free(ws);
    return h;
}
/* where h is once it has stopped moving, waiting at most a second */
static RECT vow_win_settled(HWND h) {
    RECT was = { 0, 0, 0, 0 }, r = was;
    GetWindowRect(h, &was);
    for (int i = 0, same = 0; i < 40 && same < 4; i++) { Sleep(25); GetWindowRect(h, &r); same = EqualRect(&r, &was) ? same + 1 : 0; was = r; }
    return was;
}
static bool vow_ctl_place(const char *app, const int r[4], char *why) {
    HWND h = vow_win_of(app, why);
    if (!h) return false;
    /* every change is posted, never sent: this program's own window belongs to a thread that may be waiting for this one */
    for (int i = 0; i < 2 && (IsIconic(h) || IsZoomed(h)); i++) {       /* a minimised window may come back maximised */
        ShowWindowAsync(h, SW_SHOWNOACTIVATE);
        for (int k = 0; k < 40 && (i ? IsZoomed(h) : IsIconic(h) || IsZoomed(h)); k++) Sleep(25);
    }
    RECT got = { 0, 0, 0, 0 };
    for (int i = 0; i < 3; i++) {                /* again when a screen with another scale made the window resize itself */
        if (!SetWindowPos(h, NULL, r[0], r[1], r[2], r[3], SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS)) {
            snprintf(why, 300, "Windows would not move %s (error %lu)", app, (unsigned long)GetLastError()); return false;
        }
        RECT last = got; got = vow_win_settled(h);
        if (EqualRect(&got, &last) || (got.left == r[0] && got.top == r[1] && got.right - got.left == r[2] && got.bottom - got.top == r[3])) break;
    }
    if (abs((int)got.left - r[0]) <= 2 && abs((int)got.top - r[1]) <= 2) return true;
    snprintf(why, 300, "Windows kept %s at %ld,%ld", app, (long)got.left, (long)got.top);
    return false;
}
static bool vow_ctl_room(const char *app, int r[4], char *why) {
    HWND h = vow_win_of(app, why);
    if (!h) return false;
    MONITORINFO m; memset(&m, 0, sizeof m); m.cbSize = sizeof m;
    if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &m)) { snprintf(why, 300, "Windows did not say how big the screen is"); return false; }
    r[0] = m.rcWork.left; r[1] = m.rcWork.top; r[2] = m.rcWork.right - m.rcWork.left; r[3] = m.rcWork.bottom - m.rcWork.top;
    return true;
}
static bool vow_ctl_click_at(int x, int y, char *why) {
    vow_win_ready();
    if (!SetCursorPos(x, y)) { snprintf(why, 300, "could not move the mouse"); return false; }
    INPUT in[2]; memset(in, 0, sizeof in);
    in[0].type = in[1].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN; in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    if (SendInput(2, in, sizeof(INPUT)) != 2) { snprintf(why, 300, "Windows refused the click (a higher-privilege window is in front?)"); return false; }
    return true;
}
static bool vow_win_send_vk(WORD vk, bool up) {
    INPUT in; memset(&in, 0, sizeof in); in.type = INPUT_KEYBOARD; in.ki.wVk = vk; in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    return SendInput(1, &in, sizeof(INPUT)) == 1;
}
static bool vow_ctl_type_utf8(const char *s, char *why) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1));
    if (!w || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) { free(w); snprintf(why, 300, "the text is not UTF-8"); return false; }
    bool ok = true;
    for (int i = 0; ok && w[i]; i++) {
        if (vow_ctl_is_stopped()) { free(w); snprintf(why, 300, "Escape was pressed"); return false; }
        if (w[i] == L'\r') continue;
        if (w[i] == L'\n') { ok = vow_win_send_vk(VK_RETURN, false) && vow_win_send_vk(VK_RETURN, true); continue; }
        INPUT in[2]; memset(in, 0, sizeof in);
        in[0].type = in[1].type = INPUT_KEYBOARD; in[0].ki.wScan = in[1].ki.wScan = w[i];
        in[0].ki.dwFlags = KEYEVENTF_UNICODE; in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        ok = SendInput(2, in, sizeof(INPUT)) == 2;
        Sleep(4);                                   /* at a typist's pace: some apps drop a burst */
    }
    free(w);
    if (!ok) snprintf(why, 300, "Windows refused the keys (a higher-privilege window is in front?)");
    return ok;
}
static WORD vow_win_vk(const char *k) {
    if (!k[1] && k[0] >= 'a' && k[0] <= 'z') return (WORD)('A' + k[0] - 'a');
    if (!k[1] && k[0] >= '0' && k[0] <= '9') return (WORD)k[0];
    if (k[0] == 'f' && k[1] >= '1' && k[1] <= '9') return (WORD)(VK_F1 + atoi(k + 1) - 1);
    static const struct { const char *n; WORD vk; } t[] = {
        {"enter", VK_RETURN}, {"tab", VK_TAB}, {"space", VK_SPACE}, {"escape", VK_ESCAPE}, {"backspace", VK_BACK},
        {"delete", VK_DELETE}, {"home", VK_HOME}, {"end", VK_END}, {"pageup", VK_PRIOR}, {"pagedown", VK_NEXT},
        {"left", VK_LEFT}, {"right", VK_RIGHT}, {"up", VK_UP}, {"down", VK_DOWN} };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(k, t[i].n)) return t[i].vk;
    SHORT s = VkKeyScanA(k[0]);                          /* punctuation, on this keyboard */
    return s == -1 ? 0 : (WORD)(s & 0xff);
}
static bool vow_ctl_key(int mods, const char *key, char *why) {
    WORD vk = vow_win_vk(key);
    if (!vk) { snprintf(why, 300, "this keyboard has no %s key", key); return false; }
    static const struct { int m; WORD vk; } ms[] = { {VOW_MOD_CMD, VK_LWIN}, {VOW_MOD_CTRL, VK_CONTROL}, {VOW_MOD_ALT, VK_MENU}, {VOW_MOD_SHIFT, VK_SHIFT} };
    bool ok = true;
    for (int i = 0; i < 4; i++) if (mods & ms[i].m) ok = ok && vow_win_send_vk(ms[i].vk, false);
    ok = ok && vow_win_send_vk(vk, false) && vow_win_send_vk(vk, true);
    for (int i = 3; i >= 0; i--) if (mods & ms[i].m) vow_win_send_vk(ms[i].vk, true);
    if (!ok) snprintf(why, 300, "Windows refused the keys (a higher-privilege window is in front?)");
    return ok;
}
static int64_t vow_ctl_idle_ms(void) {
    LASTINPUTINFO li; li.cbSize = sizeof li;
    return GetLastInputInfo(&li) ? (int64_t)(DWORD)(GetTickCount() - li.dwTime) : -1;
}
static bool vow_ctl_escape_down(void) { return (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0; }

/* UI Automation: every element under the window, by name */
typedef bool (*VowUiaEach)(IUIAutomationElement *e, const char *role, const char *name, RECT r, void *ctx);
static bool vow_uia_walk(const VowCtlWin *t, int max, VowUiaEach each, void *ctx, char *why) {
    HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IUIAutomation *ua = NULL; IUIAutomationElement *root = NULL; IUIAutomationCondition *all = NULL; IUIAutomationElementArray *found = NULL;
    bool ok = false;
    if (FAILED(CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ua)) ||
        FAILED(IUIAutomation_ElementFromHandle(ua, (UIA_HWND)(uintptr_t)t->id, &root)) ||
        FAILED(IUIAutomation_CreateTrueCondition(ua, &all)) ||
        FAILED(IUIAutomationElement_FindAll(root, TreeScope_Descendants, all, &found)) || !found) {
        snprintf(why, 300, "UI Automation could not read %s's window", t->app);
    } else {
        int n = 0; IUIAutomationElementArray_get_Length(found, &n);
        ok = true;
        for (int i = 0; i < n && i < max; i++) {
            IUIAutomationElement *e = NULL;
            if (FAILED(IUIAutomationElementArray_GetElement(found, i, &e)) || !e) continue;
            BSTR bn = NULL, br = NULL; RECT r = { 0, 0, 0, 0 };
            IUIAutomationElement_get_CurrentName(e, &bn);
            IUIAutomationElement_get_CurrentLocalizedControlType(e, &br);
            IUIAutomationElement_get_CurrentBoundingRectangle(e, &r);
            char name[256] = "", role[64] = "";
            if (bn) vow_win_utf8(bn, name, sizeof name);
            if (br) vow_win_utf8(br, role, sizeof role);
            SysFreeString(bn); SysFreeString(br);
            bool more = each(e, role, name, r, ctx);
            IUIAutomationElement_Release(e);
            if (!more) break;
        }
    }
    if (found) IUIAutomationElementArray_Release(found);
    if (all) IUIAutomationCondition_Release(all);
    if (root) IUIAutomationElement_Release(root);
    if (ua) IUIAutomation_Release(ua);
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}
typedef struct { const char *text; VowMB *json; int *count; } VowUiaFind;
static bool vow_uia_find_one(IUIAutomationElement *e, const char *role, const char *name, RECT r, void *ctx) {
    (void)e; VowUiaFind *f = (VowUiaFind *)ctx;
    if (vow_ctl_has(name, f->text)) vow_ctl_elem(f->json, f->count, role, name, r.left, r.top, r.right - r.left, r.bottom - r.top);
    return *f->count < VOW_CTL_ELEMENTS;
}
static bool vow_ctl_find(const VowCtlWin *t, const char *text, VowMB *json, int *count, char *why) {
    VowUiaFind f = { text, json, count };
    return vow_uia_walk(t, 5000, vow_uia_find_one, &f, why);
}
typedef struct { const char *name; int done; int *r; } VowUiaPress;
static bool vow_uia_press_one(IUIAutomationElement *e, const char *role, const char *name, RECT r, void *ctx) {
    (void)role; VowUiaPress *p = (VowUiaPress *)ctx;
    if (!vow_ctl_app_is(name, p->name)) return true;
    IUnknown *pat = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(e, UIA_InvokePatternId, &pat)) && pat) {
        IUIAutomationInvokePattern *inv = (IUIAutomationInvokePattern *)pat;
        p->done = SUCCEEDED(IUIAutomationInvokePattern_Invoke(inv)) ? 1 : 3;
        pat->lpVtbl->Release(pat);
        return false;
    }
    if (!p->done) { p->done = 2; p->r[0] = r.left; p->r[1] = r.top; p->r[2] = r.right - r.left; p->r[3] = r.bottom - r.top; }
    return true;                                    /* a later one with the same name may be pressable */
}
static int vow_ctl_press(const VowCtlWin *t, const char *name, int r[4], char *why) {
    VowUiaPress p = { name, 0, r };
    if (!vow_uia_walk(t, 5000, vow_uia_press_one, &p, why)) return 0;
    if (p.done == 0 || p.done == 3) { snprintf(why, 300, p.done ? "%s would not press it" : "nothing called that in %s", t->app); return 0; }
    return p.done;
}
/* the readable text: each element's text in document order; a password box is never read */
static void vow_win_line(VowCtlText *t, BSTR b) {
    int n = b ? WideCharToMultiByte(CP_UTF8, 0, b, -1, NULL, 0, NULL, NULL) : 0;
    char *u = n > 1 ? (char *)malloc((size_t)n) : NULL;
    if (u) { WideCharToMultiByte(CP_UTF8, 0, b, -1, u, n, NULL, NULL); vow_ctl_line(t, u, strlen(u)); free(u); }
}
static bool vow_uia_text_one(IUIAutomationElement *e, const char *role, const char *name, RECT r, void *ctx) {
    (void)role; (void)name; (void)r; VowCtlText *t = (VowCtlText *)ctx;
    BOOL secret = FALSE; CONTROLTYPEID ct = 0;
    IUIAutomationElement_get_CurrentIsPassword(e, &secret);
    if (secret) return true;
    IUIAutomationElement_get_CurrentControlType(e, &ct);
    BSTR got = NULL; IUnknown *pat = NULL;
    if (ct == UIA_EditControlTypeId || ct == UIA_DocumentControlTypeId) {
        if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(e, UIA_ValuePatternId, &pat)) && pat) {
            IUIAutomationValuePattern_get_CurrentValue((IUIAutomationValuePattern *)pat, &got);
            pat->lpVtbl->Release(pat); pat = NULL;
        }
        if ((!got || !SysStringLen(got)) && SUCCEEDED(IUIAutomationElement_GetCurrentPattern(e, UIA_TextPatternId, &pat)) && pat) {
            IUIAutomationTextRange *all = NULL;
            if (SUCCEEDED(IUIAutomationTextPattern_get_DocumentRange((IUIAutomationTextPattern *)pat, &all)) && all) {
                SysFreeString(got); got = NULL;
                IUIAutomationTextRange_GetText(all, 200000, &got);
                IUIAutomationTextRange_Release(all);
            }
            pat->lpVtbl->Release(pat);
        }
    } else if (ct == UIA_TextControlTypeId || ct == UIA_HyperlinkControlTypeId) {
        IUIAutomationElement_get_CurrentName(e, &got);
    }
    if (got) { vow_win_line(t, got); SysFreeString(got); }
    return !t->full;
}
static bool vow_ctl_text(const VowCtlWin *w, VowCtlText *out, char *why) {
    return vow_uia_walk(w, 40000, vow_uia_text_one, out, why);
}
/* the largest element that scrolls up and down (UI Automation's ScrollPattern), scrolled a page at a time */
typedef struct { IUIAutomationElement *best; double area; } VowUiaScroll;
static bool vow_uia_scroll_one(IUIAutomationElement *e, const char *role, const char *name, RECT r, void *ctx) {
    (void)role; (void)name; VowUiaScroll *s = (VowUiaScroll *)ctx;
    double area = (double)(r.right - r.left) * (double)(r.bottom - r.top);
    if (area <= s->area) return true;
    IUnknown *pat = NULL; BOOL can = FALSE;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(e, UIA_ScrollPatternId, &pat)) && pat) {
        IUIAutomationScrollPattern_get_CurrentVerticallyScrollable((IUIAutomationScrollPattern *)pat, &can);
        pat->lpVtbl->Release(pat);
    }
    if (can) { if (s->best) IUIAutomationElement_Release(s->best); IUIAutomationElement_AddRef(e); s->best = e; s->area = area; }
    return true;
}
static bool vow_ctl_scroll(const VowCtlWin *w, int pages, char *why) {
    HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);     /* held across the walk, so its element stays usable */
    VowUiaScroll s = { NULL, 0 };
    bool ok = vow_uia_walk(w, 20000, vow_uia_scroll_one, &s, why);
    if (ok && !s.best) { snprintf(why, 300, "%s has nothing that scrolls (UI Automation)", w->app); ok = false; }
    if (ok) {
        IUnknown *pat = NULL;
        ok = SUCCEEDED(IUIAutomationElement_GetCurrentPattern(s.best, UIA_ScrollPatternId, &pat)) && pat;
        /* page by page, stopping at the top or the bottom as the other systems do: there, Scroll would fail */
        for (int i = 0; ok && i < (pages < 0 ? -pages : pages); i++) {
            double at = -1;
            IUIAutomationScrollPattern_get_CurrentVerticalScrollPercent((IUIAutomationScrollPattern *)pat, &at);
            if (at >= 0 && (pages < 0 ? at <= 0 : at >= 100)) break;
            ok = SUCCEEDED(IUIAutomationScrollPattern_Scroll((IUIAutomationScrollPattern *)pat, ScrollAmount_NoAmount,
                                                             pages < 0 ? ScrollAmount_LargeDecrement : ScrollAmount_LargeIncrement));
        }
        if (pat) pat->lpVtbl->Release(pat);
        if (!ok) snprintf(why, 300, "%s would not scroll", w->app);
    }
    if (s.best) IUIAutomationElement_Release(s.best);
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}

/* =============================== Linux and other Unix: X11, loaded at run time =============================== */
#elif !defined(VOW_IOS) && !defined(__APPLE__)
#include <dlfcn.h>
typedef unsigned long VowXID;
typedef struct VowXImage {
    int width, height, xoffset, format; char *data; int byte_order, bitmap_unit, bitmap_bit_order, bitmap_pad, depth,
    bytes_per_line, bits_per_pixel; unsigned long red_mask, green_mask, blue_mask; void *obdata;
    struct { void *create_image; int (*destroy_image)(struct VowXImage *); void *get_pixel, *put_pixel, *sub_image, *add_pixel; } f;
} VowXImage;
typedef struct { char *res_name, *res_class; } VowXClassHint;
typedef struct { int type; unsigned long serial; int send_event; void *display; VowXID window; VowXID message_type; int format; long l[5]; } VowXClient;
typedef union { int type; VowXClient c; long pad[24]; } VowXEvent;
typedef struct { VowXID window; int state, kind; unsigned long til_or_since, idle, mask; } VowXSaver;
typedef struct { int number; short x, y, w, h; } VowXMonitor;
static struct {
    bool tried, ok; void *dpy, *watch_dpy; char why[300];
    void *(*open)(const char *); VowXID (*root)(void *); VowXID (*atom)(void *, const char *, int);
    int (*prop)(void *, VowXID, VowXID, long, long, int, VowXID, VowXID *, int *, unsigned long *, unsigned long *, unsigned char **);
    int (*xfree)(void *); int (*hint)(void *, VowXID, VowXClassHint *);
    int (*geom)(void *, VowXID, VowXID *, int *, int *, unsigned *, unsigned *, unsigned *, unsigned *);
    int (*trans)(void *, VowXID, VowXID, int, int, int *, int *, VowXID *);
    VowXImage *(*image)(void *, VowXID, int, int, unsigned, unsigned, unsigned long, int);
    int (*keymap)(void *, char[32]); unsigned char (*kc)(void *, VowXID); VowXID (*sym)(const char *);
    int (*flush)(void *); int (*sync)(void *, int); int (*send)(void *, VowXID, int, long, VowXEvent *);
    int (*raise)(void *, VowXID); int (*focus)(void *, VowXID, int, unsigned long); int (*dw)(void *, int), (*dh)(void *, int);
    VowXID *(*getmap)(void *, unsigned char, int, int *); int (*setmap)(void *, int, int, VowXID *, int);
    int (*dispmin)(void *, int *, int *);
    int (*tree)(void *, VowXID, VowXID *, VowXID *, VowXID **, unsigned *); int (*getfocus)(void *, VowXID *, int *);
    int (*motion)(void *, int, int, int, unsigned long); int (*button)(void *, unsigned, int, unsigned long);
    int (*key)(void *, unsigned, int, unsigned long);
    int (*move)(void *, VowXID, int, int, unsigned, unsigned); int (*map)(void *, VowXID);
    int (*(*on_error)(int (*)(void *, void *)))(void *, void *); VowXMonitor *(*monitors)(void *, int *);
    VowXSaver *(*sav_alloc)(void); int (*sav_query)(void *, VowXID, VowXSaver *);
} vx;
static bool vow_x_load(void) {
    if (vx.tried) return vx.ok;
    vx.tried = true;
    const char *wl = getenv("WAYLAND_DISPLAY"), *d = getenv("DISPLAY");
    if (!d || !*d) {
        snprintf(vx.why, sizeof vx.why, (wl && *wl) ? "this is a Wayland session, which lets no program see or control others; "
                 "log in with an X11 session (\"GNOME on Xorg\")" : "there is no display (DISPLAY is not set)");
        return false;
    }
    void *x = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL), *t = dlopen("libXtst.so.6", RTLD_NOW);
    if (!x || !t) { snprintf(vx.why, sizeof vx.why, "needs libX11 and libXtst (sudo apt install libxtst6)"); return false; }
    void *s = dlopen("libXss.so.1", RTLD_NOW);
#define VX(f, lib, name) *(void **)&vx.f = dlsym(lib, name)
    VX(open, x, "XOpenDisplay"); VX(root, x, "XDefaultRootWindow"); VX(atom, x, "XInternAtom"); VX(prop, x, "XGetWindowProperty");
    VX(xfree, x, "XFree"); VX(hint, x, "XGetClassHint"); VX(geom, x, "XGetGeometry"); VX(trans, x, "XTranslateCoordinates");
    VX(image, x, "XGetImage"); VX(keymap, x, "XQueryKeymap"); VX(kc, x, "XKeysymToKeycode"); VX(sym, x, "XStringToKeysym");
    VX(flush, x, "XFlush"); VX(sync, x, "XSync"); VX(send, x, "XSendEvent"); VX(raise, x, "XRaiseWindow"); VX(focus, x, "XSetInputFocus");
    VX(dw, x, "XDisplayWidth"); VX(dh, x, "XDisplayHeight"); VX(getmap, x, "XGetKeyboardMapping"); VX(setmap, x, "XChangeKeyboardMapping");
    VX(dispmin, x, "XDisplayKeycodes"); VX(tree, x, "XQueryTree"); VX(getfocus, x, "XGetInputFocus");
    VX(motion, t, "XTestFakeMotionEvent"); VX(button, t, "XTestFakeButtonEvent"); VX(key, t, "XTestFakeKeyEvent");
    VX(move, x, "XMoveResizeWindow"); VX(map, x, "XMapWindow"); VX(on_error, x, "XSetErrorHandler");
    void *xi = dlopen("libXinerama.so.1", RTLD_NOW);          /* without it, all screens count as one */
    if (xi) VX(monitors, xi, "XineramaQueryScreens");
    if (s) { VX(sav_alloc, s, "XScreenSaverAllocInfo"); VX(sav_query, s, "XScreenSaverQueryInfo"); }
#undef VX
    if (!vx.open || !vx.motion || !vx.image || !vx.getmap) { snprintf(vx.why, sizeof vx.why, "libX11 or libXtst is missing functions"); return false; }
    vx.dpy = vx.open(NULL); vx.watch_dpy = vx.open(NULL);
    if (!vx.dpy || !vx.watch_dpy) { snprintf(vx.why, sizeof vx.why, "could not open the display %s", d); return false; }
    vx.ok = true;
    return true;
}
static unsigned char *vow_x_prop(void *dpy, VowXID w, const char *name, VowXID type, unsigned long *n) {
    VowXID got; int fmt; unsigned long after; unsigned char *data = NULL; *n = 0;
    if (vx.prop(dpy, w, vx.atom(dpy, name, 0), 0, 4096, 0, type, &got, &fmt, n, &after, &data) != 0) return NULL;
    return data;
}
/* the window in front: the window manager's active window, or, with none, the top-level window holding the focus */
static VowXID vow_x_active(void *d) {
    unsigned long one = 0; VowXID w = 0;
    VowXID *act = (VowXID *)vow_x_prop(d, vx.root(d), "_NET_ACTIVE_WINDOW", 33, &one);
    if (act && one) w = act[0];
    if (act) vx.xfree(act);
    if (w) return w;
    int rev; vx.getfocus(d, &w, &rev);
    for (VowXID r, parent, *kids; w > 1; w = parent) {          /* up to the child of the root */
        unsigned nk = 0;
        if (!vx.tree(d, w, &r, &parent, &kids, &nk)) return 0;
        if (kids) vx.xfree(kids);
        if (parent == r) return w;
    }
    return 0;
}
static bool vow_ctl_list(VowCtlWin *out, int *n, char *why) {
    *n = 0;
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); return false; }
    void *d = vx.dpy; VowXID root = vx.root(d);
    unsigned long cnt = 0;
    VowXID *list = (VowXID *)vow_x_prop(d, root, "_NET_CLIENT_LIST_STACKING", 33 /* XA_WINDOW */, &cnt);
    bool managed = list != NULL;
    if (!managed) {                                             /* no window manager: the root's own children */
        VowXID r, parent; unsigned nk = 0;
        if (!vx.tree(d, root, &r, &parent, &list, &nk)) { snprintf(why, 300, "could not list the windows"); return false; }
        cnt = nk;
    }
    VowXID active = vow_x_active(d), utf8 = vx.atom(d, "UTF8_STRING", 0);
    for (long i = (long)cnt - 1; i >= 0 && *n < VOW_CTL_WINDOWS; i--) {        /* both lists are bottom to top */
        VowXID w = list[i];
        VowCtlWin *o = &out[*n]; memset(o, 0, sizeof *o);
        VowXClassHint ch = { NULL, NULL };
        if (vx.hint(d, w, &ch)) { snprintf(o->app, sizeof o->app, "%s", ch.res_name ? ch.res_name : ""); if (ch.res_name) vx.xfree(ch.res_name); if (ch.res_class) vx.xfree(ch.res_class); }
        else if (!managed) continue;                               /* not an app's window */
        unsigned long tn = 0; unsigned char *t = vow_x_prop(d, w, "_NET_WM_NAME", utf8, &tn);
        if (!t) t = vow_x_prop(d, w, "WM_NAME", 31 /* XA_STRING */, &tn);
        if (t) { snprintf(o->title, sizeof o->title, "%.*s", (int)tn, (char *)t); vx.xfree(t); }
        VowXID r, child; int gx, gy; unsigned gw, gh, bw, dep;
        if (!vx.geom(d, w, &r, &gx, &gy, &gw, &gh, &bw, &dep) || gw < 2 || gh < 2) continue;
        int sx = 0, sy = 0; vx.trans(d, w, root, 0, 0, &sx, &sy, &child);
        unsigned long pn = 0; unsigned char *pp = vow_x_prop(d, w, "_NET_WM_PID", 6 /* XA_CARDINAL */, &pn);
        if (pp) { if (pn) o->pid = (int)*(unsigned long *)pp; vx.xfree(pp); }
        o->id = w; o->x = sx; o->y = sy; o->w = (int)gw; o->h = (int)gh; o->focused = w == active;
        (*n)++;
    }
    vx.xfree(list);
    return true;
}
static bool vow_ctl_size(int *w, int *h, char *why) {
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); *w = *h = 0; return false; }
    *w = vx.dw(vx.dpy, 0); *h = vx.dh(vx.dpy, 0); return true;
}
static int vow_x_shift(unsigned long m) { int s = 0; if (!m) return 0; while (!(m & 1)) { m >>= 1; s++; } return s; }
static bool vow_ctl_grab(const VowCtlWin *t, uint8_t **rgba, int *pw, int *ph, char *why) {
    int w, h; if (!vow_ctl_size(&w, &h, why)) return false;
    VowXID src = t ? (VowXID)t->id : vx.root(vx.dpy);
    if (t) { w = t->w; h = t->h; }
    VowXImage *im = vx.image(vx.dpy, src, 0, 0, (unsigned)w, (unsigned)h, ~0UL, 2 /* ZPixmap */);
    if (!im) { snprintf(why, 300, "could not read the screen"); return false; }
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!px || im->bits_per_pixel != 32) { free(px); im->f.destroy_image(im); snprintf(why, 300, "the screen is not 24 or 32 bits deep"); return false; }
    int rs = vow_x_shift(im->red_mask), gs = vow_x_shift(im->green_mask), bs = vow_x_shift(im->blue_mask);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint32_t v; memcpy(&v, im->data + (size_t)y * (size_t)im->bytes_per_line + (size_t)x * 4, 4);
        uint8_t *q = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
        q[0] = (uint8_t)((v & im->red_mask) >> rs); q[1] = (uint8_t)((v & im->green_mask) >> gs); q[2] = (uint8_t)((v & im->blue_mask) >> bs); q[3] = 255;
    }
    im->f.destroy_image(im);
    *rgba = px; *pw = w; *ph = h;
    return true;
}
static bool vow_ctl_raise(const VowCtlWin *t, char *why) {
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); return false; }
    VowXEvent e; memset(&e, 0, sizeof e);
    e.c.type = 33 /* ClientMessage */; e.c.window = (VowXID)t->id; e.c.message_type = vx.atom(vx.dpy, "_NET_ACTIVE_WINDOW", 0);
    e.c.format = 32; e.c.l[0] = 2; /* from a pager or tool: honoured */
    vx.send(vx.dpy, vx.root(vx.dpy), 0, (1L << 20) | (1L << 19), &e);
    vx.raise(vx.dpy, (VowXID)t->id);
    vx.focus(vx.dpy, (VowXID)t->id, 2 /* RevertToParent */, 0);      /* with no window manager, this is all it takes */
    vx.sync(vx.dpy, 0);
    for (int i = 0; i < 20; i++) {
        if (vow_x_active(vx.dpy) == (VowXID)t->id) return true;
        struct timespec s = { 0, 25 * 1000000L }; nanosleep(&s, NULL);
    }
    snprintf(why, 300, "the window manager would not bring %s forward", t->app);
    return false;
}
/* an app's own window, not its dock, menu or tool palette: a window that does not say counts as one */
static bool vow_x_ordinary(VowXID w) {
    unsigned long n = 0; VowXID *types = (VowXID *)vow_x_prop(vx.dpy, w, "_NET_WM_WINDOW_TYPE", 4 /* XA_ATOM */, &n);
    bool yes = !types || n == 0;
    for (unsigned long i = 0; i < n; i++) if (types[i] == vx.atom(vx.dpy, "_NET_WM_WINDOW_TYPE_NORMAL", 0)) yes = true;
    if (types) vx.xfree(types);
    return yes;
}
static bool vow_x_of(const char *app, VowCtlWin *out, char *why) {
    int n; VowCtlWin *ws = vow_ctl_wins(&n, why);
    if (!ws) return false;
    bool got = false;
    for (int i = 0; i < n && !got; i++) if (vow_ctl_app_is(ws[i].app, app) && vow_x_ordinary((VowXID)ws[i].id)) { *out = ws[i]; got = true; }
    free(ws);
    if (!got) snprintf(why, 300, "%s has no window", app);
    return got;
}
static void vow_x_tell(VowXID w, const char *message, long a, long b, long c, long d, long e) {       /* asks the window manager */
    VowXEvent ev; memset(&ev, 0, sizeof ev);
    ev.c.type = 33 /* ClientMessage */; ev.c.window = w; ev.c.message_type = vx.atom(vx.dpy, message, 0); ev.c.format = 32;
    ev.c.l[0] = a; ev.c.l[1] = b; ev.c.l[2] = c; ev.c.l[3] = d; ev.c.l[4] = e;
    vx.send(vx.dpy, vx.root(vx.dpy), 0, (1L << 20) | (1L << 19), &ev);
}
static bool vow_x_where(VowXID w, int r[4]) {
    VowXID root, child; int x, y; unsigned gw, gh, bw, dep;
    if (!vx.geom(vx.dpy, w, &root, &x, &y, &gw, &gh, &bw, &dep)) return false;
    vx.trans(vx.dpy, w, root, 0, 0, &r[0], &r[1], &child); r[2] = (int)gw; r[3] = (int)gh;
    return true;
}
/* where w is once it has stopped moving, waiting at most a second */
static bool vow_x_settled(VowXID w, int r[4]) {
    int was[4];
    if (!vow_x_where(w, was)) return false;
    for (int i = 0, same = 0; i < 40 && same < 4; i++) {
        struct timespec t = { 0, 25 * 1000000L }; nanosleep(&t, NULL);
        if (!vow_x_where(w, r)) return false;
        same = memcmp(was, r, sizeof was) ? 0 : same + 1;
        memcpy(was, r, sizeof was);
    }
    return true;
}
static int vow_x_quiet(void *d, void *e) { (void)d; (void)e; return 0; }
static bool vow_x_place(const char *app, const int r[4], char *why) {
    VowCtlWin t;
    if (!vow_x_of(app, &t, why)) return false;
    VowXID w = (VowXID)t.id, vert = vx.atom(vx.dpy, "_NET_WM_STATE_MAXIMIZED_VERT", 0), horz = vx.atom(vx.dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", 0);
    unsigned long n = 0; VowXID *can = (VowXID *)vow_x_prop(vx.dpy, vx.root(vx.dpy), "_NET_SUPPORTED", 4 /* XA_ATOM */, &n);
    bool asks = false;                                 /* the window manager takes moves by message */
    for (unsigned long i = 0; can && i < n; i++) if (can[i] == vx.atom(vx.dpy, "_NET_MOVERESIZE_WINDOW", 0)) asks = true;
    if (can) vx.xfree(can);
    vx.map(vx.dpy, w);                                 /* brings a minimised window back; nothing for any other */
    vow_x_tell(w, "_NET_WM_STATE", 0 /* remove */, (long)vx.atom(vx.dpy, "_NET_WM_STATE_FULLSCREEN", 0), 0, 2, 0);
    vow_x_tell(w, "_NET_WM_STATE", 0, (long)vert, (long)horz, 2, 0);
    int got[4] = { 0, 0, 0, 0 }, last[4], x = r[0], y = r[1];
    for (int i = 0; i < 3; i++) {
        /* static gravity: x and y are the window's own corner, as windows() has it, not its title bar's; 2: from a tool */
        if (asks) vow_x_tell(w, "_NET_MOVERESIZE_WINDOW", 10 | 0xF << 8 | 2 << 12, x, y, r[2], r[3]);
        else vx.move(vx.dpy, w, x, y, (unsigned)r[2], (unsigned)r[3]);
        vx.sync(vx.dpy, 0);
        memcpy(last, got, sizeof got);
        if (!vow_x_settled(w, got)) { snprintf(why, 300, "%s's window went away", app); return false; }
        if (!memcmp(got, r, sizeof got) || !memcmp(got, last, sizeof got)) break;
        x += r[0] - got[0]; y += r[1] - got[1];        /* a window manager that counts from the title bar: allow for it */
    }
    if (abs(got[0] - r[0]) <= 2 && abs(got[1] - r[1]) <= 2) return true;
    snprintf(why, 300, "the window manager kept %s at %d,%d", app, got[0], got[1]);
    return false;
}
static bool vow_ctl_place(const char *app, const int r[4], char *why) {
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); return false; }
    int (*was)(void *, void *) = vx.on_error(vow_x_quiet);      /* a window closed half way is a false, not the end of the program */
    bool ok = vow_x_place(app, r, why);
    vx.sync(vx.dpy, 0);
    vx.on_error(was);
    return ok;
}
static int64_t vow_x_shared(const int a[4], const int b[4], int out[4]) {      /* the overlap of two areas, and its size */
    int x = a[0] > b[0] ? a[0] : b[0], y = a[1] > b[1] ? a[1] : b[1];
    int right = a[0] + a[2] < b[0] + b[2] ? a[0] + a[2] : b[0] + b[2], bottom = a[1] + a[3] < b[1] + b[3] ? a[1] + a[3] : b[1] + b[3];
    if (right <= x || bottom <= y) return 0;
    out[0] = x; out[1] = y; out[2] = right - x; out[3] = bottom - y;
    return (int64_t)out[2] * out[3];
}
static bool vow_ctl_room(const char *app, int r[4], char *why) {
    VowCtlWin t;
    if (!vow_x_of(app, &t, why)) return false;
    void *d = vx.dpy;
    const int win[4] = { t.x, t.y, t.w, t.h };
    int part[4], screen[4] = { 0, 0, vx.dw(d, 0), vx.dh(d, 0) }, nm = 0; int64_t most = 0;
    VowXMonitor *ms = vx.monitors ? vx.monitors(d, &nm) : NULL;
    for (int i = 0; i < nm; i++) {
        const int m[4] = { ms[i].x, ms[i].y, ms[i].w, ms[i].h };
        int64_t area = vow_x_shared(win, m, part);
        if (i == 0 || area > most) { memcpy(screen, m, sizeof m); most = area; }
    }
    if (ms) vx.xfree(ms);
    memcpy(r, screen, sizeof screen);
    unsigned long n = 0; long desk = 0;
    unsigned long *now = (unsigned long *)vow_x_prop(d, vx.root(d), "_NET_CURRENT_DESKTOP", 6 /* XA_CARDINAL */, &n);
    if (now) { if (n) desk = (long)now[0]; vx.xfree(now); }
    /* GNOME gives an area for each screen; others give one for each desktop, across all screens */
    char each[48]; snprintf(each, sizeof each, "_GTK_WORKAREAS_D%ld", desk);
    unsigned long *areas = (unsigned long *)vow_x_prop(d, vx.root(d), each, 6, &n), first = 0, end = n;
    if (!areas) { areas = (unsigned long *)vow_x_prop(d, vx.root(d), "_NET_WORKAREA", 6, &n); first = (unsigned long)desk * 4; end = first + 4; }
    most = 0;
    for (unsigned long i = first; areas && i + 4 <= end && i + 4 <= n; i += 4) {
        const int a[4] = { (int)areas[i], (int)areas[i + 1], (int)areas[i + 2], (int)areas[i + 3] };
        int64_t area = vow_x_shared(screen, a, part);
        if (area > most) { memcpy(r, part, sizeof part); most = area; }
    }
    if (areas) vx.xfree(areas);
    return true;
}
static bool vow_ctl_click_at(int x, int y, char *why) {
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); return false; }
    vx.motion(vx.dpy, -1, x, y, 0); vx.button(vx.dpy, 1, 1, 0); vx.button(vx.dpy, 1, 0, 0); vx.sync(vx.dpy, 0);
    return true;
}
/* one keysym: on its own key, with shift, or on a spare (unused) key mapped to it for the moment. The app reads a
   key through the mapping in force when it handles it, so spares are used in turn and put back only at the end. */
static int vow_x_spare[8], vow_x_spares = -1, vow_x_next;
static void vow_x_nap(long ms) { struct timespec t = { 0, ms * 1000000L }; nanosleep(&t, NULL); }
static bool vow_x_sym(VowXID ks) {
    void *d = vx.dpy;
    unsigned char kc = vx.kc(d, ks);
    unsigned char shift = vx.kc(d, vx.sym("Shift_L"));
    int per = 0;
    if (kc) {
        VowXID *m = vx.getmap(d, kc, 1, &per);
        bool plain = m && per > 0 && m[0] == ks, shifted = m && per > 1 && m[1] == ks;
        if (m) vx.xfree(m);
        if (plain || shifted) {
            if (shifted) vx.key(d, shift, 1, 0);
            vx.key(d, kc, 1, 0); vx.key(d, kc, 0, 0);
            if (shifted) vx.key(d, shift, 0, 0);
            return true;
        }
    }
    if (vow_x_spares < 0) {
        vow_x_spares = 0;
        int lo = 8, hi = 255; vx.dispmin(d, &lo, &hi);
        VowXID *m = vx.getmap(d, (unsigned char)lo, hi - lo + 1, &per);
        for (int k = hi - lo; m && k >= 0 && vow_x_spares < 8; k--) {
            bool empty = true; for (int j = 0; j < per; j++) if (m[k * per + j]) empty = false;
            if (empty) vow_x_spare[vow_x_spares++] = lo + k;
        }
        if (m) vx.xfree(m);
    }
    if (!vow_x_spares) return false;
    if (vow_x_next == vow_x_spares) { vx.sync(d, 0); vow_x_nap(60); vow_x_next = 0; }   /* every spare used: let the app catch up */
    int spare = vow_x_spare[vow_x_next++];
    VowXID map[2] = { ks, ks };
    vx.setmap(d, spare, 2, map, 1); vx.sync(d, 0);
    vow_x_nap(10);
    vx.key(d, (unsigned)spare, 1, 0); vx.key(d, (unsigned)spare, 0, 0); vx.sync(d, 0);
    return true;
}
static void vow_x_spares_back(void) {
    if (vow_x_next == 0) return;
    vx.sync(vx.dpy, 0); vow_x_nap(60);
    VowXID none[2] = { 0, 0 };
    for (int i = 0; i < vow_x_next; i++) vx.setmap(vx.dpy, vow_x_spare[i], 2, none, 1);
    vx.sync(vx.dpy, 0);
    vow_x_next = 0;
}
static bool vow_ctl_type_utf8(const char *s, char *why) {
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); return false; }
    const unsigned char *p = (const unsigned char *)s;
    bool ok = true;
    while (*p && ok) {
        if (vow_ctl_is_stopped()) { snprintf(why, 300, "Escape was pressed"); ok = false; break; }
        uint32_t c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        c &= more == 3 ? 0x07 : more == 2 ? 0x0F : more == 1 ? 0x1F : 0x7F;
        while (more-- > 0 && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
        if (c == '\r') continue;
        VowXID ks = c == '\n' ? vx.sym("Return") : c == '\t' ? vx.sym("Tab") : (c >= 0x20 && c < 0x100) ? (VowXID)c : 0x01000000UL + c;
        if (!vow_x_sym(ks)) { snprintf(why, 300, "could not type U+%04X", (unsigned)c); ok = false; }
    }
    vow_x_spares_back();
    vx.sync(vx.dpy, 0);
    return ok;
}
static bool vow_ctl_key(int mods, const char *key, char *why) {
    if (!vow_x_load()) { snprintf(why, 300, "%s", vx.why); return false; }
    static const struct { const char *n, *x; } names[] = {
        {"enter","Return"},{"tab","Tab"},{"space","space"},{"escape","Escape"},{"backspace","BackSpace"},{"delete","Delete"},
        {"home","Home"},{"end","End"},{"pageup","Prior"},{"pagedown","Next"},{"left","Left"},{"right","Right"},{"up","Up"},
        {"down","Down"},{"-","minus"},{"=","equal"},{"[","bracketleft"},{"]","bracketright"},{";","semicolon"},{"'","apostrophe"},
        {",","comma"},{".","period"},{"/","slash"},{"\\","backslash"},{"`","grave"} };
    const char *xn = key; char fk[8];
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strcmp(key, names[i].n)) xn = names[i].x;
    if (key[0] == 'f' && key[1]) { snprintf(fk, sizeof fk, "F%s", key + 1); xn = fk; }
    unsigned char kc = vx.kc(vx.dpy, vx.sym(xn));
    if (!kc) { snprintf(why, 300, "this keyboard has no %s key", key); return false; }
    static const struct { int m; const char *x; } ms[] = { {VOW_MOD_CMD, "Super_L"}, {VOW_MOD_CTRL, "Control_L"}, {VOW_MOD_ALT, "Alt_L"}, {VOW_MOD_SHIFT, "Shift_L"} };
    for (int i = 0; i < 4; i++) if (mods & ms[i].m) vx.key(vx.dpy, vx.kc(vx.dpy, vx.sym(ms[i].x)), 1, 0);
    vx.key(vx.dpy, kc, 1, 0); vx.key(vx.dpy, kc, 0, 0);
    for (int i = 3; i >= 0; i--) if (mods & ms[i].m) vx.key(vx.dpy, vx.kc(vx.dpy, vx.sym(ms[i].x)), 0, 0);
    vx.sync(vx.dpy, 0);
    return true;
}
static int64_t vow_ctl_idle_ms(void) {
    static VowXSaver *info;
    if (!vow_x_load() || !vx.sav_alloc) return -1;
    if (!info) info = vx.sav_alloc();
    return info && vx.sav_query(vx.watch_dpy, vx.root(vx.watch_dpy), info) ? (int64_t)info->idle : -1;
}
static bool vow_ctl_escape_down(void) {
    static unsigned char esc;
    if (!vow_x_load()) return false;
    if (!esc) esc = vx.kc(vx.watch_dpy, vx.sym("Escape"));
    char keys[32];
    return esc && vx.keymap(vx.watch_dpy, keys) && (keys[esc / 8] & (1 << (esc % 8)));
}

/* AT-SPI: the accessibility tree GTK and Qt apps publish (needs the at-spi bus, as every desktop session has) */
typedef struct { int x, y, width, height; } VowAtspiRect;
static struct {
    bool tried, ok;
    int (*init)(void); void *(*desktop)(int); int (*count)(void *, void **); void *(*child)(void *, int, void **);
    char *(*name)(void *, void **); char *(*role)(void *, void **); int (*pid)(void *, void **);
    void *(*comp)(void *); VowAtspiRect *(*extents)(void *, int, void **);
    void *(*action)(void *); int (*do_action)(void *, int, void **);
    void *(*text)(void *); int (*text_count)(void *, void **); char *(*text_get)(void *, int, int, void **);
    void *(*value)(void *); double (*val_get)(void *, void **), (*val_min)(void *, void **), (*val_max)(void *, void **);
    int (*val_set)(void *, double, void **);
    void (*gfree)(void *); void (*unref)(void *); void (*errfree)(void *);
} va;
static bool vow_atspi_load(char *why) {
    if (!va.tried) {
        va.tried = true;
        void *a = dlopen("libatspi.so.0", RTLD_NOW), *g = dlopen("libglib-2.0.so.0", RTLD_NOW), *o = dlopen("libgobject-2.0.so.0", RTLD_NOW);
        if (a && g && o) {
#define VA(f, lib, name) *(void **)&va.f = dlsym(lib, name)
            VA(init, a, "atspi_init"); VA(desktop, a, "atspi_get_desktop"); VA(count, a, "atspi_accessible_get_child_count");
            VA(child, a, "atspi_accessible_get_child_at_index"); VA(name, a, "atspi_accessible_get_name");
            VA(role, a, "atspi_accessible_get_role_name"); VA(pid, a, "atspi_accessible_get_process_id");
            VA(comp, a, "atspi_accessible_get_component_iface"); VA(extents, a, "atspi_component_get_extents");
            VA(action, a, "atspi_accessible_get_action_iface"); VA(do_action, a, "atspi_action_do_action");
            VA(text, a, "atspi_accessible_get_text_iface"); VA(text_count, a, "atspi_text_get_character_count");
            VA(text_get, a, "atspi_text_get_text"); VA(value, a, "atspi_accessible_get_value_iface");
            VA(val_get, a, "atspi_value_get_current_value"); VA(val_min, a, "atspi_value_get_minimum_value");
            VA(val_max, a, "atspi_value_get_maximum_value"); VA(val_set, a, "atspi_value_set_current_value");
            VA(gfree, g, "g_free"); VA(errfree, g, "g_error_free"); VA(unref, o, "g_object_unref");
#undef VA
            va.ok = va.init && va.desktop && va.child && va.extents && va.unref && va.gfree && va.errfree;
            if (va.ok) va.init();
        }
    }
    if (!va.ok) snprintf(why, 300, "finding buttons by name needs AT-SPI (sudo apt install libatspi2.0-0) and a desktop session");
    return va.ok;
}
static void vow_atspi_clear(void **err) { if (*err) { va.errfree(*err); *err = NULL; } }
/* the app's accessible whose name is the window's app */
static void *vow_atspi_app(const VowCtlWin *t) {
    void *err = NULL, *desk = va.desktop(0);
    if (!desk) return NULL;
    int n = va.count(desk, &err); vow_atspi_clear(&err);
    void *found = NULL;
    for (int i = 0; i < n && !found; i++) {
        void *app = va.child(desk, i, &err); vow_atspi_clear(&err);
        if (!app) continue;
        char *nm = va.name(app, &err); vow_atspi_clear(&err);
        int pid = t->pid && va.pid ? va.pid(app, &err) : 0; vow_atspi_clear(&err);
        if (pid ? pid == t->pid : nm && vow_ctl_app_is(nm, t->app)) found = app; else va.unref(app);
        if (nm) va.gfree(nm);
    }
    va.unref(desk);
    return found;
}
typedef bool (*VowAtspiEach)(void *acc, const char *role, const char *name, void *ctx);
static bool vow_atspi_walk(void *acc, int depth, int *seen, VowAtspiEach each, void *ctx) {
    void *err = NULL;
    if (depth > 40 || ++*seen > 5000) return false;
    int n = va.count(acc, &err); vow_atspi_clear(&err);
    for (int i = 0; i < n; i++) {
        void *c = va.child(acc, i, &err); vow_atspi_clear(&err);
        if (!c) continue;
        char *nm = va.name(c, &err); vow_atspi_clear(&err);
        char *rl = va.role ? va.role(c, &err) : NULL; vow_atspi_clear(&err);
        bool more = each(c, rl ? rl : "", nm ? nm : "", ctx) && vow_atspi_walk(c, depth + 1, seen, each, ctx);
        if (nm) va.gfree(nm);
        if (rl) va.gfree(rl);
        va.unref(c);
        if (!more) return false;
    }
    return true;
}
typedef struct { const char *text; VowMB *json; int *count; } VowAtspiFind;
static bool vow_atspi_find_one(void *acc, const char *role, const char *name, void *ctx) {
    VowAtspiFind *f = (VowAtspiFind *)ctx;
    if (!vow_ctl_has(name, f->text)) return true;
    void *err = NULL, *c = va.comp ? va.comp(acc) : NULL; VowAtspiRect *r = c ? va.extents(c, 0 /* screen */, &err) : NULL; vow_atspi_clear(&err);
    vow_ctl_elem(f->json, f->count, role, name, r ? r->x : 0, r ? r->y : 0, r ? r->width : 0, r ? r->height : 0);
    if (r) va.gfree(r);
    if (c) va.unref(c);
    return *f->count < VOW_CTL_ELEMENTS;
}
static bool vow_ctl_find(const VowCtlWin *t, const char *text, VowMB *json, int *count, char *why) {
    if (!vow_atspi_load(why)) return false;
    void *app = vow_atspi_app(t);
    if (!app) { snprintf(why, 300, "%s does not publish its buttons (AT-SPI); GTK and Qt apps do", t->app); return false; }
    VowAtspiFind f = { text, json, count }; int seen = 0;
    vow_atspi_walk(app, 0, &seen, vow_atspi_find_one, &f);
    va.unref(app);
    return true;
}
typedef struct { const char *name; int done; int *r; } VowAtspiPress;
static bool vow_atspi_press_one(void *acc, const char *role, const char *name, void *ctx) {
    (void)role; VowAtspiPress *p = (VowAtspiPress *)ctx;
    if (!vow_ctl_app_is(name, p->name)) return true;
    void *err = NULL, *act = va.action ? va.action(acc) : NULL;
    if (act) {
        p->done = va.do_action(act, 0, &err) ? 1 : 3; vow_atspi_clear(&err);
        va.unref(act);
        return false;
    }
    void *c = va.comp ? va.comp(acc) : NULL; VowAtspiRect *r = c ? va.extents(c, 0, &err) : NULL; vow_atspi_clear(&err);
    if (r && !p->done) { p->done = 2; p->r[0] = r->x; p->r[1] = r->y; p->r[2] = r->width; p->r[3] = r->height; }
    if (r) va.gfree(r);
    if (c) va.unref(c);
    return true;
}
static int vow_ctl_press(const VowCtlWin *t, const char *name, int r[4], char *why) {
    if (!vow_atspi_load(why)) return 0;
    void *app = vow_atspi_app(t);
    if (!app) { snprintf(why, 300, "%s does not publish its buttons (AT-SPI); GTK and Qt apps do", t->app); return 0; }
    VowAtspiPress p = { name, 0, r }; int seen = 0;
    vow_atspi_walk(app, 0, &seen, vow_atspi_press_one, &p);
    va.unref(app);
    if (p.done == 0 || p.done == 3) { snprintf(why, 300, p.done ? "%s would not press it" : "nothing called that in %s", t->app); return 0; }
    return p.done;
}

/* the app's window that is t (by title), else the app itself */
static void *vow_atspi_window(void *app, const VowCtlWin *t) {
    void *err = NULL;
    int n = va.count(app, &err); vow_atspi_clear(&err);
    for (int i = 0; i < n; i++) {
        void *w = va.child(app, i, &err); vow_atspi_clear(&err);
        if (!w) continue;
        char *nm = va.name(w, &err); vow_atspi_clear(&err);
        bool it = nm && *t->title && !strcmp(nm, t->title);
        if (nm) va.gfree(nm);
        if (it) return w;
        va.unref(w);
    }
    return NULL;
}
static bool vow_atspi_text_one(void *acc, const char *role, const char *name, void *ctx) {
    VowCtlText *t = (VowCtlText *)ctx;
    if (!strcmp(role, "password text")) return true;               /* never a password */
    void *err = NULL, *tx = va.text && va.text_get ? va.text(acc) : NULL;
    bool more = true;
    if (tx) {
        int n = va.text_count ? va.text_count(tx, &err) : -1; vow_atspi_clear(&err);
        char *got = n != 0 ? va.text_get(tx, 0, n > 0 ? n : -1, &err) : NULL; vow_atspi_clear(&err);
        if (got) { more = vow_ctl_line(t, got, strlen(got)); va.gfree(got); }
        va.unref(tx);
    } else if (!strcmp(role, "heading") || !strcmp(role, "link") || !strcmp(role, "label")) {
        more = vow_ctl_line(t, name, strlen(name));
    }
    return more;
}
static bool vow_ctl_text(const VowCtlWin *w, VowCtlText *out, char *why) {
    if (!vow_atspi_load(why)) return false;
    void *app = vow_atspi_app(w);
    if (!app) { snprintf(why, 300, "%s does not publish its text (AT-SPI); GTK and Qt apps do, and Chrome with --force-renderer-accessibility", w->app); return false; }
    void *win = vow_atspi_window(app, w); int seen = 0;
    vow_atspi_walk(win ? win : app, 0, &seen, vow_atspi_text_one, out);
    if (win) va.unref(win);
    va.unref(app);
    return true;
}
/* the tallest vertical scroll bar: its value moves by the bar's own height in pixels a page, as GTK's do */
typedef struct { void *best; int height; } VowAtspiScroll;
static bool vow_atspi_scroll_one(void *acc, const char *role, const char *name, void *ctx) {
    (void)name; VowAtspiScroll *s = (VowAtspiScroll *)ctx;
    if (strcmp(role, "scroll bar")) return true;
    void *err = NULL, *c = va.comp ? va.comp(acc) : NULL; VowAtspiRect *r = c ? va.extents(c, 0, &err) : NULL; vow_atspi_clear(&err);
    if (r && r->height > r->width && r->height > s->height) {
        void *v = va.value ? va.value(acc) : NULL;
        if (v) { if (s->best) va.unref(s->best); s->best = v; s->height = r->height; }
    }
    if (r) va.gfree(r);
    if (c) va.unref(c);
    return true;
}
static bool vow_ctl_scroll(const VowCtlWin *w, int pages, char *why) {
    if (!vow_atspi_load(why)) return false;
    if (!va.val_get || !va.val_set) { snprintf(why, 300, "this AT-SPI cannot scroll"); return false; }
    void *app = vow_atspi_app(w);
    if (!app) { snprintf(why, 300, "%s does not publish its scroll bars (AT-SPI); GTK and Qt apps do", w->app); return false; }
    void *win = vow_atspi_window(app, w); int seen = 0;
    VowAtspiScroll s = { NULL, 0 };
    vow_atspi_walk(win ? win : app, 0, &seen, vow_atspi_scroll_one, &s);
    if (win) va.unref(win);
    va.unref(app);
    if (!s.best) { snprintf(why, 300, "%s shows no scroll bar to move (AT-SPI)", w->app); return false; }
    void *err = NULL;
    double now = va.val_get(s.best, &err); vow_atspi_clear(&err);
    double lo = va.val_min ? va.val_min(s.best, &err) : 0; vow_atspi_clear(&err);
    double hi = va.val_max ? va.val_max(s.best, &err) : now; vow_atspi_clear(&err);
    double to = now + pages * 0.9 * s.height;
    if (to < lo) to = lo;
    if (to > hi) to = hi;
    bool ok = va.val_set(s.best, to, &err); vow_atspi_clear(&err);
    va.unref(s.best);
    if (!ok) snprintf(why, 300, "%s would not scroll", w->app);
    return ok;
}

/* =============================== iOS: no app may see or control another =============================== */
#else
static bool vow_ios_no(char *why) { snprintf(why, 300, "iOS lets no app see or control others"); return false; }
static bool vow_ctl_list(VowCtlWin *out, int *n, char *why) { (void)out; *n = 0; return vow_ios_no(why); }
static bool vow_ctl_grab(const VowCtlWin *w, uint8_t **rgba, int *pw, int *ph, char *why) { (void)w; (void)rgba; (void)pw; (void)ph; return vow_ios_no(why); }
static bool vow_ctl_size(int *w, int *h, char *why) { *w = *h = 0; return vow_ios_no(why); }
static bool vow_ctl_raise(const VowCtlWin *w, char *why) { (void)w; return vow_ios_no(why); }
static bool vow_ctl_place(const char *app, const int r[4], char *why) { (void)app; (void)r; return vow_ios_no(why); }
static bool vow_ctl_room(const char *app, int r[4], char *why) { (void)app; (void)r; return vow_ios_no(why); }
static bool vow_ctl_click_at(int x, int y, char *why) { (void)x; (void)y; return vow_ios_no(why); }
static bool vow_ctl_type_utf8(const char *s, char *why) { (void)s; return vow_ios_no(why); }
static bool vow_ctl_key(int mods, const char *key, char *why) { (void)mods; (void)key; return vow_ios_no(why); }
static int64_t vow_ctl_idle_ms(void) { return -1; }
static bool vow_ctl_escape_down(void) { return false; }
static bool vow_ctl_find(const VowCtlWin *w, const char *text, VowMB *json, int *count, char *why) { (void)w; (void)text; (void)json; (void)count; return vow_ios_no(why); }
static int vow_ctl_press(const VowCtlWin *w, const char *name, int r[4], char *why) { (void)w; (void)name; (void)r; vow_ios_no(why); return 0; }
static bool vow_ctl_text(const VowCtlWin *w, VowCtlText *out, char *why) { (void)w; (void)out; return vow_ios_no(why); }
static bool vow_ctl_scroll(const VowCtlWin *w, int pages, char *why) { (void)w; (void)pages; return vow_ios_no(why); }
#endif

#endif
#endif
