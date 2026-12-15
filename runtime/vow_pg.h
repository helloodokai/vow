/* Postgres behind the same db_* functions: db_open("postgres://user:pass@host:5432/name") picks it.
 * libpq is loaded when the first Postgres database is opened, so programs build without its headers and
 * SQLite-only programs never need it (Mac: brew install libpq; Linux: libpq5; Windows: libpq.dll on PATH).
 *
 * Same rules as SQLite: ? placeholders (rewritten to $1, $2 ... outside quotes and comments), every value
 * bound as text, rows back as a JSON array of objects. Numbers, booleans and json/jsonb columns come back
 * as JSON values, NULL as null, everything else as text.
 *
 * TLS: a remote host with no sslmode in the URL gets sslmode=verify-full with the system's certificates
 * (libpq 16 and later) or sslmode=require on older libpq, never a silent plaintext fallback.
 * Db tables: Postgres has no per-statement authorizer, so a function that names tables in its Db effect
 * is refused; Db(read) runs each query in a read-only transaction, which the server enforces.
 * Included by vow_std.h inside the SQLite block, after the JSON row buffer helpers.
 */
#if defined(_WIN32)
#define vow_pg_dlopen(n) ((void *)LoadLibraryA(n))
#define vow_pg_dlsym(h, s) ((void *)GetProcAddress((HMODULE)(h), s))
#else
#include <dlfcn.h>
#define vow_pg_dlopen(n) dlopen(n, RTLD_NOW | RTLD_LOCAL)
#define vow_pg_dlsym(h, s) dlsym(h, s)
#endif

typedef struct {
    void *(*connectdb)(const char *);
    int (*status)(const void *);
    char *(*errorMessage)(const void *);
    void (*finish)(void *);
    void *(*exec)(void *, const char *);
    void *(*execParams)(void *, const char *, int, const unsigned int *, const char *const *, const int *, const int *, int);
    int (*resultStatus)(const void *);
    char *(*resultErrorMessage)(const void *);
    int (*ntuples)(const void *);
    int (*nfields)(const void *);
    char *(*fname)(const void *, int);
    unsigned int (*ftype)(const void *, int);
    int (*getisnull)(const void *, int, int);
    char *(*getvalue)(const void *, int, int);
    int (*getlength)(const void *, int, int);
    char *(*cmdTuples)(void *);
    void (*clear)(void *);
    int (*libVersion)(void);
} VowPq;
static VowPq vow_pq;
static int vow_pq_state;     /* 0 not tried, 1 loaded, -1 missing */
static int64_t vow_pg_changes[VOW_DB_MAX];

static bool vow_pq_load(void) {
    if (vow_pq_state) return vow_pq_state > 0;
    static const char *names[] = {
#if defined(_WIN32)
        "libpq.dll",
#elif defined(__APPLE__)
        "/opt/homebrew/opt/libpq/lib/libpq.5.dylib", "/usr/local/opt/libpq/lib/libpq.5.dylib",
        "/opt/homebrew/opt/postgresql@18/lib/postgresql/libpq.5.dylib", "/opt/homebrew/opt/postgresql@17/lib/postgresql/libpq.5.dylib",
        "/opt/homebrew/opt/postgresql@16/lib/postgresql/libpq.5.dylib", "/usr/local/opt/postgresql@17/lib/postgresql/libpq.5.dylib",
        "/Applications/Postgres.app/Contents/Versions/latest/lib/libpq.5.dylib", "libpq.5.dylib",
#else
        "libpq.so.5", "libpq.so",
#endif
        NULL };
    void *h = NULL;
    for (int i = 0; names[i] && !h; i++) h = vow_pg_dlopen(names[i]);
    vow_pq_state = -1;
    if (!h) return false;
#define VOW_PQ_SYM(f, n) if (!(*(void **)&vow_pq.f = vow_pg_dlsym(h, n))) return false;
    VOW_PQ_SYM(connectdb, "PQconnectdb") VOW_PQ_SYM(status, "PQstatus") VOW_PQ_SYM(errorMessage, "PQerrorMessage")
    VOW_PQ_SYM(finish, "PQfinish") VOW_PQ_SYM(exec, "PQexec") VOW_PQ_SYM(execParams, "PQexecParams")
    VOW_PQ_SYM(resultStatus, "PQresultStatus") VOW_PQ_SYM(resultErrorMessage, "PQresultErrorMessage")
    VOW_PQ_SYM(ntuples, "PQntuples") VOW_PQ_SYM(nfields, "PQnfields") VOW_PQ_SYM(fname, "PQfname")
    VOW_PQ_SYM(ftype, "PQftype") VOW_PQ_SYM(getisnull, "PQgetisnull") VOW_PQ_SYM(getvalue, "PQgetvalue")
    VOW_PQ_SYM(getlength, "PQgetlength") VOW_PQ_SYM(cmdTuples, "PQcmdTuples") VOW_PQ_SYM(clear, "PQclear")
    VOW_PQ_SYM(libVersion, "PQlibVersion")
#undef VOW_PQ_SYM
    vow_pq_state = 1;
    return true;
}

static bool vow_pg_url(VS_u8 p) {
    return (p.len >= 11 && memcmp(p.ptr, "postgres://", 11) == 0) || (p.len >= 13 && memcmp(p.ptr, "postgresql://", 13) == 0);
}
/* the host part of postgres://user:pass@host:port/db?..., for deciding whether TLS is needed */
static bool vow_pg_local(const char *u) {
    const char *s = strstr(u, "://"); s = s ? s + 3 : u;
    const char *end = s + strcspn(s, "/?");
    const char *at = NULL;
    for (const char *q = s; q < end; q++) if (*q == '@') at = q;
    const char *h = at ? at + 1 : s;
    size_t n = (size_t)(end - h);
    const char *colon = memchr(h, ':', n); if (colon && *h != '[') n = (size_t)(colon - h);
    if (n == 0) return true;                                           /* no host: a Unix socket */
    return (n == 9 && strncmp(h, "localhost", 9) == 0) || (n == 9 && strncmp(h, "127.0.0.1", 9) == 0) ||
           (n == 5 && strncmp(h, "[::1]", 5) == 0) || (n >= 3 && strncmp(h, "%2F", 3) == 0);
}

static int64_t vow_pg_open(VS_u8 url, int slot) {
    if (!vow_pq_load()) {
        snprintf(vow_db_open_err, sizeof vow_db_open_err, "Postgres needs libpq: brew install libpq (Mac), "
                 "apt install libpq5 (Linux), or put libpq.dll on PATH (Windows)");
        return -1;
    }
    size_t n = (size_t)url.len;
    char *u = (char *)malloc(n + 96); memcpy(u, url.ptr, n); u[n] = 0;
    if (!strstr(u, "connect_timeout=")) { strcat(u, strchr(u, '?') ? "&" : "?"); strcat(u, "connect_timeout=10"); }
    if (!strstr(u, "sslmode=") && !vow_pg_local(u)) {
        const char *mode = vow_pq.libVersion() >= 160000 ? "sslmode=verify-full&sslrootcert=system" : "sslmode=require";
        strcat(u, strchr(u, '?') ? "&" : "?"); strcat(u, mode);
    }
    void *c = vow_pq.connectdb(u);
    memset(u, 0, n); free(u);                          /* the URL may hold a password */
    if (!c || vow_pq.status(c) != 0) {
        snprintf(vow_db_open_err, sizeof vow_db_open_err, "%s", c ? vow_pq.errorMessage(c) : "out of memory");
        size_t l = strlen(vow_db_open_err); while (l && (vow_db_open_err[l - 1] == '\n' || vow_db_open_err[l - 1] == ' ')) vow_db_open_err[--l] = 0;
        if (c) vow_pq.finish(c);
        return -1;
    }
    vow_pgs[slot] = c; vow_db_errs[slot][0] = 0; vow_pg_changes[slot] = 0;
    { void *r = vow_pq.exec(c, "SET client_min_messages TO warning"); if (r) vow_pq.clear(r); }
    return slot;
}

/* ? -> $1, $2 ... outside '...', "...", $tag$...$tag$, -- and block comments; returns the count */
static int vow_pg_sql(VS_u8 sql, VowDbBuf *b) {
    int k = 0; const char *s = (const char *)sql.ptr; int64_t n = sql.len;
    for (int64_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\'' || c == '"') {
            int64_t j = i + 1; while (j < n && s[j] != c) j++;
            vow_dbb(b, s + i, (size_t)(j < n ? j - i + 1 : n - i)); i = j; continue;
        }
        if (c == '-' && i + 1 < n && s[i + 1] == '-') {
            int64_t j = i; while (j < n && s[j] != '\n') j++;
            vow_dbb(b, s + i, (size_t)(j - i)); i = j - 1; continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            int64_t j = i + 2; while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '/')) j++;
            j = j + 1 < n ? j + 2 : n; vow_dbb(b, s + i, (size_t)(j - i)); i = j - 1; continue;
        }
        if (c == '$') {                                  /* dollar quoting: $$...$$ or $tag$...$tag$ */
            int64_t j = i + 1; while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
            if (j < n && s[j] == '$' && !(j > i + 1 && isdigit((unsigned char)s[i + 1]))) {
                size_t tl = (size_t)(j - i + 1); int64_t e = j + 1;
                while (e + (int64_t)tl <= n && memcmp(s + e, s + i, tl) != 0) e++;
                e = e + (int64_t)tl <= n ? e + (int64_t)tl : n;
                vow_dbb(b, s + i, (size_t)(e - i)); i = e - 1; continue;
            }
        }
        if (c == '?') { char p[16]; int l = snprintf(p, sizeof p, "$%d", ++k); vow_dbb(b, p, (size_t)l); continue; }
        vow_dbb(b, &c, 1);
    }
    vow_dbb(b, "", 0); b->p[b->n] = 0;
    return k;
}

static void vow_pg_err(int64_t h, const char *m) {
    if (m && strncmp(m, "ERROR:  ", 8) == 0) m += 8;          /* "relation \"x\" does not exist", like SQLite's messages */
    snprintf(vow_db_errs[h], 512, "%.*s", m && *m ? (int)strcspn(m, "\n") : 14, m && *m ? m : "Postgres error");
    size_t l = strlen(vow_db_errs[h]); while (l && (vow_db_errs[h][l - 1] == '\n' || vow_db_errs[h][l - 1] == ' ')) vow_db_errs[h][--l] = 0;
}
/* Db tables cannot be checked by Postgres; Db(read) alone becomes a read-only transaction */
static void vow_pg_scope(const char *scope, bool *ro, VOW_LOCP) {
    *ro = false;
    if (!scope || !*scope) return;
    bool writes = false;
    for (const char *s = scope; *s; ) {
        const char *c = strchr(s, ','); size_t l = c ? (size_t)(c - s) : strlen(s);
        const char *colon = memchr(s, ':', l);
        if (!colon || !(l - (size_t)(colon - s) == 2 && colon[1] == '*'))
            vow_panic("Db tables are checked for SQLite only; for Postgres give this function plain Db, or Db(read)", vf_, vl_);
        if (memchr(s, 'w', (size_t)(colon - s))) writes = true;
        s += l; if (*s == ',') s++;
    }
    *ro = !writes;
}
/* run one statement; NULL and db_error set on failure. no params and not read-only: several statements may run */
static void *vow_pg_run(int64_t h, VS_u8 sql, VowList *params, bool ro) {
    void *c = vow_pgs[h];
    VowDbBuf b = { NULL, 0, 0 };
    int want = vow_pg_sql(sql, &b);
    vow_db_errs[h][0] = 0;
    if (want != params->len && !(params->len == 0 && want == 0)) {
        char m[200]; snprintf(m, sizeof m, "SQL has %d ? placeholders but %lld params were given", want, (long long)params->len);
        vow_pg_err(h, m); free(b.p); return NULL;
    }
    if (ro) { void *r = vow_pq.exec(c, "BEGIN READ ONLY"); if (r) vow_pq.clear(r); }
    void *r;
    if (params->len == 0 && !ro) r = vow_pq.exec(c, b.p);
    else {
        VS_u8 *ps = (VS_u8 *)params->ptr;
        char **vals = (char **)calloc((size_t)params->len + 1, sizeof(char *));
        for (int64_t i = 0; i < params->len; i++) {
            vals[i] = (char *)malloc((size_t)ps[i].len + 1);
            if (ps[i].len) memcpy(vals[i], ps[i].ptr, (size_t)ps[i].len);
            vals[i][ps[i].len] = 0;
        }
        r = vow_pq.execParams(c, b.p, (int)params->len, NULL, (const char *const *)vals, NULL, NULL, 0);
        for (int64_t i = 0; i < params->len; i++) free(vals[i]);
        free(vals);
    }
    free(b.p);
    int st = r ? vow_pq.resultStatus(r) : 7;
    if (ro) { void *e = vow_pq.exec(c, st == 1 || st == 2 ? "COMMIT" : "ROLLBACK"); if (e) vow_pq.clear(e); }
    if (st != 1 && st != 2) {                         /* COMMAND_OK, TUPLES_OK */
        vow_pg_err(h, st == 0 ? "empty SQL statement" : r ? vow_pq.resultErrorMessage(r) : vow_pq.errorMessage(c));
        if (r) vow_pq.clear(r);
        return NULL;
    }
    const char *t = vow_pq.cmdTuples(r); vow_pg_changes[h] = t && *t ? strtoll(t, NULL, 10) : 0;
    return r;
}
static bool vow_pg_exec(int64_t h, VS_u8 sql, VowList *params, const char *scope, VOW_LOCP) {
    bool ro; vow_pg_scope(scope, &ro, vf_, vl_);
    void *r = vow_pg_run(h, sql, params, ro);
    if (!r) return false;
    vow_pq.clear(r); return true;
}
static VS_u8 vow_pg_query(VowArena *a, int64_t h, VS_u8 sql, VowList *params, const char *scope, VOW_LOCP) {
    VS_u8 none = { NULL, 0 };
    bool ro; vow_pg_scope(scope, &ro, vf_, vl_);
    void *r = vow_pg_run(h, sql, params, ro);
    if (!r) return none;
    VowDbBuf b = { NULL, 0, 0 }; vow_dbb(&b, "[", 1);
    int rows = vow_pq.ntuples(r), nc = vow_pq.nfields(r);
    for (int i = 0; i < rows; i++) {
        if (i) vow_dbb(&b, ",", 1);
        vow_dbb(&b, "{", 1);
        for (int k = 0; k < nc; k++) {
            if (k) vow_dbb(&b, ",", 1);
            const char *nm = vow_pq.fname(r, k); vow_dbb_q(&b, (const unsigned char *)nm, strlen(nm)); vow_dbb(&b, ":", 1);
            if (vow_pq.getisnull(r, i, k)) { vow_dbb(&b, "null", 4); continue; }
            const char *v = vow_pq.getvalue(r, i, k); size_t vl = (size_t)vow_pq.getlength(r, i, k);
            switch (vow_pq.ftype(r, k)) {
            case 16: vow_dbb(&b, v[0] == 't' ? "true" : "false", v[0] == 't' ? 4 : 5); break;      /* bool */
            case 20: case 21: case 23: case 26: case 700: case 701: case 1700:                     /* ints, floats, numeric */
                if (strspn(v, "0123456789+-.eE") == vl) vow_dbb(&b, v, vl); else vow_dbb_q(&b, (const unsigned char *)v, vl);
                break;
            case 114: case 3802: vow_dbb(&b, v, vl); break;                                        /* json, jsonb */
            default: vow_dbb_q(&b, (const unsigned char *)v, vl);
            }
        }
        vow_dbb(&b, "}", 1);
    }
    vow_pq.clear(r); vow_dbb(&b, "]", 1);
    VS_u8 out = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(out.ptr, b.p, b.n); free(b.p);
    return out;
}
static int64_t vow_pg_last_id(int64_t h) {
    void *r = vow_pq.exec(vow_pgs[h], "SELECT lastval()");
    int64_t id = 0;
    if (r && vow_pq.resultStatus(r) == 2 && vow_pq.ntuples(r) == 1) id = strtoll(vow_pq.getvalue(r, 0, 0), NULL, 10);
    if (r) vow_pq.clear(r);
    return id;
}
