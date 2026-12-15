/* Structured logging: log_info(f"order placed id={id} total={t}") writes one line to stderr.
 * Words shaped key=value (or key="two words") become fields; the other words are the message.
 * Piped or redirected, each line is a JSON object: {"time":"...","level":"info","msg":"order placed","id":42,...}
 * On a terminal it is readable text. VOW_LOG_LEVEL=debug|info|warn|error picks the lowest level written
 * (default info); VOW_LOG_FORMAT=json|text overrides the choice of format. Control characters are escaped
 * in both, so text from outside cannot forge a log line. */
#ifndef VOW_LOG_H
#define VOW_LOG_H

enum { VOW_LOG_DEBUG, VOW_LOG_INFO, VOW_LOG_WARN, VOW_LOG_ERROR };
static const char *const vow_log_names[] = { "debug", "info", "warn", "error" };
static int vow_log_min = -1, vow_log_json = -1;

static void vow_log_setup(void) {
    if (vow_log_min >= 0) return;
    const char *l = getenv("VOW_LOG_LEVEL"), *f = getenv("VOW_LOG_FORMAT");
    vow_log_min = VOW_LOG_INFO;
    for (int i = 0; l && i < 4; i++) if (!strcmp(l, vow_log_names[i])) vow_log_min = i;
#if defined(VOW_WASM)
    vow_log_json = f && !strcmp(f, "json");
#elif defined(_WIN32)
    vow_log_json = f ? !strcmp(f, "json") : !_isatty(_fileno(stderr));
#else
    vow_log_json = f ? !strcmp(f, "json") : !isatty(2);
#endif
}
/* text with control characters escaped: JSON escapes, or \n-style escapes for the terminal */
static void vow_log_esc(VowRxB *o, const uint8_t *p, size_t n, bool json) {
    for (size_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (c == '\n') vow_rxb(o, "\\n", 2);
        else if (c == '\r') vow_rxb(o, "\\r", 2);
        else if (c == '\t') vow_rxb(o, "\\t", 2);
        else if (json && (c == '"' || c == '\\')) { char e[2] = { '\\', (char)c }; vow_rxb(o, e, 2); }
        else if (c < 0x20 || c == 0x7f) { char e[8]; snprintf(e, sizeof e, json ? "\\u%04x" : "\\x%02x", c); vow_rxb(o, e, strlen(e)); }
        else vow_rxb(o, (const char *)&c, 1);
    }
}
static bool vow_log_is_number(const uint8_t *p, size_t n) {
    size_t i = 0, digits = 0; bool dot = false;
    if (i < n && p[i] == '-') i++;
    if (i < n && p[i] == '0' && i + 1 < n && p[i + 1] != '.') return false;   /* 007 stays text */
    for (; i < n; i++) {
        if (p[i] >= '0' && p[i] <= '9') digits++;
        else if (p[i] == '.' && !dot && digits) dot = true;
        else return false;
    }
    return digits > 0 && p[n - 1] != '.' && digits <= 15;
}
static size_t vow_log_key_len(const uint8_t *p, size_t n) {   /* length of "key" in "key=...", or 0 */
    size_t i = 0;
    if (!n || !(isalpha(p[0]) || p[0] == '_')) return 0;
    while (i < n && (isalnum(p[i]) || p[i] == '_' || p[i] == '.' || p[i] == '-')) i++;
    return i < n && p[i] == '=' && i <= 64 ? i : 0;
}
/* one word: runs of non-space bytes and "quoted runs" (with \" and \\ inside), quotes removed; returns its end */
static size_t vow_log_word(const uint8_t *p, size_t n, size_t i, VowRxB *out) {
    while (i < n && p[i] != ' ') {
        if (p[i] == '"') {
            for (i++; i < n && p[i] != '"'; i++) {
                if (p[i] == '\\' && i + 1 < n && (p[i + 1] == '"' || p[i + 1] == '\\')) i++;
                vow_rxb(out, (const char *)p + i, 1);
            }
            if (i < n) i++;
        } else vow_rxb(out, (const char *)p + i++, 1);
    }
    return i;
}
/* a text value inside a log_* f-string, quoted so that whatever it holds stays one value of one field */
static void vow_sb_logq(VowSB *b, VS_u8 v) {
    vow_sb_add(b, (const uint8_t *)"\"", 1);
    for (int64_t i = 0; i < v.len; i++) {
        if (v.ptr[i] == '"' || v.ptr[i] == '\\') vow_sb_add(b, (const uint8_t *)"\\", 1);
        vow_sb_add(b, v.ptr + i, 1);
    }
    vow_sb_add(b, (const uint8_t *)"\"", 1);
}
static void vow_log(int level, VS_u8 text, VOW_LOCP) {
    (void)vf_; (void)vl_;
    vow_log_setup();
    if (level < vow_log_min) return;
    const uint8_t *p = text.ptr; size_t n = (size_t)text.len, i = 0;
    VowRxB msg = { 0 }, fields = { 0 }, w = { 0 };
    while (i < n) {
        while (i < n && p[i] == ' ') i++;
        if (i >= n) break;
        size_t k = vow_log_key_len(p + i, n - i);
        w.n = 0;
        if (k) {
            const uint8_t *key = p + i;
            i = vow_log_word(p, n, i + k + 1, &w);
            const uint8_t *v = (const uint8_t *)w.p; size_t vn = w.n;
            if (!v) v = (const uint8_t *)"";
            if (vow_log_json) {
                vow_rxb(&fields, ",\"", 2); vow_log_esc(&fields, key, k, true); vow_rxb(&fields, "\":", 2);
                bool lit = vow_log_is_number(v, vn) || (vn == 4 && !memcmp(v, "true", 4)) || (vn == 5 && !memcmp(v, "false", 5));
                if (!lit) vow_rxb(&fields, "\"", 1);
                vow_log_esc(&fields, v, vn, true);
                if (!lit) vow_rxb(&fields, "\"", 1);
            } else {
                bool sp = vn == 0 || memchr(v, ' ', vn) || memchr(v, '"', vn) || memchr(v, '=', vn);
                vow_rxb(&fields, " ", 1); vow_log_esc(&fields, key, k, false); vow_rxb(&fields, "=", 1);
                if (sp) vow_rxb(&fields, "\"", 1);
                vow_log_esc(&fields, v, vn, sp);   /* inside quotes, a quote is escaped too */
                if (sp) vow_rxb(&fields, "\"", 1);
            }
        } else {
            i = vow_log_word(p, n, i, &w);
            if (msg.n) vow_rxb(&msg, " ", 1);
            vow_log_esc(&msg, (const uint8_t *)(w.p ? w.p : ""), w.n, vow_log_json);
        }
    }
    free(w.p);
    char when[32] = "";
#ifndef VOW_WASM
    struct timespec ts; timespec_get(&ts, TIME_UTC);
    int64_t t = (int64_t)ts.tv_sec, days = t >= 0 ? t / 86400 : (t - 86399) / 86400, s = t - days * 86400;
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;   /* civil from days */
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9, y = yoe + era * 400 + (m <= 2);
    if (vow_log_json)
        snprintf(when, sizeof when, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", (int)y, (int)m, (int)d,
                 (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), (int)(ts.tv_nsec / 1000000));
    else snprintf(when, sizeof when, "%02d:%02d:%02d ", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
#endif
    vow_flush();
    if (vow_log_json)
        fprintf(stderr, "{\"time\":\"%s\",\"level\":\"%s\",\"msg\":\"%.*s\"%.*s}\n", when, vow_log_names[level],
                (int)msg.n, msg.p ? msg.p : "", (int)fields.n, fields.p ? fields.p : "");
    else
        fprintf(stderr, "%s%-5s %.*s%.*s\n", when, vow_log_names[level], (int)msg.n, msg.p ? msg.p : "",
                (int)fields.n - (msg.n ? 0 : 1) < 0 ? 0 : (int)fields.n - (msg.n ? 0 : 1), fields.p ? fields.p + (msg.n ? 0 : 1) : "");
    fflush(stderr);
    free(msg.p); free(fields.p);
}
static void vow_log_debug(VS_u8 t, VOW_LOCP) { vow_log(VOW_LOG_DEBUG, t, vf_, vl_); }
static void vow_log_info(VS_u8 t, VOW_LOCP) { vow_log(VOW_LOG_INFO, t, vf_, vl_); }
static void vow_log_warn(VS_u8 t, VOW_LOCP) { vow_log(VOW_LOG_WARN, t, vf_, vl_); }
static void vow_log_error(VS_u8 t, VOW_LOCP) { vow_log(VOW_LOG_ERROR, t, vf_, vl_); }
#endif
