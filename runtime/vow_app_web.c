/* vow_app_web.c - the app shell on Windows and Linux (and on a Mac with VOW_APP_SHELL=browser, to try it).
 *
 * The page runs in the system's browser, in an app window when Edge or Chrome is installed, and talks to the
 * program over HTTP on 127.0.0.1 only. Every path starts with a random token, so no other page or program on this
 * computer can load the page or call the app's functions; the Host and Origin headers are checked as well, so a
 * renamed address (DNS rebinding) gets nowhere. The page gets the same Content Security Policy as in the native
 * shell: no internet, no files, no devices; everything goes through the app's pub Vow functions, run one at a time.
 *
 * Closing the window ends the program, as does a page that has been silent for three minutes.
 * Window settings (vow-window, vow-menubar) need the native shell and are left out here; so is the camera.
 * Compiled with the program's C by vowc, never on its own.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <pthread.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <bcrypt.h>
typedef SOCKET VowSock;
#define VOW_BAD_SOCK INVALID_SOCKET
#define vow_sock_shut(s) closesocket(s)
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <limits.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
typedef int VowSock;
#define VOW_BAD_SOCK (-1)
#define vow_sock_shut(s) close(s)
#endif

bool vow_app_dispatch(const char *name, size_t nlen, const char *args, size_t alen, char **out, size_t *outlen);
extern const char vow_app_js[];          /* generated: window.vow with one function per pub fn */
extern const char vow_app_ui[];          /* the ui/ folder, absolute, for vowc run */

bool vow_app_camera_start(int64_t w, int64_t h) { (void)w; (void)h; return false; }   /* the camera needs the native shell */
void vow_app_camera_stop(void) {}

static const char *CSP = "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; "
                         "img-src 'self' data: blob:; media-src 'self' blob:; font-src 'self' data:; connect-src 'self'; "
                         "worker-src 'self' blob:; frame-src 'none'; object-src 'none'; frame-ancestors 'none'";

static char token[33], host1[64], host2[64], origin1[80], origin2[80], root[4096];
static pthread_mutex_t vowLock = PTHREAD_MUTEX_INITIALIZER;     /* Vow code runs one call at a time */
static pthread_mutex_t clockLock = PTHREAD_MUTEX_INITIALIZER;
static time_t lastSeen, byeAt;           /* the page's last request; when it said goodbye (0: it has not) */
static bool seenPage;

static void touch(bool bye) {
    pthread_mutex_lock(&clockLock);
    lastSeen = time(NULL); byeAt = bye ? lastSeen : 0;
    pthread_mutex_unlock(&clockLock);
}

static bool randomBytes(uint8_t *p, size_t n) {
#ifdef _WIN32
    return BCryptGenRandom(NULL, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    FILE *f = fopen("/dev/urandom", "rb"); if (!f) return false;
    bool ok = fread(p, 1, n, f) == n; fclose(f); return ok;
#endif
}

/* the folder the program is in, for a built app that carries ui/ beside it */
static void exeDir(char *out, size_t n) {
    out[0] = 0;
#ifdef _WIN32
    DWORD k = GetModuleFileNameA(NULL, out, (DWORD)n); if (!k || k >= n) { out[0] = 0; return; }
#elif defined(__APPLE__)
    char raw[PATH_MAX]; uint32_t sz = sizeof raw;
    if (_NSGetExecutablePath(raw, &sz) != 0 || !realpath(raw, out)) { out[0] = 0; return; }
#else
    ssize_t k = readlink("/proc/self/exe", out, n - 1); if (k <= 0) { out[0] = 0; return; } out[k] = 0;
#endif
    char *slash = strrchr(out, '/');
#ifdef _WIN32
    char *bs = strrchr(out, '\\'); if (bs > slash) slash = bs;
#endif
    if (slash) *slash = 0;
}

static char *readAll(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    size_t cap = 1 << 16, k = 0, got; char *b = (char *)malloc(cap);
    while (b && (got = fread(b + k, 1, cap - k, f)) > 0) {
        k += got;
        if (k == cap) { char *w = (char *)realloc(b, cap *= 2); if (!w) { free(b); b = NULL; } else b = w; }
    }
    fclose(f); *len = k; return b;
}

static bool sendAll(VowSock s, const char *p, size_t n) {
    while (n) {
#ifdef _WIN32
        int k = send(s, p, (int)(n > 1 << 30 ? 1 << 30 : n), 0);
#elif defined(MSG_NOSIGNAL)
        ssize_t k = send(s, p, n, MSG_NOSIGNAL);
#else
        ssize_t k = send(s, p, n, 0);
#endif
        if (k <= 0) return false;
        p += k; n -= (size_t)k;
    }
    return true;
}

static void reply(VowSock s, int status, const char *type, const char *body, size_t n) {
    const char *why = status == 200 ? "OK" : status == 204 ? "No Content" : status == 403 ? "Forbidden"
                    : status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" : status == 413 ? "Too Large"
                    : status == 500 ? "Failed" : "Bad Request";
    char h[1400];
    int k = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nContent-Security-Policy: %s\r\n"
                     "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
                     "Connection: close\r\n\r\n", status, why, type, n, CSP);
    if (sendAll(s, h, (size_t)k) && n) sendAll(s, body, n);
}
static void replyText(VowSock s, int status, const char *t) { reply(s, status, "text/plain; charset=utf-8", t, strlen(t)); }

static const char *mimeFor(const char *path) {
    const char *dot = strrchr(path, '.'); if (!dot) return "application/octet-stream";
    static const char *map[][2] = {
        {"html", "text/html; charset=utf-8"}, {"htm", "text/html; charset=utf-8"}, {"css", "text/css"},
        {"js", "text/javascript"}, {"mjs", "text/javascript"}, {"json", "application/json"}, {"svg", "image/svg+xml"},
        {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"},
        {"ico", "image/x-icon"}, {"woff", "font/woff"}, {"woff2", "font/woff2"}, {"ttf", "font/ttf"}, {"otf", "font/otf"},
        {"wasm", "application/wasm"}, {"mp4", "video/mp4"}, {"webm", "video/webm"}, {"mp3", "audio/mpeg"},
        {"wav", "audio/wav"}, {"txt", "text/plain; charset=utf-8"}};
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        const char *a = dot + 1, *b = map[i][0];
        while (*a && *b && tolower((unsigned char)*a) == *b) { a++; b++; }
        if (!*a && !*b) return map[i][1];
    }
    return "application/octet-stream";
}

/* vow.js: how this page reaches the program, then the program's own functions */
static void sendScript(VowSock s) {
    char shim[1200];
    int k = snprintf(shim, sizeof shim,
        "(() => {\n"
        "  const base = \"/%s/_vow/\";\n"
        "  window.__vowPost = m => fetch(base + \"call/\" + encodeURIComponent(m.name), { method: \"POST\", body: m.args })\n"
        "    .then(r => r.text().then(t => r.ok ? t : Promise.reject(new Error(t))));\n"
        "  setInterval(() => fetch(base + \"ping\", { method: \"POST\" }).catch(() => {}), 20000);\n"
        "  addEventListener(\"pagehide\", () => navigator.sendBeacon(base + \"bye\"));\n"
        "})();\n", token);
    size_t jn = strlen(vow_app_js), n = (size_t)k + jn;
    char *b = (char *)malloc(n); if (!b) { replyText(s, 500, "out of memory"); return; }
    memcpy(b, shim, (size_t)k); memcpy(b + k, vow_app_js, jn);
    reply(s, 200, "text/javascript", b, n); free(b);
}

/* a page from ui/: HTML gets vow.js as its first script */
static void sendFile(VowSock s, const char *rel) {
    for (const char *p = rel; *p; p++) if (*p == '\\' || *p == ':' || (*p == '.' && p[1] == '.')) { replyText(s, 403, "no"); return; }
    char path[8192]; snprintf(path, sizeof path, "%s/%s", root, *rel ? rel : "index.html");
    size_t n; char *d = readAll(path, &n);
    if (!d) { replyText(s, 404, "not found"); return; }
    const char *type = mimeFor(path);
    if (!strncmp(type, "text/html", 9)) {
        char tag[200]; int tn = snprintf(tag, sizeof tag, "<script src=\"/%s/_vow/vow.js\"></script>", token);
        size_t at = 0;
        for (size_t i = 0; i + 5 <= n; i++)
            if (d[i] == '<' && tolower((unsigned char)d[i + 1]) == 'h' && tolower((unsigned char)d[i + 2]) == 'e' &&
                tolower((unsigned char)d[i + 3]) == 'a' && tolower((unsigned char)d[i + 4]) == 'd' && (i + 5 == n || d[i + 5] == '>' || isspace((unsigned char)d[i + 5]))) {
                char *gt = memchr(d + i, '>', n - i); if (gt) at = (size_t)(gt - d) + 1; break;
            }
        char *o = (char *)malloc(n + (size_t)tn);
        if (o) { memcpy(o, d, at); memcpy(o + at, tag, (size_t)tn); memcpy(o + at + tn, d + at, n - at); reply(s, 200, type, o, n + (size_t)tn); free(o); }
        else replyText(s, 500, "out of memory");
    } else reply(s, 200, type, d, n);
    free(d);
}

static void urlDecode(char *s) {
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hx[3] = { s[1], s[2], 0 }; *o++ = (char)strtol(hx, NULL, 16); s += 2;
        } else *o++ = *s;
    }
    *o = 0;
}

static bool sameCase(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

/* the value of header name in head (lines after the first), copied into out; false if absent */
static bool header(const char *head, const char *name, char *out, size_t n) {
    size_t nl = strlen(name);
    for (const char *l = strstr(head, "\r\n"); l && l[2]; l = strstr(l + 2, "\r\n")) {
        const char *p = l + 2;
        if (sameCase(p, name, nl) && p[nl] == ':') {
            p += nl + 1; while (*p == ' ' || *p == '\t') p++;
            const char *e = strstr(p, "\r\n"); size_t k = e ? (size_t)(e - p) : strlen(p);
            if (k >= n) k = n - 1;
            memcpy(out, p, k); out[k] = 0; return true;
        }
    }
    return false;
}

static void serve(VowSock s) {
    size_t cap = 1 << 14, k = 0; char *buf = (char *)malloc(cap + 1); char *end = NULL;
    while (buf && !end) {
        if (k == cap) { if (cap >= (1 << 16)) { replyText(s, 413, "headers too large"); free(buf); return; } char *w = (char *)realloc(buf, (cap *= 2) + 1); if (!w) break; buf = w; }
        int got = (int)recv(s, buf + k, (int)(cap - k), 0);
        if (got <= 0) { free(buf); return; }          /* a browser's spare connection, closed unused */
        k += (size_t)got; buf[k] = 0; end = strstr(buf, "\r\n\r\n");
    }
    if (!buf) return;
    size_t headLen = (size_t)(end - buf) + 4;
    char host[128] = "", origin[128] = "", clen[32] = "0";
    end[2] = 0;                                       /* the head, ending at its last \r\n */
    header(buf, "Host", host, sizeof host);
    bool hasOrigin = header(buf, "Origin", origin, sizeof origin);
    header(buf, "Content-Length", clen, sizeof clen);
    char method[8] = "", target[2048] = "";
    if (sscanf(buf, "%7s %2047s", method, target) != 2) { replyText(s, 400, "bad request"); free(buf); return; }
    if (strcmp(host, host1) && strcmp(host, host2)) { replyText(s, 403, "not this address"); free(buf); return; }
    if (hasOrigin && strcmp(origin, origin1) && strcmp(origin, origin2)) { replyText(s, 403, "not this page"); free(buf); return; }
    char *q = strchr(target, '?'); if (q) *q = 0;
    size_t tl = strlen(token);
    if (target[0] != '/' || strncmp(target + 1, token, tl) || target[1 + tl] != '/') { replyText(s, 404, "not found"); free(buf); return; }
    char *rel = target + 2 + tl;
    urlDecode(rel);
    size_t blen = (size_t)strtoull(clen, NULL, 10);
    if (blen > (32u << 20)) { replyText(s, 413, "too large"); free(buf); return; }
    char *body = (char *)malloc(blen + 1); size_t have = k - headLen;
    if (!body) { free(buf); return; }
    if (have > blen) have = blen;
    memcpy(body, buf + headLen, have);
    while (have < blen) { int got = (int)recv(s, body + have, (int)(blen - have), 0); if (got <= 0) break; have += (size_t)got; }
    body[have] = 0; free(buf);
    if (have < blen) { free(body); return; }

    bool post = !strcmp(method, "POST");
    if (!strcmp(rel, "_vow/vow.js")) sendScript(s);
    else if (!strcmp(rel, "_vow/ping")) { touch(false); reply(s, 204, "text/plain", "", 0); }
    else if (!strcmp(rel, "_vow/bye")) { touch(true); reply(s, 204, "text/plain", "", 0); }
    else if (!strncmp(rel, "_vow/call/", 10)) {
        if (!post) { replyText(s, 405, "POST"); free(body); return; }
        touch(false);
        const char *name = rel + 10;
        if (!strncmp(name, "_vow/", 5)) reply(s, 200, "text/plain", "", 0);   /* window moves and menu bar: the native shell's */
        else {
            char *out = NULL; size_t on = 0;
            pthread_mutex_lock(&vowLock);
            bool ok = vow_app_dispatch(name, strlen(name), body, have, &out, &on);
            pthread_mutex_unlock(&vowLock);
            reply(s, ok ? 200 : 500, "text/plain; charset=utf-8", out ? out : "", out ? on : 0);
            free(out);
        }
    } else if (!post) {
        if (!*rel || !strcmp(rel, "index.html")) { pthread_mutex_lock(&clockLock); seenPage = true; pthread_mutex_unlock(&clockLock); touch(false); }
        sendFile(s, rel);
    } else replyText(s, 405, "GET");
    free(body);
}

static void *connection(void *arg) {
    VowSock s = (VowSock)(intptr_t)arg;
    serve(s);
    /* close gently: say we are done, then read what the browser still sends (an unread body would make the
       close a reset, and the browser could lose the reply), for at most a second */
#ifdef _WIN32
    shutdown(s, SD_SEND);
#else
    shutdown(s, SHUT_WR);
#endif
    char drain[4096];
    for (int i = 0; i < 20; i++) {
        fd_set r; FD_ZERO(&r); FD_SET(s, &r);
        struct timeval tv = { 0, 50000 };
        if (select((int)s + 1, &r, NULL, NULL, &tv) <= 0 || recv(s, drain, sizeof drain, 0) <= 0) break;
    }
    vow_sock_shut(s);
    return NULL;
}

/* the page in an app window: Edge or Chrome (--app), else the default browser; VOW_APP_NO_OPEN leaves it to you */
static void openPage(const char *url) {
    const char *no = getenv("VOW_APP_NO_OPEN"); if (no && *no) return;
#ifdef _WIN32
    char args[300]; snprintf(args, sizeof args, "--app=%s", url);
    if ((INT_PTR)ShellExecuteA(NULL, "open", "msedge", args, NULL, SW_SHOWNORMAL) <= 32)
        ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    char cmd[400]; snprintf(cmd, sizeof cmd, "open '%s'", url); if (system(cmd)) {}
#else
    static const char *apps[] = { "google-chrome", "chromium", "chromium-browser", "microsoft-edge", "brave-browser" };
    char cmd[400];
    for (size_t i = 0; i < sizeof apps / sizeof apps[0]; i++) {
        snprintf(cmd, sizeof cmd, "command -v %s >/dev/null 2>&1", apps[i]);
        if (system(cmd) == 0) { snprintf(cmd, sizeof cmd, "%s --app='%s' >/dev/null 2>&1 &", apps[i], url); if (system(cmd)) {} return; }
    }
    snprintf(cmd, sizeof cmd, "xdg-open '%s' >/dev/null 2>&1 &", url); if (system(cmd)) {}
#endif
}

int vow_app_run(const char *name) {
#ifdef _WIN32
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    char dir[4096]; exeDir(dir, sizeof dir);
    char probe[4200]; snprintf(probe, sizeof probe, "%s/ui/index.html", dir);
    FILE *f = dir[0] ? fopen(probe, "rb") : NULL;
    if (f) { fclose(f); snprintf(root, sizeof root, "%s/ui", dir); }
    else snprintf(root, sizeof root, "%s", vow_app_ui);

    uint8_t r[16];
    if (!randomBytes(r, sizeof r)) { fprintf(stderr, "%s: no random numbers for the page's token\n", name); return 1; }
    for (int i = 0; i < 16; i++) snprintf(token + 2 * i, 3, "%02x", r[i]);

    VowSock ls = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;    /* this computer only, any free port */
    socklen_t al = sizeof a;
    if (ls == VOW_BAD_SOCK || bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 32) != 0 ||
        getsockname(ls, (struct sockaddr *)&a, &al) != 0) {
        fprintf(stderr, "%s: could not open a port on 127.0.0.1 for the page\n", name); return 1;
    }
    int port = ntohs(a.sin_port);
    snprintf(host1, sizeof host1, "127.0.0.1:%d", port); snprintf(host2, sizeof host2, "localhost:%d", port);
    snprintf(origin1, sizeof origin1, "http://%s", host1); snprintf(origin2, sizeof origin2, "http://%s", host2);
    char url[200]; snprintf(url, sizeof url, "http://127.0.0.1:%d/%s/", port, token);
    fprintf(stderr, "%s: open %s\n", name, url); fflush(stderr);
    time_t started = time(NULL); touch(false);
    openPage(url);

    for (;;) {
        fd_set rd; FD_ZERO(&rd); FD_SET(ls, &rd);
        struct timeval tv = { 1, 0 };
        int n = select((int)ls + 1, &rd, NULL, NULL, &tv);
        if (n > 0) {
            VowSock c = accept(ls, NULL, NULL);
            if (c != VOW_BAD_SOCK) {
#ifdef _WIN32
                DWORD to = 15000; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&to, sizeof to);
#else
                struct timeval to = { 15, 0 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to);
#endif
                pthread_t th;
                if (pthread_create(&th, NULL, connection, (void *)(intptr_t)c) == 0) pthread_detach(th);
                else vow_sock_shut(c);
            }
        }
        pthread_mutex_lock(&clockLock);
        time_t now = time(NULL);
        bool closed = byeAt && now - byeAt >= 3;                          /* the window closed and no page came back */
        bool silent = seenPage ? now - lastSeen > 180 : now - started > 300;
        pthread_mutex_unlock(&clockLock);
        if (closed || silent) break;
    }
    pthread_mutex_lock(&vowLock);                 /* let a call that is running finish */
    fflush(stdout);
    return 0;
}
