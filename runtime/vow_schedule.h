/* vow_schedule.h - running later, while the program is closed: schedule_add, schedule_remove, schedules and
   scheduled_as. A program only ever schedules itself (its own executable, with the arguments it gives), never another
   command, so the Schedule effect cannot be used to plant something else to run.

   When: "2026-12-24 09:00" (once, local time), "daily 09:00", "weekly mon 09:00", "every 15m" or "every 2h", "login".
   Each run starts the program with "--vow-scheduled=NAME|WHEN" first, which vow_rt.h takes off (scheduled_as says
   NAME). The run starts in the folder schedule_add was called from (its real path), so relative paths mean the same.
   macOS: a launchd agent in ~/Library/LaunchAgents (output to ~/Library/Logs/vow); Linux: a systemd user
   service and timer in ~/.config/systemd/user; Windows: a task in Task Scheduler's Vow folder. VOW_AUDIT logs each
   change and VOW_CONFIRM=1 asks first, like the other desktop actions. iOS refuses at build time (E0594). */
#ifndef VOW_SCHEDULE_H
#define VOW_SCHEDULE_H

/* the schedule that started this run ("" when started by hand); needs no effect */
static VS_u8 vow_sch_as(VowArena *a, VOW_LOCP) {
    int64_t n = (int64_t)strlen(vow_sched_by);
    VS_u8 r = vow_str_new(a, n, vf_, vl_); memcpy(r.ptr, vow_sched_by, (size_t)n); return r;
}

#if defined(VOW_SCHEDULE) && !defined(VOW_WASM) && !defined(VOW_IOS)
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

enum { VOW_SCH_ONCE, VOW_SCH_DAILY, VOW_SCH_WEEKLY, VOW_SCH_EVERY, VOW_SCH_LOGIN };
typedef struct { int kind, y, mo, d, h, mi, wday; int64_t secs; } VowWhen;     /* wday: 0 is Sunday */
static const char *const vow_sch_days[] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };

static bool vow_sch_parse(const char *s, VowWhen *w) {
    memset(w, 0, sizeof *w);
    int n = 0; char day[4] = "", unit = 0; long every = 0;
    if (!strcmp(s, "login")) { w->kind = VOW_SCH_LOGIN; return true; }
    if (sscanf(s, "daily %2d:%2d%n", &w->h, &w->mi, &n) == 2 && !s[n]) w->kind = VOW_SCH_DAILY;
    else if (sscanf(s, "weekly %3[a-z] %2d:%2d%n", day, &w->h, &w->mi, &n) == 3 && !s[n]) {
        w->kind = VOW_SCH_WEEKLY; w->wday = -1;
        for (int i = 0; i < 7; i++) if (!strcmp(day, vow_sch_days[i])) w->wday = i;
        if (w->wday < 0) return false;
    } else if (sscanf(s, "every %ld%c%n", &every, &unit, &n) == 2 && !s[n] && (unit == 'm' || unit == 'h')) {
        w->kind = VOW_SCH_EVERY; w->secs = every * (unit == 'h' ? 3600 : 60);
        return w->secs >= 60 && w->secs <= 86400;
    } else if (sscanf(s, "%4d-%2d-%2d %2d:%2d%n", &w->y, &w->mo, &w->d, &w->h, &w->mi, &n) == 5 && !s[n] && n == 16) {
        w->kind = VOW_SCH_ONCE;
        if (w->mo < 1 || w->mo > 12 || w->d < 1 || w->d > 31 || w->y < 2000 || w->y > 2200) return false;
    } else return false;
    return w->h >= 0 && w->h <= 23 && w->mi >= 0 && w->mi <= 59;
}
static bool vow_sch_name_ok(VS_u8 s) {
    if (s.len < 1 || s.len > 40) return false;
    for (int64_t i = 0; i < s.len; i++) { uint8_t c = s.ptr[i]; if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false; }
    return true;
}
/* this program's own path, and a name for it of [a-z0-9-] */
static bool vow_sch_self(char exe[4096], char prog[64]) {
    exe[0] = 0;
#if defined(_WIN32)
    wchar_t w[4096]; DWORD n = GetModuleFileNameW(NULL, w, 4096);
    if (!n || n >= 4096 || !WideCharToMultiByte(CP_UTF8, 0, w, -1, exe, 4096, NULL, NULL)) return false;
#elif defined(__APPLE__)
    char raw[4096]; uint32_t sz = sizeof raw;
    if (_NSGetExecutablePath(raw, &sz) != 0 || !realpath(raw, exe)) return false;
#else
    ssize_t n = readlink("/proc/self/exe", exe, 4095);
    if (n <= 0) return false;
    exe[n] = 0;
#endif
    const char *b = exe + strlen(exe);
    while (b > exe && b[-1] != '/' && b[-1] != '\\') b--;
    size_t k = 0;
    for (; *b && k < 40; b++) {
        if (!strcmp(b, ".exe") || !strcmp(b, ".EXE")) break;
        char c = *b; if (c >= 'A' && c <= 'Z') c += 32;
        prog[k++] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '-';
    }
    prog[k] = 0;
    return k > 0;
}
/* the folder this program is working in, as a real path */
static bool vow_sch_cwd(char dir[4096]) {
    dir[0] = 0;
#if defined(_WIN32)
    wchar_t w[4096]; DWORD n = GetCurrentDirectoryW(4096, w);
    return n && n < 4096 && WideCharToMultiByte(CP_UTF8, 0, w, -1, dir, 4096, NULL, NULL);
#else
    char raw[4096];
    return getcwd(raw, sizeof raw) && realpath(raw, dir);
#endif
}
static void vow_sch_x(VowMB *b, const char *s) {                 /* XML text */
    for (; *s; s++) {
        if (*s == '&') vmb_str(b, "&amp;"); else if (*s == '<') vmb_str(b, "&lt;"); else if (*s == '>') vmb_str(b, "&gt;");
        else if (*s == '"') vmb_str(b, "&quot;"); else vmb_put(b, s, 1);
    }
}
static void vow_sch_unx(char *s) {                                /* XML text back, in place */
    static const struct { const char *e; char c; } t[] = { {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''} };
    char *o = s;
    for (char *p = s; *p; ) {
        bool hit = false;
        if (*p == '&') for (size_t i = 0; i < 5; i++) { size_t n = strlen(t[i].e); if (!strncmp(p, t[i].e, n)) { *o++ = t[i].c; p += n; hit = true; break; } }
        if (!hit) *o++ = *p++;
    }
    *o = 0;
}
/* one schedule's JSON from its words: the marker ("--vow-scheduled=NAME|WHEN"), then the program's arguments; dir is
   the folder it starts in ("" if not recorded) */
static void vow_sch_entry(VowMB *b, int *count, char **words, int n, const char *dir) {
    static const char tag[] = "--vow-scheduled=";
    if (n < 1 || strncmp(words[0], tag, sizeof tag - 1)) return;
    const char *m = words[0] + sizeof tag - 1, *bar = strchr(m, '|');
    if (!bar) return;
    if ((*count)++) vmb_str(b, ",");
    VS_u8 nm = { (uint8_t *)m, (int64_t)(bar - m) }, wh = { (uint8_t *)bar + 1, (int64_t)strlen(bar + 1) };
    vmb_str(b, "{\"name\":"); vmb_q(b, nm); vmb_str(b, ",\"when\":"); vmb_q(b, wh); vmb_str(b, ",\"args\":[");
    for (int i = 1; i < n; i++) { VS_u8 a = { (uint8_t *)words[i], (int64_t)strlen(words[i]) }; if (i > 1) vmb_str(b, ","); vmb_q(b, a); }
    VS_u8 d = { (uint8_t *)dir, (int64_t)strlen(dir) };
    vmb_str(b, "],\"dir\":"); vmb_q(b, d); vmb_str(b, "}");
}
static bool vow_sch_write(const char *path, const char *data, size_t n) {
    char tmp[4200]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
#ifdef _WIN32
    ok = ok && MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
#else
    ok = ok && rename(tmp, path) == 0;
#endif
    if (!ok) remove(tmp);
    return ok;
}
static char *vow_sch_read(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *s = (char *)malloc(65537); size_t n = s ? fread(s, 1, 65536, f) : 0;
    fclose(f);
    if (s) s[n] = 0;
    return s;
}

static bool vow_sch_put(const char *prog, const char *name, const VowWhen *w, const char *exe, const char *cwd, char **words, int n, char *why);
static int vow_sch_del(const char *prog, const char *name, char *why);              /* 1 removed, 0 none, -1 failed */
static bool vow_sch_each(const char *prog, VowMB *json, int *count, char *why);

/* =============================== macOS: launchd agents =============================== */
#if defined(__APPLE__)
static void vow_sch_mac_paths(const char *prog, const char *name, char dir[4096], char file[4096], char label[200]) {
    const char *home = getenv("HOME"); if (!home) home = "";
    snprintf(dir, 4096, "%s/Library/LaunchAgents", home);
    snprintf(label, 200, "dev.vow.%s.%s", prog, name);
    snprintf(file, 4096, "%s/%s.plist", dir, label);
}
static int vow_sch_launchctl(const char *verb, const char *what) {
    char dom[300]; snprintf(dom, sizeof dom, "gui/%d%s%s", (int)getuid(), *what == '/' ? "" : "/", *what == '/' ? "" : what);
    const char *argv[] = { "/bin/launchctl", verb, dom, *what == '/' ? what : NULL, NULL };
    return vow_dt_run(argv, NULL, 0, NULL, 15000, false);
}
static bool vow_sch_put(const char *prog, const char *name, const VowWhen *w, const char *exe, const char *cwd, char **words, int n, char *why) {
    char dir[4096], file[4096], label[200], logs[4096];
    vow_sch_mac_paths(prog, name, dir, file, label);
    mkdir(dir, 0755);
    snprintf(logs, sizeof logs, "%s/Library/Logs/vow", getenv("HOME") ? getenv("HOME") : "");
    mkdir(logs, 0755);
    VowMB b = {0}; char num[200];
    vmb_str(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n"
                "  <key>Label</key><string>"); vow_sch_x(&b, label); vmb_str(&b, "</string>\n");
    vmb_str(&b, "  <key>ProgramArguments</key>\n  <array>\n    <string>"); vow_sch_x(&b, exe); vmb_str(&b, "</string>\n");
    for (int i = 0; i < n; i++) { vmb_str(&b, "    <string>"); vow_sch_x(&b, words[i]); vmb_str(&b, "</string>\n"); }
    vmb_str(&b, "  </array>\n  <key>WorkingDirectory</key><string>"); vow_sch_x(&b, cwd); vmb_str(&b, "</string>\n");
    if (w->kind == VOW_SCH_LOGIN) vmb_str(&b, "  <key>RunAtLoad</key><true/>\n");
    else if (w->kind == VOW_SCH_EVERY) { snprintf(num, sizeof num, "  <key>StartInterval</key><integer>%lld</integer>\n", (long long)w->secs); vmb_str(&b, num); }
    else {
        vmb_str(&b, "  <key>StartCalendarInterval</key>\n  <dict>\n");
        if (w->kind == VOW_SCH_ONCE) { snprintf(num, sizeof num, "    <key>Month</key><integer>%d</integer>\n    <key>Day</key><integer>%d</integer>\n", w->mo, w->d); vmb_str(&b, num); }
        if (w->kind == VOW_SCH_WEEKLY) { snprintf(num, sizeof num, "    <key>Weekday</key><integer>%d</integer>\n", w->wday); vmb_str(&b, num); }
        snprintf(num, sizeof num, "    <key>Hour</key><integer>%d</integer>\n    <key>Minute</key><integer>%d</integer>\n  </dict>\n", w->h, w->mi);
        vmb_str(&b, num);
    }
    vmb_str(&b, "  <key>StandardOutPath</key><string>"); vow_sch_x(&b, logs); vmb_str(&b, "/"); vow_sch_x(&b, prog); vmb_str(&b, ".log</string>\n");
    vmb_str(&b, "  <key>StandardErrorPath</key><string>"); vow_sch_x(&b, logs); vmb_str(&b, "/"); vow_sch_x(&b, prog); vmb_str(&b, ".log</string>\n");
    vmb_str(&b, "</dict>\n</plist>\n");
    vow_sch_launchctl("bootout", label);                       /* replacing one: unload the old first */
    bool ok = vow_sch_write(file, b.p, b.n);
    free(b.p);
    if (!ok) { snprintf(why, 300, "could not write %s", file); return false; }
    if (w->kind == VOW_SCH_LOGIN) return true;                 /* loads, and runs, at the next login */
    if (vow_sch_launchctl("bootstrap", file) != 0) { remove(file); snprintf(why, 300, "launchd would not load %s", label); return false; }
    return true;
}
static int vow_sch_del(const char *prog, const char *name, char *why) {
    char dir[4096], file[4096], label[200];
    vow_sch_mac_paths(prog, name, dir, file, label);
    if (access(file, F_OK) != 0) return 0;
    vow_sch_launchctl("bootout", label);
    if (remove(file) != 0) { snprintf(why, 300, "could not remove %s", file); return -1; }
    return 1;
}
static bool vow_sch_each(const char *prog, VowMB *json, int *count, char *why) {
    char dir[4096], file[4096], label[200], pre[200];
    vow_sch_mac_paths(prog, "x", dir, file, label);
    snprintf(pre, sizeof pre, "dev.vow.%s.", prog);
    DIR *d = opendir(dir);
    if (!d) return true;
    (void)why;
    for (struct dirent *e; (e = readdir(d)); ) {
        size_t n = strlen(e->d_name);
        if (strncmp(e->d_name, pre, strlen(pre)) || n < 7 || strcmp(e->d_name + n - 6, ".plist")) continue;
        snprintf(file, sizeof file, "%s/%s", dir, e->d_name);
        char *s = vow_sch_read(file);
        char *wd = s ? strstr(s, "<key>WorkingDirectory</key><string>") : NULL, *we = wd ? strstr(wd, "</string>") : NULL;
        char *a = s ? strstr(s, "<key>ProgramArguments</key>") : NULL, *end = a ? strstr(a, "</array>") : NULL;
        if (we) { *we = 0; wd += 35; vow_sch_unx(wd); } else wd = "";      /* after the array, so found before it is cut up */
        char *words[64]; int k = 0;
        for (char *p = a; p && p < end && k < 64; ) {
            char *o = strstr(p, "<string>"); if (!o || o > end) break;
            o += 8; char *c = strstr(o, "</string>"); if (!c) break;
            *c = 0; vow_sch_unx(o); words[k++] = o; p = c + 9;
        }
        if (k > 1) vow_sch_entry(json, count, words + 1, k - 1, wd);
        free(s);
    }
    closedir(d);
    return true;
}

/* =============================== Windows: Task Scheduler =============================== */
#elif defined(_WIN32)
static wchar_t *vow_sch_w(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1));
    if (w && !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0;
    return w;
}
/* schtasks.exe from the system folder with args; its output as UTF-8 in out; the exit code, -1 if it could not run */
static int vow_sch_tasks(const wchar_t *args, VowMB *out) {
    wchar_t sys[MAX_PATH]; UINT sn = GetSystemDirectoryW(sys, MAX_PATH);
    if (!sn || sn >= MAX_PATH - 20) return -1;
    size_t n = wcslen(sys) + wcslen(args) + 32;
    wchar_t *line = (wchar_t *)malloc(sizeof(wchar_t) * n), exe[MAX_PATH + 20];
    swprintf(exe, MAX_PATH + 20, L"%ls\\schtasks.exe", sys);
    swprintf(line, n, L"\"%ls\" %ls", exe, args);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE r = NULL, w = NULL;
    if (!CreatePipe(&r, &w, &sa, 0)) { free(line); return -1; }
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); memset(&pi, 0, sizeof pi);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = w; si.hStdError = w; si.hStdInput = NULL;
    BOOL ok = CreateProcessW(exe, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(line); CloseHandle(w);
    if (!ok) { CloseHandle(r); return -1; }
    VowMB raw = {0}; char buf[4096]; DWORD got;
    while (ReadFile(r, buf, sizeof buf, &got, NULL) && got) vmb_put(&raw, buf, got);
    CloseHandle(r);
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    if (out) {                                            /* UTF-16 (a BOM, or zero bytes) or the console's code page */
        bool wide = raw.n >= 2 && (((uint8_t)raw.p[0] == 0xFF && (uint8_t)raw.p[1] == 0xFE) || raw.p[1] == 0);
        int wn; wchar_t *ws;
        if (wide) { size_t skip = (uint8_t)raw.p[0] == 0xFF ? 2 : 0; wn = (int)((raw.n - skip) / 2); ws = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(wn + 1)); memcpy(ws, raw.p + skip, (size_t)wn * 2); }
        else { wn = MultiByteToWideChar(CP_OEMCP, 0, raw.p ? raw.p : "", (int)raw.n, NULL, 0); ws = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(wn + 1)); MultiByteToWideChar(CP_OEMCP, 0, raw.p ? raw.p : "", (int)raw.n, ws, wn); }
        int un = WideCharToMultiByte(CP_UTF8, 0, ws, wn, NULL, 0, NULL, NULL);
        char *u = (char *)malloc((size_t)un + 1); WideCharToMultiByte(CP_UTF8, 0, ws, wn, u, un, NULL, NULL);
        vmb_put(out, u, (size_t)un); free(u); free(ws);
    }
    free(raw.p);
    return (int)code;
}
/* one argument as CreateProcess reads it back */
static void vow_sch_winq(VowMB *b, const char *s) {
    vmb_str(b, "\"");
    for (const char *p = s; ; p++) {
        size_t bs = 0; while (*p == '\\') { bs++; p++; }
        if (!*p) { for (size_t i = 0; i < bs * 2; i++) vmb_str(b, "\\"); break; }
        if (*p == '"') { for (size_t i = 0; i < bs * 2 + 1; i++) vmb_str(b, "\\"); vmb_str(b, "\""); }
        else { for (size_t i = 0; i < bs; i++) vmb_str(b, "\\"); vmb_put(b, p, 1); }
    }
    vmb_str(b, "\"");
}
static void vow_sch_stamp(VowMB *b, int y, int mo, int d, int h, int mi) { char t[40]; snprintf(t, sizeof t, "%04d-%02d-%02dT%02d:%02d:00", y, mo, d, h, mi); vmb_str(b, t); }
static bool vow_sch_put(const char *prog, const char *name, const VowWhen *w, const char *exe, const char *cwd, char **words, int n, char *why) {
    time_t now = time(NULL); struct tm lt; localtime_s(&lt, &now);
    VowMB b = {0}, args = {0};
    for (int i = 0; i < n; i++) { if (i) vmb_str(&args, " "); vow_sch_winq(&args, words[i]); }
    vmb_put(&args, "", 1);
    vmb_str(&b, "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
                "  <RegistrationInfo><Description>Vow: scheduled run of "); vow_sch_x(&b, prog); vmb_str(&b, "</Description></RegistrationInfo>\n  <Triggers>\n");
    if (w->kind == VOW_SCH_LOGIN) {
        char user[300] = ""; const char *dom = getenv("USERDOMAIN"), *usr = getenv("USERNAME");
        snprintf(user, sizeof user, "%s%s%s", dom ? dom : "", dom ? "\\" : "", usr ? usr : "");
        vmb_str(&b, "    <LogonTrigger><UserId>"); vow_sch_x(&b, user); vmb_str(&b, "</UserId></LogonTrigger>\n");
    } else if (w->kind == VOW_SCH_ONCE) {
        vmb_str(&b, "    <TimeTrigger><StartBoundary>"); vow_sch_stamp(&b, w->y, w->mo, w->d, w->h, w->mi); vmb_str(&b, "</StartBoundary></TimeTrigger>\n");
    } else if (w->kind == VOW_SCH_EVERY) {
        char iv[40]; snprintf(iv, sizeof iv, "PT%lldM", (long long)(w->secs / 60));
        vmb_str(&b, "    <TimeTrigger><StartBoundary>"); vow_sch_stamp(&b, lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
        vmb_str(&b, "</StartBoundary><Repetition><Interval>"); vmb_str(&b, iv); vmb_str(&b, "</Interval></Repetition></TimeTrigger>\n");
    } else {
        static const char *const wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
        vmb_str(&b, "    <CalendarTrigger><StartBoundary>"); vow_sch_stamp(&b, lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, w->h, w->mi); vmb_str(&b, "</StartBoundary>");
        if (w->kind == VOW_SCH_DAILY) vmb_str(&b, "<ScheduleByDay><DaysInterval>1</DaysInterval></ScheduleByDay>");
        else { vmb_str(&b, "<ScheduleByWeek><WeeksInterval>1</WeeksInterval><DaysOfWeek><"); vmb_str(&b, wd[w->wday]); vmb_str(&b, " /></DaysOfWeek></ScheduleByWeek>"); }
        vmb_str(&b, "</CalendarTrigger>\n");
    }
    vmb_str(&b, "  </Triggers>\n  <Settings><StartWhenAvailable>true</StartWhenAvailable><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
                "<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
                "<MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy></Settings>\n  <Actions><Exec><Command>");
    vow_sch_x(&b, exe); vmb_str(&b, "</Command><Arguments>"); vow_sch_x(&b, args.p);
    vmb_str(&b, "</Arguments><WorkingDirectory>"); vow_sch_x(&b, cwd); vmb_str(&b, "</WorkingDirectory></Exec></Actions>\n</Task>\n");
    vmb_put(&b, "", 1); free(args.p);
    wchar_t *xw = vow_sch_w(b.p); free(b.p);
    wchar_t tmp[MAX_PATH], file[MAX_PATH + 64];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(file, MAX_PATH + 64, L"%lsvow-task-%lu.xml", tmp, (unsigned long)GetCurrentProcessId());
    FILE *f = _wfopen(file, L"wb");
    bool wrote = f && fwrite("\xFF\xFE", 1, 2, f) == 2 && fwrite(xw, sizeof(wchar_t), wcslen(xw), f) == wcslen(xw);
    if (f) wrote = fclose(f) == 0 && wrote;
    free(xw);
    if (!wrote) { _wremove(file); snprintf(why, 300, "could not write the task file"); return false; }
    wchar_t cmd[MAX_PATH + 400];
    swprintf(cmd, MAX_PATH + 400, L"/Create /F /TN \"\\Vow\\%hs\\%hs\" /XML \"%ls\"", prog, name, file);
    VowMB out = {0};
    int rc = vow_sch_tasks(cmd, &out);
    _wremove(file);
    if (rc != 0) snprintf(why, 300, "Task Scheduler said: %.*s", (int)(out.n > 240 ? 240 : out.n), out.p ? out.p : "nothing");
    free(out.p);
    return rc == 0;
}
static int vow_sch_del(const char *prog, const char *name, char *why) {
    (void)why;
    wchar_t cmd[400]; swprintf(cmd, 400, L"/Delete /F /TN \"\\Vow\\%hs\\%hs\"", prog, name);
    return vow_sch_tasks(cmd, NULL) == 0 ? 1 : 0;
}
static bool vow_sch_each(const char *prog, VowMB *json, int *count, char *why) {
    (void)why;
    VowMB list = {0};
    wchar_t cmd[400]; swprintf(cmd, 400, L"/Query /FO CSV /NH /TN \"\\Vow\\%hs\\\\\"", prog);
    if (vow_sch_tasks(cmd, &list) != 0) { free(list.p); return true; }      /* no such folder: none */
    vmb_put(&list, "", 1);
    char pre[100]; snprintf(pre, sizeof pre, "\"\\Vow\\%s\\", prog);
    for (char *line = list.p; line && *line; ) {
        char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        if (!strncmp(line, pre, strlen(pre))) {
            char name[64] = ""; const char *s = line + strlen(pre); size_t k = 0;
            while (*s && *s != '"' && k < sizeof name - 1) name[k++] = *s++;
            name[k] = 0;
            VowMB x = {0};
            swprintf(cmd, 400, L"/Query /XML /TN \"\\Vow\\%hs\\%hs\"", prog, name);
            if (vow_sch_tasks(cmd, &x) == 0) {
                vmb_put(&x, "", 1);
                char *a = strstr(x.p, "<Arguments>"), *e = a ? strstr(a, "</Arguments>") : NULL;
                char *wd = strstr(x.p, "<WorkingDirectory>"), *we = wd ? strstr(wd, "</WorkingDirectory>") : NULL;
                if (we) { *we = 0; wd += 18; vow_sch_unx(wd); } else wd = "";
                if (a && e) {
                    *e = 0; vow_sch_unx(a + 11);
                    wchar_t *wa = vow_sch_w(a + 11); int argc = 0;
                    wchar_t **av = CommandLineToArgvW(wa, &argc);
                    char *words[64]; int nw = 0;
                    for (int i = 0; av && i < argc && nw < 64; i++) {
                        int un = WideCharToMultiByte(CP_UTF8, 0, av[i], -1, NULL, 0, NULL, NULL);
                        words[nw] = (char *)malloc((size_t)un); WideCharToMultiByte(CP_UTF8, 0, av[i], -1, words[nw], un, NULL, NULL); nw++;
                    }
                    vow_sch_entry(json, count, words, nw, wd);
                    for (int i = 0; i < nw; i++) free(words[i]);
                    if (av) LocalFree(av);
                    free(wa);
                }
            }
            free(x.p);
        }
        line = nl ? nl + 1 : NULL;
    }
    free(list.p);
    return true;
}

/* =============================== Linux and other Unix: systemd user timers =============================== */
#else
static void vow_sch_unit(const char *prog, const char *name, char dir[4096], char base[4096]) {
    const char *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (cfg && *cfg) snprintf(dir, 4096, "%s/systemd/user", cfg); else snprintf(dir, 4096, "%s/.config/systemd/user", home ? home : "");
    snprintf(base, 4096, "%s/vow.%s.%s", dir, prog, name);
}
static void vow_sch_mkdirs(const char *dir) {
    char p[4096]; snprintf(p, sizeof p, "%s", dir);
    for (char *s = p + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; }
    mkdir(p, 0755);
}
static int vow_sch_ctl(const char *a, const char *b, const char *c) {
    const char *argv[] = { "systemctl", "--user", a, b, c, NULL };
    return vow_dt_run(argv, NULL, 0, NULL, 20000, false);
}
static void vow_sch_sq(VowMB *b, const char *s) {                /* one ExecStart word */
    vmb_str(b, "\"");
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') { vmb_str(b, "\\"); vmb_put(b, s, 1); }
        else if (*s == '%') vmb_str(b, "%%"); else if (*s == '$') vmb_str(b, "$$"); else vmb_put(b, s, 1);
    }
    vmb_str(b, "\"");
}
static bool vow_sch_put(const char *prog, const char *name, const VowWhen *w, const char *exe, const char *cwd, char **words, int n, char *why) {
    char dir[4096], base[4096], svc[4200], tim[4200], unit[300], num[200];
    vow_sch_unit(prog, name, dir, base);
    snprintf(svc, sizeof svc, "%s.service", base); snprintf(tim, sizeof tim, "%s.timer", base);
    vow_sch_mkdirs(dir);
    if (vow_sch_ctl("show-environment", NULL, NULL) != 0) {
        snprintf(why, 300, "needs systemd user services, and systemctl --user is not answering (no login session? "
                           "loginctl enable-linger gives one)");
        return false;
    }
    VowMB s = {0};
    vmb_str(&s, "[Unit]\nDescription=Vow: scheduled run "); vmb_str(&s, name); vmb_str(&s, " of "); vmb_str(&s, prog);
    vmb_str(&s, "\n\n[Service]\nType=oneshot\nExecStart="); vow_sch_sq(&s, exe);
    for (int i = 0; i < n; i++) { vmb_str(&s, " "); vow_sch_sq(&s, words[i]); }
    vmb_str(&s, "\nWorkingDirectory=");
    for (const char *c = cwd; *c; c++) { if (*c == '%') vmb_str(&s, "%%"); else vmb_put(&s, c, 1); }
    vmb_str(&s, "\n");
    if (w->kind == VOW_SCH_LOGIN) vmb_str(&s, "\n[Install]\nWantedBy=default.target\n");
    bool ok = vow_sch_write(svc, s.p, s.n);
    free(s.p);
    if (ok && w->kind != VOW_SCH_LOGIN) {
        VowMB t = {0};
        vmb_str(&t, "[Unit]\nDescription=Vow: when "); vmb_str(&t, prog); vmb_str(&t, " runs as "); vmb_str(&t, name); vmb_str(&t, "\n\n[Timer]\n");
        if (w->kind == VOW_SCH_EVERY) snprintf(num, sizeof num, "OnActiveSec=%llds\nOnUnitActiveSec=%llds\n", (long long)w->secs, (long long)w->secs);
        else if (w->kind == VOW_SCH_ONCE) snprintf(num, sizeof num, "OnCalendar=%04d-%02d-%02d %02d:%02d:00\n", w->y, w->mo, w->d, w->h, w->mi);
        else if (w->kind == VOW_SCH_DAILY) snprintf(num, sizeof num, "OnCalendar=*-*-* %02d:%02d:00\nPersistent=true\n", w->h, w->mi);
        else snprintf(num, sizeof num, "OnCalendar=%c%s *-*-* %02d:%02d:00\nPersistent=true\n", vow_sch_days[w->wday][0] - 32, vow_sch_days[w->wday] + 1, w->h, w->mi);
        vmb_str(&t, num); vmb_str(&t, "\n[Install]\nWantedBy=timers.target\n");
        ok = vow_sch_write(tim, t.p, t.n);
        free(t.p);
    }
    if (!ok) { remove(svc); snprintf(why, 300, "could not write %s", svc); return false; }
    snprintf(unit, sizeof unit, "vow.%s.%s.%s", prog, name, w->kind == VOW_SCH_LOGIN ? "service" : "timer");
    vow_sch_ctl("daemon-reload", NULL, NULL);
    if (vow_sch_ctl("enable", w->kind == VOW_SCH_LOGIN ? unit : "--now", w->kind == VOW_SCH_LOGIN ? NULL : unit) != 0) {
        remove(svc); remove(tim); vow_sch_ctl("daemon-reload", NULL, NULL);
        snprintf(why, 300, "systemd would not start %s", unit);
        return false;
    }
    return true;
}
static int vow_sch_del(const char *prog, const char *name, char *why) {
    char dir[4096], base[4096], svc[4200], tim[4200], unit[300];
    vow_sch_unit(prog, name, dir, base);
    snprintf(svc, sizeof svc, "%s.service", base); snprintf(tim, sizeof tim, "%s.timer", base);
    if (access(svc, F_OK) != 0) return 0;
    snprintf(unit, sizeof unit, "vow.%s.%s.timer", prog, name); vow_sch_ctl("disable", "--now", unit);
    snprintf(unit, sizeof unit, "vow.%s.%s.service", prog, name); vow_sch_ctl("disable", unit, NULL);
    bool gone = remove(svc) == 0;
    remove(tim);
    vow_sch_ctl("daemon-reload", NULL, NULL);
    if (!gone) { snprintf(why, 300, "could not remove %s", svc); return -1; }
    return 1;
}
static bool vow_sch_each(const char *prog, VowMB *json, int *count, char *why) {
    char dir[4096], base[4096], pre[200], file[4400];
    (void)why;
    vow_sch_unit(prog, "x", dir, base);
    snprintf(pre, sizeof pre, "vow.%s.", prog);
    DIR *d = opendir(dir);
    if (!d) return true;
    for (struct dirent *e; (e = readdir(d)); ) {
        size_t n = strlen(e->d_name);
        if (strncmp(e->d_name, pre, strlen(pre)) || n < 9 || strcmp(e->d_name + n - 8, ".service")) continue;
        snprintf(file, sizeof file, "%s/%s", dir, e->d_name);
        char *s = vow_sch_read(file), *x = s ? strstr(s, "\nExecStart=") : NULL;
        char *words[64], *wd = s ? strstr(s, "\nWorkingDirectory=") : NULL; int k = 0;
        if (wd) {                                                 /* before ExecStart's words are taken apart in place */
            wd += 18; char *nl = strchr(wd, '\n'); if (nl) *nl = 0;
            char *o = wd; for (char *p = wd; *p; p++) { *o++ = *p; if (*p == '%' && p[1] == '%') p++; } *o = 0;
        } else wd = "";
        if (x) {                                                  /* the words, as vow_sch_sq wrote them */
            char *p = x + 11, *o = p;
            while (*p && *p != '\n' && k < 64) {
                while (*p == ' ') p++;
                if (*p != '"') break;
                p++; words[k++] = o;
                while (*p && *p != '"' && *p != '\n') {
                    if (*p == '\\' && p[1]) { p++; *o++ = *p++; }
                    else if ((*p == '%' && p[1] == '%') || (*p == '$' && p[1] == '$')) { *o++ = *p; p += 2; }
                    else *o++ = *p++;
                }
                if (*p == '"') p++;
                *o++ = 0;
            }
        }
        if (k > 1) vow_sch_entry(json, count, words + 1, k - 1, wd);
        free(s);
    }
    closedir(d);
    return true;
}
#endif

/* ---------- the library functions ---------- */
static bool vow_sch_add(VS_u8 name, VS_u8 when, VowList *args, VOW_LOCP) {
    if (!vow_sch_name_ok(name)) vow_panic("schedule_add: the name is 1 to 40 of a-z, 0-9 and -", vf_, vl_);
    char wh[64]; VowWhen w;
    if (when.len < 1 || when.len >= (int64_t)sizeof wh || vow_dt_has_nul(when)) vow_panic("schedule_add: when is like \"daily 09:00\"", vf_, vl_);
    memcpy(wh, when.ptr, (size_t)when.len); wh[when.len] = 0;
    if (!vow_sch_parse(wh, &w)) {
        char m[300]; snprintf(m, sizeof m, "schedule_add: \"%s\" is not a time: use \"2026-12-24 09:00\", \"daily 09:00\", "
                                           "\"weekly mon 09:00\", \"every 15m\", \"every 2h\" or \"login\"", wh);
        vow_panic(m, vf_, vl_);
    }
    if (args->len > 20) vow_panic("schedule_add: at most 20 arguments", vf_, vl_);
    VS_u8 *av = (VS_u8 *)args->ptr;
    for (int64_t i = 0; i < args->len; i++) {
        if (av[i].len > 1000 || vow_dt_has_nul(av[i]) || memchr(av[i].ptr, '\n', (size_t)av[i].len) || memchr(av[i].ptr, '\r', (size_t)av[i].len))
            vow_panic("schedule_add: each argument is one line of at most 1000 bytes", vf_, vl_);
    }
    char *nm = vow_dt_cstr(name), exe[4096], prog[64], cwd[4096], why[300] = "", detail[200];
    snprintf(detail, sizeof detail, "%s: %s", nm, wh);
    bool ok = false;
    if (!vow_sch_self(exe, prog)) snprintf(why, sizeof why, "could not find this program's own file");
    else if (!vow_sch_cwd(cwd)) snprintf(why, sizeof why, "could not find the folder this program is working in");
    else if (!strncmp(prog, "vow-prog", 8)) snprintf(why, sizeof why, "this is a vowc run build, which is deleted when it ends; "
                                                                      "vowc build it and schedule that program");
    else if (w.kind == VOW_SCH_ONCE) {
        struct tm t; memset(&t, 0, sizeof t);
        t.tm_year = w.y - 1900; t.tm_mon = w.mo - 1; t.tm_mday = w.d; t.tm_hour = w.h; t.tm_min = w.mi; t.tm_isdst = -1;
        if (mktime(&t) <= time(NULL)) snprintf(why, sizeof why, "%s has already passed", wh);
    }
    if (!*why && vow_dt_allow("schedule_add", detail)) {
        size_t mn = strlen(nm) + strlen(wh) + 24;
        char *marker = (char *)malloc(mn); snprintf(marker, mn, "--vow-scheduled=%s|%s", nm, wh);
        char *words[21]; int n = 0;
        words[n++] = marker;
        for (int64_t i = 0; i < args->len; i++) words[n++] = vow_dt_cstr(av[i]);
        ok = vow_sch_put(prog, nm, &w, exe, cwd, words, n, why);
        for (int i = 0; i < n; i++) free(words[i]);
        if (!ok) { vow_flush(); fprintf(stderr, "schedule_add: %s\n", why); }
        vow_dt_done("schedule_add", detail, ok);
    } else if (*why) { vow_flush(); fprintf(stderr, "schedule_add: %s\n", why); vow_dt_audit("schedule_add", detail, "refused"); }
    free(nm);
    return ok;
}
static bool vow_sch_remove(VS_u8 name, VOW_LOCP) {
    if (!vow_sch_name_ok(name)) vow_panic("schedule_remove: the name is 1 to 40 of a-z, 0-9 and -", vf_, vl_);
    char *nm = vow_dt_cstr(name), exe[4096], prog[64], why[300] = "";
    int r = 0;
    if (!vow_sch_self(exe, prog)) snprintf(why, sizeof why, "could not find this program's own file");
    else if (vow_dt_allow("schedule_remove", nm)) {
        r = vow_sch_del(prog, nm, why);
        vow_dt_audit("schedule_remove", nm, r == 1 ? "ok" : r == 0 ? "none" : "failed");
    }
    if (*why) { vow_flush(); fprintf(stderr, "schedule_remove: %s\n", why); }
    free(nm);
    return r == 1;
}
static VS_u8 vow_sch_list(VowArena *a, VOW_LOCP) {
    char exe[4096], prog[64], why[300] = "";
    VowMB b = {0}; int count = 0;
    vmb_str(&b, "[");
    if (vow_sch_self(exe, prog)) vow_sch_each(prog, &b, &count, why);
    vmb_str(&b, "]");
    VS_u8 r = vow_str_new(a, (int64_t)b.n, vf_, vl_); memcpy(r.ptr, b.p, b.n); free(b.p);
    return r;
}
#endif
#endif
