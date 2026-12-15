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
#if defined(VOW_WASM)
VOW_JS("random") void vow_js_random(void *p, size_t n);
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) { (void)vf_; (void)vl_; vow_js_random(p, n); }
#elif defined(_WIN32)
#include <bcrypt.h>
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) {
    if (BCryptGenRandom(NULL, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) vow_panic("the system random source failed", vf_, vl_);
}
#elif defined(VOW_IOS)
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) { (void)vf_; (void)vl_; arc4random_buf(p, n); }   /* the kernel's CSPRNG */
#else
#include <sys/random.h>
static void vow_os_random(uint8_t *p, size_t n, VOW_LOCP) {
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
static VS_u8 vow_uuid(VowArena *a, VOW_LOCP) {
    uint8_t b[16]; vow_os_random(b, 16, vf_, vl_);
    b[6] = (uint8_t)((b[6] & 0x0f) | 0x40); b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);    /* version 4, RFC 9562 variant */
    VS_u8 h = vow_hex_of(a, b, 16, vf_, vl_);
    VS_u8 r = vow_str_new(a, 36, vf_, vl_); int64_t o = 0;
    for (int i = 0; i < 32; i++) { if (i == 8 || i == 12 || i == 16 || i == 20) r.ptr[o++] = '-'; r.ptr[o++] = h.ptr[i]; }
    return r;
}
