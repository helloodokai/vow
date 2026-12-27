/* ---------- classification (effect Model): classify, classify_p, decide, choose ----------
   A decision is one typed answer with a probability, not text to parse. Where it is asked:

     VOW_DECIDE_MODEL unset          the chat model (VOW_MODEL), told it may answer with one of the labels only
     "subq-snap-1.3"                 SubQ Snap through api.subq.ai (SUBQ_API_KEY)
     "jev-1.14" or "typesafe:NAME"   TypeSafe's Jev through api.typesafe.ai (TYPESAFE_API_KEY)
     "typesafe/jev"                  Jev through AIMLAPI (AIML_API_KEY)
     "NAME@https://HOST/v1/systemone" any server with the same decisions API (VOW_DECIDE_KEY, if it needs one)
     any other name                  that chat model, as VOW_MODEL would name it

   The decision models (SubQ Snap, Jev) share one API: a state (the text) and named questions, each a choice
   among keys with descriptions, or a yes/no ("noul"); the answer has a probability for every key.
   A chat model reports how sure it is; where the server returns log probabilities (an OpenAI-compatible one,
   with VOW_MODEL_EXTRA='{"logprobs":true}') the probability of the label's first token is used instead.

   A union's variants are the labels and their notes the descriptions; the examples of the function that
   classifies become worked examples, each left out when its own text is the one being classified.
   Answers are recorded and replayed by VOW_MODEL_CASSETTE whatever answered them, so `vowc test` needs
   no key and no network. A failed call prints why and gives the default (classify) or -1 (decide, choose). */

typedef struct {
    const char *name; int n;                 /* the union, and how many labels */
    const char *const *labels;               /* variant names, in tag order */
    const char *const *notes;                /* each variant's description, or NULL */
    VS_u8 (*shots)(void);                    /* its worked examples: "text\x1flabel\x1e" records, or NULL */
} VowLabels;

/* Worked examples are made by calling each example of the classifying function with this set: classify then
   only notes the text it would have sent, and gives the default without calling anything. */
typedef struct { const char *name; VowMB text; bool got; } VowShotCap;
static _Thread_local VowShotCap *vow_shot_cap;
static void vow_shot_add(VowMB *b, VowShotCap *cap, const char *label) {
    if (cap->got && cap->text.n) {
        vmb_put(b, cap->text.p, cap->text.n); vmb_put(b, "\x1f", 1); vmb_str(b, label); vmb_put(b, "\x1e", 1);
    }
    free(cap->text.p);
}

static _Thread_local VowArena vow_dec_arena;   /* scratch for one decision, reset after it */
static _Thread_local bool vow_dec_arena_on;

/* ---- where a decision is asked ---- */
typedef struct { bool api; char want[256]; VowAiCfg c; } VowDecCfg;   /* api: a decisions API; else the chat model `want` */
static const char *vow_dec_key(VowDecCfg *d, const char *name) {
    const char *k = getenv(name);
    if (!k || !*k) k = vow_secret_value(name);
    char *kv = NULL; size_t kl = 0;
#ifndef VOW_WASM
    if (!k || !*k) k = kv = vow_kc_get(name, &kl);
#endif
    if (!k || !*k) return NULL;
    int n = snprintf(d->c.key, sizeof d->c.key, "Authorization: Bearer %s", k);
    if (kv) { volatile char *z = kv; for (size_t i = 0; i < kl; i++) z[i] = 0; free(kv); }
    if (n >= (int)sizeof d->c.key || strchr(d->c.key, '\n') || strchr(d->c.key, '\r')) { d->c.key[0] = 0; return "the API key is not valid"; }
    return "";
}
static const char *vow_dec_cfg(VowDecCfg *d) {
    memset(d, 0, sizeof *d);
    const char *m = vow_ai_env("VOW_DECIDE_MODEL");
    if (!m || !*m) return NULL;                                   /* the chat model */
    if (strlen(m) >= sizeof d->want) return "VOW_DECIDE_MODEL is too long";
    const char *host = NULL, *keyname = NULL, *name = m;
    const char *at = strstr(m, "@http");
    if (at) {
        const char *u = at + 1; size_t ul = strlen(u);
        bool dec = (ul > 10 && !strcmp(u + ul - 10, "/systemone")) || (ul > 10 && !strcmp(u + ul - 10, "/decisions"));
        if (!dec) { strcpy(d->want, m); return NULL; }           /* an OpenAI-compatible chat server */
        if ((size_t)(at - m) >= sizeof d->c.model || ul >= sizeof d->c.url || memchr(u, ' ', ul) || memchr(u, '"', ul))
            return "VOW_DECIDE_MODEL: the model name or the address after @ is not valid";
        memcpy(d->c.model, m, (size_t)(at - m)); d->c.model[at - m] = 0; strcpy(d->c.url, u);
        d->api = true;
        const char *e = vow_dec_key(d, "VOW_DECIDE_KEY");
        return e && *e ? e : NULL;                                /* no key is fine: a server of one's own */
    }
    if (ai_prefix(m, "subquadratic:")) { name = m + 13; host = "https://api.subq.ai/v1/systemone"; keyname = "SUBQ_API_KEY"; }
    else if (ai_prefix(m, "subq-")) { host = "https://api.subq.ai/v1/systemone"; keyname = "SUBQ_API_KEY"; }
    else if (ai_prefix(m, "typesafe/")) { host = "https://api.aimlapi.com/v1/decisions"; keyname = "AIML_API_KEY"; }
    else if (ai_prefix(m, "typesafe:")) { name = m + 9; host = "https://api.typesafe.ai/v1/systemone"; keyname = "TYPESAFE_API_KEY"; }
    else if (ai_prefix(m, "jev")) { host = "https://api.typesafe.ai/v1/systemone"; keyname = "TYPESAFE_API_KEY"; }
    else { strcpy(d->want, m); return NULL; }
    strcpy(d->c.model, name); strcpy(d->c.url, host);
    d->api = true;
    const char *e = vow_dec_key(d, keyname);
    if (!e) {
        static _Thread_local char msg[200];
        snprintf(msg, sizeof msg, "set %s for %s, or VOW_MODEL_CASSETTE to replay recorded answers", keyname, m);
        return msg;
    }
    return *e ? e : NULL;
}

/* ---- the decisions API (SubQ Snap, Jev): one question, its answer ---- */
static VS_u8 vow_dec_post(VowArena *a, VowDecCfg *d, VS_u8 text, const char *question, VS_u8 *err, VOW_LOCP) {
    VowMB b = {0};
    vmb_str(&b, "{\"model\":"); vmb_json(&b, (const uint8_t *)d->c.model, (int64_t)strlen(d->c.model));
    vmb_str(&b, ",\"state\":"); vmb_q(&b, text);
    vmb_str(&b, ",\"questions\":{\"q\":"); vmb_str(&b, question); vmb_str(&b, "}}");
    S_HttpResponse hr = vow_ai_post(a, &d->c, b.p, b.n, vf_, vl_); free(b.p);
    if (hr.status >= 200 && hr.status < 300 && ai_raw(hr.body, "answers.q", &(VS_u8){0})) return hr.body;
    VS_u8 why = ai_str(a, hr.body, "detail.message", vf_, vl_);       /* SubQ's errors */
    if (!why.len) why = ai_str(a, hr.body, "error.message", vf_, vl_);
    if (!why.len) why = ai_str(a, hr.body, "message", vf_, vl_);
    if (!why.len) why = hr.error.len ? hr.error : hr.body;
    char m[420]; int n = snprintf(m, sizeof m, "the decision model failed%s%ld: %.*s", hr.status ? " with HTTP " : "",
                                  hr.status ? (long)hr.status : 0L, (int)(why.len > 300 ? 300 : why.len), (const char *)why.ptr);
    if (!hr.status) n = snprintf(m, sizeof m, "the decision model failed: %.*s", (int)(why.len > 300 ? 300 : why.len), (const char *)why.ptr);
    *err = ai_copy(a, m, (size_t)(n < (int)sizeof m ? n : (int)sizeof m - 1), vf_, vl_);
    return (VS_u8){ (uint8_t *)"", 0 };
}

/* ---- a chat model, answering {"label": one of the labels, "sure": 0..1} ---- */
/* the probability of the first token of the label's value, where the server sent log probabilities; else -1 */
static double vow_dec_logprob(VowArena *a, VS_u8 resp, VS_u8 content, VOW_LOCP) {
    VS_u8 toks; if (!ai_raw(resp, "choices.0.logprobs.content", &toks) || toks.ptr[0] != '[') return -1;
    const uint8_t *k = NULL;
    for (int64_t i = 0; i + 7 <= content.len; i++) if (!memcmp(content.ptr + i, "\"label\"", 7)) { k = content.ptr + i + 7; break; }
    if (!k) return -1;
    const uint8_t *end = content.ptr + content.len;
    while (k < end && (*k == ' ' || *k == ':' || *k == '\n')) k++;
    if (k >= end || *k != '"') return -1;
    int64_t pos = k + 1 - content.ptr, at = 0;                     /* where the label itself starts */
    VS_u8 t;
    for (int i = 0; ; i++) {
        char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(toks, p, &t)) break;
        at += ai_str(a, t, "token", vf_, vl_).len;
        if (at > pos) return exp(vow_json_f64(t, ai_cs("logprob"), -100, vf_, vl_));
    }
    return -1;
}
/* A model that ignores the schema answers in prose ("Bug, 0.95", "**Label: web app**"): the label named first
   (the longest, where two start at the same place) and the first number from 0 to 1 after it, else 0.5. */
static bool vow_dec_word(uint8_t c) { return isalnum(c) || c == '_' || c >= 0x80; }
static VS_u8 vow_dec_prose(VowArena *a, VS_u8 out, int n, const VS_u8 *labels, VOW_LOCP) {
    int best = -1; int64_t at = -1;
    for (int i = 0; i < n; i++) {
        int64_t m = labels[i].len;
        for (int64_t j = 0; m && j + m <= out.len; j++) {
            if (at >= 0 && j > at) break;
            if (j && vow_dec_word(out.ptr[j - 1])) continue;
            if (j + m < out.len && vow_dec_word(out.ptr[j + m])) continue;
            int64_t q = 0; while (q < m && tolower(out.ptr[j + q]) == tolower(labels[i].ptr[q])) q++;
            if (q < m) continue;
            if (at < 0 || j < at || m > labels[best].len) { best = i; at = j; }
            break;
        }
    }
    if (best < 0) return (VS_u8){ (uint8_t *)"", 0 };
    double sure = 0.5;
    for (int64_t j = at + labels[best].len; j < out.len; j++) {
        if (!isdigit(out.ptr[j]) || (j && (vow_dec_word(out.ptr[j - 1]) || out.ptr[j - 1] == '.'))) continue;
        char num[32]; int k = 0;
        while (j < out.len && k < 31 && (isdigit(out.ptr[j]) || out.ptr[j] == '.')) num[k++] = (char)out.ptr[j++];
        num[k] = 0;
        double v = strtod(num, NULL);
        if (v >= 0 && v <= 1) { sure = v; break; }
    }
    VowMB o = {0}; vmb_str(&o, "{\"label\":"); vmb_q(&o, labels[best]);
    char ps[40]; snprintf(ps, sizeof ps, ",\"sure\":%.6f}", sure); vmb_str(&o, ps);
    VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p);
    return r;
}

static VS_u8 vow_dec_chat(VowArena *a, VowDecCfg *d, VS_u8 sys, VS_u8 text, int n, const VS_u8 *labels, double *lp, VS_u8 *err, VOW_LOCP) {
    *lp = -1;
    VowAiCfg c; const char *ce = vow_ai_cfg(&c, ai_cs(d->want), false);
    if (ce) { *err = ai_cs(ce); return (VS_u8){ (uint8_t *)"", 0 }; }
    VowMB s = {0};
    vmb_str(&s, "{\"type\":\"object\",\"properties\":{\"label\":{\"type\":\"string\",\"enum\":[");
    for (int i = 0; i < n; i++) { if (i) vmb_put(&s, ",", 1); vmb_q(&s, labels[i]); }
    vmb_str(&s, "]},\"sure\":{\"type\":\"number\",\"description\":\"how likely the label is right, from 0 to 1\"}},"
                "\"required\":[\"label\",\"sure\"],\"additionalProperties\":false}");
    VowMB cj = {0}; vmb_str(&cj, "{\"model\":\"\",\"system\":"); vmb_q(&cj, sys);
    vmb_str(&cj, ",\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":"); vmb_q(&cj, text); vmb_str(&cj, "}]}]}");
    VS_u8 chat = ai_copy(a, cj.p, cj.n, vf_, vl_), schema = ai_copy(a, s.p, s.n, vf_, vl_); free(cj.p); free(s.p);
    size_t bn; char *body = vow_ai_body(a, &c, chat, (VS_u8){ (uint8_t *)"", 0 }, schema, false, &bn, vf_, vl_);
    S_HttpResponse hr = vow_ai_post(a, &c, body, bn, vf_, vl_); free(body);
    VowAiReply r = vow_ai_parse(a, &c, hr.body, vf_, vl_);
    if (!r.content.len || hr.status >= 300) { *err = vow_ai_fail(a, "classify", hr, vf_, vl_); return (VS_u8){ (uint8_t *)"", 0 }; }
    vow_ai_usage(r.in, r.out);
    if (ai_eq(r.stop, "refusal")) { *err = vow_lit("the model declined to answer (stop: refusal)"); return (VS_u8){ (uint8_t *)"", 0 }; }
    VS_u8 out = vow_ai_unfence(vow_ai_text(a, r.content, vf_, vl_));
    if (!c.anth && !c.resp) *lp = vow_dec_logprob(a, hr.body, ai_str(a, hr.body, "choices.0.message.content", vf_, vl_), vf_, vl_);
    if (!out.len || out.ptr[0] != '{' || !vow_json_valid(out, vf_, vl_)) out = vow_dec_prose(a, out, n, labels, vf_, vl_), *lp = -1;
    if (!out.len) {
        VS_u8 said = vow_ai_unfence(vow_ai_text(a, r.content, vf_, vl_));
        out = said;
        char m[300]; int k = snprintf(m, sizeof m, "the model did not answer with a label; it said: %.*s", (int)(out.len > 200 ? 200 : out.len), (const char *)out.ptr);
        *err = ai_copy(a, m, (size_t)k, vf_, vl_); return (VS_u8){ (uint8_t *)"", 0 };
    }
    return out;
}

/* ---- the cassette: answers kept by what was asked, whatever answered ---- */
static void vow_dec_hash(uint64_t *h, const void *p, size_t n) { *h = vow_fnv((const uint8_t *)p, (int64_t)n, *h); *h = vow_fnv((const uint8_t *)"\x1f", 1, *h); }

/* One pick among n labels: the index (or -1, with *err) and its probability. question says what is asked;
   notes[i] describes labels[i] (empty for none); shots are worked examples ("text\x1flabel\x1e"). */
/* a decision model that refused (HTTP 4xx: an unknown model, a key without access) is not asked again this run */
static bool vow_dec_refused;
/* the decision model failed: say so, and let the chat model answer this one instead, in the time that is left of it. One
   that has had all of its time is not asked again: false */
static bool vow_dec_fall_back(VowDecCfg *d, int64_t until, VS_u8 *err) {
    int64_t left = until - vow_http_now_ms();
    if (left <= 0) return false;
    vow_net_timeout = (long)((left + 999) / 1000);
    vow_flush(); fprintf(stderr, "%.*s; the chat model answers instead\n", (int)err->len, (const char *)err->ptr);
    for (int64_t i = 0; i + 6 <= err->len; i++) if (!memcmp(err->ptr + i, "HTTP 4", 6)) { vow_dec_refused = true; break; }   /* no memmem on Windows */
    *err = (VS_u8){ (uint8_t *)"", 0 };
    d->api = false; d->want[0] = 0;
    return true;
}
static int64_t vow_dec_ask(VowArena *a, char kind, VS_u8 question, VS_u8 text, int n, const VS_u8 *labels, const VS_u8 *notes,
                           VS_u8 shots, double *p, VS_u8 *err, VOW_LOCP) {
    *p = 0;
    int64_t until = vow_http_now_ms() + (int64_t)vow_net_timeout * 1000;
    /* the worked examples, without the one being asked about */
    VowMB ex = {0}; vmb_put(&ex, "", 0);
    for (int64_t i = 0; i < shots.len; ) {
        const uint8_t *us = memchr(shots.ptr + i, 0x1f, (size_t)(shots.len - i)); if (!us) break;
        const uint8_t *rs = memchr(us, 0x1e, (size_t)(shots.ptr + shots.len - us)); if (!rs) break;
        VS_u8 st = { shots.ptr + i, us - (shots.ptr + i) }, sl = { (uint8_t *)us + 1, rs - us - 1 };
        if (!(st.len == text.len && !memcmp(st.ptr, text.ptr, (size_t)text.len))) {
            vmb_str(&ex, "\n---\n"); vmb_raw(&ex, st); vmb_str(&ex, "\n=> "); vmb_raw(&ex, sl);
        }
        i = rs + 1 - shots.ptr;
    }
    uint64_t h = 1469598103934665603ULL;
    vow_dec_hash(&h, &kind, 1); vow_dec_hash(&h, question.ptr, (size_t)question.len); vow_dec_hash(&h, text.ptr, (size_t)text.len);
    for (int i = 0; i < n; i++) { vow_dec_hash(&h, labels[i].ptr, (size_t)labels[i].len); vow_dec_hash(&h, notes[i].ptr, (size_t)notes[i].len); }
    vow_dec_hash(&h, ex.p, ex.n);
    char key[20]; snprintf(key, sizeof key, "%016llx", (unsigned long long)h);
    int mode = vow_ai_mode();
    VS_u8 got = { (uint8_t *)"", 0 };                            /* "LABEL P" */
    if (mode == 1) {
        char *g = vow_ai_cas_get(key);
        if (!g) { free(ex.p); *err = vow_lit("no recorded answer for this in VOW_MODEL_CASSETTE (record it once with VOW_MODEL_MODE=record and a key)"); return -1; }
        got = ai_copy(a, g, strlen(g), vf_, vl_); free(g); vow_ai_usage(0, 0);
    } else {
        VowDecCfg d; const char *ce = vow_dec_cfg(&d);
        if (ce) { free(ex.p); *err = ai_cs(ce); return -1; }
        if (d.api && vow_dec_refused) { d.api = false; d.want[0] = 0; }
        VowMB g = {0};
        if (d.api) {
            if (kind == 'Y') {                                        /* yes or no: the API's own kind of question */
                VowMB q = {0}; vmb_str(&q, "{\"type\":\"noul\",\"instructions\":"); vmb_q(&q, question); vmb_str(&q, "}");
                VS_u8 resp = vow_dec_post(a, &d, text, q.p, err, vf_, vl_); free(q.p);
                if (err->len) { if (vow_dec_fall_back(&d, until, err)) goto chat; free(ex.p); return -1; }
                double yes = vow_json_f64(resp, ai_cs("answers.q.noul"), -1, vf_, vl_);
                if (!(yes >= 0 && yes <= 1)) { free(ex.p); *err = vow_lit("the decision model gave no probability"); return -1; }
                vow_ai_usage(vow_json_i64(resp, ai_cs("usage.input_tokens"), 0, vf_, vl_), 0);
                char ps[40]; snprintf(ps, sizeof ps, yes >= 0.5 ? "yes %.6f" : "no %.6f", yes >= 0.5 ? yes : 1 - yes); vmb_str(&g, ps);
                goto have;
            }
            VowMB q = {0};
            vmb_str(&q, "{\"type\":\"choice\",\"instructions\":");
            VowMB ins = {0}; vmb_raw(&ins, question);
            if (ex.n) { vmb_str(&ins, "\n\nWorked examples (text, then the answer):"); vmb_put(&ins, ex.p, ex.n); }
            vmb_json(&q, (const uint8_t *)ins.p, (int64_t)ins.n); free(ins.p);
            vmb_str(&q, ",\"criteria\":{");
            for (int i = 0; i < n; i++) {
                char k[24]; snprintf(k, sizeof k, "\"o%d\":", i);
                if (i) vmb_put(&q, ",", 1);
                vmb_str(&q, k);
                if (kind == 'O') vmb_q(&q, labels[i]);                /* choose: the option is the description */
                else {                                                  /* classify: the label, and what it means */
                    VowMB t = {0}; vmb_raw(&t, labels[i]); if (notes[i].len) { vmb_str(&t, ": "); vmb_raw(&t, notes[i]); }
                    vmb_json(&q, (const uint8_t *)t.p, (int64_t)t.n); free(t.p);
                }
            }
            vmb_str(&q, "}}");
            VS_u8 resp = vow_dec_post(a, &d, text, q.p, err, vf_, vl_); free(q.p);
            if (err->len) { if (vow_dec_fall_back(&d, until, err)) goto chat; free(ex.p); return -1; }
            VS_u8 ch = ai_str(a, resp, "answers.q.choice", vf_, vl_);
            int k = -1;
            if (ch.len >= 2 && ch.ptr[0] == 'o') { k = 0; for (int64_t i = 1; i < ch.len && k >= 0; i++) k = isdigit(ch.ptr[i]) ? k * 10 + (ch.ptr[i] - '0') : -1; }
            if (k < 0 || k >= n) { free(ex.p); *err = vow_lit("the decision model answered with no known choice"); return -1; }
            char path[48]; snprintf(path, sizeof path, "answers.q.probabilities.o%d", k);
            double pr = vow_json_f64(resp, ai_cs(path), vow_json_f64(resp, ai_cs("answers.q.confidence"), 1, vf_, vl_), vf_, vl_);
            vow_ai_usage(vow_json_i64(resp, ai_cs("usage.input_tokens"), 0, vf_, vl_), 0);
            vmb_raw(&g, labels[k]); char ps[40]; snprintf(ps, sizeof ps, " %.6f", pr); vmb_str(&g, ps);
        } else {
          chat: ;
            VowMB sys = {0}; vmb_raw(&sys, question);
            vmb_str(&sys, "\nAnswer with exactly one label:");
            for (int i = 0; i < n; i++) { vmb_str(&sys, "\n- "); vmb_raw(&sys, labels[i]); if (notes[i].len) { vmb_str(&sys, ": "); vmb_raw(&sys, notes[i]); } }
            if (ex.n) { vmb_str(&sys, "\n\nWorked examples (text, then the answer):"); vmb_put(&sys, ex.p, ex.n); }
            vmb_str(&sys, "\n\nReply with JSON only: {\"label\": \"one of the labels\", \"sure\": how likely it is right, from 0 to 1}");
            double lp;
            VS_u8 out = vow_dec_chat(a, &d, ai_copy(a, sys.p, sys.n, vf_, vl_), text, n, labels, &lp, err, vf_, vl_); free(sys.p);
            if (err->len) { free(ex.p); return -1; }
            VS_u8 lab = ai_str(a, out, "label", vf_, vl_);
            double pr = lp >= 0 ? lp : vow_json_f64(out, ai_cs("sure"), 0.5, vf_, vl_);
            vmb_raw(&g, lab); char ps[40]; snprintf(ps, sizeof ps, " %.6f", pr); vmb_str(&g, ps);
        }
      have:
        got = ai_copy(a, g.p, g.n, vf_, vl_); free(g.p);
        if (mode == 2) vow_ai_cas_put(key, got.ptr, got.len);
    }
    free(ex.p);
    const uint8_t *sp = NULL; for (int64_t i = got.len - 1; i >= 0; i--) if (got.ptr[i] == ' ') { sp = got.ptr + i; break; }
    if (!sp) { *err = vow_lit("the recorded answer is not a label and a probability"); return -1; }
    VS_u8 lab = { got.ptr, sp - got.ptr };
    char num[40]; size_t nl = (size_t)(got.ptr + got.len - sp - 1); if (nl >= sizeof num) nl = sizeof num - 1;
    memcpy(num, sp + 1, nl); num[nl] = 0;
    *p = strtod(num, NULL); if (!(*p >= 0)) *p = 0; if (*p > 1) *p = 1;
    for (int i = 0; i < n; i++) if (labels[i].len == lab.len && !memcmp(labels[i].ptr, lab.ptr, (size_t)lab.len)) return i;
    char m[300]; int k = snprintf(m, sizeof m, "the model answered '%.*s', which is not one of the labels", (int)(lab.len > 100 ? 100 : lab.len), (const char *)lab.ptr);
    *err = ai_copy(a, m, (size_t)k, vf_, vl_);
    return -1;
}

static int64_t vow_dec_pick(VowArena *a, char kind, VS_u8 question, VS_u8 text, int n, const VS_u8 *labels, const VS_u8 *notes,
                            VS_u8 shots, double *p, VS_u8 *err, VOW_LOCP) {
    long saved = vow_net_timeout; vow_net_timeout = vow_ai_quick_limit();
    int64_t k = vow_dec_ask(a, kind, question, text, n, labels, notes, shots, p, err, vf_, vl_);
    vow_net_timeout = saved;
    return k;
}

static VowArena *vow_dec_scratch(VowMark *m) {
    if (!vow_dec_arena_on) { vow_dec_arena = vow_arena_new(); vow_dec_arena_on = true; }
    *m = vow_arena_mark(&vow_dec_arena);
    return &vow_dec_arena;
}
static void vow_dec_warn(const char *what, VS_u8 err) {
    vow_flush(); fprintf(stderr, "%s: %.*s\n", what, (int)err.len, (const char *)err.ptr);
}

/* classify(Label, text, default): the variant's index, or -1 (the caller gives the default); *p how sure */
static int64_t vow_classify(const VowLabels *L, VS_u8 text, double *p, VOW_LOCP) {
    *p = 0;
    if (vow_shot_cap) {                         /* making worked examples: note the text, ask nothing */
        if (!vow_shot_cap->got && !strcmp(vow_shot_cap->name, L->name)) { vmb_raw(&vow_shot_cap->text, text); vow_shot_cap->got = true; }
        return -1;
    }
    VS_u8 shots = L->shots ? L->shots() : (VS_u8){ (uint8_t *)"", 0 };
    VowMark m; VowArena *a = vow_dec_scratch(&m);
    VS_u8 *labels = (VS_u8 *)vow_arena_alloc(a, L->n, sizeof(VS_u8), vf_, vl_), *notes = (VS_u8 *)vow_arena_alloc(a, L->n, sizeof(VS_u8), vf_, vl_);
    for (int i = 0; i < L->n; i++) { labels[i] = ai_cs(L->labels[i]); notes[i] = ai_cs(L->notes[i] ? L->notes[i] : ""); }
    char q[200]; snprintf(q, sizeof q, "Classify the text: pick the %s that fits it.", L->name);
    VS_u8 err = { (uint8_t *)"", 0 };
    int64_t k = vow_dec_pick(a, 'C', ai_cs(q), text, L->n, labels, notes, shots, p, &err, vf_, vl_);
    if (k < 0) { char w[160]; snprintf(w, sizeof w, "classify %s", L->name); vow_dec_warn(w, err); *p = 0; }
    vow_arena_reset(a, m);
    return k;
}

/* decide(question, text): the probability the answer is yes, or -1 if the call failed */
static double vow_decide(VS_u8 question, VS_u8 text, VOW_LOCP) {
    if (vow_shot_cap) return -1;
    VowMark m; VowArena *a = vow_dec_scratch(&m);
    VS_u8 yn[2] = { vow_lit("yes"), vow_lit("no") }, none[2] = { vow_lit(""), vow_lit("") }, err = { (uint8_t *)"", 0 };
    double p;
    int64_t k = vow_dec_pick(a, 'Y', question, text, 2, yn, none, (VS_u8){ (uint8_t *)"", 0 }, &p, &err, vf_, vl_);
    if (k < 0) vow_dec_warn("decide", err);
    vow_arena_reset(a, m);
    return k < 0 ? -1 : k == 0 ? p : 1 - p;
}

/* choose(text, options): the index of the option that fits, or -1 if the call failed or there were none */
static int64_t vow_choose(VS_u8 text, VowList *options, VOW_LOCP) {
    if (vow_shot_cap || !options || options->len == 0) return -1;
    VowMark m; VowArena *a = vow_dec_scratch(&m);
    int n = options->len > 2500 ? 2500 : (int)options->len;
    VS_u8 *opts = (VS_u8 *)options->ptr, *notes = (VS_u8 *)vow_arena_alloc(a, n, sizeof(VS_u8), vf_, vl_);
    for (int i = 0; i < n; i++) notes[i] = vow_lit("");
    VS_u8 err = { (uint8_t *)"", 0 }; double p;
    int64_t k = vow_dec_pick(a, 'O', vow_lit("Pick the option that fits the text."), text, n, opts, notes, (VS_u8){ (uint8_t *)"", 0 }, &p, &err, vf_, vl_);
    if (k < 0) vow_dec_warn("choose", err);
    vow_arena_reset(a, m);
    return k;
}
