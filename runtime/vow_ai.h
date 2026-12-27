/* ---------- AI models (effect Model) ----------
   One API over Claude (Messages API), OpenAI and any OpenAI-compatible server (Ollama, vLLM,
   LM Studio, llama.cpp), so large, small and vision models are called the same way.

   Which model: a conversation's own model (chat_model), else VOW_MODEL. A name may say where it runs:
     "claude-opus-5-5" or "anthropic:NAME"   Claude, with ANTHROPIC_API_KEY
     "openai:NAME"                           OpenAI, with OPENAI_API_KEY
     "ollama:NAME"                           a local Ollama (OLLAMA_HOST, default 127.0.0.1:11434), no key
     "ollama-cloud:NAME"                     Ollama's cloud models at ollama.com, with OLLAMA_API_KEY
                                             (OLLAMA_CLOUD_URL for another address)
     "google:NAME"                           Google's Gemini models, with GEMINI_API_KEY
     "subq:NAME"                             SubQuadratic's language models, with SUBQ_API_KEY
     "NAME@http://HOST:PORT"                 any OpenAI-compatible server (Ollama, LM Studio, vLLM), no key sent
   A bare name goes to Claude when ANTHROPIC_API_KEY is set, else to OpenAI. VOW_MODEL_URL replaces the
   endpoint (any OpenAI-compatible service); a server on this machine needs no key.
   Embeddings: VOW_EMBED_MODEL (default text-embedding-3-small), VOW_EMBED_URL.
   VOW_MODEL_TIMEOUT (seconds, default 120) and VOW_MODEL_EXTRA (a JSON object of extra request fields).

   A conversation is JSON text the program holds: {"model":"","system":"...","messages":[...]}.
   Messages use the Claude block shapes (text, image, tool_use, tool_result); they are turned into
   OpenAI's shapes when a call goes there. A Claude reply is kept exactly as it came back.

   Record/replay: VOW_MODEL_CASSETTE=file replays recorded answers with no network or key;
   VOW_MODEL_MODE=record calls live and appends. Keys never go on a command line or into a file.
   A key not in the environment is looked for in the OS keychain (keychain_set), so an app can ask for it once.
   chat_search turns on web search: Claude's web search tool, or OpenAI's Responses API.
   chat_think(chat, false) asks a reasoning model to answer without thinking first (OpenAI's gpt-5, Ollama...).
   model_set(setting, value) sets any of these from the program (an app keeps them in its own settings), over the
   environment's: model, url, extra, timeout, embed_model, embed_url, ollama_host, ollama_cloud_url, decide_model,
   decide_timeout.
   Keys stay in the keychain under their own names (OPENAI_API_KEY, ANTHROPIC_API_KEY, OLLAMA_API_KEY, GEMINI_API_KEY,
   SUBQ_API_KEY). */

#define VOW_AI_MAX_TOKENS 16000
typedef struct { bool anth; bool keyless; bool resp; bool google; char url[1024]; char model[256]; char key[600]; } VowAiCfg;   /* resp: OpenAI's Responses API */
static int64_t vow_ai_calls, vow_ai_tokens_in, vow_ai_tokens_out;
static pthread_mutex_t vow_ai_mu = PTHREAD_MUTEX_INITIALIZER;   /* usage counters and the cassette file */

/* the model settings, by name and by the environment variable a value set by model_set stands over. A value once
   set is never freed, so a call reading one on another thread is never left holding freed text. */
static const char *const vow_ai_setting_names[] = { "model", "url", "extra", "timeout", "embed_model", "embed_url", "ollama_host", "ollama_cloud_url", "decide_model", "decide_timeout" };
static const char *const vow_ai_setting_envs[] = { "VOW_MODEL", "VOW_MODEL_URL", "VOW_MODEL_EXTRA", "VOW_MODEL_TIMEOUT", "VOW_EMBED_MODEL", "VOW_EMBED_URL", "OLLAMA_HOST", "OLLAMA_CLOUD_URL", "VOW_DECIDE_MODEL", "VOW_DECIDE_TIMEOUT" };
#define VOW_AI_SETTINGS ((int)(sizeof vow_ai_setting_names / sizeof *vow_ai_setting_names))
static char *vow_ai_set_values[VOW_AI_SETTINGS];
static pthread_mutex_t vow_ai_set_mu = PTHREAD_MUTEX_INITIALIZER;
static int vow_ai_setting_index(VS_u8 name) {
    for (int i = 0; i < VOW_AI_SETTINGS; i++)
        if ((size_t)name.len == strlen(vow_ai_setting_names[i]) && !memcmp(name.ptr, vow_ai_setting_names[i], (size_t)name.len)) return i;
    return -1;
}
/* a setting by its environment variable's name: what the program set, else the environment */
static const char *vow_ai_env(const char *env) {
    for (int i = 0; i < VOW_AI_SETTINGS; i++) if (!strcmp(env, vow_ai_setting_envs[i])) {
        pthread_mutex_lock(&vow_ai_set_mu); const char *v = vow_ai_set_values[i]; pthread_mutex_unlock(&vow_ai_set_mu);
        return v ? v : getenv(env);
    }
    return getenv(env);
}
/* model_set: false for a setting it does not know or a value with a line break in it */
static bool vow_model_set(VS_u8 name, VS_u8 value, VOW_LOCP) {
    (void)vf_; (void)vl_;
    int i = vow_ai_setting_index(name);
    if (i < 0 || memchr(value.ptr, '\n', (size_t)value.len) || memchr(value.ptr, '\r', (size_t)value.len) || memchr(value.ptr, 0, (size_t)value.len)) return false;
    char *v = malloc((size_t)value.len + 1); if (!v) return false;
    memcpy(v, value.ptr, (size_t)value.len); v[value.len] = 0;
    pthread_mutex_lock(&vow_ai_set_mu); vow_ai_set_values[i] = v; pthread_mutex_unlock(&vow_ai_set_mu);
    return true;
}
/* model_setting: the value a call would use now, "" for none or a setting it does not know */
static VS_u8 vow_model_setting(VowArena *a, VS_u8 name, VOW_LOCP) {
    int i = vow_ai_setting_index(name);
    const char *v = i < 0 ? NULL : vow_ai_env(vow_ai_setting_envs[i]);
    if (!v) return vow_lit("");
    int64_t n = (int64_t)strlen(v); VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, v, (size_t)n); return r;
}

static uint64_t vow_fnv(const uint8_t *p, int64_t n, uint64_t h) {
    for (int64_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h;
}
/* ---- which model, where, and with which key ---- */
static bool vow_ai_local(const char *url) {
    const char *h = strstr(url, "://"); h = h ? h + 3 : url;
    return ai_prefix(h, "127.0.0.1") || ai_prefix(h, "localhost") || ai_prefix(h, "[::1]");
}
/* c->key from a service's own key: the environment, one secret() took out of it, or the keychain. missing: what to say
   when there is none (NULL: go without) */
static const char *vow_ai_own_key(VowAiCfg *c, const char *env, const char *missing) {
    const char *k = getenv(env);
    if (!k || !*k) k = vow_secret_value(env);
    char *kv = NULL; size_t kl = 0;
#ifndef VOW_WASM
    if ((!k || !*k) && missing) k = kv = vow_kc_get(env, &kl);   /* typed into an app once */
#endif
    if (!k || !*k) return missing;
    int n = snprintf(c->key, sizeof c->key, "Authorization: Bearer %s", k);
    if (kv) { volatile char *z = kv; for (size_t i = 0; i < kl; i++) z[i] = 0; free(kv); }
    return n >= (int)sizeof c->key || strchr(c->key, '\n') || strchr(c->key, '\r') ? "the API key is not valid" : NULL;
}
/* services with an OpenAI-compatible API, each with its own address and key (never the OpenAI or Anthropic one) */
typedef struct { const char *prefix, *base, *key, *noname, *nokey; bool google; } VowAiService;
static const VowAiService vow_ai_services[] = {
    { "google:", "https://generativelanguage.googleapis.com/v1beta/openai", "GEMINI_API_KEY", "the model name after google: is missing or too long",
      "set GEMINI_API_KEY (a key from Google AI Studio) to use a google: model", true },
    { "subq:", "https://api.subq.ai/v1", "SUBQ_API_KEY", "the model name after subq: is missing or too long",
      "set SUBQ_API_KEY (a key from subq.ai) to use a subq: model", false },
};
static const char *vow_ai_cfg(VowAiCfg *c, VS_u8 want, bool embed) {
    memset(c, 0, sizeof *c);
    char wm[256] = ""; if (want.len > 0 && want.len < (int64_t)sizeof wm) { memcpy(wm, want.ptr, (size_t)want.len); wm[want.len] = 0; }
    const char *m = *wm ? wm : vow_ai_env(embed ? "VOW_EMBED_MODEL" : "VOW_MODEL");
    if (m && !*m) m = NULL;
    const char *ak = getenv("ANTHROPIC_API_KEY"), *ok = getenv("OPENAI_API_KEY"), *u = vow_ai_env(embed ? "VOW_EMBED_URL" : "VOW_MODEL_URL");
    if (!ak || !*ak) ak = vow_secret_value("ANTHROPIC_API_KEY");   /* still usable after secret() took it out of the environment */
    if (!ok || !*ok) ok = vow_secret_value("OPENAI_API_KEY");
    if (ak && !*ak) ak = NULL;
    if (ok && !*ok) ok = NULL;
    const char *name = m, *path = embed ? "/v1/embeddings" : "/v1/chat/completions";
    const char *at = m ? strstr(m, "@http") : NULL;
    if (at && (ai_prefix(at + 1, "http://") || ai_prefix(at + 1, "https://"))) {
        /* NAME@URL: an OpenAI-compatible server (Ollama, LM Studio, vLLM...) named by the program; it is
           never sent the OpenAI or Anthropic key */
        size_t nl = (size_t)(at - m), ul = strlen(at + 1);
        if (nl == 0 || nl >= sizeof c->model) return "the model name before @ is missing or too long";
        while (ul > 0 && at[ul] == '/') ul--;
        if (ul >= 3 && !memcmp(at + 1 + ul - 3, "/v1", 3)) ul -= 3;
        if (ul + strlen(path) >= sizeof c->url || memchr(at + 1, ' ', ul) || memchr(at + 1, '"', ul)) return "the server address after @ is not valid";
        memcpy(c->url, at + 1, ul); strcpy(c->url + ul, path);
        memcpy(c->model, m, nl); c->model[nl] = 0;
        c->keyless = true;
        return NULL;
    }
    if (ai_prefix(m, "ollama-cloud:")) {
        /* Ollama's cloud: OpenAI-compatible at ollama.com, with its own key (never the OpenAI or Anthropic one) */
        const char *cu = vow_ai_env("OLLAMA_CLOUD_URL"); if (!cu || !*cu) cu = "https://ollama.com";
        size_t ul = strlen(cu);
        while (ul > 0 && cu[ul - 1] == '/') ul--;
        if (ul >= 3 && !memcmp(cu + ul - 3, "/v1", 3)) ul -= 3;
        if (ul + strlen(path) >= sizeof c->url) return "OLLAMA_CLOUD_URL is too long";
        memcpy(c->url, cu, ul); strcpy(c->url + ul, path);
        if (!m[13] || strlen(m + 13) >= sizeof c->model) return "the model name after ollama-cloud: is missing or too long";
        strcpy(c->model, m + 13);
        return vow_ai_own_key(c, "OLLAMA_API_KEY", "set OLLAMA_API_KEY (a key from ollama.com) to use an ollama-cloud: model");
    }
    for (size_t i = 0; i < sizeof vow_ai_services / sizeof *vow_ai_services; i++) {
        const VowAiService *s = &vow_ai_services[i];
        if (!ai_prefix(m, s->prefix)) continue;
        const char *nm = m + strlen(s->prefix);
        if (!*nm || strlen(nm) >= sizeof c->model) return s->noname;
        strcpy(c->model, nm);
        if (u && strlen(u) >= sizeof c->url) return "VOW_MODEL_URL is too long";
        if (u && *u) strcpy(c->url, u); else snprintf(c->url, sizeof c->url, "%s%s", s->base, path + 3);   /* path less its /v1 */
        c->google = s->google;
        c->keyless = vow_ai_local(c->url);
        return vow_ai_own_key(c, s->key, c->keyless ? NULL : s->nokey);
    }
    if (ai_prefix(m, "ollama:")) {
        const char *oh = vow_ai_env("OLLAMA_HOST"); if (!oh || !*oh) oh = "127.0.0.1:11434";
        snprintf(c->url, sizeof c->url, "%s%s%s", strstr(oh, "://") ? "" : "http://", oh, path);
        name = m + 7; c->keyless = true;
    } else if (ai_prefix(m, "openai:")) { name = m + 7; }
    else if (ai_prefix(m, "anthropic:")) { name = m + 10; c->anth = true; }
    else if (ai_prefix(m, "claude")) c->anth = true;
    else c->anth = !embed && ak && !(m && ok && !ai_prefix(m, "claude") && u);
    if (embed && c->anth) return "embed: Claude has no embeddings endpoint; set VOW_EMBED_MODEL, e.g. ollama:nomic-embed-text, or OPENAI_API_KEY";
    if (!name) name = embed ? "text-embedding-3-small" : c->anth ? "claude-opus-5-5" : "gpt-4o-mini";
    if (strlen(name) >= sizeof c->model) return "the model name is too long";
    strcpy(c->model, name);
    if (u && *u) { if (strlen(u) >= sizeof c->url) return "VOW_MODEL_URL is too long"; strcpy(c->url, u); }
    else if (!*c->url) strcpy(c->url, c->anth ? "https://api.anthropic.com/v1/messages"
                                     : embed ? "https://api.openai.com/v1/embeddings" : "https://api.openai.com/v1/chat/completions");
    if (vow_ai_local(c->url)) c->keyless = true;
    const char *key = c->anth ? ak : ok;
    char *kv = NULL; size_t kl = 0;
#ifndef VOW_WASM
    if (!key && !c->keyless) key = kv = vow_kc_get(c->anth ? "ANTHROPIC_API_KEY" : "OPENAI_API_KEY", &kl);   /* typed into an app once */
#endif
    if (key) {
        int n = c->anth ? snprintf(c->key, sizeof c->key, "x-api-key: %s", key) : snprintf(c->key, sizeof c->key, "Authorization: Bearer %s", key);
        if (kv) { volatile char *z = kv; for (size_t i = 0; i < kl; i++) z[i] = 0; free(kv); }
        if (n >= (int)sizeof c->key || strchr(c->key, '\n') || strchr(c->key, '\r')) return "the API key is not valid";
    } else if (!c->keyless)
        return c->anth ? "set ANTHROPIC_API_KEY, use a local model (VOW_MODEL=ollama:llama3.2), or VOW_MODEL_CASSETTE to replay recorded answers"
                       : "set OPENAI_API_KEY or ANTHROPIC_API_KEY, use a local model (VOW_MODEL=ollama:llama3.2), or VOW_MODEL_CASSETTE to replay recorded answers";
    return NULL;
}

/* a conversation that searches the web (chat_search): Claude uses its web search tool; OpenAI's own API answers
   through the Responses API, which searches for any model. Other servers have no web search. */
static const char *vow_ai_search_cfg(VowAiCfg *c, VS_u8 chat, bool tools) {
    if (!vow_ai_searching(chat) || c->anth) return NULL;
    if (strcmp(c->url, "https://api.openai.com/v1/chat/completions"))
        return "chat_search: web search needs Claude or OpenAI's own API (not VOW_MODEL_URL or a local model)";
    if (tools) return "chat_search: with OpenAI, a conversation that searches the web cannot also have tools; use Claude for both";
    strcpy(c->url, "https://api.openai.com/v1/responses"); c->resp = true;
    return NULL;
}

/* ---- the cassette: one line per answer, "<16 hex>\t<escaped text>" ---- */
static char *vow_ai_cas_get(const char *key) {
    const char *cas = getenv("VOW_MODEL_CASSETTE"); if (!cas || !*cas) return NULL;
    FILE *f = fopen(cas, "rb"); if (!f) return NULL;
    char *line = NULL, *out = NULL; size_t cap = 0; ssize_t n;
    while (!out && (n = vow_getline(&line, &cap, f)) > 0) {
        if (n > 17 && memcmp(line, key, 16) == 0 && line[16] == '\t') {
            char *s = line + 17; int64_t m = n - 17; if (m && s[m - 1] == '\n') m--;
            out = (char *)malloc((size_t)m + 1); int64_t k = 0;
            for (int64_t i = 0; i < m; i++) {
                if (s[i] == '\\' && i + 1 < m) { i++; out[k++] = s[i] == 'n' ? '\n' : s[i] == 't' ? '\t' : s[i]; }
                else out[k++] = s[i];
            }
            out[k] = 0;
        }
    }
    free(line); fclose(f); return out;
}
static void vow_ai_cas_put(const char *key, const uint8_t *v, int64_t n) {
    const char *cas = getenv("VOW_MODEL_CASSETTE"); if (!cas || !*cas) return;
    pthread_mutex_lock(&vow_ai_mu);
    FILE *f = fopen(cas, "ab");
    if (f) {
        fprintf(f, "%s\t", key);
        for (int64_t i = 0; i < n; i++) {
            uint8_t c = v[i];
            if (c == '\\') fputs("\\\\", f); else if (c == '\n') fputs("\\n", f); else if (c == '\t') fputs("\\t", f); else fputc(c, f);
        }
        fputc('\n', f); fclose(f);
    }
    pthread_mutex_unlock(&vow_ai_mu);
}
static int vow_ai_mode(void) {             /* 0 live, 1 replay, 2 record */
    const char *cas = getenv("VOW_MODEL_CASSETTE"), *mode = getenv("VOW_MODEL_MODE");
    if (!cas || !*cas) return 0;
    return mode && !strcmp(mode, "record") ? 2 : 1;
}

static const char *vow_ai_image_type(VS_u8 d) {
    if (d.len > 8 && !memcmp(d.ptr, "\x89PNG", 4)) return "image/png";
    if (d.len > 3 && d.ptr[0] == 0xFF && d.ptr[1] == 0xD8) return "image/jpeg";
    if (d.len > 6 && !memcmp(d.ptr, "GIF8", 4)) return "image/gif";
    if (d.len > 12 && !memcmp(d.ptr, "RIFF", 4) && !memcmp(d.ptr + 8, "WEBP", 4)) return "image/webp";
    return NULL;
}
/* an image's bytes as a content block; "" when they are not a PNG, JPEG, GIF or WebP image of at most 5 MB, else why */
static const char *vow_ai_image_bytes(VowArena *a, VowMB *b, VS_u8 d, VOW_LOCP) {
    const char *mt = vow_ai_image_type(d);
    if (!mt) return "is not a PNG, JPEG, GIF or WebP image";
    if (d.len > 5 * 1024 * 1024) return "is over 5 MB; make it smaller first";
    VS_u8 b64 = vow_b64_enc(a, d, false, vf_, vl_);
    vmb_str(b, "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\""); vmb_str(b, mt);
    vmb_str(b, "\",\"data\":\""); vmb_raw(b, b64); vmb_str(b, "\"}}");
    return "";
}
static void vow_ai_image_block(VowArena *a, VowMB *b, VS_u8 path, VOW_LOCP) {
    VS_u8 d = vow_read_file(a, path, vf_, vl_);
    const char *mt = vow_ai_image_type(d);
    char msg[300];
    if (!mt) { snprintf(msg, sizeof msg, "%.*s is not a PNG, JPEG, GIF or WebP image", (int)(path.len > 200 ? 200 : path.len), (const char *)path.ptr); vow_panic(msg, vf_, vl_); }
    if (d.len > 5 * 1024 * 1024) { snprintf(msg, sizeof msg, "%.*s is over 5 MB; make it smaller first", (int)(path.len > 200 ? 200 : path.len), (const char *)path.ptr); vow_panic(msg, vf_, vl_); }
    VS_u8 b64 = vow_b64_enc(a, d, false, vf_, vl_);
    vmb_str(b, "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\""); vmb_str(b, mt);
    vmb_str(b, "\",\"data\":\""); vmb_raw(b, b64); vmb_str(b, "\"}}");
}
static VS_u8 vow_chat_add_image(VowArena *a, VS_u8 chat, VS_u8 path, VS_u8 text, VOW_LOCP) {
    VowMB b = {0}; vow_ai_image_block(a, &b, path, vf_, vl_);
    if (text.len) { vmb_str(&b, ",{\"type\":\"text\",\"text\":"); vmb_q(&b, text); vmb_str(&b, "}"); }
    VS_u8 r = vow_chat_push(a, chat, "user", b.p, b.n, vf_, vl_); free(b.p); return r;
}

/* ---- request bodies ---- */
/* each field of a JSON object as ,"key":value; the one named skip (with its quotes, or NULL) is given back instead */
static VS_u8 vow_ai_fields(VowMB *b, VS_u8 obj, const char *skip, bool resp) {
    VS_u8 skipped = { NULL, 0 };
    const uint8_t *e = obj.ptr + obj.len - 1, *p = vj_ws(obj.ptr + 1, e);
    while (p < e) {
        const uint8_t *ks = p, *ke = vj_str_end(p, e); p = vj_ws(ke, e) + 1;
        const uint8_t *vs = vj_ws(p, e), *ve = vj_skip(vs, e);
        VS_u8 key = { (uint8_t *)ks, (int64_t)(ke - ks) };
        if (skip && ai_eq(key, skip)) skipped = (VS_u8){ (uint8_t *)vs, (int64_t)(ve - vs) };
        else if (resp && ai_eq(key, "\"reasoning_effort\"")) {      /* the Responses API takes it as reasoning.effort */
            vmb_str(b, ",\"reasoning\":{\"effort\":"); vmb_put(b, vs, (size_t)(ve - vs)); vmb_put(b, "}", 1);
        } else { vmb_put(b, ",", 1); vmb_put(b, ks, (size_t)(ve - ks)); }
        p = vj_ws(ve, e); if (p < e && *p == ',') p = vj_ws(p + 1, e);
    }
    return skipped;
}
/* VOW_MODEL_EXTRA's fields, less skip, which is given back for the caller to write */
static VS_u8 vow_ai_extra(VowMB *b, const char *skip, bool resp, VOW_LOCP) {
    VS_u8 none = { NULL, 0 };
    const char *extra = vow_ai_env("VOW_MODEL_EXTRA"); if (!extra) return none;
    size_t xn = strlen(extra);
    while (xn && (extra[xn - 1] == ' ' || extra[xn - 1] == '\n')) xn--;
    while (xn && (*extra == ' ' || *extra == '\n')) { extra++; xn--; }
    if (!xn) return none;
    VS_u8 obj = { (uint8_t *)extra, (int64_t)xn };
    if (extra[0] != '{' || extra[xn - 1] != '}' || !vow_json_valid(obj, vf_, vl_))
        vow_panic("VOW_MODEL_EXTRA must be a JSON object, e.g. {\"reasoning_effort\":\"none\"}", vf_, vl_);
    return vow_ai_fields(b, obj, skip, resp);
}
/* tool_result content: a string, or blocks whose text is joined */
static void vow_ai_text_of(VowArena *a, VowMB *b, VS_u8 v, VOW_LOCP) {
    if (v.ptr[0] == '"') { vmb_raw(b, v); return; }
    VowMB t = {0}; vmb_put(&t, "", 0); VS_u8 blk;
    for (int i = 0; ; i++) {
        char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(v, p, &blk)) break;
        VS_u8 s = ai_str(a, blk, "text", vf_, vl_); vmb_raw(&t, s);
    }
    vmb_json(b, (const uint8_t *)t.p, (int64_t)t.n); free(t.p);
}
/* Claude's messages as they are, less what Google put on its tool calls (extra_content), which Claude refuses: a
   conversation may change model half way */
static void vow_ai_anth_messages(VowArena *a, VowMB *b, VS_u8 msgs, VOW_LOCP) {
    VS_u8 m, cont, blk, v;
    if (!vow_contains(msgs, vow_lit("\"extra_content\""), vf_, vl_)) { vmb_raw(b, msgs); return; }
    vmb_put(b, "[", 1);
    for (int i = 0; ; i++) {
        char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(msgs, p, &m)) break;
        if (i) vmb_put(b, ",", 1);
        if (!ai_raw(m, "content", &cont) || cont.ptr[0] != '[') { vmb_raw(b, m); continue; }
        vmb_str(b, "{\"role\":"); vmb_q(b, ai_str(a, m, "role", vf_, vl_)); vmb_str(b, ",\"content\":[");
        for (int k = 0; ; k++) {
            snprintf(p, sizeof p, "%d", k); if (!ai_raw(cont, p, &blk)) break;
            if (k) vmb_put(b, ",", 1);
            if (!ai_eq(ai_str(a, blk, "type", vf_, vl_), "tool_use") || !ai_raw(blk, "extra_content", &v)) { vmb_raw(b, blk); continue; }
            vmb_str(b, "{\"type\":\"tool_use\"");
            static const char *const keep[] = { "id", "name", "input" };
            for (int j = 0; j < 3; j++) if (ai_raw(blk, keep[j], &v)) { vmb_str(b, ",\""); vmb_str(b, keep[j]); vmb_str(b, "\":"); vmb_raw(b, v); }
            vmb_put(b, "}", 1);
        }
        vmb_str(b, "]}");
    }
    vmb_put(b, "]", 1);
}
/* google: a tool call carries back the signature Google sent with it; without it the next turn is refused, and no other
   server is sent it */
static void vow_ai_oai_messages(VowArena *a, VowMB *b, VS_u8 sys, VS_u8 msgs, bool google, VOW_LOCP) {
    bool first = true;
    if (sys.len > 2) { vmb_str(b, "{\"role\":\"system\",\"content\":"); vmb_raw(b, sys); vmb_str(b, "}"); first = false; }
    VS_u8 m;
    for (int i = 0; ; i++) {
        char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(msgs, p, &m)) break;
        VS_u8 role = ai_str(a, m, "role", vf_, vl_), cont;
        if (!ai_raw(m, "content", &cont)) continue;
        bool user = ai_eq(role, "user");
        if (cont.ptr[0] == '"') {
            if (!first) vmb_put(b, ",", 1); first = false;
            vmb_str(b, user ? "{\"role\":\"user\",\"content\":" : "{\"role\":\"assistant\",\"content\":"); vmb_raw(b, cont); vmb_str(b, "}");
            continue;
        }
        VowMB text = {0}, parts = {0}, calls = {0}; vmb_put(&text, "", 0); vmb_put(&parts, "", 0); vmb_put(&calls, "", 0);
        bool image = false; int nparts = 0, ncalls = 0; VS_u8 blk;
        for (int k = 0; ; k++) {
            snprintf(p, sizeof p, "%d", k); if (!ai_raw(cont, p, &blk)) break;
            VS_u8 ty = ai_str(a, blk, "type", vf_, vl_), v;
            if (ai_eq(ty, "text") && ai_raw(blk, "text", &v)) {
                VS_u8 s = ai_str(a, blk, "text", vf_, vl_); vmb_raw(&text, s);
                if (nparts++) vmb_put(&parts, ",", 1);
                vmb_str(&parts, "{\"type\":\"text\",\"text\":"); vmb_raw(&parts, v); vmb_str(&parts, "}");
            } else if (ai_eq(ty, "image")) {
                VS_u8 mt = ai_str(a, blk, "source.media_type", vf_, vl_), data = ai_str(a, blk, "source.data", vf_, vl_);
                if (nparts++) vmb_put(&parts, ",", 1);
                vmb_str(&parts, "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:"); vmb_raw(&parts, mt);
                vmb_str(&parts, ";base64,"); vmb_raw(&parts, data); vmb_str(&parts, "\"}}"); image = true;
            } else if (ai_eq(ty, "tool_result")) {
                if (!first) vmb_put(b, ",", 1); first = false;
                vmb_str(b, "{\"role\":\"tool\",\"tool_call_id\":"); ai_raw(blk, "tool_use_id", &v); vmb_raw(b, v);
                vmb_str(b, ",\"content\":"); if (ai_raw(blk, "content", &v)) vow_ai_text_of(a, b, v, vf_, vl_); else vmb_str(b, "\"\"");
                vmb_str(b, "}");
            } else if (ai_eq(ty, "tool_use")) {
                VS_u8 id, nm, in = { (uint8_t *)"{}", 2 };
                ai_raw(blk, "id", &id); ai_raw(blk, "name", &nm); ai_raw(blk, "input", &in);
                if (ncalls++) vmb_put(&calls, ",", 1);
                vmb_str(&calls, "{\"id\":"); vmb_raw(&calls, id); vmb_str(&calls, ",\"type\":\"function\",\"function\":{\"name\":");
                vmb_raw(&calls, nm); vmb_str(&calls, ",\"arguments\":"); vmb_q(&calls, in); vmb_str(&calls, "}");
                if (google && ai_raw(blk, "extra_content", &v)) { vmb_str(&calls, ",\"extra_content\":"); vmb_raw(&calls, v); }
                vmb_str(&calls, "}");
            }                                                 /* thinking blocks stay with Claude */
        }
        if (nparts || ncalls) {
            if (!first) vmb_put(b, ",", 1); first = false;
            vmb_str(b, user ? "{\"role\":\"user\",\"content\":" : "{\"role\":\"assistant\",\"content\":");
            if (image) { vmb_put(b, "[", 1); vmb_put(b, parts.p, parts.n); vmb_put(b, "]", 1); }
            else if (!nparts && ncalls) vmb_str(b, "null");
            else vmb_json(b, (const uint8_t *)text.p, (int64_t)text.n);
            if (ncalls) { vmb_str(b, ",\"tool_calls\":["); vmb_put(b, calls.p, calls.n); vmb_str(b, "]"); }
            vmb_str(b, "}");
        }
        free(text.p); free(parts.p); free(calls.p);
    }
}
static VS_u8 vow_ai_text(VowArena *a, VS_u8 content, VOW_LOCP);
/* chat: the conversation; tools: JSON list of tool() texts or empty; schema: JSON Schema text or empty */
static char *vow_ai_body(VowArena *a, const VowAiCfg *c, VS_u8 chat, VS_u8 tools, VS_u8 schema, bool stream, size_t *bn, VOW_LOCP) {
    VS_u8 sys = { (uint8_t *)"\"\"", 2 }, msgs; ai_raw(chat, "system", &sys); ai_raw(chat, "messages", &msgs);
    VowMB b = {0};
    vmb_str(&b, "{\"model\":"); vmb_json(&b, (const uint8_t *)c->model, (int64_t)strlen(c->model));
    /* a typed answer has an output_config of its own for Claude: what extra says there (the effort) goes in beside it */
    VS_u8 conf = vow_ai_extra(&b, c->anth && schema.len ? "\"output_config\"" : NULL, c->resp, vf_, vl_);
    if (stream) vmb_str(&b, c->anth || c->resp ? ",\"stream\":true" : ",\"stream\":true,\"stream_options\":{\"include_usage\":true}");
    if (c->resp) {                                    /* OpenAI's Responses API: messages as plain text, web search on */
        if (sys.len > 2) { vmb_str(&b, ",\"instructions\":"); vmb_raw(&b, sys); }
        vmb_str(&b, ",\"input\":["); VS_u8 m;
        for (int i = 0; ; i++) {
            char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(msgs, p, &m)) break;
            VS_u8 cont; if (!ai_raw(m, "content", &cont)) continue;
            if (i) vmb_put(&b, ",", 1);
            vmb_str(&b, ai_eq(ai_str(a, m, "role", vf_, vl_), "user") ? "{\"role\":\"user\",\"content\":" : "{\"role\":\"assistant\",\"content\":");
            if (cont.ptr[0] == '"') vmb_raw(&b, cont);
            else vmb_q(&b, vow_ai_text(a, cont, vf_, vl_));
            vmb_str(&b, "}");
        }
        vmb_str(&b, "],\"tools\":[{\"type\":\"web_search\"}]");
        if (schema.len) { vmb_str(&b, ",\"text\":{\"format\":{\"type\":\"json_schema\",\"name\":\"answer\",\"strict\":true,\"schema\":"); vmb_raw(&b, schema); vmb_str(&b, "}}"); }
    } else if (c->anth) {
        vmb_str(&b, stream ? ",\"max_tokens\":32000" : ",\"max_tokens\":16000");   /* a streamed reply may be a long document */
        if (sys.len > 2) { vmb_str(&b, ",\"system\":"); vmb_raw(&b, sys); }
        vmb_str(&b, ",\"messages\":"); vow_ai_anth_messages(a, &b, msgs, vf_, vl_);
        bool search = vow_ai_searching(chat);
        if (tools.len > 2 || search) {                /* Claude searches with its own server tool, beside the program's tools */
            vmb_str(&b, ",\"tools\":[");
            if (search) vmb_str(&b, "{\"type\":\"web_search_20260318\",\"name\":\"web_search\",\"max_uses\":5}");
            if (tools.len > 2) { if (search) vmb_put(&b, ",", 1); vmb_put(&b, tools.ptr + 1, (size_t)tools.len - 2); }
            vmb_str(&b, "]");
        }
        if (schema.len) { 
            vmb_str(&b, ",\"output_config\":{\"format\":{\"type\":\"json_schema\",\"schema\":"); vmb_raw(&b, schema); vmb_str(&b, "}");
            if (conf.len > 1 && conf.ptr[0] == '{') vow_ai_fields(&b, conf, "\"format\"", false);   /* the call's own format stands */
            vmb_str(&b, "}");
        }
        if (!strcmp(c->url, "https://api.anthropic.com/v1/messages") && (ai_prefix(c->model, "claude-opus-5") ||
            ai_prefix(c->model, "claude-sonnet-5-5") || ai_prefix(c->model, "claude-fable-5")) && !strstr(b.p, "\"fallbacks\""))
            vmb_str(&b, ",\"fallbacks\":\"default\"");      /* a declined answer is retried on a fallback model by the API */
    } else {
        vmb_str(&b, ",\"messages\":["); vow_ai_oai_messages(a, &b, sys, msgs, c->google, vf_, vl_); vmb_str(&b, "]");
        if (tools.len > 2) {
            vmb_str(&b, ",\"tools\":["); VS_u8 t;
            for (int i = 0; ; i++) {
                char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(tools, p, &t)) break;
                VS_u8 nm, ds = { (uint8_t *)"\"\"", 2 }, sc; ai_raw(t, "name", &nm); ai_raw(t, "description", &ds); ai_raw(t, "input_schema", &sc);
                if (i) vmb_put(&b, ",", 1);
                vmb_str(&b, "{\"type\":\"function\",\"function\":{\"name\":"); vmb_raw(&b, nm); vmb_str(&b, ",\"description\":"); vmb_raw(&b, ds);
                vmb_str(&b, ",\"parameters\":"); vmb_raw(&b, sc); vmb_str(&b, "}}");
            }
            vmb_str(&b, "]");
        }
        if (schema.len) { vmb_str(&b, ",\"response_format\":{\"type\":\"json_schema\",\"json_schema\":{\"name\":\"answer\",\"strict\":true,\"schema\":"); vmb_raw(&b, schema); vmb_str(&b, "}}"); }
    }
    /* chat_think(chat, false): OpenAI's older models refuse the field, so there only gpt-5 models get it. Gemini cannot
       stop thinking and most of its models refuse "none"; "low" is the least they all take */
    if (!c->anth && !vow_ai_thinks(chat) && (!strstr(c->url, "://api.openai.com/") || ai_prefix(c->model, "gpt-5"))
        && !strstr(b.p, c->resp ? "\"reasoning\"" : "\"reasoning_effort\""))      /* VOW_MODEL_EXTRA set it already */
        vmb_str(&b, c->resp ? ",\"reasoning\":{\"effort\":\"none\"}" : c->google ? ",\"reasoning_effort\":\"low\"" : ",\"reasoning_effort\":\"none\"");
    vmb_str(&b, "}");
    *bn = b.n; return b.p;
}
/* A secret's raw value that got into a prompt (an API echoing a key back, a key pasted into a chat) goes to the
   model as the secret's stand-in, as written and as JSON writes it. Only secrets this run has read are known.
   Values under 4 bytes are left alone: they would match ordinary text. */
static void vow_ai_scrub_form(char **p, size_t *n, const uint8_t *v, size_t vl, const char *mark) {
    size_t ml = strlen(mark), k = 0, hits = 0;
    for (size_t i = 0; i + vl <= *n; ) { if (!memcmp(*p + i, v, vl)) { hits++; i += vl; } else i++; }
    if (!hits) return;
    char *o = (char *)malloc(*n + hits * ml + 1);
    for (size_t i = 0; i < *n; ) {
        if (i + vl <= *n && !memcmp(*p + i, v, vl)) { memcpy(o + k, mark, ml); k += ml; i += vl; }
        else o[k++] = (*p)[i++];
    }
    vow_secret_free(*p, *n); *p = o; *n = k;
}
static char *vow_ai_scrub(const char *body, size_t bn, size_t *outn) {
    char *p = NULL; size_t n = bn;
    for (int i = 0; i < vow_nsecrets; i++) {
        VowSecret *S = &vow_secrets[i];
        if (S->len < 4) continue;
        if (!p) { p = (char *)malloc(bn + 1); memcpy(p, body, bn); }
        VowMB j = {0}; vmb_json(&j, S->val, (int64_t)S->len);
        vow_ai_scrub_form(&p, &n, S->val, S->len, S->mark);
        if (j.n - 2 != S->len || memcmp(j.p + 1, S->val, S->len)) vow_ai_scrub_form(&p, &n, (const uint8_t *)j.p + 1, j.n - 2, S->mark);
        vow_secret_free(j.p, j.n);
    }
    *outn = n; return p;
}
static long vow_ai_seconds(const char *env) { const char *s = vow_ai_env(env); long t = s && *s ? strtol(s, NULL, 10) : 0; return t > 0 ? t : 0; }
/* how many seconds a model call begun now may take: the function's timeout clause, else the setting. A call that runs on
   another thread takes this with it as it begins, so what is set for the next call never reaches it */
static long vow_ai_limit(void) {
    if (vow_net_timeout > 0) return vow_net_timeout;
    long t = vow_ai_seconds("VOW_MODEL_TIMEOUT");
    return t ? t : 120;
}
/* the same for a quick question (classify, decide, choose, embed), which may have a shorter limit of its own */
static long vow_ai_quick_limit(void) {
    long t = vow_net_timeout > 0 ? 0 : vow_ai_seconds("VOW_DECIDE_TIMEOUT");
    return t ? t : vow_ai_limit();
}
static S_HttpResponse vow_ai_post(VowArena *a, const VowAiCfg *c, const char *body, size_t bn, VOW_LOCP) {
    VS_u8 hs[4]; int nh = 0;
    if (*c->key) hs[nh++] = ai_cs(c->key);
    hs[nh++] = c->anth ? vow_lit("anthropic-version: 2026-10-21") : vow_lit("Accept: application/json");
    if (c->anth && strstr(body, ",\"fallbacks\":\"default\"")) hs[nh++] = vow_lit("anthropic-beta: server-side-fallback-2026-07-01");
    hs[nh++] = vow_lit("Content-Type: application/json");
    VowList hl; memset(&hl, 0, sizeof hl); hl.ptr = (uint8_t *)hs; hl.len = nh;
    long saved = vow_net_timeout; vow_net_timeout = vow_ai_limit();
    size_t sn = 0; char *sb = vow_ai_scrub(body, bn, &sn);
    vow_http_model = 1;           /* a secret's stand-in is never filled in for a model, and raw values go as stand-ins */
    S_HttpResponse hr = vow_http_do(a, vow_lit("POST"), ai_cs(c->url), &hl, sb ? (VS_u8){ (uint8_t *)sb, (int64_t)sn }
                                                                               : (VS_u8){ (uint8_t *)body, (int64_t)bn }, "", vf_, vl_);
    vow_http_model = 0; vow_net_timeout = saved;
    vow_secret_free(sb, sn);
    return hr;
}
static VS_u8 vow_ai_fail(VowArena *a, const char *what, S_HttpResponse hr, VOW_LOCP) {
    VS_u8 e = vow_json_text(a, hr.body, ai_cs("error.message"), hr.body, vf_, vl_);
    if (hr.body.len && hr.body.ptr[0] == '[') e = vow_json_text(a, hr.body, ai_cs("0.error.message"), e, vf_, vl_);   /* Google's */
    if (hr.body.len == 0) e = hr.error.len ? hr.error : vow_lit("no response (see VOW_MODEL_TIMEOUT)");
    char msg[420]; int n = snprintf(msg, sizeof msg, "%s: model call failed%s%ld: %.*s", what, hr.status ? " with HTTP " : "", hr.status ? (long)hr.status : 0L,
                                    (int)(e.len > 300 ? 300 : e.len), (const char *)e.ptr);
    if (!hr.status) n = snprintf(msg, sizeof msg, "%s: model call failed: %.*s", what, (int)(e.len > 300 ? 300 : e.len), (const char *)e.ptr);
    return ai_copy(a, msg, (size_t)(n < (int)sizeof msg ? n : (int)sizeof msg - 1), vf_, vl_);
}

/* ---- one model turn ---- */
typedef struct { VS_u8 content; VS_u8 stop; int64_t in, out; VS_u8 err; } VowAiReply;   /* content: Claude-shaped blocks */
static void vow_ai_usage(int64_t in, int64_t out) {
    pthread_mutex_lock(&vow_ai_mu); vow_ai_calls++; vow_ai_tokens_in += in; vow_ai_tokens_out += out; pthread_mutex_unlock(&vow_ai_mu);
}
static VowAiReply vow_ai_parse(VowArena *a, const VowAiCfg *c, VS_u8 resp, VOW_LOCP) {
    VowAiReply r; memset(&r, 0, sizeof r);
    if (c->resp) {                                     /* Responses API: the text of each output message */
        VS_u8 out; if (!ai_raw(resp, "output", &out) || out.ptr[0] != '[') return r;
        VowMB t = {0}; vmb_put(&t, "", 0); VS_u8 item, part;
        for (int i = 0; ; i++) {
            char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(out, p, &item)) break;
            if (!ai_eq(ai_str(a, item, "type", vf_, vl_), "message")) continue;
            for (int k = 0; ; k++) {
                char q[48]; snprintf(q, sizeof q, "content.%d", k); if (!ai_raw(item, q, &part)) break;
                if (ai_eq(ai_str(a, part, "type", vf_, vl_), "output_text")) vmb_raw(&t, ai_str(a, part, "text", vf_, vl_));
            }
        }
        VowMB o = {0}; vmb_str(&o, "[{\"type\":\"text\",\"text\":"); vmb_json(&o, (const uint8_t *)t.p, (int64_t)t.n); vmb_str(&o, "}]"); free(t.p);
        r.content = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p);
        r.stop = ai_eq(ai_str(a, resp, "status", vf_, vl_), "incomplete") ? vow_lit("max_tokens") : vow_lit("end_turn");
        r.in = vow_json_i64(resp, ai_cs("usage.input_tokens"), 0, vf_, vl_);
        r.out = vow_json_i64(resp, ai_cs("usage.output_tokens"), 0, vf_, vl_);
        return r;
    }
    if (c->anth) {
        if (!ai_raw(resp, "content", &r.content) || r.content.ptr[0] != '[') return r;
        r.stop = ai_str(a, resp, "stop_reason", vf_, vl_);
        r.in = vow_json_i64(resp, ai_cs("usage.input_tokens"), 0, vf_, vl_);
        r.out = vow_json_i64(resp, ai_cs("usage.output_tokens"), 0, vf_, vl_);
        return r;
    }
    VS_u8 msg; if (!ai_raw(resp, "choices.0.message", &msg)) return r;
    VS_u8 fin = ai_str(a, resp, "choices.0.finish_reason", vf_, vl_);
    VowMB o = {0}; vmb_put(&o, "[", 1); int nb = 0;
    VS_u8 text = ai_str(a, msg, "content", vf_, vl_);
    if (text.len) { vmb_str(&o, "{\"type\":\"text\",\"text\":"); vmb_q(&o, text); vmb_str(&o, "}"); nb++; }
    VS_u8 call; int ncalls = 0;
    for (int i = 0; ; i++) {
        char p[48]; snprintf(p, sizeof p, "tool_calls.%d", i); if (!ai_raw(msg, p, &call)) break;
        VS_u8 id = ai_str(a, call, "id", vf_, vl_), nm = ai_str(a, call, "function.name", vf_, vl_), args;
        VS_u8 in = vow_lit("{}");
        if (ai_raw(call, "function.arguments", &args)) {          /* a JSON string holding JSON, or (some servers) the object itself */
            VS_u8 s = args.ptr[0] == '"' ? ai_str(a, call, "function.arguments", vf_, vl_) : args;
            if (s.len && vow_json_valid(s, vf_, vl_) && s.ptr[0] == '{') in = s;
        }
        if (nb++) vmb_put(&o, ",", 1);
        vmb_str(&o, "{\"type\":\"tool_use\",\"id\":");
        if (id.len) vmb_q(&o, id); else { char g[32]; snprintf(g, sizeof g, "\"call_%d\"", i); vmb_str(&o, g); }
        vmb_str(&o, ",\"name\":"); vmb_q(&o, nm); vmb_str(&o, ",\"input\":"); vmb_raw(&o, in);
        VS_u8 extra;                                              /* Google's signature, to go back with the call */
        if (c->google && ai_raw(call, "extra_content", &extra)) { vmb_str(&o, ",\"extra_content\":"); vmb_raw(&o, extra); }
        vmb_str(&o, "}");
        ncalls++;
    }
    if (!nb) vmb_str(&o, "{\"type\":\"text\",\"text\":\"\"}");
    vmb_put(&o, "]", 1);
    r.content = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p);
    r.stop = ncalls || ai_eq(fin, "tool_calls") ? vow_lit("tool_use") : ai_eq(fin, "length") ? vow_lit("max_tokens")
           : ai_eq(fin, "content_filter") ? vow_lit("refusal") : vow_lit("end_turn");
    r.in = vow_json_i64(resp, ai_cs("usage.prompt_tokens"), 0, vf_, vl_);
    r.out = vow_json_i64(resp, ai_cs("usage.completion_tokens"), 0, vf_, vl_);
    return r;
}
static uint64_t vow_ai_key(char kind, VS_u8 chat, VS_u8 tools, VS_u8 schema) {
    uint64_t h = 1469598103934665603ULL;
    h = vow_fnv((const uint8_t *)&kind, 1, h); h = vow_fnv(chat.ptr, chat.len, h); h = vow_fnv((const uint8_t *)"\x1f", 1, h);
    h = vow_fnv(tools.ptr, tools.len, h); h = vow_fnv((const uint8_t *)"\x1f", 1, h); return vow_fnv(schema.ptr, schema.len, h);
}
/* send the conversation once; the reply as Claude-shaped blocks, or err */
static VowAiReply vow_ai_send(VowArena *a, char kind, VS_u8 chat, VS_u8 tools, VS_u8 schema, VOW_LOCP) {
    VowAiReply r; memset(&r, 0, sizeof r);
    char key[20]; snprintf(key, sizeof key, "%016llx", (unsigned long long)vow_ai_key(kind, chat, tools, schema));
    int mode = vow_ai_mode();
    if (mode == 1) {
        char *got = vow_ai_cas_get(key);
        if (!got) { r.err = vow_lit("no recorded answer for this call in VOW_MODEL_CASSETTE (record it once with VOW_MODEL_MODE=record)"); return r; }
        VS_u8 g = ai_copy(a, got, strlen(got), vf_, vl_); free(got);
        ai_raw(g, "content", &r.content); r.stop = ai_str(a, g, "stop", vf_, vl_);
        r.in = vow_json_i64(g, ai_cs("in"), 0, vf_, vl_); r.out = vow_json_i64(g, ai_cs("out"), 0, vf_, vl_);
        vow_ai_usage(r.in, r.out); return r;
    }
    VowAiCfg c; VS_u8 want = { (uint8_t *)"", 0 };
    if (chat.len) want = ai_str(a, chat, "model", vf_, vl_);
    const char *ce = vow_ai_cfg(&c, want, false);
    if (!ce) ce = vow_ai_search_cfg(&c, chat, tools.len > 2);
    if (ce) { r.err = ai_cs(ce); return r; }
    size_t bn; char *body = vow_ai_body(a, &c, chat, tools, schema, false, &bn, vf_, vl_);
    S_HttpResponse hr = vow_ai_post(a, &c, body, bn, vf_, vl_); free(body);
    r = vow_ai_parse(a, &c, hr.body, vf_, vl_);
    if (!r.content.len || hr.status >= 300) { r.err = vow_ai_fail(a, "model", hr, vf_, vl_); return r; }
    vow_ai_usage(r.in, r.out);
    if (mode == 2) {
        VowMB o = {0}; vmb_str(&o, "{\"content\":"); vmb_raw(&o, r.content); vmb_str(&o, ",\"stop\":"); vmb_q(&o, r.stop);
        char u[64]; snprintf(u, sizeof u, ",\"in\":%lld,\"out\":%lld}", (long long)r.in, (long long)r.out); vmb_str(&o, u);
        vow_ai_cas_put(key, (const uint8_t *)o.p, (int64_t)o.n); free(o.p);
    }
    return r;
}
static VS_u8 vow_ai_text(VowArena *a, VS_u8 content, VOW_LOCP) {     /* every text block, joined */
    VowMB t = {0}; vmb_put(&t, "", 0); VS_u8 blk;
    for (int i = 0; ; i++) {
        char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(content, p, &blk)) break;
        if (ai_eq(ai_str(a, blk, "type", vf_, vl_), "text")) vmb_raw(&t, ai_str(a, blk, "text", vf_, vl_));
    }
    VS_u8 r = ai_copy(a, t.p, t.n, vf_, vl_); free(t.p); return r;
}
static S_ModelTurn vow_chat_turn(VowArena *a, VS_u8 chat, VowList *tools, VOW_LOCP) {
    vow_ai_need_chat(chat, vf_, vl_);
    S_ModelTurn t; memset(&t, 0, sizeof t);
    t.calls = vow_list_new(a, vf_, vl_); t.chat = chat; t.text = vow_lit(""); t.stop = vow_lit("");
    VowMB tl = {0}; vmb_put(&tl, "[", 1);
    for (int64_t i = 0; tools && i < tools->len; i++) {
        VS_u8 s = ((VS_u8 *)tools->ptr)[i];
        if (!vow_json_has(s, ai_cs("input_schema"), vf_, vl_)) vow_panic("chat_turn: each tool is made by tool(name, description, shape)", vf_, vl_);
        if (i) vmb_put(&tl, ",", 1); vmb_raw(&tl, s);
    }
    vmb_put(&tl, "]", 1);
    VS_u8 tj = ai_copy(a, tl.p, tl.n, vf_, vl_); free(tl.p);
    int64_t t0 = vow_http_now_ms();
    VowAiReply r = vow_ai_send(a, 't', chat, tj, (VS_u8){ (uint8_t *)"", 0 }, vf_, vl_);
    t.ms = vow_http_now_ms() - t0;
    if (r.err.len) { t.stop = vow_lit("error"); t.text = r.err; return t; }
    t.stop = r.stop; t.tokens_in = r.in; t.tokens_out = r.out;
    t.text = vow_ai_text(a, r.content, vf_, vl_);
    VS_u8 blk;
    for (int i = 0; ; i++) {
        char p[24]; snprintf(p, sizeof p, "%d", i); if (!ai_raw(r.content, p, &blk)) break;
        if (!ai_eq(ai_str(a, blk, "type", vf_, vl_), "tool_use")) continue;
        S_ToolCall tc; tc.id = ai_str(a, blk, "id", vf_, vl_); tc.name = ai_str(a, blk, "name", vf_, vl_);
        VS_u8 in; tc.input = ai_raw(blk, "input", &in) ? ai_copy(a, in.ptr, (size_t)in.len, vf_, vl_) : vow_lit("{}");
        vow_list_append(t.calls, &tc, 1, sizeof tc);
    }
    /* the reply joins the conversation exactly as it came (Claude's thinking blocks included) */
    VS_u8 msgs; ai_raw(chat, "messages", &msgs);
    const uint8_t *close = msgs.ptr + msgs.len - 1;
    VowMB o = {0}; vmb_put(&o, chat.ptr, (size_t)(close - chat.ptr));
    if (vow_json_len(msgs, ai_cs(""), vf_, vl_) > 0) vmb_put(&o, ",", 1);
    vmb_str(&o, "{\"role\":\"assistant\",\"content\":"); vmb_raw(&o, r.content); vmb_str(&o, "}");
    vmb_put(&o, close, (size_t)(chat.ptr + chat.len - close));
    t.chat = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p);
    return t;
}

/* ---- one-shot calls ---- */
static VS_u8 vow_ai_one(VowArena *a, VS_u8 sys, const char *blocks, size_t bn, VS_u8 schema, char kind, VS_u8 *err, VOW_LOCP) {
    VowMB c = {0}; vmb_str(&c, "{\"model\":\"\",\"system\":"); vmb_q(&c, sys); vmb_str(&c, ",\"messages\":[{\"role\":\"user\",\"content\":[");
    vmb_put(&c, blocks, bn); vmb_str(&c, "]}]}");
    VS_u8 chat = ai_copy(a, c.p, c.n, vf_, vl_); free(c.p);
    VowAiReply r = vow_ai_send(a, kind, chat, (VS_u8){ (uint8_t *)"", 0 }, schema, vf_, vl_);
    if (r.err.len) { *err = r.err; return (VS_u8){ (uint8_t *)"", 0 }; }
    if (ai_eq(r.stop, "refusal")) { *err = vow_lit("the model declined to answer (stop: refusal)"); return (VS_u8){ (uint8_t *)"", 0 }; }
    return vow_ai_text(a, r.content, vf_, vl_);
}
/* ask keeps its own cassette key (system + prompt), so answers recorded before stay valid */
static VS_u8 vow_ask_core(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 *err, VOW_LOCP) {
    uint64_t h = 1469598103934665603ULL;
    h = vow_fnv(sys.ptr, sys.len, h); h = vow_fnv((const uint8_t *)"\x1f", 1, h); h = vow_fnv(prompt.ptr, prompt.len, h);
    char key[20]; snprintf(key, sizeof key, "%016llx", (unsigned long long)h);
    int mode = vow_ai_mode();
    if (mode == 1) {
        char *got = vow_ai_cas_get(key);
        if (!got) { *err = vow_lit("ask: no recorded answer for this prompt in VOW_MODEL_CASSETTE (record it once with VOW_MODEL_MODE=record and an API key)"); return (VS_u8){ (uint8_t *)"", 0 }; }
        VS_u8 r = ai_copy(a, got, strlen(got), vf_, vl_); free(got); vow_ai_usage(0, 0); return r;
    }
    VowAiCfg c; const char *ce = vow_ai_cfg(&c, (VS_u8){ (uint8_t *)"", 0 }, false);
    if (ce) { char m[400]; int n = snprintf(m, sizeof m, "ask: %s", ce); *err = ai_copy(a, m, (size_t)n, vf_, vl_); return (VS_u8){ (uint8_t *)"", 0 }; }
    VowMB blk = {0}; vmb_str(&blk, "{\"type\":\"text\",\"text\":"); vmb_q(&blk, prompt); vmb_str(&blk, "}");
    VowMB cj = {0}; vmb_str(&cj, "{\"model\":\"\",\"system\":"); vmb_q(&cj, sys); vmb_str(&cj, ",\"messages\":[{\"role\":\"user\",\"content\":[");
    vmb_put(&cj, blk.p, blk.n); vmb_str(&cj, "]}]}"); free(blk.p);
    VS_u8 chat = ai_copy(a, cj.p, cj.n, vf_, vl_); free(cj.p);
    size_t bn; char *body = vow_ai_body(a, &c, chat, (VS_u8){ (uint8_t *)"", 0 }, (VS_u8){ (uint8_t *)"", 0 }, false, &bn, vf_, vl_);
    S_HttpResponse hr = vow_ai_post(a, &c, body, bn, vf_, vl_); free(body);
    VowAiReply r = vow_ai_parse(a, &c, hr.body, vf_, vl_);
    if (!r.content.len || hr.status >= 300) { *err = vow_ai_fail(a, "ask", hr, vf_, vl_); return (VS_u8){ (uint8_t *)"", 0 }; }
    vow_ai_usage(r.in, r.out);
    if (ai_eq(r.stop, "refusal")) { *err = vow_lit("ask: the model declined to answer (stop: refusal)"); return (VS_u8){ (uint8_t *)"", 0 }; }
    VS_u8 ans = vow_ai_text(a, r.content, vf_, vl_);
    if (mode == 2) vow_ai_cas_put(key, ans.ptr, ans.len);
    return ans;
}
static VS_u8 vow_ask_system(VowArena *a, VS_u8 sys, VS_u8 prompt, VOW_LOCP) {
    VS_u8 err = { (uint8_t *)"", 0 };
    VS_u8 ans = vow_ask_core(a, sys, prompt, &err, vf_, vl_);
    if (err.len) vow_panic_s(err.ptr, err.len, vf_, vl_);
    return ans;
}
static VS_u8 vow_try_ask_system(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 dflt, VOW_LOCP) {
    VS_u8 err = { (uint8_t *)"", 0 };
    VS_u8 ans = vow_ask_core(a, sys, prompt, &err, vf_, vl_);
    if (err.len) { fprintf(stderr, "%.*s\n", (int)err.len, (const char *)err.ptr); return dflt; }
    return ans;
}
static inline VS_u8 vow_ask(VowArena *a, VS_u8 prompt, VOW_LOCP) {
    VS_u8 e = { (uint8_t *)"", 0 }; return vow_ask_system(a, e, prompt, vf_, vl_);
}
static VS_u8 vow_ask_image(VowArena *a, VS_u8 prompt, VS_u8 path, VOW_LOCP) {
    VowMB b = {0}; vow_ai_image_block(a, &b, path, vf_, vl_);
    vmb_str(&b, ",{\"type\":\"text\",\"text\":"); vmb_q(&b, prompt); vmb_str(&b, "}");
    VS_u8 err = { (uint8_t *)"", 0 };
    VS_u8 r = vow_ai_one(a, (VS_u8){ (uint8_t *)"", 0 }, b.p, b.n, (VS_u8){ (uint8_t *)"", 0 }, 'i', &err, vf_, vl_); free(b.p);
    if (err.len) vow_panic_s(err.ptr, err.len, vf_, vl_);
    return r;
}
static VS_u8 vow_ai_unfence(VS_u8 s) {          /* small models like to wrap JSON in ```json fences */
    while (s.len && isspace(s.ptr[0])) { s.ptr++; s.len--; }
    while (s.len && isspace(s.ptr[s.len - 1])) s.len--;
    if (s.len > 6 && !memcmp(s.ptr, "```", 3)) {
        const uint8_t *nl = memchr(s.ptr, '\n', (size_t)s.len);
        if (nl) { int64_t k = nl + 1 - s.ptr; s.ptr += k; s.len -= k; }
        if (s.len >= 3 && !memcmp(s.ptr + s.len - 3, "```", 3)) s.len -= 3;
        while (s.len && isspace(s.ptr[s.len - 1])) s.len--;
    }
    return s;
}
/* a JSON object in the shape; on failure "" and *why says what went wrong (a bad shape still stops: it is a bug) */
static VS_u8 vow_ask_json_core2(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 shape, VS_u8 image, VS_u8 *why, VOW_LOCP);
static VS_u8 vow_ask_json_core(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 shape, VS_u8 *why, VOW_LOCP) {
    return vow_ask_json_core2(a, sys, prompt, shape, (VS_u8){ (uint8_t *)"", 0 }, why, vf_, vl_);
}
/* the same with an image's bytes beside the prompt ("" for none) */
static VS_u8 vow_ask_json_core2(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 shape, VS_u8 image, VS_u8 *why, VOW_LOCP) {
    size_t sn; char *sc = vow_ai_schema_c(shape, &sn, vf_, vl_);
    VS_u8 schema = ai_copy(a, sc, sn, vf_, vl_); free(sc);
    VS_u8 err = { (uint8_t *)"", 0 }, out = { (uint8_t *)"", 0 };
    for (int attempt = 0; attempt < 2; attempt++) {
        VowMB b = {0};
        if (image.len) {
            const char *bad = vow_ai_image_bytes(a, &b, image, vf_, vl_);
            if (*bad) { free(b.p); char m[120]; int n = snprintf(m, sizeof m, "the image %s", bad); *why = ai_copy(a, m, (size_t)n, vf_, vl_); return (VS_u8){ (uint8_t *)"", 0 }; }
            vmb_str(&b, ",");
        }
        vmb_str(&b, "{\"type\":\"text\",\"text\":");
        VowMB p = {0}; vmb_raw(&p, prompt);
        vmb_str(&p, "\n\nReply with only a JSON object that matches this JSON Schema:\n"); vmb_raw(&p, schema);
        if (attempt) vmb_str(&p, "\nYour last reply was not valid JSON. Reply with the JSON object alone.");
        vmb_json(&b, (const uint8_t *)p.p, (int64_t)p.n); vmb_str(&b, "}"); free(p.p);
        VS_u8 r = vow_ai_one(a, sys, b.p, b.n, schema, attempt ? 'K' : 'j', &err, vf_, vl_); free(b.p);
        if (err.len) { *why = err; return (VS_u8){ (uint8_t *)"", 0 }; }
        out = vow_ai_unfence(r);
        if (out.len && out.ptr[0] == '{' && vow_json_valid(out, vf_, vl_)) { *why = (VS_u8){ (uint8_t *)"", 0 }; return out; }
    }
    char msg[400]; int mn = snprintf(msg, sizeof msg, "ask_json: the model did not reply with JSON twice; it said: %.*s", (int)(out.len > 200 ? 200 : out.len), (const char *)out.ptr);
    *why = ai_copy(a, msg, (size_t)mn, vf_, vl_);
    return (VS_u8){ (uint8_t *)"", 0 };
}
static VS_u8 vow_ask_json(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 shape, VOW_LOCP) {
    VS_u8 why; VS_u8 r = vow_ask_json_core(a, sys, prompt, shape, &why, vf_, vl_);
    if (why.len) vow_panic_s(why.ptr, why.len, vf_, vl_);
    return r;
}
static VS_u8 vow_try_ask_json(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 shape, VS_u8 dflt, VOW_LOCP) {
    VS_u8 why; VS_u8 r = vow_ask_json_core(a, sys, prompt, shape, &why, vf_, vl_);
    return why.len ? dflt : r;
}
static VS_u8 vow_try_ask_json_image(VowArena *a, VS_u8 sys, VS_u8 prompt, VS_u8 shape, VS_u8 image, VS_u8 dflt, VOW_LOCP) {
    VS_u8 why; VS_u8 r = vow_ask_json_core2(a, sys, prompt, shape, image, &why, vf_, vl_);
    return why.len ? dflt : r;
}

/* ---- embeddings and vectors ---- */
/* a vector for text; on failure an empty vector and *err says why */
static VS_f64 vow_embed_core(VowArena *a, VS_u8 text, VS_u8 *err, VOW_LOCP) {
    VS_f64 none = { NULL, 0 }; *err = (VS_u8){ (uint8_t *)"", 0 };
    uint64_t h = 1469598103934665603ULL;           /* like a conversation's key, the text alone: replay needs no settings */
    h = vow_fnv((const uint8_t *)"e", 1, h); h = vow_fnv(text.ptr, text.len, h);
    char key[20]; snprintf(key, sizeof key, "%016llx", (unsigned long long)h);
    int mode = vow_ai_mode();
    if (mode == 1) {
        char *got = vow_ai_cas_get(key);
        if (!got) { *err = vow_lit("embed: no recorded vector for this text in VOW_MODEL_CASSETTE (record it once with VOW_MODEL_MODE=record)"); return none; }
        VS_u8 g = ai_copy(a, got, strlen(got), vf_, vl_); free(got); return ai_vec_parse(a, g, vf_, vl_);
    }
    VowAiCfg c; const char *ce = vow_ai_cfg(&c, (VS_u8){ (uint8_t *)"", 0 }, true);
    if (ce) { *err = ai_copy(a, ce, strlen(ce), vf_, vl_); return none; }
    VowMB b = {0}; vmb_str(&b, "{\"model\":"); vmb_json(&b, (const uint8_t *)c.model, (int64_t)strlen(c.model));
    vmb_str(&b, ",\"input\":"); vmb_q(&b, text); vmb_str(&b, "}");
    long saved = vow_net_timeout; vow_net_timeout = vow_ai_quick_limit();
    S_HttpResponse hr = vow_ai_post(a, &c, b.p, b.n, vf_, vl_); free(b.p);
    vow_net_timeout = saved;
    VS_u8 arr;
    if (hr.status >= 300 || !ai_raw(hr.body, "data.0.embedding", &arr) || arr.ptr[0] != '[') {
        *err = vow_ai_fail(a, "embed", hr, vf_, vl_); return none;
    }
    vow_ai_usage(vow_json_i64(hr.body, ai_cs("usage.prompt_tokens"), 0, vf_, vl_), 0);
    if (mode == 2) vow_ai_cas_put(key, arr.ptr, arr.len);
    return ai_vec_parse(a, arr, vf_, vl_);
}
static VS_f64 vow_embed(VowArena *a, VS_u8 text, VOW_LOCP) {
    VS_u8 err; VS_f64 v = vow_embed_core(a, text, &err, vf_, vl_);
    if (err.len) vow_panic_s(err.ptr, err.len, vf_, vl_);
    return v;
}
static VS_f64 vow_try_embed(VowArena *a, VS_u8 text, VOW_LOCP) {   /* empty instead of stopping */
    VS_u8 err; return vow_embed_core(a, text, &err, vf_, vl_);
}
static S_ModelUsage vow_model_usage(VOW_LOCP) {
    (void)vf_; (void)vl_;
    pthread_mutex_lock(&vow_ai_mu);
    S_ModelUsage u = { vow_ai_calls, vow_ai_tokens_in, vow_ai_tokens_out };
    pthread_mutex_unlock(&vow_ai_mu);
    return u;
}

/* ---- streaming: chat_stream starts the call on its own thread; chat_stream_next hands over the
   text that has arrived, waiting for some, and "" once the reply is complete ---- */
typedef struct {
    pthread_mutex_t mu; pthread_cond_t cv;
    VowMB q; bool done, anth, resp, dropped, thinking; char err[400];   /* dropped: chat_stream_stop let it go; the thread frees it */
    VowMB line;                                  /* the server-sent-events line being read */
    VowMB full; char key[20]; bool record;
    int64_t in, out;
    VowAiCfg cfg; char *body; size_t bn; long limit; int64_t id;
} VowAiStream;
#define VOW_AI_STREAMS 64
static VowAiStream *vow_ai_streams[VOW_AI_STREAMS];
static int64_t vow_ai_stream_last = 0;      /* streams are numbered as they begin, and a number is never used again */
static VowAiStream *vow_ai_stream_open(int64_t h) {             /* the stream with this number; NULL once it has ended */
    for (int i = 0; i < VOW_AI_STREAMS; i++) if (vow_ai_streams[i] && vow_ai_streams[i]->id == h) return vow_ai_streams[i];
    return NULL;
}
static bool vow_ai_stream_was(int64_t h) { return h >= 1 && h <= vow_ai_stream_last; }
static void vow_ai_stream_close(const VowAiStream *s) { for (int i = 0; i < VOW_AI_STREAMS; i++) if (vow_ai_streams[i] == s) vow_ai_streams[i] = NULL; }

static void vow_ai_stream_free(VowAiStream *s) {
    pthread_mutex_destroy(&s->mu); pthread_cond_destroy(&s->cv);
    free(s->q.p); free(s->full.p); free(s->line.p); free(s->body); free(s);
}
static void vow_ai_stream_push(VowAiStream *s, VS_u8 t) {
    if (!t.len) return;
    pthread_mutex_lock(&s->mu); vmb_put(&s->q, t.ptr, (size_t)t.len); vmb_put(&s->full, t.ptr, (size_t)t.len);
    s->thinking = false; pthread_cond_signal(&s->cv); pthread_mutex_unlock(&s->mu);
}
/* the model is reasoning before it writes (its thoughts are not passed on, only that it is thinking) */
static void vow_ai_stream_thinks(VowAiStream *s) { pthread_mutex_lock(&s->mu); s->thinking = true; pthread_mutex_unlock(&s->mu); }
static void vow_ai_stream_line(VowAiStream *s, VowArena *a, const char *p, size_t n) {
    if (n < 5 || memcmp(p, "data:", 5)) return;
    p += 5; n -= 5; while (n && *p == ' ') { p++; n--; }
    VS_u8 d = { (uint8_t *)p, (int64_t)n };
    if (!vow_json_valid(d, "ai", 0)) return;                   /* "[DONE]" and keep-alives */
    VowMark m = vow_arena_mark(a);
    if (s->resp) {                                             /* Responses API events */
        VS_u8 ty = ai_str(a, d, "type", "ai", 0);
        if (ai_eq(ty, "response.output_text.delta")) vow_ai_stream_push(s, ai_str(a, d, "delta", "ai", 0));
        else if (ty.len > 18 && !memcmp(ty.ptr, "response.reasoning", 18)) vow_ai_stream_thinks(s);
        else if (ai_eq(ty, "response.completed")) {
            s->in = vow_json_i64(d, ai_cs("response.usage.input_tokens"), 0, "ai", 0);
            s->out = vow_json_i64(d, ai_cs("response.usage.output_tokens"), 0, "ai", 0);
        } else if (ai_eq(ty, "error") || ai_eq(ty, "response.failed")) {
            VS_u8 e = ai_str(a, d, ai_eq(ty, "error") ? "message" : "response.error.message", "ai", 0);
            snprintf(s->err, sizeof s->err, "chat_stream: %.*s", (int)(e.len > 300 ? 300 : e.len), (const char *)e.ptr);
        }
    } else if (s->anth) {
        VS_u8 ty = ai_str(a, d, "type", "ai", 0);
        if (ai_eq(ty, "content_block_delta") && ai_eq(ai_str(a, d, "delta.type", "ai", 0), "text_delta"))
            vow_ai_stream_push(s, ai_str(a, d, "delta.text", "ai", 0));
        else if (ai_eq(ty, "content_block_delta") && ai_eq(ai_str(a, d, "delta.type", "ai", 0), "thinking_delta")) vow_ai_stream_thinks(s);
        else if (ai_eq(ty, "message_start")) s->in = vow_json_i64(d, ai_cs("message.usage.input_tokens"), 0, "ai", 0);
        else if (ai_eq(ty, "message_delta")) s->out = vow_json_i64(d, ai_cs("usage.output_tokens"), s->out, "ai", 0);
        else if (ai_eq(ty, "error")) {
            VS_u8 e = ai_str(a, d, "error.message", "ai", 0);
            snprintf(s->err, sizeof s->err, "chat_stream: %.*s", (int)(e.len > 300 ? 300 : e.len), (const char *)e.ptr);
        }
    } else {
        vow_ai_stream_push(s, ai_str(a, d, "choices.0.delta.content", "ai", 0));
        if (ai_str(a, d, "choices.0.delta.reasoning", "ai", 0).len || ai_str(a, d, "choices.0.delta.reasoning_content", "ai", 0).len)
            vow_ai_stream_thinks(s);                           /* Ollama, vLLM, DeepSeek and others */
        if (vow_json_has(d, ai_cs("usage.prompt_tokens"), "ai", 0)) {
            s->in = vow_json_i64(d, ai_cs("usage.prompt_tokens"), 0, "ai", 0);
            s->out = vow_json_i64(d, ai_cs("usage.completion_tokens"), 0, "ai", 0);
        }
    }
    vow_arena_reset(a, m);
}
typedef struct { VowAiStream *s; VowArena *a; } VowAiSinkCtx;
static void vow_ai_stream_sink(void *ctx, const char *p, size_t n) {
    VowAiSinkCtx *c = (VowAiSinkCtx *)ctx; VowAiStream *s = c->s;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\n') {
            size_t k = s->line.n; if (k && s->line.p[k - 1] == '\r') k--;
            vow_ai_stream_line(s, c->a, s->line.p, k); s->line.n = 0;
        } else vmb_put(&s->line, p + i, 1);
    }
}
static void *vow_ai_stream_main(void *arg) {
    VowAiStream *s = (VowAiStream *)arg;
    VowArena a = vow_arena_new(); VowMark m0 = vow_arena_mark(&a);
    VowAiSinkCtx ctx = { s, &a };
    vow_http_sink = vow_ai_stream_sink; vow_http_sink_ctx = &ctx; vow_net_timeout = s->limit;
    S_HttpResponse hr = vow_ai_post(&a, &s->cfg, s->body, s->bn, "chat_stream", 0);
    vow_http_sink = NULL; vow_http_sink_ctx = NULL;
    if (s->line.n) vow_ai_stream_sink(&ctx, "\n", 1);
    pthread_mutex_lock(&s->mu);
    if (!s->err[0] && (hr.status >= 300 || hr.status == 0)) {
        VS_u8 e = vow_ai_fail(&a, "chat_stream", hr, "chat_stream", 0);
        snprintf(s->err, sizeof s->err, "%.*s", (int)e.len, (const char *)e.ptr);
    }
    s->done = true; pthread_cond_signal(&s->cv);
    bool dropped = s->dropped; pthread_mutex_unlock(&s->mu);
    if (dropped) vow_ai_stream_free(s);
    vow_http_thread_done();
    vow_arena_reset(&a, m0); vow_chunk_free(a.cur); vow_chunk_free(a.spare);
    return NULL;
}
static int64_t vow_chat_stream(VowArena *a, VS_u8 chat, VOW_LOCP) {
    vow_ai_need_chat(chat, vf_, vl_);
    int slot = -1; for (int i = 0; i < VOW_AI_STREAMS; i++) if (!vow_ai_streams[i]) { slot = i; break; }
    if (slot < 0) vow_panic("chat_stream: too many streams open at once; read each to the end with chat_stream_next", vf_, vl_);
    VowAiStream *s = (VowAiStream *)calloc(1, sizeof *s);
    if (!s) vow_panic("chat_stream: out of memory", vf_, vl_);
    pthread_mutex_init(&s->mu, NULL); pthread_cond_init(&s->cv, NULL);
    vmb_put(&s->q, "", 0); vmb_put(&s->full, "", 0); vmb_put(&s->line, "", 0);
    snprintf(s->key, sizeof s->key, "%016llx", (unsigned long long)vow_ai_key('s', chat, (VS_u8){ (uint8_t *)"", 0 }, (VS_u8){ (uint8_t *)"", 0 }));
    vow_ai_streams[slot] = s; s->id = ++vow_ai_stream_last;
    int mode = vow_ai_mode();
    if (mode == 1) {                                             /* replay: the recorded answer arrives in one piece */
        char *got = vow_ai_cas_get(s->key);
        if (got) { vmb_str(&s->q, got); free(got); }
        else snprintf(s->err, sizeof s->err, "chat_stream: no recorded answer for this call in VOW_MODEL_CASSETTE (record it once with VOW_MODEL_MODE=record)");
        s->done = true; return s->id;
    }
    s->record = mode == 2;
    const char *ce = vow_ai_cfg(&s->cfg, ai_str(a, chat, "model", vf_, vl_), false);
    if (!ce) ce = vow_ai_search_cfg(&s->cfg, chat, false);
    if (ce) { snprintf(s->err, sizeof s->err, "chat_stream: %s", ce); s->done = true; return s->id; }
    s->anth = s->cfg.anth; s->resp = s->cfg.resp; s->limit = vow_ai_limit();
    s->body = vow_ai_body(a, &s->cfg, chat, (VS_u8){ (uint8_t *)"", 0 }, (VS_u8){ (uint8_t *)"", 0 }, true, &s->bn, vf_, vl_);
    vow_http_warm();                     /* load the HTTP library here, once, not on several stream threads at once */
    pthread_t th;
    if (pthread_create(&th, NULL, vow_ai_stream_main, s) != 0) { snprintf(s->err, sizeof s->err, "chat_stream: could not start a thread"); s->done = true; }
    else pthread_detach(th);
    return s->id;
}
/* a finished stream: count it, record it, free it; the failure message, if any */
static VS_u8 vow_ai_stream_finish(VowArena *a, VowAiStream *s, VOW_LOCP) {
    VS_u8 err = ai_copy(a, s->err, strlen(s->err), vf_, vl_);
    if (!s->err[0]) {
        vow_ai_usage(s->in, s->out);
        if (s->record) vow_ai_cas_put(s->key, (const uint8_t *)s->full.p, (int64_t)s->full.n);
    }
    vow_ai_stream_close(s);
    vow_ai_stream_free(s);
    return err;
}
static VS_u8 vow_ai_stream_drain(VowArena *a, VowAiStream *s, VOW_LOCP) {   /* the text waiting; call with s->mu held */
    VS_u8 r = ai_copy(a, s->q.p, s->q.n, vf_, vl_); s->q.n = 0; return r;
}
static VS_u8 vow_chat_stream_next(VowArena *a, int64_t h, VOW_LOCP) {
    if (!vow_ai_stream_was(h)) vow_panic("chat_stream_next: not a stream from chat_stream", vf_, vl_);
    VowAiStream *s = vow_ai_stream_open(h);
    if (!s) return vow_lit("");
    pthread_mutex_lock(&s->mu);
    while (!s->q.n && !s->done) pthread_cond_wait(&s->cv, &s->mu);
    if (s->q.n) { VS_u8 r = vow_ai_stream_drain(a, s, vf_, vl_); pthread_mutex_unlock(&s->mu); return r; }
    pthread_mutex_unlock(&s->mu);
    VS_u8 err = vow_ai_stream_finish(a, s, vf_, vl_);
    if (err.len) fprintf(stderr, "%.*s\n", (int)err.len, (const char *)err.ptr);
    return (VS_u8){ (uint8_t *)"", 0 };
}
/* the text that has arrived, without waiting: for a loop or an app page that must not stop while the model writes.
   done is true once the reply is complete (error says why it stopped, if it failed); the stream is then closed,
   and asking again only says done.
   thinking is true while a reasoning model thinks before writing. */
static S_StreamPiece vow_chat_stream_poll(VowArena *a, int64_t h, VOW_LOCP) {
    if (!vow_ai_stream_was(h)) vow_panic("chat_stream_poll: not a stream from chat_stream", vf_, vl_);
    VowAiStream *s = vow_ai_stream_open(h);
    S_StreamPiece p = { vow_lit(""), !s, vow_lit(""), false };
    if (!s) return p;
    pthread_mutex_lock(&s->mu);
    if (s->q.n) { p.text = vow_ai_stream_drain(a, s, vf_, vl_); pthread_mutex_unlock(&s->mu); return p; }
    bool done = s->done; p.thinking = s->thinking && !done; pthread_mutex_unlock(&s->mu);
    if (done) { p.done = true; p.error = vow_ai_stream_finish(a, s, vf_, vl_); }
    return p;
}
/* stop reading a stream: it is closed now; a reply still arriving is let go (no usage is counted for it) */
static void vow_chat_stream_stop(int64_t h, VOW_LOCP) {
    VowAiStream *s = vow_ai_stream_open(h);
    if (!s) return;                      /* already finished: nothing to stop */
    pthread_mutex_lock(&s->mu);
    bool done = s->done; s->dropped = !done; vow_ai_stream_close(s);
    pthread_mutex_unlock(&s->mu);
    if (done) vow_ai_stream_free(s);
}
/* for http_next: is any stream open, and the next piece or end from any of them (0 if none is ready) */
static bool vow_ai_streams_open(void) { for (int i = 0; i < VOW_AI_STREAMS; i++) if (vow_ai_streams[i]) return true; return false; }
static int vow_ai_stream_ready(VowArena *a, int64_t *id, VS_u8 *text, VOW_LOCP) {    /* 1 a piece, 2 the end (text: any error) */
    for (int i = 0; i < VOW_AI_STREAMS; i++) {
        VowAiStream *s = vow_ai_streams[i]; if (!s) continue;
        pthread_mutex_lock(&s->mu);
        if (s->q.n) { *id = s->id; *text = vow_ai_stream_drain(a, s, vf_, vl_); pthread_mutex_unlock(&s->mu); return 1; }
        bool done = s->done; pthread_mutex_unlock(&s->mu);
        if (done) { *id = s->id; *text = vow_ai_stream_finish(a, s, vf_, vl_); return 2; }
    }
    return 0;
}
