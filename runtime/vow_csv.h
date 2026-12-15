/* CSV (RFC 4180): quoted fields, "" for a quote, commas and line breaks inside quotes, CRLF or LF rows,
 * a byte-order mark at the start ignored. Rows come back as the same JSON db_query returns, so the same
 * json_str / json_i64 / json_len code reads a database table and a spreadsheet export alike.
 * Every value is text in the JSON; json_i64 and json_f64 read numbers written as text.
 * Included by vow_std.h after vow_regex.h (it uses VowRxB).
 */
static void vow_csv_q(VowRxB *b, const uint8_t *s, size_t n) {
    vow_rxb(b, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i]; char e[8];
        if (c == '"') vow_rxb(b, "\\\"", 2); else if (c == '\\') vow_rxb(b, "\\\\", 2);
        else if (c == '\n') vow_rxb(b, "\\n", 2); else if (c == '\r') vow_rxb(b, "\\r", 2); else if (c == '\t') vow_rxb(b, "\\t", 2);
        else if (c < 0x20) { snprintf(e, sizeof e, "\\u%04x", c); vow_rxb(b, e, 6); }
        else vow_rxb(b, (const char *)&c, 1);
    }
    vow_rxb(b, "\"", 1);
}
/* the next field from s[*i]; unquotes into f. Returns 0 more fields on this row, 1 row ended, 2 text ended */
static int vow_csv_field(VS_u8 s, int64_t *i, VowRxB *f) {
    f->n = 0;
    int64_t k = *i;
    if (k < s.len && s.ptr[k] == '"') {
        k++;
        while (k < s.len) {
            if (s.ptr[k] == '"') {
                if (k + 1 < s.len && s.ptr[k + 1] == '"') { vow_rxb(f, "\"", 1); k += 2; continue; }
                k++; break;
            }
            vow_rxb(f, (const char *)s.ptr + k, 1); k++;
        }
        while (k < s.len && s.ptr[k] != ',' && s.ptr[k] != '\n' && s.ptr[k] != '\r') { vow_rxb(f, (const char *)s.ptr + k, 1); k++; }
    } else {
        int64_t st = k;
        while (k < s.len && s.ptr[k] != ',' && s.ptr[k] != '\n' && s.ptr[k] != '\r') k++;
        vow_rxb(f, (const char *)s.ptr + st, (size_t)(k - st));
    }
    if (k >= s.len) { *i = k; return 2; }
    if (s.ptr[k] == ',') { *i = k + 1; return 0; }
    if (s.ptr[k] == '\r') k++;
    if (k < s.len && s.ptr[k] == '\n') k++;
    *i = k;
    return k >= s.len ? 2 : 1;
}
static VS_u8 vow_csv_done(VowArena *a, VowRxB *b, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, (int64_t)b->n, vf_, vl_); if (b->n) memcpy(r.ptr, b->p, b->n); free(b->p); return r;
}
static int64_t vow_csv_start(VS_u8 s) { return s.len >= 3 && memcmp(s.ptr, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0; }
/* [["a","b"],["1","2"]]: every row, the header row included */
static VS_u8 vow_csv_rows(VowArena *a, VS_u8 s, VOW_LOCP) {
    VowRxB b = { NULL, 0, 0 }, f = { NULL, 0, 0 };
    int64_t i = vow_csv_start(s); bool firstrow = true;
    vow_rxb(&b, "[", 1);
    while (i < s.len) {
        if (s.ptr[i] == '\n' || s.ptr[i] == '\r') { i++; continue; }       /* blank lines are not rows */
        vow_rxb(&b, firstrow ? "[" : ",[", firstrow ? 1 : 2); firstrow = false;
        for (bool first = true; ; first = false) {
            int end = vow_csv_field(s, &i, &f);
            if (!first) vow_rxb(&b, ",", 1);
            vow_csv_q(&b, (const uint8_t *)f.p, f.n);
            if (end) break;
        }
        vow_rxb(&b, "]", 1);
    }
    vow_rxb(&b, "]", 1); free(f.p);
    return vow_csv_done(a, &b, vf_, vl_);
}
/* [{"name":"a","qty":"1"}, ...]: the first row names the fields; a short row's missing fields are "" */
static VS_u8 vow_csv_parse(VowArena *a, VS_u8 s, VOW_LOCP) {
    VowRxB b = { NULL, 0, 0 }, f = { NULL, 0, 0 }, head = { NULL, 0, 0 };
    int64_t i = vow_csv_start(s); int nh = 0; size_t *ho = NULL, *hl = NULL;
    while (i < s.len && (s.ptr[i] == '\n' || s.ptr[i] == '\r')) i++;
    for (int end = 0; i < s.len && !end; ) {                              /* header names, quoted for JSON once */
        end = vow_csv_field(s, &i, &f);
        ho = (size_t *)realloc(ho, sizeof(size_t) * (size_t)(nh + 1)); hl = (size_t *)realloc(hl, sizeof(size_t) * (size_t)(nh + 1));
        ho[nh] = head.n; vow_csv_q(&head, (const uint8_t *)f.p, f.n); hl[nh] = head.n - ho[nh]; nh++;
    }
    vow_rxb(&b, "[", 1); bool firstrow = true;
    while (i < s.len) {
        if (s.ptr[i] == '\n' || s.ptr[i] == '\r') { i++; continue; }
        vow_rxb(&b, firstrow ? "{" : ",{", firstrow ? 1 : 2); firstrow = false;
        int k = 0, end = 0;
        while (!end) {
            end = vow_csv_field(s, &i, &f);
            if (k < nh) {
                if (k) vow_rxb(&b, ",", 1);
                vow_rxb(&b, head.p + ho[k], hl[k]); vow_rxb(&b, ":", 1); vow_csv_q(&b, (const uint8_t *)f.p, f.n);
            }
            k++;
        }
        for (; k < nh; k++) { if (k) vow_rxb(&b, ",", 1); vow_rxb(&b, head.p + ho[k], hl[k]); vow_rxb(&b, ":\"\"", 3); }
        vow_rxb(&b, "}", 1);
    }
    vow_rxb(&b, "]", 1); free(f.p); free(head.p); free(ho); free(hl);
    return vow_csv_done(a, &b, vf_, vl_);
}
/* one CSV line (no line break) from fields: quoted only when a field needs it */
static VS_u8 vow_csv_line(VowArena *a, VowList *fields, VOW_LOCP) {
    VowRxB b = { NULL, 0, 0 }; VS_u8 *fs = (VS_u8 *)fields->ptr;
    vow_rxb(&b, "", 0);
    for (int64_t i = 0; i < fields->len; i++) {
        if (i) vow_rxb(&b, ",", 1);
        bool q = false;
        for (int64_t k = 0; k < fs[i].len && !q; k++) { uint8_t c = fs[i].ptr[k]; q = c == ',' || c == '"' || c == '\n' || c == '\r'; }
        if (q || (fs[i].len && (fs[i].ptr[0] == ' ' || fs[i].ptr[fs[i].len - 1] == ' '))) {
            vow_rxb(&b, "\"", 1);
            for (int64_t k = 0; k < fs[i].len; k++) { if (fs[i].ptr[k] == '"') vow_rxb(&b, "\"", 1); vow_rxb(&b, (const char *)fs[i].ptr + k, 1); }
            vow_rxb(&b, "\"", 1);
        } else vow_rxb(&b, (const char *)fs[i].ptr, (size_t)fs[i].len);
    }
    return vow_csv_done(a, &b, vf_, vl_);
}
