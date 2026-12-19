/* Secrets: secret("STRIPE_KEY", "api.stripe.com") reads the environment variable once, takes it out of the
 * environment (so env() and child processes no longer see it) and returns a stand-in such as
 * "[secret STRIPE_KEY 3f9a0c1d]". The program builds headers, URLs and bodies with the stand-in like any text.
 * Only the HTTP and database layers put the real value in, at the moment of sending, and only for a request to
 * the secret's own host; a stand-in on its way anywhere else stops the program. Printing, logging, files,
 * other programs and model calls only ever see the stand-in, so no code path can reveal the value.
 * hmac_sha256 and secure_equal also read through stand-ins, since their results do not reveal the key.
 * The tag is random per run, so text from outside cannot name a secret.
 */
#define VOW_SECRET_MAX 64
typedef struct { char name[64], host[256], mark[96]; uint8_t *val; size_t len; } VowSecret;
static VowSecret vow_secrets[VOW_SECRET_MAX];
static int vow_nsecrets;
static char vow_secret_tag[9];
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP);

static bool vow_secret_name_ok(VS_u8 s) {
    if (s.len < 1 || s.len > 63) return false;
    for (int64_t i = 0; i < s.len; i++) { uint8_t c = s.ptr[i]; if (!(isupper(c) || isdigit(c) || c == '_')) return false; }
    return true;
}
static bool vow_secret_host_ok(VS_u8 s) {
    if (s.len > 255) return false;
    for (int64_t i = 0; i < s.len; i++) { uint8_t c = s.ptr[i]; if (!(isalnum(c) || c == '.' || c == '-' || c == ':')) return false; }
    return true;
}
/* ---- the OS keychain: an item with service "vow" and the secret's name as its account ----
   macOS: the login keychain, through /usr/bin/security (so a rebuilt program never asks again for access);
   Linux: the Secret Service (GNOME Keyring, KWallet), through secret-tool; Windows: the Credential Manager.
   The value goes in on a pipe, never on a command line. secret() and has_secret() look here when the
   environment has no such variable, so a key typed into an app once works in every later run. */
#ifndef VOW_WASM
#ifndef _WIN32
#include <signal.h>
#include <fcntl.h>
#include <termios.h>
#endif
#ifdef _WIN32
#include <wincred.h>
static char *vow_kc_get(const char *n, size_t *len) {
    char t[80]; snprintf(t, sizeof t, "vow:%s", n);
    PCREDENTIALA c = NULL;
    if (!CredReadA(t, CRED_TYPE_GENERIC, 0, &c)) return NULL;
    char *v = (char *)malloc((size_t)c->CredentialBlobSize + 1);
    if (v) { memcpy(v, c->CredentialBlob, c->CredentialBlobSize); v[c->CredentialBlobSize] = 0; *len = c->CredentialBlobSize; }
    SecureZeroMemory(c->CredentialBlob, c->CredentialBlobSize); CredFree(c);
    return v;
}
static bool vow_kc_put(const char *n, const uint8_t *v, size_t len) {
    char t[80]; snprintf(t, sizeof t, "vow:%s", n);
    CREDENTIALA c; memset(&c, 0, sizeof c);
    c.Type = CRED_TYPE_GENERIC; c.TargetName = t; c.UserName = (LPSTR)"vow";
    c.CredentialBlob = (LPBYTE)v; c.CredentialBlobSize = (DWORD)len; c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteA(&c, 0) != 0;
}
static bool vow_kc_del(const char *n) {
    char t[80]; snprintf(t, sizeof t, "vow:%s", n);
    return CredDeleteA(t, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
}
#elif defined(VOW_IOS)
/* iOS runs no commands: the app's own keychain through the Security framework (kept per app, this device only) */
#include <Security/Security.h>
static CFMutableDictionaryRef vow_kc_query(const char *n) {
    CFMutableDictionaryRef q = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef acct = CFStringCreateWithCString(NULL, n, kCFStringEncodingUTF8);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, CFSTR("vow"));
    CFDictionarySetValue(q, kSecAttrAccount, acct);
    CFRelease(acct);
    return q;
}
static char *vow_kc_get(const char *n, size_t *len) {
    CFMutableDictionaryRef q = vow_kc_query(n);
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(q, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef got = NULL;
    OSStatus st = SecItemCopyMatching(q, &got);
    CFRelease(q);
    if (st != errSecSuccess || !got) return NULL;
    CFIndex k = CFDataGetLength((CFDataRef)got);
    char *v = k > 0 ? (char *)malloc((size_t)k + 1) : NULL;
    if (v) { memcpy(v, CFDataGetBytePtr((CFDataRef)got), (size_t)k); v[k] = 0; *len = (size_t)k; }
    CFRelease(got);
    return v;
}
static bool vow_kc_put(const char *n, const uint8_t *v, size_t len) {
    CFMutableDictionaryRef q = vow_kc_query(n);
    SecItemDelete(q);
    CFDataRef d = CFDataCreate(NULL, v, (CFIndex)len);
    CFDictionarySetValue(q, kSecValueData, d);
    CFDictionarySetValue(q, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
    OSStatus st = SecItemAdd(q, NULL);
    CFRelease(d); CFRelease(q);
    return st == errSecSuccess;
}
static bool vow_kc_del(const char *n) {
    CFMutableDictionaryRef q = vow_kc_query(n);
    OSStatus st = SecItemDelete(q);
    CFRelease(q);
    return st == errSecSuccess || st == errSecItemNotFound;
}
#else
#ifdef __APPLE__
#define VOW_KC_GET "/usr/bin/security find-generic-password -s vow -a %s -w 2>/dev/null"
#define VOW_KC_PUT "/usr/bin/security -i >/dev/null 2>&1"
#define VOW_KC_DEL "/usr/bin/security delete-generic-password -s vow -a %s >/dev/null 2>&1"
#else
#define VOW_KC_GET "secret-tool lookup service vow account %s 2>/dev/null"
#define VOW_KC_PUT "secret-tool store --label='Vow %s' service vow account %s >/dev/null 2>&1"
#define VOW_KC_DEL "secret-tool clear service vow account %s >/dev/null 2>&1"
#endif
static char *vow_kc_get(const char *n, size_t *len) {
    char cmd[200]; snprintf(cmd, sizeof cmd, VOW_KC_GET, n);
    FILE *f = popen(cmd, "r"); if (!f) return NULL;
    size_t cap = 256, k = 0; char *v = (char *)malloc(cap); size_t got;
    while (v && (got = fread(v + k, 1, cap - k - 1, f)) > 0) { k += got; if (k + 1 == cap) { char *w = (char *)realloc(v, cap *= 2); if (!w) { free(v); v = NULL; } else v = w; } }
    int st = pclose(f);
    if (!v) return NULL;
    while (k && (v[k - 1] == '\n' || v[k - 1] == '\r')) k--;
    v[k] = 0;
    if (st != 0 || k == 0) { volatile char *z = v; for (size_t i = 0; i < k; i++) z[i] = 0; free(v); return NULL; }
    *len = k; return v;
}
static bool vow_kc_put(const char *n, const uint8_t *v, size_t len) {
    for (size_t i = 0; i < len; i++) if (v[i] < 0x20 || v[i] > 0x7e || v[i] == '"' || v[i] == '\\') return false;   /* keys and tokens are plain text */
    char cmd[200];
#ifdef __APPLE__
    snprintf(cmd, sizeof cmd, "%s", VOW_KC_PUT);
#else
    snprintf(cmd, sizeof cmd, VOW_KC_PUT, n, n);
#endif
#ifndef _WIN32
    void (*was)(int) = signal(SIGPIPE, SIG_IGN);   /* a helper that cannot start must not end this program */
#endif
    FILE *f = popen(cmd, "w");
    if (!f) {
#ifndef _WIN32
        signal(SIGPIPE, was);
#endif
        return false;
    }
#ifdef __APPLE__
    fprintf(f, "add-generic-password -U -s vow -a %s -l \"Vow %s\" -w \"%.*s\"\n", n, n, (int)len, (const char *)v);
#else
    fwrite(v, 1, len, f);
#endif
    pclose(f);
#ifndef _WIN32
    signal(SIGPIPE, was);
#endif
    size_t gl = 0; char *back = vow_kc_get(n, &gl);                 /* stored only if it reads back the same */
    bool ok = back && gl == len && !memcmp(back, v, len);
    if (back) { volatile char *z = back; for (size_t i = 0; i < gl; i++) z[i] = 0; free(back); }
    return ok;
}
static bool vow_kc_del(const char *n) {
    char cmd[200]; snprintf(cmd, sizeof cmd, VOW_KC_DEL, n);
    int st = system(cmd); (void)st;
    size_t gl = 0; char *back = vow_kc_get(n, &gl);
    if (back) { free(back); return false; }
    return true;
}
#endif
#endif

static int vow_secret_find(VS_u8 name) {
    for (int i = 0; i < vow_nsecrets; i++) if (strlen(vow_secrets[i].name) == (size_t)name.len && !memcmp(vow_secrets[i].name, name.ptr, (size_t)name.len)) return i;
    return -1;
}
static bool vow_has_secret(VS_u8 name, VOW_LOCP) {
    (void)vf_; (void)vl_;
    if (!vow_secret_name_ok(name)) return false;
    int k = vow_secret_find(name);
    if (k >= 0 && vow_secrets[k].len) return true;
#ifdef VOW_WASM
    return false;
#else
    char n[64]; memcpy(n, name.ptr, (size_t)name.len); n[name.len] = 0;
    const char *v = getenv(n); if (v && *v) return true;
    size_t kl = 0; char *kv = vow_kc_get(n, &kl);
    if (!kv) return false;
    volatile char *z = kv; for (size_t i = 0; i < kl; i++) z[i] = 0; free(kv);
    return true;
#endif
}
/* the stand-in for an environment variable that may only be sent to host ("" : only for hmac_sha256 and secure_equal) */
static VS_u8 vow_secret(VowArena *a, VS_u8 name, VS_u8 host, VOW_LOCP) {
    if (!vow_secret_name_ok(name)) vow_panic("secret: the name is an environment variable like STRIPE_KEY (A-Z, 0-9 and _)", vf_, vl_);
    if (!vow_secret_host_ok(host)) vow_panic("secret: the host is a name like api.stripe.com, or \"\" for a key used only in hmac_sha256 and secure_equal", vf_, vl_);
    int k = vow_secret_find(name);
    if (k < 0) {
#ifdef VOW_WASM
        vow_panic("secret: a page has no secrets; anything in it is visible to the user", vf_, vl_);
#else
        char n[64]; memcpy(n, name.ptr, (size_t)name.len); n[name.len] = 0;
        const char *v = getenv(n); char *kv = NULL; size_t kl = 0;
        char m[200];
        if (!v || !*v) v = kv = vow_kc_get(n, &kl);
        if (!v) { snprintf(m, sizeof m, "secret: %s is not set; set it in the environment or the keychain (check with has_secret)", n); vow_panic(m, vf_, vl_); }
        if (vow_nsecrets == VOW_SECRET_MAX) vow_panic("secret: more than 64 secrets", vf_, vl_);
        if (!vow_secret_tag[0]) { uint8_t r[4]; vow_os_random(r, 4, vf_, vl_); snprintf(vow_secret_tag, sizeof vow_secret_tag, "%02x%02x%02x%02x", r[0], r[1], r[2], r[3]); }
        VowSecret *s = &vow_secrets[vow_nsecrets];
        snprintf(s->name, sizeof s->name, "%s", n);
        memcpy(s->host, host.ptr, (size_t)host.len); s->host[host.len] = 0;
        for (char *c = s->host; *c; c++) *c = (char)tolower((unsigned char)*c);
        snprintf(s->mark, sizeof s->mark, "[secret %s %s]", n, vow_secret_tag);
        s->len = strlen(v); s->val = (uint8_t *)malloc(s->len + 1); memcpy(s->val, v, s->len + 1);
        if (kv) { volatile char *z = kv; for (size_t i = 0; i < kl; i++) z[i] = 0; free(kv); }
#ifdef _WIN32
        { char e[80]; snprintf(e, sizeof e, "%s=", n); _putenv(e); }
#else
        unsetenv(n);
#endif
        k = vow_nsecrets++;
#endif
    } else if (strlen(vow_secrets[k].host) != (size_t)host.len || strncasecmp(vow_secrets[k].host, (const char *)host.ptr, (size_t)host.len)) {
        char m[400]; snprintf(m, sizeof m, "secret: %s is already bound to host \"%s\"; one secret goes to one host", vow_secrets[k].name, vow_secrets[k].host);
        vow_panic(m, vf_, vl_);
    }
    if (!vow_secrets[k].len) {
        char m[200]; snprintf(m, sizeof m, "secret: %s was taken out of the keychain; set it again (check with has_secret)", vow_secrets[k].name);
        vow_panic(m, vf_, vl_);
    }
    size_t ml = strlen(vow_secrets[k].mark);
    VS_u8 r = vow_str_new(a, (int64_t)ml, vf_, vl_); memcpy(r.ptr, vow_secrets[k].mark, ml);
    return r;
}

/* the value of a secret already read by name, for the runtime's own use (the model API key); NULL if none */
static const char *vow_secret_value(const char *name) {
    for (int i = 0; i < vow_nsecrets; i++) if (!strcmp(vow_secrets[i].name, name)) return vow_secrets[i].len ? (const char *)vow_secrets[i].val : NULL;
    return NULL;
}
/* keychain_set: store a value (an API key typed into an app) under name; a secret already read takes the new value */
static bool vow_keychain_set(VS_u8 name, VS_u8 value, VOW_LOCP) {
    if (!vow_secret_name_ok(name)) vow_panic("keychain_set: the name is like OPENAI_API_KEY (A-Z, 0-9 and _)", vf_, vl_);
#ifdef VOW_WASM
    (void)value; return false;
#else
    if (value.len == 0 || value.len > 4096) return false;
    char n[64]; memcpy(n, name.ptr, (size_t)name.len); n[name.len] = 0;
    if (!vow_kc_put(n, value.ptr, (size_t)value.len)) return false;
    int k = vow_secret_find(name);
    if (k >= 0) {
        VowSecret *s = &vow_secrets[k];
        volatile uint8_t *z = s->val; for (size_t i = 0; i < s->len; i++) z[i] = 0; free(s->val);
        s->len = (size_t)value.len; s->val = (uint8_t *)malloc(s->len + 1); memcpy(s->val, value.ptr, s->len); s->val[s->len] = 0;
    }
    return true;
#endif
}
/* keychain_delete: take name out of the keychain; a secret already read is emptied, so it can no longer be sent */
static bool vow_keychain_delete(VS_u8 name, VOW_LOCP) {
    if (!vow_secret_name_ok(name)) vow_panic("keychain_delete: the name is like OPENAI_API_KEY (A-Z, 0-9 and _)", vf_, vl_);
#ifdef VOW_WASM
    return false;
#else
    char n[64]; memcpy(n, name.ptr, (size_t)name.len); n[name.len] = 0;
    bool ok = vow_kc_del(n);
    int k = vow_secret_find(name);
    if (k >= 0) { VowSecret *s = &vow_secrets[k]; volatile uint8_t *z = s->val; for (size_t i = 0; i < s->len; i++) z[i] = 0; s->len = 0; }
    return ok;
#endif
}
/* the secret whose stand-in starts at p, or -1 */
/* ask_secret: ask the person for a key at the terminal with typing hidden, and keep it with keychain_set, so the
   value goes from the keyboard to the vault without passing through the program. false with no terminal (an app,
   a service, input from a pipe), on empty input, or when the keychain refuses it. */
static bool vow_ask_secret(VS_u8 name, VS_u8 prompt, VOW_LOCP) {
    if (!vow_secret_name_ok(name)) vow_panic("ask_secret: the name is like OPENAI_API_KEY (A-Z, 0-9 and _)", vf_, vl_);
#if defined(VOW_WASM) || defined(VOW_IOS)
    (void)prompt; return false;
#else
    char v[4097]; size_t n = 0;
    bool got = false;
#ifdef _WIN32
    HANDLE in = CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE out = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD mode;
    if (in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode)) {
        DWORD w;
        if (out != INVALID_HANDLE_VALUE) WriteConsoleA(out, prompt.ptr, (DWORD)prompt.len, &w, NULL);
        SetConsoleMode(in, (mode & ~(DWORD)ENABLE_ECHO_INPUT) | ENABLE_LINE_INPUT);
        char c; DWORD r;
        while (ReadConsoleA(in, &c, 1, &r, NULL) && r == 1 && c != '\n') if (c != '\r' && n < sizeof v - 1) v[n++] = c;
        SetConsoleMode(in, mode);
        if (out != INVALID_HANDLE_VALUE) WriteConsoleA(out, "\r\n", 2, &w, NULL);
        got = true;
    }
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
#else
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
    struct termios was, quiet;
    if (fd >= 0 && tcgetattr(fd, &was) == 0) {
        if (write(fd, prompt.ptr, (size_t)prompt.len) < 0) { /* the prompt is a courtesy */ }
        quiet = was; quiet.c_lflag &= ~(tcflag_t)(ECHO | ECHONL); quiet.c_lflag |= ICANON;
        tcsetattr(fd, TCSAFLUSH, &quiet);
        char c;
        while (read(fd, &c, 1) == 1 && c != '\n') if (c != '\r' && n < sizeof v - 1) v[n++] = c;
        tcsetattr(fd, TCSAFLUSH, &was);
        if (write(fd, "\n", 1) < 0) { }
        got = true;
    }
    if (fd >= 0) close(fd);
#endif
    bool ok = false;
    if (got && n > 0) { VS_u8 val = { (uint8_t *)v, (int64_t)n }; ok = vow_keychain_set(name, val, vf_, vl_); }
    volatile char *z = v; for (size_t i = 0; i < sizeof v; i++) z[i] = 0;
    return ok;
#endif
}
static int vow_secret_at(const uint8_t *p, size_t left) {
    for (int i = 0; i < vow_nsecrets; i++) { size_t ml = strlen(vow_secrets[i].mark); if (ml <= left && !memcmp(p, vow_secrets[i].mark, ml)) return i; }
    return -1;
}
static bool vow_secret_in(const uint8_t *p, size_t n) {
    if (!vow_nsecrets) return false;
    for (size_t i = 0; i + 8 < n; i++) if (p[i] == '[' && vow_secret_at(p + i, n - i) >= 0) return true;
    return false;
}
enum { VOW_SECRET_RAW, VOW_SECRET_URL, VOW_SECRET_LOCAL };
/* text with every stand-in replaced by its value (percent-encoded in a URL), into a malloc'd buffer the caller wipes
 * with vow_secret_free. host is where the text is going; a secret bound elsewhere stops the program. NULL if none. */
static char *vow_secret_expand(const uint8_t *p, size_t n, const char *host, int mode, size_t *outn, VOW_LOCP) {
    if (!vow_secret_in(p, n)) return NULL;
    size_t cap = n * 3 + 1; for (int i = 0; i < vow_nsecrets; i++) cap += vow_secrets[i].len * 3;
    char *o = (char *)malloc(cap + 1); size_t k = 0;
    for (size_t i = 0; i < n; ) {
        int s = p[i] == '[' ? vow_secret_at(p + i, n - i) : -1;
        if (s < 0) { o[k++] = (char)p[i++]; continue; }
        VowSecret *S = &vow_secrets[s];
        if (mode != VOW_SECRET_LOCAL && (!S->host[0] || strcasecmp(S->host, host))) {
            free(o);
            char m[600]; snprintf(m, sizeof m, "secret %s may only be sent to %s, not to %s", S->name, S->host[0] ? S->host : "(nowhere: it is for hmac_sha256 and secure_equal)", host[0] ? host : "this place");
            vow_panic(m, vf_, vl_);
        }
        for (size_t j = 0; j < S->len; j++) {
            uint8_t c = S->val[j];
            if (mode == VOW_SECRET_URL && !(isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')) { k += (size_t)snprintf(o + k, 4, "%%%02X", c); }
            else o[k++] = (char)c;
        }
        i += strlen(S->mark);
    }
    o[k] = 0; *outn = k;
    return o;
}
static void vow_secret_free(char *p, size_t n) {
    if (!p) return;
    volatile char *v = p; for (size_t i = 0; i < n; i++) v[i] = 0;
    free(p);
}
/* the host of a URL (scheme://[user[:pass]@]host[:port]/...), lower case; "localhost" when there is none */
static void vow_secret_url_host(const char *u, char *host, size_t hn) {
    const char *s = strstr(u, "://"); s = s ? s + 3 : u;
    const char *end = s; while (*end && *end != '/' && *end != '?' && *end != '#') end++;
    const char *at = NULL; for (const char *c = s; c < end; c++) if (*c == '@') at = c;
    if (at) s = at + 1;
    size_t k = 0;
    if (*s == '[') { s++; while (s < end && *s != ']' && k + 1 < hn) host[k++] = (char)tolower((unsigned char)*s++); }
    else while (s < end && *s != ':' && k + 1 < hn) host[k++] = (char)tolower((unsigned char)*s++);
    host[k] = 0;
    if (!k) snprintf(host, hn, "localhost");
}
/* text for a local computation (hmac_sha256, secure_equal): stand-ins read through, wherever the secret is bound */
static VS_u8 vow_secret_local(VS_u8 s, char **keep, size_t *keepn, VOW_LOCP) {
    *keep = vow_secret_expand(s.ptr, (size_t)s.len, "", VOW_SECRET_LOCAL, keepn, vf_, vl_);
    if (*keep) { VS_u8 r = { (uint8_t *)*keep, (int64_t)*keepn }; return r; }
    return s;
}
