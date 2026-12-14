/* Vow standard library runtime. Included by generated code after the type
   definitions, so VS_u8 (the str type) is available. Every function takes
   ([arena,] args..., file, line). */
#ifndef VOW_STD_H
#define VOW_STD_H

#include <errno.h>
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
    for (int64_t i = 0; i + sub.len <= s.len; i++)
        if (s.ptr[i] == sub.ptr[0] && memcmp(s.ptr + i, sub.ptr, (size_t)sub.len) == 0) return i;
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
    int64_t *idx; int64_t icap;      /* -1 empty, -2 deleted, else entry number */
    int64_t last;                    /* entry of the last successful lookup, or -1 */
};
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
    m->idx = (int64_t *)malloc((size_t)icap * sizeof(int64_t));
    if (!m->idx) vow_panic("out of memory growing a map", "map", 0);
    memset(m->idx, 0xff, (size_t)icap * sizeof(int64_t));
    m->icap = icap;
    for (int64_t j = 0; j < m->n; j++) {
        if (!m->alive[j]) continue;
        uint64_t h = vow_map_hash(m, VOW_MAP_KEY(m, j)) & (uint64_t)(icap - 1);
        while (m->idx[h] != -1) h = (h + 1) & (uint64_t)(icap - 1);
        m->idx[h] = j;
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
        int64_t e = m->idx[h];
        if (e == -1) return -1;
        if (e >= 0 && vow_map_keq(m, VOW_MAP_KEY(m, e), k)) { m->last = e; return e; }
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
    int64_t e = m->n++;
    memcpy(VOW_MAP_KEY(m, e), k, m->ks);
    memset(VOW_MAP_VAL(m, e), 0, m->es - m->ks);
    m->alive[e] = 1;
    m->len++;
    uint64_t mask = (uint64_t)(m->icap - 1), h = vow_map_hash(m, k) & mask;
    while (m->idx[h] >= 0) h = (h + 1) & mask;
    m->idx[h] = e;
    m->last = e;
    return VOW_MAP_VAL(m, e);
}
static inline void *vow_map_slot(VowMap *m, const void *k) {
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
        int64_t e = m->idx[h];
        if (e == -1) return false;
        if (e >= 0 && vow_map_keq(m, VOW_MAP_KEY(m, e), k)) {
            m->idx[h] = -2; m->alive[e] = 0; m->len--; m->last = -1;
            return true;
        }
        h = (h + 1) & mask;
    }
}
static inline void vow_map_clear(VowMap *m) {
    m->len = m->n = 0; m->last = -1;
    if (m->idx) memset(m->idx, 0xff, (size_t)m->icap * sizeof(int64_t));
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
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
static int vow_last_status_v = 0;
static char *vow_cpath(VS_u8 s, char *buf, size_t n, VOW_LOCP) {
    if ((size_t)s.len >= n) vow_panic("path is too long", vf_, vl_);
    memcpy(buf, s.ptr, (size_t)s.len); buf[s.len] = 0; return buf;
}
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
static inline VS_u8 vow_read_stdin(VowArena *a, VOW_LOCP) { return vow_slurp(a, stdin, vf_, vl_); }
static inline VS_u8 vow_read_line(VowArena *a, VOW_LOCP) {
    vow_flush();
    size_t cap = 256, len = 0; char *t = (char *)malloc(cap); int c;
    while ((c = getchar()) != EOF && c != '\n') { if (len + 1 >= cap) { cap *= 2; t = (char *)realloc(t, cap); } t[len++] = (char)c; }
    if (len && t[len - 1] == '\r') len--;
    VS_u8 r = vow_str_new(a, (int64_t)len, vf_, vl_); if (len) memcpy(r.ptr, t, len); free(t); return r;
}
static inline void vow_eprintln(VS_u8 s, VOW_LOCP) { vow_flush(); fwrite(s.ptr, 1, (size_t)s.len, stderr); fputc('\n', stderr); }
static int vow_decode_status(int st) {
    if (st == -1) return -1;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}
static inline VS_u8 vow_run(VowArena *a, VS_u8 cmd, VOW_LOCP) {
    vow_flush();
    char *c = (char *)vow_cstr(a, cmd, vf_, vl_);
    FILE *fp = popen(c, "r");
    if (!fp) vow_fs_fail("cannot start command", c, vf_, vl_);
    VS_u8 r = vow_slurp(a, fp, vf_, vl_);
    vow_last_status_v = vow_decode_status(pclose(fp));
    return r;
}
static inline int64_t vow_run_status(VS_u8 cmd, VOW_LOCP) {
    vow_flush(); char *c = (char *)malloc((size_t)cmd.len + 1); memcpy(c, cmd.ptr, (size_t)cmd.len); c[cmd.len] = 0;
    vow_last_status_v = vow_decode_status(system(c)); free(c); return vow_last_status_v;
}
static inline int64_t vow_last_status(VOW_LOCP) { return vow_last_status_v; }
static inline VS_u8 vow_env(VowArena *a, VS_u8 name, VS_u8 dflt, VOW_LOCP) {
    char b[256]; const char *v = getenv(vow_cpath(name, b, sizeof b, vf_, vl_));
    if (!v) return dflt;
    int64_t n = (int64_t)strlen(v); VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, v, (size_t)n); return r;
}
static inline VS_u8 vow_arg_str(VowArena *a, int64_t k, VOW_LOCP) {
    if (k < 1 || k >= vow_argc) vow_panic("missing command-line argument; check arg_count() first", vf_, vl_);
    int64_t n = (int64_t)strlen(vow_argv[k]); VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, vow_argv[k], (size_t)n); return r;
}
static inline void vow_exit(int64_t code, VOW_LOCP) { vow_flush(); exit((int)code); }
static inline VS_u8 vow_shell_quote(VowArena *a, VS_u8 s, VOW_LOCP) {
    int64_t n = 2; for (int64_t i = 0; i < s.len; i++) n += s.ptr[i] == '\'' ? 4 : 1;
    VS_u8 r = vow_str_new(a, n, vf_, vl_); int64_t k = 0; r.ptr[k++] = '\'';
    for (int64_t i = 0; i < s.len; i++) { if (s.ptr[i] == '\'') { memcpy(r.ptr + k, "'\\''", 4); k += 4; } else r.ptr[k++] = s.ptr[i]; }
    r.ptr[k++] = '\''; return r;
}

#endif
