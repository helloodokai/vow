/* Hashing, signing, encoding and secure randomness. No dependencies: SHA-256 is implemented here
 * (FIPS 180-4), randomness comes from the operating system (getentropy / BCryptGenRandom / the page's
 * crypto.getRandomValues). Included by vow_std.h; works in every target, a page included.
 *
 * Text in, text out: hashes and MACs come back as lower-case hex, the way webhooks and APIs print them.
 * hex_decode turns hex back into raw bytes when a format wants them (JWT: base64url of the raw MAC).
 */
typedef struct { uint32_t h[8]; uint64_t n; uint8_t buf[64]; size_t bn; } VowSha256;

static const uint32_t vow_sha_k[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
    0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
    0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
    0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define VOW_ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void vow_sha_block(VowSha256 *s, const uint8_t *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = VOW_ROR(w[i - 15], 7) ^ VOW_ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = VOW_ROR(w[i - 2], 17) ^ VOW_ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (VOW_ROR(e, 6) ^ VOW_ROR(e, 11) ^ VOW_ROR(e, 25)) + ((e & f) ^ (~e & g)) + vow_sha_k[i] + w[i];
        uint32_t t2 = (VOW_ROR(a, 2) ^ VOW_ROR(a, 13) ^ VOW_ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
#undef VOW_ROR
static void vow_sha_init(VowSha256 *s) {
    static const uint32_t iv[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    memcpy(s->h, iv, sizeof iv); s->n = 0; s->bn = 0;
}
static void vow_sha_put(VowSha256 *s, const uint8_t *p, size_t n) {
    s->n += n;
    while (n) {
        size_t k = 64 - s->bn < n ? 64 - s->bn : n;
        memcpy(s->buf + s->bn, p, k); s->bn += k; p += k; n -= k;
        if (s->bn == 64) { vow_sha_block(s, s->buf); s->bn = 0; }
    }
}
static void vow_sha_done(VowSha256 *s, uint8_t out[32]) {
    uint64_t bits = s->n * 8;
    uint8_t pad = 0x80, z = 0;
    vow_sha_put(s, &pad, 1);
    while (s->bn != 56) vow_sha_put(s, &z, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    vow_sha_put(s, len, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
                                  out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}
static void vow_hmac_raw(const uint8_t *k, size_t kn, const uint8_t *m, size_t mn, uint8_t out[32]) {
    uint8_t key[64] = {0}, pad[64], inner[32];
    VowSha256 s;
    if (kn > 64) { vow_sha_init(&s); vow_sha_put(&s, k, kn); vow_sha_done(&s, key); }
    else if (kn) memcpy(key, k, kn);
    for (int i = 0; i < 64; i++) pad[i] = key[i] ^ 0x36;
    vow_sha_init(&s); vow_sha_put(&s, pad, 64); vow_sha_put(&s, m, mn); vow_sha_done(&s, inner);
    for (int i = 0; i < 64; i++) pad[i] = key[i] ^ 0x5c;
    vow_sha_init(&s); vow_sha_put(&s, pad, 64); vow_sha_put(&s, inner, 32); vow_sha_done(&s, out);
}

static VS_u8 vow_hex_of(VowArena *a, const uint8_t *p, size_t n, VOW_LOCP) {
    static const char d[] = "0123456789abcdef";
    VS_u8 r = vow_str_new(a, (int64_t)(2 * n), vf_, vl_);
    for (size_t i = 0; i < n; i++) { r.ptr[2 * i] = (uint8_t)d[p[i] >> 4]; r.ptr[2 * i + 1] = (uint8_t)d[p[i] & 15]; }
    return r;
}
static VS_u8 vow_sha256(VowArena *a, VS_u8 s, VOW_LOCP) {
    VowSha256 h; uint8_t out[32];
    vow_sha_init(&h); vow_sha_put(&h, s.ptr, (size_t)s.len); vow_sha_done(&h, out);
    return vow_hex_of(a, out, 32, vf_, vl_);
}
/* a key from secret() is read through its stand-in: the digest does not reveal it */
static VS_u8 vow_hmac_sha256(VowArena *a, VS_u8 key, VS_u8 msg, VOW_LOCP) {
    char *k; size_t kn; key = vow_secret_local(key, &k, &kn, vf_, vl_);
    uint8_t out[32]; vow_hmac_raw(key.ptr, (size_t)key.len, msg.ptr, (size_t)msg.len, out);
    vow_secret_free(k, kn);
    return vow_hex_of(a, out, 32, vf_, vl_);
}
/* same length and same bytes, in time that does not depend on where they differ; stand-ins from secret() read through */
static bool vow_secure_equal(VS_u8 x, VS_u8 y, VOW_LOCP) {
    char *kx, *ky; size_t nx, ny;
    x = vow_secret_local(x, &kx, &nx, vf_, vl_); y = vow_secret_local(y, &ky, &ny, vf_, vl_);
    bool same = x.len == y.len;
    volatile uint8_t d = 0;
    if (same) for (int64_t i = 0; i < x.len; i++) d |= (uint8_t)(x.ptr[i] ^ y.ptr[i]);
    vow_secret_free(kx, nx); vow_secret_free(ky, ny);
    return same && d == 0;
}
static VS_u8 vow_hex_encode(VowArena *a, VS_u8 s, VOW_LOCP) { return vow_hex_of(a, s.ptr, (size_t)s.len, vf_, vl_); }
static int vow_hexval(uint8_t c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static VS_u8 vow_hex_decode(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 none = { (uint8_t *)"", 0 };
    if (s.len % 2) return none;
    VS_u8 r = vow_str_new(a, s.len / 2, vf_, vl_);
    for (int64_t i = 0; i < s.len / 2; i++) {
        int hi = vow_hexval(s.ptr[2 * i]), lo = vow_hexval(s.ptr[2 * i + 1]);
        if (hi < 0 || lo < 0) return none;
        r.ptr[i] = (uint8_t)(hi << 4 | lo);
    }
    return r;
}

static VS_u8 vow_b64_enc(VowArena *a, VS_u8 s, bool url, VOW_LOCP) {
    const char *t = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                        : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int64_t full = s.len / 3, rem = s.len % 3;
    int64_t n = full * 4 + (rem ? (url ? rem + 1 : 4) : 0);
    VS_u8 r = vow_str_new(a, n, vf_, vl_); int64_t o = 0;
    for (int64_t i = 0; i + 2 < s.len; i += 3) {
        uint32_t v = (uint32_t)s.ptr[i] << 16 | (uint32_t)s.ptr[i + 1] << 8 | s.ptr[i + 2];
        r.ptr[o++] = (uint8_t)t[v >> 18]; r.ptr[o++] = (uint8_t)t[(v >> 12) & 63]; r.ptr[o++] = (uint8_t)t[(v >> 6) & 63]; r.ptr[o++] = (uint8_t)t[v & 63];
    }
    if (rem) {
        uint32_t v = (uint32_t)s.ptr[full * 3] << 16 | (rem == 2 ? (uint32_t)s.ptr[full * 3 + 1] << 8 : 0);
        r.ptr[o++] = (uint8_t)t[v >> 18]; r.ptr[o++] = (uint8_t)t[(v >> 12) & 63];
        if (rem == 2) r.ptr[o++] = (uint8_t)t[(v >> 6) & 63];
        if (!url) { if (rem == 1) r.ptr[o++] = '='; r.ptr[o++] = '='; }
    }
    return r;
}
/* either alphabet, padding optional, line breaks and spaces ignored; "" if it is not base64 */
static VS_u8 vow_b64_dec(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 none = { (uint8_t *)"", 0 };
    VS_u8 r = vow_str_new(a, s.len * 3 / 4 + 3, vf_, vl_);
    uint32_t acc = 0; int bits = 0; int64_t o = 0; bool pad = false;
    for (int64_t i = 0; i < s.len; i++) {
        uint8_t c = s.ptr[i]; int v;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        if (c == '=') { pad = true; continue; }
        if (pad) return none;
        if (c >= 'A' && c <= 'Z') v = c - 'A'; else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52; else if (c == '+' || c == '-') v = 62; else if (c == '/' || c == '_') v = 63;
        else return none;
        acc = acc << 6 | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; r.ptr[o++] = (uint8_t)(acc >> bits); acc &= (1u << bits) - 1; }
    }
    if (bits >= 6) return none;          /* a lone trailing character is not valid base64 */
    r.len = o; return r;
}
static VS_u8 vow_base64_encode(VowArena *a, VS_u8 s, VOW_LOCP) { return vow_b64_enc(a, s, false, vf_, vl_); }
static VS_u8 vow_base64url_encode(VowArena *a, VS_u8 s, VOW_LOCP) { return vow_b64_enc(a, s, true, vf_, vl_); }
static VS_u8 vow_base64_decode(VowArena *a, VS_u8 s, VOW_LOCP) { return vow_b64_dec(a, s, vf_, vl_); }
/* Standard Webhooks (OpenAI, Resend, Svix): HMAC-SHA256 of "id.timestamp.body" with the base64 key after whsec_; the header
   holds one or more "v1,<base64>" with spaces between. Every candidate is compared in constant time; anything malformed,
   and a timestamp more than 5 minutes from now, is not genuine. */
static bool vow_webhook_ok(VS_u8 secret, VS_u8 id, VS_u8 ts, VS_u8 sig, VS_u8 body, VOW_LOCP) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!id.len || ts.len < 1 || ts.len > 12) return false;
    int64_t at = 0;
    for (int64_t i = 0; i < ts.len; i++) { if (ts.ptr[i] < '0' || ts.ptr[i] > '9') return false; at = at * 10 + (ts.ptr[i] - '0'); }
    int64_t age = (int64_t)time(NULL) - at;
    if (age > 300 || age < -300) return false;
    char *k; size_t kn; secret = vow_secret_local(secret, &k, &kn, vf_, vl_);
    if (secret.len > 6 && !memcmp(secret.ptr, "whsec_", 6)) { secret.ptr += 6; secret.len -= 6; }
    uint8_t key[256]; size_t n = 0; uint32_t acc = 0; int bits = 0; bool ok = true;
    while (secret.len && secret.ptr[secret.len - 1] == '=') secret.len--;
    for (int64_t i = 0; ok && i < secret.len; i++) {
        const char *p = secret.ptr[i] ? strchr(T, secret.ptr[i]) : NULL;
        if (!p || n >= sizeof key) { ok = false; break; }
        acc = acc << 6 | (uint32_t)(p - T); bits += 6;
        if (bits >= 8) { bits -= 8; key[n++] = (uint8_t)(acc >> bits); }
    }
    uint8_t mac[32]; char want[48];
    if (n < 16) ok = false;                                  /* no key, or one too short to sign with */
    if (ok) {
        size_t mn = (size_t)(id.len + ts.len + body.len) + 2; uint8_t *m = (uint8_t *)malloc(mn), *o = m;
        if (!m) vow_panic("webhook_ok: out of memory", vf_, vl_);
        memcpy(o, id.ptr, (size_t)id.len); o += id.len; *o++ = '.';
        memcpy(o, ts.ptr, (size_t)ts.len); o += ts.len; *o++ = '.';
        if (body.len) memcpy(o, body.ptr, (size_t)body.len);
        vow_hmac_raw(key, n, m, mn, mac); free(m);
        size_t w = 0;
        for (int i = 0; i < 32; i += 3) {
            uint32_t v = (uint32_t)mac[i] << 16 | (i + 1 < 32 ? (uint32_t)mac[i + 1] << 8 : 0) | (i + 2 < 32 ? mac[i + 2] : 0);
            want[w++] = T[v >> 18 & 63]; want[w++] = T[v >> 12 & 63]; want[w++] = i + 1 < 32 ? T[v >> 6 & 63] : '='; want[w++] = i + 2 < 32 ? T[v & 63] : '=';
        }
        want[w] = 0;
    }
    vow_secret_free(k, kn);
    { volatile uint8_t *z = key; for (size_t i = 0; i < sizeof key; i++) z[i] = 0; }
    bool good = false;
    for (int64_t i = 0; ok && i < sig.len;) {
        int64_t e = i; while (e < sig.len && sig.ptr[e] != ' ') e++;
        if (e - i == 47 && !memcmp(sig.ptr + i, "v1,", 3)) {
            volatile uint8_t d = 0; for (int j = 0; j < 44; j++) d |= (uint8_t)(sig.ptr[i + 3 + j] ^ (uint8_t)want[j]);
            if (!d) good = true;
        }
        i = e + 1;
    }
    return good;
}

static bool vow_url_safe(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
}
/* percent-encoding for one URL component: everything but A-Z a-z 0-9 - _ . ~ is escaped */
static VS_u8 vow_url_encode(VowArena *a, VS_u8 s, VOW_LOCP) {
    static const char d[] = "0123456789ABCDEF";
    int64_t n = 0;
    for (int64_t i = 0; i < s.len; i++) { uint8_t c = s.ptr[i]; n += vow_url_safe(c) ? 1 : 3; }
    VS_u8 r = vow_str_new(a, n, vf_, vl_); int64_t o = 0;
    for (int64_t i = 0; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (vow_url_safe(c)) r.ptr[o++] = c;
        else { r.ptr[o++] = '%'; r.ptr[o++] = (uint8_t)d[c >> 4]; r.ptr[o++] = (uint8_t)d[c & 15]; }
    }
    return r;
}
/* %XX and + (a space, as in form bodies and query strings); a broken escape is kept as it is */
static VS_u8 vow_url_decode(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, s.len, vf_, vl_); int64_t o = 0;
    for (int64_t i = 0; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (c == '+') { r.ptr[o++] = ' '; continue; }
        if (c == '%' && i + 2 < s.len && vow_hexval(s.ptr[i + 1]) >= 0 && vow_hexval(s.ptr[i + 2]) >= 0) {
            r.ptr[o++] = (uint8_t)(vow_hexval(s.ptr[i + 1]) << 4 | vow_hexval(s.ptr[i + 2])); i += 2; continue;
        }
        r.ptr[o++] = c;
    }
    r.len = o; return r;
}

/* ---- randomness from the operating system: for tokens, keys and IDs (never rand_u64, which is for simulations) ---- */
/* vowc test sets VOW_RANDOM_SEED, so examples that make tokens or seal text repeat exactly; only a debug build
 * reads it, so a released program always gets the system's randomness. */
#if defined(VOW_DEBUG) && !defined(VOW_WASM)
static bool vow_seeded_random(uint8_t *p, size_t n) {
    static uint64_t s; static int state = 0;      /* 0 unread, 1 seeded, 2 not seeded */
    if (state == 0) { const char *e = getenv("VOW_RANDOM_SEED"); state = e && *e ? 1 : 2; if (state == 1) for (s = 0; *e >= '0' && *e <= '9'; e++) s = s * 10 + (uint64_t)(*e - '0'); }
    if (state != 1) return false;
    for (size_t i = 0; i < n; i++) {               /* splitmix64 */
        uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL; z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        p[i] = (uint8_t)(z ^ (z >> 31));
    }
    return true;
}
#define VOW_SEEDED(p, n) if (vow_seeded_random(p, n)) return;
#else
#define VOW_SEEDED(p, n)
#endif
#if defined(VOW_WASM)
VOW_JS("random") void vow_js_random(void *p, size_t n);
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) { (void)vf_; (void)vl_; VOW_SEEDED(p, n) vow_js_random(p, n); }
#elif defined(_WIN32)
#include <bcrypt.h>
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) {
    VOW_SEEDED(p, n)
    if (BCryptGenRandom(NULL, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) vow_panic("the system random source failed", vf_, vl_);
}
#elif defined(VOW_IOS)
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) { (void)vf_; (void)vl_; VOW_SEEDED(p, n) arc4random_buf(p, n); }   /* the kernel's CSPRNG */
#else
#include <sys/random.h>
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) {
    VOW_SEEDED(p, n)
    while (n) {
        size_t k = n > 256 ? 256 : n;           /* getentropy gives at most 256 bytes a call */
        if (getentropy(p, k) != 0) vow_panic("the system random source failed", vf_, vl_);
        p += k; n -= k;
    }
}
#endif
static VS_u8 vow_random_token(VowArena *a, int64_t bytes, VOW_LOCP) {
    if (bytes < 1 || bytes > 1024) vow_panic("random_token: give between 1 and 1024 bytes (16 is plenty for an ID, 32 for a key)", vf_, vl_);
    uint8_t buf[1024]; vow_os_random(buf, (size_t)bytes, vf_, vl_);
    return vow_hex_of(a, buf, (size_t)bytes, vf_, vl_);
}
/* ---- ChaCha20-Poly1305 (RFC 8439): seal and unseal text under a key ---- */
static uint32_t vow_rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static uint32_t vow_le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void vow_put_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
#define VOW_QR(a, b, c, d) a += b; d ^= a; d = vow_rotl32(d, 16); c += d; b ^= c; b = vow_rotl32(b, 12); \
                           a += b; d ^= a; d = vow_rotl32(d, 8);  c += d; b ^= c; b = vow_rotl32(b, 7);
static void vow_chacha_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t s[16], x[16];
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (int i = 0; i < 8; i++) s[4 + i] = vow_le32(key + 4 * i);
    s[12] = counter; s[13] = vow_le32(nonce); s[14] = vow_le32(nonce + 4); s[15] = vow_le32(nonce + 8);
    memcpy(x, s, sizeof s);
    for (int i = 0; i < 10; i++) {
        VOW_QR(x[0], x[4], x[8], x[12]) VOW_QR(x[1], x[5], x[9], x[13]) VOW_QR(x[2], x[6], x[10], x[14]) VOW_QR(x[3], x[7], x[11], x[15])
        VOW_QR(x[0], x[5], x[10], x[15]) VOW_QR(x[1], x[6], x[11], x[12]) VOW_QR(x[2], x[7], x[8], x[13]) VOW_QR(x[3], x[4], x[9], x[14])
    }
    for (int i = 0; i < 16; i++) vow_put_le32(out + 4 * i, x[i] + s[i]);
}
#undef VOW_QR
static void vow_chacha_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t *p, size_t n) {
    uint8_t ks[64];
    for (size_t off = 0; off < n; off += 64, counter++) {
        vow_chacha_block(key, counter, nonce, ks);
        for (size_t i = 0; i < 64 && off + i < n; i++) p[off + i] ^= ks[i];
    }
}
/* Poly1305 in 26-bit limbs (after poly1305-donna) */
typedef struct { uint32_t r[5], h[5], pad[4]; } VowPoly;
static void vow_poly_init(VowPoly *P, const uint8_t key[32]) {
    P->r[0] = vow_le32(key) & 0x3ffffff;          P->r[1] = (vow_le32(key + 3) >> 2) & 0x3ffff03;
    P->r[2] = (vow_le32(key + 6) >> 4) & 0x3ffc0ff; P->r[3] = (vow_le32(key + 9) >> 6) & 0x3f03fff;
    P->r[4] = (vow_le32(key + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 5; i++) P->h[i] = 0;
    for (int i = 0; i < 4; i++) P->pad[i] = vow_le32(key + 16 + 4 * i);
}
static void vow_poly_block(VowPoly *P, const uint8_t m[16], uint32_t hibit) {
    uint32_t r0 = P->r[0], r1 = P->r[1], r2 = P->r[2], r3 = P->r[3], r4 = P->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = P->h[0], h1 = P->h[1], h2 = P->h[2], h3 = P->h[3], h4 = P->h[4];
    h0 += vow_le32(m) & 0x3ffffff; h1 += (vow_le32(m + 3) >> 2) & 0x3ffffff; h2 += (vow_le32(m + 6) >> 4) & 0x3ffffff;
    h3 += (vow_le32(m + 9) >> 6) & 0x3ffffff; h4 += (vow_le32(m + 12) >> 8) | hibit;
    uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
    uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
    uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
    uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
    uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
    uint32_t c;
    c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff; d1 += c;
    c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff; d2 += c;
    c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff; d3 += c;
    c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff; d4 += c;
    c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    P->h[0] = h0; P->h[1] = h1; P->h[2] = h2; P->h[3] = h3; P->h[4] = h4;
}
/* data padded with zeros to 16 bytes, as the AEAD does */
static void vow_poly_padded(VowPoly *P, const uint8_t *p, size_t n) {
    for (; n >= 16; p += 16, n -= 16) vow_poly_block(P, p, 1u << 24);
    if (n) { uint8_t b[16] = { 0 }; memcpy(b, p, n); vow_poly_block(P, b, 1u << 24); }
}
static void vow_poly_finish(VowPoly *P, uint8_t tag[16]) {
    uint32_t h0 = P->h[0], h1 = P->h[1], h2 = P->h[2], h3 = P->h[3], h4 = P->h[4], c;
    c = h1 >> 26; h1 &= 0x3ffffff; h2 += c; c = h2 >> 26; h2 &= 0x3ffffff; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffff; h4 += c; c = h4 >> 26; h4 &= 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;     /* h - p, kept if h >= p */
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;                             /* all ones when h >= p */
    h0 = (h0 & ~mask) | (g0 & mask); h1 = (h1 & ~mask) | (g1 & mask); h2 = (h2 & ~mask) | (g2 & mask);
    h3 = (h3 & ~mask) | (g3 & mask); h4 = (h4 & ~mask) | (g4 & mask);
    uint64_t f;
    f = (uint64_t)(h0 | h1 << 26) + P->pad[0];                      vow_put_le32(tag, (uint32_t)f);
    f = (uint64_t)(h1 >> 6 | h2 << 20) + P->pad[1] + (f >> 32);    vow_put_le32(tag + 4, (uint32_t)f);
    f = (uint64_t)(h2 >> 12 | h3 << 14) + P->pad[2] + (f >> 32);   vow_put_le32(tag + 8, (uint32_t)f);
    f = (uint64_t)(h3 >> 18 | h4 << 8) + P->pad[3] + (f >> 32);    vow_put_le32(tag + 12, (uint32_t)f);
}
static void vow_aead_tag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t an,
                         const uint8_t *ct, size_t n, uint8_t tag[16]) {
    uint8_t otk[64]; vow_chacha_block(key, 0, nonce, otk);
    VowPoly P; vow_poly_init(&P, otk);
    vow_poly_padded(&P, aad, an); vow_poly_padded(&P, ct, n);
    uint8_t lens[16]; vow_put_le32(lens, (uint32_t)an); vow_put_le32(lens + 4, (uint32_t)((uint64_t)an >> 32));
    vow_put_le32(lens + 8, (uint32_t)n); vow_put_le32(lens + 12, (uint32_t)((uint64_t)n >> 32));
    vow_poly_block(&P, lens, 1u << 24);
    vow_poly_finish(&P, tag);
}

/* seal(key, text): "sealed1:" and hex of nonce (12 bytes), ciphertext and tag (16). The 256-bit key is SHA-256 of the
 * key text, read through a secret() stand-in, so a key kept in the keychain never enters the program. */
static void vow_seal_key(VS_u8 key, uint8_t out[32], const char *who, VOW_LOCP) {
    if (key.len == 0) { char m[96]; snprintf(m, sizeof m, "%s: the key is empty", who); vow_panic(m, vf_, vl_); }
    char *k; size_t kn; key = vow_secret_local(key, &k, &kn, vf_, vl_);
    VowSha256 h; vow_sha_init(&h); vow_sha_put(&h, key.ptr, (size_t)key.len); vow_sha_done(&h, out);
    vow_secret_free(k, kn);
}
static VS_u8 vow_seal(VowArena *a, VS_u8 key, VS_u8 text, VOW_LOCP) {
    uint8_t k[32]; vow_seal_key(key, k, "seal", vf_, vl_);
    size_t n = (size_t)text.len, total = 12 + n + 16;
    VS_u8 raw = vow_str_new(a, (int64_t)total, vf_, vl_);
    vow_os_random(raw.ptr, 12, vf_, vl_);
    memcpy(raw.ptr + 12, text.ptr, n);
    vow_chacha_xor(k, 1, raw.ptr, raw.ptr + 12, n);
    vow_aead_tag(k, raw.ptr, NULL, 0, raw.ptr + 12, n, raw.ptr + 12 + n);
    memset(k, 0, sizeof k);
    VS_u8 hex = vow_hex_of(a, raw.ptr, total, vf_, vl_);
    VS_u8 r = vow_str_new(a, 8 + hex.len, vf_, vl_);
    memcpy(r.ptr, "sealed1:", 8); memcpy(r.ptr + 8, hex.ptr, (size_t)hex.len);
    return r;
}
/* the text seal was given, or fallback if sealed is not from seal with this key (wrong key, changed or damaged) */
static VS_u8 vow_unseal(VowArena *a, VS_u8 key, VS_u8 sealed, VS_u8 fallback, VOW_LOCP) {
    uint8_t k[32]; vow_seal_key(key, k, "unseal", vf_, vl_);
    if (sealed.len < 8 + 2 * 28 || memcmp(sealed.ptr, "sealed1:", 8) != 0 || (sealed.len - 8) % 2) return fallback;
    VS_u8 hx = { sealed.ptr + 8, sealed.len - 8 };
    VS_u8 raw = vow_hex_decode(a, hx, vf_, vl_);
    if (raw.len != hx.len / 2) return fallback;
    size_t n = (size_t)raw.len - 28;
    uint8_t tag[16]; vow_aead_tag(k, raw.ptr, NULL, 0, raw.ptr + 12, n, tag);
    volatile uint8_t d = 0;
    for (int i = 0; i < 16; i++) d |= (uint8_t)(tag[i] ^ raw.ptr[12 + n + i]);
    if (d) { memset(k, 0, sizeof k); return fallback; }
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_);
    memcpy(r.ptr, raw.ptr + 12, n);
    vow_chacha_xor(k, 1, raw.ptr, r.ptr, n);
    memset(k, 0, sizeof k);
    return r;
}
static VS_u8 vow_uuid(VowArena *a, VOW_LOCP) {
    uint8_t b[16]; vow_os_random(b, 16, vf_, vl_);
    b[6] = (uint8_t)((b[6] & 0x0f) | 0x40); b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);    /* version 4, RFC 9562 variant */
    VS_u8 h = vow_hex_of(a, b, 16, vf_, vl_);
    VS_u8 r = vow_str_new(a, 36, vf_, vl_); int64_t o = 0;
    for (int i = 0; i < 32; i++) { if (i == 8 || i == 12 || i == 16 || i == 20) r.ptr[o++] = '-'; r.ptr[o++] = h.ptr[i]; }
    return r;
}
