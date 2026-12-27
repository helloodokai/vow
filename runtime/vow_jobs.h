/* vow_jobs.h - slow work that runs while the program goes on.

   ask_start, ask_json_start, decide_start, http_start and redirect_wait each start one job and return its id at
   once. The result arrives later as one event with that id: from next_event, or from http_next in a server.
   Everything a call can refuse (a host outside the program's Net, a header with a line break) is refused when
   it starts, on the caller's thread, exactly as the waiting form would; only the waiting happens elsewhere.

   Jobs run on up to VOW_JOB_THREADS worker threads, each with its own arena, so they share nothing with the
   program's own memory; a result is copied into the caller's arena when it is taken. A redirect waits on a
   thread of its own, since it may wait for minutes. No Vow code runs on these threads: only the library. */
#ifndef VOW_JOBS_H
#define VOW_JOBS_H
#ifndef VOW_WASM
#include <pthread.h>

#define VOW_JOB_THREADS 8
#define VOW_JOBS_MAX 10000          /* started and not yet taken: a loop starting jobs without reading them stops */
#define VOW_REDIRECT_WAIT_MS 600000 /* ten minutes for the person to sign in */

enum { VJ_ASK = 1, VJ_JSON, VJ_DECIDE, VJ_HTTP, VJ_REDIRECT, VJ_CLASSIFY, VJ_EMBED };
typedef struct VowJob {
    int64_t id; int kind;
    char *in[3]; size_t inn[3];     /* text inputs, the job's own copies */
    VowHttpJob http;                /* VJ_HTTP: checked and prepared on the caller's thread */
    int64_t port, sock;             /* VJ_REDIRECT: the port, listening already */
    const VowLabels *labels;        /* VJ_CLASSIFY: the union's labels (static) */
    long limit;                     /* a model call: how many seconds it may take, as it was when it was started */
    bool ok; int64_t code; char *out; size_t outn;
    int64_t k; double p;            /* VJ_CLASSIFY and VJ_DECIDE: the pick and how sure, at full precision */
    bool fin;                       /* finished: on the done list */
    struct VowJob *next, *all;      /* the todo or done list; every job not yet taken */
} VowJob;

static pthread_mutex_t vow_job_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t vow_job_cv = PTHREAD_COND_INITIALIZER;   /* workers wait here for work */
static pthread_cond_t vow_ev_cv = PTHREAD_COND_INITIALIZER;    /* the event loop waits here for results */
static VowJob *vow_job_todo, *vow_job_todo_end, *vow_job_done, *vow_job_done_end, *vow_job_all;
static int vow_job_threads, vow_job_idle;
static int64_t vow_job_open;        /* started, not yet taken */
static int64_t vow_ev_ids;          /* ids for jobs and timers, so no two things waiting share one */
static int vow_ev_news;             /* results or page calls since the loop last looked */

static int64_t vow_ev_new_id(void) {
    pthread_mutex_lock(&vow_job_mu); int64_t id = ++vow_ev_ids; pthread_mutex_unlock(&vow_job_mu); return id;
}
/* the loop is about to look at everything; whatever arrives after this ends its next wait at once */
static void vow_ev_looking(void) { pthread_mutex_lock(&vow_job_mu); vow_ev_news = 0; pthread_mutex_unlock(&vow_job_mu); }
static bool vow_jobs_waiting(void) {
    pthread_mutex_lock(&vow_job_mu); bool w = vow_job_open > 0; pthread_mutex_unlock(&vow_job_mu); return w;
}
/* wait up to ms for a result (or a poke); returns at once if one is ready */
static void vow_ev_wait(int64_t ms) {
    if (ms <= 0) return;
    pthread_mutex_lock(&vow_job_mu);
    if (!vow_ev_news) {
        struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
        t.tv_sec += (time_t)(ms / 1000); t.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&vow_ev_cv, &vow_job_mu, &t);
    }
    pthread_mutex_unlock(&vow_job_mu);
}

static char *vow_job_dup(const void *p, size_t n) {
    char *s = (char *)malloc(n + 1);
    if (!s) vow_panic("out of memory", "jobs", 0);
    if (n) memcpy(s, p, n);
    s[n] = 0;
    return s;
}
static void vow_job_say(VowJob *j, bool ok, const void *p, size_t n) { j->ok = ok; free(j->out); j->out = vow_job_dup(p, n); j->outn = n; }
static void vow_job_finish(VowJob *j) {
    pthread_mutex_lock(&vow_job_mu);
    if (vow_job_done_end) vow_job_done_end->next = j; else vow_job_done = j;
    vow_job_done_end = j; j->next = NULL; j->fin = true;
    vow_ev_news++; pthread_cond_broadcast(&vow_ev_cv);
    pthread_mutex_unlock(&vow_job_mu);
}

/* ---- the work ---- */
static void vow_job_run(VowArena *a, VowJob *j) {
    VS_u8 x = { (uint8_t *)j->in[0], (int64_t)j->inn[0] }, y = { (uint8_t *)j->in[1], (int64_t)j->inn[1] },
          z = { (uint8_t *)j->in[2], (int64_t)j->inn[2] }, err = { (uint8_t *)"", 0 }, r = err;
    vow_net_timeout = j->limit;
    jmp_buf jb; vow_guard = &jb;
    if (VOW_SETJMP(jb) != 0) {                    /* a stop inside the library ends this job, not the program */
        const char *g = vow_guard_msg; if (!strncmp(g, "panic: ", 7)) g += 7;
        vow_job_say(j, false, g, strlen(g));
        return;
    }
    switch (j->kind) {
    case VJ_ASK: r = vow_ask_core(a, x, y, &err, __FILE__, __LINE__); break;
    case VJ_JSON: err = (VS_u8){ (uint8_t *)"", 0 }; r = vow_ask_json_core(a, x, y, z, &err, __FILE__, __LINE__); break;
    case VJ_DECIDE: {
        VS_u8 yn[2] = { vow_lit("yes"), vow_lit("no") }, none[2] = { vow_lit(""), vow_lit("") };
        double p = 0;
        int64_t k = vow_dec_pick(a, 'Y', x, y, 2, yn, none, (VS_u8){ (uint8_t *)"", 0 }, &p, &err, __FILE__, __LINE__);
        if (k >= 0) { j->p = k == 0 ? p : 1 - p; char t[32]; int n = snprintf(t, sizeof t, "%.4f", j->p); r = ai_copy(a, t, (size_t)n, __FILE__, __LINE__); }
        else if (!err.len) err = vow_lit("decide: the model call failed");
        break;
    }
    case VJ_CLASSIFY: {                           /* asked exactly as classify asks, so recordings match */
        const VowLabels *L = j->labels;
        VS_u8 *labels = (VS_u8 *)vow_arena_alloc(a, L->n, sizeof(VS_u8), __FILE__, __LINE__), *notes = (VS_u8 *)vow_arena_alloc(a, L->n, sizeof(VS_u8), __FILE__, __LINE__);
        for (int i = 0; i < L->n; i++) { labels[i] = ai_cs(L->labels[i]); notes[i] = ai_cs(L->notes[i] ? L->notes[i] : ""); }
        char q[200]; snprintf(q, sizeof q, "Classify the text: pick the %s that fits it.", L->name);
        double p = 0;
        j->k = vow_dec_pick(a, 'C', ai_cs(q), x, L->n, labels, notes, z, &p, &err, __FILE__, __LINE__);
        if (j->k >= 0) { j->p = p; char t[300]; int n = snprintf(t, sizeof t, "%s %.4f", L->labels[j->k], p); r = ai_copy(a, t, (size_t)n, __FILE__, __LINE__); }
        else if (!err.len) err = vow_lit("the model call failed");
        break;
    }
    case VJ_EMBED: {                              /* the vector as a JSON array, every digit kept */
        VS_f64 v = vow_embed_core(a, x, &err, __FILE__, __LINE__);
        if (!err.len) {
            VowMB b = {0}; vmb_str(&b, "[");
            for (int64_t i = 0; i < v.len; i++) { char t[40]; snprintf(t, sizeof t, i ? ",%.17g" : "%.17g", v.ptr[i]); vmb_str(&b, t); }
            vmb_str(&b, "]"); r = ai_copy(a, b.p, b.n, __FILE__, __LINE__); free(b.p);
        }
        break;
    }
    case VJ_HTTP: {
        vow_http_run(&j->http);
        S_HttpResponse h = vow_http_finish(a, &j->http, __FILE__, __LINE__);
        vow_guard = NULL;
        j->code = h.status;
        if (h.status) vow_job_say(j, h.ok, h.body.ptr, (size_t)h.body.len);
        else vow_job_say(j, false, h.error.ptr, (size_t)h.error.len);
        return;
    }
    }
    vow_guard = NULL;
    if (err.len) vow_job_say(j, false, err.ptr, (size_t)err.len);
    else vow_job_say(j, true, r.ptr, (size_t)r.len);
}

static void *vow_job_worker(void *unused) {
    (void)unused;
    VowArena a = vow_arena_new();
    for (;;) {
        pthread_mutex_lock(&vow_job_mu);
        vow_job_idle++;
        while (!vow_job_todo) pthread_cond_wait(&vow_job_cv, &vow_job_mu);
        vow_job_idle--;
        VowJob *j = vow_job_todo; vow_job_todo = j->next; if (!vow_job_todo) vow_job_todo_end = NULL;
        pthread_mutex_unlock(&vow_job_mu);
        VowMark m = vow_arena_mark(&a);
        vow_job_run(&a, j);
        vow_arena_reset(&a, m); vow_arena_trim(&a);
        vow_job_finish(j);
    }
    return NULL;
}

static void vow_redirect_wait_work(VowJob *j);
static void *vow_redirect_thread(void *p) { vow_redirect_wait_work((VowJob *)p); vow_job_finish((VowJob *)p); return NULL; }

static bool vow_job_thread(void *(*fn)(void *), void *arg) {
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8u << 20);
    bool ok = pthread_create(&t, &at, fn, arg) == 0;
    pthread_attr_destroy(&at);
    if (ok) pthread_detach(t);
    return ok;
}

static int64_t vow_job_start(VowJob *j, const char *fn, VOW_LOCP) {
    if (j->kind != VJ_REDIRECT) vow_http_warm();   /* load the HTTP library here, before any worker needs it */
    pthread_mutex_lock(&vow_job_mu);
    if (vow_job_open >= VOW_JOBS_MAX) {
        pthread_mutex_unlock(&vow_job_mu);
        char m[200]; snprintf(m, sizeof m, "%s: %d jobs are waiting to be read; take their results with next_event", fn, VOW_JOBS_MAX);
        vow_panic(m, vf_, vl_);
    }
    j->id = ++vow_ev_ids; vow_job_open++;
    j->all = vow_job_all; vow_job_all = j;
    int64_t id = j->id;
    if (j->kind == VJ_REDIRECT) {
        pthread_mutex_unlock(&vow_job_mu);
        if (!vow_job_thread(vow_redirect_thread, j)) { vow_job_say(j, false, "redirect_wait: no thread to wait on", 35); vow_job_finish(j); }
        return id;
    }
    if (vow_job_todo_end) vow_job_todo_end->next = j; else vow_job_todo = j;
    vow_job_todo_end = j; j->next = NULL;
    if (!vow_job_idle && vow_job_threads < VOW_JOB_THREADS && vow_job_thread(vow_job_worker, NULL)) vow_job_threads++;
    if (!vow_job_threads) vow_job_threads += vow_job_thread(vow_job_worker, NULL);
    pthread_cond_signal(&vow_job_cv);
    pthread_mutex_unlock(&vow_job_mu);
    return id;
}

static VowJob *vow_job_new(int kind, VS_u8 a, VS_u8 b, VS_u8 c) {
    VowJob *j = (VowJob *)calloc(1, sizeof *j);
    if (!j) vow_panic("out of memory", "jobs", 0);
    j->kind = kind;
    j->limit = kind == VJ_DECIDE || kind == VJ_CLASSIFY || kind == VJ_EMBED ? vow_ai_quick_limit() : vow_ai_limit();
    VS_u8 v[3] = { a, b, c };
    for (int i = 0; i < 3; i++) { j->in[i] = vow_job_dup(v[i].ptr, (size_t)v[i].len); j->inn[i] = (size_t)v[i].len; }
    return j;
}

/* take j off the list of jobs not yet taken (vow_job_mu held) */
static void vow_job_unall(VowJob *j) {
    for (VowJob **q = &vow_job_all; *q; q = &(*q)->all) if (*q == j) { *q = j->all; return; }
}
static void vow_job_free(VowJob *j) { for (int i = 0; i < 3; i++) free(j->in[i]); free(j->out); free(j); }
/* a take: wait for job id (started by start, of this kind) to finish, and hand it over; it is no longer an event */
static VowJob *vow_job_wait(int64_t id, int kind, const char *take, const char *start, VOW_LOCP) {
    pthread_mutex_lock(&vow_job_mu);
    VowJob *j = vow_job_all;
    while (j && j->id != id) j = j->all;
    char m[240];
    if (!j || j->kind != kind) {
        pthread_mutex_unlock(&vow_job_mu);
        if (j) snprintf(m, sizeof m, "%s: %lld was not started by %s", take, (long long)id, start);
        else snprintf(m, sizeof m, "%s: nothing is waiting with the id %lld (each result is taken once, by a take or by next_event)", take, (long long)id);
        vow_panic(m, vf_, vl_);
    }
    while (!j->fin) pthread_cond_wait(&vow_ev_cv, &vow_job_mu);
    VowJob *prev = NULL;
    for (VowJob *d = vow_job_done; d && d != j; d = d->next) prev = d;
    if (prev) prev->next = j->next; else vow_job_done = j->next;
    if (vow_job_done_end == j) vow_job_done_end = prev;
    vow_job_open--; vow_job_unall(j);
    pthread_mutex_unlock(&vow_job_mu);
    return j;
}

/* the next finished job, copied into a: 0 when none has finished */
static int vow_job_take(VowArena *a, int64_t *id, VS_u8 *kind, VS_u8 *text, bool *ok, int64_t *code, VOW_LOCP) {
    pthread_mutex_lock(&vow_job_mu);
    VowJob *j = vow_job_done;
    if (j) { vow_job_done = j->next; if (!vow_job_done) vow_job_done_end = NULL; vow_job_open--; vow_job_unall(j); }
    pthread_mutex_unlock(&vow_job_mu);
    if (!j) return 0;
    *id = j->id; *ok = j->ok; *code = j->code;
    *kind = j->kind == VJ_HTTP ? vow_lit("http") : j->kind == VJ_REDIRECT ? vow_lit("redirect") : vow_lit("answer");
    *text = vow_str_new(a, (int64_t)j->outn, vf_, vl_);
    if (j->outn) memcpy(text->ptr, j->out, j->outn);
    vow_job_free(j);
    return 1;
}

/* ---- the library functions ---- */
static int64_t vow_ask_start(VS_u8 sys, VS_u8 prompt, VOW_LOCP) {
    return vow_job_start(vow_job_new(VJ_ASK, sys, prompt, vow_lit("")), "ask_start", vf_, vl_);
}
static int64_t vow_ask_json_start(VS_u8 sys, VS_u8 prompt, VS_u8 shape, VOW_LOCP) {
    return vow_job_start(vow_job_new(VJ_JSON, sys, prompt, shape), "ask_json_start", vf_, vl_);
}
static int64_t vow_decide_start(VS_u8 question, VS_u8 text, VOW_LOCP) {
    if (vow_shot_cap) return 0;                   /* while worked examples are made nothing is asked */
    return vow_job_start(vow_job_new(VJ_DECIDE, question, text, vow_lit("")), "decide_start", vf_, vl_);
}
/* the take for each: wait for that one result. A failed call prints why and gives what the plain call gives. */
static double vow_decide_take(int64_t id, VOW_LOCP) {
    if (vow_shot_cap) return -1;
    VowJob *j = vow_job_wait(id, VJ_DECIDE, "decide_take", "decide_start", vf_, vl_);
    double p = j->ok ? j->p : -1;
    if (!j->ok) vow_dec_warn("decide", (VS_u8){ (uint8_t *)j->out, (int64_t)j->outn });
    vow_job_free(j);
    return p;
}
/* classify_start(Union, text): the worked examples are made here, on the caller's thread, as classify makes them */
static int64_t vow_classify_start(const VowLabels *L, VS_u8 text, VOW_LOCP) {
    if (vow_shot_cap) {
        if (!vow_shot_cap->got && !strcmp(vow_shot_cap->name, L->name)) { vmb_raw(&vow_shot_cap->text, text); vow_shot_cap->got = true; }
        return 0;
    }
    VS_u8 shots = L->shots ? L->shots() : (VS_u8){ (uint8_t *)"", 0 };
    VowJob *j = vow_job_new(VJ_CLASSIFY, text, vow_lit(""), shots);
    j->labels = L;
    return vow_job_start(j, "classify_start", vf_, vl_);
}
static int64_t vow_classify_take(const VowLabels *L, int64_t id, double *p, VOW_LOCP) {
    *p = 0;
    if (vow_shot_cap) return -1;
    VowJob *j = vow_job_wait(id, VJ_CLASSIFY, "classify_take", "classify_start", vf_, vl_);
    if (j->labels != L) {
        char m[300]; snprintf(m, sizeof m, "classify_take: %lld was started to pick a %s, not a %s", (long long)id, j->labels->name, L->name);
        vow_job_free(j); vow_panic(m, vf_, vl_);
    }
    int64_t k = j->ok ? j->k : -1;
    if (k >= 0) *p = j->p;
    else { char w[160]; snprintf(w, sizeof w, "classify %s", L->name); vow_dec_warn(w, (VS_u8){ (uint8_t *)j->out, (int64_t)j->outn }); }
    vow_job_free(j);
    return k;
}
static int64_t vow_embed_start(VS_u8 text, VOW_LOCP) {
    if (vow_shot_cap) return 0;
    return vow_job_start(vow_job_new(VJ_EMBED, text, vow_lit(""), vow_lit("")), "embed_start", vf_, vl_);
}
static VS_f64 vow_embed_take(VowArena *a, int64_t id, VOW_LOCP) {   /* empty if it failed, as try_embed */
    if (vow_shot_cap) return (VS_f64){ NULL, 0 };
    VowJob *j = vow_job_wait(id, VJ_EMBED, "embed_take", "embed_start", vf_, vl_);
    VS_f64 v = { NULL, 0 };
    if (j->ok) v = ai_vec_parse(a, (VS_u8){ (uint8_t *)j->out, (int64_t)j->outn }, vf_, vl_);
    vow_job_free(j);
    return v;
}
/* decide_all(asks): every decide at once, up to VOW_DECIDE_AT_ONCE side by side; answers in the same order, -1 for
   one that failed. Each question is asked exactly as decide asks it, so recordings match either way. */
#define VOW_DECIDE_AT_ONCE 8
typedef struct { VS_u8 q, t; double p; } VowDecAsk;
typedef struct { VowDecAsk *asks; size_t n, next; long limit; } VowDecPool;   /* every thread takes the next question */
typedef struct { VowDecPool *pool; VowArena *a; } VowDecSlot;         /* one thread: the pool and its own arena */
static pthread_mutex_t vow_decide_all_mu = PTHREAD_MUTEX_INITIALIZER; /* one decide_all at a time: the arenas are kept */
static VowArena vow_decide_all_arena[VOW_DECIDE_AT_ONCE];
static bool vow_decide_all_arena_on[VOW_DECIDE_AT_ONCE];
static void *vow_decide_all_worker(void *p) {
    VowDecSlot *s = (VowDecSlot *)p;
    VS_u8 yn[2] = { vow_lit("yes"), vow_lit("no") }, none[2] = { vow_lit(""), vow_lit("") };
    long was = vow_net_timeout;
    for (;;) {
        size_t k = __atomic_fetch_add(&s->pool->next, 1, __ATOMIC_RELAXED);
        if (k >= s->pool->n) break;
        VowDecAsk *d = &s->pool->asks[k];
        vow_net_timeout = s->pool->limit;
        VowMark m = vow_arena_mark(s->a);
        jmp_buf jb; vow_guard = &jb;
        if (VOW_SETJMP(jb) == 0) {                /* a stop inside the library fails this question, not the program */
            VS_u8 err = { (uint8_t *)"", 0 }; double pr = 0;
            int64_t r = vow_dec_pick(s->a, 'Y', d->q, d->t, 2, yn, none, (VS_u8){ (uint8_t *)"", 0 }, &pr, &err, __FILE__, __LINE__);
            if (r < 0) vow_dec_warn("decide", err); else d->p = r == 0 ? pr : 1 - pr;
        } else {
            const char *g = vow_guard_msg; if (!strncmp(g, "panic: ", 7)) g += 7;
            vow_dec_warn("decide", ai_cs(g));
        }
        vow_guard = NULL;
        vow_arena_reset(s->a, m);
    }
    vow_arena_trim(s->a);
    vow_net_timeout = was;                        /* with no threads to be had, this is the caller's own */
    return NULL;
}
static VowList *vow_decide_all(VowArena *a, VowList *asks, VOW_LOCP) {
    size_t n = asks ? (size_t)asks->len : 0;
    VowList *L = vow_list_new(a, vf_, vl_);
    if (!n) return L;
    VowDecAsk *d = (VowDecAsk *)vow_arena_alloc(a, (int64_t)n, sizeof(VowDecAsk), vf_, vl_);
    for (size_t i = 0; i < n; i++) {
        S_Decide x = ((S_Decide *)asks->ptr)[i];
        d[i].q = x.question; d[i].t = x.text; d[i].p = -1;
    }
    if (!vow_shot_cap) {                          /* while worked examples are made nothing is asked, as for decide */
        vow_http_warm();                          /* load the HTTP library here, before any thread needs it */
        pthread_mutex_lock(&vow_decide_all_mu);
        VowDecPool pool = { d, n, 0, vow_ai_quick_limit() };
        size_t nt = n < VOW_DECIDE_AT_ONCE ? n : VOW_DECIDE_AT_ONCE, started = 0;
        VowDecSlot slot[VOW_DECIDE_AT_ONCE]; pthread_t th[VOW_DECIDE_AT_ONCE];
        for (size_t i = 0; i < nt; i++) {
            if (!vow_decide_all_arena_on[i]) { vow_decide_all_arena[i] = vow_arena_new(); vow_decide_all_arena_on[i] = true; }
            slot[i] = (VowDecSlot){ &pool, &vow_decide_all_arena[i] };
        }
        for (size_t i = 0; i < nt; i++)
            if (pthread_create(&th[i], NULL, vow_decide_all_worker, &slot[i]) == 0) started++; else break;
        if (!started) vow_decide_all_worker(&slot[0]);   /* no threads to be had: one at a time */
        for (size_t i = 0; i < started; i++) pthread_join(th[i], NULL);
        pthread_mutex_unlock(&vow_decide_all_mu);
    }
    for (size_t i = 0; i < n; i++) vow_list_append(L, &d[i].p, 1, sizeof(double));
    return L;
}
static int64_t vow_http_start(VS_u8 method, VS_u8 url, VowList *headers, VS_u8 body, const char *hosts, VOW_LOCP) {
    /* the job's own copy of the body: prep keeps a pointer to it, and the caller's arena may be reset before it is sent */
    VowJob *j = vow_job_new(VJ_HTTP, body, vow_lit(""), vow_lit(""));
    VS_u8 own = { (uint8_t *)j->in[0], (int64_t)j->inn[0] };
    vow_http_prep(&j->http, method, url, headers, own, hosts, vf_, vl_);   /* refuses here, as http_request would */
    return vow_job_start(j, "http_start", vf_, vl_);
}

/* redirect_wait(port, page): wait on 127.0.0.1:port for one browser request (a sign-in's redirect back), answer
   it with page, and give its path and query as the event's text. Only this computer can reach the port. */
static int64_t vow_redirect_wait(int64_t port, VS_u8 page, VOW_LOCP) {
    if (port < 1024 || port > 65535) vow_panic("redirect_wait: the port must be between 1024 and 65535", vf_, vl_);
    if (page.len > (1 << 20)) vow_panic("redirect_wait: the page is over 1 MiB", vf_, vl_);
    VowJob *j = vow_job_new(VJ_REDIRECT, page, vow_lit(""), vow_lit(""));
    j->port = port; j->sock = -1;
    /* listen before returning, so a browser sent there next always finds it */
    int64_t s = (int64_t)socket(AF_INET, SOCK_STREAM, 0);
    if (s >= 0) {
        int one = 1; setsockopt((int)s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
        struct sockaddr_in a; memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons((uint16_t)port);
        if (bind((int)s, (struct sockaddr *)&a, sizeof a) == 0 && listen((int)s, 8) == 0) j->sock = s;
        else VOW_CLOSESOCK(s);
    }
    return vow_job_start(j, "redirect_wait", vf_, vl_);
}
static void vow_redirect_send(int64_t fd, const char *status, const char *body, size_t n) {
    char h[256];
    int k = snprintf(h, sizeof h, "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n", status, n);
    send((int)fd, h, (size_t)k, 0);
    size_t at = 0;
    while (at < n) { long w = (long)send((int)fd, body + at, n - at, 0); if (w <= 0) break; at += (size_t)w; }
}
static void vow_redirect_wait_work(VowJob *j) {
    int64_t s = j->sock;
    if (s < 0) {
        char why[160]; int n = snprintf(why, sizeof why, "redirect_wait: port %lld is in use", (long long)j->port);
        vow_job_say(j, false, why, (size_t)n); return;
    }
    int64_t waited = 0;
    while (waited < VOW_REDIRECT_WAIT_MS && !vow_srv_stop) {
        struct pollfd p = { (int)s, POLLIN, 0 };
        if (VOW_POLL(&p, 1, 250) <= 0) { waited += 250; continue; }
        int64_t c = (int64_t)accept((int)s, NULL, NULL);
        if (c < 0) continue;
        char req[16384]; size_t got = 0; int tries = 0;
        while (got < sizeof req - 1 && tries < 40) {           /* the request line and headers, within 10 s */
            struct pollfd q = { (int)c, POLLIN, 0 };
            if (VOW_POLL(&q, 1, 250) <= 0) { tries++; continue; }
            long r = (long)recv((int)c, req + got, sizeof req - 1 - got, 0);
            if (r <= 0) break;
            got += (size_t)r; req[got] = 0;
            if (strstr(req, "\r\n\r\n")) break;
        }
        req[got] = 0;
        char *sp = strchr(req, ' '), *sp2 = sp ? strchr(sp + 1, ' ') : NULL;
        if (strncmp(req, "GET ", 4) || !sp2 || sp[1] != '/' || !strncmp(sp + 1, "/favicon", 8)) {
            vow_redirect_send(c, "404 Not Found", "", 0); VOW_CLOSESOCK(c); continue;
        }
        vow_redirect_send(c, "200 OK", j->in[0], j->inn[0]);
        VOW_CLOSESOCK(c); VOW_CLOSESOCK(s);
        j->code = 200;
        vow_job_say(j, true, sp + 1, (size_t)(sp2 - sp - 1));
        return;
    }
    VOW_CLOSESOCK(s);
    if (vow_srv_stop) vow_job_say(j, false, "redirect_wait: the program is stopping", 38);
    else vow_job_say(j, false, "redirect_wait: nobody came back within 10 minutes", 49);
}
#endif
#endif
