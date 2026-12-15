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
static int vow_secret_find(VS_u8 name) {
    for (int i = 0; i < vow_nsecrets; i++) if (strlen(vow_secrets[i].name) == (size_t)name.len && !memcmp(vow_secrets[i].name, name.ptr, (size_t)name.len)) return i;
    return -1;
}
static bool vow_has_secret(VS_u8 name, VOW_LOCP) {
    (void)vf_; (void)vl_;
    if (!vow_secret_name_ok(name)) return false;
    if (vow_secret_find(name) >= 0) return true;
#ifdef VOW_WASM
    return false;
#else
    char n[64]; memcpy(n, name.ptr, (size_t)name.len); n[name.len] = 0;
    const char *v = getenv(n); return v && *v;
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
        const char *v = getenv(n);
        char m[200];
        if (!v || !*v) { snprintf(m, sizeof m, "secret: %s is not set; set it in the environment (check with has_secret)", n); vow_panic(m, vf_, vl_); }
        if (vow_nsecrets == VOW_SECRET_MAX) vow_panic("secret: more than 64 secrets", vf_, vl_);
        if (!vow_secret_tag[0]) { uint8_t r[4]; vow_os_random(r, 4, vf_, vl_); snprintf(vow_secret_tag, sizeof vow_secret_tag, "%02x%02x%02x%02x", r[0], r[1], r[2], r[3]); }
        VowSecret *s = &vow_secrets[vow_nsecrets];
        snprintf(s->name, sizeof s->name, "%s", n);
        memcpy(s->host, host.ptr, (size_t)host.len); s->host[host.len] = 0;
        for (char *c = s->host; *c; c++) *c = (char)tolower((unsigned char)*c);
        snprintf(s->mark, sizeof s->mark, "[secret %s %s]", n, vow_secret_tag);
        s->len = strlen(v); s->val = (uint8_t *)malloc(s->len + 1); memcpy(s->val, v, s->len + 1);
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
    size_t ml = strlen(vow_secrets[k].mark);
    VS_u8 r = vow_str_new(a, (int64_t)ml, vf_, vl_); memcpy(r.ptr, vow_secrets[k].mark, ml);
    return r;
}

/* the value of a secret already read by name, for the runtime's own use (the model API key); NULL if none */
static const char *vow_secret_value(const char *name) {
    for (int i = 0; i < vow_nsecrets; i++) if (!strcmp(vow_secrets[i].name, name)) return (const char *)vow_secrets[i].val;
    return NULL;
}
/* the secret whose stand-in starts at p, or -1 */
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
