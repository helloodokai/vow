/* ---------- AI data: shapes, tools, conversations and vectors ----------
   The pure half of the AI library (vow_ai.h makes the calls). It needs no network, so pages use it too. */
static VS_u8 ai_copy(VowArena *a, const void *p, size_t n, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_); if (n) memcpy(r.ptr, p, n); return r;
}
static VS_u8 ai_cs(const char *s) { return (VS_u8){ (uint8_t *)s, (int64_t)strlen(s) }; }
static bool ai_raw(VS_u8 j, const char *path, VS_u8 *out) {
    const uint8_t *ve, *v = vj_find(j, ai_cs(path), &ve);
    if (!v) return false; *out = (VS_u8){ (uint8_t *)v, ve - v }; return true;
}
static VS_u8 ai_str(VowArena *a, VS_u8 j, const char *path, VOW_LOCP) {
    return vow_json_text(a, j, ai_cs(path), (VS_u8){ (uint8_t *)"", 0 }, vf_, vl_);
}
static bool ai_eq(VS_u8 s, const char *lit) { size_t n = strlen(lit); return (size_t)s.len == n && !memcmp(s.ptr, lit, n); }
static void vmb_raw(VowMB *b, VS_u8 s) { vmb_put(b, s.ptr, (size_t)s.len); }
static void vmb_q(VowMB *b, VS_u8 s) { vmb_json(b, s.ptr, s.len); }
static bool ai_prefix(const char *s, const char *p) { return s && !strncmp(s, p, strlen(p)); }

/* ---- shapes: "name: str, age: i64, tags: [str], mood: happy|sad, note: str?, lang: str 'ISO code'" -> JSON Schema ---- */
typedef struct { const char *p, *e; const char *err; } VowShp;
static void shp_ws(VowShp *s) { while (s->p < s->e && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r')) s->p++; }
static size_t shp_word(VowShp *s) {
    const char *q = s->p;
    while (q < s->e && (isalnum((unsigned char)*q) || *q == '_' || *q == '-' || *q == '.')) q++;
    return (size_t)(q - s->p);
}
static void shp_fields(VowShp *s, VowMB *o, char close);
static void shp_type(VowShp *s, VowMB *o) {
    shp_ws(s);
    if (s->err) return;
    if (s->p < s->e && *s->p == '[') {
        s->p++; vmb_str(o, "{\"type\":\"array\",\"items\":"); shp_type(s, o); shp_ws(s);
        if (s->p >= s->e || *s->p != ']') { if (!s->err) s->err = "a list type needs a closing ]"; return; }
        s->p++; vmb_str(o, "}"); return;
    }
    if (s->p < s->e && *s->p == '{') { s->p++; shp_fields(s, o, '}'); return; }
    size_t n = shp_word(s);
    if (!n) { s->err = "expected a type (str, i64, f64, bool, [T], {fields} or a|b|c)"; return; }
    const char *w = s->p; s->p += n; shp_ws(s);
    if (s->p < s->e && *s->p == '|') {                      /* a choice of words */
        vmb_str(o, "{\"type\":\"string\",\"enum\":["); vmb_json(o, (const uint8_t *)w, (int64_t)n);
        while (s->p < s->e && *s->p == '|') {
            s->p++; shp_ws(s); size_t k = shp_word(s);
            if (!k) { s->err = "expected a word after |"; return; }
            vmb_put(o, ",", 1); vmb_json(o, (const uint8_t *)s->p, (int64_t)k); s->p += k; shp_ws(s);
        }
        vmb_str(o, "]}"); return;
    }
    static const char *names[][2] = { {"str","string"}, {"string","string"}, {"text","string"}, {"i64","integer"}, {"int","integer"},
        {"integer","integer"}, {"i32","integer"}, {"f64","number"}, {"float","number"}, {"number","number"}, {"f32","number"},
        {"bool","boolean"}, {"boolean","boolean"} };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (strlen(names[i][0]) == n && !memcmp(w, names[i][0], n)) { vmb_str(o, "{\"type\":\""); vmb_str(o, names[i][1]); vmb_str(o, "\"}"); return; }
    s->err = "unknown type: use str, i64, f64, bool, [T], {fields} or a choice like low|high";
}
static void shp_fields(VowShp *s, VowMB *o, char close) {
    VowMB req = {0}; VowMB props = {0}; int count = 0;
    vmb_put(&req, "", 0); vmb_put(&props, "", 0);
    for (;;) {
        shp_ws(s);
        if (s->p >= s->e || *s->p == close) break;
        size_t n = shp_word(s);
        if (!n) { s->err = "expected a field name"; break; }
        const char *name = s->p; s->p += n; shp_ws(s);
        if (s->p >= s->e || *s->p != ':') { s->err = "expected ':' after a field name"; break; }
        s->p++;
        VowMB t = {0}; vmb_put(&t, "", 0); shp_type(s, &t); shp_ws(s);
        if (s->err) { free(t.p); break; }
        bool opt = s->p < s->e && *s->p == '?'; if (opt) { s->p++; shp_ws(s); }
        const char *d = NULL; size_t dn = 0;                  /* 'what the value means', for the model */
        if (s->p < s->e && (*s->p == '\'' || *s->p == '"')) {
            char q = *s->p++; d = s->p;
            while (s->p < s->e && *s->p != q) s->p++;
            if (s->p >= s->e) { s->err = "a description needs its closing quote"; free(t.p); break; }
            dn = (size_t)(s->p - d); s->p++; shp_ws(s);
        }
        if (count++) { vmb_put(&props, ",", 1); vmb_put(&req, ",", 1); }
        vmb_json(&props, (const uint8_t *)name, (int64_t)n); vmb_put(&props, ":", 1);
        VowMB f = {0}; vmb_put(&f, "", 0);
        if (opt) { vmb_str(&f, "{\"anyOf\":["); vmb_put(&f, t.p, t.n); vmb_str(&f, ",{\"type\":\"null\"}]}"); }
        else vmb_put(&f, t.p, t.n);
        if (d) { vmb_str(&props, "{\"description\":"); vmb_json(&props, (const uint8_t *)d, (int64_t)dn); vmb_put(&props, ",", 1); vmb_put(&props, f.p + 1, f.n - 1); }
        else vmb_put(&props, f.p, f.n);
        free(f.p); free(t.p);
        vmb_json(&req, (const uint8_t *)name, (int64_t)n);   /* every field is required; optional ones may be null (strict mode wants this) */
        if (s->p < s->e && *s->p == ',') { s->p++; continue; }
        shp_ws(s);
        if (s->p < s->e && *s->p != close) { s->err = "expected ',' between fields"; break; }
    }
    if (!s->err && close == '}') { if (s->p < s->e && *s->p == '}') s->p++; else s->err = "a nested shape needs a closing }"; }
    vmb_str(o, "{\"type\":\"object\",\"properties\":{"); vmb_put(o, props.p, props.n);
    vmb_str(o, "},\"required\":["); vmb_put(o, req.p, req.n); vmb_str(o, "],\"additionalProperties\":false}");
    free(req.p); free(props.p);
}
static char *vow_ai_schema_c(VS_u8 shape, size_t *n, VOW_LOCP) {      /* malloc'd JSON Schema, or stops with a clear message */
    VowShp s = { (const char *)shape.ptr, (const char *)shape.ptr + shape.len, NULL };
    VowMB o = {0}; vmb_put(&o, "", 0);
    shp_fields(&s, &o, 0); shp_ws(&s);
    if (!s.err && s.p < s.e) s.err = "unexpected text after the last field";
    if (s.err) {
        char msg[400]; snprintf(msg, sizeof msg, "shape \"%.*s\": %s (at \"%.*s\")", (int)(shape.len > 120 ? 120 : shape.len), (const char *)shape.ptr,
                                s.err, (int)(s.e - s.p > 20 ? 20 : s.e - s.p), s.p);
        free(o.p); vow_panic(msg, vf_, vl_);
    }
    *n = o.n; return o.p;
}
static VS_u8 vow_json_schema(VowArena *a, VS_u8 shape, VOW_LOCP) {
    size_t n; char *p = vow_ai_schema_c(shape, &n, vf_, vl_); VS_u8 r = ai_copy(a, p, n, vf_, vl_); free(p); return r;
}
static VS_u8 vow_tool(VowArena *a, VS_u8 name, VS_u8 desc, VS_u8 shape, VOW_LOCP) {
    if (name.len == 0 || name.len > 64) vow_panic("tool: a tool name has 1 to 64 letters, digits, _ or -", vf_, vl_);
    for (int64_t i = 0; i < name.len; i++)
        if (!isalnum(name.ptr[i]) && name.ptr[i] != '_' && name.ptr[i] != '-') vow_panic("tool: a tool name has only letters, digits, _ or -", vf_, vl_);
    size_t sn; char *sc = vow_ai_schema_c(shape, &sn, vf_, vl_);
    VowMB o = {0}; vmb_str(&o, "{\"name\":"); vmb_q(&o, name); vmb_str(&o, ",\"description\":"); vmb_q(&o, desc);
    vmb_str(&o, ",\"input_schema\":"); vmb_put(&o, sc, sn); vmb_str(&o, "}"); free(sc);
    VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p); return r;
}

/* ---- conversations: JSON text, changed by making new text ---- */
static VS_u8 vow_chat_new(VowArena *a, VS_u8 system, VOW_LOCP) {
    VowMB o = {0}; vmb_str(&o, "{\"model\":\"\",\"system\":"); vmb_q(&o, system); vmb_str(&o, ",\"messages\":[]}");
    VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p); return r;
}
static void vow_ai_need_chat(VS_u8 chat, VOW_LOCP) {
    VS_u8 m;
    if (!ai_raw(chat, "messages", &m) || m.ptr[0] != '[')
        vow_panic("this is not a conversation from chat_new (it has no \"messages\" list)", vf_, vl_);
}
/* does the conversation search the web (chat_search)? */
static bool vow_ai_searching(VS_u8 chat) { VS_u8 v; return ai_raw(chat, "search", &v) && v.len == 4 && !memcmp(v.ptr, "true", 4); }
/* false once chat_think(chat, false) asks a reasoning model to answer without thinking first */
static bool vow_ai_thinks(VS_u8 chat) { VS_u8 v; return !(ai_raw(chat, "think", &v) && v.len == 5 && !memcmp(v.ptr, "false", 5)); }
/* the conversation made again with this model (JSON text, quoted) and search setting */
static VS_u8 vow_ai_chat_with(VowArena *a, VS_u8 chat, VS_u8 model_json, bool search, bool think, VOW_LOCP) {
    vow_ai_need_chat(chat, vf_, vl_);
    VS_u8 sys = { (uint8_t *)"\"\"", 2 }, msgs; ai_raw(chat, "system", &sys); ai_raw(chat, "messages", &msgs);
    VowMB o = {0}; vmb_str(&o, "{\"model\":"); vmb_raw(&o, model_json); vmb_str(&o, ",\"system\":"); vmb_raw(&o, sys);
    vmb_str(&o, ",\"messages\":"); vmb_raw(&o, msgs);
    if (search) vmb_str(&o, ",\"search\":true");
    vmb_str(&o, think ? "}" : ",\"think\":false}");
    VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p); return r;
}
static VS_u8 vow_chat_model(VowArena *a, VS_u8 chat, VS_u8 model, VOW_LOCP) {
    VowMB q = {0}; vmb_q(&q, model);
    VS_u8 r = vow_ai_chat_with(a, chat, (VS_u8){ (uint8_t *)q.p, (int64_t)q.n }, vow_ai_searching(chat), vow_ai_thinks(chat), vf_, vl_); free(q.p); return r;
}
/* let the model search the web while it answers: Claude's web search tool, or OpenAI's Responses API */
static VS_u8 vow_chat_search(VowArena *a, VS_u8 chat, bool on, VOW_LOCP) {
    VS_u8 m = vow_lit("\"\""); vow_ai_need_chat(chat, vf_, vl_); ai_raw(chat, "model", &m);
    return vow_ai_chat_with(a, chat, m, on, vow_ai_thinks(chat), vf_, vl_);
}
/* whether a reasoning model thinks before it answers (on by default); off is quicker, notably for local models.
   Sent to OpenAI's gpt-5 models and to other OpenAI-style servers (Ollama...); Claude only thinks when asked. */
static VS_u8 vow_chat_think(VowArena *a, VS_u8 chat, bool on, VOW_LOCP) {
    VS_u8 m = vow_lit("\"\""); vow_ai_need_chat(chat, vf_, vl_); ai_raw(chat, "model", &m);
    return vow_ai_chat_with(a, chat, m, vow_ai_searching(chat), on, vf_, vl_);
}
/* add blocks (a JSON list body without brackets) as role's message; a user message right after a user
   message joins it, so text and every tool result of one turn travel together */
static VS_u8 vow_chat_push(VowArena *a, VS_u8 chat, const char *role, const char *blocks, size_t bn, VOW_LOCP) {
    vow_ai_need_chat(chat, vf_, vl_);
    VS_u8 msgs; ai_raw(chat, "messages", &msgs);
    int64_t n = vow_json_len(chat, ai_cs("messages"), vf_, vl_);
    VowMB o = {0};
    if (n > 0) {
        char p[48]; snprintf(p, sizeof p, "messages.%lld", (long long)(n - 1));
        VS_u8 last, lrole, lcont; ai_raw(chat, p, &last);
        bool same = ai_raw(last, "role", &lrole) && lrole.len == (int64_t)strlen(role) + 2 && !memcmp(lrole.ptr + 1, role, strlen(role))
                    && !strcmp(role, "user") && ai_raw(last, "content", &lcont);
        if (same) {                                       /* splice the new blocks into the last message's content */
            vmb_put(&o, chat.ptr, (size_t)(lcont.ptr - chat.ptr));
            if (lcont.ptr[0] == '"') { vmb_str(&o, "[{\"type\":\"text\",\"text\":"); vmb_raw(&o, lcont); vmb_str(&o, "},"); }
            else { vmb_put(&o, lcont.ptr, (size_t)lcont.len - 1); if (vow_json_len(lcont, ai_cs(""), vf_, vl_) > 0) vmb_put(&o, ",", 1); }
            vmb_put(&o, blocks, bn); vmb_put(&o, "]", 1);
            const uint8_t *rest = lcont.ptr + lcont.len; vmb_put(&o, rest, (size_t)(chat.ptr + chat.len - rest));
            VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p); return r;
        }
    }
    const uint8_t *close = msgs.ptr + msgs.len - 1;     /* the ']' of the messages list */
    vmb_put(&o, chat.ptr, (size_t)(close - chat.ptr));
    if (n > 0) vmb_put(&o, ",", 1);
    vmb_str(&o, "{\"role\":\""); vmb_str(&o, role); vmb_str(&o, "\",\"content\":["); vmb_put(&o, blocks, bn); vmb_str(&o, "]}");
    vmb_put(&o, close, (size_t)(chat.ptr + chat.len - close));
    VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p); return r;
}
static VS_u8 vow_chat_add(VowArena *a, VS_u8 chat, VS_u8 role, VS_u8 text, VOW_LOCP) {
    if (!ai_eq(role, "user") && !ai_eq(role, "assistant")) vow_panic("chat_add: the role is \"user\" or \"assistant\" (the system prompt goes in chat_new)", vf_, vl_);
    VowMB b = {0}; vmb_str(&b, "{\"type\":\"text\",\"text\":"); vmb_q(&b, text); vmb_str(&b, "}");
    VS_u8 r = vow_chat_push(a, chat, ai_eq(role, "user") ? "user" : "assistant", b.p, b.n, vf_, vl_); free(b.p); return r;
}
static VS_u8 vow_chat_tool_result(VowArena *a, VS_u8 chat, VS_u8 id, VS_u8 result, VOW_LOCP) {
    if (id.len == 0) vow_panic("chat_tool_result: the call id is empty; pass the id of a ToolCall from chat_turn", vf_, vl_);
    VowMB b = {0}; vmb_str(&b, "{\"type\":\"tool_result\",\"tool_use_id\":"); vmb_q(&b, id); vmb_str(&b, ",\"content\":"); vmb_q(&b, result); vmb_str(&b, "}");
    VS_u8 r = vow_chat_push(a, chat, "user", b.p, b.n, vf_, vl_); free(b.p); return r;
}
/* ---- vectors ---- */
static VS_f64 ai_vec_parse(VowArena *a, VS_u8 arr, VOW_LOCP) {
    int64_t n = vow_json_len(arr, ai_cs(""), vf_, vl_); if (n < 0) n = 0;
    VS_f64 v = { (double *)vow_arena_alloc(a, n ? n * 8 : 8, 16, vf_, vl_), n };
    const uint8_t *p = vj_ws(arr.ptr + 1, arr.ptr + arr.len), *e = arr.ptr + arr.len;
    for (int64_t i = 0; i < n && p < e; i++) {
        char b[64]; const uint8_t *q = vj_skip(p, e); if (!q) break;
        int64_t k = q - p; if (k > 63) k = 63; memcpy(b, p, (size_t)k); b[k] = 0; v.ptr[i] = strtod(b, NULL);
        p = vj_ws(q, e); if (p < e && *p == ',') p = vj_ws(p + 1, e);
    }
    return v;
}
static double vow_cosine(VS_f64 x, VS_f64 y, VOW_LOCP) {
    if (x.len != y.len) vow_panic("cosine: the vectors have different lengths (were they made by different embedding models?)", vf_, vl_);
    double d = 0, nx = 0, ny = 0;
    for (int64_t i = 0; i < x.len; i++) { d += x.ptr[i] * y.ptr[i]; nx += x.ptr[i] * x.ptr[i]; ny += y.ptr[i] * y.ptr[i]; }
    return nx > 0 && ny > 0 ? d / (sqrt(nx) * sqrt(ny)) : 0.0;
}
static VS_u8 vow_vec_json(VowArena *a, VS_f64 v, VOW_LOCP) {
    VowMB o = {0}; vmb_put(&o, "[", 1);
    for (int64_t i = 0; i < v.len; i++) { char b[40]; int n = snprintf(b, sizeof b, "%s%.9g", i ? "," : "", v.ptr[i]); vmb_put(&o, b, (size_t)n); }
    vmb_put(&o, "]", 1); VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p); return r;
}
static VS_f64 vow_json_vec(VowArena *a, VS_u8 j, VS_u8 path, VOW_LOCP) {
    const uint8_t *ve, *v = vj_find(j, path, &ve);
    if (!v || *v != '[') return (VS_f64){ (double *)vow_arena_alloc(a, 8, 16, vf_, vl_), 0 };
    return ai_vec_parse(a, (VS_u8){ (uint8_t *)v, ve - v }, vf_, vl_);
}
