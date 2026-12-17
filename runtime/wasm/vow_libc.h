/* vow_libc.h - the small part of a C library that a Vow program needs, for WebAssembly.
   Included by vow_rt.h instead of the system headers when VOW_WASM is set. There is no
   libc in a browser: memory comes straight from wasm memory, and everything that reaches
   the outside (output, files, clock, number formatting) is a call into vow.js. */
#ifndef VOW_LIBC_H
#define VOW_LIBC_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <limits.h>

#define VOW_JS(name) __attribute__((import_module("vow"), import_name(name)))
VOW_JS("write") void vow_js_write(int fd, const void *p, size_t n);
VOW_JS("exit") __attribute__((noreturn)) void vow_js_exit(int code);
VOW_JS("now_ms") double vow_js_now_ms(void);
VOW_JS("time") double vow_js_time(void);
VOW_JS("tz_offset") double vow_js_tz_offset(double secs);         /* the page's zone at that moment: seconds east of UTC */
VOW_JS("fmt_f64") int vow_js_fmt_f64(double v, int g, int digits, char *out, int cap);
VOW_JS("parse_f64") double vow_js_parse_f64(const char *s, int *used);
VOW_JS("take") void vow_js_take(void *dst);                       /* copy the last result of the calls below */
VOW_JS("arg_count") int vow_js_arg_count(void);
VOW_JS("arg") int vow_js_arg(int i);                              /* -> length; then take */
VOW_JS("fs_stat") double vow_js_fs_stat(const char *path);        /* -1 missing, -2 folder, else size */
VOW_JS("fs_read") double vow_js_fs_read(const char *path);        /* -> length or -1; then take */
VOW_JS("fs_list") double vow_js_fs_list(const char *path);        /* names joined by \n -> length or -1; then take */
VOW_JS("fs_write") int vow_js_fs_write(const char *path, const void *p, size_t n, int append);
VOW_JS("fs_mkdir") int vow_js_fs_mkdir(const char *path);
VOW_JS("fs_remove") int vow_js_fs_remove(const char *path);
VOW_JS("fs_real") int vow_js_fs_real(const char *path);           /* absolute path -> length or -1; then take */
VOW_JS("sin") double sin(double);
VOW_JS("cos") double cos(double);
VOW_JS("exp") double exp(double);
VOW_JS("log") double log(double);
VOW_JS("pow") double pow(double, double);
#define sqrt __builtin_sqrt
#define floor __builtin_floor
#define ceil __builtin_ceil
#define fabs __builtin_fabs

typedef long ssize_t;
typedef long long time_t;
typedef int pid_t;
#define EOF (-1)
#define PATH_MAX 1024

/* ---------- errors and exit ---------- */
static int errno;
#define ENOENT 2
#define EEXIST 17
#define ERANGE 34
static const char *strerror(int e) { return e == ENOENT ? "No such file or directory" : e == EEXIST ? "File exists" : e == ERANGE ? "Result too large" : "Error"; }
__attribute__((noreturn)) static void exit(int code) { vow_js_exit(code); }
__attribute__((noreturn)) static void _exit(int code) { vow_js_exit(code); }
static char *getenv(const char *name) { (void)name; return NULL; }

/* ---------- memory: size classes of powers of two, each with a free list ---------- */
extern unsigned char __heap_base;
static uintptr_t vow_heap_top;
static void *vow_free_lists[48];
typedef struct { size_t cls; size_t pad[3]; } VowBlock;           /* 16 bytes keep the payload 16-aligned */

static void *malloc(size_t n) {
    size_t cls = 4;
    while (((size_t)1 << cls) < n + sizeof(VowBlock)) cls++;
    if (vow_free_lists[cls]) {
        VowBlock *b = (VowBlock *)vow_free_lists[cls];
        vow_free_lists[cls] = *(void **)(b + 1);
        return b + 1;
    }
    if (!vow_heap_top) vow_heap_top = ((uintptr_t)&__heap_base + 15) & ~(uintptr_t)15;
    size_t size = (size_t)1 << cls;
    uintptr_t end = vow_heap_top + size, have = __builtin_wasm_memory_size(0) * 65536;
    if (end < vow_heap_top) return NULL;
    if (end > have && __builtin_wasm_memory_grow(0, (end - have + 65535) / 65536) == (size_t)-1) return NULL;
    VowBlock *b = (VowBlock *)vow_heap_top;
    vow_heap_top = end;
    b->cls = cls;
    return b + 1;
}
static void free(void *p) {
    if (!p) return;
    VowBlock *b = (VowBlock *)p - 1;
    *(void **)p = vow_free_lists[b->cls];
    vow_free_lists[b->cls] = b;
}
void *memcpy(void *d, const void *s, size_t n);
static void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    size_t have = ((size_t)1 << ((VowBlock *)p - 1)->cls) - sizeof(VowBlock);
    if (n <= have) return p;
    void *q = malloc(n);
    if (q) { memcpy(q, p, have); free(p); }
    return q;
}
void *memset(void *d, int c, size_t n);
static void *calloc(size_t n, size_t es) {
    if (es && n > (size_t)-1 / es) return NULL;
    void *p = malloc(n * es);
    if (p) memset(p, 0, n * es);
    return p;
}

/* the compiler may call these four itself, so they are real functions */
void *memcpy(void *d, const void *s, size_t n) { return __builtin_memcpy(d, s, n); }
void *memmove(void *d, const void *s, size_t n) { return __builtin_memmove(d, s, n); }
void *memset(void *d, int c, size_t n) { return __builtin_memset(d, c, n); }
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}
static void *memchr(const void *p, int c, size_t n) {
    const unsigned char *s = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) if (s[i] == (unsigned char)c) return (void *)(s + i);
    return NULL;
}
static size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static char *strchr(const char *s, int c) { for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }
static int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) { if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i]; if (!a[i]) break; }
    return 0;
}
static int strcmp(const char *a, const char *b) { return strncmp(a, b, (size_t)-1); }
static char *strstr(const char *h, const char *n) {
    size_t k = strlen(n);
    for (; *h; h++) if (!strncmp(h, n, k)) return (char *)h;
    return k ? NULL : (char *)h;
}
static char *strpbrk(const char *s, const char *set) { for (; *s; s++) if (strchr(set, *s)) return (char *)s; return NULL; }
static int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
    return 0;
}
static int strcasecmp(const char *a, const char *b) { return strncasecmp(a, b, (size_t)-1); }
static int isalnum(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int isdigit(int c) { return c >= '0' && c <= '9'; }
static int isupper(int c) { return c >= 'A' && c <= 'Z'; }
static int islower(int c) { return c >= 'a' && c <= 'z'; }
static int isalpha(int c) { return isupper(c) || islower(c); }
static int tolower(int c) { return isupper(c) ? c + 32 : c; }
static int toupper(int c) { return islower(c) ? c - 32 : c; }

/* insertion sort: list_dir is its only caller, and vow.js already lists names in order */
static void vow_swap_bytes(unsigned char *a, unsigned char *b, size_t n) { while (n--) { unsigned char t = *a; *a++ = *b; *b++ = t; } }
static void qsort(void *base, size_t n, size_t es, int (*cmp)(const void *, const void *)) {
    unsigned char *a = (unsigned char *)base;
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && cmp(a + (j - 1) * es, a + j * es) > 0; j--) vow_swap_bytes(a + (j - 1) * es, a + j * es, es);
}

/* ---------- numbers from text ---------- */
static long long strtoll(const char *s, char **end, int base) {
    (void)base;
    const char *p = s;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
    bool neg = *p == '-';
    if (*p == '-' || *p == '+') p++;
    const char *digits = p;
    unsigned long long v = 0, lim = neg ? (unsigned long long)LLONG_MAX + 1 : (unsigned long long)LLONG_MAX;
    bool over = false;
    for (; *p >= '0' && *p <= '9'; p++) {
        unsigned d = (unsigned)(*p - '0');
        if (v > (lim - d) / 10) over = true; else v = v * 10 + d;
    }
    if (p == digits) p = s;
    if (end) *end = (char *)p;
    if (over) { errno = ERANGE; return neg ? LLONG_MIN : LLONG_MAX; }
    return neg ? (long long)(0 - v) : (long long)v;
}
static double strtod(const char *s, char **end) {
    int used = 0;
    double v = vow_js_parse_f64(s, &used);
    if (end) *end = (char *)s + used;
    return v;
}

/* ---------- formatted text: the conversions the runtime uses (d i u x o s c f g, width, precision) ---------- */
static int vsnprintf(char *out, size_t cap, const char *fmt, va_list ap) {
    size_t n = 0;
#define VOW_PUT(ch) do { if (n + 1 < cap) out[n] = (ch); n++; } while (0)
    for (const char *f = fmt; *f; f++) {
        if (*f != '%') { VOW_PUT(*f); continue; }
        f++;
        bool zero = false, left = false;
        for (; *f == '0' || *f == '-'; f++) { if (*f == '0') zero = true; else left = true; }
        int width = 0, prec = -1, longs = 0;
        if (*f == '*') { width = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0'); }
        for (; *f == 'l' || *f == 'z' || *f == 'h'; f++) if (*f != 'h') longs++;
        char tmp[400]; const char *s = tmp; int len = 0;
        switch (*f) {
        case 'd': case 'i': case 'u': case 'x': case 'o': {
            unsigned long long v; bool neg = false;
            if (*f == 'd' || *f == 'i') {
                long long x = longs >= 2 ? va_arg(ap, long long) : longs ? va_arg(ap, long) : va_arg(ap, int);
                neg = x < 0; v = neg ? 0 - (unsigned long long)x : (unsigned long long)x;
            } else v = longs >= 2 ? va_arg(ap, unsigned long long) : longs ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            unsigned base = *f == 'x' ? 16 : *f == 'o' ? 8 : 10;
            char d[24]; int k = 0;
            do { d[k++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
            if (neg) tmp[len++] = '-';
            for (int pad = width - k - neg; zero && pad > 0; pad--) tmp[len++] = '0';
            while (k) tmp[len++] = d[--k];
            break;
        }
        case 'c': tmp[len++] = (char)va_arg(ap, int); break;
        case 's': s = va_arg(ap, const char *); len = (int)strlen(s); if (prec >= 0 && prec < len) len = prec; break;
        case 'f': case 'g': len = vow_js_fmt_f64(va_arg(ap, double), *f == 'g', prec < 0 ? 6 : prec, tmp, sizeof tmp); break;
        case '%': tmp[len++] = '%'; break;
        default: tmp[len++] = '?'; break;
        }
        if (!left) for (int pad = width - len; pad > 0; pad--) VOW_PUT(' ');
        for (int i = 0; i < len; i++) VOW_PUT(s[i]);
        if (left) for (int pad = width - len; pad > 0; pad--) VOW_PUT(' ');
    }
    if (cap) out[n < cap ? n : cap - 1] = 0;
#undef VOW_PUT
    return (int)n;
}
static int snprintf(char *out, size_t cap, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int n = vsnprintf(out, cap, fmt, ap); va_end(ap); return n;
}
static int sprintf(char *out, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int n = vsnprintf(out, (size_t)INT_MAX, fmt, ap); va_end(ap); return n;
}

/* ---------- streams: stdout and stderr go to the page; stdin is empty; files are vow.js's ---------- */
typedef struct FILE { int fd; char path[PATH_MAX]; unsigned char *data; size_t len, pos; bool append; } FILE;
static FILE vow_stdin_f = { 0 }, vow_stdout_f = { 1 }, vow_stderr_f = { 2 };
#define stdin (&vow_stdin_f)
#define stdout (&vow_stdout_f)
#define stderr (&vow_stderr_f)
static ssize_t write(int fd, const void *p, size_t n) { vow_js_write(fd, p, n); return (ssize_t)n; }
static int fprintf(FILE *fp, const char *fmt, ...) {
    char b[2048]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    vow_js_write(fp->fd, b, n < (int)sizeof b ? (size_t)n : sizeof b - 1);
    return n;
}
static int printf(const char *fmt, ...) {
    char b[2048]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    vow_js_write(1, b, n < (int)sizeof b ? (size_t)n : sizeof b - 1);
    return n;
}
static int fflush(FILE *fp) { (void)fp; return 0; }
static int getchar(void) { return EOF; }
static ssize_t getline(char **line, size_t *cap, FILE *fp) { (void)line; (void)cap; (void)fp; return -1; }

static FILE *fopen(const char *path, const char *mode) {
    if (strlen(path) >= PATH_MAX) return NULL;
    FILE *fp = (FILE *)malloc(sizeof(FILE));
    memset(fp, 0, sizeof *fp);
    fp->fd = 3;
    memcpy(fp->path, path, strlen(path) + 1);
    if (mode[0] == 'r') {
        double n = vow_js_fs_read(path);
        if (n < 0) { free(fp); errno = ENOENT; return NULL; }
        fp->len = (size_t)n;
        fp->data = (unsigned char *)malloc(fp->len + 1);
        vow_js_take(fp->data);
    } else {
        fp->append = mode[0] == 'a';
        if (vow_js_fs_write(path, "", 0, fp->append) != 0) { free(fp); errno = ENOENT; return NULL; }
    }
    return fp;
}
static size_t fread(void *dst, size_t es, size_t count, FILE *fp) {
    size_t want = es * count, have = fp->len - fp->pos;
    if (want > have) want = have;
    if (want) memcpy(dst, fp->data + fp->pos, want);
    fp->pos += want;
    return es ? want / es : 0;
}
static size_t fwrite(const void *p, size_t es, size_t count, FILE *fp) {
    if (fp->fd < 3) vow_js_write(fp->fd, p, es * count);
    else vow_js_fs_write(fp->path, p, es * count, 1);
    return count;
}
static int fputc(int c, FILE *fp) { char ch = (char)c; fwrite(&ch, 1, 1, fp); return c; }
static int fputs(const char *s, FILE *fp) { fwrite(s, 1, strlen(s), fp); return 0; }
static int fclose(FILE *fp) { if (fp->fd >= 3) { free(fp->data); free(fp); } return 0; }

/* ---------- folders ---------- */
struct stat { long long st_size; int st_mode; };
#define S_IFDIR 0040000
#define S_ISDIR(m) (((m) & S_IFDIR) != 0)
static int stat(const char *path, struct stat *st) {
    double n = vow_js_fs_stat(path);
    if (n == -1) { errno = ENOENT; return -1; }
    st->st_mode = n == -2 ? S_IFDIR : 0;
    st->st_size = n < 0 ? 0 : (long long)n;
    return 0;
}
static int mkdir(const char *path, int mode) { (void)mode; int r = vow_js_fs_mkdir(path); if (r) errno = r; return r ? -1 : 0; }
static int remove(const char *path) { return vow_js_fs_remove(path) == 0 ? 0 : -1; }
static int rmdir(const char *path) { return remove(path); }
static char *realpath(const char *path, char *out) {
    int n = vow_js_fs_real(path);
    if (n < 0 || n >= PATH_MAX) return NULL;
    vow_js_take(out); out[n] = 0;
    return out;
}
struct dirent { char d_name[256]; };
typedef struct DIR { char *names; size_t len, pos; struct dirent e; } DIR;
static DIR *opendir(const char *path) {
    double n = vow_js_fs_list(path);
    if (n < 0) { errno = ENOENT; return NULL; }
    DIR *d = (DIR *)malloc(sizeof(DIR));
    d->names = (char *)malloc((size_t)n + 1);
    vow_js_take(d->names);
    d->len = (size_t)n; d->pos = 0;
    return d;
}
static struct dirent *readdir(DIR *d) {
    if (d->pos >= d->len) return NULL;
    size_t k = 0;
    while (d->pos < d->len && d->names[d->pos] != '\n') { if (k < 255) d->e.d_name[k++] = d->names[d->pos]; d->pos++; }
    d->pos++;
    d->e.d_name[k] = 0;
    return &d->e;
}
static int closedir(DIR *d) { free(d->names); free(d); return 0; }

/* ---------- clock ---------- */
static time_t time(time_t *t) { time_t v = (time_t)vow_js_time(); if (t) *t = v; return v; }

/* ---------- entry point: vow.js calls vow_start; arguments come from the page ---------- */
int main(int argc, char **argv);
__attribute__((export_name("vow_start"))) int vow_start(void) {
    int argc = vow_js_arg_count();
    char **argv = (char **)malloc(sizeof(char *) * (size_t)(argc + 1));
    for (int i = 0; i < argc; i++) {
        int n = vow_js_arg(i);
        argv[i] = (char *)malloc((size_t)n + 1);
        vow_js_take(argv[i]);
        argv[i][n] = 0;
    }
    argv[argc] = NULL;
    return main(argc, argv);
}
#endif
