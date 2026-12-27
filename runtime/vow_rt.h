/* vow_rt.h - the whole Vow runtime. Header-only; every function is static. */
#ifndef VOW_RT_H
#define VOW_RT_H
#ifdef VOW_WASM
#include "wasm/vow_libc.h"
#else
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
#ifdef _WIN32
#include "vow_win.h"
#else
#include <sys/wait.h>
#include <sys/mman.h>
#endif
#include <setjmp.h>
#if defined(_WIN32) && defined(__GNUC__)
/* MinGW's longjmp unwinds the stack through Windows exception handling, which can crash on the way out of a
   failed tool call; GCC's builtins just restore the saved registers, which is all a guard needs. */
#define VOW_SETJMP(b) __builtin_setjmp((void **)(b))
#define VOW_LONGJMP(b) __builtin_longjmp((void **)(b), 1)
#else
#define VOW_SETJMP(b) setjmp(b)
#define VOW_LONGJMP(b) longjmp(b, 1)
#endif
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#else
#include <pthread.h>
#endif
#endif

#define VOW_LIKELY(x) __builtin_expect(!!(x), 1)
#define VOW_UNLIKELY(x) __builtin_expect(!!(x), 0)

/* ---------- output ---------- */
static uint8_t vow_obuf[65536];
static size_t vow_olen;
/* in a test scenario, output is kept here for printed() instead of going to stdout */
static bool vow_capturing;
static uint8_t *vow_cap;
static size_t vow_cap_len, vow_cap_size;

static int vow_out_fd = 1;
static bool vow_mcp_on;        /* serving MCP: stdin is the protocol's, so the program may not read it */     /* an MCP server sends what the program prints to stderr: stdout carries the protocol */
static void vow_flush(void) {
    size_t o = 0;
    while (o < vow_olen) {
        ssize_t w = write(vow_out_fd, vow_obuf + o, vow_olen - o);
        if (w <= 0) break;
        o += (size_t)w;
    }
    vow_olen = 0;
}

static void vow_out_bytes(const uint8_t *p, int64_t n) {
    if (n <= 0) return;
    if (vow_capturing) {
        while (vow_cap_len + (size_t)n > vow_cap_size) {
            vow_cap_size = vow_cap_size ? vow_cap_size * 2 : 4096;
            vow_cap = (uint8_t *)realloc(vow_cap, vow_cap_size);
            if (!vow_cap) { fprintf(stderr, "out of memory\n"); exit(101); }
        }
        memcpy(vow_cap + vow_cap_len, p, (size_t)n);
        vow_cap_len += (size_t)n;
        return;
    }
    if ((size_t)n > sizeof vow_obuf - vow_olen) {
        vow_flush();
        if ((size_t)n >= sizeof vow_obuf) {
            size_t o = 0;
            while (o < (size_t)n) { ssize_t w = write(1, p + o, (size_t)n - o); if (w <= 0) break; o += (size_t)w; }
            return;
        }
    }
    memcpy(vow_obuf + vow_olen, p, (size_t)n);
    vow_olen += (size_t)n;
}

static void vow_out_u64(uint64_t v) {
    char b[24]; int i = 24;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    vow_out_bytes((const uint8_t *)b + i, 24 - i);
}

static void vow_out_i64(int64_t v) {
    if (v < 0) { vow_out_bytes((const uint8_t *)"-", 1); vow_out_u64((uint64_t)0 - (uint64_t)v); }
    else vow_out_u64((uint64_t)v);
}

static void vow_out_bool(bool b) {
    if (b) vow_out_bytes((const uint8_t *)"true", 4); else vow_out_bytes((const uint8_t *)"false", 5);
}

static void vow_out_f64(double v, int64_t digits) {
    char b[400];
    int n = snprintf(b, sizeof b, "%.*f", (int)(digits < 0 ? 0 : digits > 60 ? 60 : digits), v);
    vow_out_bytes((const uint8_t *)b, n < (int)sizeof b ? n : (int)sizeof b - 1);
}

/* ---------- traps ---------- */
/* Every stop goes through vow_trap. While an MCP tool call runs, vow_guard is set (on that thread only) and the
   stop becomes the call's error instead of ending the server. */
#ifndef VOW_WASM
static _Thread_local jmp_buf *vow_guard;
static char vow_guard_msg[1024];
#endif
__attribute__((noreturn, cold)) static void vow_trap(const char *msg) {
#ifndef VOW_WASM
    if (vow_guard) {
        snprintf(vow_guard_msg, sizeof vow_guard_msg, "%s", msg);
        jmp_buf *g = vow_guard; vow_guard = NULL;
        VOW_LONGJMP(*g);
    }
#endif
    vow_flush();
    fprintf(stderr, "%s\n", msg);
    exit(101);
}

__attribute__((noreturn, cold)) static void vow_panic(const char *msg, const char *file, int line) {
    char b[1024]; snprintf(b, sizeof b, "panic: %s (%s:%d)", msg, file, line); vow_trap(b);
}

__attribute__((noreturn, cold)) static void vow_panic_s(const uint8_t *p, int64_t n, const char *file, int line) {
    char b[1024]; snprintf(b, sizeof b, "panic: %.*s (%s:%d)", (int)(n > 900 ? 900 : n), (const char *)p, file, line); vow_trap(b);
}

__attribute__((noreturn, cold)) static void vow_bounds_fail(int64_t i, int64_t len, const char *file, int line) {
    char b[512]; snprintf(b, sizeof b, "panic: index %lld out of bounds for length %lld (%s:%d)", (long long)i, (long long)len, file, line);
    vow_trap(b);
}

__attribute__((noreturn, cold)) static void vow_contract_fail(const char *kind, int k, const char *fn, const char *file, int line) {
    char b[512]; snprintf(b, sizeof b, "contract violated: %s #%d of fn %s (%s:%d)", kind, k, fn, file, line); vow_trap(b);
}

__attribute__((noreturn, cold)) static void vow_invariant_fail(int k, const char *st, const char *ifile, int iline,
                                                               const char *file, int line) {
    char b[512];
    snprintf(b, sizeof b, "contract violated: invariant #%d of struct %s (%s:%d), checked at %s:%d", k, st, ifile, iline, file, line);
    vow_trap(b);
}

#ifdef VOW_UNCHECKED
static inline int64_t vow_bi(int64_t i, int64_t len, const char *f, int l) { (void)len; (void)f; (void)l; return i; }
static inline void vow_sub_check(int64_t lo, int64_t hi, int64_t len, const char *f, int l) { (void)lo; (void)hi; (void)len; (void)f; (void)l; }
#else
static inline int64_t vow_bi(int64_t i, int64_t len, const char *f, int l) {
    if (VOW_UNLIKELY((uint64_t)i >= (uint64_t)len)) vow_bounds_fail(i, len, f, l);
    return i;
}
static inline void vow_sub_check(int64_t lo, int64_t hi, int64_t len, const char *f, int l) {
    if (VOW_UNLIKELY((uint64_t)lo > (uint64_t)hi || (uint64_t)hi > (uint64_t)len)) {
        char b[512];
        snprintf(b, sizeof b, "panic: slice [%lld..%lld] out of bounds for length %lld (%s:%d)",
                 (long long)lo, (long long)hi, (long long)len, f, l);
        vow_trap(b);
    }
}
#endif

#define VOW_SUB(ST, P, LEN, LO, HI, F, L) \
    ({ int64_t _lo = (LO), _hi = (HI); vow_sub_check(_lo, _hi, (LEN), F, L); (ST){ (P) + _lo, _hi - _lo }; })

/* ---------- integer arithmetic ---------- */
#define VOW_ADD(a, b, F, L) ({ __typeof__(a) _r; if (__builtin_add_overflow((a), (b), &_r)) vow_panic("integer overflow (use wrap_add, wrap_sub or wrap_mul if wrap-around is intended)", F, L); _r; })
#define VOW_SUBI(a, b, F, L) ({ __typeof__(a) _r; if (__builtin_sub_overflow((a), (b), &_r)) vow_panic("integer overflow (use wrap_add, wrap_sub or wrap_mul if wrap-around is intended)", F, L); _r; })
#define VOW_MUL(a, b, F, L) ({ __typeof__(a) _r; if (__builtin_mul_overflow((a), (b), &_r)) vow_panic("integer overflow (use wrap_add, wrap_sub or wrap_mul if wrap-around is intended)", F, L); _r; })
#define VOW_IS_SIGNED(x) ((__typeof__(x))-1 < (__typeof__(x))0)
#ifdef VOW_DEBUG
#define VOW_MINDIV_TRAP(a, F, L) do { if ((a) != 0 && (__typeof__(a))(-(a)) == (a)) vow_panic("integer overflow in division", F, L); } while (0)
#else
#define VOW_MINDIV_TRAP(a, F, L) do { } while (0)
#endif
#define VOW_DIV(a, b, F, L) ({ __typeof__(a) _a = (a), _b = (b); \
    if (VOW_UNLIKELY(_b == 0)) vow_panic("division by zero", F, L); \
    (VOW_IS_SIGNED(_a) && _b == (__typeof__(_b))-1) ? ({ VOW_MINDIV_TRAP(_a, F, L); (__typeof__(_a))(0 - _a); }) : (__typeof__(_a))(_a / _b); })
#define VOW_REM(a, b, F, L) ({ __typeof__(a) _a = (a), _b = (b); \
    if (VOW_UNLIKELY(_b == 0)) vow_panic("division by zero", F, L); \
    (VOW_IS_SIGNED(_a) && _b == (__typeof__(_b))-1) ? (__typeof__(_a))0 : (__typeof__(_a))(_a % _b); })

#if defined(__clang__)
#define VOW_ASSUME(e) __builtin_assume(e)
#else
#define VOW_ASSUME(e) do { if (!(e)) __builtin_unreachable(); } while (0)
#endif

#define VOW_SYMSTR2_(x) #x
#define VOW_SYMSTR_(x) VOW_SYMSTR2_(x)
#define VOW_SYM(n) VOW_SYMSTR_(__USER_LABEL_PREFIX__) n

typedef struct VowList VowList;
typedef struct VowMap VowMap;

/* ---------- arena ---------- */
typedef struct VowChunk { struct VowChunk *prev; size_t cap, used; _Alignas(16) uint8_t data[]; } VowChunk;
/* finalisers: things owned by an arena region that hold malloc'd memory (lists, maps).
   Each node lives in the arena; resetting to a mark runs the nodes made after it. */
typedef struct VowFin { void (*fn)(void *); void *obj; struct VowFin *next; } VowFin;
typedef struct { VowChunk *cur; VowChunk *spare; VowFin *fin; } VowArena;
typedef struct { VowChunk *chunk; size_t used; VowFin *fin; } VowMark;

/* A big chunk comes straight from the system and goes straight back to it: the C library keeps what it is given back (macOS
   for good), so a program that once needed a lot would look as big ever after. */
#define VOW_CHUNK_BIG ((size_t)4 << 20)
#if defined(VOW_WASM) || defined(_WIN32)
static VowChunk *vow_chunk_get(size_t cap) { return (VowChunk *)malloc(sizeof(VowChunk) + cap); }
static void vow_chunk_free(VowChunk *c) { free(c); }
#else
static VowChunk *vow_chunk_get(size_t cap) {
    if (cap < VOW_CHUNK_BIG) return (VowChunk *)malloc(sizeof(VowChunk) + cap);
    void *p = mmap(NULL, sizeof(VowChunk) + cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : (VowChunk *)p;
}
static void vow_chunk_free(VowChunk *c) {
    if (c && c->cap >= VOW_CHUNK_BIG) munmap(c, sizeof(VowChunk) + c->cap); else free(c);
}
#endif
static VowChunk *vow_chunk_new(VowArena *a, size_t cap, VowChunk *prev) {
    VowChunk *c;
    if (a->spare && a->spare->cap >= cap) { c = a->spare; a->spare = NULL; }
    else { c = vow_chunk_get(cap); if (!c) vow_panic("out of memory", "arena", 0); c->cap = cap; }
    c->prev = prev; c->used = 0;
    return c;
}

static VowArena vow_arena_new(void) { VowArena a = { NULL, NULL, NULL }; a.cur = vow_chunk_new(&a, (size_t)1 << 20, NULL); return a; }

static inline void *vow_arena_alloc(VowArena *a, int64_t n, size_t elem, const char *f, int l) {
    if (VOW_UNLIKELY(n < 0)) vow_panic("make with a negative length", f, l);
    size_t size = ((size_t)n * elem + 15) & ~(size_t)15;
    VowChunk *c = a->cur;
    if (VOW_UNLIKELY(c->used + size > c->cap)) {
        size_t cap = c->cap * 2;
        while (cap < size) cap *= 2;
        c = a->cur = vow_chunk_new(a, cap, c);
    }
    void *p = c->data + c->used;
    c->used += size;
    memset(p, 0, size);
    return p;
}

/* The text that `s = f"{s}..."` and `s += t` last grew, with spare room after it that was allocated to it whole:
   the next append to exactly that text (same bytes, same length) writes into the room instead of copying, so
   building text in a loop is linear. Only bytes no one has seen are written, so a copy of an earlier value still
   reads the same. One per thread; an arena reset that frees its memory forgets it. */
typedef struct { VowArena *a; uint8_t *p; int64_t len, cap; } VowGrow;
static _Thread_local VowGrow vow_grow;
/* Where the last JSON path lookup found an array element: reading "items.0", "items.1", ... in a loop resumes from
   the last element instead of walking from the start each time. Text never changes once made, and arena memory
   is only reused after a reset, which forgets this. */
typedef struct { const uint8_t *doc; int64_t len; const uint8_t *arr; int64_t idx; const uint8_t *at; } VowJsonSeen;
static _Thread_local VowJsonSeen vow_json_seen;
static inline VowMark vow_arena_mark(VowArena *a) { VowMark m = { a->cur, a->cur->used, a->fin }; return m; }

/* whether resetting a to m frees the memory at p */
static inline bool vow_arena_frees(VowArena *a, VowMark m, const void *p) {
    const uint8_t *q = (const uint8_t *)p;
    for (VowChunk *c = a->cur; c; c = c->prev) {
        bool in = q >= c->data && q < c->data + c->cap;
        if (c == m.chunk) return in && q >= c->data + m.used;
        if (in) return true;
    }
    return false;
}
static inline void vow_arena_reset(VowArena *a, VowMark m) {
    if (vow_grow.a == a && vow_arena_frees(a, m, vow_grow.p)) vow_grow.a = NULL;
    if (vow_json_seen.doc && vow_arena_frees(a, m, vow_json_seen.doc)) vow_json_seen.doc = NULL;
    while (a->fin != m.fin) { VowFin *f = a->fin; a->fin = f->next; f->fn(f->obj); }
    while (a->cur != m.chunk) {
        VowChunk *c = a->cur;
        a->cur = c->prev;
        if (!a->spare || a->spare->cap < c->cap) { vow_chunk_free(a->spare); a->spare = c; } else vow_chunk_free(c);
    }
    a->cur->used = m.used;
}
/* for an arena that waits for work between jobs: one that needed a lot does not hold it until the next */
static inline void vow_arena_trim(VowArena *a) {
    if (a->spare && a->spare->cap >= VOW_CHUNK_BIG) { vow_chunk_free(a->spare); a->spare = NULL; }
}

/* ---------- arguments, clock, random ---------- */
static int vow_argc;
static char **vow_argv;
static int64_t vow_arg_count(void) { return vow_argc; }  /* includes arg(0), the program */
/* A run started by schedule_add's schedule gets "--vow-scheduled=NAME|WHEN" first; it is taken off here, so arg(1) is
   still the program's own first argument, and scheduled_as() says NAME. It is a label, not proof: anyone may pass it.
   A dated schedule ("2026-12-24 09:00") runs only on that day; macOS's launchd can only repeat it every year. */
static char vow_sched_by[64];
#if defined(VOW_OVERLAY) && !defined(VOW_WASM) && !defined(VOW_IOS)
static int vow_ov_child(void);                                   /* runtime/vow_overlay.h: the overlay's own process */
#endif
static void vow_args_ready(void) {
    static const char tag[] = "--vow-scheduled=";
#if defined(VOW_OVERLAY) && !defined(VOW_WASM) && !defined(VOW_IOS)
    if (vow_argc == 2 && strcmp(vow_argv[1], "--vow-overlay") == 0) exit(vow_ov_child());
#endif
    if (vow_argc < 2 || strncmp(vow_argv[1], tag, sizeof tag - 1) != 0) return;
    const char *m = vow_argv[1] + sizeof tag - 1, *bar = strchr(m, '|');
    size_t n = bar ? (size_t)(bar - m) : strlen(m);
    if (n >= sizeof vow_sched_by) n = sizeof vow_sched_by - 1;
    memcpy(vow_sched_by, m, n); vow_sched_by[n] = 0;
#ifndef VOW_WASM
    int y, mo, d, h, mi;
    if (bar && sscanf(bar + 1, "%4d-%2d-%2d %2d:%2d", &y, &mo, &d, &h, &mi) == 5) {
        time_t now = time(NULL); struct tm lt;
#ifdef _WIN32
        localtime_s(&lt, &now);
#else
        localtime_r(&now, &lt);
#endif
        if (lt.tm_year + 1900 != y || lt.tm_mon + 1 != mo || lt.tm_mday != d) exit(0);   /* a stray run on another day */
    }
#endif
    vow_argv[1] = vow_argv[0]; vow_argv++; vow_argc--;
}
static int64_t vow_arg_i64(int64_t k, const char *f, int l) {
    if (k < 0 || k >= vow_argc) vow_panic("missing command-line argument", f, l);
    char *end; long long v = strtoll(vow_argv[k], &end, 10);
    if (*end || end == vow_argv[k]) vow_panic("command-line argument is not an integer", f, l);
    return (int64_t)v;
}

static int64_t vow_now_ns(void) {
#if defined(VOW_WASM)
    return (int64_t)(vow_js_now_ms() * 1e6);
#elif defined(__APPLE__)
    return (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

static uint64_t vow_rs[4] = { 0x9E3779B97F4A7C15ull, 0xBF58476D1CE4E5B9ull, 0x94D049BB133111EBull, 0x2545F4914F6CDD1Dull };
static inline uint64_t vow_rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
static uint64_t vow_rand_u64(void) {
    uint64_t r = vow_rotl(vow_rs[1] * 5, 7) * 9, t = vow_rs[1] << 17;
    vow_rs[2] ^= vow_rs[0]; vow_rs[3] ^= vow_rs[1]; vow_rs[1] ^= vow_rs[2]; vow_rs[0] ^= vow_rs[3];
    vow_rs[2] ^= t; vow_rs[3] = vow_rotl(vow_rs[3], 45);
    return r;
}
static void vow_rand_seed(uint64_t s) {
    for (int i = 0; i < 4; i++) { s += 0x9E3779B97F4A7C15ull; uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; vow_rs[i] = z ^ (z >> 31); }
}

static bool vow_slice_eq(const void *a, int64_t an, const void *b, int64_t bn, size_t elem) {
    return an == bn && (an == 0 || memcmp(a, b, (size_t)an * elem) == 0);
}

/* ---------- par for ---------- */
static int vow_ncpu;
static int vow_cpu_count(void) {
#ifdef VOW_WASM
    vow_ncpu = 1;
#else
    if (!vow_ncpu) { long n = sysconf(_SC_NPROCESSORS_ONLN); vow_ncpu = n > 0 ? (int)n : 1; }
#endif
    return vow_ncpu;
}
static int64_t vow_nchunks(int64_t lo, int64_t hi) {
    int64_t n = hi - lo, c = 4 * (int64_t)vow_cpu_count();
    if (n <= 0) return 0;
    return n < c ? n : c;
}
static inline void vow_split(int64_t lo, int64_t hi, int64_t nc, int64_t k, int64_t *a, int64_t *b) {
    int64_t n = hi - lo, q = n / nc, r = n % nc;   /* n*k/nc without overflow */
    *a = lo + q * k + r * k / nc;
    *b = lo + q * (k + 1) + r * (k + 1) / nc;
}

#if defined(VOW_WASM)
static void vow_par_run(void *ctx, size_t n, void (*fn)(void *, size_t)) {   /* one core in a page */
    for (size_t k = 0; k < n; k++) fn(ctx, k);
}
#elif defined(__APPLE__)
static void vow_par_run(void *ctx, size_t n, void (*fn)(void *, size_t)) {
    if (n == 0) return;
    dispatch_apply_f(n, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ctx, fn);
}
#else
typedef struct { void *ctx; void (*fn)(void *, size_t); size_t n; size_t next; } VowParJob;
static void *vow_par_worker(void *p) {
    VowParJob *j = (VowParJob *)p;
    for (;;) {
        size_t k = __atomic_fetch_add(&j->next, 1, __ATOMIC_RELAXED);
        if (k >= j->n) break;
        j->fn(j->ctx, k);
    }
    return NULL;
}
static void vow_par_run(void *ctx, size_t n, void (*fn)(void *, size_t)) {
    if (n == 0) return;
    VowParJob job = { ctx, fn, n, 0 };
    int nt = vow_cpu_count() - 1;
    if ((size_t)nt > n - 1) nt = (int)(n - 1);
    pthread_t th[256];
    if (nt > 256) nt = 256;
    for (int i = 0; i < nt; i++) pthread_create(&th[i], NULL, vow_par_worker, &job);
    vow_par_worker(&job);
    for (int i = 0; i < nt; i++) pthread_join(th[i], NULL);
}
#endif

#endif
