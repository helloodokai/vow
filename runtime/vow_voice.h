/* vow_voice.h - speech on this device (Speech) and the microphone (Microphone).

   speak says text aloud; speech_wav turns text into a WAV; transcribe turns a WAV into text; record_audio records
   from the microphone. Nothing leaves the machine: macOS asks for on-device recognition only. Every WAV that comes
   back is 16 kHz, mono, 16-bit, and transcribe takes any PCM WAV.
     macOS:   say, and SFSpeechRecognizer and AVAudioRecorder (runtime/vow_voice_apple.m)
     iOS:     AVSpeechSynthesizer, SFSpeechRecognizer, AVAudioRecorder (runtime/vow_voice_apple.m)
     Windows: System.Speech, through PowerShell, and waveIn
     Linux:   espeak-ng; whisper.cpp when VOW_WHISPER_MODEL names a model, else pocketsphinx; arecord
   Speaking aloud and recording ask first under VOW_CONFIRM, and every call is logged under VOW_AUDIT. */
#ifndef VOW_VOICE_H
#define VOW_VOICE_H
#if defined(VOW_VOICE) && !defined(VOW_WASM)

#define VOW_SP_TEXT_MAX 10000
#define VOW_SP_WAV_MAX ((int64_t)64 << 20)

static void vow_sp_put(VowDtBuf *b, const void *p, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->n + n + 1) c *= 2;
        char *q = (char *)realloc(b->p, c); if (!q) return;
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, p, n); b->n += n; b->p[b->n] = 0;
}
static bool vow_sp_slurp(const char *path, VowDtBuf *b) {
    FILE *f = fopen(path, "rb"); if (!f) return false;
    char chunk[65536]; size_t r;
    while ((r = fread(chunk, 1, sizeof chunk, f)) > 0 && (int64_t)b->n < VOW_SP_WAV_MAX) vow_sp_put(b, chunk, r);
    fclose(f);
    return b->n > 0;
}
/* a fresh, empty file name for a WAV in the temporary folder */
static bool vow_sp_tmp(char *path, size_t n) {
#ifdef _WIN32
    static LONG k; char dir[MAX_PATH];
    if (!GetTempPathA(sizeof dir, dir)) return false;
    snprintf(path, n, "%svow-voice-%lu-%lu-%ld.wav", dir, (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount(), (long)InterlockedIncrement(&k));
    return true;
#else
    const char *t = getenv("TMPDIR");
    snprintf(path, n, "%s/vow-voice-XXXXXX.wav", t && *t ? t : "/tmp");
    int fd = mkstemps(path, 4);
    if (fd < 0) return false;
    close(fd);
    return true;
#endif
}

/* ---------- WAV: read any PCM WAV, write 16 kHz mono 16-bit ---------- */
typedef struct { int rate, ch, bits, fmt; const uint8_t *data; size_t n; } VowWav;
static uint32_t vow_sp_r32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t vow_sp_r16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static bool vow_wav_read(const uint8_t *p, size_t n, VowWav *w) {
    memset(w, 0, sizeof *w);
    if (n < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4)) return false;
    bool fmt = false;
    for (size_t at = 12; at + 8 <= n;) {
        uint32_t len = vow_sp_r32(p + at + 4);
        const uint8_t *c = p + at + 8; size_t avail = n - at - 8;
        if (!memcmp(p + at, "fmt ", 4) && len >= 16 && avail >= 16) {
            w->fmt = vow_sp_r16(c); w->ch = vow_sp_r16(c + 2); w->rate = (int)vow_sp_r32(c + 4); w->bits = vow_sp_r16(c + 14);
            if (w->fmt == 0xFFFE && len >= 26 && avail >= 26) w->fmt = vow_sp_r16(c + 24);   /* WAVE_FORMAT_EXTENSIBLE */
            fmt = true;
        } else if (!memcmp(p + at, "data", 4)) {
            w->data = c; w->n = len > avail ? avail : len;                                 /* a recording cut short still plays */
            break;
        }
        if (len > n) break;
        at += 8 + (size_t)len + (len & 1);
    }
    bool pcm = (w->fmt == 1 && (w->bits == 8 || w->bits == 16 || w->bits == 24 || w->bits == 32)) || (w->fmt == 3 && w->bits == 32);
    return fmt && w->data && pcm && w->ch >= 1 && w->ch <= 8 && w->rate >= 4000 && w->rate <= 192000;
}
static double vow_wav_at(const VowWav *w, size_t frame) {            /* one frame, all channels mixed, in -1..1 */
    size_t bps = (size_t)w->bits / 8; const uint8_t *f = w->data + frame * bps * (size_t)w->ch; double s = 0;
    for (int c = 0; c < w->ch; c++, f += bps) {
        if (w->fmt == 3) { float v; memcpy(&v, f, 4); s += v; }
        else if (bps == 1) s += (f[0] - 128) / 128.0;
        else if (bps == 2) s += (int16_t)vow_sp_r16(f) / 32768.0;
        else if (bps == 3) s += (double)((int32_t)((uint32_t)f[0] << 8 | (uint32_t)f[1] << 16 | (uint32_t)f[2] << 24) >> 8) / 8388608.0;
        else s += (int32_t)vow_sp_r32(f) / 2147483648.0;
    }
    s /= w->ch;
    return s > 1 ? 1 : s < -1 ? -1 : s;
}
static void vow_wav16(const VowWav *w, VowDtBuf *out) {
    size_t frames = w->n / ((size_t)w->bits / 8 * (size_t)w->ch);
    size_t m = (size_t)((double)frames * 16000.0 / w->rate);
    uint8_t h[44] = "RIFF....WAVEfmt \x10\0\0\0\x01\0\x01\0\x80\x3e\0\0\0\x7d\0\0\x02\0\x10\0data....";
    uint32_t data = (uint32_t)(m * 2), riff = data + 36;
    memcpy(h + 4, (uint8_t[]){ (uint8_t)riff, (uint8_t)(riff >> 8), (uint8_t)(riff >> 16), (uint8_t)(riff >> 24) }, 4);
    memcpy(h + 40, (uint8_t[]){ (uint8_t)data, (uint8_t)(data >> 8), (uint8_t)(data >> 16), (uint8_t)(data >> 24) }, 4);
    vow_sp_put(out, h, 44);
    for (size_t i = 0; i < m; i++) {                                 /* straight-line resampling: fine for speech */
        double t = (double)i * w->rate / 16000.0; size_t a = (size_t)t; double fr = t - (double)a;
        double v = vow_wav_at(w, a < frames ? a : frames - 1);
        if (a + 1 < frames) v += (vow_wav_at(w, a + 1) - v) * fr;
        int s = (int)lround(v * 32767.0);
        uint8_t le[2] = { (uint8_t)s, (uint8_t)(s >> 8) };
        vow_sp_put(out, le, 2);
    }
}

/* ---------- per platform: say (aloud, or into a WAV file), hear a WAV file, record into a WAV file ---------- */
#if defined(__APPLE__)
bool vow_voice_hear(const char *wav, char **text, char *why);
bool vow_voice_record(int secs, const char *wav, char *why);
#ifdef VOW_IOS
bool vow_voice_say(const char *text, const char *wav, char *why);
static bool vow_sp_say(const char *text, const char *wav, char *why) { return vow_voice_say(text, wav, why); }
#else
static bool vow_sp_say(const char *text, const char *wav, char *why) {
    const char *a1[] = { "/usr/bin/say", "-f", "-", NULL };
    const char *a2[] = { "/usr/bin/say", "-o", wav, "--data-format=LEI16@16000", "-f", "-", NULL };
    int rc = vow_dt_run(wav ? a2 : a1, text, strlen(text), NULL, 600000, false);
    if (rc != 0) snprintf(why, 300, "the system voice did not speak (say ended with %d)", rc);
    return rc == 0;
}
#endif
static bool vow_sp_hear(const char *wav, VowDtBuf *text, char *why) {
    char *t = NULL;
    bool ok = vow_voice_hear(wav, &t, why);
    if (ok && t) vow_sp_put(text, t, strlen(t));
    free(t);
    return ok;
}
static bool vow_sp_rec(int secs, const char *wav, char *why) { return vow_voice_record(secs, wav, why); }

#elif defined(_WIN32)
#include <mmsystem.h>
/* run a PowerShell script (given as -EncodedCommand, so nothing in it is quoted) with VOW_SP_WAV set, text on its
   stdin and its stdout kept; -1 if it did not finish in time */
static int vow_sp_ps(const char *script, const char *in, const char *wav, VowDtBuf *out, DWORD ms) {
    int wn = MultiByteToWideChar(CP_UTF8, 0, script, -1, NULL, 0);
    wchar_t *ws = (wchar_t *)calloc((size_t)wn, sizeof(wchar_t));
    if (!ws) return -1;
    MultiByteToWideChar(CP_UTF8, 0, script, -1, ws, wn);
    const unsigned char *b = (const unsigned char *)ws; size_t bn = (size_t)(wn - 1) * 2;
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t cl = 120 + (bn + 2) / 3 * 4;
    wchar_t *cmd = (wchar_t *)calloc(cl, sizeof(wchar_t));
    if (!cmd) { free(ws); return -1; }
    size_t k = (size_t)swprintf(cmd, cl, L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand ");
    for (size_t i = 0; i < bn; i += 3) {
        unsigned v = (unsigned)b[i] << 16 | (i + 1 < bn ? (unsigned)b[i + 1] << 8 : 0) | (i + 2 < bn ? b[i + 2] : 0);
        cmd[k++] = (wchar_t)A[v >> 18 & 63]; cmd[k++] = (wchar_t)A[v >> 12 & 63];
        cmd[k++] = i + 1 < bn ? (wchar_t)A[v >> 6 & 63] : L'='; cmd[k++] = i + 2 < bn ? (wchar_t)A[v & 63] : L'=';
    }
    cmd[k] = 0; free(ws);
    wchar_t ww[MAX_PATH] = L"";
    if (wav) MultiByteToWideChar(CP_UTF8, 0, wav, -1, ww, MAX_PATH);
    SetEnvironmentVariableW(L"VOW_SP_WAV", wav ? ww : NULL);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE ir, iw, or_, ow;
    if (!CreatePipe(&ir, &iw, &sa, 0)) { free(cmd); return -1; }
    if (!CreatePipe(&or_, &ow, &sa, 0)) { CloseHandle(ir); CloseHandle(iw); free(cmd); return -1; }
    SetHandleInformation(iw, HANDLE_FLAG_INHERIT, 0); SetHandleInformation(or_, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); memset(&pi, 0, sizeof pi);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = ir; si.hStdOutput = ow; si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    BOOL started = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(ir); CloseHandle(ow); free(cmd);
    SetEnvironmentVariableW(L"VOW_SP_WAV", NULL);
    if (!started) { CloseHandle(iw); CloseHandle(or_); return -1; }
    DWORD put;
    if (in && *in) WriteFile(iw, in, (DWORD)strlen(in), &put, NULL);
    CloseHandle(iw);
    DWORD start = GetTickCount(); int rc = -1;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(or_, NULL, 0, NULL, &avail, NULL) && avail) {
            char chunk[4096]; DWORD got = 0;
            if (!ReadFile(or_, chunk, avail < sizeof chunk ? avail : sizeof chunk, &got, NULL) || !got) break;
            vow_sp_put(out, chunk, got);
        }
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            DWORD avail2 = 0; char chunk[4096]; DWORD got = 0;
            while (PeekNamedPipe(or_, NULL, 0, NULL, &avail2, NULL) && avail2 && ReadFile(or_, chunk, avail2 < sizeof chunk ? avail2 : sizeof chunk, &got, NULL) && got)
                vow_sp_put(out, chunk, got);
            DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); rc = (int)code;
            break;
        }
        if (GetTickCount() - start > ms) { TerminateProcess(pi.hProcess, 1); break; }
    }
    CloseHandle(or_); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return rc;
}
/* the script's last words: "ERR:why" on stdout when it fails */
static bool vow_sp_ps_ok(int rc, VowDtBuf *out, const char *what, char *why) {
    if (rc == 0) return true;
    const char *e = out->p ? strstr(out->p, "ERR:") : NULL;
    snprintf(why, 300, "%s%s", e ? "" : what, e ? e + 4 : (rc < 0 ? " (it did not finish)" : ""));
    for (char *q = why; *q; q++) if (*q == '\r' || *q == '\n') *q = ' ';
    return false;
}
static bool vow_sp_say(const char *text, const char *wav, char *why) {
    static const char s[] =
        "$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'; try { Add-Type -AssemblyName System.Speech; "
        "[Console]::InputEncoding = [Text.Encoding]::UTF8; $t = [Console]::In.ReadToEnd(); "
        "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
        "if ($env:VOW_SP_WAV) { $f = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000, "
        "[System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono); "
        "$s.SetOutputToWaveFile($env:VOW_SP_WAV, $f) } else { $s.SetOutputToDefaultAudioDevice() }; "
        "$s.Speak($t); $s.Dispose() } catch { [Console]::Out.Write('ERR:' + $_.Exception.Message); exit 2 }";
    VowDtBuf out = {0};
    bool ok = vow_sp_ps_ok(vow_sp_ps(s, text, wav, &out, 600000), &out, "the system voice did not speak", why);
    free(out.p);
    return ok;
}
static bool vow_sp_hear(const char *wav, VowDtBuf *text, char *why) {
    static const char s[] =
        "$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'; try { Add-Type -AssemblyName System.Speech; "
        "if (-not [System.Speech.Recognition.SpeechRecognitionEngine]::InstalledRecognizers().Count) { "
        "throw 'no speech recognizer is installed (Settings > Time & language > Speech)' }; "
        "$r = New-Object System.Speech.Recognition.SpeechRecognitionEngine; "
        "$r.LoadGrammar((New-Object System.Speech.Recognition.DictationGrammar)); $r.SetInputToWaveFile($env:VOW_SP_WAV); "
        "$o = @(); $n = 0; while ($true) { try { $x = $r.Recognize() } catch { if ($n -eq 0) { throw }; break }; "
        "$n++; if (-not $x) { break }; $o += $x.Text }; $r.Dispose(); "      /* the end of the file throws, not null */
        "[Console]::OutputEncoding = [Text.Encoding]::UTF8; [Console]::Out.Write(($o -join ' ')) } "
        "catch { [Console]::Out.Write('ERR:' + $_.Exception.Message); exit 2 }";
    VowDtBuf out = {0};
    int rc = vow_sp_ps(s, NULL, wav, &out, 600000);
    bool ok = vow_sp_ps_ok(rc, &out, "speech recognition did not run", why);
    if (ok && out.n) vow_sp_put(text, out.p, out.n);
    free(out.p);
    return ok;
}
static bool vow_sp_rec(int secs, const char *wav, char *why) {
    WAVEFORMATEX f; memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 1; f.nSamplesPerSec = 16000; f.wBitsPerSample = 16;
    f.nBlockAlign = 2; f.nAvgBytesPerSec = 32000;
    HWAVEIN h; MMRESULT r = waveInOpen(&h, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) { snprintf(why, 300, "no microphone to record from (waveInOpen: %u)", (unsigned)r); return false; }
    WAVEHDR hd; memset(&hd, 0, sizeof hd);
    hd.dwBufferLength = (DWORD)secs * 32000; hd.lpData = (LPSTR)malloc(hd.dwBufferLength);
    bool ok = hd.lpData && waveInPrepareHeader(h, &hd, sizeof hd) == MMSYSERR_NOERROR && waveInAddBuffer(h, &hd, sizeof hd) == MMSYSERR_NOERROR
              && waveInStart(h) == MMSYSERR_NOERROR;
    DWORD start = GetTickCount();
    while (ok && !(hd.dwFlags & WHDR_DONE) && GetTickCount() - start < (DWORD)secs * 1000 + 5000) Sleep(20);
    waveInStop(h); waveInReset(h);
    if (ok) {
        VowWav w = { 16000, 1, 16, 1, (const uint8_t *)hd.lpData, hd.dwBytesRecorded };
        VowDtBuf b = {0}; vow_wav16(&w, &b);
        FILE *o = fopen(wav, "wb"); ok = o && fwrite(b.p, 1, b.n, o) == b.n; if (o) fclose(o);
        free(b.p);
    } else snprintf(why, 300, "the microphone would not record");
    waveInUnprepareHeader(h, &hd, sizeof hd); waveInClose(h); free(hd.lpData);
    return ok;
}

#else   /* Linux and the BSDs */
static bool vow_sp_say(const char *text, const char *wav, char *why) {
    const char *prog = vow_dt_have("espeak-ng") ? "espeak-ng" : vow_dt_have("espeak") ? "espeak" : NULL;
    if (!prog) { snprintf(why, 300, "needs espeak-ng to speak (sudo apt install espeak-ng)"); return false; }
    const char *a1[] = { prog, "--stdin", NULL };
    const char *a2[] = { prog, "--stdin", "-w", wav, NULL };
    int rc = vow_dt_run(wav ? a2 : a1, text, strlen(text), NULL, 600000, false);
    if (rc != 0) snprintf(why, 300, "%s did not speak (it ended with %d)", prog, rc);
    return rc == 0;
}
/* the "t" fields of pocketsphinx's JSON lines, joined with spaces */
static void vow_sp_json_t(const char *s, VowDtBuf *text) {
    for (const char *p = strstr(s, "\"t\":"); p; p = strstr(p, "\"t\":")) {
        p += 4; while (*p == ' ') p++;
        if (*p++ != '"') continue;
        if (text->n) vow_sp_put(text, " ", 1);
        for (; *p && *p != '"'; p++) {
            char c = *p;
            if (c == '\\' && p[1]) { p++; c = *p == 'n' ? ' ' : *p == 'u' ? '?' : *p; if (*p == 'u') { int k = 0; while (k < 4 && p[1]) { p++; k++; } } }
            vow_sp_put(text, &c, 1);
        }
    }
}
static bool vow_sp_hear(const char *wav, VowDtBuf *text, char *why) {
    const char *model = getenv("VOW_WHISPER_MODEL");
    const char *wh = vow_dt_have("whisper-cli") ? "whisper-cli" : vow_dt_have("whisper-cpp") ? "whisper-cpp" : NULL;
    VowDtBuf out = {0}; int rc;
    if (model && *model && wh) {
        const char *a[] = { wh, "-m", model, "-f", wav, "-nt", "-np", NULL };
        rc = vow_dt_run(a, NULL, 0, &out, 600000, false);
        if (rc == 0 && out.n) { size_t i = 0; while (i < out.n && (out.p[i] == ' ' || out.p[i] == '\n')) i++; vow_sp_put(text, out.p + i, out.n - i); }
    } else if (vow_dt_have("pocketsphinx")) {
        const char *a[] = { "pocketsphinx", "single", wav, NULL };
        rc = vow_dt_run(a, NULL, 0, &out, 600000, false);
        if (rc == 0 && out.n) { vow_sp_put(&out, "", 0); vow_sp_json_t(out.p, text); }
    } else {
        snprintf(why, 300, "needs pocketsphinx (sudo apt install pocketsphinx pocketsphinx-en-us), or whisper.cpp with VOW_WHISPER_MODEL set to a model file");
        return false;
    }
    free(out.p);
    if (rc != 0) snprintf(why, 300, "speech recognition did not run (it ended with %d)", rc);
    return rc == 0;
}
static bool vow_sp_rec(int secs, const char *wav, char *why) {
    if (!vow_dt_have("arecord")) { snprintf(why, 300, "needs arecord to record (sudo apt install alsa-utils)"); return false; }
    char d[16]; snprintf(d, sizeof d, "%d", secs);
    const char *a[] = { "arecord", "-q", "-f", "S16_LE", "-r", "16000", "-c", "1", "-d", d, wav, NULL };
    int rc = vow_dt_run(a, NULL, 0, NULL, secs * 1000 + 15000, false);
    if (rc != 0) snprintf(why, 300, "no microphone to record from (arecord ended with %d)", rc);
    return rc == 0;
}
#endif

/* ---------- the library functions ---------- */
static char *vow_sp_text(VS_u8 t, const char *fn, VOW_LOCP) {
    if (t.len > VOW_SP_TEXT_MAX || vow_dt_has_nul(t)) {
        char m[120]; snprintf(m, sizeof m, "%s: the text is at most %d bytes", fn, VOW_SP_TEXT_MAX); vow_panic(m, vf_, vl_);
    }
    return vow_dt_cstr(t);
}
static VS_u8 vow_sp_out(VowArena *a, const char *p, size_t n, VOW_LOCP) {
    VS_u8 r = vow_str_new(a, (int64_t)n, vf_, vl_);
    if (n) memcpy(r.ptr, p, n);
    return r;
}
static bool vow_sp_speak(VS_u8 text, VOW_LOCP) {
    char *t = vow_sp_text(text, "speak", vf_, vl_), why[300] = "", detail[120];
    snprintf(detail, sizeof detail, "%.100s", t ? t : "");
    if (!vow_dt_allow("speak", detail)) { free(t); vow_flush(); fprintf(stderr, "speak: declined\n"); return false; }
    bool ok = t && vow_sp_say(t, NULL, why);
    if (!ok) { vow_flush(); fprintf(stderr, "speak: %s\n", why); }
    free(t);
    return vow_dt_done("speak", detail, ok);
}
/* a file the platform wrote, read back and made 16 kHz mono 16-bit */
static VS_u8 vow_sp_back(VowArena *a, const char *path, char *why, VOW_LOCP) {
    VowDtBuf raw = {0}, b = {0}; VowWav w;
    if (vow_sp_slurp(path, &raw) && vow_wav_read((const uint8_t *)raw.p, raw.n, &w)) vow_wav16(&w, &b);
    else if (!*why) snprintf(why, 300, "no sound came back");
    VS_u8 r = vow_sp_out(a, b.p, b.n, vf_, vl_);
    free(raw.p); free(b.p);
    return r;
}
static VS_u8 vow_sp_wav(VowArena *a, VS_u8 text, VOW_LOCP) {
    char *t = vow_sp_text(text, "speech_wav", vf_, vl_), why[300] = "", path[1024];
    VS_u8 r = { (uint8_t *)"", 0 };
    if (!vow_sp_tmp(path, sizeof path)) snprintf(why, 300, "cannot make a temporary file");
    else {
        if (t && vow_sp_say(t, path, why)) r = vow_sp_back(a, path, why, vf_, vl_);
        remove(path);
    }
    if (!r.len) { vow_flush(); fprintf(stderr, "speech_wav: %s\n", why); }
    char detail[120]; snprintf(detail, sizeof detail, "%.100s", t ? t : "");
    free(t);
    vow_dt_done("speech_wav", detail, r.len > 0);
    return r;
}
static VS_u8 vow_sp_transcribe(VowArena *a, VS_u8 wav, VOW_LOCP) {
    VowWav w;
    if (wav.len > VOW_SP_WAV_MAX || !vow_wav_read(wav.ptr, (size_t)wav.len, &w)) vow_panic("transcribe: the audio is not a PCM WAV of at most 64 MiB", vf_, vl_);
    char why[300] = "", path[1024]; VowDtBuf b = {0}, text = {0}; bool ok = false;
    vow_wav16(&w, &b);
    if (!vow_sp_tmp(path, sizeof path)) snprintf(why, 300, "cannot make a temporary file");
    else {
        FILE *f = fopen(path, "wb");
        if (f && fwrite(b.p, 1, b.n, f) == b.n) { fclose(f); f = NULL; ok = vow_sp_hear(path, &text, why); }
        else snprintf(why, 300, "cannot write a temporary file");
        if (f) fclose(f);
        remove(path);
    }
    if (!ok) { vow_flush(); fprintf(stderr, "transcribe: %s\n", why); }
    size_t s = 0, e = text.n;
    while (s < e && (text.p[s] == ' ' || text.p[s] == '\n' || text.p[s] == '\r')) s++;
    while (e > s && (text.p[e - 1] == ' ' || text.p[e - 1] == '\n' || text.p[e - 1] == '\r')) e--;
    VS_u8 r = vow_sp_out(a, text.p ? text.p + s : "", e - s, vf_, vl_);
    char detail[64]; snprintf(detail, sizeof detail, "%lld bytes", (long long)wav.len);
    vow_dt_done("transcribe", detail, ok);
    free(b.p); free(text.p);
    return r;
}
static VS_u8 vow_sp_record(VowArena *a, int64_t seconds, VOW_LOCP) {
    if (seconds < 1 || seconds > 600) vow_panic("record_audio: seconds is 1 to 600", vf_, vl_);
    char detail[64], why[300] = "", path[1024]; snprintf(detail, sizeof detail, "%lld seconds from the microphone", (long long)seconds);
    VS_u8 r = { (uint8_t *)"", 0 };
    if (!vow_dt_allow("record_audio", detail)) { vow_flush(); fprintf(stderr, "record_audio: declined\n"); return r; }
    if (!vow_sp_tmp(path, sizeof path)) snprintf(why, 300, "cannot make a temporary file");
    else {
        if (vow_sp_rec((int)seconds, path, why)) r = vow_sp_back(a, path, why, vf_, vl_);
        remove(path);
    }
    if (!r.len) { vow_flush(); fprintf(stderr, "record_audio: %s\n", why); }
    vow_dt_done("record_audio", detail, r.len > 0);
    return r;
}

#endif
#endif
