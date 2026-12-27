/* vow_mcp.h - MCP (Model Context Protocol) over stdio.
   Serving: `vowc build --mcp` makes every pub fn of the entry file a tool; vowc writes the tool list (JSON Schemas
   from the parameter types) and a dispatcher, and vow_mcp_serve speaks the protocol on stdin and stdout.
   Both eras of the protocol are answered: 2026-07-28 (stateless, every request carries its version in _meta) and
   the older ones that open with initialize. */
#ifndef VOW_MCP_H
#define VOW_MCP_H

#define VOW_MCP_MODERN "2026-07-28"
static const char *vow_mcp_legacy[] = { "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05", NULL };

/* ---- JSON helpers that take a key as it is (MCP keys contain dots and slashes, which paths cannot) ---- */
static const VS_u8 mj_none = { (uint8_t *)"", 0 };

/* The next member of an object: call with *p just after '{' (or after the previous member). */
static bool mj_next(const uint8_t **p, const uint8_t *e, VS_u8 *key, VS_u8 *val) {
    const uint8_t *q = vj_ws(*p, e);
    if (q < e && *q == ',') q = vj_ws(q + 1, e);
    if (q >= e || *q != '"') return false;
    const uint8_t *ke = vj_str_end(q, e); if (!ke) return false;
    *key = (VS_u8){ (uint8_t *)q + 1, ke - q - 2 };
    q = vj_ws(ke, e); if (q >= e || *q != ':') return false;
    q = vj_ws(q + 1, e);
    const uint8_t *ve = vj_skip(q, e); if (!ve) return false;
    *val = (VS_u8){ (uint8_t *)q, ve - q };
    *p = ve;
    return true;
}
static const uint8_t *mj_open(VS_u8 v, uint8_t c) {
    const uint8_t *p = vj_ws(v.ptr, v.ptr + v.len);
    return p < v.ptr + v.len && *p == c ? p + 1 : NULL;
}
static VS_u8 mj_key(VS_u8 obj, const char *key) {
    const uint8_t *p = mj_open(obj, '{'), *e = obj.ptr + obj.len; VS_u8 k, v;
    if (!p) return mj_none;
    while (mj_next(&p, e, &k, &v))
        if (ai_eq(k, key)) return v;
    return mj_none;
}
static bool mj_is(VS_u8 v, const char *lit) { return ai_eq(v, lit); }
/* A JSON string's text, unescaped, as a NUL-terminated malloc'd C string ("" when v is not a string). */
static char *mj_cstr(VowArena *a, VS_u8 v) {
    VS_u8 s = vow_json_text(a, v, mj_none, mj_none, "mcp", 0);
    char *c = (char *)malloc((size_t)s.len + 1); memcpy(c, s.ptr, (size_t)s.len); c[s.len] = 0;
    return c;
}

/* ---- arguments against the schemas vowc writes: type, properties, required, items, minimum, maximum ---- */
static bool mcp_valid(VowArena *a, VS_u8 v, VS_u8 schema, const char *where, char *why, size_t wn) {
    VS_u8 tv = mj_key(schema, "type");
    const uint8_t *p = vj_ws(v.ptr, v.ptr + v.len), *e = v.ptr + v.len;
    char c = p < e ? (char)*p : 0;
    #define MCP_BAD(...) do { snprintf(why, wn, __VA_ARGS__); return false; } while (0)
    if (mj_is(tv, "\"object\"")) {
        if (c != '{') MCP_BAD("%s should be an object", where);
        VS_u8 k, s;
        VS_u8 req = mj_key(schema, "required"), props = mj_key(schema, "properties");
        const uint8_t *r = mj_open(req, '[');
        if (r) for (;;) {
            r = vj_ws(r, req.ptr + req.len); if (r < req.ptr + req.len && *r == ',') r = vj_ws(r + 1, req.ptr + req.len);
            const uint8_t *re = vj_str_end(r, req.ptr + req.len); if (!re) break;
            char name[256]; size_t nl = (size_t)(re - r - 2) < sizeof name - 1 ? (size_t)(re - r - 2) : sizeof name - 1;
            memcpy(name, r + 1, nl); name[nl] = 0; r = re;
            if (mj_key(v, name).len == 0) {
                if (*where) MCP_BAD("%s is missing %s", where, name);
                MCP_BAD("missing argument %s", name);
            }
        }
        const uint8_t *pp = mj_open(props, '{');
        if (pp) while (mj_next(&pp, props.ptr + props.len, &k, &s)) {
            char name[256]; size_t nl = (size_t)k.len < sizeof name - 1 ? (size_t)k.len : sizeof name - 1;
            memcpy(name, k.ptr, nl); name[nl] = 0;
            VS_u8 got = mj_key(v, name);
            if (got.len == 0) continue;
            char sub[300]; snprintf(sub, sizeof sub, "%s%s%s", where, *where ? "." : "", name);
            if (!mcp_valid(a, got, s, sub, why, wn)) return false;
        }
        return true;
    }
    const char *shown = *where ? where : "the value";
    if (mj_is(tv, "\"array\"")) {
        if (c != '[') MCP_BAD("%s should be a list", shown);
        VS_u8 items = mj_key(schema, "items");
        const uint8_t *q = vj_ws(p + 1, e); int i = 0;
        while (q < e && *q != ']') {
            const uint8_t *qe = vj_skip(q, e); if (!qe) MCP_BAD("%s is not valid JSON", shown);
            char sub[300]; snprintf(sub, sizeof sub, "%s[%d]", shown, i++);
            if (!mcp_valid(a, (VS_u8){ (uint8_t *)q, qe - q }, items, sub, why, wn)) return false;
            q = vj_ws(qe, e); if (q < e && *q == ',') q = vj_ws(q + 1, e);
        }
        return true;
    }
    if (mj_is(tv, "\"string\"")) { if (c != '"') MCP_BAD("%s should be text in quotes", shown); return true; }
    if (mj_is(tv, "\"boolean\"")) {
        if (!(v.len >= 4 && (!memcmp(p, "true", 4) || (v.len >= 5 && !memcmp(p, "false", 5))))) MCP_BAD("%s should be true or false", shown);
        return true;
    }
    if (mj_is(tv, "\"integer\"") || mj_is(tv, "\"number\"")) {
        if (!(c == '-' || (c >= '0' && c <= '9'))) MCP_BAD("%s should be a number", shown);
        bool whole = mj_is(tv, "\"integer\"");
        for (const uint8_t *q = p; q < e && !(*q == ' ' || *q == '\n' || *q == '\r' || *q == '\t'); q++)
            if (whole && (*q == '.' || *q == 'e' || *q == 'E')) MCP_BAD("%s should be a whole number", shown);
        char num[64]; size_t nl = (size_t)(e - p) < sizeof num - 1 ? (size_t)(e - p) : sizeof num - 1;
        memcpy(num, p, nl); num[nl] = 0; double d = strtod(num, NULL);
        VS_u8 lo = mj_key(schema, "minimum"), hi = mj_key(schema, "maximum");
        if (lo.len) { char t[64]; snprintf(t, sizeof t, "%.*s", (int)lo.len, (const char *)lo.ptr); if (d < strtod(t, NULL)) MCP_BAD("%s should be at least %s", shown, t); }
        if (hi.len) { char t[64]; snprintf(t, sizeof t, "%.*s", (int)hi.len, (const char *)hi.ptr); if (d > strtod(t, NULL)) MCP_BAD("%s should be at most %s", shown, t); }
        return true;
    }
    #undef MCP_BAD
    return true;
}

/* ---- serving ---- */
typedef VS_u8 (*VowMcpCall)(VowArena *a, VS_u8 name, VS_u8 args);

static pthread_mutex_t vow_mcp_out_mu = PTHREAD_MUTEX_INITIALIZER;   /* one message at a time on stdout */
static void mcp_send(VowMB *m) {
    vow_flush();                                   /* what the tool printed (to stderr) goes first */
    vmb_put(m, "\n", 1);
    size_t o = 0;
    pthread_mutex_lock(&vow_mcp_out_mu);
    while (o < m->n) { ssize_t w = write(1, m->p + o, m->n - o); if (w <= 0) break; o += (size_t)w; }
    pthread_mutex_unlock(&vow_mcp_out_mu);
    free(m->p); m->p = NULL; m->n = m->cap = 0;
}
static void mcp_reply_head(VowMB *m, VS_u8 id) {
    vmb_str(m, "{\"jsonrpc\":\"2.0\",\"id\":"); if (id.len) vmb_raw(m, id); else vmb_str(m, "null");
}
static void mcp_error(VS_u8 id, int code, const char *msg, const char *data) {
    VowMB m = {0}; mcp_reply_head(&m, id);
    char b[64]; snprintf(b, sizeof b, ",\"error\":{\"code\":%d,\"message\":", code); vmb_str(&m, b);
    vmb_json(&m, (const uint8_t *)msg, (int64_t)strlen(msg));
    if (data) { vmb_str(&m, ",\"data\":"); vmb_str(&m, data); }
    vmb_str(&m, "}}"); mcp_send(&m);
}
static void mcp_versions(VowMB *m) {
    vmb_str(m, "[\"" VOW_MCP_MODERN "\"");
    for (int i = 0; vow_mcp_legacy[i]; i++) { vmb_str(m, ",\""); vmb_str(m, vow_mcp_legacy[i]); vmb_str(m, "\""); }
    vmb_str(m, "]");
}
static void mcp_server_meta(VowMB *m, const char *name, bool legacy) {
    if (legacy) return;
    vmb_str(m, ",\"_meta\":{\"io.modelcontextprotocol/serverInfo\":{\"name\":");
    vmb_json(m, (const uint8_t *)name, (int64_t)strlen(name)); vmb_str(m, ",\"version\":\"1.0.0\"}}");
}
static VS_u8 mcp_find_tool(VS_u8 tools, VS_u8 name) {
    const uint8_t *q = vj_ws(tools.ptr + 1, tools.ptr + tools.len), *e = tools.ptr + tools.len;
    while (q < e && *q != ']') {
        const uint8_t *qe = vj_skip(q, e); if (!qe) break;
        VS_u8 t = { (uint8_t *)q, qe - q }, n = mj_key(t, "name");
        if (n.len == name.len + 2 && !memcmp(n.ptr + 1, name.ptr, (size_t)name.len)) return t;
        q = vj_ws(qe, e); if (q < e && *q == ',') q = vj_ws(q + 1, e);
    }
    return mj_none;
}

/* the client gets the reason without this machine's paths: "... (main.vow:12)" loses its last part */
static void mcp_short_why(char *why) {
    size_t wl = strlen(why);
    char *open = strrchr(why, '(');
    if (wl && why[wl - 1] == ')' && open && open > why && open[-1] == ' ' && strchr(open, ':')) open[-1] = 0;
}
static void mcp_tool_result(VS_u8 id, VS_u8 tool, bool ok, VS_u8 out, const char *why, const char *server, bool legacy);
static void mcp_call_tool(VowArena *a, VS_u8 id, VS_u8 params, VS_u8 tools, VowMcpCall call, const char *server, bool legacy) {
    VS_u8 nraw = mj_key(params, "name"), args = mj_key(params, "arguments");
    if (args.len == 0 || mj_is(args, "null")) args = ai_cs("{}");
    VS_u8 name = vow_json_text(a, nraw, mj_none, mj_none, "mcp", 0);
    VS_u8 tool = mcp_find_tool(tools, name);
    if (nraw.len == 0 || tool.len == 0) {
        char msg[200]; snprintf(msg, sizeof msg, "Unknown tool: %.*s", (int)(name.len > 120 ? 120 : name.len), (const char *)name.ptr);
        mcp_error(id, -32602, msg, NULL); return;
    }
    char why[600]; volatile bool ok = true; VS_u8 out = mj_none;
    if (!mcp_valid(a, args, mj_key(tool, "inputSchema"), "", why, sizeof why)) {
        char t[700]; snprintf(t, sizeof t, "Invalid arguments for tool %.*s: %s", (int)name.len, (const char *)name.ptr, why);
        snprintf(why, sizeof why, "%s", t); ok = false;
    } else {
        jmp_buf jb;
        vow_guard = &jb;
        if (VOW_SETJMP(jb) == 0) {
            out = call(a, name, args);
            vow_guard = NULL;
        } else {
            const char *g = vow_guard_msg;
            vow_flush();
            fprintf(stderr, "tool %.*s failed (the server goes on): %s\n", (int)name.len, (const char *)name.ptr, g);   /* the whole story, for the developer */
            if (!strncmp(g, "panic: ", 7)) g += 7;
            snprintf(why, sizeof why, "%s", g); ok = false;
            mcp_short_why(why);
        }
    }
    mcp_tool_result(id, tool, ok, out, why, server, legacy);
}
static void mcp_tool_result(VS_u8 id, VS_u8 tool, bool ok, VS_u8 out, const char *why, const char *server, bool legacy) {
    VowMB m = {0}; mcp_reply_head(&m, id);
    vmb_str(&m, ",\"result\":{\"resultType\":\"complete\",\"content\":[{\"type\":\"text\",\"text\":");
    if (ok) vmb_q(&m, out); else vmb_json(&m, (const uint8_t *)why, (int64_t)strlen(why));
    vmb_str(&m, "}]");
    if (ok && mj_key(tool, "outputSchema").len && vow_json_valid(out, "mcp", 0)) { vmb_str(&m, ",\"structuredContent\":"); vmb_raw(&m, out); }
    vmb_str(&m, ok ? ",\"isError\":false" : ",\"isError\":true");
    mcp_server_meta(&m, server, legacy);
    vmb_str(&m, "}}"); mcp_send(&m);
}

#ifdef VOW_MCP_LOOP
static void mcp_loop_call(VowArena *a, VS_u8 id, VS_u8 params, VS_u8 tools, const char *server, bool legacy);
static void mcp_loop_stop(void);
#endif
static int vow_mcp_serve(VowArena *a, const char *tools_json, const char *server, VowMcpCall call) {
    vow_out_fd = 2; vow_mcp_on = true;
#ifdef VOW_MCP_LOOP
    const char *caps = "{\"tools\":{\"listChanged\":false},\"logging\":{}}";   /* page_send is a log message */
#else
    const char *caps = "{\"tools\":{\"listChanged\":false}}";
#endif
    VS_u8 tools = ai_cs(tools_json);
    bool legacy = false;                  /* set by initialize: that client speaks an older protocol */
    char *ln = NULL; size_t cap = 0;
    for (;;) {
        vow_flush();
        ssize_t r = vow_getline(&ln, &cap, stdin);
        if (r < 0) break;
        while (r > 0 && (ln[r - 1] == '\n' || ln[r - 1] == '\r')) r--;
        VS_u8 msg = { (uint8_t *)ln, r };
        if (vj_ws(msg.ptr, msg.ptr + msg.len) == msg.ptr + msg.len) continue;
        VowMark mark = vow_arena_mark(a);
        if (!vow_json_valid(msg, "mcp", 0) || !mj_open(msg, '{')) { mcp_error(mj_none, -32700, "Parse error: each line must be one JSON-RPC message", NULL); vow_arena_reset(a, mark); continue; }
        VS_u8 id = mj_key(msg, "id"), params = mj_key(msg, "params");
        char *method = mj_cstr(a, mj_key(msg, "method"));
        if (!*method || id.len == 0) { free(method); vow_arena_reset(a, mark); continue; }   /* a notification or a response: nothing to answer */
        if (!strcmp(method, "initialize")) {
            legacy = true;
            char *want = mj_cstr(a, mj_key(params, "protocolVersion"));
            const char *ver = vow_mcp_legacy[0];
            for (int i = 0; vow_mcp_legacy[i]; i++) if (!strcmp(want, vow_mcp_legacy[i])) ver = vow_mcp_legacy[i];
            free(want);
            VowMB m = {0}; mcp_reply_head(&m, id);
            vmb_str(&m, ",\"result\":{\"protocolVersion\":\""); vmb_str(&m, ver);
            vmb_str(&m, "\",\"capabilities\":"); vmb_str(&m, caps); vmb_str(&m, ",\"serverInfo\":{\"name\":");
            vmb_json(&m, (const uint8_t *)server, (int64_t)strlen(server)); vmb_str(&m, ",\"version\":\"1.0.0\"}}}");
            mcp_send(&m);
        } else if (!strcmp(method, "ping")) {
            VowMB m = {0}; mcp_reply_head(&m, id); vmb_str(&m, ",\"result\":{}}"); mcp_send(&m);
        } else if (!strcmp(method, "server/discover")) {
            VowMB m = {0}; mcp_reply_head(&m, id);
            vmb_str(&m, ",\"result\":{\"resultType\":\"complete\",\"supportedVersions\":"); mcp_versions(&m);
            vmb_str(&m, ",\"capabilities\":"); vmb_str(&m, caps); mcp_server_meta(&m, server, false); vmb_str(&m, "}}");
            mcp_send(&m);
        } else if (!strcmp(method, "tools/list") || !strcmp(method, "tools/call")) {
            bool fine = true;
            if (!legacy) {        /* stateless: each request says which version it speaks */
                VS_u8 meta = mj_key(params, "_meta"), ver = mj_key(meta, "io.modelcontextprotocol/protocolVersion");
                if (ver.len == 0 || mj_key(meta, "io.modelcontextprotocol/clientCapabilities").len == 0) {
                    mcp_error(id, -32602, "Invalid params: _meta needs io.modelcontextprotocol/protocolVersion and "
                                          "io.modelcontextprotocol/clientCapabilities (or open with initialize)", NULL);
                    fine = false;
                } else if (!mj_is(ver, "\"" VOW_MCP_MODERN "\"")) {
                    VowMB d = {0}; vmb_str(&d, "{\"supported\":"); mcp_versions(&d); vmb_str(&d, ",\"requested\":"); vmb_raw(&d, ver); vmb_str(&d, "}"); vmb_put(&d, "", 1);
                    mcp_error(id, -32022, "Unsupported protocol version", d.p); free(d.p);
                    fine = false;
                }
            }
            if (fine && method[6] == 'l') {
                VowMB m = {0}; mcp_reply_head(&m, id);
                vmb_str(&m, ",\"result\":{\"resultType\":\"complete\",\"tools\":"); vmb_raw(&m, tools);
                mcp_server_meta(&m, server, legacy); vmb_str(&m, "}}"); mcp_send(&m);
            } else if (fine) {
#ifdef VOW_MCP_LOOP
                (void)call; mcp_loop_call(a, id, params, tools, server, legacy);   /* a "call" event for main's loop */
#else
                mcp_call_tool(a, id, params, tools, call, server, legacy);
#endif
            }
        } else {
            char b[300]; snprintf(b, sizeof b, "Method not found: %.200s", method);
            mcp_error(id, -32601, b, NULL);
        }
        free(method);
        vow_arena_reset(a, mark);
    }
    free(ln);
    vow_flush();
#ifdef VOW_MCP_LOOP
    mcp_loop_stop();
#endif
    return 0;
}

/* ---- calling other servers' tools: mcp_start (a program on stdio), mcp_connect (a URL), mcp_tools, mcp_call ----
   The connection opens with server/discover (2026-07-28); a server that does not know it gets initialize instead.
   One request at a time per program (a lock), each with a time limit (VOW_MCP_TIMEOUT seconds, default 60). */
#ifndef _WIN32
#include <spawn.h>
#include <poll.h>
#include <signal.h>
extern char **environ;
#endif
#define VOW_MCP_MAX 32
typedef struct {
    bool used, http, modern;
    char ver[16], name[128];
    int64_t next_id;
#ifdef _WIN32
    HANDLE proc, in_w, out_r;
#else
    pid_t pid; int in_w, out_r;
#endif
    VowMB rb;                    /* bytes from the server not yet ending in a newline */
    char *url, *hosts, session[256];
    VowMB tools;                 /* every tool the server listed, as a JSON array, to map names back */
} VowMcpConn;
static VowMcpConn vow_mcp_c[VOW_MCP_MAX];
static pthread_mutex_t vow_mcp_lock = PTHREAD_MUTEX_INITIALIZER;

static long mcp_timeout_ms(void) {
    const char *t = getenv("VOW_MCP_TIMEOUT"); long s = t ? atol(t) : 0;
    return (s > 0 ? s : 60) * 1000L;
}
static VowMcpConn *mcp_conn(int64_t h, VOW_LOCP) {
    if (h < 0 || h >= VOW_MCP_MAX || !vow_mcp_c[h].used) vow_panic("mcp: not an open MCP server (use the number mcp_start or mcp_connect gave)", vf_, vl_);
    return &vow_mcp_c[h];
}

/* ---- stdio: a child process, one JSON message per line each way ---- */
static bool mcp_spawn(VowMcpConn *c, const char *cmd, char *err, size_t en) {
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE in_r, in_w, out_r, out_w;
    if (!CreatePipe(&in_r, &in_w, &sa, 0) || !CreatePipe(&out_r, &out_w, &sa, 0)) { snprintf(err, en, "cannot make pipes"); return false; }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0); SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); memset(&pi, 0, sizeof pi);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r; si.hStdOutput = out_w; si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    size_t n = strlen(cmd) + 32; char *line = (char *)malloc(n);
    snprintf(line, n, "cmd.exe /d /s /c \"%s\"", cmd);
    BOOL ok = CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(line); CloseHandle(in_r); CloseHandle(out_w);
    if (!ok) { CloseHandle(in_w); CloseHandle(out_r); snprintf(err, en, "cannot start %s", cmd); return false; }
    CloseHandle(pi.hThread);
    c->proc = pi.hProcess; c->in_w = in_w; c->out_r = out_r;
    return true;
#else
    int in[2], out[2];
    if (pipe(in) || pipe(out)) { snprintf(err, en, "cannot make pipes"); return false; }
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0); posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addclose(&fa, in[1]); posix_spawn_file_actions_addclose(&fa, out[0]);
    posix_spawn_file_actions_addclose(&fa, in[0]); posix_spawn_file_actions_addclose(&fa, out[1]);
    char *argv[] = { (char *)"sh", (char *)"-c", (char *)cmd, NULL };
    pid_t pid; int rc = posix_spawn(&pid, "/bin/sh", &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(in[0]); close(out[1]);
    if (rc) { close(in[1]); close(out[0]); snprintf(err, en, "cannot start %s: %s", cmd, strerror(rc)); return false; }
    fcntl(in[1], F_SETFD, FD_CLOEXEC); fcntl(out[0], F_SETFD, FD_CLOEXEC);
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);           /* a server that exits must not take this program with it */
#endif
    c->pid = pid; c->in_w = in[1]; c->out_r = out[0];
    return true;
#endif
}
static bool mcp_write_line(VowMcpConn *c, const char *p, size_t n) {
#ifdef _WIN32
    DWORD w; size_t o = 0;
    while (o < n) { if (!WriteFile(c->in_w, p + o, (DWORD)(n - o), &w, NULL) || !w) return false; o += w; }
    return WriteFile(c->in_w, "\n", 1, &w, NULL) && w == 1;
#else
    size_t o = 0;
    while (o < n) { ssize_t w = write(c->in_w, p + o, n - o); if (w <= 0) return false; o += (size_t)w; }
    return write(c->in_w, "\n", 1) == 1;
#endif
}
/* The next line from the server, malloc'd; NULL when the time is up or the server has gone (why says which). */
static char *mcp_read_line(VowMcpConn *c, int64_t deadline, char *why, size_t wn) {
    for (;;) {
        char *nl = c->rb.n ? (char *)memchr(c->rb.p, '\n', c->rb.n) : NULL;
        if (nl) {
            size_t len = (size_t)(nl - c->rb.p);
            char *ln = (char *)malloc(len + 1); memcpy(ln, c->rb.p, len); ln[len] = 0;
            if (len && ln[len - 1] == '\r') ln[len - 1] = 0;
            memmove(c->rb.p, nl + 1, c->rb.n - len - 1); c->rb.n -= len + 1;
            return ln;
        }
        int64_t left = deadline - vow_http_now_ms();
        if (left <= 0) { snprintf(why, wn, "no answer within %lds", mcp_timeout_ms() / 1000); return NULL; }
        char buf[65536];
#ifdef _WIN32
        DWORD avail = 0;
        if (!PeekNamedPipe(c->out_r, NULL, 0, NULL, &avail, NULL)) { snprintf(why, wn, "the server ended"); return NULL; }
        if (!avail) { Sleep(5); continue; }
        DWORD got = 0;
        if (!ReadFile(c->out_r, buf, avail < sizeof buf ? avail : (DWORD)sizeof buf, &got, NULL) || !got) { snprintf(why, wn, "the server ended"); return NULL; }
        vmb_put(&c->rb, buf, got);
#else
        struct pollfd pf = { c->out_r, POLLIN, 0 };
        int pr = poll(&pf, 1, (int)(left > 1000 ? 1000 : left));
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) continue;
        ssize_t got = read(c->out_r, buf, sizeof buf);
        if (got <= 0) { snprintf(why, wn, "the server ended"); return NULL; }
        vmb_put(&c->rb, buf, (size_t)got);
#endif
    }
}

static void mcp_arena_free(VowArena *a) {
    while (a->fin) { VowFin *f = a->fin; a->fin = f->next; f->fn(f->obj); }
    while (a->cur) { VowChunk *p = a->cur->prev; vow_chunk_free(a->cur); a->cur = p; }
    vow_chunk_free(a->spare);
}
/* ---- HTTP: each message is a POST; the answer is JSON or an SSE stream holding it ---- */
static char *mcp_header(VS_u8 hdrs, const char *name) {          /* malloc'd value of a response header, or NULL */
    size_t nl = strlen(name);
    for (int64_t i = 0; i + (int64_t)nl < hdrs.len; i++) {
        if ((i == 0 || hdrs.ptr[i - 1] == '\n') && !strncasecmp((const char *)hdrs.ptr + i, name, nl) && hdrs.ptr[i + nl] == ':') {
            int64_t s = i + (int64_t)nl + 1, e = s;
            while (s < hdrs.len && hdrs.ptr[s] == ' ') s++;
            e = s; while (e < hdrs.len && hdrs.ptr[e] != '\r' && hdrs.ptr[e] != '\n') e++;
            char *v = (char *)malloc((size_t)(e - s) + 1); memcpy(v, hdrs.ptr + s, (size_t)(e - s)); v[e - s] = 0;
            return v;
        }
    }
    return NULL;
}
/* The message with this id in an SSE body, malloc'd, or NULL. */
static char *mcp_sse_find(VS_u8 body, int64_t id) {
    VowMB ev = {0}; char *found = NULL; int64_t i = 0;
    while (i <= body.len && !found) {
        int64_t e = i; while (e < body.len && body.ptr[e] != '\n') e++;
        const char *ln = (const char *)body.ptr + i; int64_t n = e - i;
        if (n && ln[n - 1] == '\r') n--;
        if (n >= 5 && !strncmp(ln, "data:", 5)) {
            int64_t k = 5; if (k < n && ln[k] == ' ') k++;
            if (ev.n) vmb_put(&ev, "\n", 1);
            vmb_put(&ev, ln + k, (size_t)(n - k));
        } else if (n == 0 || e >= body.len) {
            if (ev.n) {
                VS_u8 m = { (uint8_t *)ev.p, (int64_t)ev.n }, mid = mj_key(m, "id");
                char want[32]; snprintf(want, sizeof want, "%lld", (long long)id);
                if (mj_is(mid, want) && mj_key(m, "method").len == 0) { vmb_put(&ev, "", 1); found = ev.p; ev.p = NULL; }
                ev.n = 0;
            }
        }
        i = e + 1;
    }
    free(ev.p);
    return found;
}
static char *mcp_http_post(VowMcpConn *c, const char *method, const char *name, VS_u8 body, int64_t id, char **session,
                           long *status, char *err, size_t en) {
    VowArena tmp = vow_arena_new();
    VowList *H = vow_list_new(&tmp, "mcp", 0);
    char h[600];
    #define MCP_H(...) do { snprintf(h, sizeof h, __VA_ARGS__); size_t hl = strlen(h); VS_u8 v = vow_str_new(&tmp, (int64_t)hl, "mcp", 0); memcpy(v.ptr, h, hl); vow_list_append(H, &v, 1, sizeof v); } while (0)
    MCP_H("Content-Type: application/json");
    MCP_H("Accept: application/json, text/event-stream");
    if (c->ver[0]) MCP_H("MCP-Protocol-Version: %s", c->ver);
    if (c->modern) MCP_H("Mcp-Method: %s", method);
    if (c->modern && name) MCP_H("Mcp-Name: %s", name);
    if (c->session[0]) MCP_H("Mcp-Session-Id: %s", c->session);
    #undef MCP_H
    VowHttpJob J;
    vow_http_prep(&J, vow_lit("POST"), ai_cs(c->url), H, body, c->hosts, "mcp", 0);
    J.timeout = mcp_timeout_ms() / 1000; J.retries = 0;
    vow_http_run(&J);
    S_HttpResponse r = vow_http_finish(&tmp, &J, "mcp", 0);
    char *out = NULL;
    *status = (long)r.status;
    if (r.error.len) snprintf(err, en, "%.*s", (int)r.error.len, (const char *)r.error.ptr);
    else {
        if (session) *session = mcp_header(r.headers, "mcp-session-id");
        char *ct = mcp_header(r.headers, "content-type");
        if (id < 0) out = strdup("");
        else if (ct && !strncasecmp(ct, "text/event-stream", 17)) {
            out = mcp_sse_find(r.body, id);
            if (!out) snprintf(err, en, "HTTP %lld: the event stream ended without an answer", (long long)r.status);
        } else if (vow_json_valid(r.body, "mcp", 0) && mj_open(r.body, '{')) {
            out = (char *)malloc((size_t)r.body.len + 1); memcpy(out, r.body.ptr, (size_t)r.body.len); out[r.body.len] = 0;
        } else snprintf(err, en, "HTTP %lld: %.*s", (long long)r.status, (int)(r.body.len > 200 ? 200 : r.body.len), (const char *)r.body.ptr);
        free(ct);
    }
    mcp_arena_free(&tmp);
    return out;
}

/* ---- JSON-RPC ---- */
static void mcp_message(VowMcpConn *c, VowMB *m, int64_t id, const char *method, const char *params, bool meta) {
    vmb_str(m, "{\"jsonrpc\":\"2.0\",");
    if (id >= 0) { char b[40]; snprintf(b, sizeof b, "\"id\":%lld,", (long long)id); vmb_str(m, b); }
    vmb_str(m, "\"method\":\""); vmb_str(m, method); vmb_str(m, "\"");
    if (*params || meta) {
        vmb_str(m, ",\"params\":{"); vmb_str(m, params);
        if (meta) {
            vmb_str(m, *params ? ",\"_meta\":{" : "\"_meta\":{");
            vmb_str(m, "\"io.modelcontextprotocol/protocolVersion\":\"" VOW_MCP_MODERN "\","
                       "\"io.modelcontextprotocol/clientInfo\":{\"name\":\"vow\",\"version\":\"0.20\"},"
                       "\"io.modelcontextprotocol/clientCapabilities\":{}}");
        }
        vmb_str(m, "}");
    }
    vmb_str(m, "}");
    (void)c;
}
/* Answers what a server asks of us while we wait: ping, and "not supported" to anything else. */
static void mcp_answer_server(VowMcpConn *c, VS_u8 msg) {
    VS_u8 id = mj_key(msg, "id"), meth = mj_key(msg, "method");
    VowMB m = {0}; vmb_str(&m, "{\"jsonrpc\":\"2.0\",\"id\":"); vmb_raw(&m, id);
    if (mj_is(meth, "\"ping\"")) vmb_str(&m, ",\"result\":{}}");
    else vmb_str(&m, ",\"error\":{\"code\":-32601,\"message\":\"this Vow client does not take requests from servers\"}}");
    mcp_write_line(c, m.p, m.n); free(m.p);
}
/* Waits (stdio) for the answer to id a or id b; returns it malloc'd and says which in *which. */
static char *mcp_wait(VowMcpConn *c, int64_t a, int64_t b, int *which, int64_t deadline, char *err, size_t en) {
    char wa[32], wb[32]; snprintf(wa, sizeof wa, "%lld", (long long)a); snprintf(wb, sizeof wb, "%lld", (long long)b);
    for (;;) {
        char *ln = mcp_read_line(c, deadline, err, en);
        if (!ln) return NULL;
        VS_u8 m = ai_cs(ln);
        if (!vow_json_valid(m, "mcp", 0) || !mj_open(m, '{')) { free(ln); continue; }     /* not a message: skip it */
        VS_u8 id = mj_key(m, "id"), meth = mj_key(m, "method");
        if (meth.len && id.len) { mcp_answer_server(c, m); free(ln); continue; }
        if (meth.len || !id.len) { free(ln); continue; }                                  /* a notification */
        if (mj_is(id, wa)) { *which = 0; return ln; }
        if (b >= 0 && mj_is(id, wb)) { *which = 1; return ln; }
        free(ln);
    }
}
/* One request; the whole answer message (malloc'd), or NULL with err. */
static char *mcp_rpc(VowMcpConn *c, const char *method, const char *name, const char *params, char *err, size_t en) {
    int64_t id = ++c->next_id;
    VowMB m = {0}; mcp_message(c, &m, id, method, params, c->modern);
    char *out = NULL;
    if (c->http) {
        long st; out = mcp_http_post(c, method, name, (VS_u8){ (uint8_t *)m.p, (int64_t)m.n }, id, NULL, &st, err, en);
    } else if (!mcp_write_line(c, m.p, m.n)) snprintf(err, en, "the server ended");
    else { int w; out = mcp_wait(c, id, -1, &w, vow_http_now_ms() + mcp_timeout_ms(), err, en); }
    free(m.p);
    return out;
}
static void mcp_notify(VowMcpConn *c, const char *method) {
    VowMB m = {0}; mcp_message(c, &m, -1, method, "", false);
    char e[200]; long st;
    if (c->http) free(mcp_http_post(c, method, NULL, (VS_u8){ (uint8_t *)m.p, (int64_t)m.n }, -1, NULL, &st, e, sizeof e));
    else mcp_write_line(c, m.p, m.n);
    free(m.p);
}
static void mcp_name_from(VowMcpConn *c, VS_u8 info) {
    VS_u8 n = mj_key(info, "name");
    if (n.len >= 2 && n.ptr[0] == '"') snprintf(c->name, sizeof c->name, "%.*s", (int)(n.len - 2), (const char *)n.ptr + 1);
}
static bool mcp_legacy_done(VowMcpConn *c, char *ans, char *err, size_t en) {
    VS_u8 res = mj_key(ai_cs(ans), "result"), ver = mj_key(res, "protocolVersion");
    if (!res.len) {
        VS_u8 em = mj_key(mj_key(ai_cs(ans), "error"), "message");
        snprintf(err, en, "the server refused to start: %.*s", (int)em.len, (const char *)em.ptr);
        return false;
    }
    bool known = false;
    for (int i = 0; vow_mcp_legacy[i]; i++)
        if (ver.len == (int64_t)strlen(vow_mcp_legacy[i]) + 2 && !memcmp(ver.ptr + 1, vow_mcp_legacy[i], (size_t)ver.len - 2)) {
            known = true; snprintf(c->ver, sizeof c->ver, "%s", vow_mcp_legacy[i]);
        }
    if (!known) { snprintf(err, en, "the server speaks protocol %.*s, which this Vow does not", (int)ver.len, (const char *)ver.ptr); return false; }
    mcp_name_from(c, mj_key(res, "serverInfo"));
    c->modern = false;
    mcp_notify(c, "notifications/initialized");
    return true;
}
#define MCP_INIT "\"protocolVersion\":\"2025-11-25\",\"capabilities\":{},\"clientInfo\":{\"name\":\"vow\",\"version\":\"0.20\"}"
/* server/discover first; initialize for a server from before 2026-07-28 */
static bool mcp_open_conn(VowMcpConn *c, char *err, size_t en) {
    c->modern = true; snprintf(c->ver, sizeof c->ver, VOW_MCP_MODERN);
    int64_t did = ++c->next_id;
    VowMB m = {0}; mcp_message(c, &m, did, "server/discover", "", true);
    char *ans = NULL; int which = 0;
    if (c->http) {
        long st; ans = mcp_http_post(c, "server/discover", NULL, (VS_u8){ (uint8_t *)m.p, (int64_t)m.n }, did, NULL, &st, err, en);
        free(m.p);
        if (ans && mj_key(mj_key(ai_cs(ans), "result"), "supportedVersions").len) {
            mcp_name_from(c, mj_key(mj_key(mj_key(ai_cs(ans), "result"), "_meta"), "io.modelcontextprotocol/serverInfo"));
            free(ans); return true;
        }
        if (ans && mj_is(mj_key(mj_key(ai_cs(ans), "error"), "code"), "-32022")) {
            snprintf(err, en, "the server does not speak protocol " VOW_MCP_MODERN); free(ans); return false;
        }
        free(ans);
        c->modern = false; c->ver[0] = 0;
        VowMB im = {0}; mcp_message(c, &im, ++c->next_id, "initialize", MCP_INIT, false);
        char *session = NULL;
        ans = mcp_http_post(c, "initialize", NULL, (VS_u8){ (uint8_t *)im.p, (int64_t)im.n }, c->next_id, &session, &st, err, en);
        free(im.p);
        if (session) { snprintf(c->session, sizeof c->session, "%s", session); free(session); }
        if (!ans) return false;
        bool ok = mcp_legacy_done(c, ans, err, en); free(ans); return ok;
    }
    if (!mcp_write_line(c, m.p, m.n)) { free(m.p); snprintf(err, en, "the server ended before it answered"); return false; }
    free(m.p);
    /* a server from before 2026-07-28 may not answer server/discover at all: after a few seconds, also try
       initialize, and take whichever answers first with a result */
    char e2[300];
    ans = mcp_wait(c, did, -1, &which, vow_http_now_ms() + 3000, e2, sizeof e2);
    if (ans) {
        VS_u8 a = ai_cs(ans), res = mj_key(a, "result");
        if (res.len) { mcp_name_from(c, mj_key(mj_key(res, "_meta"), "io.modelcontextprotocol/serverInfo")); free(ans); return true; }
        if (mj_is(mj_key(mj_key(a, "error"), "code"), "-32022")) {
            snprintf(err, en, "the server does not speak protocol " VOW_MCP_MODERN); free(ans); return false;
        }
        free(ans);
    } else if (strstr(e2, "ended")) { snprintf(err, en, "the server ended before it answered"); return false; }
    int64_t iid = ++c->next_id;
    VowMB im = {0}; mcp_message(c, &im, iid, "initialize", MCP_INIT, false);
    bool sent = mcp_write_line(c, im.p, im.n); free(im.p);
    if (!sent) { snprintf(err, en, "the server ended before it answered"); return false; }
    int64_t deadline = vow_http_now_ms() + mcp_timeout_ms();
    for (;;) {
        ans = mcp_wait(c, did, iid, &which, deadline, err, en);
        if (!ans) return false;
        VS_u8 a = ai_cs(ans), res = mj_key(a, "result");
        if (which == 0 && res.len) {        /* the discover answer came late: a modern server after all */
            mcp_name_from(c, mj_key(mj_key(res, "_meta"), "io.modelcontextprotocol/serverInfo"));
            free(ans); return true;
        }
        if (which == 1) { bool ok = mcp_legacy_done(c, ans, err, en); free(ans); return ok; }
        free(ans);
    }
}
static int64_t mcp_slot(VOW_LOCP) {
    for (int i = 0; i < VOW_MCP_MAX; i++) if (!vow_mcp_c[i].used) { memset(&vow_mcp_c[i], 0, sizeof vow_mcp_c[i]); vow_mcp_c[i].used = true; return i; }
    vow_panic("mcp: more than 32 MCP servers open at once; close some with mcp_close", vf_, vl_);
}
static void mcp_shut(VowMcpConn *c) {
    if (!c->http) {
#ifdef _WIN32
        CloseHandle(c->in_w);
        if (WaitForSingleObject(c->proc, 2000) != WAIT_OBJECT_0) TerminateProcess(c->proc, 1);
        CloseHandle(c->proc); CloseHandle(c->out_r);
#else
        close(c->in_w);                       /* the server reads the end of its input and stops */
        int st; bool gone = false;
        for (int i = 0; i < 200 && !gone; i++) { if (waitpid(c->pid, &st, WNOHANG) == c->pid) gone = true; else vow_http_sleep_ms(10); }
        if (!gone) { kill(c->pid, SIGTERM); for (int i = 0; i < 100 && !gone; i++) { if (waitpid(c->pid, &st, WNOHANG) == c->pid) gone = true; else vow_http_sleep_ms(10); } }
        if (!gone) { kill(c->pid, SIGKILL); waitpid(c->pid, &st, 0); }
        close(c->out_r);
#endif
    }
    free(c->rb.p); free(c->url); free(c->hosts); free(c->tools.p);
    memset(c, 0, sizeof *c);
}
static int64_t vow_mcp_start(VS_u8 cmd, VOW_LOCP) {
    vow_flush();
    char *cs = (char *)malloc((size_t)cmd.len + 1); memcpy(cs, cmd.ptr, (size_t)cmd.len); cs[cmd.len] = 0;
    pthread_mutex_lock(&vow_mcp_lock);
    int64_t h = mcp_slot(vf_, vl_); VowMcpConn *c = &vow_mcp_c[h];
    char err[400] = "";
    bool ok = mcp_spawn(c, cs, err, sizeof err) && mcp_open_conn(c, err, sizeof err);
    if (!ok && c->in_w) mcp_shut(c); else if (!ok) memset(c, 0, sizeof *c);
    pthread_mutex_unlock(&vow_mcp_lock);
    if (!ok) {
        char msg[700]; snprintf(msg, sizeof msg, "mcp_start: %s (command: %.200s)", err, cs);
        free(cs); vow_panic(msg, vf_, vl_);
    }
    free(cs);
    return h;
}
static int64_t vow_mcp_connect(VS_u8 url, const char *hosts, VOW_LOCP) {
    vow_check_host((const char *)url.ptr, (size_t)url.len, hosts, vf_, vl_);
    pthread_mutex_lock(&vow_mcp_lock);
    int64_t h = mcp_slot(vf_, vl_); VowMcpConn *c = &vow_mcp_c[h];
    c->http = true;
    c->url = (char *)malloc((size_t)url.len + 1); memcpy(c->url, url.ptr, (size_t)url.len); c->url[url.len] = 0;
    c->hosts = strdup(hosts ? hosts : "");
    char err[400] = "";
    bool ok = mcp_open_conn(c, err, sizeof err);
    if (!ok) mcp_shut(c);
    pthread_mutex_unlock(&vow_mcp_lock);
    if (!ok) { char msg[700]; snprintf(msg, sizeof msg, "mcp_connect: %s (%.*s)", err, (int)(url.len > 200 ? 200 : url.len), (const char *)url.ptr); vow_panic(msg, vf_, vl_); }
    return h;
}
/* a model API takes tool names of letters, digits, _ and - (at most 64) */
static void mcp_model_name(VS_u8 n, char *out, size_t on) {
    size_t k = 0;
    for (int64_t i = 0; i < n.len && k + 1 < on && k < 64; i++) {
        uint8_t ch = n.ptr[i]; out[k++] = (isalnum(ch) || ch == '_' || ch == '-') ? (char)ch : '_';
    }
    out[k] = 0;
}
static VowList *vow_mcp_tools(VowArena *a, int64_t h, VOW_LOCP) {
    pthread_mutex_lock(&vow_mcp_lock);
    VowMcpConn *c = mcp_conn(h, vf_, vl_);
    VowList *L = vow_list_new(a, vf_, vl_);
    c->tools.n = 0; vmb_str(&c->tools, "[");
    char *cursor = NULL, err[400] = ""; bool first = true, failed = false;
    for (int page = 0; page < 100; page++) {
        VowMB p = {0};
        if (cursor) { vmb_str(&p, "\"cursor\":"); vmb_json(&p, (const uint8_t *)cursor, (int64_t)strlen(cursor)); free(cursor); cursor = NULL; }
        vmb_put(&p, "", 1);
        char *ans = mcp_rpc(c, "tools/list", NULL, p.p, err, sizeof err); free(p.p);
        if (!ans) { failed = true; break; }
        VS_u8 res = mj_key(ai_cs(ans), "result"), tools = mj_key(res, "tools");
        if (!res.len) { VS_u8 em = mj_key(mj_key(ai_cs(ans), "error"), "message"); snprintf(err, sizeof err, "%.*s", (int)em.len, (const char *)em.ptr); free(ans); failed = true; break; }
        const uint8_t *q = mj_open(tools, '['), *e = tools.ptr + tools.len;
        while (q) {
            q = vj_ws(q, e); if (q < e && *q == ',') q = vj_ws(q + 1, e);
            if (q >= e || *q == ']') break;
            const uint8_t *qe = vj_skip(q, e); if (!qe) break;
            VS_u8 t = { (uint8_t *)q, qe - q };
            if (!first) vmb_str(&c->tools, ",");
            first = false;
            vmb_raw(&c->tools, t);
            VS_u8 nm = vow_json_text(a, mj_key(t, "name"), mj_none, mj_none, vf_, vl_), schema = mj_key(t, "inputSchema");
            char mn[80]; mcp_model_name(nm, mn, sizeof mn);
            VowMB o = {0}; vmb_str(&o, "{\"name\":\""); vmb_str(&o, mn); vmb_str(&o, "\",\"description\":");
            VS_u8 d = mj_key(t, "description"); if (d.len) vmb_raw(&o, d); else vmb_str(&o, "\"\"");
            vmb_str(&o, ",\"input_schema\":"); if (schema.len) vmb_raw(&o, schema); else vmb_str(&o, "{\"type\":\"object\"}");
            vmb_str(&o, "}");
            VS_u8 r = ai_copy(a, o.p, o.n, vf_, vl_); free(o.p);
            vow_list_append(L, &r, 1, sizeof r);
            q = qe;
        }
        VS_u8 next = mj_key(res, "nextCursor");
        if (next.len > 2 && next.ptr[0] == '"') cursor = mj_cstr(a, next);
        free(ans);
        if (!cursor) break;
    }
    vmb_str(&c->tools, "]");
    pthread_mutex_unlock(&vow_mcp_lock);
    if (failed) { char msg[500]; snprintf(msg, sizeof msg, "mcp_tools: %s", err); vow_panic(msg, vf_, vl_); }
    return L;
}
static S_McpResult mcp_result(VowArena *a, bool ok, const char *text, size_t tn, VS_u8 data, VOW_LOCP) {
    S_McpResult r; memset(&r, 0, sizeof r);
    r.ok = ok; r.text = ai_copy(a, text, tn, vf_, vl_); r.data = ai_copy(a, data.ptr, (size_t)data.len, vf_, vl_);
    return r;
}
static S_McpResult vow_mcp_call(VowArena *a, int64_t h, VS_u8 name, VS_u8 args, VOW_LOCP) {
    pthread_mutex_lock(&vow_mcp_lock);
    VowMcpConn *c = mcp_conn(h, vf_, vl_);
    if (args.len == 0) args = ai_cs("{}");
    if (!vow_json_valid(args, vf_, vl_) || !mj_open(args, '{')) {
        pthread_mutex_unlock(&vow_mcp_lock);
        return mcp_result(a, false, "the arguments are not a JSON object", 35, mj_none, vf_, vl_);
    }
    /* the name the model used may be the server's name with . or / made into _ */
    VS_u8 real = name;
    if (c->tools.n) {
        VS_u8 all = { (uint8_t *)c->tools.p, (int64_t)c->tools.n };
        const uint8_t *q = mj_open(all, '['), *e = all.ptr + all.len;
        while (q) {
            q = vj_ws(q, e); if (q < e && *q == ',') q = vj_ws(q + 1, e);
            if (q >= e || *q == ']') break;
            const uint8_t *qe = vj_skip(q, e); if (!qe) break;
            VS_u8 nm = vow_json_text(a, mj_key((VS_u8){ (uint8_t *)q, qe - q }, "name"), mj_none, mj_none, vf_, vl_);
            char mn[80]; mcp_model_name(nm, mn, sizeof mn);
            if (nm.len == name.len && !memcmp(nm.ptr, name.ptr, (size_t)name.len)) { real = nm; break; }
            if ((int64_t)strlen(mn) == name.len && !memcmp(mn, name.ptr, (size_t)name.len)) real = nm;
            q = qe;
        }
    }
    VowMB p = {0}; vmb_str(&p, "\"name\":"); vmb_q(&p, real); vmb_str(&p, ",\"arguments\":"); vmb_raw(&p, args); vmb_put(&p, "", 1);
    char *nm = (char *)malloc((size_t)real.len + 1); memcpy(nm, real.ptr, (size_t)real.len); nm[real.len] = 0;
    char err[400] = "";
    char *ans = mcp_rpc(c, "tools/call", nm, p.p, err, sizeof err);
    free(p.p); free(nm);
    pthread_mutex_unlock(&vow_mcp_lock);
    if (!ans) return mcp_result(a, false, err, strlen(err), mj_none, vf_, vl_);
    VS_u8 m = ai_cs(ans), res = mj_key(m, "result");
    S_McpResult out;
    if (!res.len) {
        VS_u8 er = mj_key(m, "error"), msg = vow_json_text(a, mj_key(er, "message"), mj_none, mj_none, vf_, vl_);
        VowMB t = {0}; vmb_str(&t, "error "); vmb_raw(&t, mj_key(er, "code")); vmb_str(&t, ": "); vmb_put(&t, msg.ptr, (size_t)msg.len);
        out = mcp_result(a, false, t.p, t.n, mj_none, vf_, vl_); free(t.p);
    } else if (mj_is(mj_key(res, "resultType"), "\"input_required\"")) {
        const char *w = "the tool asked for more input from the user, which this Vow program cannot give";
        out = mcp_result(a, false, w, strlen(w), mj_none, vf_, vl_);
    } else {
        VowMB t = {0}; VS_u8 content = mj_key(res, "content");
        const uint8_t *q = mj_open(content, '['), *e = content.ptr + content.len;
        while (q) {
            q = vj_ws(q, e); if (q < e && *q == ',') q = vj_ws(q + 1, e);
            if (q >= e || *q == ']') break;
            const uint8_t *qe = vj_skip(q, e); if (!qe) break;
            VS_u8 b = { (uint8_t *)q, qe - q }, ty = mj_key(b, "type");
            if (t.n) vmb_str(&t, "\n");
            if (mj_is(ty, "\"text\"")) { VS_u8 s = vow_json_text(a, mj_key(b, "text"), mj_none, mj_none, vf_, vl_); vmb_put(&t, s.ptr, (size_t)s.len); }
            else if (mj_is(ty, "\"resource\"") && mj_key(mj_key(b, "resource"), "text").len) {
                VS_u8 s = vow_json_text(a, mj_key(mj_key(b, "resource"), "text"), mj_none, mj_none, vf_, vl_); vmb_put(&t, s.ptr, (size_t)s.len);
            } else if (mj_is(ty, "\"resource_link\"")) {
                VS_u8 s = vow_json_text(a, mj_key(b, "uri"), mj_none, mj_none, vf_, vl_); vmb_str(&t, "[link "); vmb_put(&t, s.ptr, (size_t)s.len); vmb_str(&t, "]");
            } else {
                VS_u8 s = vow_json_text(a, ty, mj_none, mj_none, vf_, vl_), mt = vow_json_text(a, mj_key(b, "mimeType"), mj_none, mj_none, vf_, vl_);
                vmb_str(&t, "["); vmb_put(&t, s.ptr, (size_t)s.len); if (mt.len) { vmb_str(&t, " "); vmb_put(&t, mt.ptr, (size_t)mt.len); } vmb_str(&t, "]");
            }
            q = qe;
        }
        bool err_flag = mj_is(mj_key(res, "isError"), "true");
        out = mcp_result(a, !err_flag, t.p ? t.p : "", t.n, mj_key(res, "structuredContent"), vf_, vl_); free(t.p);
    }
    free(ans);
    return out;
}
static void vow_mcp_close(int64_t h, VOW_LOCP) {
    pthread_mutex_lock(&vow_mcp_lock);
    VowMcpConn *c = mcp_conn(h, vf_, vl_);
    mcp_shut(c);
    pthread_mutex_unlock(&vow_mcp_lock);
}

/* ---------- vowc build --app: the page calls pub functions through the same checks as MCP tools ----------
   The shell (runtime/vow_app_*.m, .c) owns the window and sends each vow.NAME(...) the page makes to vow_app_request,
   one at a time from its Vow thread. The answer (or why it failed) goes back through the shell's done callback as
   malloc'd text: at once, or, in an app with fn main, whenever main's loop answers the call. */
#if defined(VOW_APP) || defined(VOW_MCP_LOOP)
#define VOW_CALLS 1                    /* calls from outside (the page, or an MCP client) wait for main's loop */
static VowArena vow_app_arena;
static VS_u8 vow_app_tools;
static VowMcpCall vow_app_fn;
static void (*vow_app_main)(void);     /* the program's fn main, when it has one */
#ifdef VOW_APP
int vow_app_run(const char *name);                         /* vow_app_mac.m: runs the app; returns the exit code */
/* Every shell asks here when the page wants a device (getUserMedia, getDisplayMedia): each only when the program
   says page uses Microphone, Camera or Screen, and only for the app's own page. The system still asks the person.
   Each decision is one line on stderr, so a refusal is never silent. */
extern const bool vow_app_mic, vow_app_cam, vow_app_screen;
static bool vow_app_device(const char *page, const char *what, bool own_page, const char *missing) {
    bool ok = own_page && !missing;
    char decl[300] = "page";
    if (page) snprintf(decl, sizeof decl, "page \"%s\"", page);
    fprintf(stderr, "vow: %s asked for the %s: ", page ? page : "the page", what);
    if (ok) fprintf(stderr, "allowed\n");
    else if (!own_page) fprintf(stderr, "refused (not the app's own page)\n");
    else fprintf(stderr, "refused (the program needs %s uses %s)\n", decl, missing);
    fflush(stderr);
    return ok;
}
/* page: a second page (page "call.html" uses ...) and what its own line lets it have; NULL is the app's own page */
bool vow_app_page_media_ok(const char *page, bool mic, bool cam, bool own_page, bool audio, bool video) {
    if (!audio && !video) return false;
    const char *missing = audio && !mic ? "Microphone" : video && !cam ? "Camera" : NULL;
    return vow_app_device(page, audio && video ? "microphone and camera" : audio ? "microphone" : "camera", own_page, missing);
}
bool vow_app_page_screen_ok(const char *page, bool screen, bool own_page) { return vow_app_device(page, "screen", own_page, screen ? NULL : "Screen"); }
bool vow_app_media_ok(bool own_page, bool audio, bool video) { return vow_app_page_media_ok(NULL, vow_app_mic, vow_app_cam, own_page, audio, video); }
bool vow_app_screen_ok(bool own_page) { return vow_app_page_screen_ok(NULL, vow_app_screen, own_page); }
static void *vow_app_main_thread(void *unused) { (void)unused; vow_app_main(); vow_flush(); exit(0); return NULL; }
static int vow_app_start(const char *tools_json, const char *name, VowMcpCall call, void (*main_fn)(void)) {
    vow_app_arena = vow_arena_new(); vow_app_tools = ai_cs(tools_json); vow_app_fn = call;
    if (main_fn) {                         /* main is the app's one loop: page calls reach it as events */
        vow_app_main = main_fn;
        pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 64u << 20);
        if (pthread_create(&t, &at, vow_app_main_thread, NULL) != 0) { fprintf(stderr, "vow: no thread for main\n"); return 1; }
        pthread_detach(t);
    }
    return vow_app_run(name);
}
#endif
bool vow_app_dispatch(const char *name, size_t nlen, const char *args, size_t alen, char **out, size_t *outlen) {
    VowArena *a = &vow_app_arena;
    VowMark mark = vow_arena_mark(a);
    VS_u8 nm = { (uint8_t *)name, (int64_t)nlen }, ar = { (uint8_t *)args, (int64_t)alen };
    if (ar.len == 0) ar = ai_cs("{}");
    VS_u8 tool = mcp_find_tool(vow_app_tools, nm), res = mj_none;
    char why[700]; volatile bool ok = true;
    if (tool.len == 0) { snprintf(why, sizeof why, "the app has no function %.*s", (int)(nlen > 120 ? 120 : nlen), name); ok = false; }
    else if (!vow_json_valid(ar, "app", 0) || !mcp_valid(a, ar, mj_key(tool, "inputSchema"), "", why, sizeof why)) {
        char t[700]; snprintf(t, sizeof t, "%.*s: %s", (int)nlen, name, why[0] ? why : "the arguments are not JSON");
        snprintf(why, sizeof why, "%s", t); ok = false;
    } else {
        jmp_buf jb; vow_guard = &jb;
        if (VOW_SETJMP(jb) == 0) { res = vow_app_fn(a, nm, ar); vow_guard = NULL; }
        else {
            const char *g = vow_guard_msg; vow_flush();
            fprintf(stderr, "%.*s failed (the app goes on): %s\n", (int)nlen, name, g);
            if (!strncmp(g, "panic: ", 7)) g += 7;
            snprintf(why, sizeof why, "%s", g); ok = false;
        }
    }
    vow_flush();
    const char *src = ok ? (const char *)res.ptr : why; size_t n = ok ? (size_t)res.len : strlen(why);
    *out = (char *)malloc(n + 1);
    if (*out) { if (n) memcpy(*out, src, n); (*out)[n] = 0; }
    *outlen = n;
    vow_arena_reset(a, mark);
    return ok;
}

/* Every shell sends page calls here, from its Vow thread. Without fn main the call runs its pub fn now; with main
   it waits as a "call" event for main's loop, which answers it with reply, reply_error or run_call, now or later.
   done may be called on any thread; it takes out (malloc'd) and must hand the answer to the window's thread. */
typedef void (*VowAppDone)(void *ctx, bool ok, char *out, size_t n);
typedef struct VowAppCall {
    int64_t id; char *name, *args; size_t nl, al; void *ctx; VowAppDone done; bool taken; struct VowAppCall *next;
} VowAppCall;
static VowAppCall *vow_app_calls, *vow_app_calls_end;   /* waiting for their answers, oldest first (vow_job_mu) */
#ifdef VOW_APP
/* The page's own key entry: vowSecret.save(name, value) and vowSecret.forget(name) go from the page to the system
   keychain here, on the shell's thread, and never reach the program's functions, its main loop or its log. Only the
   names the program lists in page uses Secret("NAME") are taken. The page learns only true or false. */
extern const char vow_app_secrets[];       /* ",NAME,OTHER," from page uses Secret(...), or "" */
static bool vow_app_secret_call(const char *name, size_t nl, const char *args, size_t al, bool *answered, char **out, size_t *n) {
    bool set = nl == 11 && !memcmp(name, "_secret/set", 11), forget = nl == 14 && !memcmp(name, "_secret/forget", 14);
    if (!set && !forget) return false;
    static VowArena sa; static bool made;          /* its own: main's loop may be using the app's arena */
    if (!made) { sa = vow_arena_new(); made = true; }
    VowArena *a = &sa;
    VowMark mark = vow_arena_mark(a);
    VS_u8 ar = { (uint8_t *)args, (int64_t)al }, msg = { 0 };
    VS_u8 key = vow_json_valid(ar, "app", 0) ? vow_json_text(a, ar, vow_lit("name"), vow_lit(""), "app", 0) : vow_lit("");
    char want[80] = "";
    if (key.len > 0 && key.len < 64) snprintf(want, sizeof want, ",%.*s,", (int)key.len, (const char *)key.ptr);
    bool ok = false;
    if (!vow_secret_name_ok(key)) msg = vow_lit("vowSecret: the name is like OPENAI_API_KEY (A-Z, 0-9 and _)");
    else if (!strstr(vow_app_secrets, want)) msg = vow_lit("vowSecret: this page may not keep that name; the program needs page uses Secret(\"NAME\")");
    else if (forget) ok = vow_keychain_delete(key, "app", 0);
    else {
        VS_u8 v = vow_json_text(a, ar, vow_lit("value"), vow_lit(""), "app", 0);
        ok = vow_keychain_set(key, v, "app", 0);
        volatile uint8_t *z = v.ptr; for (int64_t i = 0; i < v.len; i++) z[i] = 0;
    }
    fprintf(stderr, "vow: the page asked to %s %.*s %s the keychain: %s\n", forget ? "take" : "keep",
            vow_secret_name_ok(key) ? (int)key.len : 8, vow_secret_name_ok(key) ? (const char *)key.ptr : "a key",
            forget ? "out of" : "in", msg.len ? "refused" : ok ? "done" : "the keychain said no");
    fflush(stderr);
    const char *t = msg.len ? (const char *)msg.ptr : ok ? "true" : "false";
    size_t tl = msg.len ? (size_t)msg.len : strlen(t);
    *out = (char *)malloc(tl + 1);
    if (*out) { memcpy(*out, t, tl); (*out)[tl] = 0; }
    *n = tl; *answered = msg.len == 0;
    vow_arena_reset(a, mark);
    return true;
}
#endif
void vow_app_request(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done) {
#ifdef VOW_APP
    { char *out = NULL; size_t n = 0; bool answered = false;
      if (vow_app_secret_call(name, nl, args, al, &answered, &out, &n)) { done(ctx, answered, out, n); return; } }
#endif
    if (!vow_app_main) {
        char *out = NULL; size_t n = 0;
        bool ok = vow_app_dispatch(name, nl, args, al, &out, &n);
        done(ctx, ok, out, n);
        return;
    }
    VowAppCall *c = (VowAppCall *)calloc(1, sizeof *c);
    if (!c) { done(ctx, false, NULL, 0); return; }
    c->name = vow_job_dup(name, nl); c->nl = nl; c->args = vow_job_dup(al ? args : "{}", al ? al : 2); c->al = al ? al : 2;
    c->ctx = ctx; c->done = done;
    pthread_mutex_lock(&vow_job_mu);
    c->id = ++vow_ev_ids;
    if (vow_app_calls_end) vow_app_calls_end->next = c; else vow_app_calls = c;
    vow_app_calls_end = c;
    vow_ev_news++; pthread_cond_broadcast(&vow_ev_cv);
    pthread_mutex_unlock(&vow_job_mu);
}
/* the oldest call main has not seen yet, for next_event */
static int vow_app_take_call(VowArena *a, int64_t *id, VS_u8 *name, VS_u8 *args, VOW_LOCP) {
    pthread_mutex_lock(&vow_job_mu);
    VowAppCall *c = vow_app_calls;
    while (c && c->taken) c = c->next;
    if (c) c->taken = true;
    pthread_mutex_unlock(&vow_job_mu);
    if (!c) return 0;
    *id = c->id;
    *name = vow_str_new(a, (int64_t)c->nl, vf_, vl_); memcpy(name->ptr, c->name, c->nl);
    *args = vow_str_new(a, (int64_t)c->al, vf_, vl_); memcpy(args->ptr, c->args, c->al);
    return 1;
}
static VowAppCall *vow_app_claim(int64_t id) {
    pthread_mutex_lock(&vow_job_mu);
    VowAppCall *c = vow_app_calls, *prev = NULL;
    while (c && c->id != id) { prev = c; c = c->next; }
    if (c) {
        if (prev) prev->next = c->next; else vow_app_calls = c->next;
        if (vow_app_calls_end == c) vow_app_calls_end = prev;
    }
    pthread_mutex_unlock(&vow_job_mu);
    return c;
}
static void vow_app_answer(VowAppCall *c, bool ok, char *out, size_t n) {
    c->done(c->ctx, ok, out, n);
    free(c->name); free(c->args); free(c);
}
static bool vow_app_answer_with(int64_t id, bool ok, VS_u8 text) {
    VowAppCall *c = vow_app_claim(id);
    if (!c) return false;
    vow_app_answer(c, ok, vow_job_dup(text.ptr, (size_t)text.len), (size_t)text.len);
    return true;
}
static bool vow_reply(int64_t id, VS_u8 text, VOW_LOCP) { (void)vf_; (void)vl_; return vow_app_answer_with(id, true, text); }
static bool vow_reply_error(int64_t id, VS_u8 why, VOW_LOCP) { (void)vf_; (void)vl_; return vow_app_answer_with(id, false, why); }
static bool vow_run_call(int64_t id, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowAppCall *c = vow_app_claim(id);
    if (!c) return false;
    char *out = NULL; size_t n = 0;
    bool ok = vow_app_dispatch(c->name, c->nl, c->args, c->al, &out, &n);
    vow_app_answer(c, ok, out, n);
    return true;
}
/* page_picture(width): the app's page as it looks now, a JPEG; "" when there is no page to picture (under --mcp, or in a
   shell that cannot) */
#ifdef VOW_APP
char *vow_app_picture(int w, size_t *n);
#endif
static VS_u8 vow_page_picture(VowArena *a, int64_t width, VOW_LOCP) {
    if (width < 16 || width > 8192) vow_panic("page_picture: the width is 16 to 8192 pixels", vf_, vl_);
    size_t n = 0; char *p = NULL;
#ifdef VOW_APP
    p = vow_app_picture((int)width, &n);
#endif
    VS_u8 r = vow_str_new(a, (int64_t)(p ? n : 0), vf_, vl_);
    if (p) { memcpy(r.ptr, p, n); free(p); }
    return r;
}
#ifdef VOW_APP
/* page_send(text): the page's vow.on handlers get text, unasked */
void vow_app_push(const char *quoted, size_t n);          /* the shell: window.__vowPush(<quoted>) in the page */
bool vow_app_menubar_icon(const char *name);              /* the shell: the menu bar item shows ui/<name> */
/* menubar_icon(name): a relative name inside ui/, checked here and again by the shell; "" is vow-menubar's own icon */
static bool vow_menubar_icon(VS_u8 name, VOW_LOCP) {
    if (name.len > 255) vow_panic("menubar_icon: the name is at most 255 bytes", vf_, vl_);
    char b[256];
    memcpy(b, name.ptr, (size_t)name.len); b[name.len] = 0;
    if (strlen(b) != (size_t)name.len || (name.len && b[0] == '/') || b[0] == '\\' || strstr(b, "..")) return false;
    return vow_app_menubar_icon(b);
}
static bool vow_page_send(VS_u8 text, VOW_LOCP) {
    if (text.len > (16 << 20)) vow_panic("page_send: the text is over 16 MiB", vf_, vl_);
    VowMB b = {0}; vmb_q(&b, text);
    vow_app_push(b.p, b.n);
    free(b.p);
    return true;
}
#else
/* ---------- vowc --mcp with fn main: main is the one loop, as in an app ----------
   stdin is read on its own thread; each tools/call waits as a "call" event, and reply, reply_error or run_call
   answers its JSON-RPC request. page_send(text) is an MCP log message, unasked:
     {"jsonrpc":"2.0","method":"notifications/message","params":{"level":"info","logger":"page_send","data":TEXT}}
   When stdin closes, next_event gives "shutdown" once every call that came in has been answered. */
typedef struct { char *id; size_t idn; VS_u8 tool; const char *server; bool legacy; } VowMcpWait;
static void mcp_loop_done(void *ctx, bool ok, char *out, size_t n) {
    VowMcpWait *w = (VowMcpWait *)ctx;
    VS_u8 id = { (uint8_t *)w->id, (int64_t)w->idn }, o = { (uint8_t *)(out ? out : ""), out ? (int64_t)n : 0 };
    char *why = NULL;
    if (!ok) { why = (char *)malloc(n + 1); if (why) { if (n) memcpy(why, out, n); why[n] = 0; mcp_short_why(why); } }
    mcp_tool_result(id, w->tool, ok, o, why ? why : "the call failed", w->server, w->legacy);
    free(why); free(out); free(w->id); free(w);
}
static void mcp_loop_call(VowArena *a, VS_u8 id, VS_u8 params, VS_u8 tools, const char *server, bool legacy) {
    VS_u8 nraw = mj_key(params, "name"), args = mj_key(params, "arguments");
    if (args.len == 0 || mj_is(args, "null")) args = ai_cs("{}");
    VS_u8 name = vow_json_text(a, nraw, mj_none, mj_none, "mcp", 0);
    VS_u8 tool = mcp_find_tool(tools, name);
    if (nraw.len == 0 || tool.len == 0) {
        char msg[200]; snprintf(msg, sizeof msg, "Unknown tool: %.*s", (int)(name.len > 120 ? 120 : name.len), (const char *)name.ptr);
        mcp_error(id, -32602, msg, NULL); return;
    }
    char why[600];
    if (!mcp_valid(a, args, mj_key(tool, "inputSchema"), "", why, sizeof why)) {     /* main never sees a bad call */
        char t[700]; snprintf(t, sizeof t, "Invalid arguments for tool %.*s: %s", (int)name.len, (const char *)name.ptr, why);
        mcp_tool_result(id, tool, false, mj_none, t, server, legacy); return;
    }
    VowMcpWait *w = (VowMcpWait *)calloc(1, sizeof *w);
    if (!w) { mcp_error(id, -32603, "Internal error: out of memory", NULL); return; }
    w->id = vow_job_dup(id.ptr, (size_t)id.len); w->idn = (size_t)id.len; w->tool = tool; w->server = server; w->legacy = legacy;
    vow_app_request((const char *)name.ptr, (size_t)name.len, (const char *)args.ptr, (size_t)args.len, w, mcp_loop_done);
}
static int vow_mcp_eof;          /* stdin closed (vow_job_mu): "shutdown" once every call has its answer */
static bool vow_mcp_ended(void) {
    pthread_mutex_lock(&vow_job_mu); bool e = vow_mcp_eof && !vow_app_calls; pthread_mutex_unlock(&vow_job_mu); return e;
}
static void mcp_loop_stop(void) {
    pthread_mutex_lock(&vow_job_mu); vow_mcp_eof = 1; vow_ev_news++; pthread_cond_broadcast(&vow_ev_cv); pthread_mutex_unlock(&vow_job_mu);
}
typedef struct { VowArena *a; const char *tools, *server; VowMcpCall call; } VowMcpReader;
static void *mcp_loop_reader(void *p) {
    VowMcpReader *r = (VowMcpReader *)p;
    vow_mcp_serve(r->a, r->tools, r->server, r->call);
    return NULL;
}
static bool vow_menubar_icon(VS_u8 name, VOW_LOCP) { (void)name; (void)vf_; (void)vl_; return false; }   /* no menu bar under --mcp */
static bool vow_page_send(VS_u8 text, VOW_LOCP) {
    if (text.len > (16 << 20)) vow_panic("page_send: the text is over 16 MiB", vf_, vl_);
    VowMB m = {0};
    vmb_str(&m, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/message\",\"params\":{\"level\":\"info\",\"logger\":\"page_send\",\"data\":");
    vmb_q(&m, text); vmb_str(&m, "}}");
    mcp_send(&m);
    return true;
}
/* main runs on this thread, as in any program; the protocol is read on another */
static int vow_mcp_serve_loop(VowArena *a, const char *tools_json, const char *server, VowMcpCall call, void (*main_fn)(void)) {
    vow_out_fd = 2; vow_mcp_on = true;
    vow_app_arena = vow_arena_new(); vow_app_tools = ai_cs(tools_json); vow_app_fn = call; vow_app_main = main_fn;
    static VowMcpReader r; r.a = a; r.tools = tools_json; r.server = server; r.call = call;
    pthread_t t;
    if (pthread_create(&t, NULL, mcp_loop_reader, &r) != 0) { fprintf(stderr, "vow: no thread for the MCP reader\n"); return 1; }
    pthread_detach(t);
    main_fn();
    vow_flush();
    return 0;
}
#endif
#endif

#endif
