/* Vow standard library runtime. Included by generated code after the type
   definitions, so VS_u8 (the str type) is available. Every function takes
   ([arena,] args..., file, line). */
#ifndef VOW_STD_H
#define VOW_STD_H

#ifndef VOW_WASM
#include <errno.h>
#include <ctype.h>
#include <strings.h>
#endif
#define VOW_LOCP const char *vf_, int vl_

/* ---------- C interop ---------- */
static inline void *vow_null_ptr(VOW_LOCP) { return NULL; }
static inline bool vow_is_null(void *p, VOW_LOCP) { return p == NULL; }
static inline void *vow_cstr(VowArena *a, VS_u8 s, VOW_LOCP) {
    char *p = (char *)vow_arena_alloc(a, s.len + 1, 1, vf_, vl_);
    if (s.len) memcpy(p, s.ptr, (size_t)s.len);
    p[s.len] = 0;
    return p;
}
static inline VS_u8 vow_from_cstr(VowArena *a, void *p, VOW_LOCP) {
    if (!p) vow_panic("from_cstr: the pointer is null; check is_null(p) first", vf_, vl_);
    size_t n = strlen((const char *)p);
    uint8_t *q = (uint8_t *)vow_arena_alloc(a, (int64_t)n + 1, 1, vf_, vl_);
    memcpy(q, p, n);
    return (VS_u8){ q, (int64_t)n };
}

/* ---------- string builder (used by f-strings) ---------- */
typedef struct { uint8_t *p; int64_t len, cap; } VowSB;
static inline VowSB vow_sb_new(void) { VowSB b = { NULL, 0, 0 }; return b; }
static inline void vow_sb_add(VowSB *b, const uint8_t *s, int64_t n) {
    if (n <= 0) return;
    if (b->len + n > b->cap) {
        int64_t c = b->cap ? b->cap * 2 : 64;
        while (c < b->len + n) c *= 2;
        b->p = (uint8_t *)realloc(b->p, (size_t)c);
        if (!b->p) vow_panic("out of memory", "string builder", 0);
        b->cap = c;
    }
    memcpy(b->p + b->len, s, (size_t)n);
    b->len += n;
}
/* pad what was added since start to width: '<' left, '>' right, '^' centre, '=' after a sign (zero fill) */
static void vow_sb_pad(VowSB *b, int64_t start, int64_t width, int fill, char align) {
    int64_t n = b->len - start, extra = width - n;
    if (extra <= 0) return;
    int64_t before = align == '<' ? 0 : align == '^' ? extra / 2 : extra;
    int64_t at = start;
    if (align == '=') { if (n > 0 && (b->p[start] == '-' || b->p[start] == '+')) at++; before = extra; }
    for (int64_t i = 0; i < extra; i++) { uint8_t c = (uint8_t)fill; vow_sb_add(b, &c, 1); }
    memmove(b->p + at + before, b->p + at, (size_t)(start + n - at));
    memset(b->p + at, fill, (size_t)before);
    if (extra > before) memset(b->p + start + n + before, fill, (size_t)(extra - before));
}
/* vow.policy: run inside an operating-system sandbox made from the policy.
   macOS: tmpl is SBPL with @CWD@ for the working folder and @ARGS@ for the command-line paths.
   Linux and Windows: spec says the same thing one rule per line (policy.sandbox_spec): "r PATH" and "w PATH"
   (a folder and everything in it), "R" and "W" (anywhere), "n" network, "p" run programs, "d" the database. */
#include <limits.h>
static char vow_cwd[PATH_MAX];   /* set when a sandbox starts: inside it the working folder itself is not readable */
#if !defined(__wasm__) && (defined(__linux__) || defined(_WIN32))
#include <sys/stat.h>
/* each line of spec in turn: its kind and its path with @CWD@ filled in (@ARGS@ stays for the caller) */
static const char *vow_spec_next(const char *p, char *kind, char *path, size_t cap, const char *cwd) {
    if (!*p) return NULL;
    const char *e = strchr(p, '\n'); size_t n = e ? (size_t)(e - p) : strlen(p);
    *kind = p[0]; path[0] = 0;
    if (n > 2) {
        const char *q = p + 2; size_t k = n - 2;
        if (k >= 5 && strncmp(q, "@CWD@", 5) == 0) snprintf(path, cap, "%s%.*s", cwd, (int)(k - 5), q + 5);
        else snprintf(path, cap, "%.*s", (int)k, q);
    }
    return e ? e + 1 : p + n;
}
static bool vow_spec_has(const char *spec, char kind) {
    for (const char *p = spec; *p; ) { if (*p == kind && (p[1] == '\n' || !p[1])) return true; const char *e = strchr(p, '\n'); if (!e) break; p = e + 1; }
    return false;
}
/* make a declared write folder that does not exist yet, so the sandbox can name it */
static void vow_sb_mkdirs(const char *path) {
    char t[PATH_MAX]; snprintf(t, sizeof t, "%s", path);
    for (char *q = t + 1; *q; q++) if (*q == '/' || *q == '\\') { char c = *q; *q = 0; mkdir(t, 0777); *q = c; }
    mkdir(t, 0777);
}
/* all of them first, so a read rule for the same folder finds it */
static void vow_sb_make_write_dirs(const char *spec, const char *cwd) {
    char kind, path[PATH_MAX];
    for (const char *p = spec; (p = vow_spec_next(p, &kind, path, sizeof path, cwd)); )
        if (kind == 'w' && strcmp(path, "@ARGS@") != 0) vow_sb_mkdirs(path);
}
#endif
#if defined(__APPLE__) && !defined(__wasm__)
int sandbox_init(const char *profile, uint64_t flags, char **errorbuf);
static void vow_sb_esc(VowSB *b, const char *s) {
    for (; *s; s++) { if (*s == '"' || *s == '\\') vow_sb_add(b, (const uint8_t *)"\\", 1); vow_sb_add(b, (const uint8_t *)s, 1); }
}
static void vow_sandbox(const char *tmpl, const char *spec) {
    (void)spec;
    char *cwd = vow_cwd;
    if (!realpath(".", cwd)) { fprintf(stderr, "vow: cannot find the working folder for the sandbox\n"); exit(101); }
    VowSB b = { NULL, 0, 0 };
    for (const char *p = tmpl; *p; ) {
        if (strncmp(p, "@CWD@", 5) == 0) { vow_sb_esc(&b, cwd); p += 5; continue; }
        if (strncmp(p, "@ARGS@", 6) == 0) {
            const char *none = "(literal \"/dev/null\")"; vow_sb_add(&b, (const uint8_t *)none, (int64_t)strlen(none));
            for (int i = 1; i < vow_argc; i++) {
                char r[PATH_MAX]; const char *a = vow_argv[i];
                if (realpath(a, r)) a = r;
                else if (a[0] != '/') { snprintf(r, sizeof r, "%s/%s", cwd, a); a = r; }
                const char *sp = " (subpath \""; vow_sb_add(&b, (const uint8_t *)sp, (int64_t)strlen(sp)); vow_sb_esc(&b, a); vow_sb_add(&b, (const uint8_t *)"\")", 2);
            }
            p += 6; continue;
        }
        vow_sb_add(&b, (const uint8_t *)p, 1); p++;
    }
    vow_sb_add(&b, (const uint8_t *)"", 1);
    char *err = NULL;
    if (sandbox_init((const char *)b.p, 0, &err) != 0) { fprintf(stderr, "vow: cannot start the sandbox: %s\n", err ? err : "?"); exit(101); }
}
#elif defined(__linux__) && !defined(__wasm__)
/* Linux: Landlock (kernel 5.13 and later) limits files to the declared folders; seccomp takes away sockets
   when the policy allows no network. Both pass to every program this one runs, and neither can be undone. */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#ifndef __NR_landlock_create_ruleset
#define __NR_landlock_create_ruleset 444
#define __NR_landlock_add_rule 445
#define __NR_landlock_restrict_self 446
#endif
#ifndef O_PATH
#define O_PATH 010000000
#endif
#ifndef SECCOMP_RET_KILL_PROCESS
#define SECCOMP_RET_KILL_PROCESS SECCOMP_RET_KILL
#endif
#define VOW_LL_EXEC 1ull
#define VOW_LL_READ (4ull | 8ull)                                         /* read files, list folders */
#define VOW_LL_WRITE (2ull | 16 | 32 | 128 | 256 | 512 | 1024 | 4096 | 8192 | 16384)   /* write, remove, make, rename, truncate */
#define VOW_LL_FILE (1ull | 2 | 4 | 16384)                                 /* the rights a single file can carry */
static int vow_ll_fd = -1;
static uint64_t vow_ll_handled;
static void vow_ll_allow(const char *path, uint64_t access) {
    int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) return;                                                    /* nothing there: nothing to allow */
    struct stat st;
    if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode)) access &= VOW_LL_FILE;
    struct { uint64_t allowed; int32_t parent; } __attribute__((packed)) rule = { access & vow_ll_handled, fd };
    if (rule.allowed && syscall(__NR_landlock_add_rule, vow_ll_fd, 1, &rule, 0) != 0) {
        fprintf(stderr, "vow: cannot start the sandbox: %s: %s\n", path, strerror(errno)); exit(101);
    }
    close(fd);
}
static const char *const vow_ll_libs[] = { "/usr", "/lib", "/lib32", "/lib64", "/opt", "/nix/store", "/etc/ssl", "/etc/pki",
    "/etc/ca-certificates", "/etc/resolv.conf", "/etc/hosts", "/etc/nsswitch.conf", "/etc/gai.conf", "/etc/host.conf",
    "/etc/ld.so.cache", "/etc/services", "/etc/protocols", "/run/systemd/resolve", NULL };
static void vow_sandbox(const char *tmpl, const char *spec) {
    (void)tmpl;
    if (!realpath(".", vow_cwd)) { fprintf(stderr, "vow: cannot find the working folder for the sandbox\n"); exit(101); }
    bool net = vow_spec_has(spec, 'n'), proc = vow_spec_has(spec, 'p');
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) { fprintf(stderr, "vow: cannot start the sandbox: %s\n", strerror(errno)); exit(101); }
    long abi = syscall(__NR_landlock_create_ruleset, NULL, 0, 1);
    if (abi < 1) {
        fprintf(stderr, "vow: this Linux kernel has no Landlock (5.13 and later), so only Vow's own checks keep files to vow.policy\n");
    } else {
        vow_ll_handled = 0x1fffull | (abi >= 2 ? 8192ull : 0) | (abi >= 3 ? 16384ull : 0);
        struct { uint64_t fs, net, scoped; } attr = { vow_ll_handled, 0, 0 };
        size_t size = 8;
        if (abi >= 4 && !net) { attr.net = 3; size = 16; }                /* no TCP bind or connect */
        if (abi >= 6) { attr.scoped = net ? 2 : 3; size = 24; }           /* no signals out; no abstract sockets without Net */
        vow_ll_fd = (int)syscall(__NR_landlock_create_ruleset, &attr, size, 0);
        if (vow_ll_fd < 0) { fprintf(stderr, "vow: cannot start the sandbox: %s\n", strerror(errno)); exit(101); }
        vow_ll_allow("/dev/null", 2 | 4); vow_ll_allow("/dev/tty", 2 | 4); vow_ll_allow("/dev/urandom", 4); vow_ll_allow("/dev/random", 4);
        vow_ll_allow("/etc/localtime", 4); vow_ll_allow("/usr/share/zoneinfo", VOW_LL_READ);
        if (net || proc) for (int i = 0; vow_ll_libs[i]; i++) vow_ll_allow(vow_ll_libs[i], VOW_LL_READ);
        if (proc) {
            const char *bins[] = { "/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/opt", "/nix/store", NULL };
            for (int i = 0; bins[i]; i++) vow_ll_allow(bins[i], VOW_LL_READ | VOW_LL_EXEC);
            vow_ll_allow("/etc", VOW_LL_READ); vow_ll_allow("/proc", VOW_LL_READ); vow_ll_allow("/dev", VOW_LL_READ);
        }
        if (vow_spec_has(spec, 'd')) { vow_ll_allow(vow_cwd, VOW_LL_READ | VOW_LL_WRITE); vow_ll_allow("/var/tmp", VOW_LL_READ | VOW_LL_WRITE); }
        char kind, path[PATH_MAX];
        vow_sb_make_write_dirs(spec, vow_cwd);
        for (const char *p = spec; (p = vow_spec_next(p, &kind, path, sizeof path, vow_cwd)); ) {
            uint64_t acc = kind == 'r' || kind == 'R' ? VOW_LL_READ : kind == 'w' || kind == 'W' ? VOW_LL_WRITE : 0;
            if (!acc) continue;
            if (kind == 'R' || kind == 'W') { vow_ll_allow("/", acc); continue; }
            if (strcmp(path, "@ARGS@") == 0) {
                for (int i = 1; i < vow_argc; i++) { char r[PATH_MAX]; if (realpath(vow_argv[i], r)) vow_ll_allow(r, acc); }
                continue;
            }
            vow_ll_allow(path, acc);
        }
        if (syscall(__NR_landlock_restrict_self, vow_ll_fd, 0) != 0) { fprintf(stderr, "vow: cannot start the sandbox: %s\n", strerror(errno)); exit(101); }
        close(vow_ll_fd);
    }
    if (net) return;
#if defined(__x86_64__)
#define VOW_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define VOW_AUDIT_ARCH AUDIT_ARCH_AARCH64
#endif
#ifdef VOW_AUDIT_ARCH
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, VOW_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),                /* another CPU mode: no way round the rules */
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
#if defined(__x86_64__)
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),               /* x32 system calls */
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
#endif
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_socket, 2, 0),
#ifdef __NR_io_uring_setup
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_io_uring_setup, 1, 0),      /* io_uring can open sockets too */
#else
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0xffffffff, 1, 0),
#endif
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
    };
    struct sock_fprog prog = { (unsigned short)(sizeof f / sizeof f[0]), f };
    if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) != 0) { fprintf(stderr, "vow: cannot start the sandbox: %s\n", strerror(errno)); exit(101); }
#else
    fprintf(stderr, "vow: no network sandbox for this CPU, so only Vow's own checks keep the network to vow.policy\n");
#endif
}
#elif defined(_WIN32)
/* Windows: the program starts again inside an AppContainer, which sees only what it is given. This process
   names each declared folder in its access list for this run alone, waits, then takes the names away.
   No network capability means no network; without "p" the program cannot start other programs. */
#include <aclapi.h>
#include <sddl.h>
#define VOW_SB_MAX 64
typedef struct { PSID sid; PSID_AND_ATTRIBUTES caps; DWORD ncaps; DWORD reserved; } VowSecCaps;
static wchar_t vow_sb_granted[VOW_SB_MAX][PATH_MAX]; static int vow_sb_ngranted;
static PSID vow_sb_sid;
static void vow_sb_die(const char *what) { fprintf(stderr, "vow: cannot start the sandbox: %s (error %lu)\n", what, (unsigned long)GetLastError()); exit(101); }
static void vow_sb_acl(const wchar_t *path, DWORD access, bool grant, bool inherit) {
    PACL old = NULL, acl = NULL; PSECURITY_DESCRIPTOR sd = NULL;
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &sd) != ERROR_SUCCESS) return;
    EXPLICIT_ACCESSW ea; memset(&ea, 0, sizeof ea);
    ea.grfAccessPermissions = access; ea.grfAccessMode = grant ? GRANT_ACCESS : REVOKE_ACCESS;
    ea.grfInheritance = inherit ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID; ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP; ea.Trustee.ptstrName = (LPWSTR)vow_sb_sid;
    if (SetEntriesInAclW(1, &ea, old, &acl) == ERROR_SUCCESS) {
        if (SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL) == ERROR_SUCCESS
            && grant && vow_sb_ngranted < VOW_SB_MAX) {
            bool seen = false;
            for (int i = 0; i < vow_sb_ngranted; i++) if (wcscmp(vow_sb_granted[i], path) == 0) seen = true;
            if (!seen) wcsncpy(vow_sb_granted[vow_sb_ngranted++], path, PATH_MAX - 1);
        }
        LocalFree(acl);
    }
    LocalFree(sd);
}
static void vow_sb_grant(const char *path, DWORD access) {
    wchar_t w[PATH_MAX];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, PATH_MAX)) return;
    for (wchar_t *q = w; *q; q++) if (*q == L'/') *q = L'\\';
    DWORD at = GetFileAttributesW(w);
    if (at == INVALID_FILE_ATTRIBUTES) return;
    vow_sb_acl(w, access, true, (at & FILE_ATTRIBUTE_DIRECTORY) != 0);
}
static void vow_sandbox(const char *tmpl, const char *spec) {
    (void)tmpl;
    HANDLE tok; DWORD inside = 0, n = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        GetTokenInformation(tok, (TOKEN_INFORMATION_CLASS)29 /* TokenIsAppContainer */, &inside, sizeof inside, &n);
        CloseHandle(tok);
    }
    if (inside) return;                                                    /* this is the run inside the sandbox */
    if (vow_spec_has(spec, 'R') || vow_spec_has(spec, 'W')) {
        fprintf(stderr, "vow: Windows cannot sandbox a program that may read or write any file, so only Vow's own checks keep it to vow.policy\n");
        return;
    }
    HMODULE ue = LoadLibraryA("userenv.dll");
    typedef HRESULT (WINAPI *Create)(PCWSTR, PCWSTR, PCWSTR, PSID_AND_ATTRIBUTES, DWORD, PSID *);
    typedef HRESULT (WINAPI *Delete)(PCWSTR);
    typedef HRESULT (WINAPI *Folder)(PCWSTR, PWSTR *);
    Create create = ue ? (Create)(void *)GetProcAddress(ue, "CreateAppContainerProfile") : NULL;
    Delete del = ue ? (Delete)(void *)GetProcAddress(ue, "DeleteAppContainerProfile") : NULL;
    Folder folder = ue ? (Folder)(void *)GetProcAddress(ue, "GetAppContainerFolderPath") : NULL;
    if (!create || !del) vow_sb_die("this Windows has no AppContainers");
    bool net = vow_spec_has(spec, 'n'), proc = vow_spec_has(spec, 'p');
    SID_AND_ATTRIBUTES caps[3]; DWORD ncaps = 0;
    const wchar_t *capsids[] = { L"S-1-15-3-1", L"S-1-15-3-2", L"S-1-15-3-3" };   /* internet client, server, private network */
    for (int i = 0; net && i < 3; i++) {
        if (!ConvertStringSidToSidW(capsids[i], &caps[ncaps].Sid)) vow_sb_die("network capability");
        caps[ncaps++].Attributes = SE_GROUP_ENABLED;
    }
    wchar_t name[64]; _snwprintf(name, 64, L"vow.%lu.%lu", (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount());
    if (create(name, name, name, ncaps ? caps : NULL, ncaps, &vow_sb_sid) != S_OK) vow_sb_die("AppContainer profile");
    char cwd[PATH_MAX];
    if (!realpath(".", cwd)) vow_sb_die("working folder");
    const DWORD R = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, W = FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD | FILE_READ_ATTRIBUTES;
    wchar_t exe[PATH_MAX]; GetModuleFileNameW(NULL, exe, PATH_MAX);
    vow_sb_acl(exe, R, true, false);
    wchar_t wcwd[PATH_MAX]; GetCurrentDirectoryW(PATH_MAX, wcwd);
    vow_sb_acl(wcwd, FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, true, false);
    if (vow_spec_has(spec, 'd')) vow_sb_grant(cwd, R | W);
    char kind, path[PATH_MAX];
    vow_sb_make_write_dirs(spec, cwd);
    for (const char *p = spec; (p = vow_spec_next(p, &kind, path, sizeof path, cwd)); ) {
        DWORD acc = kind == 'r' ? R : kind == 'w' ? W : 0;
        if (!acc) continue;
        if (strcmp(path, "@ARGS@") == 0) {
            for (int i = 1; i < vow_argc; i++) { char r[PATH_MAX]; if (realpath(vow_argv[i], r)) vow_sb_grant(r, acc); }
            continue;
        }
        vow_sb_grant(path, acc);
    }
    typedef BOOL (WINAPI *Profile)(HANDLE, LPWSTR, LPDWORD);              /* starting an AppContainer needs LOCALAPPDATA */
    Profile profile = ue ? (Profile)(void *)GetProcAddress(ue, "GetUserProfileDirectoryW") : NULL;
    wchar_t home[PATH_MAX]; DWORD homelen = PATH_MAX;
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", NULL, 0) && profile && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        if (profile(tok, home, &homelen)) {
            if (!GetEnvironmentVariableW(L"USERPROFILE", NULL, 0)) SetEnvironmentVariableW(L"USERPROFILE", home);
            wcsncat(home, L"\\AppData\\Local", PATH_MAX - wcslen(home) - 1);
            SetEnvironmentVariableW(L"LOCALAPPDATA", home);
        }
        CloseHandle(tok);
    }
    if (folder) {                                                           /* scratch files go to the container's own folder */
        wchar_t *sidtext = NULL, *tmp = NULL;
        if (ConvertSidToStringSidW(vow_sb_sid, &sidtext) && folder(sidtext, &tmp) == S_OK) {
            SetEnvironmentVariableW(L"TEMP", tmp); SetEnvironmentVariableW(L"TMP", tmp);
        }
    }
    SIZE_T size = 0; InitializeProcThreadAttributeList(NULL, 2, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST al = (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0, size);
    if (!al || !InitializeProcThreadAttributeList(al, 2, 0, &size)) vow_sb_die("attributes");
    VowSecCaps sc = { vow_sb_sid, ncaps ? caps : NULL, ncaps, 0 };
    if (!UpdateProcThreadAttribute(al, 0, 0x00020009 /* SECURITY_CAPABILITIES */, &sc, sizeof sc, NULL, NULL)) vow_sb_die("AppContainer");
    DWORD nochild = 1;                                                      /* PROCESS_CREATION_CHILD_PROCESS_RESTRICTED */
    if (!proc && !UpdateProcThreadAttribute(al, 0, 0x0002000E /* CHILD_PROCESS_POLICY */, &nochild, sizeof nochild, NULL, NULL)) vow_sb_die("child process policy");
    STARTUPINFOEXW si; memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si; si.lpAttributeList = al;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    DWORD stds[3] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
    HANDLE hs[3];
    for (int i = 0; i < 3; i++) { hs[i] = GetStdHandle(stds[i]); if (hs[i] && hs[i] != INVALID_HANDLE_VALUE) SetHandleInformation(hs[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT); }
    si.StartupInfo.hStdInput = hs[0]; si.StartupInfo.hStdOutput = hs[1]; si.StartupInfo.hStdError = hs[2];
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li; memset(&li, 0, sizeof li);
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, GetCommandLineW(), NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED, NULL, NULL, &si.StartupInfo, &pi)) {
        DWORD e = GetLastError();
        for (int i = 0; i < vow_sb_ngranted; i++) vow_sb_acl(vow_sb_granted[i], 0, false, false);
        del(name); SetLastError(e); vow_sb_die("starting the program");
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    SetConsoleCtrlHandler(NULL, TRUE);                                      /* Ctrl+C is the program's to handle; this one cleans up */
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    for (int i = 0; i < vow_sb_ngranted; i++) vow_sb_acl(vow_sb_granted[i], 0, false, false);
    del(name);
    ExitProcess(code);
}
#else
static void vow_sandbox(const char *tmpl, const char *spec) { (void)tmpl; (void)spec; }
#endif
static inline void vow_sb_str(VowSB *b, VS_u8 s) { vow_sb_add(b, s.ptr, s.len); }
static inline void vow_sb_bool(VowSB *b, bool v) { vow_sb_add(b, (const uint8_t *)(v ? "true" : "false"), v ? 4 : 5); }
static inline void vow_sb_i64(VowSB *b, int64_t v) { char t[32]; int n = snprintf(t, sizeof t, "%lld", (long long)v); vow_sb_add(b, (uint8_t *)t, n); }
static inline void vow_sb_u64(VowSB *b, uint64_t v) { char t[32]; int n = snprintf(t, sizeof t, "%llu", (unsigned long long)v); vow_sb_add(b, (uint8_t *)t, n); }
/* digits < 0: shortest text that reads back as the same number, always with a '.' or exponent */
static inline int vow_fmt_f64(char *t, size_t cap, double v, int digits) {
    if (digits >= 0) return snprintf(t, cap, "%.*f", digits, v);
    int n = snprintf(t, cap, "%.15g", v);
    if (strtod(t, NULL) != v) n = snprintf(t, cap, "%.17g", v);
    if (!strpbrk(t, ".eni")) { t[n++] = '.'; t[n++] = '0'; t[n] = 0; }
    return n;
}
static inline void vow_sb_f64(VowSB *b, double v, int digits) { char t[400]; int n = vow_fmt_f64(t, sizeof t, v, digits); vow_sb_add(b, (uint8_t *)t, n); }
static inline VS_u8 vow_sb_finish(VowSB *b, VowArena *a, VOW_LOCP) {
    uint8_t *q = (uint8_t *)vow_arena_alloc(a, b->len + 1, 1, vf_, vl_);
    if (b->len) memcpy(q, b->p, (size_t)b->len);
    free(b->p);
    return (VS_u8){ q, b->len };
}

/* x followed by t[0..n]: in place when x is the text last grown and its room has space (see VowGrow), else a copy
   with room to grow, doubling, so a loop of appends costs linear time and memory */
static VS_u8 vow_str_grow(VowArena *a, VS_u8 x, const uint8_t *t, int64_t n, VOW_LOCP) {
    VowGrow *g = &vow_grow;
    if (g->a == a && x.ptr == g->p && x.len == g->len && n <= g->cap - x.len - 1) {
        if (n) memcpy(x.ptr + x.len, t, (size_t)n);
        x.len += n; g->len = x.len;
        return x;
    }
    int64_t need = x.len + n, cap = need < 48 ? 64 : (need + 1) * 2;
    uint8_t *q = (uint8_t *)vow_arena_alloc(a, cap, 1, vf_, vl_);
    if (x.len) memcpy(q, x.ptr, (size_t)x.len);
    if (n) memcpy(q + x.len, t, (size_t)n);
    g->a = a; g->p = q; g->len = need; g->cap = cap;
    return (VS_u8){ q, need };
}
static inline VS_u8 vow_str_grow_sb(VowArena *a, VS_u8 x, VowSB *b, VOW_LOCP) {
    VS_u8 r = vow_str_grow(a, x, b->p, b->len, vf_, vl_);
    free(b->p);
    return r;
}

/* ---------- text ---------- */
static inline VS_u8 vow_str_new(VowArena *a, int64_t n, VOW_LOCP) {
    return (VS_u8){ (uint8_t *)vow_arena_alloc(a, n + 1, 1, vf_, vl_), n };
}
static inline VS_u8 vow_concat(VowArena *a, VS_u8 x, VS_u8 y, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, x.len + y.len, vf_, vl_);
    if (x.len) memcpy(r.ptr, x.ptr, (size_t)x.len);
    if (y.len) memcpy(r.ptr + x.len, y.ptr, (size_t)y.len);
    return r;
}
static inline int64_t vow_find(VS_u8 s, VS_u8 sub, VOW_LOCP) {
    if (sub.len == 0) return 0;
    const uint8_t *p = s.ptr, *end = s.ptr + s.len - sub.len + 1;   /* last place a match can start, plus one */
    while (sub.len <= s.len && p < end) {
        p = (const uint8_t *)memchr(p, sub.ptr[0], (size_t)(end - p));
        if (!p) return -1;
        if (memcmp(p, sub.ptr, (size_t)sub.len) == 0) return p - s.ptr;
        p++;
    }
    return -1;
}
static inline bool vow_contains(VS_u8 s, VS_u8 sub, VOW_LOCP) { return vow_find(s, sub, vf_, vl_) >= 0; }
static inline bool vow_starts_with(VS_u8 s, VS_u8 p, VOW_LOCP) { return p.len <= s.len && (p.len == 0 || memcmp(s.ptr, p.ptr, (size_t)p.len) == 0); }
static inline bool vow_ends_with(VS_u8 s, VS_u8 p, VOW_LOCP) { return p.len <= s.len && (p.len == 0 || memcmp(s.ptr + s.len - p.len, p.ptr, (size_t)p.len) == 0); }
static inline bool vow_is_space(uint8_t c, VOW_LOCP) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
static inline bool vow_is_digit(uint8_t c, VOW_LOCP) { return c >= '0' && c <= '9'; }
static inline bool vow_is_alpha(uint8_t c, VOW_LOCP) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline VS_u8 vow_trim(VS_u8 s, VOW_LOCP) {
    int64_t i = 0, j = s.len;
    while (i < j && vow_is_space(s.ptr[i], vf_, vl_)) i++;
    while (j > i && vow_is_space(s.ptr[j - 1], vf_, vl_)) j--;
    return (VS_u8){ s.ptr + i, j - i };
}
static inline VS_u8 vow_to_upper(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, s.len, vf_, vl_);
    for (int64_t i = 0; i < s.len; i++) { uint8_t c = s.ptr[i]; r.ptr[i] = (c >= 'a' && c <= 'z') ? c - 32 : c; }
    return r;
}
static inline VS_u8 vow_to_lower(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, s.len, vf_, vl_);
    for (int64_t i = 0; i < s.len; i++) { uint8_t c = s.ptr[i]; r.ptr[i] = (c >= 'A' && c <= 'Z') ? c + 32 : c; }
    return r;
}
static inline VS_u8 vow_replace(VowArena *a, VS_u8 s, VS_u8 old, VS_u8 nw, VOW_LOCP) {
    if (old.len == 0) return s;
    VowSB b = vow_sb_new();
    int64_t i = 0;
    while (i < s.len) {
        if (i + old.len <= s.len && memcmp(s.ptr + i, old.ptr, (size_t)old.len) == 0) { vow_sb_add(&b, nw.ptr, nw.len); i += old.len; }
        else { vow_sb_add(&b, s.ptr + i, 1); i++; }
    }
    return vow_sb_finish(&b, a, vf_, vl_);
}
static inline VS_u8 vow_repeat(VowArena *a, VS_u8 s, int64_t n, VOW_LOCP) {
    if (n < 0) vow_panic("repeat: count is negative", vf_, vl_);
    VS_u8 r = vow_str_new(a, s.len * n, vf_, vl_);
    for (int64_t i = 0; i < n; i++) if (s.len) memcpy(r.ptr + i * s.len, s.ptr, (size_t)s.len);
    return r;
}
static inline int64_t vow_compare(VS_u8 x, VS_u8 y, VOW_LOCP) {
    int64_t n = x.len < y.len ? x.len : y.len;
    int c = n ? memcmp(x.ptr, y.ptr, (size_t)n) : 0;
    if (c) return c < 0 ? -1 : 1;
    return x.len < y.len ? -1 : x.len > y.len ? 1 : 0;
}
static inline bool vow_parse_i64_ok(VS_u8 s, int64_t *out) {
    s = vow_trim(s, "", 0);
    if (s.len == 0 || s.len > 30) return false;
    char t[32]; memcpy(t, s.ptr, (size_t)s.len); t[s.len] = 0;
    char *end; errno = 0;
    long long v = strtoll(t, &end, 10);
    if (*end || errno) return false;
    *out = v; return true;
}
static inline int64_t vow_parse_i64(VS_u8 s, int64_t dflt, VOW_LOCP) { int64_t v; return vow_parse_i64_ok(s, &v) ? v : dflt; }
static inline bool vow_is_i64(VS_u8 s, VOW_LOCP) { int64_t v; return vow_parse_i64_ok(s, &v); }
static inline double vow_parse_f64(VS_u8 s, double dflt, VOW_LOCP) {
    s = vow_trim(s, "", 0);
    if (s.len == 0 || s.len > 300) return dflt;
    char t[304]; memcpy(t, s.ptr, (size_t)s.len); t[s.len] = 0;
    char *end; double v = strtod(t, &end);
    return *end ? dflt : v;
}
static inline VS_u8 vow_byte_str(VowArena *a, uint8_t c, VOW_LOCP) { VS_u8 r = vow_str_new(a, 1, vf_, vl_); r.ptr[0] = c; return r; }

/* ---------- lists: header in the arena, items in malloc'd storage freed with the region ---------- */
struct VowList { uint8_t *ptr; int64_t len, cap; };
static void vow_list_fin(void *o) { free(((VowList *)o)->ptr); }
static inline void vow_arena_fin(VowArena *a, void (*fn)(void *), void *obj, VOW_LOCP) {
    VowFin *f = (VowFin *)vow_arena_alloc(a, 1, sizeof(VowFin), vf_, vl_);
    f->fn = fn; f->obj = obj; f->next = a->fin; a->fin = f;
}
static inline VowList *vow_list_new(VowArena *a, VOW_LOCP) {
    VowList *L = (VowList *)vow_arena_alloc(a, 1, sizeof(VowList), vf_, vl_);
    vow_arena_fin(a, vow_list_fin, L, vf_, vl_);
    return L;
}
static inline void vow_list_reserve(VowList *L, int64_t n, size_t es) {
    if (VOW_LIKELY(n <= L->cap)) return;
    int64_t c = L->cap ? L->cap * 2 : 8;
    while (c < n) c *= 2;
    L->ptr = (uint8_t *)realloc(L->ptr, (size_t)c * es);
    if (!L->ptr) vow_panic("out of memory growing a list", "list", 0);
    L->cap = c;
}
static inline void vow_list_append(VowList *L, const void *p, int64_t n, size_t es) {
    if (n <= 0) return;
    vow_list_reserve(L, L->len + n, es);
    memcpy(L->ptr + (size_t)L->len * es, p, (size_t)n * es);
    L->len += n;
}
static inline VowList *vow_list_from(VowArena *a, const void *p, int64_t n, size_t es, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    vow_list_append(L, p, n, es);
    return L;
}
static inline void vow_list_nonempty(VowList *L, const char *what, VOW_LOCP) {
    if (VOW_UNLIKELY(L->len == 0)) {
        char m[96]; snprintf(m, sizeof m, "%s on an empty list; check xs.len > 0 first", what);
        vow_panic(m, vf_, vl_);
    }
}
static inline void vow_list_open(VowList *L, int64_t i, size_t es, VOW_LOCP) {
    if (i < 0 || i > L->len) vow_panic("insert position is outside 0..len", vf_, vl_);
    vow_list_reserve(L, L->len + 1, es);
    memmove(L->ptr + (size_t)(i + 1) * es, L->ptr + (size_t)i * es, (size_t)(L->len - i) * es);
    L->len++;
}
static inline void vow_list_close(VowList *L, int64_t i, size_t es) {
    memmove(L->ptr + (size_t)i * es, L->ptr + (size_t)(i + 1) * es, (size_t)(L->len - i - 1) * es);
    L->len--;
}

/* ---------- generated inputs (vowc test): small, ordinary values, the same every run ---------- */
static uint64_t vow_gen_state;
static const char *vow_gen_input;            /* what the function under test was given, shown if it fails */
static int vow_mut;                          /* vowc strength: which deliberate change is switched on (0 = none) */
static void vow_gen_report(void) { if (vow_gen_input) fprintf(stderr, "  with generated input %s\n", vow_gen_input); }
/* --strength: generated runs that already failed before any change are left out, so they catch nothing */
static bool vow_gen_skipped(int g) {
    const char *s = getenv("VOW_GEN_SKIP");
    for (int n = -1; s && *s; s++) {
        if (*s >= '0' && *s <= '9') n = (n < 0 ? 0 : n * 10) + (*s - '0');
        else { if (n == g) return true; n = -1; }
    }
    return false;
}
static void vow_gen_slow(int sig) {
    (void)sig;
    if (vow_gen_input) fprintf(stderr, "  too slow on generated input %s\n", vow_gen_input);
    _exit(vow_mut ? 128 : 3);
}
static void vow_gen_seed(uint64_t k) { vow_gen_state = 0x9E3779B97F4A7C15ull * (k + 1); }
static uint64_t vow_gen_next(void) {
    uint64_t z = (vow_gen_state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static int64_t vow_gen_i64(int64_t lo, int64_t hi) {
    static const int64_t edge[] = { 0, 1, -1, 2, -2, 10, 100 };
    int64_t v;
    switch (vow_gen_next() % 10) {
    case 0: case 1: v = edge[vow_gen_next() % 7]; break;
    case 2: case 3: case 4: v = (int64_t)(vow_gen_next() % 21) - 10; break;
    case 9: v = (int64_t)(vow_gen_next() % 2000001) - 1000000; break;
    default: v = (int64_t)(vow_gen_next() % 2001) - 1000;
    }
    if (v < lo) v = lo + (lo - v) % (hi - lo + 1);
    if (v > hi) v = hi - (v - hi) % (hi - lo + 1);
    return v;
}
static double vow_gen_f64(void) {
    static const double edge[] = { 0.0, 1.0, -1.0, 0.5, 2.5, 100.0 };
    if (vow_gen_next() % 4 == 0) return edge[vow_gen_next() % 6];
    return (double)((int64_t)(vow_gen_next() % 200001) - 100000) / 100.0;
}
static bool vow_gen_bool(void) { return vow_gen_next() & 1; }
static int64_t vow_gen_len(void) { return (int64_t)(vow_gen_next() % 7); }
static VS_u8 vow_gen_str(VowArena *a) {
    static const char cs[] = "abcxyzAZ09 ,.-_";
    int64_t n = vow_gen_len() + (vow_gen_next() % 3 == 0 ? (int64_t)(vow_gen_next() % 10) : 0);
    VS_u8 r = vow_str_new(a, n, "generated input", 0);
    for (int64_t i = 0; i < n; i++) r.ptr[i] = (uint8_t)cs[vow_gen_next() % (sizeof cs - 1)];
    return r;
}

/* typed introsort: quicksort (median of 3) + insertion sort + heapsort fallback */
#define VOW_SORT(name, T, LT) \
static void vow_isort_##name(T *a, int64_t n) { \
    for (int64_t i = 1; i < n; i++) { T v = a[i]; int64_t j = i; \
        while (j > 0 && LT(v, a[j - 1])) { a[j] = a[j - 1]; j--; } a[j] = v; } } \
static void vow_heap_##name(T *a, int64_t n) { \
    for (int64_t s = n / 2 - 1; s >= -1 + 0 && n > 1; s--) { int64_t r = s; \
        for (;;) { int64_t c = 2 * r + 1; if (c >= n) break; if (c + 1 < n && LT(a[c], a[c + 1])) c++; \
            if (!LT(a[r], a[c])) break; T t = a[r]; a[r] = a[c]; a[c] = t; r = c; } } \
    for (int64_t e = n - 1; e > 0; e--) { T t = a[0]; a[0] = a[e]; a[e] = t; int64_t r = 0; \
        for (;;) { int64_t c = 2 * r + 1; if (c >= e) break; if (c + 1 < e && LT(a[c], a[c + 1])) c++; \
            if (!LT(a[r], a[c])) break; T u = a[r]; a[r] = a[c]; a[c] = u; r = c; } } } \
static void vow_qsort_##name(T *a, int64_t n, int depth) { \
    while (n > 24) { \
        if (depth-- == 0) { vow_heap_##name(a, n); return; } \
        int64_t m = n / 2; \
        if (LT(a[m], a[0])) { T t = a[m]; a[m] = a[0]; a[0] = t; } \
        if (LT(a[n - 1], a[0])) { T t = a[n - 1]; a[n - 1] = a[0]; a[0] = t; } \
        if (LT(a[n - 1], a[m])) { T t = a[n - 1]; a[n - 1] = a[m]; a[m] = t; } \
        T p = a[m]; int64_t i = 0, j = n - 1; \
        for (;;) { while (LT(a[i], p)) i++; while (LT(p, a[j])) j--; if (i >= j) break; \
            T t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; } \
        if (j + 1 < n - j - 1) { vow_qsort_##name(a, j + 1, depth); a += j + 1; n -= j + 1; } \
        else { vow_qsort_##name(a + j + 1, n - j - 1, depth); n = j + 1; } } \
    vow_isort_##name(a, n); } \
static void vow_sort_##name(void *p, int64_t n) { \
    int d = 0; for (int64_t k = n; k > 1; k >>= 1) d += 2; vow_qsort_##name((T *)p, n, d); }
#define VOW_LT(x, y) ((x) < (y))
#define VOW_LT_STR(x, y) (vow_compare((x), (y), "", 0) < 0)
VOW_SORT(ci32, int32_t, VOW_LT) VOW_SORT(ci64, int64_t, VOW_LT) VOW_SORT(u8, uint8_t, VOW_LT)
VOW_SORT(cu32, uint32_t, VOW_LT) VOW_SORT(cu64, uint64_t, VOW_LT) VOW_SORT(f32, float, VOW_LT)
VOW_SORT(f64, double, VOW_LT) VOW_SORT(str, VS_u8, VOW_LT_STR)
/* LSD radix sort for large integer arrays: 8-bit digits, skips digits that are all equal */
#define VOW_RADIX(name, T, U, BITS, FLIP) \
static void vow_sort_##name(void *p, int64_t n) { \
    T *a = (T *)p; \
    if (n < 2048) { vow_sort_c##name(p, n); return; } \
    T *b = (T *)malloc((size_t)n * sizeof(T)); \
    if (!b) { vow_sort_c##name(p, n); return; } \
    static int64_t cnt[BITS / 8][256]; memset(cnt, 0, sizeof cnt); \
    for (int64_t i = 0; i < n; i++) { U k = (U)a[i] ^ (FLIP); \
        for (int d = 0; d < BITS / 8; d++) cnt[d][(k >> (8 * d)) & 255]++; } \
    T *src = a, *dst = b; \
    for (int d = 0; d < BITS / 8; d++) { \
        int skip = 0; for (int v = 0; v < 256; v++) if (cnt[d][v] == n) { skip = 1; break; } \
        if (skip) continue; \
        int64_t off = 0; for (int v = 0; v < 256; v++) { int64_t c = cnt[d][v]; cnt[d][v] = off; off += c; } \
        for (int64_t i = 0; i < n; i++) { U k = (U)src[i] ^ (FLIP); dst[cnt[d][(k >> (8 * d)) & 255]++] = src[i]; } \
        T *t = src; src = dst; dst = t; } \
    if (src != a) memcpy(a, src, (size_t)n * sizeof(T)); \
    free(b); }
VOW_RADIX(i64, int64_t, uint64_t, 64, (uint64_t)1 << 63)
VOW_RADIX(u64, uint64_t, uint64_t, 64, 0)
VOW_RADIX(i32, int32_t, uint32_t, 32, (uint32_t)1 << 31)
VOW_RADIX(u32, uint32_t, uint32_t, 32, 0)

/* text helpers that return lists */
static inline VowList *vow_str_split(VowArena *a, VS_u8 s, VS_u8 sep, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    if (sep.len == 0) vow_panic("split: the separator is empty", vf_, vl_);
    int64_t start = 0;
    for (int64_t i = 0; i + sep.len <= s.len; ) {
        if (memcmp(s.ptr + i, sep.ptr, (size_t)sep.len) == 0) {
            VS_u8 part = { s.ptr + start, i - start };
            vow_list_append(L, &part, 1, sizeof(VS_u8));
            i += sep.len; start = i;
        } else i++;
    }
    VS_u8 part = { s.ptr + start, s.len - start };
    vow_list_append(L, &part, 1, sizeof(VS_u8));
    return L;
}
static inline VowList *vow_lines(VowArena *a, VS_u8 s, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    int64_t start = 0;
    for (int64_t i = 0; i < s.len; i++) {
        if (s.ptr[i] == '\n') {
            int64_t end = (i > start && s.ptr[i - 1] == '\r') ? i - 1 : i;
            VS_u8 part = { s.ptr + start, end - start };
            vow_list_append(L, &part, 1, sizeof(VS_u8));
            start = i + 1;
        }
    }
    if (start < s.len) { VS_u8 part = { s.ptr + start, s.len - start }; vow_list_append(L, &part, 1, sizeof(VS_u8)); }
    return L;
}
static inline VowList *vow_words(VowArena *a, VS_u8 s, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    int64_t i = 0;
    while (i < s.len) {
        while (i < s.len && vow_is_space(s.ptr[i], vf_, vl_)) i++;
        int64_t j = i;
        while (j < s.len && !vow_is_space(s.ptr[j], vf_, vl_)) j++;
        if (j > i) { VS_u8 part = { s.ptr + i, j - i }; vow_list_append(L, &part, 1, sizeof(VS_u8)); }
        i = j;
    }
    return L;
}
static inline VS_u8 vow_join(VowArena *a, VowList *L, VS_u8 sep, VOW_LOCP) {
    VowSB b = vow_sb_new();
    VS_u8 *p = (VS_u8 *)L->ptr;
    for (int64_t i = 0; i < L->len; i++) { if (i) vow_sb_str(&b, sep); vow_sb_str(&b, p[i]); }
    return vow_sb_finish(&b, a, vf_, vl_);
}

/* ---------- maps: insertion-ordered, open addressing; keys int64 (kind 0) or str (kind 1) ----------
   entries hold key then value side by side (one cache line per hit); idx holds entry numbers */
struct VowMap {
    int kind; size_t ks, vs, es;
    int64_t len, n, cap;             /* live entries, used entry slots, entry capacity */
    uint8_t *ent, *alive;
    uint32_t *idx; int64_t icap;     /* 0 empty, VOW_MAP_DEL deleted, else entry number + 1: half the memory of 64-bit slots */
    int64_t last;                    /* entry of the last successful lookup, or -1 */
};
#define VOW_MAP_DEL 0xFFFFFFFFu
#define VOW_MAP_KEY(m, j) ((m)->ent + (size_t)(j) * (m)->es)
#define VOW_MAP_VAL(m, j) ((m)->ent + (size_t)(j) * (m)->es + (m)->ks)
static inline uint64_t vow_hash_bytes(const uint8_t *p, int64_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (int64_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h ^ (h >> 29);
}
static inline uint64_t vow_hash_int(uint64_t x) {
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; return x;
}
static inline uint64_t vow_map_hash(const VowMap *m, const void *k) {
    if (m->kind == 0) return vow_hash_int(*(const uint64_t *)k);
    const VS_u8 *s = (const VS_u8 *)k; return vow_hash_bytes(s->ptr, s->len);
}
static inline int vow_map_keq(const VowMap *m, const void *a, const void *b) {
    if (m->kind == 0) return *(const int64_t *)a == *(const int64_t *)b;
    const VS_u8 *x = (const VS_u8 *)a, *y = (const VS_u8 *)b;
    return x->len == y->len && (x->len == 0 || memcmp(x->ptr, y->ptr, (size_t)x->len) == 0);
}
static void vow_map_fin(void *o) { VowMap *m = (VowMap *)o; free(m->ent); free(m->alive); free(m->idx); }
static inline VowMap *vow_map_new(VowArena *a, int kind, size_t vs, VOW_LOCP) {
    VowMap *m = (VowMap *)vow_arena_alloc(a, 1, sizeof(VowMap), vf_, vl_);
    m->kind = kind; m->ks = kind ? sizeof(VS_u8) : sizeof(int64_t); m->vs = vs ? vs : 1;
    m->es = m->ks + ((m->vs + 7) & ~(size_t)7);
    m->last = -1;
    vow_arena_fin(a, vow_map_fin, m, vf_, vl_);
    return m;
}
static inline void vow_map_reindex(VowMap *m, int64_t icap) {
    free(m->idx);
    m->idx = (uint32_t *)calloc((size_t)icap, sizeof(uint32_t));
    if (!m->idx) vow_panic("out of memory growing a map", "map", 0);
    m->icap = icap;
    for (int64_t j = 0; j < m->n; j++) {
        if (!m->alive[j]) continue;
        uint64_t h = vow_map_hash(m, VOW_MAP_KEY(m, j)) & (uint64_t)(icap - 1);
        while (m->idx[h] != 0) h = (h + 1) & (uint64_t)(icap - 1);
        m->idx[h] = (uint32_t)(j + 1);
    }
}
static inline void vow_map_compact(VowMap *m) {
    m->last = -1;
    int64_t w = 0;
    for (int64_t j = 0; j < m->n; j++) {
        if (!m->alive[j]) continue;
        if (w != j) { memcpy(VOW_MAP_KEY(m, w), VOW_MAP_KEY(m, j), m->es); m->alive[w] = 1; }
        w++;
    }
    for (int64_t j = w; j < m->n; j++) m->alive[j] = 0;
    m->n = w;
}
static inline int64_t vow_map_find(VowMap *m, const void *k) {
    if (VOW_UNLIKELY(m->icap == 0)) return -1;
    if (m->last >= 0 && vow_map_keq(m, VOW_MAP_KEY(m, m->last), k)) return m->last;
    uint64_t mask = (uint64_t)(m->icap - 1), h = vow_map_hash(m, k) & mask;
    for (;;) {
        uint32_t v = m->idx[h];
        if (v == 0) return -1;
        if (v != VOW_MAP_DEL && vow_map_keq(m, VOW_MAP_KEY(m, v - 1), k)) { m->last = v - 1; return v - 1; }
        h = (h + 1) & mask;
    }
}
static void *vow_map_insert(VowMap *m, const void *k) {
    if (m->n == m->cap) {
        if (m->n > 16 && m->len * 2 < m->n) { vow_map_compact(m); vow_map_reindex(m, m->icap); }
        else {
            int64_t c = m->cap ? m->cap * 2 : 8;
            m->ent = (uint8_t *)realloc(m->ent, (size_t)c * m->es);
            m->alive = (uint8_t *)realloc(m->alive, (size_t)c);
            if (!m->ent || !m->alive) vow_panic("out of memory growing a map", "map", 0);
            m->cap = c;
        }
    }
    if ((m->n + 1) * 4 >= m->icap * 3) vow_map_reindex(m, m->icap ? m->icap * 2 : 16);
    if (VOW_UNLIKELY(m->n >= (int64_t)VOW_MAP_DEL - 1)) vow_panic("a map can hold at most 4 billion entries", "map", 0);
    int64_t e = m->n++;
    memcpy(VOW_MAP_KEY(m, e), k, m->ks);
    memset(VOW_MAP_VAL(m, e), 0, m->es - m->ks);
    m->alive[e] = 1;
    m->len++;
    uint64_t mask = (uint64_t)(m->icap - 1), h = vow_map_hash(m, k) & mask;
    while (m->idx[h] != 0 && m->idx[h] != VOW_MAP_DEL) h = (h + 1) & mask;
    m->idx[h] = (uint32_t)(e + 1);
    m->last = e;
    return VOW_MAP_VAL(m, e);
}
static inline void *vow_map_slot(VowMap *m, const void *k) {
    if (m->last >= 0 && vow_map_keq(m, VOW_MAP_KEY(m, m->last), k)) return VOW_MAP_VAL(m, m->last);
    /* one probe finds the key or the slot it goes in, while there is room; otherwise insert grows the map first */
    if (m->icap && m->n < m->cap && (m->n + 1) * 4 < m->icap * 3) {
        uint64_t mask = (uint64_t)(m->icap - 1), h = vow_map_hash(m, k) & mask;
        int64_t free_at = -1;
        for (;;) {
            uint32_t v = m->idx[h];
            if (v == 0) { if (free_at < 0) free_at = (int64_t)h; break; }
            if (v == VOW_MAP_DEL) { if (free_at < 0) free_at = (int64_t)h; }
            else if (vow_map_keq(m, VOW_MAP_KEY(m, v - 1), k)) { m->last = v - 1; return VOW_MAP_VAL(m, v - 1); }
            h = (h + 1) & mask;
        }
        if (VOW_UNLIKELY(m->n >= (int64_t)VOW_MAP_DEL - 1)) vow_panic("a map can hold at most 4 billion entries", "map", 0);
        int64_t e = m->n++;
        memcpy(VOW_MAP_KEY(m, e), k, m->ks);
        memset(VOW_MAP_VAL(m, e), 0, m->es - m->ks);
        m->alive[e] = 1;
        m->len++;
        m->idx[free_at] = (uint32_t)(e + 1);
        m->last = e;
        return VOW_MAP_VAL(m, e);
    }
    int64_t e = vow_map_find(m, k);
    if (VOW_LIKELY(e >= 0)) return VOW_MAP_VAL(m, e);
    return vow_map_insert(m, k);
}
static inline void *vow_map_get(VowMap *m, const void *k, VOW_LOCP) {
    int64_t e = vow_map_find(m, k);
    if (VOW_UNLIKELY(e < 0)) vow_panic("map key not found; check with has() first or use get_or()", vf_, vl_);
    return VOW_MAP_VAL(m, e);
}
static inline bool vow_map_remove(VowMap *m, const void *k) {
    if (m->icap == 0) return false;
    uint64_t mask = (uint64_t)(m->icap - 1), h = vow_map_hash(m, k) & mask;
    for (;;) {
        uint32_t v = m->idx[h];
        if (v == 0) return false;
        if (v != VOW_MAP_DEL && vow_map_keq(m, VOW_MAP_KEY(m, v - 1), k)) {
            int64_t e = v - 1;
            m->idx[h] = VOW_MAP_DEL; m->alive[e] = 0; m->len--; m->last = -1;
            return true;
        }
        h = (h + 1) & mask;
    }
}
static inline void vow_map_clear(VowMap *m) {
    m->len = m->n = 0; m->last = -1;
    if (m->idx) memset(m->idx, 0, (size_t)m->icap * sizeof(uint32_t));
}
static inline VowList *vow_map_keys(VowArena *a, VowMap *m, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    vow_list_reserve(L, m->len, m->ks);
    for (int64_t j = 0; j < m->n; j++) if (m->alive[j]) vow_list_append(L, VOW_MAP_KEY(m, j), 1, m->ks);
    return L;
}
static inline VowList *vow_map_values(VowArena *a, VowMap *m, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    vow_list_reserve(L, m->len, m->vs);
    for (int64_t j = 0; j < m->n; j++) if (m->alive[j]) vow_list_append(L, VOW_MAP_VAL(m, j), 1, m->vs);
    return L;
}


/* ---------- files, processes, environment ---------- */
#ifndef VOW_WASM
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <limits.h>
#include <signal.h>
#endif
#ifndef VOW_DEVNULL
#define VOW_DEVNULL "/dev/null"
#endif
#ifdef _WIN32
#define VOW_CLOSESOCK(fd) closesocket((SOCKET)(fd))
#else
#define VOW_CLOSESOCK(fd) close((int)(fd))
#endif
#ifdef _WIN32
/* getline, where the C library has none: one line with its newline, -1 at the end */
static ssize_t vow_getline(char **ln, size_t *cap, FILE *f) {
    size_t n = 0; int c;
    if (!*ln || *cap < 64) { *cap = 128; *ln = (char *)realloc(*ln, *cap); }
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *cap) { *cap *= 2; *ln = (char *)realloc(*ln, *cap); }
        (*ln)[n++] = (char)c;
        if (c == '\n') break;
    }
    if (n == 0 && c == EOF) return -1;
    (*ln)[n] = 0; return (ssize_t)n;
}
#else
#define vow_getline getline
#endif
/* set around calls by a function's timeout/retries; per thread, so a model stream or a parallel call keeps its own */
static _Thread_local long vow_net_timeout = 0, vow_net_retries = 0;
static int vow_last_status_v = 0;
/* set in a test scenario's process: paths must stay inside its own folder */
static bool vow_sandboxed;

static char *vow_cpath(VS_u8 s, char *buf, size_t n, VOW_LOCP) {
    if ((size_t)s.len >= n) vow_panic("path is too long", vf_, vl_);
    memcpy(buf, s.ptr, (size_t)s.len); buf[s.len] = 0;
    if (vow_sandboxed) {
        bool up = false;
        for (const char *q = buf; *q; ) {
            const char *e = strpbrk(q, "/\\"); size_t k = e ? (size_t)(e - q) : strlen(q);
            if (k == 2 && q[0] == '.' && q[1] == '.') up = true;
            q += k + (e != NULL);
        }
        if (buf[0] == '/' || buf[0] == '\\' || buf[0] == '~' || (buf[0] && buf[1] == ':') || up) {
            char m[1200]; snprintf(m, sizeof m, "scenarios may use only paths inside their own folder, not '%s'", buf);
            vow_panic(m, vf_, vl_);
        }
    }
    return buf;
}

/* ---------- test scenarios: a fresh folder per scenario, removed afterwards ---------- */
static VS_u8 vow_printed(VowArena *a, VOW_LOCP) {
    uint8_t *p = (uint8_t *)vow_arena_alloc(a, vow_cap_len ? (int64_t)vow_cap_len : 1, 1, vf_, vl_);
    if (vow_cap_len) memcpy(p, vow_cap, vow_cap_len);
    return (VS_u8){p, (int64_t)vow_cap_len};
}
#ifndef VOW_WASM   /* scenarios run under vowc test, never in a page */
/* vow_alarm(secs, fn): after secs, call fn (or stop with the code a SIGALRM gives) */
#ifdef _WIN32
static void (*vow_alarm_fn)(int);
static VOID CALLBACK vow_alarm_fire(PVOID p, BOOLEAN t) { (void)p; (void)t; if (vow_alarm_fn) vow_alarm_fn(14); _exit(128 + 14); }
static void vow_alarm(int secs, void (*fn)(int)) {
    HANDLE h; vow_alarm_fn = fn;
    CreateTimerQueueTimer(&h, NULL, vow_alarm_fire, NULL, (DWORD)secs * 1000, 0, WT_EXECUTEONLYONCE);
}
#else
static void vow_alarm(int secs, void (*fn)(int)) { signal(SIGALRM, fn ? fn : SIG_DFL); alarm((unsigned)secs); }
#endif

/* vowc test: how often each contract clause was checked, split by what ran it (0 example, 1 scenario,
   2 generated inputs). The counts live in memory shared with every child, so a child that crashes or
   stops early still counts; the parent writes them to the file VOW_COVER names. */
#ifndef _WIN32
#include <sys/mman.h>
#endif
static int64_t *vow_cover;
static int vow_cover_n, vow_cover_src;
#define vow_cover_hit(i) do { if (vow_cover) vow_cover[(i) * 3 + vow_cover_src]++; } while (0)
/* vowc test's mutation pass: which of the changed functions each test run entered (a byte per run and function,
   after the counts), so each deliberate change is tried only against the runs that reach it */
static uint8_t *vow_reach;
static int vow_reach_runs, vow_reach_fns, vow_reach_k;
#define vow_reach_hit(f) do { if (vow_reach && vow_reach_k) vow_reach[(size_t)(vow_reach_k - 1) * (size_t)vow_reach_fns + (size_t)(f)] = 1; } while (0)
/* VOW_RUNS=",3,9,": only those runs (the mutation pass); unset, every run */
static bool vow_run_on(int k) {
    static const char *runs; static int read;
    if (!read) { runs = getenv("VOW_RUNS"); read = 1; }
    if (!runs) return true;
    char b[24]; snprintf(b, sizeof b, ",%d,", k);
    return strstr(runs, b) != NULL;
}
static void vow_cover_open(int n, int runs, int fns) {
    vow_cover_n = n; vow_reach_runs = runs; vow_reach_fns = fns;
    if (!(n || (runs && fns)) || !getenv("VOW_COVER")) return;
    size_t size = (size_t)n * 3 * sizeof(int64_t) + (size_t)runs * (size_t)fns;
#ifdef _WIN32
    const char *have = getenv("VOW_COVER_MAP");      /* a child: the parent made it */
    char name[64];
    if (have) snprintf(name, sizeof name, "%s", have);
    else { snprintf(name, sizeof name, "Local\\vow_cover_%lu", (unsigned long)GetCurrentProcessId());
           SetEnvironmentVariableA("VOW_COVER_MAP", name); }
    HANDLE h = have ? OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name)
                    : CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)size, name);
    if (h) vow_cover = (int64_t *)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, size);
#else
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    if (p != MAP_FAILED) vow_cover = (int64_t *)p;
#endif
    if (vow_cover && runs && fns) vow_reach = (uint8_t *)(vow_cover + (size_t)n * 3);
}
static void vow_cover_write(void) {
    const char *path = getenv("VOW_COVER");
    if (!vow_cover || !path) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (int i = 0; i < vow_cover_n; i++)
        fprintf(f, "%lld %lld %lld\n", (long long)vow_cover[3 * i], (long long)vow_cover[3 * i + 1], (long long)vow_cover[3 * i + 2]);
    for (int k = 0; vow_reach && k < vow_reach_runs; k++) {      /* "reach RUN FN FN ...", runs counted from 1 */
        fprintf(f, "reach %d", k + 1);
        for (int g = 0; g < vow_reach_fns; g++) if (vow_reach[(size_t)k * (size_t)vow_reach_fns + (size_t)g]) fprintf(f, " %d", g);
        fprintf(f, "\n");
    }
    fclose(f);
}

/* one example, run in a child process so a crash or a hang is one failure: the exit code comes back
   (0 pass, 2 fail, 3 too slow, 101 trapped, 128+ crashed) */
typedef void (*VowOne)(int k, VowArena *arena, const char *dir);
#ifdef _WIN32
static int vow_child(VowOne one, int k, VowArena *arena, const char *dir) {
    (void)one; (void)arena;
    char kb[16]; snprintf(kb, sizeof kb, "%d", k);
    SetEnvironmentVariableA("VOW_ONE", kb);
    SetEnvironmentVariableA("VOW_ONE_DIR", dir ? dir : "");
    STARTUPINFOA si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;     /* the child writes where this program writes */
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE); si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    char *cmd = _strdup(GetCommandLineA());
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(cmd);
    SetEnvironmentVariableA("VOW_ONE", NULL); SetEnvironmentVariableA("VOW_ONE_DIR", NULL);
    if (!ok) return 128;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 128; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code > 255 ? 128 : (int)code;        /* 0xC0000005 and friends: a crash */
}
static void vow_child_entry(VowOne one, VowArena *arena) {
    const char *k = getenv("VOW_ONE");
    if (!k) return;
    const char *dir = getenv("VOW_ONE_DIR");
    if (vow_mut) vow_alarm(5, NULL);
    one(atoi(k), arena, dir && *dir ? dir : NULL);
    vow_flush(); fflush(stdout); _exit(0);
}
#else
static int vow_child(VowOne one, int k, VowArena *arena, const char *dir) {
    pid_t p = fork();
    if (p == 0) { if (vow_mut) vow_alarm(5, NULL); one(k, arena, dir); _exit(0); }
    int st = 0; waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}
static inline void vow_child_entry(VowOne one, VowArena *arena) { (void)one; (void)arena; }
#endif

static void vow_sandbox_dir(char *dir, size_t n) {
#ifdef _WIN32
    char t[MAX_PATH]; GetTempPathA(sizeof t, t);
    for (int i = 0; i < 100; i++) {
        snprintf(dir, n, "%svow-scenario-%lu-%d", t, (unsigned long)GetCurrentProcessId(), rand());
        if (_mkdir(dir) == 0) return;
    }
    perror("vow: cannot make a scenario folder"); exit(1);
#else
    const char *t = getenv("TMPDIR");
    snprintf(dir, n, "%s/vow-scenario-XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(dir)) { perror("vow: cannot make a scenario folder"); exit(1); }
#endif
}
static void vow_sandbox_enter(const char *dir) {
    if (chdir(dir) != 0) { perror("vow: cannot enter the scenario folder"); _exit(1); }
    if (!freopen(VOW_DEVNULL, "r", stdin)) { perror("vow: cannot close stdin"); _exit(1); }
    vow_sandboxed = vow_capturing = true;
}
static void vow_sandbox_remove(const char *dir) {
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e; char p[2048]; struct stat st;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) vow_sandbox_remove(p); else remove(p);
        }
        closedir(d);
    }
    rmdir(dir);
}
#endif
static void vow_fs_fail(const char *what, const char *path, VOW_LOCP) {
    char m[1400]; snprintf(m, sizeof m, "%s '%s': %s", what, path, strerror(errno));
    vow_panic(m, vf_, vl_);
}
static VS_u8 vow_slurp(VowArena *a, FILE *fp, VOW_LOCP) {
    size_t cap = 4096, len = 0; char *tmp = (char *)malloc(cap);
    for (;;) { size_t k = fread(tmp + len, 1, cap - len, fp); len += k;
        if (len < cap) break; cap *= 2; tmp = (char *)realloc(tmp, cap); }
    VS_u8 r = vow_str_new(a, (int64_t)len, vf_, vl_);
    if (len) memcpy(r.ptr, tmp, len); free(tmp); return r;
}
static inline VS_u8 vow_try_read_file(VowArena *a, VS_u8 p, VS_u8 dflt, VOW_LOCP) {
    char b[1024]; FILE *fp = fopen(vow_cpath(p, b, sizeof b, vf_, vl_), "rb");
    if (!fp) return dflt;
    VS_u8 r = vow_slurp(a, fp, vf_, vl_); fclose(fp); return r;
}
static inline VS_u8 vow_read_file(VowArena *a, VS_u8 p, VOW_LOCP) {
    char b[1024]; FILE *fp = fopen(vow_cpath(p, b, sizeof b, vf_, vl_), "rb");
    if (!fp) vow_fs_fail("cannot read file", b, vf_, vl_);
    VS_u8 r = vow_slurp(a, fp, vf_, vl_); fclose(fp); return r;
}
static void vow_put_file(VS_u8 p, VS_u8 t, const char *mode, VOW_LOCP) {
    char b[1024]; FILE *fp = fopen(vow_cpath(p, b, sizeof b, vf_, vl_), mode);
    if (!fp) vow_fs_fail("cannot write file", b, vf_, vl_);
    if (t.len && fwrite(t.ptr, 1, (size_t)t.len, fp) != (size_t)t.len) vow_fs_fail("write failed", b, vf_, vl_);
    fclose(fp);
}
static inline void vow_write_file(VS_u8 p, VS_u8 t, VOW_LOCP) { vow_put_file(p, t, "wb", vf_, vl_); }
static inline void vow_append_file(VS_u8 p, VS_u8 t, VOW_LOCP) { vow_put_file(p, t, "ab", vf_, vl_); }
static inline bool vow_file_exists(VS_u8 p, VOW_LOCP) { char b[1024]; struct stat st; return stat(vow_cpath(p, b, sizeof b, vf_, vl_), &st) == 0; }
static inline bool vow_is_dir(VS_u8 p, VOW_LOCP) { char b[1024]; struct stat st; return stat(vow_cpath(p, b, sizeof b, vf_, vl_), &st) == 0 && S_ISDIR(st.st_mode); }
static inline int64_t vow_file_size(VS_u8 p, VOW_LOCP) { char b[1024]; struct stat st; return stat(vow_cpath(p, b, sizeof b, vf_, vl_), &st) == 0 ? (int64_t)st.st_size : -1; }
static inline bool vow_remove_file(VS_u8 p, VOW_LOCP) { char b[1024]; return remove(vow_cpath(p, b, sizeof b, vf_, vl_)) == 0; }
/* an empty folder only, like rmdir: nothing is deleted that the program did not empty itself */
static inline bool vow_remove_dir(VS_u8 p, VOW_LOCP) { char b[1024]; return rmdir(vow_cpath(p, b, sizeof b, vf_, vl_)) == 0; }
static inline bool vow_make_dir(VS_u8 p, VOW_LOCP) {
    char b[1024]; vow_cpath(p, b, sizeof b, vf_, vl_);
    for (char *q = b + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(b, 0755); *q = '/'; }
    return mkdir(b, 0755) == 0 || errno == EEXIST;
}
static int vow_cmp_cstr(const void *x, const void *y) { const VS_u8 *a = (const VS_u8 *)x, *b = (const VS_u8 *)y;
    int64_t n = a->len < b->len ? a->len : b->len; int c = memcmp(a->ptr, b->ptr, (size_t)n);
    return c ? c : (a->len > b->len) - (a->len < b->len); }
static inline VowList *vow_list_dir(VowArena *a, VS_u8 p, VOW_LOCP) {
    char b[1024]; DIR *d = opendir(vow_cpath(p, b, sizeof b, vf_, vl_));
    if (!d) vow_fs_fail("cannot list folder", b, vf_, vl_);
    VowList *L = vow_list_new(a, vf_, vl_); struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        int64_t n = (int64_t)strlen(e->d_name); VS_u8 s = vow_str_new(a, n, vf_, vl_);
        memcpy(s.ptr, e->d_name, (size_t)n); vow_list_append(L, &s, 1, sizeof s);
    }
    closedir(d);
    if (L->len > 1) qsort(L->ptr, (size_t)L->len, sizeof(VS_u8), vow_cmp_cstr); /* sorted: same output on every machine */
    return L;
}
static inline VS_u8 vow_real_path(VowArena *a, VS_u8 p, VOW_LOCP) {
    char b[1024], r[PATH_MAX];
    if (!realpath(vow_cpath(p, b, sizeof b, vf_, vl_), r)) return vow_str_new(a, 0, vf_, vl_);
    int64_t n = (int64_t)strlen(r); VS_u8 s = vow_str_new(a, n, vf_, vl_);
    memcpy(s.ptr, r, (size_t)n); return s;
}
/* Fs("folder") / Fs(args): the real path of p must sit inside one of the scopes. scopes is a
   \n-separated list; "*args" means any path given on the command line, "*picked" any the person picked. A path that does not exist
   yet is resolved through its nearest existing parent. */
static size_t vow_span(const char *s, char c) { size_t n = 0; while (s[n] && s[n] != c) n++; return n; }
/* length of the root a path starts with: "/" is 1, "C:/" is 3 (Windows), a relative path 0 */
static size_t vow_root_len(const char *p) {
    if (p[0] == '/') return 1;
#ifdef _WIN32
    if (isalpha((unsigned char)p[0]) && p[1] == ':' && p[2] == '/') return 3;
#endif
    return 0;
}
static const char *vow_fs_abs(const char *p, char *out, size_t cap) {
    if (vow_root_len(p) || !vow_cwd[0]) return p;
    snprintf(out, cap, "%s/%s", vow_cwd, p);
    return out;
}
/* the real path of p, which may not exist yet: its deepest existing folder, resolved, then the rest as written.
   Returns 0 if the part that does not exist yet climbs with "..". */
static int vow_fs_resolve(const char *p, char *real, VOW_LOCP) {
    char head[PATH_MAX], j[PATH_MAX], fwd[PATH_MAX];
#ifdef _WIN32   /* one separator: C:\a\b is C:/a/b */
    snprintf(fwd, sizeof fwd, "%s", p);
    for (char *q = fwd; *q; q++) if (*q == '\\') *q = '/';
    p = fwd;
#else
    (void)fwd;
#endif
    const char *path = vow_fs_abs(p, j, sizeof j);
    size_t root = vow_root_len(path);
    snprintf(head, sizeof head, "%s", path);
    const char *rest = "";
    while (!realpath(head[0] ? head : ".", real)) {
        char *slash = 0; for (char *q = head; *q; q++) if (*q == '/') slash = q;
        if (!head[0]) vow_panic("cannot resolve the working folder", vf_, vl_);
        if (!slash) { head[0] = 0; rest = path; continue; }
        if ((size_t)(slash - head) < root) { snprintf(real, PATH_MAX, "%.*s", (int)root, path); rest = path + root; break; }
        *slash = 0; rest = path + (slash - head) + 1;
    }
    for (const char *r = rest; *r; ) {   /* no climbing out through a folder that does not exist yet */
        size_t l = vow_span(r, '/');
        if (l == 2 && r[0] == '.' && r[1] == '.') return 0;
        r += l; if (*r) r++;
    }
    if (*rest) { size_t n = strlen(real); snprintf(real + n, PATH_MAX - n, "%s%s", real[n - 1] == '/' ? "" : "/", rest); }
    return 1;
}
static int vow_fs_inside(const char *real, const char *scope, VOW_LOCP) {
    char s[PATH_MAX];
    if (!vow_fs_resolve(scope, s, vf_, vl_)) return 0;
    size_t n = strlen(s);
    if (n == vow_root_len(s)) return strncmp(real, s, n) == 0;     /* a whole drive, or / */
#ifdef _WIN32
    return strncasecmp(real, s, n) == 0 && (real[n] == 0 || real[n] == '/');   /* C:/Users is c:/users */
#else
    return strncmp(real, s, n) == 0 && (real[n] == 0 || real[n] == '/');
#endif
}
/* files and folders the person chose with pick_file, pick_folder or pick_save: what Fs(read, picked) reaches */
static char *vow_picked[256];
static int vow_npicked;
static void vow_fs_check(VS_u8 p, const char *scopes, VOW_LOCP) {
    char b[PATH_MAX], real[PATH_MAX];
    const char *path = vow_cpath(p, b, sizeof b, vf_, vl_);
    if (!vow_fs_resolve(path, real, vf_, vl_)) vow_panic("file path climbs out of the declared Fs folders", vf_, vl_);
    for (const char *sc = scopes; *sc; ) {
        char one[PATH_MAX]; size_t l = vow_span(sc, '\n');
        if (l >= sizeof one) l = sizeof one - 1;
        memcpy(one, sc, l); one[l] = 0;
        if (strcmp(one, "*args") == 0) {
            for (int i = 1; i < vow_argc; i++) if (vow_fs_inside(real, vow_argv[i], vf_, vl_)) return;
        } else if (strcmp(one, "*picked") == 0) {
            for (int i = 0; i < vow_npicked; i++) if (vow_fs_inside(real, vow_picked[i], vf_, vl_)) return;
        } else if (vow_fs_inside(real, one, vf_, vl_)) return;
        sc += l; if (*sc) sc++;
    }
    static char msg[PATH_MAX + 64];
    snprintf(msg, sizeof msg, "file access outside the declared Fs folders: %s", path);
    vow_panic(msg, vf_, vl_);
}
static inline VS_u8 vow_read_stdin(VowArena *a, VOW_LOCP) {
    if (vow_mcp_on) vow_panic("an MCP tool cannot read standard input: it carries the MCP messages; take the value as a parameter", vf_, vl_);
    return vow_slurp(a, stdin, vf_, vl_);
}
static inline VS_u8 vow_read_line(VowArena *a, VOW_LOCP) {
    if (vow_mcp_on) vow_panic("an MCP tool cannot read standard input: it carries the MCP messages; take the value as a parameter", vf_, vl_);
    vow_flush();
    size_t cap = 256, len = 0; char *t = (char *)malloc(cap); int c;
    while ((c = getchar()) != EOF && c != '\n') { if (len + 1 >= cap) { cap *= 2; t = (char *)realloc(t, cap); } t[len++] = (char)c; }
    if (len && t[len - 1] == '\r') len--;
    VS_u8 r = vow_str_new(a, (int64_t)len, vf_, vl_); if (len) memcpy(r.ptr, t, len); free(t); return r;
}
static inline void vow_eprintln(VS_u8 s, VOW_LOCP) { vow_flush(); fwrite(s.ptr, 1, (size_t)s.len, stderr); fputc('\n', stderr); }
#if defined(VOW_IOS)   /* Proc: iOS starts no other programs; a command gives "" and status -1 */
static inline VS_u8 vow_run(VowArena *a, VS_u8 cmd, VOW_LOCP) { (void)a; (void)cmd; vow_last_status_v = -1; VS_u8 e = { (uint8_t *)"", 0 }; return e; }
static inline int64_t vow_run_status(VS_u8 cmd, VOW_LOCP) { (void)cmd; return vow_last_status_v = -1; }
#elif !defined(VOW_WASM)   /* Proc: no processes in a page */
static int vow_decode_status(int st) {
    if (st == -1) return -1;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}
static inline VS_u8 vow_run(VowArena *a, VS_u8 cmd, VOW_LOCP) {
    vow_flush();
    char *c = (char *)vow_cstr(a, cmd, vf_, vl_);
#ifdef _WIN32
    FILE *fp = popen(c, "rb");
#else
    FILE *fp = popen(c, "r");
#endif
    if (!fp) vow_fs_fail("cannot start command", c, vf_, vl_);
    VS_u8 r = vow_slurp(a, fp, vf_, vl_);
    vow_last_status_v = vow_decode_status(pclose(fp));
    return r;
}
static inline int64_t vow_run_status(VS_u8 cmd, VOW_LOCP) {
    vow_flush(); char *c = (char *)malloc((size_t)cmd.len + 1); memcpy(c, cmd.ptr, (size_t)cmd.len); c[cmd.len] = 0;
    vow_last_status_v = vow_decode_status(system(c)); free(c); return vow_last_status_v;
}
#endif
static inline int64_t vow_last_status(VOW_LOCP) { return vow_last_status_v; }
static inline VS_u8 vow_env(VowArena *a, VS_u8 name, VS_u8 dflt, VOW_LOCP) {
    char b[256]; const char *v = getenv(vow_cpath(name, b, sizeof b, vf_, vl_));
    if (!v) return dflt;
    int64_t n = (int64_t)strlen(v); VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, v, (size_t)n); return r;
}
static inline VS_u8 vow_arg_str(VowArena *a, int64_t k, VOW_LOCP) {
    if (k < 0 || k >= vow_argc) vow_panic("missing command-line argument; check arg_count() first", vf_, vl_);
    int64_t n = (int64_t)strlen(vow_argv[k]); VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, vow_argv[k], (size_t)n); return r;
}
static inline void vow_exit(int64_t code, VOW_LOCP) {
    if (vow_mcp_on) vow_panic("an MCP tool cannot end the server with exit; return the result, or panic to report an error", vf_, vl_);
    vow_flush(); exit((int)code);
}
#ifdef _WIN32
/* cmd.exe: double quotes, with " written \" (how programs read their own command line) */
static inline VS_u8 vow_shell_quote(VowArena *a, VS_u8 s, VOW_LOCP) {
    int64_t n = 2; for (int64_t i = 0; i < s.len; i++) n += s.ptr[i] == '"' ? 2 : 1;
    VS_u8 r = vow_str_new(a, n, vf_, vl_); int64_t k = 0; r.ptr[k++] = '"';
    for (int64_t i = 0; i < s.len; i++) { if (s.ptr[i] == '"') r.ptr[k++] = '\\'; r.ptr[k++] = s.ptr[i]; }
    r.ptr[k++] = '"'; return r;
}
#else
static inline VS_u8 vow_shell_quote(VowArena *a, VS_u8 s, VOW_LOCP) {
    int64_t n = 2; for (int64_t i = 0; i < s.len; i++) n += s.ptr[i] == '\'' ? 4 : 1;
    VS_u8 r = vow_str_new(a, n, vf_, vl_); int64_t k = 0; r.ptr[k++] = '\'';
    for (int64_t i = 0; i < s.len; i++) { if (s.ptr[i] == '\'') { memcpy(r.ptr + k, "'\\''", 4); k += 4; } else r.ptr[k++] = s.ptr[i]; }
    r.ptr[k++] = '\''; return r;
}
#endif


/* ---------- networking ---------- */
#ifndef VOW_WASM   /* Net: a page cannot open sockets or block on a request */
#ifndef _WIN32
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>
#endif
/* hosts is the function's Net(...) allow-list: "" listens on every interface,
   otherwise only on the first host's address (Net("127.0.0.1") = this machine only).
   VOW_LISTEN_HOST narrows "" the same way, e.g. 127.0.0.1 behind a reverse proxy. */
static inline int64_t vow_tcp_listen(int64_t port, const char *hosts, VOW_LOCP) {
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((uint16_t)port);
    if (!hosts || !*hosts) hosts = getenv("VOW_LISTEN_HOST");
    if (hosts && *hosts) {
        char h[256]; size_t l = 0;
        while (hosts[l] && hosts[l] != ',' && hosts[l] != '/') l++;
        if (l >= sizeof h) return -1;
        memcpy(h, hosts, l); h[l] = 0;
        struct addrinfo hints, *res; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET;
        if (getaddrinfo(h, NULL, &hints, &res) != 0) return -1;
        a.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr; freeaddrinfo(res);
    }
    /* A debug build (vowc run, test, a plain build) whose port is taken moves on to the next free one and says so,
       so a second copy of a program, or another server on 8080, doesn't stop it. listen_port tells the program where
       it is. A release build keeps the port it asked for: a server behind a proxy must never move. */
#ifdef VOW_DEBUG
    int tries = port > 0 ? 50 : 1;
#else
    int tries = 1;
#endif
    for (int t = 0; t < tries && port + t <= 65535; t++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0); if (fd < 0) return -1;
        int one = 1;
#ifdef _WIN32
        /* Windows' SO_REUSEADDR lets a second program take a port already in use; this refuses that */
        setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);
#else
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
        a.sin_port = htons((uint16_t)(port + t));
        if (bind(fd, (struct sockaddr *)&a, sizeof a) == 0 && listen(fd, 64) == 0) {
            if (t > 0) fprintf(stderr, "vow: port %lld is in use, so this listens on %lld (a release build would stop instead)\n", (long long)port, (long long)(port + t));
            return fd;
        }
#ifdef _WIN32
        int busy = WSAGetLastError() == WSAEADDRINUSE || WSAGetLastError() == WSAEACCES;
#else
        int busy = errno == EADDRINUSE;
#endif
        VOW_CLOSESOCK(fd);
        if (!busy) return -1;
    }
    return -1;
}
/* the port a listening socket is on: where a debug build moved to, or what the system chose for port 0 */
static inline int64_t vow_listen_port(int64_t fd, VOW_LOCP) {
    struct sockaddr_in a; socklen_t n = sizeof a;
    if (fd < 0 || getsockname((int)fd, (struct sockaddr *)&a, &n) != 0) return -1;
    return (int64_t)ntohs(a.sin_port);
}
/* this machine's IPv4 addresses on its networks, loopback left out: how a program finds its own subnet */
#ifndef _WIN32
#include <ifaddrs.h>
#include <net/if.h>
#include <arpa/inet.h>
#endif
static inline VowList *vow_local_addresses(VowArena *a, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    char ip[INET_ADDRSTRLEN];
#ifdef _WIN32
    char host[256]; struct addrinfo hints, *res, *r;
    memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET;
    if (gethostname(host, sizeof host) != 0 || getaddrinfo(host, NULL, &hints, &res) != 0) return L;
    for (r = res; r; r = r->ai_next) {
        struct in_addr in = ((struct sockaddr_in *)r->ai_addr)->sin_addr;
        if ((ntohl(in.s_addr) >> 24) == 127 || !inet_ntop(AF_INET, &in, ip, sizeof ip)) continue;
#else
    struct ifaddrs *all, *r;
    if (getifaddrs(&all) != 0) return L;
    for (r = all; r; r = r->ifa_next) {
        if (!r->ifa_addr || r->ifa_addr->sa_family != AF_INET || !(r->ifa_flags & IFF_UP) || (r->ifa_flags & IFF_LOOPBACK)) continue;
        if (!inet_ntop(AF_INET, &((struct sockaddr_in *)r->ifa_addr)->sin_addr, ip, sizeof ip)) continue;
#endif
        bool seen = false;
        for (int64_t i = 0; i < L->len && !seen; i++) { VS_u8 x = ((VS_u8 *)L->ptr)[i]; seen = x.len == (int64_t)strlen(ip) && !memcmp(x.ptr, ip, (size_t)x.len); }
        if (seen) continue;
        int64_t n = (int64_t)strlen(ip); VS_u8 v = vow_str_new(a, n, vf_, vl_);
        memcpy(v.ptr, ip, (size_t)n); vow_list_append(L, &v, 1, sizeof v);
    }
#ifdef _WIN32
    freeaddrinfo(res);
#else
    freeifaddrs(all);
#endif
    return L;
}
static inline int64_t vow_tcp_accept(int64_t fd, VOW_LOCP) { vow_flush(); return accept((int)fd, NULL, NULL); }
static bool vow_host_allowed(const char *host, size_t hl, const char *path, size_t pl, const char *hosts);
static inline int64_t vow_tcp_connect(VS_u8 host, int64_t port, const char *hosts, VOW_LOCP) {
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    char h[256], ps[16]; vow_cpath(host, h, sizeof h, vf_, vl_); snprintf(ps, sizeof ps, "%lld", (long long)port);
    if (hosts && *hosts && !vow_host_allowed(h, strlen(h), NULL, 0, hosts))
        vow_panic("host not permitted by this function's uses Net(...) allow-list", vf_, vl_);
    struct addrinfo hints, *res; memset(&hints, 0, sizeof hints); hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(h, ps, &hints, &res) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *r = res; r; r = r->ai_next) {
        fd = socket(r->ai_family, r->ai_socktype, r->ai_protocol); if (fd < 0) continue;
        if (connect(fd, r->ai_addr, r->ai_addrlen) == 0) break;
        VOW_CLOSESOCK(fd); fd = -1;
    }
    freeaddrinfo(res); return fd;
}
/* Reads what is available: for HTTP it reads until the headers end and the body
   named by Content-Length has arrived, otherwise one read. */
static inline VS_u8 vow_sock_read(VowArena *a, int64_t fd, VOW_LOCP) {
    size_t cap = 8192, len = 0; char *t = (char *)malloc(cap);
    for (;;) {
        if (len == cap) { cap *= 2; t = (char *)realloc(t, cap); }
        ssize_t k = recv((int)fd, t + len, (int)(cap - len), 0);
        if (k <= 0) break; len += (size_t)k;
        char *end = NULL;
        for (size_t i = 3; i < len; i++) if (!memcmp(t + i - 3, "\r\n\r\n", 4)) { end = t + i + 1; break; }
        if (!end) { if (len < 4 || memcmp(t, "GET", 3) && memcmp(t, "POS", 3) && memcmp(t, "PUT", 3) && memcmp(t, "DEL", 3) && memcmp(t, "HTT", 3)) break; else continue; }
        size_t want = 0; char *cl = NULL;
        for (char *q = t; q + 15 < end; q++) if (!strncasecmp(q, "content-length:", 15)) { cl = q + 15; break; }
        if (cl) want = (size_t)strtoull(cl, NULL, 10);
        if ((size_t)(end - t) + want <= len) break;
    }
    VS_u8 r = vow_str_new(a, (int64_t)len, vf_, vl_); if (len) memcpy(r.ptr, t, len); free(t); return r;
}
static inline bool vow_sock_write(int64_t fd, VS_u8 s, VOW_LOCP) {
    int64_t off = 0;
    while (off < s.len) { ssize_t k = send((int)fd, (const char *)s.ptr + off, (int)(s.len - off), 0); if (k <= 0) return false; off += k; }
    return true;
}
static inline void vow_sock_close(int64_t fd, VOW_LOCP) { if (fd >= 0) VOW_CLOSESOCK(fd); }
/* fine-grained Net: hosts is a comma-separated allow-list of host or host/path; "" or NULL = unrestricted.
   path is the URL's path ("/v1/x?a=b"), or NULL for a raw connection, which only a bare host entry permits. */
/* The allow-list is entries joined by commas: "host" or "host/path"; "*" is any host; a leading "!" marks an entry
   that may only read (Net(read): GET and HEAD). 0: not allowed; 1: allowed to read; 2: allowed to send too. */
static int vow_host_grant(const char *host, size_t hl, const char *path, size_t pl, const char *hosts) {
    const char *h = hosts; int best = 0;
    while (*h) {
        const char *c = strchr(h, ',');
        size_t l = c ? (size_t)(c - h) : strlen(h);
        const char *e = h; size_t el0 = l; int grant = 2;
        if (el0 && *e == '!') { e++; el0--; grant = 1; }
        const char *slash = memchr(e, '/', el0);
        size_t entry_host = slash ? (size_t)(slash - e) : el0;
        bool hit = false;
        if (el0 == 1 && *e == '*') hit = true;
        else if (entry_host == hl && strncasecmp(e, host, hl) == 0) {
            if (!slash) hit = true;
            else {
                size_t el = el0 - entry_host;          /* "/v1" */
                while (el > 1 && slash[el - 1] == '/') el--;
                hit = path && pl >= el && memcmp(path, slash, el) == 0 &&
                      (pl == el || path[el] == '/' || path[el] == '?' || path[el] == '#');
            }
        }
        if (hit && grant > best) best = grant;
        h += l; if (*h == ',') h++;
    }
    return best;
}
static bool vow_host_allowed(const char *host, size_t hl, const char *path, size_t pl, const char *hosts) {
    return vow_host_grant(host, hl, path, pl, hosts) > 0;
}
/* how far url is allowed (as vow_host_grant), with why in *why when it is not */
static int vow_url_grant(const char *url, size_t ulen, const char *hosts, const char **why) {
    *why = NULL;
    const char *p = url;
    while (p < url + ulen && *p == ' ') p++;
    if ((size_t)(url + ulen - p) > 7 && strncmp(p, "http://", 7) == 0) p += 7;
    else if ((size_t)(url + ulen - p) > 8 && strncmp(p, "https://", 8) == 0) p += 8;
    else { *why = "URL must start with http:// or https://"; return 0; }
    if (!hosts || !*hosts) return 2;
    const char *e = p;
    while (e < url + ulen && *e && *e != '/' && *e != ':' && *e != '?' && *e != '\\' && *e != '#') e++;
    size_t hl = (size_t)(e - p);
    char host[256];
    if (hl == 0 || hl >= sizeof host) { *why = "URL has no host"; return 0; }
    memcpy(host, p, hl); host[hl] = 0;
    if (memchr(host, '@', hl)) { *why = "URL may not carry a user name or password"; return 0; }
    const char *path = e;
    while (path < url + ulen && *path == ':') { path++; while (path < url + ulen && *path >= '0' && *path <= '9') path++; }
    size_t pl = (size_t)(url + ulen - path);
    if (pl == 0) { path = "/"; pl = 1; }
    if (*path != '/') { path = "/"; pl = 1; }
    for (size_t i = 0; i + 2 < pl; i++)
        if (path[i] == '/' && path[i + 1] == '.' && path[i + 2] == '.') { *why = "URL path may not contain /.."; return 0; }
    int g = vow_host_grant(host, hl, path, pl, hosts);
    if (!g) *why = "URL not permitted by this function's uses Net(...) allow-list";
    return g;
}
/* why url is not allowed by the allow-list, or NULL if it is */
static const char *vow_host_problem(const char *url, size_t ulen, const char *hosts) {
    const char *why; vow_url_grant(url, ulen, hosts, &why); return why;
}
/* a method that only reads: what Net(read) allows */
static bool vow_method_reads(const char *m) { return !strcmp(m, "GET") || !strcmp(m, "HEAD"); }
static void vow_check_host(const char *url, size_t ulen, const char *hosts, const char *vf_, int vl_) {
    const char *why = vow_host_problem(url, ulen, hosts);
    if (why) vow_panic(why, vf_, vl_);
}


#endif

#include "vow_secret.h"
#include "vow_crypto.h"
#include "vow_regex.h"
#include "vow_csv.h"
#include "vow_zip.h"
#include "vow_log.h"

/* ---------- JSON (read by path, no tree is built) ---------- */
static const uint8_t *vj_ws(const uint8_t *p, const uint8_t *e) { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; return p; }
static const uint8_t *vj_skip(const uint8_t *p, const uint8_t *e);
static const uint8_t *vj_str_end(const uint8_t *p, const uint8_t *e) {
    if (p >= e || *p != '"') return NULL; p++;
    while (p < e && *p != '"') { if (*p == '\\') p++; p++; }
    return p < e ? p + 1 : NULL;
}
static const uint8_t *vj_skip(const uint8_t *p, const uint8_t *e) {
    p = vj_ws(p, e); if (p >= e) return NULL;
    if (*p == '"') return vj_str_end(p, e);
    if (*p == '{' || *p == '[') {
        uint8_t close = *p == '{' ? '}' : ']'; bool obj = *p == '{'; p = vj_ws(p + 1, e);
        if (p < e && *p == close) return p + 1;
        for (;;) {
            if (obj) { p = vj_str_end(vj_ws(p, e), e); if (!p) return NULL; p = vj_ws(p, e); if (p >= e || *p != ':') return NULL; p++; }
            p = vj_skip(p, e); if (!p) return NULL; p = vj_ws(p, e);
            if (p < e && *p == ',') { p++; continue; }
            if (p < e && *p == close) return p + 1;
            return NULL;
        }
    }
    const uint8_t *s = p;
    while (p < e && (isalnum(*p) || *p == '-' || *p == '+' || *p == '.')) p++;
    return p > s ? p : NULL;
}
/* Whether a path segment, where \. is a dot and \\ a backslash, names the key's raw bytes [ks, ke). */
static bool vj_seg_is(const uint8_t *seg, int64_t sl, const uint8_t *ks, const uint8_t *ke) {
    int64_t q = 0;
    for (; q < sl; q++, ks++) {
        uint8_t c = seg[q];
        if (c == '\\' && q + 1 < sl) c = seg[++q];
        if (ks >= ke || *ks != c) return false;
    }
    return ks == ke;
}
/* Finds the value at path; returns its [start,end) or NULL. Keys are split at each dot; "\." keeps a dot in a key
   ("dependencies.chart\.js"), "\\" a backslash. */
static const uint8_t *vj_find(VS_u8 j, VS_u8 path, const uint8_t **vend) {
    const uint8_t *p = vj_ws(j.ptr, j.ptr + j.len), *e = j.ptr + j.len;
    int64_t i = 0;
    while (i < path.len) {
        int64_t k = i; while (k < path.len && path.ptr[k] != '.') { if (path.ptr[k] == '\\' && k + 1 < path.len) k++; k++; }
        const uint8_t *seg = path.ptr + i; int64_t sl = k - i; i = k + 1;
        p = vj_ws(p, e); if (p >= e) return NULL;
        if (*p == '{') {
            p = vj_ws(p + 1, e); bool found = false;
            while (p < e && *p != '}') {
                const uint8_t *ks = p, *ke = vj_str_end(p, e); if (!ke) return NULL;
                bool match = vj_seg_is(seg, sl, ks + 1, ke - 1);
                p = vj_ws(ke, e); if (p >= e || *p != ':') return NULL; p = vj_ws(p + 1, e);
                if (match) { found = true; break; }
                p = vj_skip(p, e); if (!p) return NULL; p = vj_ws(p, e); if (p < e && *p == ',') p = vj_ws(p + 1, e);
            }
            if (!found) return NULL;
        } else if (*p == '[') {
            int64_t idx = 0;
            for (int64_t q = 0; q < sl; q++) {
                if (seg[q] < '0' || seg[q] > '9' || idx > (INT64_MAX - 9) / 10) return NULL;
                idx = idx * 10 + (seg[q] - '0');
            }
            VowJsonSeen *js = &vow_json_seen;
            const uint8_t *arr = p; int64_t n = 0;
            if (js->doc == j.ptr && js->len == j.len && js->arr == arr && js->idx <= idx) { p = js->at; n = js->idx; }
            else p = vj_ws(p + 1, e);
            for (; n < idx; n++) { p = vj_skip(p, e); if (!p) return NULL; p = vj_ws(p, e); if (p >= e || *p != ',') return NULL; p = vj_ws(p + 1, e); }
            if (p >= e || *p == ']') return NULL;
            js->doc = j.ptr; js->len = j.len; js->arr = arr; js->idx = idx; js->at = p;
        } else return NULL;
    }
    p = vj_ws(p, e); const uint8_t *q = vj_skip(p, e); if (!q) return NULL;
    *vend = q; return p;
}
static inline VS_u8 vow_json_raw(VS_u8 j, VS_u8 path, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v) return (VS_u8){ (uint8_t *)"", 0 };
    return (VS_u8){ (uint8_t *)v, ve - v };
}
static inline bool vow_json_has(VS_u8 j, VS_u8 path, VOW_LOCP) { const uint8_t *ve; return vj_find(j, path, &ve) != NULL; }
static inline bool vow_json_valid(VS_u8 j, VOW_LOCP) { const uint8_t *e = j.ptr + j.len, *p = vj_skip(j.ptr, e); return p && vj_ws(p, e) == e; }
static int vj_hex(uint8_t c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }
/* the runtime's own reading of a JSON string: a number, true or false reads as its text; null, objects and
   arrays give dflt */
static inline VS_u8 vow_json_text(VowArena *a, VS_u8 j, VS_u8 path, VS_u8 dflt, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v) return dflt;
    if (*v != '"') {
        if (*v == '{' || *v == '[' || *v == 'n') return dflt;
        VS_u8 t = vow_str_new(a, ve - v, vf_, vl_); memcpy(t.ptr, v, (size_t)(ve - v)); return t;
    }
    VS_u8 r = vow_str_new(a, ve - v, vf_, vl_); int64_t n = 0;
    for (const uint8_t *p = v + 1; p < ve - 1; p++) {
        if (*p != '\\') { r.ptr[n++] = *p; continue; }
        p++;
        switch (*p) {
        case 'n': r.ptr[n++] = '\n'; break; case 't': r.ptr[n++] = '\t'; break;
        case 'r': r.ptr[n++] = '\r'; break; case 'b': r.ptr[n++] = 8; break; case 'f': r.ptr[n++] = 12; break;
        case 'u': {
            unsigned cp = 0; for (int k = 1; k <= 4 && p + k < ve; k++) cp = cp * 16 + (unsigned)vj_hex(p[k]); p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && p + 6 < ve && p[1] == '\\' && p[2] == 'u') {
                unsigned lo = 0; for (int k = 3; k <= 6; k++) lo = lo * 16 + (unsigned)vj_hex(p[k]);
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
            if (cp < 0x80) r.ptr[n++] = (uint8_t)cp;
            else if (cp < 0x800) { r.ptr[n++] = (uint8_t)(0xC0 | cp >> 6); r.ptr[n++] = (uint8_t)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { r.ptr[n++] = (uint8_t)(0xE0 | cp >> 12); r.ptr[n++] = (uint8_t)(0x80 | (cp >> 6 & 63)); r.ptr[n++] = (uint8_t)(0x80 | (cp & 63)); }
            else { r.ptr[n++] = (uint8_t)(0xF0 | cp >> 18); r.ptr[n++] = (uint8_t)(0x80 | (cp >> 12 & 63)); r.ptr[n++] = (uint8_t)(0x80 | (cp >> 6 & 63)); r.ptr[n++] = (uint8_t)(0x80 | (cp & 63)); }
            break; }
        default: r.ptr[n++] = *p;
        }
    }
    r.len = n; return r;
}
/* json_str: as vow_json_text, but an object or array reads as its JSON text, never as the default */
static inline VS_u8 vow_json_str(VowArena *a, VS_u8 j, VS_u8 path, VS_u8 dflt, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v) return dflt;
    if (*v == '{' || *v == '[') { VS_u8 t = vow_str_new(a, ve - v, vf_, vl_); memcpy(t.ptr, v, (size_t)(ve - v)); return t; }
    return vow_json_text(a, j, path, dflt, vf_, vl_);
}
/* to_json of a Json value: the text as it is; "" is null; text that is not JSON stops the program, since putting
   it in would make the whole document unreadable */
static inline void vow_sb_json(VowSB *b, VS_u8 v) {
    if (v.len == 0) { vow_sb_add(b, (const uint8_t *)"null", 4); return; }
    if (!vow_json_valid(v, "json", 0)) vow_panic("to_json: a Json value holds text that is not JSON (check it with json_valid, or make it with to_json or json_quote)", "json", 0);
    vow_sb_add(b, v.ptr, v.len);
}
static inline double vow_json_f64(VS_u8 j, VS_u8 path, double d, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v) return d;
    if (*v == '"') { v++; ve--; if (ve <= v) return d; }          /* a number written as text, as in CSV: "42" */
    char b[64]; int64_t n = ve - v; if (n >= 64) return d; memcpy(b, v, (size_t)n); b[n] = 0;
    char *end; double x = strtod(b, &end); return *end ? d : x;
}
static inline int64_t vow_json_i64(VS_u8 j, VS_u8 path, int64_t d, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v) return d;
    if (*v == '"') { v++; ve--; if (ve <= v) return d; }          /* a number written as text, as in CSV: "42" */
    char b[64]; int64_t n = ve - v; if (n >= 64) return d; memcpy(b, v, (size_t)n); b[n] = 0;
    char *end; long long x = strtoll(b, &end, 10); return *end ? d : (int64_t)x;
}
static inline bool vow_json_bool(VS_u8 j, VS_u8 path, bool d, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v) return d;
    if (ve - v == 4 && !memcmp(v, "true", 4)) return true;
    if (ve - v == 5 && !memcmp(v, "false", 5)) return false;
    return d;
}
static inline int64_t vow_json_len(VS_u8 j, VS_u8 path, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v || (*v != '[' && *v != '{')) return 0;   /* missing: none */
    bool obj = *v == '{'; const uint8_t *p = vj_ws(v + 1, ve); int64_t n = 0;
    while (p < ve && *p != ']' && *p != '}') {
        if (obj) { p = vj_ws(vj_str_end(p, ve), ve) + 1; }
        p = vj_ws(vj_skip(p, ve), ve); n++; if (p < ve && *p == ',') p = vj_ws(p + 1, ve);
    }
    return n;
}
static inline VowList *vow_json_keys(VowArena *a, VS_u8 j, VS_u8 path, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    const uint8_t *ve, *v = vj_find(j, path, &ve); if (!v || *v != '{') return L;
    const uint8_t *p = vj_ws(v + 1, ve);
    while (p < ve && *p == '"') {
        const uint8_t *ke = vj_str_end(p, ve); VS_u8 k = { (uint8_t *)p + 1, ke - p - 2 };
        vow_list_append(L, &k, 1, sizeof k);
        p = vj_ws(vj_ws(ke, ve) + 1, ve); p = vj_ws(vj_skip(p, ve), ve); if (p < ve && *p == ',') p = vj_ws(p + 1, ve);
    }
    return L;
}
/* JSON text must be UTF-8: a byte sequence that is not (a string cut inside a character, Latin-1 text)
   becomes U+FFFD instead of making the whole document invalid. Returns the length of the valid
   character at p, or 0. */
static inline int vow_utf8_char(const uint8_t *p, int64_t left) {
    uint8_t c = p[0]; int k; uint32_t v;
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) { k = 2; v = c & 0x1F; }
    else if (c >= 0xE0 && c <= 0xEF) { k = 3; v = c & 0x0F; }
    else if (c >= 0xF0 && c <= 0xF4) { k = 4; v = c & 0x07; }
    else return 0;
    if (left < k) return 0;
    for (int j = 1; j < k; j++) { if ((p[j] & 0xC0) != 0x80) return 0; v = (v << 6) | (p[j] & 0x3F); }
    if ((k == 3 && v < 0x800) || (k == 4 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v <= 0xDFFF)) return 0;
    return k;
}
static inline VS_u8 vow_json_quote(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, s.len * 6 + 2, vf_, vl_); int64_t n = 0; r.ptr[n++] = '"';
    for (int64_t i = 0; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (c == '"' || c == '\\') { r.ptr[n++] = '\\'; r.ptr[n++] = c; }
        else if (c == '\n') { r.ptr[n++] = '\\'; r.ptr[n++] = 'n'; }
        else if (c == '\t') { r.ptr[n++] = '\\'; r.ptr[n++] = 't'; }
        else if (c == '\r') { r.ptr[n++] = '\\'; r.ptr[n++] = 'r'; }
        else if (c < 0x20) n += sprintf((char *)r.ptr + n, "\\u%04x", c);
        else if (c < 0x80) r.ptr[n++] = c;
        else { int k = vow_utf8_char(s.ptr + i, s.len - i);
               if (k) { memcpy(r.ptr + n, s.ptr + i, k); n += k; i += k - 1; }
               else { memcpy(r.ptr + n, "\xEF\xBF\xBD", 3); n += 3; } }
    }
    r.ptr[n++] = '"'; r.len = n; return r;
}


/* ---------- database: SQLite (Mac: built into macOS; Linux: libsqlite3-dev) ---------- */
#ifdef VOW_USE_SQLITE
#include <sqlite3.h>
#define VOW_DB_MAX 256
static sqlite3 *vow_dbs[VOW_DB_MAX];
static char vow_db_errs[VOW_DB_MAX][512];
static void *vow_pgs[VOW_DB_MAX];            /* a slot holds SQLite or Postgres, never both */
static char vow_db_open_err[512];           /* why the last db_open returned -1 */
typedef struct { char *p; size_t n, cap; } VowDbBuf;
static void vow_dbb(VowDbBuf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2 + 256; b->p = (char *)realloc(b->p, b->cap); }
    memcpy(b->p + b->n, s, n); b->n += n;
}
static void vow_dbb_q(VowDbBuf *b, const unsigned char *s, size_t n) {
    vow_dbb(b, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = s[i]; char e[8];
        if (c == '"') vow_dbb(b, "\\\"", 2); else if (c == '\\') vow_dbb(b, "\\\\", 2);
        else if (c == '\n') vow_dbb(b, "\\n", 2); else if (c == '\r') vow_dbb(b, "\\r", 2); else if (c == '\t') vow_dbb(b, "\\t", 2);
        else if (c < 0x20) { snprintf(e, sizeof e, "\\u%04x", c); vow_dbb(b, e, 6); }
        else if (c < 0x80) vow_dbb(b, (const char *)&c, 1);
        else { int k = vow_utf8_char(s + i, (int64_t)(n - i));
               if (k) { vow_dbb(b, (const char *)s + i, k); i += k - 1; } else vow_dbb(b, "\xEF\xBF\xBD", 3); }
    }
    vow_dbb(b, "\"", 1);
}
#include "vow_pg.h"
static inline sqlite3 *vow_db_get(int64_t h, VOW_LOCP) {
    if (h <= 0 || h >= VOW_DB_MAX || (!vow_dbs[h] && !vow_pgs[h])) vow_panic("invalid database handle (did db_open fail? db_error(-1) says why)", vf_, vl_);
    return vow_dbs[h];
}
/* Db tables: while a statement runs, vow_db_scope is the calling function's "rw:orders,r:*" list
   ("" = any table). SQLite's authorizer asks about every table a statement touches. */
static const char *vow_db_scope, *vow_db_scope_f; static int vow_db_scope_l; static bool vow_db_scope_query;
static bool vow_db_table_ok(const char *scope, const char *table, char mode) {
    size_t tl = strlen(table);
    for (const char *s = scope; *s; ) {
        const char *c = strchr(s, ','); size_t l = c ? (size_t)(c - s) : strlen(s);
        const char *colon = memchr(s, ':', l);
        if (colon && memchr(s, mode, (size_t)(colon - s))) {
            const char *t = colon + 1; size_t n = l - (size_t)(t - s);
            if ((n == 1 && *t == '*') || (n == tl && strncasecmp(t, table, n) == 0)) return true;
        }
        s += l; if (*s == ',') s++;
    }
    return false;
}
static int vow_db_auth(void *u, int action, const char *a1, const char *a2, const char *dbn, const char *trig) {
    (void)u; (void)dbn; (void)trig;
    const char *scope = vow_db_scope;
    if (!scope || !*scope) return SQLITE_OK;
    const char *table = NULL; char mode = 'w';
    switch (action) {
    case SQLITE_SELECT: case SQLITE_FUNCTION: case SQLITE_TRANSACTION: case SQLITE_SAVEPOINT:
#ifdef SQLITE_RECURSIVE
    case SQLITE_RECURSIVE:
#endif
        return SQLITE_OK;
    case SQLITE_READ: table = a1; mode = 'r'; break;
    case SQLITE_INSERT: case SQLITE_UPDATE: case SQLITE_DELETE: case SQLITE_CREATE_TABLE: case SQLITE_DROP_TABLE:
        table = a1; break;
    case SQLITE_CREATE_INDEX: case SQLITE_DROP_INDEX: case SQLITE_ALTER_TABLE: table = a2; break;
    default: break;
    }
    if (table && strncmp(table, "sqlite_", 7) == 0) return SQLITE_OK;   /* the schema SQLite keeps for itself */
    if (table && vow_db_table_ok(scope, table, mode)) return SQLITE_OK;
    /* an UPDATE or DELETE reads its own table for the WHERE; db_exec returns no rows, so writing a table covers that */
    if (table && mode == 'r' && !vow_db_scope_query && vow_db_table_ok(scope, table, 'w')) return SQLITE_OK;
    char m[300];
    if (table) snprintf(m, sizeof m, "database access outside the declared Db tables: %s %s",
                        mode == 'r' ? "read from" : "write to", table);
    else snprintf(m, sizeof m, "database access outside the declared Db tables: this kind of statement needs plain Db");
    vow_panic(m, vow_db_scope_f, vow_db_scope_l);
    return SQLITE_DENY;
}
static inline int64_t vow_db_open(VS_u8 path, VOW_LOCP) {
    vow_db_open_err[0] = 0;
    for (int i = 1; i < VOW_DB_MAX; i++) if (!vow_dbs[i] && !vow_pgs[i]) {
        if (vow_pg_url(path)) {
            char host[512], *e; size_t en;
            char *u = (char *)malloc((size_t)path.len + 1); memcpy(u, path.ptr, (size_t)path.len); u[path.len] = 0;
            vow_secret_url_host(u, host, sizeof host); free(u);
            e = vow_secret_expand(path.ptr, (size_t)path.len, host, VOW_SECRET_URL, &en, vf_, vl_);
            if (!e) return vow_pg_open(path, i);
            int64_t h = vow_pg_open((VS_u8){ (uint8_t *)e, (int64_t)en }, i);
            vow_secret_free(e, en);
            return h;
        }
        if (vow_secret_in(path.ptr, (size_t)path.len)) vow_panic("db_open: a secret goes in a postgres:// URL, not a file path", vf_, vl_);
        char p[4096]; vow_cpath(path, p, sizeof p, vf_, vl_);
        if (sqlite3_open(p, &vow_dbs[i]) != SQLITE_OK) {
            snprintf(vow_db_open_err, sizeof vow_db_open_err, "%s", vow_dbs[i] ? sqlite3_errmsg(vow_dbs[i]) : "out of memory");
            sqlite3_close(vow_dbs[i]); vow_dbs[i] = NULL; return -1;
        }
        sqlite3_busy_timeout(vow_dbs[i], 5000);
        sqlite3_set_authorizer(vow_dbs[i], vow_db_auth, NULL);
        vow_db_errs[i][0] = 0;
        return i;
    }
    snprintf(vow_db_open_err, sizeof vow_db_open_err, "too many open databases (%d)", VOW_DB_MAX - 1);
    return -1;
}
static inline void vow_db_close(int64_t h, VOW_LOCP) {
    vow_db_get(h, vf_, vl_);
    if (vow_pgs[h]) { vow_pq.finish(vow_pgs[h]); vow_pgs[h] = NULL; return; }
    sqlite3_close(vow_dbs[h]); vow_dbs[h] = NULL;
}
static inline void vow_db_seterr(int64_t h, const char *m) { snprintf(vow_db_errs[h], 512, "%s", m); }
static sqlite3_stmt *vow_db_prep(int64_t h, VS_u8 sql, VowList *params, VOW_LOCP) {
    sqlite3 *d = vow_db_get(h, vf_, vl_); sqlite3_stmt *st = NULL; const char *tail = NULL;
    vow_db_errs[h][0] = 0;
    if (sqlite3_prepare_v2(d, sql.len ? (const char *)sql.ptr : "", (int)sql.len, &st, &tail) != SQLITE_OK || !st) {
        vow_db_seterr(h, st ? sqlite3_errmsg(d) : (sqlite3_errcode(d) == SQLITE_OK ? "empty SQL statement" : sqlite3_errmsg(d)));
        if (st) sqlite3_finalize(st);
        return NULL;
    }
    int want = sqlite3_bind_parameter_count(st);
    if (want != params->len) {
        char m[200]; snprintf(m, sizeof m, "SQL has %d ? placeholders but %lld params were given", want, (long long)params->len);
        vow_db_seterr(h, m); sqlite3_finalize(st); return NULL;
    }
    VS_u8 *ps = (VS_u8 *)params->ptr;
    for (int64_t i = 0; i < params->len; i++)
        sqlite3_bind_text(st, (int)i + 1, ps[i].len ? (const char *)ps[i].ptr : "", (int)ps[i].len, SQLITE_TRANSIENT);
    return st;
}
static inline bool vow_db_exec_(int64_t h, VS_u8 sql, VowList *params, VOW_LOCP);
static inline bool vow_db_exec(int64_t h, VS_u8 sql, VowList *params, const char *scope, VOW_LOCP) {
    vow_db_get(h, vf_, vl_);
    if (vow_pgs[h]) return vow_pg_exec(h, sql, params, scope, vf_, vl_);
    vow_db_scope = scope; vow_db_scope_f = vf_; vow_db_scope_l = vl_;
    bool r = vow_db_exec_(h, sql, params, vf_, vl_); vow_db_scope = NULL; return r;
}
static inline bool vow_db_exec_(int64_t h, VS_u8 sql, VowList *params, VOW_LOCP) {
    sqlite3 *d = vow_db_get(h, vf_, vl_);
    if (params->len == 0) {             /* no params: allow several statements (schemas, migrations) */
        char *z = (char *)malloc((size_t)sql.len + 1); memcpy(z, sql.ptr ? (const char *)sql.ptr : "", (size_t)sql.len); z[sql.len] = 0;
        char *err = NULL; int rc = sqlite3_exec(d, z, NULL, NULL, &err); free(z);
        if (rc != SQLITE_OK) { vow_db_seterr(h, err ? err : sqlite3_errmsg(d)); sqlite3_free(err); return false; }
        vow_db_errs[h][0] = 0; return true;
    }
    sqlite3_stmt *st = vow_db_prep(h, sql, params, vf_, vl_); if (!st) return false;
    int rc; while ((rc = sqlite3_step(st)) == SQLITE_ROW) {}
    if (rc != SQLITE_DONE) { vow_db_seterr(h, sqlite3_errmsg(d)); sqlite3_finalize(st); return false; }
    sqlite3_finalize(st); return true;
}
/* rows as a JSON array of objects: [{"id":1,"title":"x"}, ...]; "" on error (see db_error) */
static inline VS_u8 vow_db_query_(VowArena *a, int64_t h, VS_u8 sql, VowList *params, VOW_LOCP);
static inline VS_u8 vow_db_query(VowArena *a, int64_t h, VS_u8 sql, VowList *params, const char *scope, VOW_LOCP) {
    vow_db_get(h, vf_, vl_);
    if (vow_pgs[h]) return vow_pg_query(a, h, sql, params, scope, vf_, vl_);
    vow_db_scope = scope; vow_db_scope_f = vf_; vow_db_scope_l = vl_;
    vow_db_scope_query = true;
    VS_u8 r = vow_db_query_(a, h, sql, params, vf_, vl_); vow_db_scope = NULL; vow_db_scope_query = false; return r;
}
static inline VS_u8 vow_db_query_(VowArena *a, int64_t h, VS_u8 sql, VowList *params, VOW_LOCP) {
    sqlite3 *d = vow_db_get(h, vf_, vl_); VS_u8 none = { NULL, 0 };
    sqlite3_stmt *st = vow_db_prep(h, sql, params, vf_, vl_); if (!st) return none;
    VowDbBuf b = { NULL, 0, 0 }; vow_dbb(&b, "[", 1);
    int rc, row = 0, nc = sqlite3_column_count(st);
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (row++) vow_dbb(&b, ",", 1);
        vow_dbb(&b, "{", 1);
        for (int c = 0; c < nc; c++) {
            if (c) vow_dbb(&b, ",", 1);
            const char *nm = sqlite3_column_name(st, c); vow_dbb_q(&b, (const unsigned char *)nm, strlen(nm)); vow_dbb(&b, ":", 1);
            char num[64]; int t = sqlite3_column_type(st, c);
            const char *dt = sqlite3_column_decltype(st, c);
            if (t == SQLITE_INTEGER && dt && (strcasecmp(dt, "BOOLEAN") == 0 || strcasecmp(dt, "BOOL") == 0))
                vow_dbb(&b, sqlite3_column_int64(st, c) ? "true" : "false", sqlite3_column_int64(st, c) ? 4 : 5);   /* as Postgres gives it */
            else if (t == SQLITE_INTEGER) { snprintf(num, sizeof num, "%lld", (long long)sqlite3_column_int64(st, c)); vow_dbb(&b, num, strlen(num)); }
            else if (t == SQLITE_FLOAT) { snprintf(num, sizeof num, "%.17g", sqlite3_column_double(st, c)); vow_dbb(&b, num, strlen(num)); }
            else if (t == SQLITE_NULL) vow_dbb(&b, "null", 4);
            else vow_dbb_q(&b, sqlite3_column_text(st, c), (size_t)sqlite3_column_bytes(st, c));
        }
        vow_dbb(&b, "}", 1);
    }
    if (rc != SQLITE_DONE) { vow_db_seterr(h, sqlite3_errmsg(d)); sqlite3_finalize(st); free(b.p); return none; }
    sqlite3_finalize(st); vow_dbb(&b, "]", 1);
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(r.ptr, b.p, b.n); free(b.p);
    return r;
}
static inline VS_u8 vow_db_error(VowArena *a, int64_t h, VOW_LOCP) {
    const char *m = h <= 0 ? vow_db_open_err : (vow_db_get(h, vf_, vl_), vow_db_errs[h]);   /* db_error(-1): why db_open failed */
    size_t n = strlen(m);
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_); memcpy(r.ptr, m, n); return r;
}
static inline int64_t vow_db_last_id(int64_t h, VOW_LOCP) {
    vow_db_get(h, vf_, vl_); return vow_pgs[h] ? vow_pg_last_id(h) : sqlite3_last_insert_rowid(vow_dbs[h]);
}
static inline int64_t vow_db_changes(int64_t h, VOW_LOCP) {
    vow_db_get(h, vf_, vl_); return vow_pgs[h] ? vow_pg_changes[h] : sqlite3_changes(vow_dbs[h]);
}
#endif


/* ---------- AI models: vow_ai_data.h (pure, pages too) and vow_ai.h (the calls) ---------- */
#define vow_lit(s) ((VS_u8){ (uint8_t *)(s), (int64_t)(sizeof(s) - 1) })
typedef struct { char *p; size_t n, cap; } VowMB;
static void vmb_put(VowMB *b, const void *s, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2; b->p = (char *)realloc(b->p, b->cap); }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void vmb_str(VowMB *b, const char *s) { vmb_put(b, s, strlen(s)); }
static void vmb_json(VowMB *b, const uint8_t *s, int64_t n) {
    vmb_put(b, "\"", 1);
    for (int64_t i = 0; i < n; i++) {
        uint8_t c = s[i]; char e[8];
        if (c == '"') vmb_put(b, "\\\"", 2); else if (c == '\\') vmb_put(b, "\\\\", 2);
        else if (c == '\n') vmb_put(b, "\\n", 2); else if (c == '\r') vmb_put(b, "\\r", 2);
        else if (c == '\t') vmb_put(b, "\\t", 2);
        else if (c < 0x20) { snprintf(e, sizeof e, "\\u%04x", c); vmb_put(b, e, 6); }
        else if (c < 0x80) vmb_put(b, &c, 1);
        else { int k = vow_utf8_char(s + i, n - i);
               if (k) { vmb_put(b, s + i, k); i += k - 1; } else vmb_put(b, "\xEF\xBF\xBD", 3); }
    }
    vmb_put(b, "\"", 1);
}
#include "vow_ai_data.h"
#ifndef VOW_WASM   /* Model: a page cannot block on a model call */
#include "vow_http.h"
#include "vow_ai.h"
#include "vow_classify.h"



#endif

/* ---------- HTTP server helpers: no more hand-rolled requests ---------- */
#ifndef VOW_WASM
static VS_u8 vow_http_read(VowArena *a, int64_t fd, VOW_LOCP) {
    size_t cap = 8192, len = 0;
    char *buf = (char *)vow_arena_alloc(a, (int64_t)cap, 1, vf_, vl_);
    size_t hdr = 0; int64_t clen = -1;
    for (;;) {
        if (hdr == 0) {                              /* find end of headers */
            for (size_t i = 0; i + 3 < len; i++) {
                if (buf[i] == '\r' && buf[i+1] == '\n' && buf[i+2] == '\r' && buf[i+3] == '\n') {
                    hdr = i + 4;
                    char cl[32]; size_t k = 0; bool got = false;
                    for (size_t j = 0; j + 15 < hdr; j++) {
                        if (strncasecmp(buf + j, "Content-Length:", 15) == 0) {
                            size_t s2 = j + 15;
                            while (s2 < hdr && (buf[s2] == ' ' || buf[s2] == '\t')) s2++;
                            while (s2 < hdr && buf[s2] >= '0' && buf[s2] <= '9' && k < sizeof cl - 1) cl[k++] = buf[s2++];
                            cl[k] = 0; got = true; break;
                        }
                    }
                    if (got) clen = (int64_t)strtoll(cl, NULL, 10);
                    else clen = 0;
                }
            }
        }
        if (hdr && (int64_t)(len - hdr) >= clen) break;
        if (len + 1 >= cap) {
            char *nb = (char *)vow_arena_alloc(a, (int64_t)(cap * 2), 1, vf_, vl_);
            memcpy(nb, buf, len); buf = nb; cap *= 2;
        }
        ssize_t n = recv((int)fd, buf + len, cap - len - 1, 0);
        if (n <= 0) break;
        len += (size_t)n;
        buf[len] = 0;
    }
    VS_u8 r = { (uint8_t *)buf, (int64_t)len };
    return r;
}
#endif
static VS_u8 vow_http_method(VowArena *a, VS_u8 r, VOW_LOCP) {
    size_t e = 0; while (e < (size_t)r.len && r.ptr[e] != ' ') e++;
    VS_u8 o = vow_str_new(a, (int64_t)e, vf_, vl_); if (e) memcpy(o.ptr, r.ptr, e); return o;
}
static VS_u8 vow_http_path(VowArena *a, VS_u8 r, VOW_LOCP) {
    size_t s2 = 0; while (s2 < (size_t)r.len && r.ptr[s2] != ' ') s2++;
    while (s2 < (size_t)r.len && r.ptr[s2] == ' ') s2++;
    size_t e = s2; while (e < (size_t)r.len && r.ptr[e] != ' ') e++;
    VS_u8 o = vow_str_new(a, (int64_t)(e - s2), vf_, vl_); if (e > s2) memcpy(o.ptr, r.ptr + s2, e - s2); return o;
}
static VS_u8 vow_http_header(VowArena *a, VS_u8 r, VS_u8 name, VOW_LOCP) {
    size_t nl = (size_t)name.len;
    for (size_t i = 0; i + 4 < (size_t)r.len; i++) {
        if (r.ptr[i] == '\r' && r.ptr[i+1] == '\n') {
            if (strncasecmp((const char *)r.ptr + i + 2, (const char *)name.ptr, nl) == 0
                && r.ptr[i + 2 + nl] == ':') {
                size_t s2 = i + 3 + nl;
                while (s2 < (size_t)r.len && (r.ptr[s2] == ' ' || r.ptr[s2] == '\t')) s2++;
                size_t e = s2;
                while (e + 1 < (size_t)r.len && !(r.ptr[e] == '\r' && r.ptr[e+1] == '\n')) e++;
                { VS_u8 o = vow_str_new(a, (int64_t)(e - s2), vf_, vl_); if (e > s2) memcpy(o.ptr, r.ptr + s2, e - s2); return o; }
            }
            if (r.ptr[i+2] == '\r' && r.ptr[i+3] == '\n') break;   /* end of headers */
        }
    }
    VS_u8 empty = { (uint8_t *)"", 0 };
    return empty;
}
static VS_u8 vow_http_body(VowArena *a, VS_u8 r, VOW_LOCP) {
    for (size_t i = 0; i + 3 < (size_t)r.len; i++) {
        if (r.ptr[i] == '\r' && r.ptr[i+1] == '\n' && r.ptr[i+2] == '\r' && r.ptr[i+3] == '\n') {
            size_t s2 = i + 4;
            size_t l = (size_t)r.len > s2 ? (size_t)r.len - s2 : 0;
            { VS_u8 o = vow_str_new(a, (int64_t)l, vf_, vl_); if (l) memcpy(o.ptr, r.ptr + s2, l); return o; }
        }
    }
    return vow_str_new(a, 0, vf_, vl_);
}
#ifndef VOW_WASM
static void vow_http_send_all(int64_t fd, const char *p, size_t left) {
    size_t off = 0;
    while (left > 0) { ssize_t w = send((int)fd, p + off, (int)left, 0); if (w <= 0) break; off += (size_t)w; left -= (size_t)w; }
}
static const char *vow_http_reason(int64_t s) {
    switch (s) {
    case 200: return "OK"; case 201: return "Created"; case 202: return "Accepted"; case 204: return "No Content";
    case 301: return "Moved Permanently"; case 302: return "Found"; case 303: return "See Other"; case 304: return "Not Modified";
    case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden"; case 404: return "Not Found";
    case 405: return "Method Not Allowed"; case 408: return "Request Timeout"; case 409: return "Conflict";
    case 410: return "Gone"; case 412: return "Precondition Failed"; case 413: return "Content Too Large";
    case 414: return "URI Too Long"; case 415: return "Unsupported Media Type"; case 431: return "Request Header Fields Too Large";
    case 307: return "Temporary Redirect"; case 308: return "Permanent Redirect"; case 206: return "Partial Content";
    case 501: return "Not Implemented"; case 504: return "Gateway Timeout"; case 505: return "HTTP Version Not Supported";
    case 422: return "Unprocessable Content"; case 429: return "Too Many Requests";
    case 500: return "Internal Server Error"; case 502: return "Bad Gateway"; case 503: return "Service Unavailable";
    default: return s < 400 ? "OK" : s < 500 ? "Client Error" : "Server Error";
    }
}
static void vow_http_reply_as(int64_t fd, int64_t status, const char *ctype, VS_u8 body) {
    char hdr[240];
    int n = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %lld %s\r\nContent-Type: %s\r\nContent-Length: %lld\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        (long long)status, vow_http_reason(status), ctype, (long long)body.len);
    vow_http_send_all(fd, hdr, (size_t)n);
    vow_http_send_all(fd, (const char *)body.ptr, (size_t)body.len);
}
static void vow_http_reply(int64_t fd, int64_t status, VS_u8 body, VOW_LOCP) {
    vow_http_reply_as(fd, status, "text/plain; charset=utf-8", body);
}
static void vow_http_reply_json(int64_t fd, int64_t status, VS_u8 body, VOW_LOCP) {
    vow_http_reply_as(fd, status, "application/json", body);
}
static void vow_http_reply_html(int64_t fd, int64_t status, VS_u8 body, VOW_LOCP) {
    vow_http_reply_as(fd, status, "text/html; charset=utf-8", body);
}
#endif
static int64_t vow_days_from_civil(int64_t y, int64_t m, int64_t d) {   /* H. Hinnant's algorithm */
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
/* seconds since 1970 as "YYYY-MM-DD" (date_only) or "YYYY-MM-DD HH:MM" (H. Hinnant's civil_from_days) */
static void vow_civil_text(int64_t secs, bool date_only, char out[24]) {
    int64_t z = (secs >= 0 ? secs : secs - 86399) / 86400, s = secs - z * 86400;
    z += 719468; int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp + (mp < 10 ? 3 : -9), y = yoe + era * 400 + (m <= 2);
    if (date_only) snprintf(out, 24, "%04lld-%02lld-%02lld", (long long)y, (long long)m, (long long)d);
    else snprintf(out, 24, "%04lld-%02lld-%02lld %02lld:%02lld", (long long)y, (long long)m, (long long)d, (long long)(s / 3600), (long long)(s / 60 % 60));
}
#include "vow_serve.h"
#ifndef VOW_WASM
#include "vow_jobs.h"
#include "vow_mcp.h"
#include "vow_desktop.h"
#include "vow_pim.h"
#include "vow_control.h"
#include "vow_schedule.h"
#include "vow_overlay.h"
#include "vow_voice.h"
#include "vow_live.h"
#include "vow_media.h"
#include "vow_presence.h"
#endif

/* ---------- time and dates (UTC): plain calendar maths, the same on every platform ---------- */
static VS_u8 vow_date_from_days(VowArena *a, int64_t days, VOW_LOCP) {
    char b[24]; vow_civil_text(days * 86400, true, b);
    int n = (int)strlen(b); VS_u8 o = vow_str_new(a, n, vf_, vl_); memcpy(o.ptr, b, (size_t)n); return o;
}
/* ---------- devices: Camera. Only an app (vowc build --app, macOS for now) has one; elsewhere start says false ---------- */
#if defined(VOW_APP)
bool vow_app_camera_start(int64_t width, int64_t height);
void vow_app_camera_stop(void);
#endif
static bool vow_camera_start(int64_t width, int64_t height, VOW_LOCP) {
    if (width < 1 || height < 1 || width > 7680 || height > 4320) vow_panic("camera_start: width and height must be between 1x1 and 7680x4320", vf_, vl_);
#if defined(VOW_APP)
    return vow_app_camera_start(width, height);
#else
    return false;
#endif
}
static void vow_camera_stop(VOW_LOCP) {
    (void)vf_; (void)vl_;
#if defined(VOW_APP)
    vow_app_camera_stop();
#endif
}
static void vow_sleep_ms(int64_t ms, VOW_LOCP) {
    if (ms < 0 || ms > 86400000) vow_panic("sleep_ms: wait between 0 and 86400000 ms (a day)", vf_, vl_);
#if defined(VOW_WASM)
    vow_panic("sleep_ms: a page cannot pause; it would freeze the page", vf_, vl_);
#elif defined(_WIN32)
    vow_flush(); Sleep((DWORD)ms);
#else
    vow_flush(); struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L }; while (nanosleep(&t, &t) != 0) {}
#endif
}
static VS_u8 vow_today_utc(VowArena *a, VOW_LOCP) {
    int64_t t = (int64_t)time(NULL);
    return vow_date_from_days(a, (t >= 0 ? t : t - 86399) / 86400, vf_, vl_);
}
static VS_u8 vow_now_utc(VowArena *a, VOW_LOCP) {      /* "2026-12-14 09:05:31" */
    int64_t t = (int64_t)time(NULL), s = ((t % 86400) + 86400) % 86400;
    VS_u8 d = vow_today_utc(a, vf_, vl_), out = vow_str_new(a, 19, vf_, vl_);
    memcpy(out.ptr, d.ptr, 10);
    char hms[16];
    snprintf(hms, sizeof hms, " %02d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    memcpy(out.ptr + 10, hms, 9);
    return out;
}
/* ---------- local time: this machine's zone, with its rules for that date (daylight saving included) ---------- */
typedef struct { int y, mo, d, h, mi, se; } VowClock;
static VS_u8 vow_clock_text(VowArena *a, VowClock c, int64_t len, VOW_LOCP) {   /* len 16 or 19: with seconds or not */
    char b[32]; snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", c.y, c.mo, c.d, c.h, c.mi, c.se);
    VS_u8 r = vow_str_new(a, len, vf_, vl_); memcpy(r.ptr, b, (size_t)len); return r;
}
/* "YYYY-MM-DD HH:MM" with seconds optional; its length (16 or 19), 10 for a date alone, 0 if it is neither */
static int64_t vow_clock_read(VS_u8 t, VowClock *c) {
    memset(c, 0, sizeof *c);
    if (t.len != 10 && t.len != 16 && t.len != 19) return 0;
    static const char pat[] = "dddd-dd-dd dd:dd:dd";
    int v[6] = {0}, k = 0;
    for (int64_t i = 0; i < t.len; i++) {
        if (pat[i] == 'd') { if (t.ptr[i] < '0' || t.ptr[i] > '9') return 0; v[k] = v[k] * 10 + (t.ptr[i] - '0'); }
        else if (t.ptr[i] != (uint8_t)pat[i]) return 0;
        else k++;
    }
    c->y = v[0]; c->mo = v[1]; c->d = v[2]; c->h = v[3]; c->mi = v[4]; c->se = v[5];
    if (c->y < 1970 || c->y > 9999 || c->mo < 1 || c->mo > 12 || c->d < 1 || c->d > 31 || c->h > 23 || c->mi > 59 || c->se > 59) return 0;
    return t.len;
}
static int64_t vow_clock_secs(VowClock c) { return vow_days_from_civil(c.y, c.mo, c.d) * 86400 + c.h * 3600 + c.mi * 60 + c.se; }
#if defined(VOW_WASM)
static VowClock vow_clock_at(int64_t secs) {           /* seconds since 1970 back to a clock */
    char b[24]; vow_civil_text(secs, false, b);
    VS_u8 t = { (uint8_t *)b, 16 }; VowClock c; vow_clock_read(t, &c);
    c.se = (int)(((secs % 60) + 60) % 60);
    return c;
}
static int64_t vow_tz_off(int64_t secs) { return (int64_t)vow_js_tz_offset((double)secs); }
#elif defined(_WIN32)
static VowClock vow_clock_sys(SYSTEMTIME s) { VowClock c = { s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond }; return c; }
static SYSTEMTIME vow_sys_clock(VowClock c) {
    SYSTEMTIME s; memset(&s, 0, sizeof s);
    s.wYear = (WORD)c.y; s.wMonth = (WORD)c.mo; s.wDay = (WORD)c.d; s.wHour = (WORD)c.h; s.wMinute = (WORD)c.mi; s.wSecond = (WORD)c.se;
    return s;
}
#else
static VowClock vow_clock_tm(const struct tm *t) { VowClock c = { t->tm_year + 1900, t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec }; return c; }
#endif
static VS_u8 vow_now_local(VowArena *a, VOW_LOCP) {    /* "2026-12-14 09:05:31", this machine's zone */
#if defined(VOW_WASM)
    int64_t now = (int64_t)time(NULL);
    return vow_clock_text(a, vow_clock_at(now + vow_tz_off(now)), 19, vf_, vl_);
#elif defined(_WIN32)
    SYSTEMTIME s; GetLocalTime(&s);
    return vow_clock_text(a, vow_clock_sys(s), 19, vf_, vl_);
#else
    time_t now = time(NULL); struct tm t;
    if (!localtime_r(&now, &t)) return vow_now_utc(a, vf_, vl_);
    return vow_clock_text(a, vow_clock_tm(&t), 19, vf_, vl_);
#endif
}
/* local_time("2026-07-01 08:00") is that UTC moment on this machine's clock; utc_time is the reverse. A local time
   that a clock change skips or repeats gets the system's usual answer (mktime with tm_isdst = -1; on Windows,
   TzSpecificLocalTimeToSystemTimeEx). Same shape back; a date alone comes back unchanged. */
static VS_u8 vow_zone_convert(VowArena *a, VS_u8 t, bool to_local, const char *fn, VOW_LOCP) {
    VowClock c; int64_t len = vow_clock_read(t, &c);
    if (!len) {
        char m[200]; snprintf(m, sizeof m, "%s: give a time as \"YYYY-MM-DD HH:MM\" (seconds optional) or a date \"YYYY-MM-DD\"", fn);
        vow_panic(m, vf_, vl_);
    }
    if (len == 10) { VS_u8 r = vow_str_new(a, 10, vf_, vl_); memcpy(r.ptr, t.ptr, 10); return r; }
    VowClock out = c; bool ok = false;
#if defined(VOW_WASM)                                   /* the page's zone, from the browser */
    int64_t secs = vow_clock_secs(c);
    out = vow_clock_at(to_local ? secs + vow_tz_off(secs) : secs - vow_tz_off(secs - vow_tz_off(secs)));
    ok = true;
#elif defined(_WIN32)
    DYNAMIC_TIME_ZONE_INFORMATION z; SYSTEMTIME in = vow_sys_clock(c), got;
    if (GetDynamicTimeZoneInformation(&z) != TIME_ZONE_ID_INVALID)
        ok = to_local ? SystemTimeToTzSpecificLocalTimeEx(&z, &in, &got) : TzSpecificLocalTimeToSystemTimeEx(&z, &in, &got);
    if (ok) out = vow_clock_sys(got);
#else
    struct tm tm; memset(&tm, 0, sizeof tm);
    if (to_local) {
        time_t secs = (time_t)vow_clock_secs(c);
        ok = localtime_r(&secs, &tm) != NULL;
    } else {
        tm.tm_year = c.y - 1900; tm.tm_mon = c.mo - 1; tm.tm_mday = c.d; tm.tm_hour = c.h; tm.tm_min = c.mi; tm.tm_sec = c.se;
        tm.tm_isdst = -1;
        time_t secs = mktime(&tm);
        ok = secs != (time_t)-1 && gmtime_r(&secs, &tm) != NULL;
    }
    if (ok) out = vow_clock_tm(&tm);
#endif
    if (!ok) { char m[200]; snprintf(m, sizeof m, "%s: this system could not convert %.*s", fn, (int)t.len, (const char *)t.ptr); vow_panic(m, vf_, vl_); }
    if (len == 16) out.se = 0;
    return vow_clock_text(a, out, len, vf_, vl_);
}
static VS_u8 vow_local_time(VowArena *a, VS_u8 utc, VOW_LOCP) { return vow_zone_convert(a, utc, true, "local_time", vf_, vl_); }
static VS_u8 vow_utc_time(VowArena *a, VS_u8 local, VOW_LOCP) { return vow_zone_convert(a, local, false, "utc_time", vf_, vl_); }
/* YYYY-MM-DD with a day that month has (leap years too): 2026-02-30 is not a date */
static bool vow_date_parse(VS_u8 s, int64_t v[3]) {
    v[0] = v[1] = v[2] = 0;
    int64_t k = 0;
    if (s.len != 10 || s.ptr[4] != '-' || s.ptr[7] != '-') return false;
    for (int64_t i = 0; i < 10; i++) {
        if (i == 4 || i == 7) { k++; continue; }
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        v[k] = v[k] * 10 + (s.ptr[i] - '0');
    }
    static const int64_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (v[1] < 1 || v[1] > 12 || v[2] < 1) return false;
    bool leap = (v[0] % 4 == 0 && v[0] % 100 != 0) || v[0] % 400 == 0;
    return v[2] <= days[v[1] - 1] + (v[1] == 2 && leap);
}
/* ---------- paths: pure text, the same on every system; '/' and '\\' both separate, a join writes '/' ---------- */
static inline bool vow_path_sep(uint8_t c) { return c == '/' || c == '\\'; }
static inline bool vow_path_abs(VS_u8 p) {
    return (p.len > 0 && vow_path_sep(p.ptr[0])) ||
           (p.len > 2 && isalpha(p.ptr[0]) && p.ptr[1] == ':' && vow_path_sep(p.ptr[2]));   /* C:\ or C:/ */
}
static inline int64_t vow_path_root(VS_u8 p) {          /* length of the root: "/" 1, "C:/" 3, none 0 */
    if (p.len > 2 && isalpha(p.ptr[0]) && p.ptr[1] == ':' && vow_path_sep(p.ptr[2])) return 3;
    return p.len > 0 && vow_path_sep(p.ptr[0]) ? 1 : 0;
}
static inline VS_u8 vow_path_trail(VS_u8 p) {           /* without trailing separators, keeping the root */
    int64_t r = vow_path_root(p);
    while (p.len > r && vow_path_sep(p.ptr[p.len - 1])) p.len--;
    return p;
}
static VS_u8 vow_path_join(VowArena *a, VS_u8 x, VS_u8 y, VOW_LOCP) {
    if (x.len == 0 || vow_path_abs(y)) return y;
    if (y.len == 0) return x;
    bool sep = vow_path_sep(x.ptr[x.len - 1]);
    VS_u8 r = vow_str_new(a, x.len + y.len + (sep ? 0 : 1), vf_, vl_);
    memcpy(r.ptr, x.ptr, (size_t)x.len);
    if (!sep) r.ptr[x.len] = '/';
    memcpy(r.ptr + x.len + (sep ? 0 : 1), y.ptr, (size_t)y.len);
    return r;
}
static VS_u8 vow_path_name(VS_u8 p, VOW_LOCP) {
    (void)vf_; (void)vl_;
    p = vow_path_trail(p);
    int64_t r = vow_path_root(p), i = p.len;
    if (p.len == r) return (VS_u8){ p.ptr, 0 };
    while (i > r && !vow_path_sep(p.ptr[i - 1])) i--;
    return (VS_u8){ p.ptr + i, p.len - i };
}
static VS_u8 vow_path_dir(VS_u8 p, VOW_LOCP) {
    (void)vf_; (void)vl_;
    p = vow_path_trail(p);
    int64_t r = vow_path_root(p), i = p.len;
    if (p.len == r) return p;                            /* the root's folder is the root */
    while (i > r && !vow_path_sep(p.ptr[i - 1])) i--;
    VS_u8 d = { p.ptr, i };
    return vow_path_trail(d);
}
static VS_u8 vow_path_ext(VS_u8 p, VOW_LOCP) {
    VS_u8 n = vow_path_name(p, vf_, vl_);
    for (int64_t i = n.len - 1; i > 0; i--)
        if (n.ptr[i] == '.') return (VS_u8){ n.ptr + i, n.len - i };
    return (VS_u8){ n.ptr, 0 };
}
static bool vow_date_valid(VS_u8 s, VOW_LOCP) { (void)vf_; (void)vl_; int64_t v[3]; return vow_date_parse(s, v); }
static int64_t vow_date_days(VS_u8 s, VOW_LOCP) {
    int64_t v[3];
    if (!vow_date_parse(s, v)) {
        char m[160];
        snprintf(m, sizeof m, "invalid date \"%.*s\": want YYYY-MM-DD with a day that month has; check it first with date_valid",
                 (int)(s.len < 40 ? s.len : 40), (const char *)s.ptr);
        vow_panic(m, vf_, vl_);
    }
    return vow_days_from_civil(v[0], v[1], v[2]);
}
static VS_u8 vow_date_add_days(VowArena *a, VS_u8 s, int64_t n, VOW_LOCP) {
    return vow_date_from_days(a, vow_date_days(s, vf_, vl_) + n, vf_, vl_);
}
static int64_t vow_date_weekday(VS_u8 s, VOW_LOCP) {
    int64_t w = (vow_date_days(s, vf_, vl_) + 4) % 7;   /* 0 = Sunday */
    return w < 0 ? w + 7 : w;
}

/* ---------- one line from stdin, "" at end of input (always the end, in a page) ---------- */
static bool vow_stdin_ended = false;
static inline bool vow_stdin_eof(VOW_LOCP) { (void)vf_; (void)vl_; return vow_stdin_ended; }
static VS_u8 vow_stdin_line(VowArena *a, VOW_LOCP) {
    if (vow_mcp_on) vow_panic("an MCP tool cannot read standard input: it carries the MCP messages; take the value as a parameter", vf_, vl_);
    vow_flush();      /* whatever was printed must reach the other side before we wait for its answer */
    char *ln = NULL; size_t cap = 0;
    ssize_t r = vow_getline(&ln, &cap, stdin);
    if (r < 0) { free(ln); vow_stdin_ended = true; VS_u8 e = { (uint8_t *)"", 0 }; return e; }
    if (r > 0 && ln[r - 1] == '\n') r--;
    VS_u8 out = vow_str_new(a, r, vf_, vl_);
    if (r) memcpy(out.ptr, ln, (size_t)r);
    free(ln);
    return out;
}
#endif
