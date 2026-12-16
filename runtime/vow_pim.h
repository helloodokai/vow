/* vow_pim.h - calendar events, reminders and contacts.

   Two kinds of store, one API. On macOS and iOS, with no folder set, the system's own Calendar, Reminders and
   Contacts (vow_pim_apple.m; the system asks the person first). Everywhere, a folder of standard files: .ics for
   events and to-dos, .vcf for contacts, one item per file or many (the layout vdirsyncer, khal and khard use, and
   what calendar and contact exports give). VOW_CALENDAR_DIR, VOW_REMINDERS_DIR (default: the calendar folder) and
   VOW_CONTACTS_DIR name the folders; one level of subfolders is read too (one per calendar), and new items are
   written to the folder itself. Times are UTC, as now_utc writes them; a time in a named zone is read in this
   computer's own zone. A repeating event is listed by its first time only.

   Reads give a JSON array ([] when nothing can be read, and why on stderr); writes give the new item's id, or ""
   or false and why on stderr. Every change goes through VOW_CONFIRM and VOW_AUDIT, like the desktop's actions;
   the audit names what changed (a title, a name) and never an email address, a phone number or notes. */
#ifndef VOW_PIM_H
#define VOW_PIM_H
#ifndef VOW_WASM
#include <dirent.h>
#include <sys/stat.h>

#define VOW_PIM_MAX 2000           /* items in one answer */
#define VOW_PIM_FILES 20000        /* files looked at in one folder */
#define VOW_PIM_FILE_MAX (1 << 20) /* bytes in one file */

#ifdef VOW_PIM_APPLE               /* vow_pim_apple.m: malloc'd JSON or id; NULL and *err (malloc'd) on failure */
char *vow_apple_events(int64_t from, int64_t to, char **err);
char *vow_apple_event_add(const char *title, int64_t start, int64_t end, bool all_day, const char *notes, char **err);
char *vow_apple_reminders(bool done, char **err);
char *vow_apple_reminder_add(const char *title, int64_t due, bool has_due, bool date_only, const char *notes, char **err);
char *vow_apple_reminder_done(const char *id, char **err);
char *vow_apple_contacts(const char *query, char **err);
char *vow_apple_contact_add(const char *name, const char *email, const char *phone, char **err);
#endif

static const char *vow_pim_dir(const char *which) {
    const char *d = getenv(which);
    if ((!d || !*d) && !strcmp(which, "VOW_REMINDERS_DIR")) d = getenv("VOW_CALENDAR_DIR");
    return d && *d ? d : NULL;
}
static VS_u8 vow_pim_out(VowArena *a, const char *s, size_t n, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_); if (n) memcpy(r.ptr, s, n); return r;
}
static void vow_pim_say(const char *fn, const char *why) { vow_flush(); fprintf(stderr, "%s: %s\n", fn, why); }

/* ---------- reading .ics and .vcf: unfold, then one property per line ---------- */
typedef struct { char *name, *params, *value; } VowProp;
typedef struct { char *buf; VowProp *p; size_t n; } VowProps;
static void vow_props_free(VowProps *ps) { free(ps->buf); free(ps->p); ps->buf = NULL; ps->p = NULL; ps->n = 0; }
static bool vow_props_read(const char *path, VowProps *ps) {
    memset(ps, 0, sizeof *ps);
    FILE *f = fopen(path, "rb"); if (!f) return false;
    char *raw = (char *)malloc(VOW_PIM_FILE_MAX + 1); if (!raw) { fclose(f); return false; }
    size_t n = fread(raw, 1, VOW_PIM_FILE_MAX + 1, f); fclose(f);
    if (n > VOW_PIM_FILE_MAX) { free(raw); return false; }
    char *u = (char *)malloc(n + 1); size_t k = 0;
    if (!u) { free(raw); return false; }
    for (size_t i = 0; i < n; i++) {                      /* a line break followed by a space or tab continues the line */
        if (raw[i] == '\r' && i + 1 < n && raw[i + 1] == '\n') continue;
        if (raw[i] == '\n' && i + 1 < n && (raw[i + 1] == ' ' || raw[i + 1] == '\t')) { i++; continue; }
        if (raw[i] == '\r') { u[k++] = '\n'; continue; }
        u[k++] = raw[i] ? raw[i] : ' ';
    }
    u[k] = 0; free(raw);
    size_t lines = 1; for (size_t i = 0; i < k; i++) lines += u[i] == '\n';
    ps->p = (VowProp *)calloc(lines, sizeof(VowProp)); ps->buf = u;
    if (!ps->p) { vow_props_free(ps); return false; }
    for (char *line = u; line && *line; ) {
        char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        char *colon = NULL; bool q = false;
        for (char *c = line; *c; c++) { if (*c == '"') q = !q; else if (*c == ':' && !q) { colon = c; break; } }
        if (colon) {
            *colon = 0;
            char *semi = strchr(line, ';'); if (semi) *semi = 0;
            for (char *c = line; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
            char *dot = strrchr(line, '.');                   /* vCard groups: "item1.EMAIL" */
            ps->p[ps->n].name = dot ? dot + 1 : line; ps->p[ps->n].params = semi ? semi + 1 : (char *)"";
            ps->p[ps->n].value = colon + 1; ps->n++;
        }
        line = nl ? nl + 1 : NULL;
    }
    return true;
}
/* a text value with its escapes undone, into b */
static void vow_ical_text(VowMB *b, const char *v) {
    for (; *v; v++) {
        if (*v == '\\' && v[1]) { v++; vmb_put(b, *v == 'n' || *v == 'N' ? "\n" : v, 1); }
        else vmb_put(b, v, 1);
    }
}
static void vow_pim_qt(VowMB *b, const char *v) {
    VowMB t = {0}; vow_ical_text(&t, v ? v : ""); VS_u8 s = { (uint8_t *)(t.p ? t.p : ""), (int64_t)t.n }; vmb_q(b, s); free(t.p);
}
static void vow_pim_qs(VowMB *b, const char *v) { VS_u8 s = { (uint8_t *)v, (int64_t)strlen(v) }; vmb_q(b, s); }

/* DTSTART and friends: "20261224" (a date), "20261224T090000Z" (UTC), or "20261224T090000" (this computer's zone) */
static bool vow_ical_time(const char *params, const char *v, int64_t *secs, bool *date_only) {
    int y, mo, d, h = 0, mi = 0, se = 0; size_t n = strlen(v);
    if (n < 8 || sscanf(v, "%4d%2d%2d", &y, &mo, &d) != 3 || mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    *date_only = n == 8 || (strstr(params, "VALUE=DATE") != NULL && !strstr(params, "DATE-TIME"));
    if (!*date_only) { if (n < 15 || v[8] != 'T' || sscanf(v + 9, "%2d%2d%2d", &h, &mi, &se) != 3) return false; }
    if (*date_only || v[n - 1] == 'Z') { *secs = vow_days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se; return true; }
    struct tm t; memset(&t, 0, sizeof t);
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = h; t.tm_min = mi; t.tm_sec = se; t.tm_isdst = -1;
    time_t at = mktime(&t); if (at == (time_t)-1) return false;
    *secs = (int64_t)at; return true;
}
static int64_t vow_ical_duration(const char *v) {      /* "PT1H30M", "P1D", "P2W" */
    int64_t s = 0, num = 0; bool neg = *v == '-';
    for (; *v; v++) {
        if (*v >= '0' && *v <= '9') { num = num * 10 + (*v - '0'); continue; }
        int64_t unit = *v == 'W' ? 604800 : *v == 'D' ? 86400 : *v == 'H' ? 3600 : *v == 'M' ? 60 : *v == 'S' ? 1 : 0;
        s += num * unit; num = 0;
    }
    return neg ? -s : s;
}

/* each .ics or .vcf file in dir and one level of subfolders: fn(path, folder name ("" at the top), ctx) */
typedef void (*VowPimEach)(const char *path, const char *folder, void *ctx);
static void vow_pim_walk(const char *dir, const char *ext, VowPimEach fn, void *ctx) {
    int seen = 0;
    char path[4096];
    for (int pass = 0; pass < 2; pass++) {
        DIR *dd = opendir(dir); if (!dd) return;
        struct dirent *e;
        while ((e = readdir(dd)) && seen < VOW_PIM_FILES) {
            if (e->d_name[0] == '.') continue;
            snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
            struct stat st; if (stat(path, &st) != 0) continue;
            size_t l = strlen(e->d_name), el = strlen(ext);
            bool file = S_ISREG(st.st_mode) && l > el && !strcmp(e->d_name + l - el, ext);
            if (pass == 0 && file) { seen++; fn(path, "", ctx); }
            if (pass == 1 && S_ISDIR(st.st_mode)) {
                DIR *sd = opendir(path); if (!sd) continue;
                char sub[4096]; struct dirent *f;
                while ((f = readdir(sd)) && seen < VOW_PIM_FILES) {
                    size_t fl = strlen(f->d_name);
                    if (f->d_name[0] == '.' || fl <= el || strcmp(f->d_name + fl - el, ext)) continue;
                    snprintf(sub, sizeof sub, "%s/%s", path, f->d_name);
                    struct stat ss; if (stat(sub, &ss) != 0 || !S_ISREG(ss.st_mode)) continue;
                    seen++; fn(sub, e->d_name, ctx);
                }
                closedir(sd);
            }
        }
        closedir(dd);
    }
}

/* ---------- events and to-dos from a folder ---------- */
typedef struct { int64_t key; int seq; VowMB json; } VowCalItem;
typedef struct { VowCalItem *items; int count, cap; int64_t from, to; bool todo, done; } VowCalScan;
/* one item's JSON, filed under its start (events) or when it is due (to-dos) */
static VowMB *vow_cal_item(VowCalScan *sc, int64_t key) {
    if (sc->count == sc->cap) {
        int cap = sc->cap ? sc->cap * 2 : 64;
        VowCalItem *n = (VowCalItem *)realloc(sc->items, (size_t)cap * sizeof *n);
        if (!n) return NULL;
        sc->items = n; sc->cap = cap;
    }
    VowCalItem *it = &sc->items[sc->count]; memset(it, 0, sizeof *it);
    it->key = key; it->seq = sc->count++;
    return &it->json;
}
static int vow_cal_cmp(const void *a, const void *b) {
    const VowCalItem *x = (const VowCalItem *)a, *y = (const VowCalItem *)b;
    return x->key != y->key ? (x->key < y->key ? -1 : 1) : x->seq - y->seq;
}
static VowMB vow_cal_join(VowCalScan *sc) {
    qsort(sc->items, (size_t)sc->count, sizeof *sc->items, vow_cal_cmp);
    VowMB out = {0}; vmb_str(&out, "[");
    for (int i = 0; i < sc->count; i++) { if (i) vmb_str(&out, ","); vmb_put(&out, sc->items[i].json.p, sc->items[i].json.n); free(sc->items[i].json.p); }
    vmb_str(&out, "]"); free(sc->items);
    return out;
}
static void vow_cal_file(const char *path, const char *folder, void *ctx) {
    VowCalScan *sc = (VowCalScan *)ctx;
    VowProps ps; if (!vow_props_read(path, &ps)) return;
    const char *want = sc->todo ? "VTODO" : "VEVENT";
    for (size_t i = 0; i < ps.n && sc->count < VOW_PIM_MAX; i++) {
        if (strcmp(ps.p[i].name, "BEGIN") || strcmp(ps.p[i].value, want)) continue;
        const char *uid = "", *sum = "", *loc = "", *desc = "", *status = "";
        int64_t start = 0, end = 0, dur = -1, due = 0; bool has_start = false, has_end = false, has_due = false;
        bool sd = false, ed = false, dd = false, repeats = false, completed = false; int depth = 0;
        size_t j = i + 1;
        for (; j < ps.n; j++) {
            VowProp *p = &ps.p[j];
            if (!strcmp(p->name, "BEGIN")) { depth++; continue; }                 /* an alarm inside: not ours */
            if (!strcmp(p->name, "END")) { if (depth) { depth--; continue; } break; }
            if (depth) continue;
            if (!strcmp(p->name, "UID")) uid = p->value;
            else if (!strcmp(p->name, "SUMMARY")) sum = p->value;
            else if (!strcmp(p->name, "LOCATION")) loc = p->value;
            else if (!strcmp(p->name, "DESCRIPTION")) desc = p->value;
            else if (!strcmp(p->name, "STATUS")) status = p->value;
            else if (!strcmp(p->name, "COMPLETED")) completed = true;
            else if (!strcmp(p->name, "RRULE") || !strcmp(p->name, "RDATE")) repeats = true;
            else if (!strcmp(p->name, "DTSTART")) has_start = vow_ical_time(p->params, p->value, &start, &sd);
            else if (!strcmp(p->name, "DTEND")) has_end = vow_ical_time(p->params, p->value, &end, &ed);
            else if (!strcmp(p->name, "DUE")) has_due = vow_ical_time(p->params, p->value, &due, &dd);
            else if (!strcmp(p->name, "DURATION")) dur = vow_ical_duration(p->value);
        }
        i = j;
        if (!*uid) continue;
        char t1[24], t2[24];
        if (sc->todo) {
            bool done = completed || !strcmp(status, "COMPLETED");
            if (done && !sc->done) continue;
            VowMB *o = vow_cal_item(sc, has_due ? due : INT64_MAX); if (!o) break;      /* soonest due first, undated last */
            vmb_str(o, "{\"id\":"); vow_pim_qs(o, uid);
            vmb_str(o, ",\"title\":"); vow_pim_qt(o, sum);
            if (has_due) vow_civil_text(due, dd, t1); else t1[0] = 0;
            vmb_str(o, ",\"due\":"); vow_pim_qs(o, t1);
            vmb_str(o, done ? ",\"done\":true" : ",\"done\":false");
            vmb_str(o, ",\"notes\":"); vow_pim_qt(o, desc);
            vmb_str(o, ",\"list\":"); vow_pim_qs(o, folder);
            vmb_str(o, "}");
            continue;
        }
        if (!has_start) continue;
        if (!has_end) end = dur >= 0 ? start + dur : start + (sd ? 86400 : 0);
        if (!(start < sc->to && (end > sc->from || (end == start && start >= sc->from)))) continue;
        VowMB *o = vow_cal_item(sc, start); if (!o) break;
        vow_civil_text(start, sd, t1); vow_civil_text(sd ? end - 86400 : end, sd, t2);
        vmb_str(o, "{\"id\":"); vow_pim_qs(o, uid);
        vmb_str(o, ",\"title\":"); vow_pim_qt(o, sum);
        vmb_str(o, ",\"start\":"); vow_pim_qs(o, t1);
        vmb_str(o, ",\"end\":"); vow_pim_qs(o, t2);
        vmb_str(o, sd ? ",\"all_day\":true" : ",\"all_day\":false");
        vmb_str(o, ",\"location\":"); vow_pim_qt(o, loc);
        vmb_str(o, ",\"notes\":"); vow_pim_qt(o, desc);
        vmb_str(o, ",\"calendar\":"); vow_pim_qs(o, folder);
        vmb_str(o, repeats ? ",\"repeats\":true}" : ",\"repeats\":false}");
    }
    vow_props_free(&ps);
}

/* ---------- contacts from a folder ---------- */
typedef struct { VowMB out; int count; const char *q; } VowCardScan;
static bool vow_ci_has(const char *hay, size_t hn, const char *needle) {
    size_t nn = strlen(needle); if (!nn) return true;
    for (size_t i = 0; i + nn <= hn; i++) {
        size_t k = 0;
        while (k < nn) { char a = hay[i + k], b = needle[k]; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) break; k++; }
        if (k == nn) return true;
    }
    return false;
}
static void vow_card_file(const char *path, const char *folder, void *ctx) {
    (void)folder;
    VowCardScan *sc = (VowCardScan *)ctx;
    VowProps ps; if (!vow_props_read(path, &ps)) return;
    for (size_t i = 0; i < ps.n && sc->count < VOW_PIM_MAX; i++) {
        if (strcmp(ps.p[i].name, "BEGIN") || strcmp(ps.p[i].value, "VCARD")) continue;
        const char *uid = "", *fn = "", *n = "", *org = "";
        VowMB emails = {0}, phones = {0}, all = {0}; int ne = 0, np = 0;
        size_t j = i + 1;
        for (; j < ps.n && strcmp(ps.p[j].name, "END"); j++) {
            VowProp *p = &ps.p[j];
            if (!strcmp(p->name, "UID")) uid = p->value;
            else if (!strcmp(p->name, "FN")) fn = p->value;
            else if (!strcmp(p->name, "N")) n = p->value;
            else if (!strcmp(p->name, "ORG")) org = p->value;
            else if (!strcmp(p->name, "EMAIL")) { if (ne++) vmb_str(&emails, ","); vow_pim_qt(&emails, p->value); }
            else if (!strcmp(p->name, "TEL")) { if (np++) vmb_str(&phones, ","); vow_pim_qt(&phones, p->value); }
            else continue;
            vmb_str(&all, p->value); vmb_str(&all, "\n");
        }
        i = j;
        VowMB name = {0};
        if (*fn) vow_ical_text(&name, fn);
        else {                                                /* N: family;given;middle;prefix;suffix */
            VowMB t = {0}; vow_ical_text(&t, n); vmb_put(&t, "", 1);
            char *semi = strchr(t.p, ';'); if (semi) *semi = 0;
            char *given = semi ? semi + 1 : (char *)""; char *s2 = strchr(given, ';'); if (s2) *s2 = 0;
            vmb_str(&name, given); if (*given && *t.p) vmb_str(&name, " "); vmb_str(&name, t.p);
            free(t.p);
        }
        if (*uid && vow_ci_has(all.p ? all.p : "", all.n, sc->q)) {
            if (sc->count++) vmb_str(&sc->out, ",");
            vmb_str(&sc->out, "{\"id\":"); vow_pim_qs(&sc->out, uid);
            VS_u8 nm = { (uint8_t *)(name.p ? name.p : ""), (int64_t)name.n };
            vmb_str(&sc->out, ",\"name\":"); vmb_q(&sc->out, nm);
            vmb_str(&sc->out, ",\"emails\":["); if (emails.n) vmb_put(&sc->out, emails.p, emails.n);
            vmb_str(&sc->out, "],\"phones\":["); if (phones.n) vmb_put(&sc->out, phones.p, phones.n);
            vmb_str(&sc->out, "],\"org\":"); vow_pim_qt(&sc->out, org);
            vmb_str(&sc->out, "}");
        }
        free(name.p); free(emails.p); free(phones.p); free(all.p);
    }
    vow_props_free(&ps);
}

/* ---------- writing: one new file per item, written whole and then renamed into place ---------- */
static void vow_ical_put(VowMB *b, const char *name, const char *value, bool text) {
    VowMB line = {0}; vmb_str(&line, name); vmb_str(&line, ":");
    for (const char *v = value; *v; v++) {
        if (text && (*v == '\\' || *v == ';' || *v == ',')) { vmb_put(&line, "\\", 1); vmb_put(&line, v, 1); }
        else if (*v == '\n') vmb_str(&line, text ? "\\n" : " ");
        else if (*v == '\r') continue;
        else vmb_put(&line, v, 1);
    }
    size_t at = 0, first = 75;                              /* fold at 75 bytes, never inside a UTF-8 character */
    while (line.n - at > first) {
        size_t cut = at + first;
        while (cut > at + 1 && ((uint8_t)line.p[cut] & 0xC0) == 0x80) cut--;
        vmb_put(b, line.p + at, cut - at); vmb_str(b, "\r\n ");
        at = cut; first = 74;
    }
    vmb_put(b, line.p + at, line.n - at); vmb_str(b, "\r\n");
    free(line.p);
}
static void vow_pim_uid(char out[40]) {
    uint8_t r[16]; vow_os_random(r, sizeof r, "pim", 0);
    for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", r[i]);
    strcpy(out + 32, "@vow");
}
static void vow_ical_stamp(char out[20]) {
    char t[24]; vow_civil_text((int64_t)time(NULL), false, t);  /* "2026-12-16 18:05" -> "20261216T180500Z" */
    snprintf(out, 20, "%.4s%.2s%.2sT%.2s%.2s00Z", t, t + 5, t + 8, t + 11, t + 14);
}
static void vow_ical_when(int64_t secs, bool date_only, char out[20]) {
    char t[24]; vow_civil_text(secs, date_only, t);
    if (date_only) snprintf(out, 20, "%.4s%.2s%.2s", t, t + 5, t + 8);
    else snprintf(out, 20, "%.4s%.2s%.2sT%.2s%.2s00Z", t, t + 5, t + 8, t + 11, t + 14);
}
static bool vow_pim_write(const char *dir, const char *uid, const char *ext, VowMB *body, char *why, size_t wn) {
    char tmp[4096], fin[4096], name[48];
    snprintf(name, sizeof name, "%.32s", uid);
    snprintf(tmp, sizeof tmp, "%s/.%s.tmp", dir, name); snprintf(fin, sizeof fin, "%s/%s%s", dir, name, ext);
    FILE *f = fopen(tmp, "wb");
    if (!f) { snprintf(why, wn, "cannot write in %s", dir); return false; }
    bool ok = fwrite(body->p, 1, body->n, f) == body->n; ok = fclose(f) == 0 && ok;
#ifdef _WIN32
    ok = ok && MoveFileExA(tmp, fin, MOVEFILE_REPLACE_EXISTING);
#else
    ok = ok && rename(tmp, fin) == 0;
#endif
    if (!ok) { remove(tmp); snprintf(why, wn, "cannot write in %s", dir); }
    return ok;
}

/* ---------- checks shared by both stores ---------- */
static void vow_pim_text_ok(VS_u8 s, int64_t max, const char *fn, const char *what, bool line_only, VOW_LOCP) {
    char m[200];
    if (s.len > max) { snprintf(m, sizeof m, "%s: the %s is over %lld bytes", fn, what, (long long)max); vow_panic(m, vf_, vl_); }
    for (int64_t i = 0; i < s.len; i++)
        if (s.ptr[i] == 0 || (line_only && (s.ptr[i] == '\n' || s.ptr[i] == '\r'))) {
            snprintf(m, sizeof m, "%s: the %s has a %s", fn, what, s.ptr[i] ? "line break" : "zero byte"); vow_panic(m, vf_, vl_);
        }
}
static int64_t vow_pim_time(VS_u8 t, bool *date_only, const char *fn, VOW_LOCP) {
    int64_t s;
    if (!vow_utc_parse(t, date_only, &s)) {
        char m[200]; snprintf(m, sizeof m, "%s: give times as \"YYYY-MM-DD HH:MM\" (UTC, like now_utc()) or a date \"YYYY-MM-DD\"", fn);
        vow_panic(m, vf_, vl_);
    }
    return s;
}
static VS_u8 vow_pim_none(VowArena *a, const char *fn, const char *env, VOW_LOCP) {
    char m[300];
    snprintf(m, sizeof m, "no store: set %s to a folder of %s files", env, strcmp(env, "VOW_CONTACTS_DIR") ? ".ics" : ".vcf");
    vow_pim_say(fn, m); vow_dt_audit(fn, "", "failed");
    return vow_pim_out(a, "[]", 2, vf_, vl_);
}
#ifdef VOW_PIM_APPLE
static VS_u8 vow_pim_apple_list(VowArena *a, const char *fn, char *got, char *err, VOW_LOCP) {
    if (!got) { vow_pim_say(fn, err ? err : "failed"); free(err); vow_dt_audit(fn, "", "failed"); return vow_pim_out(a, "[]", 2, vf_, vl_); }
    vow_dt_audit(fn, "", "ok");
    VS_u8 r = vow_pim_out(a, got, strlen(got), vf_, vl_); free(got); return r;
}
#endif

/* ---------- the library functions ---------- */
static VS_u8 vow_calendar_events(VowArena *a, VS_u8 from, VS_u8 to, VOW_LOCP) {
    bool d1, d2; int64_t f = vow_pim_time(from, &d1, "calendar_events", vf_, vl_), t = vow_pim_time(to, &d2, "calendar_events", vf_, vl_);
    if (t < f) vow_panic("calendar_events: the end is before the start", vf_, vl_);
    const char *dir = vow_pim_dir("VOW_CALENDAR_DIR");
#ifdef VOW_PIM_APPLE
    if (!dir) { char *err = NULL; char *got = vow_apple_events(f, t, &err); return vow_pim_apple_list(a, "calendar_events", got, err, vf_, vl_); }
#endif
    if (!dir) return vow_pim_none(a, "calendar_events", "VOW_CALENDAR_DIR", vf_, vl_);
    VowCalScan sc; memset(&sc, 0, sizeof sc); sc.from = f; sc.to = t;
    vow_pim_walk(dir, ".ics", vow_cal_file, &sc);
    char n[32]; snprintf(n, sizeof n, "%d events", sc.count); vow_dt_audit("calendar_events", n, "ok");
    VowMB out = vow_cal_join(&sc);
    VS_u8 r = vow_pim_out(a, out.p, out.n, vf_, vl_); free(out.p); return r;
}

/* calendar_add(title, start, end, notes): dates alone make an all-day event (end the last day) */
static VS_u8 vow_calendar_add(VowArena *a, VS_u8 title, VS_u8 start, VS_u8 end, VS_u8 notes, VOW_LOCP) {
    if (title.len < 1) vow_panic("calendar_add: the title is empty", vf_, vl_);
    vow_pim_text_ok(title, 1024, "calendar_add", "title", true, vf_, vl_);
    vow_pim_text_ok(notes, 65536, "calendar_add", "notes", false, vf_, vl_);
    bool d1, d2; int64_t s = vow_pim_time(start, &d1, "calendar_add", vf_, vl_), e = vow_pim_time(end, &d2, "calendar_add", vf_, vl_);
    if (d1 != d2) vow_panic("calendar_add: give both start and end as dates (all day) or both as times", vf_, vl_);
    if (e < s) vow_panic("calendar_add: the end is before the start", vf_, vl_);
    char *t = vow_dt_cstr(title), *nt = vow_dt_cstr(notes), detail[1200], id[48] = "", why[300] = "";
    char st[24]; vow_civil_text(s, d1, st); snprintf(detail, sizeof detail, "%s %s", st, t);
    const char *dir = vow_pim_dir("VOW_CALENDAR_DIR");
    bool ok = false;
    if (vow_dt_allow("calendar_add", detail)) {
#ifdef VOW_PIM_APPLE
        if (!dir) {
            char *err = NULL, *got = vow_apple_event_add(t, s, e, d1, nt, &err);
            if (got) { snprintf(id, sizeof id, "%s", got); ok = true; free(got); } else { snprintf(why, sizeof why, "%s", err ? err : "failed"); free(err); }
        } else
#endif
        if (!dir) snprintf(why, sizeof why, "no store: set VOW_CALENDAR_DIR to a folder of .ics files");
        else {
            char uid[40], stamp[20], w1[20], w2[20]; vow_pim_uid(uid); vow_ical_stamp(stamp);
            vow_ical_when(s, d1, w1); vow_ical_when(d1 ? e + 86400 : e, d1, w2);
            VowMB b = {0};
            vmb_str(&b, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//vow//EN\r\nBEGIN:VEVENT\r\n");
            vow_ical_put(&b, "UID", uid, false); vow_ical_put(&b, "DTSTAMP", stamp, false);
            vow_ical_put(&b, d1 ? "DTSTART;VALUE=DATE" : "DTSTART", w1, false);
            vow_ical_put(&b, d1 ? "DTEND;VALUE=DATE" : "DTEND", w2, false);
            vow_ical_put(&b, "SUMMARY", t, true);
            if (*nt) vow_ical_put(&b, "DESCRIPTION", nt, true);
            vmb_str(&b, "END:VEVENT\r\nEND:VCALENDAR\r\n");
            ok = vow_pim_write(dir, uid, ".ics", &b, why, sizeof why);
            if (ok) snprintf(id, sizeof id, "%s", uid);
            free(b.p);
        }
        if (!ok) vow_pim_say("calendar_add", why);
        vow_dt_done("calendar_add", detail, ok);
    }
    free(t); free(nt);
    return vow_pim_out(a, id, strlen(id), vf_, vl_);
}

static VS_u8 vow_reminders(VowArena *a, bool done, VOW_LOCP) {
    const char *dir = vow_pim_dir("VOW_REMINDERS_DIR");
#ifdef VOW_PIM_APPLE
    if (!dir) { char *err = NULL; char *got = vow_apple_reminders(done, &err); return vow_pim_apple_list(a, "reminders", got, err, vf_, vl_); }
#endif
    if (!dir) return vow_pim_none(a, "reminders", "VOW_REMINDERS_DIR", vf_, vl_);
    VowCalScan sc; memset(&sc, 0, sizeof sc); sc.todo = true; sc.done = done;
    vow_pim_walk(dir, ".ics", vow_cal_file, &sc);
    char n[32]; snprintf(n, sizeof n, "%d reminders", sc.count); vow_dt_audit("reminders", n, "ok");
    VowMB out = vow_cal_join(&sc);
    VS_u8 r = vow_pim_out(a, out.p, out.n, vf_, vl_); free(out.p); return r;
}

/* reminder_add(title, due, notes): due "" for none, a date, or a time */
static VS_u8 vow_reminder_add(VowArena *a, VS_u8 title, VS_u8 due, VS_u8 notes, VOW_LOCP) {
    if (title.len < 1) vow_panic("reminder_add: the title is empty", vf_, vl_);
    vow_pim_text_ok(title, 1024, "reminder_add", "title", true, vf_, vl_);
    vow_pim_text_ok(notes, 65536, "reminder_add", "notes", false, vf_, vl_);
    bool dd = false; int64_t d = 0; bool has_due = due.len > 0;
    if (has_due) d = vow_pim_time(due, &dd, "reminder_add", vf_, vl_);
    char *t = vow_dt_cstr(title), *nt = vow_dt_cstr(notes), id[48] = "", why[300] = "";
    const char *dir = vow_pim_dir("VOW_REMINDERS_DIR");
    bool ok = false;
    if (vow_dt_allow("reminder_add", t)) {
#ifdef VOW_PIM_APPLE
        if (!dir) {
            char *err = NULL, *got = vow_apple_reminder_add(t, d, has_due, dd, nt, &err);
            if (got) { snprintf(id, sizeof id, "%s", got); ok = true; free(got); } else { snprintf(why, sizeof why, "%s", err ? err : "failed"); free(err); }
        } else
#endif
        if (!dir) snprintf(why, sizeof why, "no store: set VOW_REMINDERS_DIR (or VOW_CALENDAR_DIR) to a folder of .ics files");
        else {
            char uid[40], stamp[20], w[20]; vow_pim_uid(uid); vow_ical_stamp(stamp);
            VowMB b = {0};
            vmb_str(&b, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//vow//EN\r\nBEGIN:VTODO\r\n");
            vow_ical_put(&b, "UID", uid, false); vow_ical_put(&b, "DTSTAMP", stamp, false);
            vow_ical_put(&b, "SUMMARY", t, true);
            if (has_due) { vow_ical_when(d, dd, w); vow_ical_put(&b, dd ? "DUE;VALUE=DATE" : "DUE", w, false); }
            if (*nt) vow_ical_put(&b, "DESCRIPTION", nt, true);
            vmb_str(&b, "STATUS:NEEDS-ACTION\r\nEND:VTODO\r\nEND:VCALENDAR\r\n");
            ok = vow_pim_write(dir, uid, ".ics", &b, why, sizeof why);
            if (ok) snprintf(id, sizeof id, "%s", uid);
            free(b.p);
        }
        if (!ok) vow_pim_say("reminder_add", why);
        vow_dt_done("reminder_add", t, ok);
    }
    free(t); free(nt);
    return vow_pim_out(a, id, strlen(id), vf_, vl_);
}

/* reminder_done(id): marks it done; the file is rewritten with STATUS:COMPLETED, everything else kept */
typedef struct { const char *id; char path[4096]; bool found; } VowFind;
static void vow_find_todo(const char *path, const char *folder, void *ctx) {
    (void)folder;
    VowFind *fd = (VowFind *)ctx; if (fd->found) return;
    VowProps ps; if (!vow_props_read(path, &ps)) return;
    bool in = false;
    for (size_t i = 0; i < ps.n; i++) {
        if (!strcmp(ps.p[i].name, "BEGIN") && !strcmp(ps.p[i].value, "VTODO")) in = true;
        else if (!strcmp(ps.p[i].name, "END") && !strcmp(ps.p[i].value, "VTODO")) in = false;
        else if (in && !strcmp(ps.p[i].name, "UID") && !strcmp(ps.p[i].value, fd->id)) { fd->found = true; snprintf(fd->path, sizeof fd->path, "%s", path); break; }
    }
    vow_props_free(&ps);
}
static bool vow_todo_mark_done(VowFind *fd, char *why, size_t wn) {
    VowProps ps; if (!vow_props_read(fd->path, &ps)) { snprintf(why, wn, "cannot read it"); return false; }
    VowMB b = {0}; bool in = false, mine = false; char stamp[20]; vow_ical_stamp(stamp);
    for (size_t i = 0; i < ps.n; i++) {
        VowProp *p = &ps.p[i];
        bool begin = !strcmp(p->name, "BEGIN") && !strcmp(p->value, "VTODO"), end = !strcmp(p->name, "END") && !strcmp(p->value, "VTODO");
        if (begin) {
            in = true; mine = false;
            for (size_t j = i + 1; j < ps.n && !(!strcmp(ps.p[j].name, "END") && !strcmp(ps.p[j].value, "VTODO")); j++)
                if (!strcmp(ps.p[j].name, "UID") && !strcmp(ps.p[j].value, fd->id)) mine = true;
        }
        if (end && mine) { vmb_str(&b, "STATUS:COMPLETED\r\n"); vow_ical_put(&b, "COMPLETED", stamp, false); vmb_str(&b, "PERCENT-COMPLETE:100\r\n"); }
        if (end) in = false;
        if (in && mine && (!strcmp(p->name, "STATUS") || !strcmp(p->name, "COMPLETED") || !strcmp(p->name, "PERCENT-COMPLETE"))) continue;
        VowMB nm = {0}; vmb_str(&nm, p->name); if (*p->params) { vmb_str(&nm, ";"); vmb_str(&nm, p->params); } vmb_put(&nm, "", 1);
        vow_ical_put(&b, nm.p, p->value, false); free(nm.p);
    }
    vow_props_free(&ps);
    /* write beside it, then replace it */
    char tmp[4200]; snprintf(tmp, sizeof tmp, "%s.vowtmp", fd->path);
    FILE *f = fopen(tmp, "wb"); bool ok = f && fwrite(b.p, 1, b.n, f) == b.n; if (f) ok = fclose(f) == 0 && ok;
#ifdef _WIN32
    ok = ok && MoveFileExA(tmp, fd->path, MOVEFILE_REPLACE_EXISTING);
#else
    ok = ok && rename(tmp, fd->path) == 0;
#endif
    if (!ok) { remove(tmp); snprintf(why, wn, "cannot write it"); }
    free(b.p);
    return ok;
}
static bool vow_reminder_done(VS_u8 id, VOW_LOCP) {
    if (id.len < 1) vow_panic("reminder_done: the id is empty", vf_, vl_);
    vow_pim_text_ok(id, 1024, "reminder_done", "id", true, vf_, vl_);
    char *i = vow_dt_cstr(id), why[300] = "";
    const char *dir = vow_pim_dir("VOW_REMINDERS_DIR");
    bool ok = false;
    if (vow_dt_allow("reminder_done", i)) {
#ifdef VOW_PIM_APPLE
        if (!dir) { char *err = NULL, *got = vow_apple_reminder_done(i, &err); ok = got != NULL; if (!ok) snprintf(why, sizeof why, "%s", err ? err : "failed"); free(got); free(err); } else
#endif
        if (!dir) snprintf(why, sizeof why, "no store: set VOW_REMINDERS_DIR (or VOW_CALENDAR_DIR) to a folder of .ics files");
        else {
            VowFind fd; memset(&fd, 0, sizeof fd); fd.id = i;
            vow_pim_walk(dir, ".ics", vow_find_todo, &fd);
            if (!fd.found) snprintf(why, sizeof why, "no reminder has that id");
            else ok = vow_todo_mark_done(&fd, why, sizeof why);
        }
        if (!ok) vow_pim_say("reminder_done", why);
        vow_dt_done("reminder_done", i, ok);
    }
    free(i);
    return ok;
}

/* contacts_find(query): contacts whose name, email address, phone number or company has query in it ("" all) */
static VS_u8 vow_contacts_find(VowArena *a, VS_u8 query, VOW_LOCP) {
    vow_pim_text_ok(query, 256, "contacts_find", "query", true, vf_, vl_);
    char *q = vow_dt_cstr(query);
    const char *dir = vow_pim_dir("VOW_CONTACTS_DIR");
    VS_u8 r;
#ifdef VOW_PIM_APPLE
    if (!dir) { char *err = NULL; char *got = vow_apple_contacts(q, &err); free(q); return vow_pim_apple_list(a, "contacts_find", got, err, vf_, vl_); }
#endif
    if (!dir) { free(q); return vow_pim_none(a, "contacts_find", "VOW_CONTACTS_DIR", vf_, vl_); }
    VowCardScan sc; memset(&sc, 0, sizeof sc); sc.q = q;
    vmb_str(&sc.out, "["); vow_pim_walk(dir, ".vcf", vow_card_file, &sc); vmb_str(&sc.out, "]");
    char n[32]; snprintf(n, sizeof n, "%d contacts", sc.count); vow_dt_audit("contacts_find", n, "ok");
    r = vow_pim_out(a, sc.out.p, sc.out.n, vf_, vl_); free(sc.out.p); free(q);
    return r;
}

/* contact_add(name, email, phone): email and phone may be "" */
static VS_u8 vow_contact_add(VowArena *a, VS_u8 name, VS_u8 email, VS_u8 phone, VOW_LOCP) {
    if (name.len < 1) vow_panic("contact_add: the name is empty", vf_, vl_);
    vow_pim_text_ok(name, 512, "contact_add", "name", true, vf_, vl_);
    vow_pim_text_ok(email, 256, "contact_add", "email address", true, vf_, vl_);
    vow_pim_text_ok(phone, 64, "contact_add", "phone number", true, vf_, vl_);
    if (email.len && !memchr(email.ptr, '@', (size_t)email.len)) vow_panic("contact_add: the email address has no @", vf_, vl_);
    char *nm = vow_dt_cstr(name), *em = vow_dt_cstr(email), *ph = vow_dt_cstr(phone), id[200] = "", why[300] = "";
    const char *dir = vow_pim_dir("VOW_CONTACTS_DIR");
    bool ok = false;
    if (vow_dt_allow("contact_add", nm)) {
#ifdef VOW_PIM_APPLE
        if (!dir) {
            char *err = NULL, *got = vow_apple_contact_add(nm, em, ph, &err);
            if (got) { snprintf(id, sizeof id, "%s", got); ok = true; free(got); } else { snprintf(why, sizeof why, "%s", err ? err : "failed"); free(err); }
        } else
#endif
        if (!dir) snprintf(why, sizeof why, "no store: set VOW_CONTACTS_DIR to a folder of .vcf files");
        else {
            char uid[40]; vow_pim_uid(uid);
            /* N: the last word is the family name */
            const char *sp = strrchr(nm, ' ');
            VowMB n = {0};
            if (sp) { vmb_str(&n, sp + 1); vmb_str(&n, ";"); vmb_put(&n, nm, (size_t)(sp - nm)); } else vmb_str(&n, nm);
            vmb_str(&n, ";;;"); vmb_put(&n, "", 1);
            VowMB b = {0};
            vmb_str(&b, "BEGIN:VCARD\r\nVERSION:3.0\r\nPRODID:-//vow//EN\r\n");
            vow_ical_put(&b, "UID", uid, false); vow_ical_put(&b, "FN", nm, true); vow_ical_put(&b, "N", n.p, false);
            if (*em) vow_ical_put(&b, "EMAIL;TYPE=INTERNET", em, true);
            if (*ph) vow_ical_put(&b, "TEL", ph, true);
            vmb_str(&b, "END:VCARD\r\n");
            ok = vow_pim_write(dir, uid, ".vcf", &b, why, sizeof why);
            if (ok) snprintf(id, sizeof id, "%s", uid);
            free(b.p); free(n.p);
        }
        if (!ok) vow_pim_say("contact_add", why);
        vow_dt_done("contact_add", nm, ok);
    }
    free(nm); free(em); free(ph);
    return vow_pim_out(a, id, strlen(id), vf_, vl_);
}
#endif
#endif
