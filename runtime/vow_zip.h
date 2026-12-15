/* gzip and ZIP with no library: inflate (RFC 1951, all block types), a deflate that finds repeats with a hash
 * chain and writes fixed Huffman codes, and CRC-32. Works on every target, a page included.
 * Unpacking stops at VOW_UNZIP_MAX bytes (a zip bomb is refused, not obeyed) and checks every CRC.
 * zip_names leaves out entries whose names could escape a folder (absolute, .., backslashes, drive letters).
 * Included by vow_std.h after vow_regex.h (it uses VowRxB).
 */
#define VOW_UNZIP_MAX ((size_t)512 << 20)

static uint32_t vow_crc_tab[256];
static uint32_t vow_crc32(const uint8_t *p, size_t n) {
    if (!vow_crc_tab[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; vow_crc_tab[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = vow_crc_tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static const uint16_t vow_len_base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t vow_len_extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t vow_dist_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t vow_dist_extra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

/* ---------- inflate ---------- */
typedef struct { const uint8_t *p, *e; uint32_t bits; int cnt; bool bad; } VowBits;
typedef struct { uint16_t count[16], sym[288]; } VowHuff;
static uint32_t vow_bits(VowBits *b, int n) {
    while (b->cnt < n) { if (b->p >= b->e) { b->bad = true; return 0; } b->bits |= (uint32_t)*b->p++ << b->cnt; b->cnt += 8; }
    uint32_t v = b->bits & ((1u << n) - 1); b->bits >>= n; b->cnt -= n; return v;
}
static bool vow_huff_build(VowHuff *h, const uint8_t *len, int n) {
    uint16_t off[16]; memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0; int left = 1;
    for (int i = 1; i < 16; i++) { left <<= 1; left -= h->count[i]; if (left < 0) return false; }
    off[1] = 0; for (int i = 1; i < 15; i++) off[i + 1] = (uint16_t)(off[i] + h->count[i]);
    for (int i = 0; i < n; i++) if (len[i]) h->sym[off[len[i]]++] = (uint16_t)i;
    return true;
}
static int vow_huff_dec(VowBits *b, const VowHuff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= (int)vow_bits(b, 1); if (b->bad) return -1;
        int c = h->count[len];
        if (code - c < first) return h->sym[index + (code - first)];
        index += c; first += c; first <<= 1; code <<= 1;
    }
    return -1;
}
/* raw deflate data -> out; the number of input bytes used, or -1 if it is not valid or too large */
static int64_t vow_inflate(const uint8_t *in, size_t n, VowRxB *out, size_t max) {
    VowBits b = { in, in + n, 0, 0, false };
    for (int last = 0; !last; ) {
        last = (int)vow_bits(&b, 1); int type = (int)vow_bits(&b, 2);
        if (b.bad) return -1;
        if (type == 0) {
            b.bits = 0; b.cnt = 0;
            if (b.e - b.p < 4) return -1;
            unsigned len = b.p[0] | b.p[1] << 8, nlen = b.p[2] | b.p[3] << 8; b.p += 4;
            if ((len ^ 0xFFFF) != nlen || (size_t)(b.e - b.p) < len || out->n + len > max) return -1;
            vow_rxb(out, (const char *)b.p, len); b.p += len; continue;
        }
        if (type == 3) return -1;
        VowHuff lit, dist; uint8_t lens[320];
        if (type == 1) {
            int i = 0;
            for (; i < 144; i++) lens[i] = 8; for (; i < 256; i++) lens[i] = 9; for (; i < 280; i++) lens[i] = 7; for (; i < 288; i++) lens[i] = 8;
            vow_huff_build(&lit, lens, 288);
            for (i = 0; i < 30; i++) lens[i] = 5;
            vow_huff_build(&dist, lens, 30);
        } else {
            static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            int nlit = (int)vow_bits(&b, 5) + 257, ndist = (int)vow_bits(&b, 5) + 1, ncode = (int)vow_bits(&b, 4) + 4;
            if (b.bad || nlit > 286 || ndist > 30) return -1;
            uint8_t cl[19] = {0}; for (int i = 0; i < ncode; i++) cl[order[i]] = (uint8_t)vow_bits(&b, 3);
            VowHuff ch; if (!vow_huff_build(&ch, cl, 19)) return -1;
            for (int i = 0; i < nlit + ndist; ) {
                int sym = vow_huff_dec(&b, &ch); if (sym < 0) return -1;
                if (sym < 16) { lens[i++] = (uint8_t)sym; continue; }
                int rep, val = 0;
                if (sym == 16) { if (!i) return -1; val = lens[i - 1]; rep = 3 + (int)vow_bits(&b, 2); }
                else if (sym == 17) rep = 3 + (int)vow_bits(&b, 3); else rep = 11 + (int)vow_bits(&b, 7);
                if (b.bad || i + rep > nlit + ndist) return -1;
                while (rep--) lens[i++] = (uint8_t)val;
            }
            if (!lens[256] || !vow_huff_build(&lit, lens, nlit)) return -1;
            if (!vow_huff_build(&dist, lens + nlit, ndist)) return -1;
        }
        for (;;) {
            int sym = vow_huff_dec(&b, &lit); if (sym < 0) return -1;
            if (sym < 256) { if (out->n + 1 > max) return -1; uint8_t c = (uint8_t)sym; vow_rxb(out, (const char *)&c, 1); continue; }
            if (sym == 256) break;
            sym -= 257; if (sym >= 29) return -1;
            size_t len = vow_len_base[sym] + vow_bits(&b, vow_len_extra[sym]);
            int ds = vow_huff_dec(&b, &dist); if (ds < 0 || ds >= 30) return -1;
            size_t d = vow_dist_base[ds] + vow_bits(&b, vow_dist_extra[ds]);
            if (b.bad || d > out->n || out->n + len > max) return -1;
            vow_rxb(out, "", 0); if (out->cap < out->n + len + 1) { out->cap = (out->n + len + 1) * 2; out->p = (char *)realloc(out->p, out->cap); }
            for (size_t k = 0; k < len; k++) out->p[out->n + k] = out->p[out->n - d + k];       /* overlapping copies repeat */
            out->n += len;
        }
    }
    return (int64_t)(b.p - in);
}

/* ---------- deflate: LZ77 with a hash chain, fixed Huffman codes ---------- */
typedef struct { VowRxB o; uint32_t bits; int cnt; } VowBitOut;
static void vow_put(VowBitOut *w, uint32_t v, int n) {
    w->bits |= v << w->cnt; w->cnt += n;
    while (w->cnt >= 8) { uint8_t c = (uint8_t)w->bits; vow_rxb(&w->o, (const char *)&c, 1); w->bits >>= 8; w->cnt -= 8; }
}
static void vow_put_rev(VowBitOut *w, uint32_t code, int n) {         /* Huffman codes go most significant bit first */
    uint32_t r = 0; for (int i = 0; i < n; i++) r |= ((code >> i) & 1) << (n - 1 - i);
    vow_put(w, r, n);
}
static void vow_put_lit(VowBitOut *w, int sym) {
    if (sym < 144) vow_put_rev(w, 0x30 + (uint32_t)sym, 8);
    else if (sym < 256) vow_put_rev(w, 0x190 + (uint32_t)(sym - 144), 9);
    else if (sym < 280) vow_put_rev(w, (uint32_t)(sym - 256), 7);
    else vow_put_rev(w, 0xC0 + (uint32_t)(sym - 280), 8);
}
static void vow_deflate(const uint8_t *in, size_t n, VowRxB *out) {
    VowBitOut w = { { NULL, 0, 0 }, 0, 0 };
    vow_put(&w, 1, 1); vow_put(&w, 1, 2);                                    /* the last block, fixed codes */
    enum { HBITS = 15, WIN = 32768, CHAIN = 64 };
    int32_t *head = (int32_t *)malloc(sizeof(int32_t) << HBITS), *prev = (int32_t *)malloc(sizeof(int32_t) * WIN);
    for (int i = 0; i < 1 << HBITS; i++) head[i] = -1;
    size_t i = 0;
    while (i < n) {
        size_t best = 0, bd = 0;
        if (i + 3 <= n) {
            uint32_t h = ((uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8 | in[i + 2]) * 2654435761u >> (32 - HBITS);
            int32_t c = head[h]; int chain = CHAIN;
            while (c >= 0 && i - (size_t)c <= WIN && chain--) {
                size_t l = 0, lim = n - i < 258 ? n - i : 258;
                while (l < lim && in[(size_t)c + l] == in[i + l]) l++;
                if (l > best) { best = l; bd = i - (size_t)c; if (l == lim) break; }
                c = prev[(size_t)c % WIN];
            }
            prev[i % WIN] = head[h]; head[h] = (int32_t)i;
        }
        if (best >= 3) {
            int ls = 28; while (vow_len_base[ls] > best) ls--;
            vow_put_lit(&w, 257 + ls); vow_put(&w, (uint32_t)(best - vow_len_base[ls]), vow_len_extra[ls]);
            int ds = 29; while (vow_dist_base[ds] > bd) ds--;
            vow_put_rev(&w, (uint32_t)ds, 5); vow_put(&w, (uint32_t)(bd - vow_dist_base[ds]), vow_dist_extra[ds]);
            for (size_t k = 1; k < best && i + k + 3 <= n; k++) {             /* remember the positions a match skips */
                size_t j = i + k;
                uint32_t h = ((uint32_t)in[j] << 16 | (uint32_t)in[j + 1] << 8 | in[j + 2]) * 2654435761u >> (32 - HBITS);
                prev[j % WIN] = head[h]; head[h] = (int32_t)j;
            }
            i += best;
        } else { vow_put_lit(&w, in[i]); i++; }
    }
    vow_put_lit(&w, 256);
    if (w.cnt) vow_put(&w, 0, 8 - w.cnt);
    free(head); free(prev);
    vow_rxb(out, w.o.p ? w.o.p : "", w.o.n); free(w.o.p);
}

static void vow_le(VowRxB *b, uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) { uint8_t c = (uint8_t)(v >> (8 * i)); vow_rxb(b, (const char *)&c, 1); } }
static uint32_t vow_rd(const uint8_t *p, int bytes) { uint32_t v = 0; for (int i = bytes - 1; i >= 0; i--) v = v << 8 | p[i]; return v; }

static VS_u8 vow_gzip(VowArena *a, VS_u8 s, VOW_LOCP) {
    VowRxB b = { NULL, 0, 0 };
    vow_rxb(&b, "\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff", 10);       /* no name, no time: the same input gives the same bytes */
    vow_deflate(s.ptr, (size_t)s.len, &b);
    vow_le(&b, vow_crc32(s.ptr, (size_t)s.len), 4); vow_le(&b, (uint32_t)s.len, 4);
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(r.ptr, b.p, b.n); free(b.p); return r;
}
/* "" if it is not gzip data, is damaged, or would unpack to more than 512 MB */
static VS_u8 vow_gunzip(VowArena *a, VS_u8 s, VOW_LOCP) {
    VS_u8 none = { (uint8_t *)"", 0 };
    VowRxB b = { NULL, 0, 0 }; size_t i = 0, n = (size_t)s.len; const uint8_t *p = s.ptr;
    do {                                                                    /* one or more members, one after another */
        if (n - i < 18 || p[i] != 0x1f || p[i + 1] != 0x8b || p[i + 2] != 8) goto bad;
        int fl = p[i + 3]; size_t k = i + 10;
        if (fl & 4) { if (k + 2 > n) goto bad; k += 2 + vow_rd(p + k, 2); }
        if (fl & 8) { while (k < n && p[k]) k++; k++; }
        if (fl & 16) { while (k < n && p[k]) k++; k++; }
        if (fl & 2) k += 2;
        if (k >= n) goto bad;
        size_t start = b.n;
        int64_t used = vow_inflate(p + k, n - k, &b, VOW_UNZIP_MAX);
        if (used < 0 || k + (size_t)used + 8 > n) goto bad;
        k += (size_t)used;
        if (vow_rd(p + k, 4) != vow_crc32((const uint8_t *)b.p + start, b.n - start) || vow_rd(p + k + 4, 4) != (uint32_t)(b.n - start)) goto bad;
        i = k + 8;
    } while (i < n);
    { VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); if (b.n) memcpy(r.ptr, b.p, b.n); free(b.p); return r; }
bad:
    free(b.p); return none;
}

/* ---------- ZIP ---------- */
static bool vow_zip_safe(const uint8_t *s, size_t n) {
    if (!n || s[0] == '/' || (n >= 2 && s[1] == ':')) return false;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' || s[i] == 0) return false;
        if (s[i] == '.' && i + 1 < n && s[i + 1] == '.' && (i == 0 || s[i - 1] == '/') && (i + 2 == n || s[i + 2] == '/')) return false;
    }
    return true;
}
/* walk the central directory; f is called with each entry's name and local header offset */
typedef struct { const uint8_t *name; size_t nlen; uint32_t method, crc, csize, usize, off, flags; } VowZipEnt;
static int vow_zip_walk(VS_u8 z, VowZipEnt *ents, int max) {
    const uint8_t *p = z.ptr; size_t n = (size_t)z.len;
    if (n < 22) return -1;
    size_t e = n - 22, stop = n > 65557 ? n - 65557 : 0;
    while (vow_rd(p + e, 4) != 0x06054b50) { if (e == stop) return -1; e--; }
    uint32_t count = vow_rd(p + e + 10, 2), cd = vow_rd(p + e + 16, 4);
    int k = 0;
    for (uint32_t i = 0; i < count && k < max; i++) {
        if ((size_t)cd + 46 > n || vow_rd(p + cd, 4) != 0x02014b50) return -1;
        VowZipEnt en = { p + cd + 46, vow_rd(p + cd + 28, 2), vow_rd(p + cd + 10, 2), vow_rd(p + cd + 16, 4),
                         vow_rd(p + cd + 20, 4), vow_rd(p + cd + 24, 4), vow_rd(p + cd + 42, 4), vow_rd(p + cd + 8, 2) };
        if ((size_t)cd + 46 + en.nlen > n) return -1;
        ents[k++] = en;
        cd += 46 + en.nlen + vow_rd(p + cd + 30, 2) + vow_rd(p + cd + 32, 2);
    }
    return k;
}
#define VOW_ZIP_MAXENT 65535
static VowList *vow_zip_names(VowArena *a, VS_u8 z, VOW_LOCP) {
    VowList *L = vow_list_new(a, vf_, vl_);
    VowZipEnt *es = (VowZipEnt *)malloc(sizeof(VowZipEnt) * VOW_ZIP_MAXENT);
    int k = vow_zip_walk(z, es, VOW_ZIP_MAXENT);
    for (int i = 0; i < k; i++) if (vow_zip_safe(es[i].name, es[i].nlen)) { VS_u8 nm = { (uint8_t *)es[i].name, (int64_t)es[i].nlen }; vow_list_append(L, &nm, 1, sizeof(VS_u8)); }
    free(es); return L;
}
/* the contents of one entry; "" if it is missing, encrypted, damaged or over 512 MB */
static VS_u8 vow_zip_read(VowArena *a, VS_u8 z, VS_u8 name, VOW_LOCP) {
    VS_u8 none = { (uint8_t *)"", 0 };
    VowZipEnt *es = (VowZipEnt *)malloc(sizeof(VowZipEnt) * VOW_ZIP_MAXENT);
    int k = vow_zip_walk(z, es, VOW_ZIP_MAXENT); VowZipEnt e; bool found = false;
    for (int i = 0; i < k && !found; i++) if (es[i].nlen == (size_t)name.len && memcmp(es[i].name, name.ptr, (size_t)name.len) == 0) { e = es[i]; found = true; }
    free(es);
    if (!found || (e.flags & 1) || e.usize > VOW_UNZIP_MAX) return none;
    const uint8_t *p = z.ptr; size_t n = (size_t)z.len;
    if ((size_t)e.off + 30 > n || vow_rd(p + e.off, 4) != 0x04034b50) return none;
    size_t data = (size_t)e.off + 30 + vow_rd(p + e.off + 26, 2) + vow_rd(p + e.off + 28, 2);
    if (data + e.csize > n) return none;
    VowRxB b = { NULL, 0, 0 };
    if (e.method == 0) vow_rxb(&b, (const char *)p + data, e.csize);
    else if (e.method != 8 || vow_inflate(p + data, e.csize, &b, e.usize) < 0) { free(b.p); return none; }
    if (b.n != e.usize || vow_crc32((const uint8_t *)b.p, b.n) != e.crc) { free(b.p); return none; }
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); if (b.n) memcpy(r.ptr, b.p, b.n); free(b.p); return r;
}
/* a ZIP holding each name with its contents, compressed where that helps; fixed timestamps, so the same input gives the same bytes */
static VS_u8 vow_zip_write(VowArena *a, VowList *names, VowList *contents, VOW_LOCP) {
    if (names->len != contents->len) vow_panic("zip_write: names and contents must have the same length", vf_, vl_);
    if (names->len > VOW_ZIP_MAXENT) vow_panic("zip_write: too many files (65535 at most)", vf_, vl_);
    VS_u8 *ns = (VS_u8 *)names->ptr, *cs = (VS_u8 *)contents->ptr;
    VowRxB b = { NULL, 0, 0 }, cd = { NULL, 0, 0 };
    for (int64_t i = 0; i < names->len; i++) {
        if (!vow_zip_safe(ns[i].ptr, (size_t)ns[i].len) || ns[i].len > 65535)
            vow_panic("zip_write: a name must be a relative path without .. or backslashes", vf_, vl_);
        if ((uint64_t)cs[i].len > 0xFFFFFFFEu) vow_panic("zip_write: a file over 4 GB", vf_, vl_);
        VowRxB d = { NULL, 0, 0 }; vow_deflate(cs[i].ptr, (size_t)cs[i].len, &d);
        bool store = d.n >= (size_t)cs[i].len;
        uint32_t crc = vow_crc32(cs[i].ptr, (size_t)cs[i].len), csz = store ? (uint32_t)cs[i].len : (uint32_t)d.n, off = (uint32_t)b.n;
        uint32_t method = store ? 0 : 8;
        vow_le(&b, 0x04034b50, 4); vow_le(&b, 20, 2); vow_le(&b, 0x0800, 2); vow_le(&b, method, 2); vow_le(&b, 0, 2); vow_le(&b, 0x21, 2);
        vow_le(&b, crc, 4); vow_le(&b, csz, 4); vow_le(&b, (uint32_t)cs[i].len, 4); vow_le(&b, (uint32_t)ns[i].len, 2); vow_le(&b, 0, 2);
        vow_rxb(&b, (const char *)ns[i].ptr, (size_t)ns[i].len);
        vow_rxb(&b, store ? (const char *)cs[i].ptr : d.p, csz); free(d.p);
        vow_le(&cd, 0x02014b50, 4); vow_le(&cd, 20, 2); vow_le(&cd, 20, 2); vow_le(&cd, 0x0800, 2); vow_le(&cd, method, 2); vow_le(&cd, 0, 2); vow_le(&cd, 0x21, 2);
        vow_le(&cd, crc, 4); vow_le(&cd, csz, 4); vow_le(&cd, (uint32_t)cs[i].len, 4); vow_le(&cd, (uint32_t)ns[i].len, 2);
        vow_le(&cd, 0, 2); vow_le(&cd, 0, 2); vow_le(&cd, 0, 2); vow_le(&cd, 0, 2); vow_le(&cd, 0, 4); vow_le(&cd, off, 4);
        vow_rxb(&cd, (const char *)ns[i].ptr, (size_t)ns[i].len);
    }
    uint32_t cdoff = (uint32_t)b.n;
    vow_rxb(&b, cd.p ? cd.p : "", cd.n);
    vow_le(&b, 0x06054b50, 4); vow_le(&b, 0, 2); vow_le(&b, 0, 2); vow_le(&b, (uint32_t)names->len, 2); vow_le(&b, (uint32_t)names->len, 2);
    vow_le(&b, (uint32_t)cd.n, 4); vow_le(&b, cdoff, 4); vow_le(&b, 0, 2);
    free(cd.p);
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(r.ptr, b.p, b.n); free(b.p); return r;
}
