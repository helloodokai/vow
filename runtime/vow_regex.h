/* Regular expressions without backtracking: a Pike VM (a Thompson NFA that carries capture positions), so
 * matching takes time linear in the text for every pattern. A pattern or text from a user cannot hang the
 * program the way (a+)+$ does in backtracking engines.
 *
 * Syntax: literals, . (one character, UTF-8 aware, not \n), [abc] [a-z] [^...] (ASCII inside brackets),
 * \d \w \s \D \W \S, \b \B, ^ $ (start and end of the text), ( ) (?: ), |, * + ? {n} {n,} {n,m} and their
 * lazy forms *? +? ?? {n,m}?, (?i) at the start for case-insensitive ASCII. Escape any punctuation with \.
 * Leftmost match; alternatives and repeats prefer what Perl and Python would pick.
 * A bad pattern stops the program with what is wrong: patterns are code, and an example finds it at once.
 */
enum { RX_CHAR, RX_CLASS, RX_SPLIT, RX_JMP, RX_SAVE, RX_MATCH, RX_BOL, RX_EOL, RX_WORDB, RX_NWORDB };
typedef struct { uint8_t op, c; int x, y; } VowRxI;
typedef struct { VowRxI *code; int n, cap; uint8_t (*cls)[32]; int ncls, clscap; int ngroups; } VowRx;

enum { RN_CHAR, RN_SET, RN_NSET, RN_ANY, RN_CAT, RN_ALT, RN_REP, RN_GROUP, RN_BOL, RN_EOL, RN_WB, RN_NWB, RN_EMPTY };
typedef struct VowRxN { int kind; uint8_t c; uint8_t set[32]; bool multi; int min, max, group; bool greedy; struct VowRxN *a, *b; } VowRxN;
typedef struct { const uint8_t *p, *e; const char *err; bool icase; int groups; VowRxN **nodes; int nn, ncap, depth; } VowRxP;

#define VOW_RX_MAX_CODE 20000
#define VOW_RX_MAX_GROUPS 30

static VowRxN *vow_rxn(VowRxP *P, int kind) {
    if (P->nn == P->ncap) { P->ncap = P->ncap ? P->ncap * 2 : 64; P->nodes = (VowRxN **)realloc(P->nodes, sizeof(VowRxN *) * (size_t)P->ncap); }
    VowRxN *n = (VowRxN *)calloc(1, sizeof(VowRxN)); n->kind = kind; P->nodes[P->nn++] = n; return n;
}
static void vow_rx_set(uint8_t *set, int c) { set[c >> 3] |= (uint8_t)(1 << (c & 7)); }
static bool vow_rx_has(const uint8_t *set, int c) { return set[c >> 3] & (1 << (c & 7)); }
static void vow_rx_named(uint8_t *set, char k) {            /* \d \w \s, ASCII */
    for (int c = 0; c < 128; c++)
        if ((k == 'd' && c >= '0' && c <= '9') || (k == 'w' && (isalnum(c) || c == '_')) ||
            (k == 's' && (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'))) vow_rx_set(set, c);
}
static void vow_rx_fold(VowRxP *P, uint8_t *set) {
    if (!P->icase) return;
    for (int c = 'a'; c <= 'z'; c++) if (vow_rx_has(set, c) || vow_rx_has(set, c - 32)) { vow_rx_set(set, c); vow_rx_set(set, c - 32); }
}
static VowRxN *vow_rx_alt(VowRxP *P);
static VowRxN *vow_rx_atom(VowRxP *P) {
    uint8_t c = *P->p++;
    if (c == '(') {
        int g = -1;
        if (P->p + 1 < P->e && P->p[0] == '?' && P->p[1] == ':') P->p += 2;
        else if (P->p < P->e && P->p[0] == '?') { P->err = "only (?: ) and a leading (?i) are supported after ("; return NULL; }
        else { g = ++P->groups; if (g > VOW_RX_MAX_GROUPS) { P->err = "more than 30 groups"; return NULL; } }
        if (++P->depth > 100) { P->err = "( ) nested more than 100 deep"; return NULL; }
        VowRxN *in = vow_rx_alt(P); if (!in) return NULL;
        P->depth--;
        if (P->p >= P->e || *P->p != ')') { P->err = "a ( is never closed"; return NULL; }
        P->p++;
        VowRxN *n = vow_rxn(P, RN_GROUP); n->group = g; n->a = in; return n;
    }
    if (c == '[') {
        VowRxN *n = vow_rxn(P, RN_SET);
        if (P->p < P->e && *P->p == '^') { n->kind = RN_NSET; P->p++; }
        bool first = true, word = false;
        while (P->p < P->e && (*P->p != ']' || first)) {
            first = false;
            int lo = *P->p++;
            if (lo >= 128) { P->err = "only ASCII inside [ ]; write (é|è) for other characters"; return NULL; }
            if (lo == '\\') {
                if (P->p >= P->e) break;
                char k = (char)*P->p++;
                if (k == 'd' || k == 'w' || k == 's') { vow_rx_named(n->set, k); if (k == 'w') word = true; continue; }
                lo = k == 'n' ? '\n' : k == 't' ? '\t' : k == 'r' ? '\r' : (isalnum((unsigned char)k) ? -1 : k);
                if (lo < 0) { P->err = "unknown escape inside [ ]"; return NULL; }
            }
            if (P->p + 1 < P->e && P->p[0] == '-' && P->p[1] != ']') {
                int hi = P->p[1]; P->p += 2;
                if (hi == '\\' && P->p < P->e) hi = *P->p++;
                if (hi >= 128 || hi < lo) { P->err = "a bad range inside [ ]"; return NULL; }
                for (int k = lo; k <= hi; k++) vow_rx_set(n->set, k);
            } else vow_rx_set(n->set, lo);
        }
        if (P->p >= P->e) { P->err = "a [ is never closed"; return NULL; }
        P->p++; vow_rx_fold(P, n->set);
        n->multi = n->kind == RN_NSET ? !word : word;     /* [^a] takes é; [\\w] takes é; [^\\w] does not */
        return n;
    }
    if (c == '.') return vow_rxn(P, RN_ANY);
    if (c == '^') return vow_rxn(P, RN_BOL);
    if (c == '$') return vow_rxn(P, RN_EOL);
    if (c == '\\') {
        if (P->p >= P->e) { P->err = "the pattern ends with \\"; return NULL; }
        char k = (char)*P->p++;
        if (k == 'b') return vow_rxn(P, RN_WB);
        if (k == 'B') return vow_rxn(P, RN_NWB);
        if (k == 'd' || k == 'w' || k == 's' || k == 'D' || k == 'W' || k == 'S') {
            VowRxN *n = vow_rxn(P, isupper((unsigned char)k) ? RN_NSET : RN_SET);
            vow_rx_named(n->set, (char)tolower((unsigned char)k));
            n->multi = (k == 'w') || (k == 'D') || (k == 'S');    /* non-ASCII characters count as word characters */
            return n;
        }
        if (k == 'n') c = '\n'; else if (k == 't') c = '\t'; else if (k == 'r') c = '\r';
        else if (isalnum((unsigned char)k)) { P->err = "unknown escape (\\d \\w \\s \\b \\n \\t, or \\ before punctuation)"; return NULL; }
        else c = (uint8_t)k;
    } else if (c == '*' || c == '+' || c == '?' || c == '{') { P->err = "a repeat with nothing before it"; return NULL; }
    else if (c == ')') { P->err = "a ) with no ("; return NULL; }
    if (c >= 0xC0) {
        VowRxN *n = vow_rxn(P, RN_CHAR); n->c = c;
        while (P->p < P->e && (*P->p & 0xC0) == 0x80) {
            VowRxN *b = vow_rxn(P, RN_CHAR); b->c = *P->p++;
            VowRxN *cat = vow_rxn(P, RN_CAT); cat->a = n; cat->b = b; n = cat;
        }
        VowRxN *g = vow_rxn(P, RN_GROUP); g->group = -1; g->a = n; return g;
    }
    VowRxN *n = vow_rxn(P, RN_CHAR); n->c = c;
    if (P->icase && isalpha(c)) { n->kind = RN_SET; vow_rx_set(n->set, tolower(c)); vow_rx_set(n->set, toupper(c)); }
    return n;
}
static int vow_rx_num(VowRxP *P) {
    int v = -1;
    while (P->p < P->e && isdigit(*P->p)) { v = (v < 0 ? 0 : v) * 10 + (*P->p++ - '0'); if (v > 1000) v = 1001; }
    return v;
}
static VowRxN *vow_rx_repeat(VowRxP *P) {
    VowRxN *a = vow_rx_atom(P); if (!a) return NULL;
    int stacked = 0;
    while (P->p < P->e && (*P->p == '*' || *P->p == '+' || *P->p == '?' || *P->p == '{')) {
        if (++stacked > 2) { P->err = "repeats stacked on a repeat (like a**); write one, or group it: (a*)*"; return NULL; }
        int mn, mx; uint8_t q = *P->p++;
        if (q == '*') { mn = 0; mx = -1; } else if (q == '+') { mn = 1; mx = -1; } else if (q == '?') { mn = 0; mx = 1; }
        else {
            mn = vow_rx_num(P); mx = mn;
            if (P->p < P->e && *P->p == ',') { P->p++; mx = vow_rx_num(P); }
            if (mn < 0 || P->p >= P->e || *P->p != '}') { P->err = "a bad {n,m} repeat"; return NULL; }
            P->p++;
            if (mn > 1000 || mx > 1000 || (mx >= 0 && mx < mn)) { P->err = "a {n,m} repeat over 1000 or with m < n"; return NULL; }
        }
        if (a->kind == RN_BOL || a->kind == RN_EOL || a->kind == RN_WB || a->kind == RN_NWB) { P->err = "a repeat after ^, $ or \\b"; return NULL; }
        VowRxN *r = vow_rxn(P, RN_REP); r->a = a; r->min = mn; r->max = mx; r->greedy = true;
        if (P->p < P->e && *P->p == '?') { r->greedy = false; P->p++; }
        a = r;
    }
    return a;
}
static VowRxN *vow_rx_cat(VowRxP *P) {
    VowRxN *n = vow_rxn(P, RN_EMPTY);
    while (P->p < P->e && *P->p != '|' && *P->p != ')') {
        VowRxN *r = vow_rx_repeat(P); if (!r) return NULL;
        if (n->kind == RN_EMPTY) n = r;
        else { VowRxN *c = vow_rxn(P, RN_CAT); c->a = n; c->b = r; n = c; }
    }
    return n;
}
static VowRxN *vow_rx_alt(VowRxP *P) {
    VowRxN *n = vow_rx_cat(P); if (!n) return NULL;
    while (P->p < P->e && *P->p == '|') {
        P->p++;
        VowRxN *r = vow_rx_cat(P); if (!r) return NULL;
        VowRxN *a = vow_rxn(P, RN_ALT); a->a = n; a->b = r; n = a;
    }
    return n;
}

static int vow_rx_emit(VowRx *rx, uint8_t op, uint8_t c, int x, int y) {
    if (rx->n == rx->cap) { rx->cap = rx->cap ? rx->cap * 2 : 64; rx->code = (VowRxI *)realloc(rx->code, sizeof(VowRxI) * (size_t)rx->cap); }
    rx->code[rx->n] = (VowRxI){ op, c, x, y };
    return rx->n++;
}
static int vow_rx_class(VowRx *rx, const uint8_t *set) {
    for (int i = 0; i < rx->ncls; i++) if (memcmp(rx->cls[i], set, 32) == 0) return i;
    if (rx->ncls == rx->clscap) { rx->clscap = rx->clscap ? rx->clscap * 2 : 8; rx->cls = (uint8_t (*)[32])realloc(rx->cls, 32 * (size_t)rx->clscap); }
    memcpy(rx->cls[rx->ncls], set, 32); return rx->ncls++;
}
static void vow_rx_range(uint8_t *set, int lo, int hi) { for (int c = lo; c <= hi; c++) vow_rx_set(set, c); }
/* one character: a single byte from `one`, or (when multi) a whole multi-byte UTF-8 character */
static void vow_rx_char(VowRx *rx, const uint8_t *one, bool multi) {
    if (!multi) { vow_rx_emit(rx, RX_CLASS, 0, vow_rx_class(rx, one), 0); return; }
    uint8_t l2[32] = {0}, l3[32] = {0}, l4[32] = {0}, ct[32] = {0};
    vow_rx_range(l2, 0xC2, 0xDF); vow_rx_range(l3, 0xE0, 0xEF); vow_rx_range(l4, 0xF0, 0xF4); vow_rx_range(ct, 0x80, 0xBF);
    int k1 = vow_rx_class(rx, one), k2 = vow_rx_class(rx, l2), k3 = vow_rx_class(rx, l3), k4 = vow_rx_class(rx, l4), kc = vow_rx_class(rx, ct);
    int j[3]; int s1 = vow_rx_emit(rx, RX_SPLIT, 0, 0, 0);
    rx->code[s1].x = rx->n; vow_rx_emit(rx, RX_CLASS, 0, k1, 0); j[0] = vow_rx_emit(rx, RX_JMP, 0, 0, 0);
    rx->code[s1].y = rx->n; int s2 = vow_rx_emit(rx, RX_SPLIT, 0, 0, 0);
    rx->code[s2].x = rx->n; vow_rx_emit(rx, RX_CLASS, 0, k2, 0); vow_rx_emit(rx, RX_CLASS, 0, kc, 0); j[1] = vow_rx_emit(rx, RX_JMP, 0, 0, 0);
    rx->code[s2].y = rx->n; int s3 = vow_rx_emit(rx, RX_SPLIT, 0, 0, 0);
    rx->code[s3].x = rx->n; vow_rx_emit(rx, RX_CLASS, 0, k3, 0); vow_rx_emit(rx, RX_CLASS, 0, kc, 0); vow_rx_emit(rx, RX_CLASS, 0, kc, 0);
    j[2] = vow_rx_emit(rx, RX_JMP, 0, 0, 0);
    rx->code[s3].y = rx->n; vow_rx_emit(rx, RX_CLASS, 0, k4, 0);
    for (int i = 0; i < 3; i++) vow_rx_emit(rx, RX_CLASS, 0, kc, 0);
    for (int i = 0; i < 3; i++) rx->code[j[i]].x = rx->n;
}
/* one character not in an ASCII set: a byte outside it (stray bytes included), or, unless excluded, any multi-byte character */
static void vow_rx_other(VowRx *rx, const uint8_t *ascii_in, bool multi) {
    uint8_t one[32] = {0};
    for (int c = 0; c < 128; c++) if (!vow_rx_has(ascii_in, c)) vow_rx_set(one, c);
    vow_rx_range(one, 0x80, 0xC1); vow_rx_range(one, 0xF5, 0xFF);
    vow_rx_char(rx, one, multi);
}
static void vow_rx_gen(VowRx *rx, VowRxN *n) {
    if (rx->n > VOW_RX_MAX_CODE) return;
    switch (n->kind) {
    case RN_EMPTY: break;
    case RN_CHAR: vow_rx_emit(rx, RX_CHAR, n->c, 0, 0); break;
    case RN_SET: vow_rx_char(rx, n->set, n->multi); break;
    case RN_NSET: vow_rx_other(rx, n->set, n->multi); break;
    case RN_ANY: { uint8_t nl[32] = {0}; vow_rx_set(nl, '\n'); vow_rx_other(rx, nl, true); break; }
    case RN_BOL: vow_rx_emit(rx, RX_BOL, 0, 0, 0); break;
    case RN_EOL: vow_rx_emit(rx, RX_EOL, 0, 0, 0); break;
    case RN_WB: vow_rx_emit(rx, RX_WORDB, 0, 0, 0); break;
    case RN_NWB: vow_rx_emit(rx, RX_NWORDB, 0, 0, 0); break;
    case RN_CAT: {          /* a left-deep chain, one link per piece: walked in a loop, so a long pattern cannot overflow the stack */
        int k = 0;
        for (VowRxN *m = n; m->kind == RN_CAT; m = m->a) k++;
        VowRxN **piece = (VowRxN **)malloc(sizeof(VowRxN *) * (size_t)(k + 1));
        VowRxN *m = n;
        for (int i = k; i > 0; i--) { piece[i] = m->b; m = m->a; }
        piece[0] = m;
        for (int i = 0; i <= k; i++) vow_rx_gen(rx, piece[i]);
        free(piece);
        break;
    }
    case RN_GROUP:
        if (n->group >= 0) vow_rx_emit(rx, RX_SAVE, 0, 2 * n->group, 0);
        vow_rx_gen(rx, n->a);
        if (n->group >= 0) vow_rx_emit(rx, RX_SAVE, 0, 2 * n->group + 1, 0);
        break;
    case RN_ALT: {          /* a|b|c is a left-deep chain too: each choice but the last is split; then jmp to the end */
        int k = 0;
        for (VowRxN *m = n; m->kind == RN_ALT; m = m->a) k++;
        VowRxN **alt = (VowRxN **)malloc(sizeof(VowRxN *) * (size_t)(k + 1));
        int *jmp = (int *)malloc(sizeof(int) * (size_t)(k + 1));
        VowRxN *m = n;
        for (int i = k; i > 0; i--) { alt[i] = m->b; m = m->a; }
        alt[0] = m;
        for (int i = 0; i < k; i++) {
            int s = vow_rx_emit(rx, RX_SPLIT, 0, 0, 0);
            rx->code[s].x = rx->n; vow_rx_gen(rx, alt[i]);
            jmp[i] = vow_rx_emit(rx, RX_JMP, 0, 0, 0);
            rx->code[s].y = rx->n;
        }
        vow_rx_gen(rx, alt[k]);
        for (int i = 0; i < k; i++) rx->code[jmp[i]].x = rx->n;
        free(alt); free(jmp);
        break;
    }
    case RN_REP: {
        for (int i = 0; i < n->min; i++) vow_rx_gen(rx, n->a);
        if (n->max < 0) {                                 /* L: split body, out; body; jmp L */
            int s = vow_rx_emit(rx, RX_SPLIT, 0, 0, 0);
            int body = rx->n; vow_rx_gen(rx, n->a); vow_rx_emit(rx, RX_JMP, 0, s, 0);
            if (n->greedy) { rx->code[s].x = body; rx->code[s].y = rx->n; } else { rx->code[s].x = rx->n; rx->code[s].y = body; }
        } else {                                          /* up to max-min more, each optional */
            int fix[1001], nf = 0;
            for (int i = n->min; i < n->max && rx->n <= VOW_RX_MAX_CODE; i++) {
                int s = vow_rx_emit(rx, RX_SPLIT, 0, 0, 0); fix[nf++] = s;
                int body = rx->n; vow_rx_gen(rx, n->a);
                if (n->greedy) rx->code[s].x = body; else rx->code[s].y = body;
            }
            for (int i = 0; i < nf; i++) { if (n->greedy) rx->code[fix[i]].y = rx->n; else rx->code[fix[i]].x = rx->n; }
        }
        break;
    }
    }
}

/* the compiled pattern, or NULL with *err saying what is wrong */
static VowRx *vow_rx_build(VS_u8 pat, const char **err) {
    VowRxP P = { pat.ptr, pat.ptr + pat.len, NULL, false, 0, NULL, 0, 0, 0 };
    if (pat.len >= 4 && memcmp(pat.ptr, "(?i)", 4) == 0) { P.icase = true; P.p += 4; }
    VowRxN *root = vow_rx_alt(&P);
    if (root && P.p < P.e) P.err = "a ) with no (";
    VowRx *rx = (VowRx *)calloc(1, sizeof(VowRx));
    if (!P.err) {
        rx->ngroups = P.groups;
        vow_rx_emit(rx, RX_SAVE, 0, 0, 0); vow_rx_gen(rx, root); vow_rx_emit(rx, RX_SAVE, 0, 1, 0); vow_rx_emit(rx, RX_MATCH, 0, 0, 0);
        if (rx->n > VOW_RX_MAX_CODE) P.err = "the pattern is too large (use fewer or smaller {n,m} repeats)";
    }
    for (int i = 0; i < P.nn; i++) free(P.nodes[i]);
    free(P.nodes);
    *err = P.err;
    if (P.err) { free(rx->code); free(rx->cls); free(rx); return NULL; }
    return rx;
}
static VowRx *vow_rx_compile(VS_u8 pat, VOW_LOCP) {
    const char *err; VowRx *rx = vow_rx_build(pat, &err);
    if (!rx) {
        char m[400]; snprintf(m, sizeof m, "regex: %s in \"%.*s\" (check a pattern from outside with re_valid)", err,
                              (int)(pat.len > 200 ? 200 : pat.len), (const char *)pat.ptr);
        vow_panic(m, vf_, vl_);
    }
    return rx;
}
/* true if the pattern compiles: check one that comes from a user before using it */
static bool vow_re_valid(VS_u8 pat, VOW_LOCP) {
    (void)vf_; (void)vl_;
    const char *err; VowRx *rx = vow_rx_build(pat, &err);
    if (rx) { free(rx->code); free(rx->cls); free(rx); }
    return rx != NULL;
}
/* each thread keeps its own copy of the capture positions; a few patterns are kept compiled per thread */
#ifdef VOW_WASM
#define VOW_RX_TLS
#else
#define VOW_RX_TLS _Thread_local
#endif
static VOW_RX_TLS struct { uint8_t *pat; int64_t len; VowRx *rx; } vow_rx_cache[8];
static VOW_RX_TLS int vow_rx_next;
static VowRx *vow_rx_get(VS_u8 pat, VOW_LOCP) {
    for (int i = 0; i < 8; i++)
        if (vow_rx_cache[i].rx && vow_rx_cache[i].len == pat.len && memcmp(vow_rx_cache[i].pat, pat.ptr, (size_t)pat.len) == 0)
            return vow_rx_cache[i].rx;
    VowRx *rx = vow_rx_compile(pat, vf_, vl_);
    int k = vow_rx_next++ & 7;
    if (vow_rx_cache[k].rx) { free(vow_rx_cache[k].rx->code); free(vow_rx_cache[k].rx->cls); free(vow_rx_cache[k].rx); free(vow_rx_cache[k].pat); }
    vow_rx_cache[k].pat = (uint8_t *)malloc((size_t)pat.len + 1); memcpy(vow_rx_cache[k].pat, pat.ptr, (size_t)pat.len);
    vow_rx_cache[k].len = pat.len; vow_rx_cache[k].rx = rx;
    return rx;
}

typedef struct { int *pc; int64_t *cap; int n; int *mark; int gen; } VowRxList;
static bool vow_rx_word(const uint8_t *s, int64_t n, int64_t i) { return i >= 0 && i < n && (isalnum(s[i]) || s[i] == '_' || s[i] >= 0x80); }
static void vow_rx_add(VowRx *rx, VowRxList *L, int pc0, const int64_t *cap0, const uint8_t *s, int64_t n, int64_t sp,
                       int *stk, int64_t *scap, int nc) {
    int top = 0;
    stk[top] = pc0; memmove(scap, cap0, sizeof(int64_t) * (size_t)nc); top++;
    while (top) {
        top--;
        int pc = stk[top]; int64_t *c = scap + (size_t)top * (size_t)nc;
        if (L->mark[pc] == L->gen) continue;
        L->mark[pc] = L->gen;
        VowRxI *I = &rx->code[pc];
#define VOW_RX_PUSH(p) do { stk[top] = (p); memmove(scap + (size_t)top * (size_t)nc, c, sizeof(int64_t) * (size_t)nc); top++; } while (0)
        switch (I->op) {
        case RX_JMP: VOW_RX_PUSH(I->x); break;
        case RX_SPLIT: { int x = I->x, y = I->y; VOW_RX_PUSH(y); c = scap + (size_t)(top - 1) * (size_t)nc; VOW_RX_PUSH(x); break; }
        case RX_SAVE: { int k = I->x; VOW_RX_PUSH(pc + 1); scap[(size_t)(top - 1) * (size_t)nc + (size_t)k] = sp; break; }
        case RX_BOL: if (sp == 0) VOW_RX_PUSH(pc + 1); break;
        case RX_EOL: if (sp == n) VOW_RX_PUSH(pc + 1); break;
        case RX_WORDB: if (vow_rx_word(s, n, sp - 1) != vow_rx_word(s, n, sp)) VOW_RX_PUSH(pc + 1); break;
        case RX_NWORDB: if (vow_rx_word(s, n, sp - 1) == vow_rx_word(s, n, sp)) VOW_RX_PUSH(pc + 1); break;
        default:
            L->pc[L->n] = pc; memcpy(L->cap + (size_t)L->n * (size_t)nc, c, sizeof(int64_t) * (size_t)nc); L->n++;
        }
#undef VOW_RX_PUSH
    }
}
/* the leftmost match at or after start; caps gets 2*(groups+1) positions, -1 for a group that took no part */
static bool vow_rx_exec(VowRx *rx, const uint8_t *s, int64_t n, int64_t start, int64_t *out) {
    int nc = 2 * (rx->ngroups + 1), m = rx->n;
    VowRxList A = { (int *)malloc(sizeof(int) * (size_t)m), (int64_t *)malloc(sizeof(int64_t) * (size_t)m * (size_t)nc), 0,
                    (int *)calloc((size_t)m, sizeof(int)), 0 };
    VowRxList B = { (int *)malloc(sizeof(int) * (size_t)m), (int64_t *)malloc(sizeof(int64_t) * (size_t)m * (size_t)nc), 0,
                    (int *)calloc((size_t)m, sizeof(int)), 0 };
    int *stk = (int *)malloc(sizeof(int) * (size_t)(2 * m + 2));
    int64_t *scap = (int64_t *)malloc(sizeof(int64_t) * (size_t)(2 * m + 2) * (size_t)nc);
    int64_t *init = (int64_t *)malloc(sizeof(int64_t) * (size_t)nc);
    for (int i = 0; i < nc; i++) init[i] = -1;
    VowRxList *cl = &A, *nl = &B; int gen = 0; bool matched = false;
    cl->gen = ++gen; cl->n = 0;
    for (int64_t sp = start; ; sp++) {
        if (!matched) vow_rx_add(rx, cl, 0, init, s, n, sp, stk, scap, nc);
        nl->gen = ++gen; nl->n = 0;
        for (int i = 0; i < cl->n; i++) {
            VowRxI *I = &rx->code[cl->pc[i]]; int64_t *c = cl->cap + (size_t)i * (size_t)nc;
            if (I->op == RX_MATCH) { matched = true; memcpy(out, c, sizeof(int64_t) * (size_t)nc); break; }   /* lower-priority threads end here */
            if (sp < n && ((I->op == RX_CHAR && s[sp] == I->c) || (I->op == RX_CLASS && vow_rx_has(rx->cls[I->x], s[sp]))))
                vow_rx_add(rx, nl, cl->pc[i] + 1, c, s, n, sp + 1, stk, scap, nc);
        }
        VowRxList *t = cl; cl = nl; nl = t;
        if (sp >= n || (matched && cl->n == 0)) break;
    }
    free(A.pc); free(A.cap); free(A.mark); free(B.pc); free(B.cap); free(B.mark); free(stk); free(scap); free(init);
    return matched;
}

static VS_u8 vow_rx_slice(VS_u8 s, int64_t a, int64_t b) { VS_u8 r = { s.ptr + (a < 0 ? 0 : a), a < 0 ? 0 : b - a }; return r; }
static bool vow_re_test(VS_u8 text, VS_u8 pat, VOW_LOCP) {
    VowRx *rx = vow_rx_get(pat, vf_, vl_); int64_t cap[2 * (VOW_RX_MAX_GROUPS + 1)];
    return vow_rx_exec(rx, text.ptr, text.len, 0, cap);
}
static VS_u8 vow_re_find(VS_u8 text, VS_u8 pat, VOW_LOCP) {
    VowRx *rx = vow_rx_get(pat, vf_, vl_); int64_t cap[2 * (VOW_RX_MAX_GROUPS + 1)]; VS_u8 none = { (uint8_t *)"", 0 };
    return vow_rx_exec(rx, text.ptr, text.len, 0, cap) ? vow_rx_slice(text, cap[0], cap[1]) : none;
}
static VowList *vow_re_groups(VowArena *a, VS_u8 text, VS_u8 pat, VOW_LOCP) {
    VowRx *rx = vow_rx_get(pat, vf_, vl_); int64_t cap[2 * (VOW_RX_MAX_GROUPS + 1)];
    VowList *L = vow_list_new(a, vf_, vl_);
    if (vow_rx_exec(rx, text.ptr, text.len, 0, cap))
        for (int g = 0; g <= rx->ngroups; g++) { VS_u8 part = vow_rx_slice(text, cap[2 * g], cap[2 * g + 1]); vow_list_append(L, &part, 1, sizeof(VS_u8)); }
    return L;
}
/* the next search position after a match: past it, or one character on after an empty match */
static int64_t vow_rx_after(VS_u8 s, int64_t a, int64_t b) {
    if (b > a) return b;
    if (b >= s.len) return s.len + 1;
    int64_t k = b + 1; while (k < s.len && (s.ptr[k] & 0xC0) == 0x80) k++;
    return k;
}
static VowList *vow_re_find_all(VowArena *a, VS_u8 text, VS_u8 pat, VOW_LOCP) {
    VowRx *rx = vow_rx_get(pat, vf_, vl_); int64_t cap[2 * (VOW_RX_MAX_GROUPS + 1)];
    VowList *L = vow_list_new(a, vf_, vl_);
    for (int64_t at = 0; at <= text.len && vow_rx_exec(rx, text.ptr, text.len, at, cap); at = vow_rx_after(text, cap[0], cap[1])) {
        VS_u8 part = vow_rx_slice(text, cap[0], cap[1]); vow_list_append(L, &part, 1, sizeof(VS_u8));
    }
    return L;
}
static VowList *vow_re_split(VowArena *a, VS_u8 text, VS_u8 pat, VOW_LOCP) {
    VowRx *rx = vow_rx_get(pat, vf_, vl_); int64_t cap[2 * (VOW_RX_MAX_GROUPS + 1)];
    VowList *L = vow_list_new(a, vf_, vl_); int64_t last = 0;
    for (int64_t at = 0; at <= text.len && vow_rx_exec(rx, text.ptr, text.len, at, cap); at = vow_rx_after(text, cap[0], cap[1])) {
        if (cap[1] == cap[0] && (cap[0] == 0 || cap[0] == text.len)) continue;     /* an empty match at either end splits nothing */
        VS_u8 part = vow_rx_slice(text, last, cap[0]); vow_list_append(L, &part, 1, sizeof(VS_u8)); last = cap[1];
    }
    VS_u8 part = vow_rx_slice(text, last, text.len); vow_list_append(L, &part, 1, sizeof(VS_u8));
    return L;
}
typedef struct { char *p; size_t n, cap; } VowRxB;
static void vow_rxb(VowRxB *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2 + 64; b->p = (char *)realloc(b->p, b->cap); }
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
}
/* every match replaced by `with`, where $0 is the match, $1..$9 its groups and $$ a dollar sign */
static VS_u8 vow_re_replace(VowArena *a, VS_u8 text, VS_u8 pat, VS_u8 with, VOW_LOCP) {
    VowRx *rx = vow_rx_get(pat, vf_, vl_); int64_t cap[2 * (VOW_RX_MAX_GROUPS + 1)];
    VowRxB b = { NULL, 0, 0 }; int64_t last = 0;
    vow_rxb(&b, "", 0);
    for (int64_t at = 0; at <= text.len && vow_rx_exec(rx, text.ptr, text.len, at, cap); at = vow_rx_after(text, cap[0], cap[1])) {
        vow_rxb(&b, (const char *)text.ptr + last, (size_t)(cap[0] - last));
        for (int64_t i = 0; i < with.len; i++) {
            uint8_t c = with.ptr[i];
            if (c == '$' && i + 1 < with.len && with.ptr[i + 1] == '$') { vow_rxb(&b, "$", 1); i++; continue; }
            if (c == '$' && i + 1 < with.len && isdigit(with.ptr[i + 1])) {
                int g = with.ptr[++i] - '0';
                if (g > rx->ngroups) vow_panic("re_replace: $N names a group the pattern does not have", vf_, vl_);
                if (cap[2 * g] >= 0) vow_rxb(&b, (const char *)text.ptr + cap[2 * g], (size_t)(cap[2 * g + 1] - cap[2 * g]));
                continue;
            }
            vow_rxb(&b, (const char *)&c, 1);
        }
        last = cap[1];
    }
    vow_rxb(&b, (const char *)text.ptr + last, (size_t)(text.len - last));
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); if (b.n) memcpy(r.ptr, b.p, b.n); free(b.p);
    return r;
}
