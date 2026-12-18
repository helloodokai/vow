/* vow_presence.h - is the person really there? verify_user(reason) shows the system's own check, with reason as the
   explanation, and is true only if the person passes it. Cancelling, failing, or no check being available is false,
   with why on stderr. It never stops the program, and the program never sees a fingerprint, face or password.

     macOS    LocalAuthentication (runtime/vow_presence_apple.m): Touch ID or a paired Apple Watch, and the login
              password instead if the person picks it or the Mac has no Touch ID
     iOS      the same: Face ID or Touch ID, or the passcode
     Windows  Windows Hello (UserConsentVerifier): face, fingerprint or the Hello PIN, over the window in front
     Linux    fprintd (fprintd-verify): a fingerprint the person has enrolled. There is no password fallback: polkit
              only offers admin checks, which another person's admin password could pass.

   VOW_PRESENCE=yes or no answers without asking, for tests, in debug builds only; a release build ignores it.
   Every call is logged under VOW_AUDIT (the reason as the detail). */
#ifndef VOW_PRESENCE_H
#define VOW_PRESENCE_H
#if defined(VOW_PRESENCE) && !defined(VOW_WASM)

#define VOW_PRESENCE_REASON_MAX 500

#if defined(__APPLE__)
bool vow_presence_check(const char *reason, char *why);
static bool vow_pr_check(const char *reason, char *why) { return vow_presence_check(reason, why); }

#elif defined(_WIN32)
/* WinRT from C: combase.dll is loaded when first needed, so a program that never asks links nothing new */
typedef void *VowHs;                                       /* HSTRING */
typedef struct VowPrUnk { void **vt; } VowPrUnk;           /* any COM object: a pointer to its table of methods */
typedef HRESULT (WINAPI *VowRoInit)(int);
typedef HRESULT (WINAPI *VowRoFactory)(VowHs, REFIID, void **);
typedef HRESULT (WINAPI *VowHsNew)(const wchar_t *, UINT32, VowHs *);
typedef HRESULT (WINAPI *VowHsFree)(VowHs);
static const GUID VOW_IID_ASYNCINFO = { 0x00000036, 0x0000, 0x0000, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
/* Windows.Security.Credentials.UI: IUserConsentVerifierStatics, IUserConsentVerifierInterop, and
   IAsyncOperation<UserConsentVerificationResult> (its pinterface id, worked out from the WinRT signature) */
static const GUID VOW_IID_UCV_STATICS = { 0xaf4f3f91, 0x564c, 0x4ddc, { 0xb8, 0xb5, 0x97, 0x34, 0x47, 0x62, 0x7c, 0x65 } };
static const GUID VOW_IID_UCV_INTEROP = { 0x39e050c3, 0x4e74, 0x441a, { 0x8d, 0xc0, 0xb8, 0x11, 0x04, 0xdf, 0x94, 0x9c } };
static const GUID VOW_IID_UCV_RESULT_OP = { 0x8ec7d739, 0x7f8e, 0x50b4, { 0xb5, 0x6b, 0xde, 0x96, 0xd3, 0x19, 0xb7, 0xf6 } };
#define VOW_PR_CALL(o, slot, T) ((T)((VowPrUnk *)(o))->vt[slot])
#define VOW_PR_RELEASE(o) do { if (o) VOW_PR_CALL(o, 2, ULONG (STDMETHODCALLTYPE *)(void *))(o); } while (0)

/* wait for an IAsyncOperation<enum> and read its answer; false if it failed or took longer than ms */
static bool vow_pr_await(void *op, bool pump, DWORD ms, int32_t *answer) {
    void *info = NULL;
    if (FAILED(VOW_PR_CALL(op, 0, HRESULT (STDMETHODCALLTYPE *)(void *, REFIID, void **))(op, &VOW_IID_ASYNCINFO, &info)) || !info)
        return false;
    DWORD start = GetTickCount(); int st = 0;                  /* AsyncStatus: 0 started, 1 completed, 2 canceled, 3 error */
    for (;;) {
        if (FAILED(VOW_PR_CALL(info, 7, HRESULT (STDMETHODCALLTYPE *)(void *, int *))(info, &st)) || st != 0) break;
        if (GetTickCount() - start > ms) { VOW_PR_CALL(info, 9, HRESULT (STDMETHODCALLTYPE *)(void *))(info); st = 2; break; }
        if (pump) { MSG m; while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } }
        Sleep(20);
    }
    VOW_PR_RELEASE(info);
    return st == 1 && SUCCEEDED(VOW_PR_CALL(op, 8, HRESULT (STDMETHODCALLTYPE *)(void *, int32_t *))(op, answer));
}

static bool vow_pr_check(const char *reason, char *why) {
    static HMODULE lib;
    if (!lib) lib = LoadLibraryW(L"combase.dll");
    VowRoInit ro_init = lib ? (VowRoInit)(void *)GetProcAddress(lib, "RoInitialize") : NULL;
    VowRoFactory ro_factory = lib ? (VowRoFactory)(void *)GetProcAddress(lib, "RoGetActivationFactory") : NULL;
    VowHsNew hs_new = lib ? (VowHsNew)(void *)GetProcAddress(lib, "WindowsCreateString") : NULL;
    VowHsFree hs_free = lib ? (VowHsFree)(void *)GetProcAddress(lib, "WindowsDeleteString") : NULL;
    if (!ro_init || !ro_factory || !hs_new || !hs_free) { snprintf(why, 300, "this Windows has no Windows Hello (no WinRT)"); return false; }
    /* this thread may already be single-threaded COM (an app's window thread): then keep its messages moving */
    bool pump = ro_init(1 /* RO_INIT_MULTITHREADED */) == (HRESULT)0x80010106L /* RPC_E_CHANGED_MODE */;
    static const wchar_t cls[] = L"Windows.Security.Credentials.UI.UserConsentVerifier";
    VowHs name = NULL, msg = NULL;
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reason, -1, NULL, 0);
    wchar_t *w = wn > 0 ? (wchar_t *)calloc((size_t)wn, sizeof(wchar_t)) : NULL;
    if (!w || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reason, -1, w, wn)) { free(w); snprintf(why, 300, "the reason is not UTF-8 text"); return false; }
    bool ok = false; void *statics = NULL, *interop = NULL, *op = NULL;
    if (FAILED(hs_new(cls, (UINT32)(sizeof cls / sizeof *cls - 1), &name)) || FAILED(hs_new(w, (UINT32)(wn - 1), &msg))) {
        snprintf(why, 300, "Windows Hello could not start"); goto done;
    }
    if (FAILED(ro_factory(name, &VOW_IID_UCV_STATICS, &statics)) || !statics) { snprintf(why, 300, "this Windows has no Windows Hello"); goto done; }
    /* is there a face, fingerprint or PIN check set up for this person? (UserConsentVerifierAvailability) */
    int32_t avail = -1;
    if (FAILED(VOW_PR_CALL(statics, 6, HRESULT (STDMETHODCALLTYPE *)(void *, void **))(statics, &op)) || !op || !vow_pr_await(op, pump, 30000, &avail)) {
        snprintf(why, 300, "Windows Hello did not say whether it can check"); goto done;
    }
    VOW_PR_RELEASE(op); op = NULL;
    static const char *const no[] = { "", "there is no Windows Hello device", "Windows Hello is not set up for this person (Settings > Accounts > Sign-in options)",
                                      "Windows Hello is turned off by policy", "the Windows Hello device is busy" };
    if (avail != 0) { snprintf(why, 300, "%s", avail > 0 && avail < 5 ? no[avail] : "Windows Hello is not available"); goto done; }
    /* ask over the window the person is looking at, so the prompt comes up in front of it; without one (or on a
       Windows older than 11, which lacks the interop), the plain call, which Windows places itself */
    HWND front = GetForegroundWindow();
    if (!front) front = GetConsoleWindow();
    if (front && SUCCEEDED(ro_factory(name, &VOW_IID_UCV_INTEROP, &interop)) && interop) {
        HRESULT (STDMETHODCALLTYPE *ask)(void *, HWND, VowHs, REFIID, void **) =
            VOW_PR_CALL(interop, 6, HRESULT (STDMETHODCALLTYPE *)(void *, HWND, VowHs, REFIID, void **));
        if (FAILED(ask(interop, front, msg, &VOW_IID_UCV_RESULT_OP, &op))) op = NULL;
    }
    if (!op && (FAILED(VOW_PR_CALL(statics, 7, HRESULT (STDMETHODCALLTYPE *)(void *, VowHs, void **))(statics, msg, &op)) || !op)) {
        snprintf(why, 300, "Windows Hello could not ask"); goto done;
    }
    int32_t res = -1;                                          /* UserConsentVerificationResult; 0 is Verified */
    if (!vow_pr_await(op, pump, 300000, &res)) { snprintf(why, 300, "no answer from Windows Hello within five minutes"); goto done; }
    static const char *const fail[] = { "", "there is no Windows Hello device", "Windows Hello is not set up for this person",
                                        "Windows Hello is turned off by policy", "the Windows Hello device is busy",
                                        "too many tries", "the person cancelled" };
    ok = res == 0;
    if (!ok) snprintf(why, 300, "%s", res > 0 && res < 7 ? fail[res] : "Windows Hello did not verify");
done:
    VOW_PR_RELEASE(op); VOW_PR_RELEASE(interop); VOW_PR_RELEASE(statics);
    if (msg) hs_free(msg);
    if (name) hs_free(name);
    free(w);
    return ok;
}

#else
/* Linux and other Unix: fprintd's own command-line check, which talks to the fprintd service over the system bus
   and verifies any finger the person has enrolled; the reason goes to the terminal, since fprintd shows none */
static bool vow_pr_check(const char *reason, char *why) {
    if (!vow_dt_have("fprintd-verify")) { snprintf(why, 300, "no fingerprint check here (needs fprintd: sudo apt install fprintd, then fprintd-enroll)"); return false; }
    vow_flush(); fprintf(stderr, "%s\nTouch the fingerprint reader.\n", reason); fflush(stderr);
    const char *a[] = { "fprintd-verify", NULL };
    VowDtBuf out = {0};
    int rc = vow_dt_run(a, NULL, 0, &out, 60000, false);
    vow_dt_put(&out, "", 0);
    /* passed only if it exits 0 and says so: older fprintd-verify exits 0 after a failed scan too */
    bool ok = rc == 0 && out.p && strstr(out.p, "verify-match") != NULL;
    if (!ok) {
        const char *last = "";
        for (char *l = out.p ? strtok(out.p, "\n") : NULL; l; l = strtok(NULL, "\n")) if (*l) last = l;
        if (rc < 0) snprintf(why, 300, "no fingerprint within a minute");
        else snprintf(why, 300, "the fingerprint check did not pass (fprintd: %.200s)", *last ? last : "no answer");
    }
    free(out.p);
    return ok;
}
#endif

static bool vow_verify_user(VS_u8 reason, VOW_LOCP) {
    (void)vf_; (void)vl_;
    char why[300] = "", r[VOW_PRESENCE_REASON_MAX + 1] = "";
    bool ok = false;
    if (reason.len == 0 || reason.len > VOW_PRESENCE_REASON_MAX || vow_dt_has_nul(reason))
        snprintf(why, 300, "the reason must be 1 to %d bytes of text; it is what the person reads", VOW_PRESENCE_REASON_MAX);
    else {
        memcpy(r, reason.ptr, (size_t)reason.len); r[reason.len] = 0;
        const char *stub = getenv("VOW_PRESENCE");
#ifdef VOW_DEBUG
        if (stub && *stub) {
            ok = !strcmp(stub, "yes");
            if (!ok) snprintf(why, 300, "%s", strcmp(stub, "no") ? "VOW_PRESENCE is not yes or no" : "VOW_PRESENCE=no");
        } else ok = vow_pr_check(r, why);
#else
        if (stub && *stub) { static bool told; vow_dt_hint(&told, "verify_user: VOW_PRESENCE is ignored in a release build"); }
        ok = vow_pr_check(r, why);
#endif
    }
    if (!ok) { vow_flush(); fprintf(stderr, "verify_user: %s\n", why); }
    vow_dt_done("verify_user", r, ok);
    return ok;
}

#endif
#endif
