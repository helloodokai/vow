/* vow_overlay.h - drawing on top of the screen (Overlay) and letting the person pick files (Pick).

   The overlay is a see-through, always-on-top window that every click passes through, so it can point at things but
   never take input or pose as a dialog. It runs in a second copy of this program ("--vow-overlay", started on the
   first overlay call), which reads one line per change on its stdin and ends when this program does. macOS: an
   NSWindow (vow_overlay_mac.m); Windows: a layered window; Linux: an X11 window shaped to what it draws (no
   compositor needed). Coordinates are the screen's own, as with Screen and Control.

   Pickers show the system's own open, folder and save dialogs. What the person picks is remembered, and
   Fs(read, picked) or Fs(write, picked) reaches only those paths (and what is inside a picked folder), so a program
   needs no wider file access to work on a file someone chose. Linux uses zenity or kdialog. */
#ifndef VOW_OVERLAY_H
#define VOW_OVERLAY_H
#if defined(VOW_OVERLAY) && !defined(VOW_WASM) && !defined(VOW_IOS)

#define VOW_OV_SHAPES 500
typedef struct { char kind; int x, y, w, h; char text[256]; } VowOvShape;     /* kind: 'B' box, 'T' text */

/* one change, as the overlay reads it: "B x y w h label", "T x y text" or "C" */
static int vow_ov_apply(VowOvShape *s, int n, const char *line) {
    if (line[0] == 'C') return 0;
    if (n >= VOW_OV_SHAPES) return n;
    VowOvShape *o = &s[n]; memset(o, 0, sizeof *o); int at = 0;
    if (line[0] == 'B' && sscanf(line, "B %d %d %d %d %n", &o->x, &o->y, &o->w, &o->h, &at) == 4) o->kind = 'B';
    else if (line[0] == 'T' && sscanf(line, "T %d %d %n", &o->x, &o->y, &at) == 2) o->kind = 'T';
    else return n;
    snprintf(o->text, sizeof o->text, "%s", line + at);
    size_t k = strlen(o->text); while (k && (o->text[k - 1] == '\n' || o->text[k - 1] == '\r')) o->text[--k] = 0;
    return n + 1;
}

/* =============================== the overlay's own process, per platform =============================== */
#if defined(__APPLE__)
int vow_ov_mac_child(void);
bool vow_pick_mac(int kind, const char *title, const char *name, char *out, char *why);
/* the .m file parses lines with this */
int vow_ov_mac_apply(VowOvShape *s, int n, const char *line) { return vow_ov_apply(s, n, line); }
static int vow_ov_child(void) { return vow_ov_mac_child(); }

#elif defined(_WIN32)
#define COBJMACROS
#include <shobjidl.h>
static VowOvShape vow_ov_s[VOW_OV_SHAPES];
static int vow_ov_n;
static CRITICAL_SECTION vow_ov_cs;
static HWND vow_ov_win;
static void vow_ov_w(const char *s, wchar_t *out, int n) { if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, n)) out[0] = 0; }
static LRESULT CALLBACK vow_ov_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_APP) { InvalidateRect(h, NULL, TRUE); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT all; GetClientRect(h, &all);
        HBRUSH key = CreateSolidBrush(RGB(255, 0, 255)); FillRect(dc, &all, key); DeleteObject(key);
        HPEN red = CreatePen(PS_SOLID, 3, RGB(230, 40, 40)); HBRUSH redb = CreateSolidBrush(RGB(230, 40, 40)), dark = CreateSolidBrush(RGB(30, 30, 30));
        HFONT font = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ op = SelectObject(dc, red), ob = SelectObject(dc, GetStockObject(NULL_BRUSH)), of = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
        EnterCriticalSection(&vow_ov_cs);
        for (int i = 0; i < vow_ov_n; i++) {
            VowOvShape *s = &vow_ov_s[i]; wchar_t t[256]; vow_ov_w(s->text, t, 256);
            SIZE sz = { 0, 0 }; GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
            if (s->kind == 'B') {
                Rectangle(dc, s->x, s->y, s->x + s->w, s->y + s->h);
                if (t[0]) { RECT r = { s->x - 1, s->y - sz.cy - 8, s->x + sz.cx + 11, s->y }; FillRect(dc, &r, redb); r.left += 6; r.top += 3; DrawTextW(dc, t, -1, &r, DT_NOPREFIX | DT_SINGLELINE); }
            } else {
                RECT r = { s->x, s->y, s->x + sz.cx + 16, s->y + sz.cy + 10 }; FillRect(dc, &r, dark); r.left += 8; r.top += 5; DrawTextW(dc, t, -1, &r, DT_NOPREFIX | DT_SINGLELINE);
            }
        }
        LeaveCriticalSection(&vow_ov_cs);
        SelectObject(dc, op); SelectObject(dc, ob); SelectObject(dc, of);
        DeleteObject(red); DeleteObject(redb); DeleteObject(dark); DeleteObject(font);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}
static DWORD WINAPI vow_ov_reader(LPVOID unused) {
    (void)unused; char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        EnterCriticalSection(&vow_ov_cs); vow_ov_n = vow_ov_apply(vow_ov_s, vow_ov_n, line); LeaveCriticalSection(&vow_ov_cs);
        PostMessageW(vow_ov_win, WM_APP, 0, 0);
    }
    PostMessageW(vow_ov_win, WM_CLOSE, 0, 0);                 /* the program has ended */
    return 0;
}
static int vow_ov_child(void) {
    SetProcessDPIAware();
    InitializeCriticalSection(&vow_ov_cs);
    WNDCLASSW wc; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = vow_ov_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"VowOverlay";
    RegisterClassW(&wc);
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    vow_ov_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 L"VowOverlay", L"", WS_POPUP, 0, 0, w, h, NULL, NULL, wc.hInstance, NULL);
    if (!vow_ov_win) { printf("error: could not make the overlay window\n"); fflush(stdout); return 1; }
    SetLayeredWindowAttributes(vow_ov_win, RGB(255, 0, 255), 0, LWA_COLORKEY);
    ShowWindow(vow_ov_win, SW_SHOWNOACTIVATE);
    HANDLE t = CreateThread(NULL, 0, vow_ov_reader, NULL, 0, NULL); if (t) CloseHandle(t);
    printf("ready\n"); fflush(stdout);
    MSG m; while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

#else   /* X11, loaded at run time */
#include <dlfcn.h>
#include <poll.h>
typedef unsigned long VowOvXID;
typedef struct { short x, y; unsigned short width, height; } VowOvRect;
typedef struct {
    VowOvXID background_pixmap; unsigned long background_pixel; VowOvXID border_pixmap; unsigned long border_pixel;
    int bit_gravity, win_gravity, backing_store; unsigned long backing_planes, backing_pixel; int save_under;
    long event_mask, do_not_propagate_mask; int override_redirect; VowOvXID colormap, cursor;
} VowOvAttrs;
typedef union { int type; long pad[24]; } VowOvEvent;
static int vow_ov_child(void) {
    const char *disp = getenv("DISPLAY");
    if (!disp || !*disp) {
        printf("error: %s\n", getenv("WAYLAND_DISPLAY") ? "this is a Wayland session, which lets no program draw over others; "
               "log in with an X11 session (\"GNOME on Xorg\")" : "there is no display (DISPLAY is not set)");
        fflush(stdout); return 1;
    }
    void *x = dlopen("libX11.so.6", RTLD_NOW), *xe = dlopen("libXext.so.6", RTLD_NOW);
    if (!x || !xe) { printf("error: needs libX11 and libXext (sudo apt install libxext6)\n"); fflush(stdout); return 1; }
    void *(*open)(const char *); VowOvXID (*root)(void *); int (*dw)(void *, int), (*dh)(void *, int), (*fd)(void *);
    VowOvXID (*mk)(void *, VowOvXID, int, int, unsigned, unsigned, unsigned, int, unsigned, void *, unsigned long, VowOvAttrs *);
    int (*map)(void *, VowOvXID), (*raise)(void *, VowOvXID), (*flush)(void *), (*pending)(void *), (*next)(void *, VowOvEvent *);
    int (*sel)(void *, VowOvXID, long); void *(*gc)(void *, VowOvXID, unsigned long, void *);
    int (*fg)(void *, void *, unsigned long), (*fill)(void *, VowOvXID, void *, int, int, unsigned, unsigned);
    int (*str)(void *, VowOvXID, void *, int, int, const char *, int);
    void (*shape)(void *, VowOvXID, int, int, int, VowOvRect *, int, int, int);
#define OV(f, lib, name) *(void **)&f = dlsym(lib, name)
    OV(open, x, "XOpenDisplay"); OV(root, x, "XDefaultRootWindow"); OV(dw, x, "XDisplayWidth"); OV(dh, x, "XDisplayHeight");
    OV(fd, x, "XConnectionNumber"); OV(mk, x, "XCreateWindow"); OV(map, x, "XMapRaised"); OV(raise, x, "XRaiseWindow");
    OV(flush, x, "XFlush"); OV(pending, x, "XPending"); OV(next, x, "XNextEvent"); OV(sel, x, "XSelectInput");
    OV(gc, x, "XCreateGC"); OV(fg, x, "XSetForeground"); OV(fill, x, "XFillRectangle"); OV(str, x, "XDrawString");
    OV(shape, xe, "XShapeCombineRectangles");
#undef OV
    void *d = open && shape ? open(NULL) : NULL;
    if (!d) { printf("error: could not open the display %s\n", disp); fflush(stdout); return 1; }
    int W = dw(d, 0), H = dh(d, 0);
    VowOvAttrs a; memset(&a, 0, sizeof a);
    a.override_redirect = 1; a.background_pixel = 0xE62828; a.event_mask = 1L << 15;   /* ExposureMask */
    VowOvXID win = mk(d, root(d), 0, 0, (unsigned)W, (unsigned)H, 0, 0 /* CopyFromParent */, 1 /* InputOutput */, NULL,
                      (1L << 9) | (1L << 1) | (1L << 11), &a);                            /* CWOverrideRedirect, CWBackPixel, CWEventMask */
    shape(d, win, 2 /* ShapeInput */, 0, 0, NULL, 0, 0 /* ShapeSet */, 0);         /* every click passes through */
    shape(d, win, 0 /* ShapeBounding */, 0, 0, NULL, 0, 0, 0);                     /* nothing shown yet */
    map(d, win);
    void *g = gc(d, win, 0, NULL);
    static VowOvShape s[VOW_OV_SHAPES]; int n = 0;
    printf("ready\n"); fflush(stdout); flush(d);
    char line[1024]; size_t ln = 0;
    for (;;) {
        bool dirty = false;
        while (pending(d)) { VowOvEvent e; next(d, &e); if (e.type == 12 /* Expose */) dirty = true; }
        struct pollfd p[2] = { { 0, POLLIN, 0 }, { fd(d), POLLIN, 0 } };
        int got = dirty ? 0 : poll(p, 2, 250);
        if (got < 0) continue;
        if (got == 0 && !dirty) {                               /* stay on top of windows raised since */
            if (n) { raise(d, win); flush(d); }
            continue;
        }
        if (p[0].revents & (POLLIN | POLLHUP)) {
            char c; ssize_t r = read(0, &c, 1);
            if (r <= 0) return 0;                               /* the program has ended */
            if (c != '\n' && ln < sizeof line - 1) { line[ln++] = c; continue; }
            line[ln] = 0; ln = 0;
            n = vow_ov_apply(s, n, line);
            dirty = true;
        }
        if (!dirty) continue;
        static VowOvRect r[VOW_OV_SHAPES * 5]; int k = 0;      /* the window's shape: box edges and label plates */
        for (int i = 0; i < n; i++) {
            int tw = (int)strlen(s[i].text) * 6 + 12;
            if (s[i].kind == 'B') {
                r[k++] = (VowOvRect){ (short)(s[i].x - 1), (short)(s[i].y - 1), (unsigned short)(s[i].w + 2), 3 };
                r[k++] = (VowOvRect){ (short)(s[i].x - 1), (short)(s[i].y + s[i].h - 2), (unsigned short)(s[i].w + 2), 3 };
                r[k++] = (VowOvRect){ (short)(s[i].x - 1), (short)(s[i].y - 1), 3, (unsigned short)(s[i].h + 2) };
                r[k++] = (VowOvRect){ (short)(s[i].x + s[i].w - 2), (short)(s[i].y - 1), 3, (unsigned short)(s[i].h + 2) };
                if (s[i].text[0]) r[k++] = (VowOvRect){ (short)(s[i].x - 1), (short)(s[i].y - 19), (unsigned short)tw, 18 };
            } else r[k++] = (VowOvRect){ (short)s[i].x, (short)s[i].y, (unsigned short)tw, 20 };
        }
        shape(d, win, 0, 0, 0, r, k, 0, 0);
        raise(d, win);
        for (int i = 0; i < n; i++) {                          /* red edges, white words on a red or dark plate */
            int tw = (int)strlen(s[i].text) * 6 + 12, y = s[i].kind == 'B' ? s[i].y - 19 : s[i].y, x = s[i].kind == 'B' ? s[i].x - 1 : s[i].x;
            if (s[i].kind == 'B') { fg(d, g, 0xE62828); fill(d, win, g, s[i].x - 1, s[i].y - 1, (unsigned)s[i].w + 2, (unsigned)s[i].h + 2); }
            if (s[i].kind == 'B' && !s[i].text[0]) continue;
            fg(d, g, s[i].kind == 'B' ? 0xE62828 : 0x1E1E1E); fill(d, win, g, x, y, (unsigned)tw, s[i].kind == 'B' ? 18 : 20);
            char ascii[256]; size_t m = 0;
            for (const unsigned char *c = (const unsigned char *)s[i].text; *c && m < 255; c++) if ((*c & 0xC0) != 0x80) ascii[m++] = *c < 128 ? (char)*c : '?';
            fg(d, g, 0xFFFFFF); str(d, win, g, x + 6, y + 14, ascii, (int)m);
        }
        flush(d);
    }
}
#endif

/* =============================== this program's side: start the overlay, send it changes =============================== */
#ifdef _WIN32
static HANDLE vow_ov_in, vow_ov_out;
#else
static int vow_ov_in = -1, vow_ov_out = -1;
#endif
static int vow_ov_state;                                     /* 0 not started, 1 running, -1 could not start */
static char vow_ov_why[300];
static bool vow_ov_start(void) {
    if (vow_ov_state) return vow_ov_state > 0;
    vow_ov_state = -1;
    char exe[4096];
    if (!vow_dt_self(exe)) { snprintf(vow_ov_why, sizeof vow_ov_why, "could not find this program's own file"); return false; }
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE ir, iw, or_, ow;
    if (!CreatePipe(&ir, &iw, &sa, 0) || !CreatePipe(&or_, &ow, &sa, 0)) { snprintf(vow_ov_why, sizeof vow_ov_why, "cannot make pipes"); return false; }
    SetHandleInformation(iw, HANDLE_FLAG_INHERIT, 0); SetHandleInformation(or_, HANDLE_FLAG_INHERIT, 0);
    wchar_t wexe[4096], line[4200]; MultiByteToWideChar(CP_UTF8, 0, exe, -1, wexe, 4096);
    swprintf(line, 4200, L"\"%ls\" --vow-overlay", wexe);
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); memset(&pi, 0, sizeof pi);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = ir; si.hStdOutput = ow; si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    BOOL ok = CreateProcessW(wexe, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(ir); CloseHandle(ow);
    if (!ok) { CloseHandle(iw); CloseHandle(or_); snprintf(vow_ov_why, sizeof vow_ov_why, "could not start the overlay"); return false; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    vow_ov_in = iw; vow_ov_out = or_;
    char first[300]; DWORD got = 0, k = 0;
    while (k < sizeof first - 1 && ReadFile(or_, first + k, 1, &got, NULL) && got && first[k] != '\n') k++;
    first[k] = 0;
#else
    int ip[2], op[2];
    if (pipe(ip) || pipe(op)) { snprintf(vow_ov_why, sizeof vow_ov_why, "cannot make pipes"); return false; }
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, ip[0], 0); posix_spawn_file_actions_adddup2(&fa, op[1], 1);
    posix_spawn_file_actions_addclose(&fa, ip[1]); posix_spawn_file_actions_addclose(&fa, op[0]);
    char *argv[] = { exe, (char *)"--vow-overlay", NULL };
    pid_t pid; int rc = posix_spawn(&pid, exe, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(ip[0]); close(op[1]);
    if (rc) { close(ip[1]); close(op[0]); snprintf(vow_ov_why, sizeof vow_ov_why, "could not start the overlay"); return false; }
    fcntl(ip[1], F_SETFD, FD_CLOEXEC); fcntl(op[0], F_SETFD, FD_CLOEXEC);
    signal(SIGPIPE, SIG_IGN);
    vow_ov_in = ip[1]; vow_ov_out = op[0];
    char first[300]; size_t k = 0;
    struct pollfd p = { op[0], POLLIN, 0 };
    while (k < sizeof first - 1 && poll(&p, 1, 10000) > 0 && read(op[0], first + k, 1) == 1 && first[k] != '\n') k++;
    first[k] = 0;
#endif
    if (strcmp(first, "ready") != 0) {
        snprintf(vow_ov_why, sizeof vow_ov_why, "%s", !strncmp(first, "error: ", 7) ? first + 7 : "the overlay did not start");
        return false;
    }
    vow_ov_state = 1;
    return true;
}
static bool vow_ov_send(const char *fn, const char *line, const char *detail) {
    bool ok = vow_ov_start();
    if (ok) {
        size_t n = strlen(line);
#ifdef _WIN32
        DWORD put = 0; ok = WriteFile(vow_ov_in, line, (DWORD)n, &put, NULL) && put == n;
#else
        ok = write(vow_ov_in, line, n) == (ssize_t)n;
#endif
        if (!ok) { vow_ov_state = -1; snprintf(vow_ov_why, sizeof vow_ov_why, "the overlay has closed"); }
    }
    if (!ok) { vow_flush(); fprintf(stderr, "%s: %s\n", fn, vow_ov_why); }
    vow_dt_done(fn, detail, ok);
    return ok;
}
/* text for one line: no newlines, at most 200 bytes */
static void vow_ov_flat(VS_u8 t, char *out, const char *fn, VOW_LOCP) {
    if (t.len > 200 || vow_dt_has_nul(t)) { char m[120]; snprintf(m, sizeof m, "%s: the text is at most 200 bytes", fn); vow_panic(m, vf_, vl_); }
    for (int64_t i = 0; i < t.len; i++) out[i] = (t.ptr[i] == '\n' || t.ptr[i] == '\r') ? ' ' : (char)t.ptr[i];
    out[t.len] = 0;
}
static bool vow_ov_box(int64_t x, int64_t y, int64_t w, int64_t h, VS_u8 label, VOW_LOCP) {
    if (llabs(x) > 100000 || llabs(y) > 100000 || w < 1 || h < 1 || w > 100000 || h > 100000) vow_panic("overlay_box: x and y are screen coordinates; width and height at least 1", vf_, vl_);
    char t[201], line[300], detail[300];
    vow_ov_flat(label, t, "overlay_box", vf_, vl_);
    snprintf(line, sizeof line, "B %lld %lld %lld %lld %s\n", (long long)x, (long long)y, (long long)w, (long long)h, t);
    snprintf(detail, sizeof detail, "%lld,%lld %lldx%lld %s", (long long)x, (long long)y, (long long)w, (long long)h, t);
    return vow_ov_send("overlay_box", line, detail);
}
static bool vow_ov_text(int64_t x, int64_t y, VS_u8 text, VOW_LOCP) {
    if (llabs(x) > 100000 || llabs(y) > 100000) vow_panic("overlay_text: x and y are screen coordinates", vf_, vl_);
    char t[201], line[300], detail[300];
    vow_ov_flat(text, t, "overlay_text", vf_, vl_);
    snprintf(line, sizeof line, "T %lld %lld %s\n", (long long)x, (long long)y, t);
    snprintf(detail, sizeof detail, "%lld,%lld %s", (long long)x, (long long)y, t);
    return vow_ov_send("overlay_text", line, detail);
}
static bool vow_ov_clear(VOW_LOCP) {
    (void)vf_; (void)vl_;
    if (!vow_ov_state) return true;                          /* nothing drawn yet */
    return vow_ov_send("overlay_clear", "C\n", "");
}

/* =============================== pickers =============================== */
enum { VOW_PICK_FILE, VOW_PICK_FOLDER, VOW_PICK_SAVE };
#if defined(__APPLE__)
static bool vow_pick_ui(int kind, const char *title, const char *name, char *out, char *why) { return vow_pick_mac(kind, title, name, out, why); }
#elif defined(_WIN32)
static bool vow_pick_ui(int kind, const char *title, const char *name, char *out, char *why) {
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileDialog *dlg = NULL; bool ok = false; out[0] = 0;
    HRESULT hr = kind == VOW_PICK_SAVE ? CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void **)&dlg)
                                       : CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg);
    if (SUCCEEDED(hr)) {
        wchar_t wt[256], wn[512];
        MultiByteToWideChar(CP_UTF8, 0, title, -1, wt, 256); MultiByteToWideChar(CP_UTF8, 0, name, -1, wn, 512);
        DWORD opts = 0; IFileDialog_GetOptions(dlg, &opts);
        opts |= FOS_FORCEFILESYSTEM | (kind == VOW_PICK_FOLDER ? FOS_PICKFOLDERS : 0) | (kind == VOW_PICK_SAVE ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST);
        IFileDialog_SetOptions(dlg, opts);
        if (wt[0]) IFileDialog_SetTitle(dlg, wt);
        if (kind == VOW_PICK_SAVE && wn[0]) IFileDialog_SetFileName(dlg, wn);
        hr = IFileDialog_Show(dlg, NULL);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) ok = true;
        else if (SUCCEEDED(hr)) {
            IShellItem *it = NULL; wchar_t *path = NULL;
            if (SUCCEEDED(IFileDialog_GetResult(dlg, &it)) && SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &path))) {
                ok = WideCharToMultiByte(CP_UTF8, 0, path, -1, out, 4096, NULL, NULL) > 0;
                CoTaskMemFree(path);
            }
            if (it) IShellItem_Release(it);
        }
        IFileDialog_Release(dlg);
    }
    if (!ok) snprintf(why, 300, "Windows would not show the dialog");
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}
#else
static bool vow_pick_ui(int kind, const char *title, const char *name, char *out, char *why) {
    out[0] = 0;
    char t[300], n[600];
    snprintf(t, sizeof t, "--title=%s", *title ? title : (kind == VOW_PICK_SAVE ? "Save" : "Open"));
    const char *argv[8]; int k = 0;
    if (vow_dt_have("zenity")) {
        argv[k++] = "zenity"; argv[k++] = "--file-selection"; argv[k++] = t;
        if (kind == VOW_PICK_FOLDER) argv[k++] = "--directory";
        if (kind == VOW_PICK_SAVE) { argv[k++] = "--save"; argv[k++] = "--confirm-overwrite"; if (*name) { snprintf(n, sizeof n, "--filename=%s", name); argv[k++] = n; } }
    } else if (vow_dt_have("kdialog")) {
        argv[k++] = "kdialog"; argv[k++] = kind == VOW_PICK_FOLDER ? "--getexistingdirectory" : kind == VOW_PICK_SAVE ? "--getsavefilename" : "--getopenfilename";
        argv[k++] = kind == VOW_PICK_SAVE && *name ? name : "."; argv[k++] = "--title"; argv[k++] = *title ? title : "Open";
    } else { snprintf(why, 300, "needs zenity or kdialog to show the dialog (sudo apt install zenity)"); return false; }
    argv[k] = NULL;
    VowDtBuf b = {0};
    int rc = vow_dt_run(argv, NULL, 0, &b, 86400000, false);
    if (rc == 0 && b.n) {
        size_t m = b.n; while (m && (b.p[m - 1] == '\n' || b.p[m - 1] == '\r')) m--;
        snprintf(out, 4096, "%.*s", (int)m, b.p);
    }
    free(b.p);
    if (rc < 0) { snprintf(why, 300, "the dialog did not run"); return false; }
    return true;                                              /* rc 1: cancelled */
}
#endif

static VS_u8 vow_pick(VowArena *a, int kind, const char *fn, VS_u8 title, VS_u8 name, VOW_LOCP) {
    if (title.len > 200 || vow_dt_has_nul(title) || name.len > 500 || vow_dt_has_nul(name)) {
        char m[120]; snprintf(m, sizeof m, "%s: the title is at most 200 bytes", fn); vow_panic(m, vf_, vl_);
    }
    char *t = vow_dt_cstr(title), *n = vow_dt_cstr(name), out[4096] = "", why[300] = "";
    bool ok = vow_pick_ui(kind, t, n, out, why);
    free(t); free(n);
    if (!ok) { vow_flush(); fprintf(stderr, "%s: %s\n", fn, why); out[0] = 0; }
    if (*out && vow_npicked < (int)(sizeof vow_picked / sizeof *vow_picked)) vow_picked[vow_npicked++] = strdup(out);
    vow_dt_audit(fn, out, !ok ? "failed" : *out ? "ok" : "cancelled");
    int64_t len = (int64_t)strlen(out);
    VS_u8 r = vow_str_new(a, len, vf_, vl_); memcpy(r.ptr, out, (size_t)len);
    return r;
}
static VS_u8 vow_pick_file(VowArena *a, VS_u8 title, VOW_LOCP) { VS_u8 e = { (uint8_t *)"", 0 }; return vow_pick(a, VOW_PICK_FILE, "pick_file", title, e, vf_, vl_); }
static VS_u8 vow_pick_folder(VowArena *a, VS_u8 title, VOW_LOCP) { VS_u8 e = { (uint8_t *)"", 0 }; return vow_pick(a, VOW_PICK_FOLDER, "pick_folder", title, e, vf_, vl_); }
static VS_u8 vow_pick_save(VowArena *a, VS_u8 title, VS_u8 name, VOW_LOCP) { return vow_pick(a, VOW_PICK_SAVE, "pick_save", title, name, vf_, vl_); }

#endif
#endif
