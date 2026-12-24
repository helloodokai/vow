/* vow_app_win.c - the Windows shell for vowc build --app.
 *
 * A Win32 window around WebView2, the Edge engine built into Windows 10 and 11. It is found the way Microsoft's
 * own loader finds it (the registry, then its folder), so an app is one .exe with nothing beside it.
 *
 * The page lives at https://app.vow.localhost/, a name that never leaves the machine. Every request the page makes,
 * to any address, is answered in this process: its own files from ui/, camera frames, and 403 for anything
 * else, so nothing reaches the network; the one exception is https to the host the program names with
 * page uses Net("host"). On top of that a Content Security Policy allows only that origin and that host.
 * vow.NAME(...) in the page posts a message; it runs on the Vow thread (vow_app_common.h) and the answer comes
 * back as a message with the same id. The camera is Media Foundation, frames as BMP.
 * Compiled with the program's C by vowc, never on its own.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include "WebView2.h"
#include "vow_app_common.h"

#define ORIGIN L"https://app.vow.localhost"
static char stage[160] = "starting WebView2";      /* how far loading got, for the probe's timeout message */
#define WM_VOW_UI (WM_APP + 1)

static HWND hwnd;
static ICoreWebView2Environment *env;
static ICoreWebView2Controller *controller;
static ICoreWebView2 *webview;
static char *csp;
static wchar_t data_dir[MAX_PATH];

typedef struct { VowUiFn fn; void *arg; } VowUiJob;
static void vow_app_post_ui(VowUiFn fn, void *arg) {
    VowUiJob *j = (VowUiJob *)malloc(sizeof *j);
    if (!j) return;
    j->fn = fn; j->arg = arg;
    if (!PostMessageW(hwnd, WM_VOW_UI, 0, (LPARAM)j)) free(j);
}

static wchar_t *wide(const char *s, size_t n) {
    int w = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, NULL, 0);
    wchar_t *o = (wchar_t *)malloc(((size_t)w + 1) * sizeof(wchar_t));
    if (!o) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, (int)n, o, w);
    o[w] = 0;
    return o;
}
static char *narrow(const wchar_t *s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    char *o = (char *)malloc((size_t)n + 1);
    if (o) WideCharToMultiByte(CP_UTF8, 0, s, -1, o, n, NULL, NULL);
    return o;
}

/* ---------- camera ---------- */
static IMFSourceReader *cam_reader;
static HANDLE cam_thread;
static volatile LONG cam_stop;
static UINT32 cam_w, cam_h;
static INT32 cam_stride;

static DWORD WINAPI cam_loop(LPVOID unused) {
    (void)unused;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    while (!cam_stop) {
        DWORD stream, flags = 0;
        LONGLONG ts;
        IMFSample *s = NULL;
        if (FAILED(IMFSourceReader_ReadSample(cam_reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &ts, &s))) break;
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) { if (s) IMFSample_Release(s); break; }
        if (!s) continue;
        IMFMediaBuffer *b = NULL;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(s, &b))) {
            BYTE *p; DWORD len;
            if (SUCCEEDED(IMFMediaBuffer_Lock(b, &p, NULL, &len))) {
                size_t stride = (size_t)(cam_stride < 0 ? -cam_stride : cam_stride), n = 0;
                if (len >= stride * cam_h) {
                    unsigned char *bmp = vow_bmp((int)cam_w, (int)cam_h, p, stride, cam_stride < 0, &n);
                    if (bmp) vow_cam_publish(bmp, n, "image/bmp");
                }
                IMFMediaBuffer_Unlock(b);
            }
            IMFMediaBuffer_Release(b);
        }
        IMFSample_Release(s);
    }
    CoUninitialize();
    return 0;
}

bool vow_app_camera_start(int64_t w, int64_t h) {
    if (cam_reader) return true;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL))) return false;
    IMFAttributes *a = NULL;
    IMFActivate **devs = NULL;
    UINT32 n = 0;
    IMFMediaSource *src = NULL;
    bool ok = false;
    MFCreateAttributes(&a, 1);
    IMFAttributes_SetGUID(a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(MFEnumDeviceSources(a, &devs, &n)) && n > 0)            /* E_ACCESSDENIED when camera privacy is off */
        ok = SUCCEEDED(IMFActivate_ActivateObject(devs[0], &IID_IMFMediaSource, (void **)&src));
    for (UINT32 i = 0; i < n; i++) IMFActivate_Release(devs[i]);
    CoTaskMemFree(devs);
    IMFAttributes_Release(a);
    if (!ok) return false;
    IMFAttributes *ra = NULL;
    MFCreateAttributes(&ra, 1);
    IMFAttributes_SetUINT32(ra, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);    /* any camera format to RGB32 */
    HRESULT hr = MFCreateSourceReaderFromMediaSource(src, ra, &cam_reader);
    IMFAttributes_Release(ra);
    IMFMediaSource_Release(src);
    if (FAILED(hr)) { cam_reader = NULL; return false; }
    /* the camera's own size nearest the one asked for, then RGB32 out of it */
    IMFMediaType *best = NULL, *t = NULL;
    long long bestd = -1;
    for (DWORD i = 0; SUCCEEDED(IMFSourceReader_GetNativeMediaType(cam_reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t)); i++) {
        UINT64 sz = 0;
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &sz);
        long long dw = (long long)(sz >> 32) - w, dh = (long long)(sz & 0xffffffff) - h, d = dw * dw + dh * dh;
        if (bestd < 0 || d < bestd) { if (best) IMFMediaType_Release(best); best = t; bestd = d; }
        else IMFMediaType_Release(t);
    }
    if (best) { IMFSourceReader_SetCurrentMediaType(cam_reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, best); IMFMediaType_Release(best); }
    MFCreateMediaType(&t);
    IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    hr = IMFSourceReader_SetCurrentMediaType(cam_reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, t);
    IMFMediaType_Release(t);
    IMFMediaType *cur = NULL;
    if (FAILED(hr) || FAILED(IMFSourceReader_GetCurrentMediaType(cam_reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) {
        IMFSourceReader_Release(cam_reader); cam_reader = NULL; return false;
    }
    UINT64 sz = 0;
    UINT32 stride = 0;
    IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_SIZE, &sz);
    cam_w = (UINT32)(sz >> 32); cam_h = (UINT32)(sz & 0xffffffff);
    cam_stride = SUCCEEDED(IMFMediaType_GetUINT32(cur, &MF_MT_DEFAULT_STRIDE, &stride)) ? (INT32)stride : -(INT32)(cam_w * 4);
    IMFMediaType_Release(cur);                                                        /* RGB32 is bottom-up unless it says */
    cam_stop = 0;
    vow_cam_set_on(true);
    cam_thread = CreateThread(NULL, 0, cam_loop, NULL, 0, NULL);
    return true;
}

void vow_app_camera_stop(void) {
    if (!cam_reader) return;
    InterlockedExchange(&cam_stop, 1);
    WaitForSingleObject(cam_thread, 3000);
    CloseHandle(cam_thread);
    IMFSourceReader_Release(cam_reader);
    cam_reader = NULL;
    vow_cam_set_on(false);
}

/* ---------- COM handlers: one static object each; WebView2 holds them only while the app runs ---------- */
#define HANDLER(T, invoke_args, ...)                                                                          \
    static HRESULT STDMETHODCALLTYPE h_##T##_qi(T *This, REFIID riid, void **out) {                          \
        if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_##T)) { *out = This; return S_OK; }   \
        *out = NULL; return E_NOINTERFACE; }                                                                \
    static ULONG STDMETHODCALLTYPE h_##T##_addref(T *This) { (void)This; return 1; }                         \
    static ULONG STDMETHODCALLTYPE h_##T##_release(T *This) { (void)This; return 1; }                        \
    static HRESULT STDMETHODCALLTYPE h_##T##_invoke invoke_args __VA_ARGS__                                   \
    static T##Vtbl h_##T##_vtbl = { h_##T##_qi, h_##T##_addref, h_##T##_release, h_##T##_invoke };           \
    static T T##_obj = { &h_##T##_vtbl };

static HRESULT respond(ICoreWebView2WebResourceRequestedEventArgs *args, int status, const char *type,
                       unsigned char *body, size_t len, const char *xk, const char *xv) {
    IStream *st = len ? SHCreateMemStream(body, (UINT)len) : NULL;     /* an empty stream never finishes; none does */
    bool own = xk && !strcmp(xk, "Content-Security-Policy");           /* the sealed frame's policy, not the app's */
    char head[8192];                                   /* the CSP grows with the hosts page uses Net names */
    snprintf(head, sizeof head, "Content-Type: %s\r\nContent-Security-Policy: %s\r\nCache-Control: no-store\r\n"
             "X-Content-Type-Options: nosniff%s%s%s%s", type, own ? xv : csp, xk && !own ? "\r\n" : "", xk && !own ? xk : "", xk && !own ? ": " : "", xk && !own ? xv : "");
    wchar_t *wh = wide(head, strlen(head));
    ICoreWebView2WebResourceResponse *r = NULL;
    HRESULT hr = ICoreWebView2Environment_CreateWebResourceResponse(env, st, status,
        status == 200 ? L"OK" : status == 204 ? L"No Content" : status == 403 ? L"Forbidden" : status == 404 ? L"Not Found" : L"Error", wh, &r);
    if (SUCCEEDED(hr)) hr = ICoreWebView2WebResourceRequestedEventArgs_put_Response(args, r);
    if (r) ICoreWebView2WebResourceResponse_Release(r);
    if (FAILED(hr)) { char was[160]; memcpy(was, stage, sizeof was); snprintf(stage, sizeof stage, "%.110s, but the response failed (0x%08lx)", was, (unsigned long)hr); }
    free(wh);
    if (st) IStream_Release(st);
    free(body);
    return hr;
}

typedef struct { ICoreWebView2WebResourceRequestedEventArgs *args; ICoreWebView2Deferral *def; uint64_t after; VowFrame f; } FrameJob;
static void frame_reply(void *p) {
    FrameJob *j = (FrameJob *)p;
    if (j->f.status == 200) respond(j->args, 200, j->f.type, j->f.body, j->f.len, "X-Vow-Frame", j->f.frame);
    else respond(j->args, 204, "text/plain", NULL, 0, "X-Vow-Camera", j->f.on ? "waiting" : "off");
    ICoreWebView2Deferral_Complete(j->def);
    ICoreWebView2Deferral_Release(j->def);
    ICoreWebView2WebResourceRequestedEventArgs_Release(j->args);
    free(j);
}
static DWORD WINAPI frame_wait(LPVOID p) {
    FrameJob *j = (FrameJob *)p;
    vow_cam_wait(j->after, 2000, &j->f);
    vow_app_post_ui(frame_reply, j);
    return 0;
}

HANDLER(ICoreWebView2WebResourceRequestedEventHandler,
        (ICoreWebView2WebResourceRequestedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2WebResourceRequestedEventArgs *args), {
    (void)This; (void)sender;
    ICoreWebView2WebResourceRequest *req = NULL;
    LPWSTR wuri = NULL;
    ICoreWebView2WebResourceRequestedEventArgs_get_Request(args, &req);
    ICoreWebView2WebResourceRequest_get_Uri(req, &wuri);
    ICoreWebView2WebResourceRequest_Release(req);
    char *uri = wuri ? narrow(wuri) : NULL;
    CoTaskMemFree(wuri);
    const char *path = uri && !strncmp(uri, "https://app.vow.localhost/", 26) ? uri + 25 : NULL;
    uint64_t after;
    char rel[1024];
    snprintf(stage, sizeof stage, "answering a request for %.100s", uri ? uri : "(none)");
    if (!path && uri && vow_app_to_host(uri)) {}                                /* page uses Net's host: to the network */
    else if (!path) respond(args, 403, "text/plain", NULL, 0, NULL, NULL);     /* any other address: never */
    else if (vow_app_is_frame(path, &after)) {
        FrameJob *j = (FrameJob *)calloc(1, sizeof *j);
        if (j && SUCCEEDED(ICoreWebView2WebResourceRequestedEventArgs_GetDeferral(args, &j->def))) {
            ICoreWebView2WebResourceRequestedEventArgs_AddRef(args);
            j->args = args; j->after = after;
            HANDLE t = CreateThread(NULL, 0, frame_wait, j, 0, NULL);
            if (t) CloseHandle(t);
        } else { free(j); respond(args, 500, "text/plain", NULL, 0, NULL, NULL); }
    } else if (!strcmp(path, VOW_APP_SEALED_PATH) && vow_app_rtc)
        respond(args, 403, "text/plain", (unsigned char *)strdup(VOW_APP_SEALED_NONE), sizeof VOW_APP_SEALED_NONE - 1, NULL, NULL);
    else if (!strcmp(path, VOW_APP_SEALED_PATH))
        respond(args, 200, "text/html", (unsigned char *)strdup(vow_app_sealed_page), sizeof vow_app_sealed_page - 1, "Content-Security-Policy", VOW_APP_SEALED_CSP);
    else if (!vow_app_clean_path(path, rel, sizeof rel)) respond(args, 403, "text/plain", NULL, 0, NULL, NULL);
    else {
        size_t len = 0;
        unsigned char *d = vow_app_read(rel, &len);
        if (d) respond(args, 200, vow_app_mime(rel), d, len, NULL, NULL);
        else respond(args, 404, "text/plain", NULL, 0, NULL, NULL);
    }
    free(uri);
    return S_OK;
})

/* the answer to a page call: {"id":N,"ok":true,"text":"..."} */
static void call_done(VowCall *c) {
    size_t cap = c->outl * 6 + 64, o = 0;
    char *j = (char *)malloc(cap);
    if (j) {
        o += (size_t)snprintf(j, cap, "{\"id\":%llu,\"ok\":%s,\"text\":\"", (unsigned long long)(uintptr_t)c->ctx, c->ok ? "true" : "false");
        for (size_t i = 0; i < c->outl; i++) {
            unsigned char ch = (unsigned char)c->out[i];
            if (ch == '"' || ch == '\\') { j[o++] = '\\'; j[o++] = (char)ch; }
            else if (ch < 0x20) o += (size_t)snprintf(j + o, cap - o, "\\u%04x", ch);
            else j[o++] = (char)ch;
        }
        memcpy(j + o, "\"}", 3);
        wchar_t *w = wide(j, strlen(j));
        if (w && webview) ICoreWebView2_PostWebMessageAsJson(webview, w);
        free(w);
        free(j);
    }
    vow_app_call_free(c);
}

/* page_picture: this shell has none to give yet */
char *vow_app_picture(int w, size_t *n) { (void)w; (void)n; return NULL; }
/* page_send: {"push": text} to the page, whose vow.on handlers get the text */
static void push_ui(void *j) {
    wchar_t *w = wide((const char *)j, strlen((const char *)j));
    if (w && webview) ICoreWebView2_PostWebMessageAsJson(webview, w);
    free(w); free(j);
}
/* menubar_icon: no menu bar item on this system yet (vow-menubar makes one on macOS) */
bool vow_app_menubar_icon(const char *name) { (void)name; return false; }

void vow_app_push(const char *quoted, size_t n) {
    char *j = (char *)malloc(n + 16);
    if (!j) return;
    snprintf(j, n + 16, "{\"push\":%.*s}", (int)n, quoted);
    vow_app_post_ui(push_ui, j);
}

static void probe_print(const char *kind, const char *text) {
    if (!strcmp(kind, "probe")) printf("%s\n", text);
    else {
        printf("{\"probe_error\": \"");
        for (const char *p = text; *p; p++) if (*p != '"' && *p != '\\' && (unsigned char)*p >= 0x20) putchar(*p);
        printf("\"}\n");
    }
    fflush(stdout);
    ExitProcess(strcmp(kind, "probe") ? 1 : 0);
}

/* "id\nname\nargs" from vow.js, or "probe\n..." from VOW_APP_PROBE */
HANDLER(ICoreWebView2WebMessageReceivedEventHandler,
        (ICoreWebView2WebMessageReceivedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args), {
    (void)This; (void)sender;
    LPWSTR w = NULL;
    if (FAILED(ICoreWebView2WebMessageReceivedEventArgs_TryGetWebMessageAsString(args, &w)) || !w) return S_OK;
    char *m = narrow(w);
    CoTaskMemFree(w);
    if (!m) return S_OK;
    char *a = strchr(m, '\n'), *b = a ? strchr(a + 1, '\n') : NULL;
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (a && probe && *probe && (!strncmp(m, "probe\n", 6) || !strncmp(m, "probe_error\n", 12))) { *a = 0; probe_print(m, a + 1); }
    if (b) {
        *a = 0; *b = 0;
        unsigned long long id = strtoull(m, NULL, 10);
        char *name = strdup(a + 1), *argj = strdup(b + 1);
        if (name && argj) vow_app_call(name, strlen(name), argj, strlen(argj), (void *)(uintptr_t)id, call_done);
        else { free(name); free(argj); }
    }
    free(m);
    return S_OK;
})

/* the page stays on the app's origin; a link the person clicks opens in their browser */
static void open_outside(LPCWSTR uri) {
    if (!wcsncmp(uri, L"https://", 8) || !wcsncmp(uri, L"http://", 7) || !wcsncmp(uri, L"mailto:", 7))
        ShellExecuteW(NULL, L"open", uri, NULL, NULL, SW_SHOWNORMAL);
}
HANDLER(ICoreWebView2NavigationStartingEventHandler,
        (ICoreWebView2NavigationStartingEventHandler *This, ICoreWebView2 *sender, ICoreWebView2NavigationStartingEventArgs *args), {
    (void)This; (void)sender;
    LPWSTR uri = NULL;
    BOOL user = FALSE;
    ICoreWebView2NavigationStartingEventArgs_get_Uri(args, &uri);
    ICoreWebView2NavigationStartingEventArgs_get_IsUserInitiated(args, &user);
    snprintf(stage, sizeof stage, "a navigation started; no request reached the app");
    if (uri && wcsncmp(uri, ORIGIN L"/", wcslen(ORIGIN) + 1) && wcscmp(uri, L"about:blank")) {
        ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
        if (user) open_outside(uri);
    }
    CoTaskMemFree(uri);
    return S_OK;
})
/* the microphone and camera: each only when the page declares it, only for the app's own page; every other permission is refused */
HANDLER(ICoreWebView2PermissionRequestedEventHandler,
        (ICoreWebView2PermissionRequestedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2PermissionRequestedEventArgs *args), {
    (void)This; (void)sender;
    LPWSTR uri = NULL;
    COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
    ICoreWebView2PermissionRequestedEventArgs_get_Uri(args, &uri);
    ICoreWebView2PermissionRequestedEventArgs_get_PermissionKind(args, &kind);
    bool own = uri && !wcsncmp(uri, ORIGIN L"/", wcslen(ORIGIN) + 1);
    bool audio = kind == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE, video = kind == COREWEBVIEW2_PERMISSION_KIND_CAMERA;
    bool ok = (audio || video) && vow_app_media_ok(own, audio, video);
    if (!audio && !video) fprintf(stderr, "vow: the page asked for permission %d: refused\n", (int)kind);
    ICoreWebView2PermissionRequestedEventArgs_put_State(args, ok ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
    CoTaskMemFree(uri);
    return S_OK;
})
/* the screen: only with page uses Screen, only for the app's own page. Chromium then asks which screen or window. */
HANDLER(ICoreWebView2ScreenCaptureStartingEventHandler,
        (ICoreWebView2ScreenCaptureStartingEventHandler *This, ICoreWebView2 *sender, ICoreWebView2ScreenCaptureStartingEventArgs *args), {
    (void)This; (void)sender;
    ICoreWebView2FrameInfo *from = NULL;
    LPWSTR uri = NULL;
    if (SUCCEEDED(ICoreWebView2ScreenCaptureStartingEventArgs_get_OriginalSourceFrameInfo(args, &from)) && from) {
        ICoreWebView2FrameInfo_get_Source(from, &uri);
        ICoreWebView2FrameInfo_Release(from);
    }
    bool own = uri && !wcsncmp(uri, ORIGIN L"/", wcslen(ORIGIN) + 1);
    if (!vow_app_screen_ok(own)) ICoreWebView2ScreenCaptureStartingEventArgs_put_Cancel(args, TRUE);
    CoTaskMemFree(uri);
    return S_OK;
})
HANDLER(ICoreWebView2NewWindowRequestedEventHandler,
        (ICoreWebView2NewWindowRequestedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2NewWindowRequestedEventArgs *args), {
    (void)This; (void)sender;
    LPWSTR uri = NULL;
    BOOL user = FALSE;
    ICoreWebView2NewWindowRequestedEventArgs_get_Uri(args, &uri);
    ICoreWebView2NewWindowRequestedEventArgs_get_IsUserInitiated(args, &user);
    ICoreWebView2NewWindowRequestedEventArgs_put_Handled(args, TRUE);
    if (uri && user) open_outside(uri);
    CoTaskMemFree(uri);
    return S_OK;
})

/* VOW_APP_PROBE (debug builds only): run this JavaScript once the page loads, print the result as JSON, quit */
HANDLER(ICoreWebView2ExecuteScriptCompletedHandler, (ICoreWebView2ExecuteScriptCompletedHandler *This, HRESULT err, LPCWSTR result), {
    (void)This; (void)result;
    if (FAILED(err)) probe_print("probe_error", "the probe could not run");
    return S_OK;
})
HANDLER(ICoreWebView2NavigationCompletedEventHandler,
        (ICoreWebView2NavigationCompletedEventHandler *This, ICoreWebView2 *sender, ICoreWebView2NavigationCompletedEventArgs *args), {
    (void)This;
    BOOL ok = FALSE;
    COREWEBVIEW2_WEB_ERROR_STATUS why = 0;
    ICoreWebView2NavigationCompletedEventArgs_get_IsSuccess(args, &ok);
    ICoreWebView2NavigationCompletedEventArgs_get_WebErrorStatus(args, &why);
    snprintf(stage, sizeof stage, ok ? "the page loaded; the probe did not answer" : "the page failed to load (web error %d)", (int)why);
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (!probe || !*probe) return S_OK;
    size_t n = strlen(probe) + 512;
    char *js = (char *)malloc(n);
    if (!js) return S_OK;
    snprintf(js, n, "(async () => { %s })().then(r => chrome.webview.postMessage('probe\\n' + JSON.stringify(r)), "
             "e => chrome.webview.postMessage('probe_error\\n' + String(e && e.message || e)));", probe);
    wchar_t *w = wide(js, strlen(js));
    free(js);
    if (w) ICoreWebView2_ExecuteScript(sender, w, &ICoreWebView2ExecuteScriptCompletedHandler_obj);
    free(w);
    return S_OK;
})

static bool dark_mode(void) {
    DWORD v = 1, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n) == ERROR_SUCCESS && v == 0;
}

static void fit(void) {
    RECT r;
    GetClientRect(hwnd, &r);
    if (controller) ICoreWebView2Controller_put_Bounds(controller, r);
}

HANDLER(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
        (ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *This, HRESULT err, ICoreWebView2Controller *c), {
    (void)This;
    if (FAILED(err) || !c) { fprintf(stderr, "cannot start WebView2 (0x%08lx)\n", (unsigned long)err); PostQuitMessage(1); return S_OK; }
    controller = c;
    snprintf(stage, sizeof stage, "navigating; no navigation finished");
    ICoreWebView2Controller_AddRef(c);
    ICoreWebView2Controller_get_CoreWebView2(c, &webview);
    ICoreWebView2Controller2 *c2 = NULL;
    if (SUCCEEDED(ICoreWebView2Controller_QueryInterface(c, &IID_ICoreWebView2Controller2, (void **)&c2))) {
        bool dark = dark_mode();                                                   /* no white flash before the page paints */
        COREWEBVIEW2_COLOR bg = { 255, dark ? 30 : 245, dark ? 30 : 245, dark ? 30 : 247 };
        ICoreWebView2Controller2_put_DefaultBackgroundColor(c2, bg);
        ICoreWebView2Controller2_Release(c2);
    }
    ICoreWebView2Settings *s = NULL;
    ICoreWebView2_get_Settings(webview, &s);
    ICoreWebView2Settings_put_AreDevToolsEnabled(s, vow_app_debug);
    ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(s, vow_app_debug);
    ICoreWebView2Settings_put_IsStatusBarEnabled(s, FALSE);
    ICoreWebView2Settings_put_IsZoomControlEnabled(s, FALSE);
    ICoreWebView2Settings_put_AreHostObjectsAllowed(s, FALSE);
    ICoreWebView2Settings3 *s3 = NULL;
    if (!vow_app_debug && SUCCEEDED(ICoreWebView2Settings_QueryInterface(s, &IID_ICoreWebView2Settings3, (void **)&s3))) {
        ICoreWebView2Settings3_put_AreBrowserAcceleratorKeysEnabled(s3, FALSE);   /* no Ctrl+F, Ctrl+P, F5 in a release app */
        ICoreWebView2Settings3_Release(s3);
    }
    ICoreWebView2Settings_Release(s);
    EventRegistrationToken tok;
    ICoreWebView2_AddWebResourceRequestedFilter(webview, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    ICoreWebView2_add_WebResourceRequested(webview, &ICoreWebView2WebResourceRequestedEventHandler_obj, &tok);
    ICoreWebView2_add_WebMessageReceived(webview, &ICoreWebView2WebMessageReceivedEventHandler_obj, &tok);
    ICoreWebView2_add_NavigationStarting(webview, &ICoreWebView2NavigationStartingEventHandler_obj, &tok);
    ICoreWebView2_add_NewWindowRequested(webview, &ICoreWebView2NewWindowRequestedEventHandler_obj, &tok);
    ICoreWebView2_add_PermissionRequested(webview, &ICoreWebView2PermissionRequestedEventHandler_obj, &tok);
    ICoreWebView2_27 *w27 = NULL;                                 /* an older runtime: the page's own guard refuses */
    if (SUCCEEDED(ICoreWebView2_QueryInterface(webview, &IID_ICoreWebView2_27, (void **)&w27))) {
        ICoreWebView2_27_add_ScreenCaptureStarting(w27, &ICoreWebView2ScreenCaptureStartingEventHandler_obj, &tok);
        ICoreWebView2_27_Release(w27);
    }
    ICoreWebView2_add_NavigationCompleted(webview, &ICoreWebView2NavigationCompletedEventHandler_obj, &tok);
    wchar_t *js = wide(vow_app_js, strlen(vow_app_js));
    if (js) ICoreWebView2_AddScriptToExecuteOnDocumentCreated(webview, js, NULL);
    free(js);
    fit();
    ICoreWebView2Controller_put_IsVisible(c, TRUE);
    ICoreWebView2_Navigate(webview, ORIGIN L"/");
    return S_OK;
})

HANDLER(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        (ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *This, HRESULT err, ICoreWebView2Environment *e), {
    (void)This;
    if (FAILED(err) || !e) { fprintf(stderr, "cannot start WebView2 (0x%08lx)\n", (unsigned long)err); PostQuitMessage(1); return S_OK; }
    env = e;
    snprintf(stage, sizeof stage, "creating the web view");
    ICoreWebView2Environment_AddRef(e);
    ICoreWebView2Environment_CreateCoreWebView2Controller(e, hwnd, &ICoreWebView2CreateCoreWebView2ControllerCompletedHandler_obj);
    return S_OK;
})

/* ---------- the browser switches ----------
   The runtime is started directly, not through Microsoft's loader, so it takes browser switches only as options.
   No WebRTC for the page unless it says page uses WebRTC: a call's media goes to whatever address its offer and answer name, which no CSP covers,
   and Chromium has no switch that takes RTCPeerConnection away (an empty iframe always has a fresh one). So WebRTC
   gets no address to reach: no UDP at all, and every TCP connection through a proxy at 127.0.0.1:1, where nothing
   answers. The one host page uses Net names goes direct; <-loopback> takes away Chromium's own exception for this
   machine. The page's own files never reach the proxy: this process answers every request first.
   With page uses WebRTC a call may use UDP, straight to where it is going; the proxy still holds everything else.
   VOW_APP_FAKE_MIC (debug builds only) adds Chromium's stand-in microphone and camera, so tests reach the permission decision
   on a machine with no microphone. */
static wchar_t browser_args[600];
static void make_browser_args(void) {
    int host = (int)strcspn(vow_app_host, "/");                    /* the host alone: a proxy is chosen per host */
    if (host > 253) host = 0;                                        /* never: page uses Net checks the name */
    _snwprintf(browser_args, sizeof browser_args / sizeof browser_args[0] - 1,
               L"%ls--proxy-server=http://127.0.0.1:1 --proxy-bypass-list=<-loopback>%ls%.*hs%ls",
               vow_app_rtc ? L"" : L"--force-webrtc-ip-handling-policy=disable_non_proxied_udp ", host ? L";" : L"", host, vow_app_host, vow_app_debug && getenv("VOW_APP_FAKE_MIC") ? L" --use-fake-device-for-media-stream" : L"");
}
static HRESULT STDMETHODCALLTYPE opt_qi(ICoreWebView2EnvironmentOptions *This, REFIID riid, void **out) {
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ICoreWebView2EnvironmentOptions)) { *out = This; return S_OK; }
    *out = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE opt_ref(ICoreWebView2EnvironmentOptions *This) { (void)This; return 1; }
static HRESULT opt_str(LPCWSTR v, LPWSTR *out) {
    size_t n = (wcslen(v) + 1) * sizeof(wchar_t);
    *out = (LPWSTR)CoTaskMemAlloc(n);
    if (!*out) return E_OUTOFMEMORY;
    memcpy(*out, v, n);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE opt_args(ICoreWebView2EnvironmentOptions *This, LPWSTR *v) {
    (void)This; return opt_str(browser_args, v);
}
static HRESULT STDMETHODCALLTYPE opt_empty(ICoreWebView2EnvironmentOptions *This, LPWSTR *v) { (void)This; return opt_str(L"", v); }
static HRESULT STDMETHODCALLTYPE opt_version(ICoreWebView2EnvironmentOptions *This, LPWSTR *v) {
    (void)This; return opt_str(L"86.0.616.0", v);                 /* the oldest runtime these calls need */
}
static HRESULT STDMETHODCALLTYPE opt_put(ICoreWebView2EnvironmentOptions *This, LPCWSTR v) { (void)This; (void)v; return S_OK; }
static HRESULT STDMETHODCALLTYPE opt_sso(ICoreWebView2EnvironmentOptions *This, BOOL *v) { (void)This; *v = FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE opt_put_sso(ICoreWebView2EnvironmentOptions *This, BOOL v) { (void)This; (void)v; return S_OK; }
static ICoreWebView2EnvironmentOptionsVtbl env_options_vtbl = {
    opt_qi, opt_ref, opt_ref, opt_args, opt_put, opt_empty, opt_put, opt_version, opt_put, opt_sso, opt_put_sso };
static ICoreWebView2EnvironmentOptions env_options = { &env_options_vtbl };

/* ---------- finding WebView2: the registry first, then its usual folder ---------- */
typedef HRESULT (STDMETHODCALLTYPE *CreateEnvFn)(BOOL, int, LPCWSTR, IUnknown *, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);
#if defined(_M_ARM64) || defined(__aarch64__)
#define ARCH L"arm64"
#elif defined(_WIN64)
#define ARCH L"x64"
#else
#define ARCH L"x86"
#endif

static HMODULE load_runtime(void) {
    static const wchar_t *key = L"SOFTWARE\\Microsoft\\EdgeUpdate\\ClientState\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    HKEY roots[] = { HKEY_LOCAL_MACHINE, HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    REGSAM views[] = { KEY_WOW64_32KEY, KEY_WOW64_64KEY, 0 };
    wchar_t dir[MAX_PATH], dll[MAX_PATH];
    for (int i = 0; i < 3; i++) {
        HKEY k;
        DWORD n = sizeof dir;
        if (RegOpenKeyExW(roots[i], key, 0, KEY_READ | views[i], &k) != ERROR_SUCCESS) continue;
        LSTATUS st = RegQueryValueExW(k, L"EBWebView", NULL, NULL, (BYTE *)dir, &n);
        RegCloseKey(k);
        if (st != ERROR_SUCCESS) continue;
        _snwprintf(dll, MAX_PATH, L"%ls\\" ARCH L"\\EmbeddedBrowserWebView.dll", dir);
        HMODULE m = LoadLibraryExW(dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (m) return m;
    }
    const wchar_t *bases[] = { L"ProgramFiles(x86)", L"ProgramFiles", L"LOCALAPPDATA" };
    for (int i = 0; i < 3; i++) {                                    /* newest version folder wins */
        wchar_t base[MAX_PATH], pat[MAX_PATH], best[MAX_PATH] = L"";
        if (!GetEnvironmentVariableW(bases[i], base, MAX_PATH)) continue;
        _snwprintf(pat, MAX_PATH, L"%ls\\Microsoft\\EdgeWebView\\Application\\*", base);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] >= L'0' && fd.cFileName[0] <= L'9'
               && StrCmpLogicalW(fd.cFileName, best) > 0) wcscpy(best, fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
        if (!best[0]) continue;
        _snwprintf(dll, MAX_PATH, L"%ls\\Microsoft\\EdgeWebView\\Application\\%ls\\EBWebView\\" ARCH L"\\EmbeddedBrowserWebView.dll", base, best);
        HMODULE m = LoadLibraryExW(dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (m) return m;
    }
    return NULL;
}

/* ---------- the window ---------- */
static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_VOW_UI: { VowUiJob *j = (VowUiJob *)lp; j->fn(j->arg); free(j); return 0; }
    case WM_SIZE: fit(); return 0;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        UINT dpi = GetDpiForWindow(h);
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = MulDiv(420, (int)dpi, 96);
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = MulDiv(300, (int)dpi, 96);
        return 0;
    }
    case WM_SETTINGCHANGE: {
        BOOL dark = dark_mode();
        DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        break;
    }
    case WM_DESTROY:
        vow_app_camera_stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void remove_tree(const wchar_t *dir) {
    wchar_t from[MAX_PATH + 2] = {0};
    wcsncpy(from, dir, MAX_PATH);                                  /* double NUL ended */
    SHFILEOPSTRUCTW op = {0};
    op.wFunc = FO_DELETE; op.pFrom = from; op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}

int vow_app_run(const char *name) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return 1;
    csp = vow_app_csp("https://app.vow.localhost");
    make_browser_args();
    wchar_t *title = wide(name, strlen(name));
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = { sizeof wc };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(dark_mode() ? RGB(30, 30, 30) : RGB(245, 245, 247));
    wc.lpszClassName = L"VowApp";
    RegisterClassExW(&wc);
    UINT dpi = GetDpiForSystem();
    int w = MulDiv(1100, (int)dpi, 96), h = MulDiv(720, (int)dpi, 96);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    hwnd = CreateWindowExW(0, wc.lpszClassName, title ? title : L"App", WS_OVERLAPPEDWINDOW,
                           work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h,
                           NULL, NULL, inst, NULL);
    free(title);
    BOOL dark = dark_mode();
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    if (vow_app_icon_len) {
        HICON big = CreateIconFromResourceEx((PBYTE)vow_app_icon, (DWORD)vow_app_icon_len, TRUE, 0x00030000,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
        HICON small = CreateIconFromResourceEx((PBYTE)vow_app_icon, (DWORD)vow_app_icon_len, TRUE, 0x00030000,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
        if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
        if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
    }
    vow_app_worker_start();

    HMODULE rt = load_runtime();
    CreateEnvFn create = rt ? (CreateEnvFn)(void *)GetProcAddress(rt, "CreateWebViewEnvironmentWithOptionsInternal") : NULL;
    if (!create) {
        MessageBoxW(hwnd, L"This app needs the Microsoft Edge WebView2 Runtime, which Windows 11 includes. "
                          L"Get it from https://go.microsoft.com/fwlink/p/?LinkId=2124703", L"WebView2 is missing", MB_ICONERROR);
        return 1;
    }
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);                                    /* a data folder for this run only */
    _snwprintf(data_dir, MAX_PATH, L"%lsvow-app-%lu", tmp, (unsigned long)GetCurrentProcessId());
    HRESULT hr = create(TRUE, 0, data_dir, (IUnknown *)&env_options, &ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler_obj);
    if (FAILED(hr)) { fprintf(stderr, "cannot start WebView2 (0x%08lx)\n", (unsigned long)hr); return 1; }
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    UINT_PTR probe_timer = probe && *probe ? SetTimer(NULL, 0, 60000, NULL) : 0;
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);
    MSG m;
    int code = 0;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (probe_timer && m.message == WM_TIMER && !m.hwnd && m.wParam == probe_timer) {
            char msg[256];
            snprintf(msg, sizeof msg, "the page did not load within 60 seconds: %s", stage);
            probe_print("probe_error", msg);
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    code = (int)m.wParam;
    if (controller) { ICoreWebView2Controller_Close(controller); ICoreWebView2Controller_Release(controller); controller = NULL; }
    if (webview) { ICoreWebView2_Release(webview); webview = NULL; }
    if (env) { ICoreWebView2Environment_Release(env); env = NULL; }
    Sleep(300);                                                      /* let the browser processes let go of the folder */
    remove_tree(data_dir);
    fflush(stdout);
    return code;
}
