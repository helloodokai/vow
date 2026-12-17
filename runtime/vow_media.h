/* vow_media.h - where this device is (Location) and the person's photos (Photos), both read-only.

   location() gives a Place: ok, lat, lon and meters (how far off it may be). VOW_LOCATION="lat,lon[,meters]" fixes
   the answer, for tests and machines with no location service.
     macOS and iOS: CoreLocation (runtime/vow_media_apple.m)   Windows: System.Device, through PowerShell
     Linux: GeoClue's where-am-i
   photos(limit) lists the newest photos, newest first, as JSON: [{"id", "name", "taken"}]; photo_data(id) gives one
   photo's bytes. Only ids that photos() can give are read, so Photos can't be used to read other files.
     macOS and iOS: the Photos library, through PhotoKit (photo_data gives a JPEG)
     Windows and Linux: image files in the Pictures folder (Windows' known folder; on Linux XDG_PICTURES_DIR,
     ~/.config/user-dirs.dirs or ~/Pictures), by the time they were last changed
   Every call is logged under VOW_AUDIT. */
#ifndef VOW_MEDIA_H
#define VOW_MEDIA_H
#if defined(VOW_MEDIA) && !defined(VOW_WASM)

#define VOW_PHOTO_MAX ((int64_t)64 << 20)
#ifdef _WIN32
#include <shlobj.h>
#include <knownfolders.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

static void vow_md_q(VowDtBuf *b, const char *s) {                    /* s as a JSON string */
    vow_dt_put(b, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char e[8];
        if (*p == '"' || *p == '\\') { e[0] = '\\'; e[1] = (char)*p; vow_dt_put(b, e, 2); }
        else if (*p < 0x20) { snprintf(e, sizeof e, "\\u%04x", *p); vow_dt_put(b, e, 6); }
        else vow_dt_put(b, p, 1);
    }
    vow_dt_put(b, "\"", 1);
}
static VS_u8 vow_md_out(VowArena *a, const char *p, size_t n, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_);
    if (n) memcpy(r.ptr, p, n);
    return r;
}

/* ---------- where this device is ---------- */
#if defined(__APPLE__)
bool vow_media_where(double *lat, double *lon, double *meters, char *why);
bool vow_media_photos(int limit, VowDtBuf *json, char *why);
bool vow_media_photo(const char *id, VowDtBuf *bytes, char *why);
static bool vow_md_where(double *lat, double *lon, double *m, char *why) { return vow_media_where(lat, lon, m, why); }
#elif defined(_WIN32)
static bool vow_md_where(double *lat, double *lon, double *m, char *why) {
    static const char s[] =
        "$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'; try { Add-Type -AssemblyName System.Device; "
        "$w = New-Object System.Device.Location.GeoCoordinateWatcher; [void]$w.TryStart($false, [TimeSpan]::FromSeconds(15)); "
        "$end = (Get-Date).AddSeconds(15); while ($w.Position.Location.IsUnknown -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 200 }; "
        "$c = $w.Position.Location; if ($c.IsUnknown) { throw ('no location (Windows location is ' + $w.Permission + ', ' + $w.Status + ')') }; "
        "[Console]::Out.Write(('{0} {1} {2}' -f $c.Latitude.ToString([Globalization.CultureInfo]::InvariantCulture), "
        "$c.Longitude.ToString([Globalization.CultureInfo]::InvariantCulture), $c.HorizontalAccuracy.ToString([Globalization.CultureInfo]::InvariantCulture))) } "
        "catch { [Console]::Out.Write('ERR:' + $_.Exception.Message); exit 2 }";
    VowDtBuf out = {0};
    bool ok = vow_dt_ps_ok(vow_dt_ps(s, NULL, NULL, &out, 60000), &out, "Windows gave no location", why);
    if (ok && (!out.p || sscanf(out.p, "%lf %lf %lf", lat, lon, m) != 3)) { snprintf(why, 300, "Windows gave no location"); ok = false; }
    free(out.p);
    return ok;
}
#else
static bool vow_md_where(double *lat, double *lon, double *m, char *why) {
    const char *demo = "/usr/libexec/geoclue-2.0/demos/where-am-i";
    if (access(demo, X_OK) != 0) { snprintf(why, 300, "needs GeoClue to find this device (sudo apt install geoclue-2-demo)"); return false; }
    const char *a[] = { demo, "-t", "20", NULL };
    VowDtBuf out = {0};
    int rc = vow_dt_run(a, NULL, 0, &out, 30000, false);
    bool got = false;
    if (out.p) {
        vow_dt_put(&out, "", 0);
        const char *la = strstr(out.p, "Latitude:"), *lo = strstr(out.p, "Longitude:"), *ac = strstr(out.p, "Accuracy:");
        got = la && lo && ac && sscanf(la + 9, "%lf", lat) == 1 && sscanf(lo + 10, "%lf", lon) == 1 && sscanf(ac + 9, "%lf", m) == 1;
    }
    free(out.p);
    if (!got) snprintf(why, 300, "GeoClue found no location (where-am-i ended with %d; is location turned on?)", rc);
    return got;
}
#endif

static S_Place vow_loc_here(VOW_LOCP) {
    (void)vf_; (void)vl_;
    S_Place p = { false, 0, 0, 0 };
    char why[300] = ""; const char *fixed = getenv("VOW_LOCATION");
    if (fixed && *fixed) {
        double la, lo, m = 0;
        int n = sscanf(fixed, "%lf,%lf,%lf", &la, &lo, &m);
        if (n >= 2 && la >= -90 && la <= 90 && lo >= -180 && lo <= 180 && m >= 0) { p.ok = true; p.lat = la; p.lon = lo; p.meters = m; }
        else snprintf(why, 300, "VOW_LOCATION is not lat,lon or lat,lon,meters");
    } else {
        double la = 0, lo = 0, m = 0;
        if (vow_md_where(&la, &lo, &m, why)) { p.ok = true; p.lat = la; p.lon = lo; p.meters = m; }
    }
    if (!p.ok) { vow_flush(); fprintf(stderr, "location: %s\n", why); }
    vow_dt_done("location", "", p.ok);
    return p;
}

/* ---------- photos ---------- */
#if !defined(__APPLE__)
typedef struct { char *path; int64_t when; } VowPic;
static int vow_pic_cmp(const void *a, const void *b) {
    int64_t x = ((const VowPic *)a)->when, y = ((const VowPic *)b)->when;
    return x < y ? 1 : x > y ? -1 : strcmp(((const VowPic *)a)->path, ((const VowPic *)b)->path);
}
static bool vow_pic_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    static const char *const ok[] = { ".jpg", ".jpeg", ".png", ".heic", ".heif", ".gif", ".webp", ".tif", ".tiff", ".bmp" };
    for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) if (strcasecmp(dot, ok[i]) == 0) return true;
    return false;
}
/* the Pictures folder, or "" */
static void vow_pic_dir(char *out, size_t n) {
    out[0] = 0;
#ifdef _WIN32
    PWSTR w = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Pictures, 0, NULL, &w)) && w) {
        if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL)) out[0] = 0;
        for (char *q = out; *q; q++) if (*q == '\\') *q = '/';
    }
    CoTaskMemFree(w);
#else
    const char *x = getenv("XDG_PICTURES_DIR"), *home = getenv("HOME"), *cfg = getenv("XDG_CONFIG_HOME");
    if (x && *x) { snprintf(out, n, "%s", x); return; }
    if (!home || !*home) return;
    char f[1024]; snprintf(f, sizeof f, "%s/user-dirs.dirs", cfg && *cfg ? cfg : "");
    if (!(cfg && *cfg)) snprintf(f, sizeof f, "%s/.config/user-dirs.dirs", home);
    FILE *fh = fopen(f, "r"); char line[1100];
    while (fh && fgets(line, sizeof line, fh)) {
        if (strncmp(line, "XDG_PICTURES_DIR=\"", 18)) continue;
        char *v = line + 18, *e = strchr(v, '"'); if (!e) break; *e = 0;
        if (!strncmp(v, "$HOME", 5)) snprintf(out, n, "%s%s", home, v + 5); else snprintf(out, n, "%s", v);
        break;
    }
    if (fh) fclose(fh);
    if (!out[0]) snprintf(out, n, "%s/Pictures", home);
#endif
}
/* image files under dir, at most a few levels down and 20000 looked at */
static void vow_pic_walk(const char *dir, int depth, VowPic **all, size_t *n, size_t *cap, size_t *seen) {
    if (depth > 6 || *seen > 20000) return;
#ifdef _WIN32
    wchar_t pat[MAX_PATH + 4]; char u8[MAX_PATH * 3];
    snprintf(u8, sizeof u8, "%s/*", dir);
    if (!MultiByteToWideChar(CP_UTF8, 0, u8, -1, pat, MAX_PATH + 4)) return;
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char name[MAX_PATH * 3];
        if (!WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL) || name[0] == '.') continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        (*seen)++;
        char path[MAX_PATH * 3]; snprintf(path, sizeof path, "%s/%s", dir, name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { vow_pic_walk(path, depth + 1, all, n, cap, seen); continue; }
        if (!vow_pic_ext(name)) continue;
        int64_t t = ((int64_t)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime) / 10000000 - 11644473600LL;
#else
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        (*seen)++;
        char path[4096]; snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(path, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) { vow_pic_walk(path, depth + 1, all, n, cap, seen); continue; }
        if (!S_ISREG(st.st_mode) || !vow_pic_ext(e->d_name)) continue;
        int64_t t = (int64_t)st.st_mtime;
#endif
        if (*n == *cap) { size_t c = *cap ? *cap * 2 : 256; VowPic *q = (VowPic *)realloc(*all, c * sizeof *q); if (!q) break; *all = q; *cap = c; }
        (*all)[*n].path = strdup(path); (*all)[*n].when = t; (*n)++;
#ifdef _WIN32
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    }
    closedir(d);
#endif
}
static bool vow_md_photos(int limit, VowDtBuf *json, char *why) {
    char dir[2048]; vow_pic_dir(dir, sizeof dir);
    if (!dir[0]) { snprintf(why, 300, "there is no Pictures folder"); return false; }
    VowPic *all = NULL; size_t n = 0, cap = 0, seen = 0;
    vow_pic_walk(dir, 0, &all, &n, &cap, &seen);
    if (n) qsort(all, n, sizeof *all, vow_pic_cmp);
    vow_dt_put(json, "[", 1);
    for (size_t i = 0; i < n; i++) {
        if ((int)i < limit) {
            const char *slash = strrchr(all[i].path, '/');
            time_t t = (time_t)all[i].when; struct tm g; char when[32];
#ifdef _WIN32
            gmtime_s(&g, &t);
#else
            gmtime_r(&t, &g);
#endif
            strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", &g);
            if (i) vow_dt_put(json, ", ", 2);
            vow_dt_put(json, "{\"id\": ", 7); vow_md_q(json, all[i].path);
            vow_dt_put(json, ", \"name\": ", 10); vow_md_q(json, slash ? slash + 1 : all[i].path);
            vow_dt_put(json, ", \"taken\": ", 11); vow_md_q(json, when);
            vow_dt_put(json, "}", 1);
        }
        free(all[i].path);
    }
    free(all);
    vow_dt_put(json, "]", 1);
    return true;
}
/* id must be an image file inside the Pictures folder: what photos() gives, and nothing else */
static bool vow_md_photo(const char *id, VowDtBuf *bytes, char *why) {
    char dir[2048]; vow_pic_dir(dir, sizeof dir);
    char *rd = NULL, *rp = NULL;
#ifdef _WIN32
    wchar_t wd[MAX_PATH], wp[MAX_PATH], fd[MAX_PATH], fp[MAX_PATH];
    bool inside = dir[0] && MultiByteToWideChar(CP_UTF8, 0, dir, -1, wd, MAX_PATH) && MultiByteToWideChar(CP_UTF8, 0, id, -1, wp, MAX_PATH)
                  && GetFullPathNameW(wd, MAX_PATH, fd, NULL) && GetFullPathNameW(wp, MAX_PATH, fp, NULL);
    if (inside) {
        size_t k = wcslen(fd);
        while (k && (fd[k - 1] == L'\\' || fd[k - 1] == L'/')) fd[--k] = 0;
        for (wchar_t *q = fd; *q; q++) if (*q == L'/') *q = L'\\';
        for (wchar_t *q = fp; *q; q++) if (*q == L'/') *q = L'\\';
        inside = _wcsnicmp(fp, fd, k) == 0 && fp[k] == L'\\' && !wcsstr(fp, L"\\..\\");
        DWORD at = inside ? GetFileAttributesW(fp) : INVALID_FILE_ATTRIBUTES;
        inside = at != INVALID_FILE_ATTRIBUTES && !(at & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    }
#else
    rd = dir[0] ? realpath(dir, NULL) : NULL; rp = realpath(id, NULL);
    size_t k = rd ? strlen(rd) : 0;
    struct stat st;
    bool inside = rd && rp && strncmp(rp, rd, k) == 0 && rp[k] == '/' && stat(rp, &st) == 0 && S_ISREG(st.st_mode);
#endif
    inside = inside && vow_pic_ext(id);
    if (!inside) { free(rd); free(rp); snprintf(why, 300, "not a photo that photos() gives: %.200s", id); return false; }
#ifdef _WIN32
    FILE *f = _wfopen(fp, L"rb");
#else
    FILE *f = fopen(rp, "rb");
#endif
    free(rd); free(rp);
    if (!f) { snprintf(why, 300, "cannot read the photo"); return false; }
    char chunk[65536]; size_t r;
    while ((r = fread(chunk, 1, sizeof chunk, f)) > 0) {
        vow_dt_put(bytes, chunk, r);
        if ((int64_t)bytes->n > VOW_PHOTO_MAX) { fclose(f); snprintf(why, 300, "the photo is over 64 MiB"); return false; }
    }
    fclose(f);
    return true;
}
#else
static bool vow_md_photos(int limit, VowDtBuf *json, char *why) { return vow_media_photos(limit, json, why); }
static bool vow_md_photo(const char *id, VowDtBuf *bytes, char *why) { return vow_media_photo(id, bytes, why); }
#endif

static VS_u8 vow_photos_list(VowArena *a, int64_t limit, VOW_LOCP) {
    if (limit < 1 || limit > 10000) vow_panic("photos: limit is 1 to 10000", vf_, vl_);
    char why[300] = ""; VowDtBuf json = {0};
    bool ok = vow_md_photos((int)limit, &json, why);
    if (!ok) { vow_flush(); fprintf(stderr, "photos: %s\n", why); free(json.p); json.p = NULL; json.n = 0; }
    VS_u8 r = ok ? vow_md_out(a, json.p, json.n, vf_, vl_) : vow_md_out(a, "[]", 2, vf_, vl_);
    char detail[32]; snprintf(detail, sizeof detail, "newest %lld", (long long)limit);
    vow_dt_done("photos", detail, ok);
    free(json.p);
    return r;
}
static VS_u8 vow_photo_data(VowArena *a, VS_u8 id, VOW_LOCP) {
    if (id.len == 0 || id.len > 4000 || vow_dt_has_nul(id)) vow_panic("photo_data: id is one that photos() gives", vf_, vl_);
    char *s = vow_dt_cstr(id), why[300] = ""; VowDtBuf b = {0};
    bool ok = s && vow_md_photo(s, &b, why);
    if (!ok) { vow_flush(); fprintf(stderr, "photo_data: %s\n", why); }
    VS_u8 r = vow_md_out(a, ok ? b.p : "", ok ? b.n : 0, vf_, vl_);
    vow_dt_done("photo_data", s ? s : "", ok);
    free(s); free(b.p);
    return r;
}

#endif
#endif
