/* vow_desktop.h - the desktop: the clipboard, notifications, opening links, files and apps, and the event queue.

   Every function here is an effect a reviewer sees in the header: Clipboard(read), Clipboard(write), Notify, Open.
   Underneath, two checks the program cannot switch off:
     VOW_AUDIT=FILE    each desktop action is one JSON line in FILE: when, what, the detail, and how it went
                       (clipboard text is never logged, only its size)
     VOW_CONFIRM=1     each action that changes something (writing the clipboard, a notification, opening anything)
                       is asked about on the terminal first; with no terminal to ask on, the answer is no
   Links are only http, https and mailto (and never a mailto that attaches a file); open_file opens documents and
   folders, never programs; open_app takes a plain app name, never a path. Helper programs get their arguments as
   an argument list, never through a shell.

   Per system: macOS pbcopy/pbpaste, osascript and open (by absolute path); Linux wl-clipboard or xclip or xsel,
   notify-send, xdg-open and gtk-launch; Windows the Win32 clipboard, a notification-area balloon (a toast on
   Windows 10 and 11) and ShellExecute; iOS UIPasteboard, UserNotifications and UIApplication (vow_app_ios.m).

   The event queue: next_event() waits for the next thing that happened and returns it as a LoopEvent:
     "timer"      a timer from timer_every or timer_after is due (id: the timer)
     "clipboard"  after clipboard_watch(), the clipboard now holds other text (text: the new text)
     "model"      a piece of a reply from chat_stream (id: the stream, text: the piece)
     "model_end"  that reply is complete (text: why, if it failed)
     "call"       in an app, or under --mcp, with fn main: a page call or tools/call (id, name, text: the arguments)
     "stop"       after stop_events(), the person pressed Escape: nothing is typed or clicked until control_resume()
     "shutdown"   Ctrl-C or SIGTERM, or under --mcp stdin closed and every call answered: leave the loop
   Everything runs alongside; the program handles one event at a time, inside arena { } in its loop. */
#include <fcntl.h>
#ifndef _WIN32
#include <spawn.h>
#include <poll.h>
#include <signal.h>
extern char **environ;
#endif

/* ---------- the safety gate ---------- */
static void vow_dt_json(FILE *f, const char *s, size_t cap) {
    fputc('"', f);
    for (size_t i = 0; s[i] && i < cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}
/* one line in VOW_AUDIT: outcome is "ok", "failed" or "declined" */
static void vow_dt_audit(const char *action, const char *detail, const char *outcome) {
    const char *path = getenv("VOW_AUDIT");
    if (!path || !*path) return;
    FILE *f = fopen(path, "ab");
    if (!f) return;
    time_t t = time(NULL); struct tm g;
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    char when[32]; strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", &g);
    fprintf(f, "{\"at\": \"%s\", \"action\": \"%s\", \"detail\": ", when, action);
    vow_dt_json(f, detail, 300);
    fprintf(f, ", \"outcome\": \"%s\"}\n", outcome);
    fclose(f);
}
/* VOW_CONFIRM: ask on the terminal itself (not stdin, which may be a pipe of data); no terminal means no */
static bool vow_dt_ask(const char *q) {
    static bool warned;
#ifdef _WIN32
    HANDLE in = CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE out = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    bool ok = false, asked = in != INVALID_HANDLE_VALUE && out != INVALID_HANDLE_VALUE;
    if (asked) {
        char m[700]; int n = snprintf(m, sizeof m, "Allow: %s? [y/N] ", q); DWORD w, r;
        char ans[16] = {0};
        asked = WriteConsoleA(out, m, (DWORD)(n < (int)sizeof m ? n : (int)sizeof m - 1), &w, NULL) && ReadConsoleA(in, ans, sizeof ans - 1, &r, NULL);
        ok = asked && (ans[0] == 'y' || ans[0] == 'Y');
    }
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
#else
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY);
    bool ok = false, asked = fd >= 0;
    if (asked) {
        char m[700]; int n = snprintf(m, sizeof m, "Allow: %s? [y/N] ", q);
        char ans[16] = {0};
        asked = write(fd, m, (size_t)(n < (int)sizeof m ? n : (int)sizeof m - 1)) > 0 && read(fd, ans, sizeof ans - 1) > 0;
        ok = asked && (ans[0] == 'y' || ans[0] == 'Y');
        close(fd);
    }
#endif
    if (!asked && !warned) { warned = true; fprintf(stderr, "VOW_CONFIRM: there is no terminal to ask on, so every desktop action is declined\n"); }
    return ok;
}
/* may this action go ahead? Logs a decline; the caller logs how it went */
static bool vow_dt_allow(const char *action, const char *detail) {
    const char *c = getenv("VOW_CONFIRM");
    if (!c || !*c || !strcmp(c, "0")) return true;
    char q[600]; snprintf(q, sizeof q, "%s %.500s", action, detail);
    if (vow_dt_ask(q)) return true;
    vow_dt_audit(action, detail, "declined");
    return false;
}
static bool vow_dt_done(const char *action, const char *detail, bool ok) { vow_dt_audit(action, detail, ok ? "ok" : "failed"); return ok; }
static void vow_dt_hint(bool *shown, const char *m) { if (!*shown) { *shown = true; fprintf(stderr, "%s\n", m); } }
static char *vow_dt_cstr(VS_u8 s) {
    char *p = (char *)malloc((size_t)s.len + 1);
    if (p) { memcpy(p, s.ptr, (size_t)s.len); p[s.len] = 0; }
    return p;
}
static bool vow_dt_has_nul(VS_u8 s) { return memchr(s.ptr, 0, (size_t)s.len) != NULL; }
#define VOW_CLIP_MAX ((int64_t)16 << 20)

/* ---------- running a helper program: an argument list, never a shell ---------- */
typedef struct { char *p; size_t n, cap; } VowDtBuf;
static void vow_dt_put(VowDtBuf *b, const void *p, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->n + n + 1) c *= 2;
        char *q = (char *)realloc(b->p, c); if (!q) return;
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, p, n); b->n += n; b->p[b->n] = 0;
}
#ifdef _WIN32
/* run a PowerShell script (given as -EncodedCommand, so nothing in it is quoted) with VOW_DT_FILE set, text on its
   stdin and its stdout kept; -1 if it did not finish in time */
static int vow_dt_ps(const char *script, const char *in, const char *wav, VowDtBuf *out, DWORD ms) {
    int wn = MultiByteToWideChar(CP_UTF8, 0, script, -1, NULL, 0);
    wchar_t *ws = (wchar_t *)calloc((size_t)wn, sizeof(wchar_t));
    if (!ws) return -1;
    MultiByteToWideChar(CP_UTF8, 0, script, -1, ws, wn);
    const unsigned char *b = (const unsigned char *)ws; size_t bn = (size_t)(wn - 1) * 2;
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t cl = 120 + (bn + 2) / 3 * 4;
    wchar_t *cmd = (wchar_t *)calloc(cl, sizeof(wchar_t));
    if (!cmd) { free(ws); return -1; }
    size_t k = (size_t)swprintf(cmd, cl, L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand ");
    for (size_t i = 0; i < bn; i += 3) {
        unsigned v = (unsigned)b[i] << 16 | (i + 1 < bn ? (unsigned)b[i + 1] << 8 : 0) | (i + 2 < bn ? b[i + 2] : 0);
        cmd[k++] = (wchar_t)A[v >> 18 & 63]; cmd[k++] = (wchar_t)A[v >> 12 & 63];
        cmd[k++] = i + 1 < bn ? (wchar_t)A[v >> 6 & 63] : L'='; cmd[k++] = i + 2 < bn ? (wchar_t)A[v & 63] : L'=';
    }
    cmd[k] = 0; free(ws);
    wchar_t ww[MAX_PATH] = L"";
    if (wav) MultiByteToWideChar(CP_UTF8, 0, wav, -1, ww, MAX_PATH);
    SetEnvironmentVariableW(L"VOW_DT_FILE", wav ? ww : NULL);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE ir, iw, or_, ow;
    if (!CreatePipe(&ir, &iw, &sa, 0)) { free(cmd); return -1; }
    if (!CreatePipe(&or_, &ow, &sa, 0)) { CloseHandle(ir); CloseHandle(iw); free(cmd); return -1; }
    SetHandleInformation(iw, HANDLE_FLAG_INHERIT, 0); SetHandleInformation(or_, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); memset(&pi, 0, sizeof pi);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = ir; si.hStdOutput = ow; si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    BOOL started = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(ir); CloseHandle(ow); free(cmd);
    SetEnvironmentVariableW(L"VOW_DT_FILE", NULL);
    if (!started) { CloseHandle(iw); CloseHandle(or_); return -1; }
    DWORD put;
    if (in && *in) WriteFile(iw, in, (DWORD)strlen(in), &put, NULL);
    CloseHandle(iw);
    DWORD start = GetTickCount(); int rc = -1;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(or_, NULL, 0, NULL, &avail, NULL) && avail) {
            char chunk[4096]; DWORD got = 0;
            if (!ReadFile(or_, chunk, avail < sizeof chunk ? avail : sizeof chunk, &got, NULL) || !got) break;
            vow_dt_put(out, chunk, got);
        }
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            DWORD avail2 = 0; char chunk[4096]; DWORD got = 0;
            while (PeekNamedPipe(or_, NULL, 0, NULL, &avail2, NULL) && avail2 && ReadFile(or_, chunk, avail2 < sizeof chunk ? avail2 : sizeof chunk, &got, NULL) && got)
                vow_dt_put(out, chunk, got);
            DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); rc = (int)code;
            break;
        }
        if (GetTickCount() - start > ms) { TerminateProcess(pi.hProcess, 1); break; }
    }
    CloseHandle(or_); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return rc;
}
/* the script's last words: "ERR:why" on stdout when it fails */
static bool vow_dt_ps_ok(int rc, VowDtBuf *out, const char *what, char *why) {
    if (rc == 0) return true;
    const char *e = out->p ? strstr(out->p, "ERR:") : NULL;
    snprintf(why, 300, "%s%s", e ? "" : what, e ? e + 4 : (rc < 0 ? " (it did not finish)" : ""));
    for (char *q = why; *q; q++) if (*q == '\r' || *q == '\n') *q = ' ';
    return false;
}
#endif
#if defined(__APPLE__) && !defined(VOW_IOS)
#include <mach-o/dyld.h>
#endif
/* this program's own file, as UTF-8 */
static bool vow_dt_self(char exe[4096]) {
    exe[0] = 0;
#if defined(_WIN32)
    wchar_t w[4096]; DWORD n = GetModuleFileNameW(NULL, w, 4096);
    return n && n < 4096 && WideCharToMultiByte(CP_UTF8, 0, w, -1, exe, 4096, NULL, NULL);
#elif defined(VOW_IOS)
    return false;
#elif defined(__APPLE__)
    char raw[4096]; uint32_t sz = sizeof raw;
    return _NSGetExecutablePath(raw, &sz) == 0 && realpath(raw, exe);
#else
    ssize_t n = readlink("/proc/self/exe", exe, 4095);
    if (n <= 0) return false;
    exe[n] = 0;
    return true;
#endif
}
#if !defined(_WIN32) && !defined(VOW_IOS)
/* is a program on PATH? */
static bool vow_dt_have(const char *name) {
    const char *path = getenv("PATH");
    if (!path) return false;
    char buf[4096];
    for (const char *p = path; *p;) {
        const char *e = strchr(p, ':'); size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n && n + strlen(name) + 2 < sizeof buf) {
            memcpy(buf, p, n); buf[n] = '/'; strcpy(buf + n + 1, name);
            if (access(buf, X_OK) == 0) return true;
        }
        if (!e) break;
        p = e + 1;
    }
    return false;
}
static int64_t vow_dt_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
/* run argv (found on PATH unless absolute) with in on its stdin and its stdout into out; the exit status, -1 if it
   could not start or took longer than ms. With leave, a helper still running at the deadline is left running and
   counts as started (xdg-open may stay with the app it opened). */
static int vow_dt_run(const char *const *argv, const char *in, size_t inn, VowDtBuf *out, int ms, bool leave) {
    int ip[2] = {-1, -1}, op[2] = {-1, -1};
    if (in && pipe(ip) != 0) return -1;
    if (out && pipe(op) != 0) { if (in) { close(ip[0]); close(ip[1]); } return -1; }
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    if (in) { posix_spawn_file_actions_adddup2(&fa, ip[0], 0); posix_spawn_file_actions_addclose(&fa, ip[1]); }
    else posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    if (out) { posix_spawn_file_actions_adddup2(&fa, op[1], 1); posix_spawn_file_actions_addclose(&fa, op[0]); }
    else posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    /* text is UTF-8: pbcopy and pbpaste read the locale to decide */
    size_t ne = 0; while (environ[ne]) ne++;
    char **env = (char **)calloc(ne + 2, sizeof *env); size_t k = 0;
    for (size_t i = 0; env && i < ne; i++) if (strncmp(environ[i], "LC_ALL=", 7) && strncmp(environ[i], "LC_CTYPE=", 9)) env[k++] = environ[i];
    if (env) env[k++] = (char *)"LC_CTYPE=en_US.UTF-8";
    pid_t pid;
    int rc = argv[0][0] == '/' ? posix_spawn(&pid, argv[0], &fa, NULL, (char *const *)argv, env ? env : environ)
                               : posix_spawnp(&pid, argv[0], &fa, NULL, (char *const *)argv, env ? env : environ);
    posix_spawn_file_actions_destroy(&fa); free(env);
    if (in) close(ip[0]);
    if (out) close(op[1]);
    if (rc != 0) { if (in) close(ip[1]); if (out) close(op[0]); return -1; }
    if (in) {
        void (*was)(int) = signal(SIGPIPE, SIG_IGN);       /* a helper that stops reading must not end this program */
        for (size_t at = 0; at < inn;) { ssize_t w = write(ip[1], in + at, inn - at); if (w <= 0) break; at += (size_t)w; }
        close(ip[1]);
        signal(SIGPIPE, was);
    }
    int64_t end = vow_dt_ms() + ms;
    if (out) {
        for (;;) {
            int64_t left = end - vow_dt_ms(); if (left <= 0) break;
            struct pollfd p = { op[0], POLLIN, 0 };
            if (poll(&p, 1, (int)left) <= 0) break;
            if (out->n + 65536 > out->cap) {
                size_t nc = out->cap ? out->cap * 2 : 65536;
                while (nc < out->n + 65536) nc *= 2;
                char *np = (char *)realloc(out->p, nc); if (!np) break;
                out->p = np; out->cap = nc;
            }
            ssize_t r = read(op[0], out->p + out->n, 65536);
            if (r <= 0) break;
            out->n += (size_t)r;
            if ((int64_t)out->n > VOW_CLIP_MAX) break;
        }
        close(op[0]);
    }
    for (;;) {
        int st; pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        if (w < 0) return -1;
        if (vow_dt_ms() >= end) {
            if (leave) return 0;
            kill(pid, SIGKILL); waitpid(pid, &st, 0); return -1;
        }
        struct timespec t = { 0, 5000000 }; nanosleep(&t, NULL);
    }
}
#endif

/* ---------- Windows: one hidden window owns the clipboard and the notification icon ---------- */
#ifdef _WIN32
#include <shellapi.h>
static HWND vow_dt_hwnd;
static LRESULT CALLBACK vow_dt_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
static HWND vow_dt_window(void) {
    if (vow_dt_hwnd) return vow_dt_hwnd;
    WNDCLASSW wc; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = vow_dt_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"VowDesktop";
    RegisterClassW(&wc);
    vow_dt_hwnd = CreateWindowExW(0, L"VowDesktop", L"Vow", 0, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    return vow_dt_hwnd;
}
static bool vow_dt_clip_open(void) {
    HWND h = vow_dt_window();
    for (int i = 0; i < 50; i++) { if (OpenClipboard(h)) return true; Sleep(10); }   /* another program may hold it a moment */
    return false;
}
static wchar_t *vow_dt_wide(const char *s, int n) {
    int k = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    wchar_t *w = (wchar_t *)calloc((size_t)k + 1, sizeof *w);
    if (w && k) MultiByteToWideChar(CP_UTF8, 0, s, n, w, k);
    return w;
}
#endif

/* ---------- macOS, inside an .app: in vow_notify_mac.m (1 posted, 0 not, -1 not in a bundle) ---------- */
#ifdef VOW_NOTIFY_MAC
int vow_mac_notify(const char *title, const char *body);
#endif

/* ---------- iOS: in vow_app_ios.m ---------- */
#ifdef VOW_IOS
char *vow_app_clip_get(size_t *n);
bool vow_app_clip_set(const char *p, size_t n);
bool vow_app_notify(const char *title, const char *body);
bool vow_app_open_url(const char *url);
#endif

/* ---------- the clipboard ---------- */
/* the clipboard's text, malloc'd (NULL if it could not be read; "" when it holds no text) */
static char *vow_dt_clip_get(size_t *n) {
    static bool hinted;
    *n = 0;
#if defined(VOW_IOS)
    return vow_app_clip_get(n);
#elif defined(_WIN32)
    if (!vow_dt_clip_open()) return NULL;
    char *r = NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *w = h ? (const wchar_t *)GlobalLock(h) : NULL;
    if (!w) r = (char *)calloc(1, 1);
    else {
        int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
        r = (char *)malloc(k > 0 ? (size_t)k : 1);
        if (r) {
            if (k > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, r, k, NULL, NULL); else r[0] = 0;
            size_t j = 0; for (size_t i = 0; r[i]; i++) if (!(r[i] == '\r' && r[i + 1] == '\n')) r[j++] = r[i];   /* CRLF to LF */
            r[j] = 0; *n = j;
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return r;
#else
    const char *const *argv;
#ifdef __APPLE__
    static const char *const mac[] = { "/usr/bin/pbpaste", NULL }; argv = mac;
#else
    static const char *const wl[] = { "wl-paste", "--no-newline", NULL }, *const xc[] = { "xclip", "-selection", "clipboard", "-o", NULL },
                             *const xs[] = { "xsel", "--clipboard", "--output", NULL };
    const char *wd = getenv("WAYLAND_DISPLAY"), *xd = getenv("DISPLAY");
    if (wd && *wd && vow_dt_have("wl-paste")) argv = wl;
    else if (xd && *xd && vow_dt_have("xclip")) argv = xc;
    else if (xd && *xd && vow_dt_have("xsel")) argv = xs;
    else { vow_dt_hint(&hinted, "clipboard: no clipboard here; on Linux install wl-clipboard (Wayland) or xclip (X11), and run in a desktop session"); return NULL; }
#endif
    VowDtBuf b = {0};
    int st = vow_dt_run(argv, NULL, 0, &b, 5000, false);
    (void)hinted;
    if (st < 0) { free(b.p); return NULL; }
    if (st != 0) { free(b.p); return (char *)calloc(1, 1); }   /* xclip and wl-paste fail when it holds no text */
    char *r = (char *)realloc(b.p, b.n + 1);
    if (!r) { free(b.p); return NULL; }
    r[b.n] = 0; *n = b.n;
    return r;
#endif
}
static bool vow_dt_clip_set(const char *s, size_t n) {
    static bool hinted;
#if defined(VOW_IOS)
    return vow_app_clip_set(s, n);
#elif defined(_WIN32)
    size_t lf = 0; for (size_t i = 0; i < n; i++) if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) lf++;
    char *crlf = (char *)malloc(n + lf + 1); if (!crlf) return false;
    size_t j = 0;
    for (size_t i = 0; i < n; i++) { if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) crlf[j++] = '\r'; crlf[j++] = s[i]; }
    crlf[j] = 0;
    wchar_t *w = vow_dt_wide(crlf, (int)j + 1); free(crlf);
    if (!w) return false;
    size_t bytes = (wcslen(w) + 1) * sizeof *w;
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (g) {
        void *p = GlobalLock(g); memcpy(p, w, bytes); GlobalUnlock(g);
        if (vow_dt_clip_open()) {
            EmptyClipboard();
            ok = SetClipboardData(CF_UNICODETEXT, g) != NULL;
            CloseClipboard();
        }
        if (!ok) GlobalFree(g);
    }
    free(w);
    return ok;
#else
    const char *const *argv;
#ifdef __APPLE__
    static const char *const mac[] = { "/usr/bin/pbcopy", NULL }; argv = mac;
#else
    static const char *const wl[] = { "wl-copy", NULL }, *const xc[] = { "xclip", "-selection", "clipboard", "-i", NULL },
                             *const xs[] = { "xsel", "--clipboard", "--input", NULL };
    const char *wd = getenv("WAYLAND_DISPLAY"), *xd = getenv("DISPLAY");
    if (wd && *wd && vow_dt_have("wl-copy")) argv = wl;
    else if (xd && *xd && vow_dt_have("xclip")) argv = xc;
    else if (xd && *xd && vow_dt_have("xsel")) argv = xs;
    else { vow_dt_hint(&hinted, "clipboard: no clipboard here; on Linux install wl-clipboard (Wayland) or xclip (X11), and run in a desktop session"); return false; }
#endif
    (void)hinted;
    return vow_dt_run(argv, s, n, NULL, 5000, false) == 0;
#endif
}
static VS_u8 vow_clipboard_read(VowArena *a, VOW_LOCP) {
    size_t n = 0; char *s = vow_dt_clip_get(&n);
    if ((int64_t)n > VOW_CLIP_MAX) n = (size_t)VOW_CLIP_MAX;
    char d[40]; snprintf(d, sizeof d, "%zu bytes", n);
    vow_dt_done("clipboard_read", d, s != NULL);
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_);
    if (s) { memcpy(r.ptr, s, n); free(s); }
    return r;
}
static bool vow_clipboard_write(VS_u8 text, VOW_LOCP) {
    if (text.len > VOW_CLIP_MAX) vow_panic("clipboard_write: the text is over 16 MiB", vf_, vl_);
    if (vow_dt_has_nul(text)) vow_panic("clipboard_write: text with a zero byte; the clipboard holds text", vf_, vl_);
    char d[40]; snprintf(d, sizeof d, "%lld bytes", (long long)text.len);
    if (!vow_dt_allow("clipboard_write", d)) return false;
    return vow_dt_done("clipboard_write", d, vow_dt_clip_set((const char *)text.ptr, (size_t)text.len));
}

/* ---------- notifications ---------- */
static bool vow_dt_notify(const char *title, const char *body) {
    static bool hinted;
#if defined(VOW_IOS)
    (void)hinted;
    return vow_app_notify(title, body);
#elif defined(_WIN32)
    (void)hinted;
    static NOTIFYICONDATAW nd; static bool added;
    HWND h = vow_dt_window(); if (!h) return false;
    if (!added) {
        memset(&nd, 0, sizeof nd); nd.cbSize = sizeof nd; nd.hWnd = h; nd.uID = 1;
        nd.uFlags = NIF_ICON | NIF_TIP; nd.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_INFORMATION);
        wcscpy(nd.szTip, L"Vow");
        if (!Shell_NotifyIconW(NIM_ADD, &nd)) return false;
        added = true;
    }
    wchar_t *t = vow_dt_wide(title, -1), *b = vow_dt_wide(body, -1);
    nd.uFlags = NIF_INFO; nd.dwInfoFlags = NIIF_INFO;
    wcsncpy(nd.szInfoTitle, t ? t : L"", 63); nd.szInfoTitle[63] = 0;
    wcsncpy(nd.szInfo, b && *b ? b : L" ", 255); nd.szInfo[255] = 0;
    free(t); free(b);
    return Shell_NotifyIconW(NIM_MODIFY, &nd) != 0;
#elif defined(__APPLE__)
    (void)hinted;
#ifdef VOW_NOTIFY_MAC
    int r = vow_mac_notify(title, body);         /* inside an .app: from that app (runtime/vow_notify_mac.m) */
    if (r >= 0) return r == 1;
#endif
    const char *argv[] = { "/usr/bin/osascript", "-e", "on run argv", "-e", "display notification (item 2 of argv) with title (item 1 of argv)",
                           "-e", "end run", title, body, NULL };
    return vow_dt_run(argv, NULL, 0, NULL, 10000, false) == 0;
#else
    if (!vow_dt_have("notify-send")) { vow_dt_hint(&hinted, "notify: on Linux install notify-send (libnotify-bin or libnotify) and run in a desktop session"); return false; }
    const char *argv[] = { "notify-send", "--app-name=Vow", "--", title, body, NULL };
    return vow_dt_run(argv, NULL, 0, NULL, 5000, false) == 0;
#endif
}
static bool vow_notify(VS_u8 title, VS_u8 body, VOW_LOCP) {
    if (title.len < 1 || title.len > 256) vow_panic("notify: the title is 1 to 256 bytes", vf_, vl_);
    if (body.len > 4096) vow_panic("notify: the body is at most 4096 bytes", vf_, vl_);
    if (vow_dt_has_nul(title) || vow_dt_has_nul(body)) vow_panic("notify: text with a zero byte", vf_, vl_);
    char *t = vow_dt_cstr(title), *b = vow_dt_cstr(body);
    bool ok = false;
    if (t && b && vow_dt_allow("notify", t)) ok = vow_dt_done("notify", t, vow_dt_notify(t, b));
    free(t); free(b);
    return ok;
}

/* ---------- opening links, files and apps ---------- */
static bool vow_dt_launch(const char *what, const char *arg) {
#if defined(VOW_IOS)
    (void)what; (void)arg;
    return false;
#elif defined(_WIN32)
    (void)what;
    wchar_t *w = vow_dt_wide(arg, -1); if (!w) return false;
    bool ok = (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
    free(w);
    return ok;
#elif defined(__APPLE__)
    const char *argv[] = { "/usr/bin/open", what[0] == 'a' ? "-a" : arg, what[0] == 'a' ? arg : NULL, NULL };
    return vow_dt_run(argv, NULL, 0, NULL, 10000, false) == 0;
#else
    static bool hinted;
    const char *tool = what[0] == 'a' ? "gtk-launch" : "xdg-open";
    if (!vow_dt_have(tool)) { vow_dt_hint(&hinted, what[0] == 'a' ? "open_app: on Linux this needs gtk-launch (GTK 3)" : "open_url and open_file: on Linux these need xdg-open (xdg-utils)"); return false; }
    const char *argv[] = { tool, arg, NULL };
    return vow_dt_run(argv, NULL, 0, NULL, 3000, true) == 0;
#endif
}
static bool vow_dt_ieq(const char *a, const char *b, size_t n) { for (size_t i = 0; i < n; i++) if (tolower((unsigned char)a[i]) != b[i]) return false; return true; }
static bool vow_open_url(VS_u8 url, VOW_LOCP) {
    (void)vf_; (void)vl_;
    char *u = vow_dt_cstr(url); if (!u) return false;
    const char *why = NULL;
    size_t n = (size_t)url.len;
    bool web = (n > 7 && vow_dt_ieq(u, "http://", 7)) || (n > 8 && vow_dt_ieq(u, "https://", 8)), mail = n > 7 && vow_dt_ieq(u, "mailto:", 7);
    if (!web && !mail) why = "open_url: only http, https and mailto links open";
    for (size_t i = 0; !why && i < n; i++) if ((unsigned char)u[i] <= 0x20 || u[i] == 0x7f) why = "open_url: a link has no spaces or control characters (encode them as %20 and so on)";
    if (!why && n > 8192) why = "open_url: the link is over 8192 bytes";
    if (!why && mail) for (size_t i = 0; i + 6 <= n; i++) if (vow_dt_ieq(u + i, "attach", 6)) why = "open_url: a mailto link may not attach files";
    bool ok = false;
    if (why) { fprintf(stderr, "%s\n", why); vow_dt_audit("open_url", u, "refused"); }
    else if (vow_dt_allow("open_url", u)) {
#ifdef VOW_IOS
        ok = vow_dt_done("open_url", u, vow_app_open_url(u));
#else
        ok = vow_dt_done("open_url", u, vow_dt_launch("url", u));
#endif
    }
    free(u);
    return ok;
}
/* would opening this run it? programs, scripts and installers never open through open_file */
static bool vow_dt_is_program(const char *path) {
    static const char *const ext[] = { ".app", ".command", ".tool", ".terminal", ".sh", ".bash", ".zsh", ".csh", ".fish", ".pkg", ".mpkg",
        ".desktop", ".appimage", ".run", ".jar", ".py", ".pyw", ".pl", ".rb", ".php", ".scpt", ".applescript", ".workflow", ".action",
        ".exe", ".bat", ".cmd", ".com", ".ps1", ".psm1", ".vbs", ".vbe", ".js", ".jse", ".wsf", ".wsh", ".msi", ".msp", ".lnk",
        ".scr", ".hta", ".cpl", ".reg", ".url", ".inf", ".appref-ms", ".application", ".gadget", ".msc", ".pif", ".webloc",
        ".inetloc", ".fileloc", ".deb", ".rpm", ".apk", ".ipa", NULL };
    size_t n = strlen(path);
    while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) n--;
    for (int i = 0; ext[i]; i++) { size_t k = strlen(ext[i]); if (n > k && vow_dt_ieq(path + n - k, ext[i], k)) return true; }
#ifndef _WIN32
    struct stat st;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 0111)) return true;
#endif
    return false;
}
static bool vow_open_file(VS_u8 path, VOW_LOCP) {
    (void)vf_; (void)vl_;
    char *p = vow_dt_cstr(path); if (!p) return false;
    char full[PATH_MAX];
    const char *why = NULL;
    if (path.len == 0 || vow_dt_has_nul(path) || !realpath(p, full)) why = "open_file: there is no such file or folder";
    else if (vow_dt_is_program(full)) why = "open_file: that is a program or script; open_file opens documents and folders (open_app opens apps)";
#ifdef VOW_IOS
    else why = "open_file: an iPhone app cannot hand its files to other apps";
#endif
    bool ok = false;
    if (why) { fprintf(stderr, "%s\n", why); vow_dt_audit("open_file", p, "refused"); }
    else if (vow_dt_allow("open_file", full)) {
#ifdef _WIN32
        for (char *q = full; *q; q++) if (*q == '/') *q = '\\';
#endif
        ok = vow_dt_done("open_file", full, vow_dt_launch("file", full));
    }
    free(p);
    return ok;
}
#ifdef _WIN32
/* an app by name, from the registry's App Paths (where installers record them), never the working folder */
static bool vow_dt_app_path(const char *name, char *out, DWORD cap) {
    char key[300];
    const char *dot = strrchr(name, '.');
    snprintf(key, sizeof key, "Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\%s%s", name, dot && vow_dt_ieq(dot, ".exe", 4) ? "" : ".exe");
    HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    for (int i = 0; i < 2; i++) {
        DWORD n = cap;
        if (RegGetValueA(roots[i], key, NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, out, &n) == ERROR_SUCCESS) return true;
    }
    char sys[MAX_PATH]; UINT k = GetSystemDirectoryA(sys, sizeof sys);          /* notepad, calc and the like */
    if (k && k < sizeof sys) {
        snprintf(out, cap, "%s\\%s%s", sys, name, dot && vow_dt_ieq(dot, ".exe", 4) ? "" : ".exe");
        if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return true;
    }
    return false;
}
#endif
static bool vow_open_app(VS_u8 name, VOW_LOCP) {
    (void)vf_; (void)vl_;
    char *a = vow_dt_cstr(name); if (!a) return false;
    const char *why = NULL;
    if (name.len < 1 || name.len > 100 || a[0] == '-' || a[0] == '.') why = "open_app: the app is a plain name like \"Calculator\" or \"firefox\"";
    for (int64_t i = 0; !why && i < name.len; i++) {
        unsigned char c = (unsigned char)a[i];
        if (!(isalnum(c) || c == ' ' || c == '.' || c == '-' || c == '_')) why = "open_app: the app is a plain name (letters, digits, spaces, . - _), never a path";
    }
#ifdef VOW_IOS
    if (!why) why = "open_app: an iPhone app cannot start other apps; open_url opens their links";
#endif
    bool ok = false;
    if (why) { fprintf(stderr, "%s\n", why); vow_dt_audit("open_app", a, "refused"); }
    else if (vow_dt_allow("open_app", a)) {
#ifdef _WIN32
        char exe[MAX_PATH];
        ok = vow_dt_done("open_app", a, vow_dt_app_path(a, exe, sizeof exe) && vow_dt_launch("app", exe));
#else
        ok = vow_dt_done("open_app", a, vow_dt_launch("app", a));
#endif
    }
    free(a);
    return ok;
}

/* ---------- the event queue ---------- */
#define VOW_TIMERS 64
static struct { int64_t id, every, due; } vow_tm[VOW_TIMERS];
static struct { bool on; int64_t due; uint64_t hash; size_t n; } vow_cw;
static int64_t vow_ev_now(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
#endif
}
static int64_t vow_timer_add(int64_t ms, bool again, const char *fn, VOW_LOCP) {
    char m[120];
    if (ms < (again ? 1 : 0) || ms > (again ? 86400000 : 400LL * 86400000)) {
        snprintf(m, sizeof m, "%s: the time is 1 to 86400000 ms (a day)", fn); vow_panic(m, vf_, vl_);
    }
    for (int i = 0; i < VOW_TIMERS; i++) if (!vow_tm[i].id) {
        vow_tm[i].id = vow_ev_new_id(); vow_tm[i].every = again ? ms : 0; vow_tm[i].due = vow_ev_now() + ms;
        return vow_tm[i].id;
    }
    snprintf(m, sizeof m, "%s: more than %d timers at once; stop one with timer_stop", fn, VOW_TIMERS); vow_panic(m, vf_, vl_);
    return 0;
}
static int64_t vow_timer_every(int64_t ms, VOW_LOCP) { return vow_timer_add(ms, true, "timer_every", vf_, vl_); }
static int64_t vow_timer_after(int64_t ms, VOW_LOCP) {
    if (ms < 1 || ms > 86400000) vow_panic("timer_after: the time is 1 to 86400000 ms (a day)", vf_, vl_);
    return vow_timer_add(ms, false, "timer_after", vf_, vl_);
}
/* ---------- UTC times as text, as now_utc writes them: "YYYY-MM-DD HH:MM[:SS]", or a date alone ---------- */
/* seconds since 1970 (UTC); *date_only says no time was given. false if it is not such a time */
static bool vow_utc_parse(VS_u8 t, bool *date_only, int64_t *secs) {
    char b[32]; int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0, used = 0;
    if (t.len < 10 || t.len > 19) return false;
    memcpy(b, t.ptr, (size_t)t.len); b[t.len] = 0;
    bool ok = sscanf(b, "%4d-%2d-%2d %2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &se, &used) == 6 && used == (int)t.len;
    if (!ok) { se = 0; used = 0; ok = sscanf(b, "%4d-%2d-%2d %2d:%2d%n", &y, &mo, &d, &h, &mi, &used) == 5 && used == (int)t.len; }
    *date_only = false;
    if (!ok) { h = mi = 0; used = 0; ok = sscanf(b, "%4d-%2d-%2d%n", &y, &mo, &d, &used) == 3 && used == 10 && t.len == 10; *date_only = ok; }
    if (!ok || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 59 || y < 1970 || y > 9999) return false;
    *secs = vow_days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
    return true;
}

/* timer_at("2026-12-24 09:00"): once, at that time (UTC, as now_utc writes it; seconds optional); a time
   already past fires at once. Up to 400 days ahead. */
static int64_t vow_timer_at(VS_u8 when, VOW_LOCP) {
    bool date_only; int64_t secs;
    if (!vow_utc_parse(when, &date_only, &secs) || date_only)
        vow_panic("timer_at: give the time as \"YYYY-MM-DD HH:MM\" or \"YYYY-MM-DD HH:MM:SS\", in UTC like now_utc()", vf_, vl_);
    int64_t ms = secs * 1000 - (int64_t)time(NULL) * 1000;
    if (ms > 400LL * 86400000) vow_panic("timer_at: that is more than 400 days away", vf_, vl_);
    return vow_timer_add(ms < 0 ? 0 : ms, false, "timer_at", vf_, vl_);
}
static void vow_timer_stop(int64_t id, VOW_LOCP) {
    (void)vf_; (void)vl_;
    for (int i = 0; i < VOW_TIMERS; i++) if (vow_tm[i].id == id) vow_tm[i].id = 0;
}
/* the earliest timer that is due (its id), or 0; with wait, how long until the next one instead (capped at *wait) */
static int64_t vow_timer_take(int64_t *wait) {
    int64_t now = vow_ev_now();
    int first = -1;
    for (int i = 0; i < VOW_TIMERS; i++) if (vow_tm[i].id && (first < 0 || vow_tm[i].due < vow_tm[first].due)) first = i;
    if (first < 0) return 0;
    if (wait) { int64_t ms = vow_tm[first].due - now; if (ms < *wait) *wait = ms < 0 ? 0 : ms; return 0; }
    if (vow_tm[first].due > now) return 0;
    int64_t id = vow_tm[first].id;
    if (vow_tm[first].every) { vow_tm[first].due += vow_tm[first].every; if (vow_tm[first].due <= now) vow_tm[first].due = now + vow_tm[first].every; }
    else vow_tm[first].id = 0;
    return id;
}
static uint64_t vow_cw_hash(const char *s, size_t n) { uint64_t h = 1469598103934665603ULL; for (size_t i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 1099511628211ULL; } return h; }
static void vow_clipboard_watch(VOW_LOCP) {
    (void)vf_; (void)vl_;
    if (vow_cw.on) return;
    size_t n = 0; char *s = vow_dt_clip_get(&n);
    vow_cw.on = true; vow_cw.n = n; vow_cw.hash = s ? vow_cw_hash(s, n) : 0; vow_cw.due = vow_ev_now() + 500;
    vow_dt_done("clipboard_watch", "", s != NULL);
    free(s);
}
static S_LoopEvent vow_ev(VowArena *a, VS_u8 kind, int64_t id, const char *t, size_t n, VOW_LOCP) {
    S_LoopEvent e; memset(&e, 0, sizeof e); e.kind = kind; e.id = id; e.ok = true; e.name = vow_lit("");
    e.text = vow_str_new(a, (int64_t)n, vf_, vl_);
    if (n) memcpy(e.text.ptr, t, n);
    return e;
}
#ifndef VOW_CALLS
/* page calls exist only in an app (vowc build --app), or under --mcp with fn main */
static bool vow_no_page(const char *fn, VOW_LOCP) {
    char m[160]; snprintf(m, sizeof m, "%s: only an app (vowc build --app) has a page to answer", fn); vow_panic(m, vf_, vl_); return false;
}
static bool vow_reply(int64_t id, VS_u8 text, VOW_LOCP) { (void)id; (void)text; return vow_no_page("reply", vf_, vl_); }
static bool vow_reply_error(int64_t id, VS_u8 why, VOW_LOCP) { (void)id; (void)why; return vow_no_page("reply_error", vf_, vl_); }
static bool vow_run_call(int64_t id, VOW_LOCP) { (void)id; return vow_no_page("run_call", vf_, vl_); }
static bool vow_page_send(VS_u8 text, VOW_LOCP) { (void)text; return vow_no_page("page_send", vf_, vl_); }
static bool vow_menubar_icon(VS_u8 name, VOW_LOCP) { (void)name; (void)vf_; (void)vl_; return false; }
static VS_u8 vow_page_picture(VowArena *a, int64_t width, VOW_LOCP) { (void)width; return vow_str_new(a, 0, vf_, vl_); }
#endif
static int vow_stop_due;               /* Escape was pressed and the loop has not heard yet (atomic: vow_control.h's watch sets it) */
static S_LoopEvent vow_next_event(VowArena *a, VOW_LOCP) {
#ifdef VOW_APP
    if (!vow_app_main) vow_panic("next_event: in an app, only fn main's loop takes events", vf_, vl_);
#endif
    static bool signals;
#ifdef VOW_APP
    signals = true;                        /* the window decides when the app ends */
#endif
    if (!signals) {
        signals = true;
#ifdef _WIN32
        SetConsoleCtrlHandler(vow_srv_on_ctrl, TRUE);
#else
        struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = vow_srv_on_signal; sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL); sigaction(SIGTERM, &sa, NULL);
#endif
    }
    vow_flush();
    for (;;) {
        vow_ev_looking();
        if (vow_srv_stop) return vow_ev(a, vow_lit("shutdown"), 0, "", 0, vf_, vl_);
        if (__atomic_exchange_n(&vow_stop_due, 0, __ATOMIC_SEQ_CST)) return vow_ev(a, vow_lit("stop"), 0, "", 0, vf_, vl_);
        {   int64_t sid; VS_u8 txt; int k = vow_ai_stream_ready(a, &sid, &txt, vf_, vl_);
            if (k) { S_LoopEvent e = vow_ev(a, k == 1 ? vow_lit("model") : vow_lit("model_end"), sid, "", 0, vf_, vl_); e.text = txt; return e; } }
        {   S_LoopEvent e = vow_ev(a, vow_lit(""), 0, "", 0, vf_, vl_);
            if (vow_job_take(a, &e.id, &e.kind, &e.text, &e.ok, &e.code, vf_, vl_)) return e;
#ifdef VOW_CALLS
            if (vow_app_take_call(a, &e.id, &e.name, &e.text, vf_, vl_)) { e.kind = vow_lit("call"); return e; }
#endif
#ifdef VOW_MCP_LOOP
            if (vow_mcp_ended()) {           /* a loop that goes on after "shutdown" is ended here, not left spinning */
                static bool told;
                if (told) { vow_flush(); exit(0); }
                told = true;
                return vow_ev(a, vow_lit("shutdown"), 0, "", 0, vf_, vl_);
            }
#endif
        }
        int64_t now = vow_ev_now(), wake = now + 250;
        {   int64_t id = vow_timer_take(NULL); if (id) return vow_ev(a, vow_lit("timer"), id, "", 0, vf_, vl_); }
        if (vow_cw.on && vow_cw.due <= now) {
            vow_cw.due = now + 500;
            size_t n = 0; char *s = vow_dt_clip_get(&n);
            if (s) {
                uint64_t h = vow_cw_hash(s, n);
                if (h != vow_cw.hash || n != vow_cw.n) {
                    vow_cw.hash = h; vow_cw.n = n;
                    if ((int64_t)n > VOW_CLIP_MAX) n = (size_t)VOW_CLIP_MAX;
                    S_LoopEvent e = vow_ev(a, vow_lit("clipboard"), 0, s, n, vf_, vl_);
                    free(s);
                    return e;
                }
                free(s);
            }
        }
        {   int64_t ms = 250; vow_timer_take(&ms); if (now + ms < wake) wake = now + ms; }
        if (vow_cw.on && vow_cw.due < wake) wake = vow_cw.due;
        if (vow_ai_streams_open() && now + 10 < wake) wake = now + 10;
        vow_ev_wait(wake - vow_ev_now());     /* a result or a page call ends the wait early */
    }
}
