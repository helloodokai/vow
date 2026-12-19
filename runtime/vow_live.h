/* vow_live.h - a live voice conversation with a realtime model: realtime_open, realtime_listen, realtime_say,
   realtime_next, realtime_close.

   realtime_open connects over a WebSocket (runtime/vow_serve.h) to an OpenAI-compatible realtime endpoint:
   VOW_REALTIME_URL, else wss://api.openai.com/v1/realtime?model=gpt-realtime, with OPENAI_API_KEY (no key is
   needed for a server on this machine). The model's spoken reply plays as it arrives (Speech), and its words come
   back as "reply" events. realtime_listen streams the microphone to the model (Microphone); the model hears when
   you stop talking and answers. realtime_say sends typed text instead. While the reply plays the microphone is
   not sent, so the model does not hear itself through the speakers.

   One thread per conversation owns the socket; capture and playback have their own (or the system's):
     macOS:   AudioQueue (AudioToolbox)
     Windows: waveIn and waveOut
     Linux:   arecord and aplay (alsa-utils)
   iOS has no libcurl, so building for it stops with E0597.
   Audio both ways is 24 kHz mono 16-bit PCM, base64 in the JSON events.

   Record and replay, like every Model call: VOW_MODEL_CASSETTE=file with VOW_MODEL_MODE=record keeps the
   conversation's events (the words, not the sound) under a key made from the instructions; with the cassette
   alone the conversation replays from it with no network, microphone or speakers, and "closed" comes at its end.
   A typed realtime_say is part of the recording: replay waits for the program to say the same thing there.
   VOW_CONFIRM asks before a conversation starts and before the microphone is streamed; VOW_AUDIT logs both. */
#ifndef VOW_LIVE_H
#define VOW_LIVE_H
#if defined(VOW_LIVE) && !defined(VOW_WASM) && !defined(VOW_IOS)

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#elif defined(_WIN32)
#include <mmsystem.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <signal.h>
extern char **environ;
#endif

#define VOW_LIVE_RATE 24000
#define VOW_LIVE_CHUNK 4800                  /* 100 ms of sound, in bytes */
#define VOW_LIVE_TEXT_MAX 100000
#define VOW_LIVE_MAX 8

typedef struct {
    pthread_mutex_t mu; pthread_cond_t cv;
    VowMB out;              /* messages to send, each a 4-byte length and then the JSON */
    VowMB ev;               /* events for realtime_next: a kind byte, a 4-byte length, the text */
    VowMB play;             /* sound to play */
    int64_t sounding;       /* when sound last played: the microphone waits a moment after */
    bool ended, stop;       /* ended: the connection is over (why says why, if it failed) */
    char why[400];
    int mode;               /* 0 live, 1 replay, 2 record */
    char key[20];
    VowMB tape;             /* record: the events, one per line, and "> say text" where the program typed */
    char *rec; size_t at;   /* replay: the recording, and how far it has played */
    VowMB said;             /* replay: what realtime_say said that the recording has not reached, each 4-byte length + text */
    VowWsc w; pthread_t th; bool th_on;
    bool out_on, in_on, mute;   /* mute: sound could not play, so only the words come */
#if defined(__APPLE__)
    AudioQueueRef oq, iq;
#elif defined(_WIN32)
    HWAVEOUT wo; HWAVEIN wi; pthread_t oth, ith; volatile bool odone, idone;
#else
    pid_t opid, ipid; int ofd, ifd; pthread_t oth, ith; int istate;
#endif
} VowLive;
static VowLive *vow_lives[VOW_LIVE_MAX];

/* ---------- helpers: base64, the event queue, the sound queue ---------- */
static size_t vow_live_unb64(const char *s, size_t n, uint8_t *out) {
    static int8_t t[256]; static bool ready;
    if (!ready) {
        memset(t, -1, sizeof t);
        const char *a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; i++) t[(uint8_t)a[i]] = (int8_t)i;
        ready = true;
    }
    uint32_t acc = 0; int bits = 0; size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        int v = t[(uint8_t)s[i]]; if (v < 0) continue;
        acc = acc << 6 | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; out[k++] = (uint8_t)(acc >> bits); }
    }
    return k;
}
/* call with L->mu held */
static void vow_live_event(VowLive *L, char kind, const char *p, size_t n) {
    uint32_t len = (uint32_t)n;
    vmb_put(&L->ev, &kind, 1); vmb_put(&L->ev, &len, 4); vmb_put(&L->ev, p, n);
    pthread_cond_broadcast(&L->cv);
}
static void vow_live_send(VowLive *L, VowMB *m) {
    uint32_t len = (uint32_t)m->n;
    pthread_mutex_lock(&L->mu);
    vmb_put(&L->out, &len, 4); vmb_put(&L->out, m->p, m->n);
    pthread_mutex_unlock(&L->mu);
}
/* playback: the next n bytes to play, silence when nothing is waiting */
static void vow_live_take(VowLive *L, uint8_t *dst, size_t n) {
    pthread_mutex_lock(&L->mu);
    size_t k = L->play.n < n ? L->play.n : n;
    if (k) { memcpy(dst, L->play.p, k); vmb_drop(&L->play, k); L->sounding = vow_http_now_ms(); }
    pthread_mutex_unlock(&L->mu);
    memset(dst + k, 0, n - k);
}
/* capture: sound from the microphone, sent unless a reply is playing (or just played) */
static void vow_live_heard(VowLive *L, const uint8_t *pcm, size_t n) {
    if (!n) return;
    pthread_mutex_lock(&L->mu);
    bool quiet = !L->play.n && vow_http_now_ms() - L->sounding > 600 && !L->ended;
    pthread_mutex_unlock(&L->mu);
    if (!quiet) return;
    char *b = (char *)malloc(4 * ((n + 2) / 3) + 1);
    if (!b) return;
    vow_b64_raw(pcm, n, b);
    VowMB m = {0};
    vmb_str(&m, "{\"type\":\"input_audio_buffer.append\",\"audio\":\""); vmb_str(&m, b); vmb_str(&m, "\"}");
    free(b);
    vow_live_send(L, &m); vmb_free(&m);
}

/* ---------- per platform: start and stop playback (pulling from vow_live_take) and capture (to vow_live_heard) ---------- */
#if defined(__APPLE__)
static AudioStreamBasicDescription vow_live_fmt(void) {
    AudioStreamBasicDescription f; memset(&f, 0, sizeof f);
    f.mSampleRate = VOW_LIVE_RATE; f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
    f.mBytesPerPacket = 2; f.mFramesPerPacket = 1; f.mBytesPerFrame = 2; f.mChannelsPerFrame = 1; f.mBitsPerChannel = 16;
    return f;
}
static void vow_live_out_cb(void *ud, AudioQueueRef q, AudioQueueBufferRef b) {
    vow_live_take((VowLive *)ud, (uint8_t *)b->mAudioData, VOW_LIVE_CHUNK / 2);
    b->mAudioDataByteSize = VOW_LIVE_CHUNK / 2;
    AudioQueueEnqueueBuffer(q, b, 0, NULL);
}
static bool vow_live_out_start(VowLive *L, char *why) {
    AudioStreamBasicDescription f = vow_live_fmt();
    OSStatus st = AudioQueueNewOutput(&f, vow_live_out_cb, L, NULL, kCFRunLoopCommonModes, 0, &L->oq);
    for (int i = 0; st == 0 && i < 3; i++) {
        AudioQueueBufferRef b;
        st = AudioQueueAllocateBuffer(L->oq, VOW_LIVE_CHUNK / 2, &b);
        if (!st) vow_live_out_cb(L, L->oq, b);
    }
    if (!st) st = AudioQueueStart(L->oq, NULL);
    if (st) { if (L->oq) AudioQueueDispose(L->oq, true); L->oq = NULL; snprintf(why, 300, "cannot play sound (AudioQueue: %d)", (int)st); }
    return st == 0;
}
static void vow_live_out_stop(VowLive *L) { AudioQueueStop(L->oq, true); AudioQueueDispose(L->oq, true); L->oq = NULL; }
static void vow_live_in_cb(void *ud, AudioQueueRef q, AudioQueueBufferRef b, const AudioTimeStamp *t, UInt32 np, const AudioStreamPacketDescription *pd) {
    (void)t; (void)np; (void)pd;
    vow_live_heard((VowLive *)ud, (const uint8_t *)b->mAudioData, b->mAudioDataByteSize);
    AudioQueueEnqueueBuffer(q, b, 0, NULL);
}
static bool vow_live_in_start(VowLive *L, char *why) {
    AudioStreamBasicDescription f = vow_live_fmt();
    OSStatus st = AudioQueueNewInput(&f, vow_live_in_cb, L, NULL, kCFRunLoopCommonModes, 0, &L->iq);
    for (int i = 0; st == 0 && i < 3; i++) {
        AudioQueueBufferRef b;
        st = AudioQueueAllocateBuffer(L->iq, VOW_LIVE_CHUNK, &b);
        if (!st) st = AudioQueueEnqueueBuffer(L->iq, b, 0, NULL);
    }
    if (!st) st = AudioQueueStart(L->iq, NULL);
    if (st) { if (L->iq) AudioQueueDispose(L->iq, true); L->iq = NULL; snprintf(why, 300, "no microphone to listen with (AudioQueue: %d)", (int)st); }
    return st == 0;
}
static void vow_live_in_stop(VowLive *L) { AudioQueueStop(L->iq, true); AudioQueueDispose(L->iq, true); L->iq = NULL; }

#elif defined(_WIN32)
static WAVEFORMATEX vow_live_fmt(void) {
    WAVEFORMATEX f; memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 1; f.nSamplesPerSec = VOW_LIVE_RATE; f.wBitsPerSample = 16;
    f.nBlockAlign = 2; f.nAvgBytesPerSec = VOW_LIVE_RATE * 2;
    return f;
}
static void *vow_live_out_main(void *p) {
    VowLive *L = (VowLive *)p; WAVEHDR h[3]; char data[3][VOW_LIVE_CHUNK / 2];
    memset(h, 0, sizeof h);
    for (int i = 0; i < 3; i++) { h[i].lpData = data[i]; h[i].dwBufferLength = VOW_LIVE_CHUNK / 2; h[i].dwFlags = WHDR_DONE; }
    while (!L->odone) {
        for (int i = 0; i < 3; i++) if (h[i].dwFlags & WHDR_DONE) {
            if (h[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(L->wo, &h[i], sizeof h[i]);
            vow_live_take(L, (uint8_t *)h[i].lpData, VOW_LIVE_CHUNK / 2);
            h[i].dwFlags = 0;
            if (waveOutPrepareHeader(L->wo, &h[i], sizeof h[i]) || waveOutWrite(L->wo, &h[i], sizeof h[i])) { L->odone = true; break; }
        }
        Sleep(10);
    }
    waveOutReset(L->wo);
    for (int i = 0; i < 3; i++) if (h[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(L->wo, &h[i], sizeof h[i]);
    return NULL;
}
static bool vow_live_out_start(VowLive *L, char *why) {
    WAVEFORMATEX f = vow_live_fmt();
    MMRESULT r = waveOutOpen(&L->wo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) { snprintf(why, 300, "cannot play sound (waveOutOpen: %u)", (unsigned)r); return false; }
    L->odone = false;
    if (pthread_create(&L->oth, NULL, vow_live_out_main, L) != 0) { waveOutClose(L->wo); snprintf(why, 300, "cannot play sound (no thread)"); return false; }
    return true;
}
static void vow_live_out_stop(VowLive *L) { L->odone = true; pthread_join(L->oth, NULL); waveOutClose(L->wo); }
static void *vow_live_in_main(void *p) {
    VowLive *L = (VowLive *)p; WAVEHDR h[4]; char data[4][VOW_LIVE_CHUNK];
    memset(h, 0, sizeof h);
    for (int i = 0; i < 4; i++) {
        h[i].lpData = data[i]; h[i].dwBufferLength = VOW_LIVE_CHUNK;
        waveInPrepareHeader(L->wi, &h[i], sizeof h[i]); waveInAddBuffer(L->wi, &h[i], sizeof h[i]);
    }
    waveInStart(L->wi);
    while (!L->idone) {
        for (int i = 0; i < 4; i++) if (h[i].dwFlags & WHDR_DONE) {
            vow_live_heard(L, (const uint8_t *)h[i].lpData, h[i].dwBytesRecorded);
            waveInUnprepareHeader(L->wi, &h[i], sizeof h[i]);
            h[i].dwFlags = 0; h[i].dwBytesRecorded = 0;
            waveInPrepareHeader(L->wi, &h[i], sizeof h[i]); waveInAddBuffer(L->wi, &h[i], sizeof h[i]);
        }
        Sleep(10);
    }
    waveInStop(L->wi); waveInReset(L->wi);
    for (int i = 0; i < 4; i++) waveInUnprepareHeader(L->wi, &h[i], sizeof h[i]);
    return NULL;
}
static bool vow_live_in_start(VowLive *L, char *why) {
    WAVEFORMATEX f = vow_live_fmt();
    MMRESULT r = waveInOpen(&L->wi, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) { snprintf(why, 300, "no microphone to listen with (waveInOpen: %u)", (unsigned)r); return false; }
    L->idone = false;
    if (pthread_create(&L->ith, NULL, vow_live_in_main, L) != 0) { waveInClose(L->wi); snprintf(why, 300, "no microphone to listen with (no thread)"); return false; }
    return true;
}
static void vow_live_in_stop(VowLive *L) { L->idone = true; pthread_join(L->ith, NULL); waveInClose(L->wi); }

#else   /* Linux and the BSDs: aplay and arecord, raw 24 kHz mono 16-bit through a pipe */
static pid_t vow_live_spawn(const char *prog, bool reading, int *fd) {
    char *argv[] = { (char *)prog, "-q", "-t", "raw", "-f", "S16_LE", "-r", "24000", "-c", "1", NULL };
    int p[2]; if (pipe(p)) return -1;
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, reading ? p[1] : p[0], reading ? 1 : 0);
    posix_spawn_file_actions_addclose(&fa, p[0]); posix_spawn_file_actions_addclose(&fa, p[1]);
    pid_t pid;
    int rc = posix_spawnp(&pid, prog, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(reading ? p[1] : p[0]);
    if (rc) { close(reading ? p[0] : p[1]); return -1; }
    *fd = reading ? p[0] : p[1];
    fcntl(*fd, F_SETFD, FD_CLOEXEC);
    return pid;
}
static void vow_live_reap(pid_t pid, int fd) { close(fd); kill(pid, SIGTERM); waitpid(pid, NULL, 0); }
static void *vow_live_out_main(void *p) {
    VowLive *L = (VowLive *)p; uint8_t b[VOW_LIVE_CHUNK / 2];
    sigset_t s; sigemptyset(&s); sigaddset(&s, SIGPIPE); pthread_sigmask(SIG_BLOCK, &s, NULL);   /* aplay gone: write fails, no signal */
    for (;;) {
        pthread_mutex_lock(&L->mu); bool stop = !L->out_on; pthread_mutex_unlock(&L->mu);
        if (stop) break;
        vow_live_take(L, b, sizeof b);
        size_t at = 0;
        while (at < sizeof b) { ssize_t w = write(L->ofd, b + at, sizeof b - at); if (w <= 0 && errno != EINTR) break; if (w > 0) at += (size_t)w; }
        if (at < sizeof b) {
            pthread_mutex_lock(&L->mu); bool on = L->out_on; L->mute = true; L->play.n = 0; pthread_mutex_unlock(&L->mu);
            if (on) fprintf(stderr, "realtime: cannot play sound (aplay stopped)\n");
            break;
        }
    }
    return NULL;
}
static bool vow_live_out_start(VowLive *L, char *why) {
    if (!vow_dt_have("aplay")) { snprintf(why, 300, "needs aplay to play sound (sudo apt install alsa-utils)"); return false; }
    L->opid = vow_live_spawn("aplay", false, &L->ofd);
    if (L->opid < 0) { snprintf(why, 300, "cannot play sound (aplay did not start)"); return false; }
    L->out_on = true;
    if (pthread_create(&L->oth, NULL, vow_live_out_main, L) != 0) { vow_live_reap(L->opid, L->ofd); snprintf(why, 300, "cannot play sound (no thread)"); return false; }
    return true;
}
static void vow_live_out_stop(VowLive *L) {
    pthread_mutex_lock(&L->mu); L->out_on = false; pthread_mutex_unlock(&L->mu);
    kill(L->opid, SIGTERM);                    /* a write waiting on a full pipe ends now */
    pthread_join(L->oth, NULL); vow_live_reap(L->opid, L->ofd);
}
static void *vow_live_in_main(void *p) {
    VowLive *L = (VowLive *)p; uint8_t b[VOW_LIVE_CHUNK];
    for (;;) {
        size_t at = 0;
        while (at < sizeof b) { ssize_t r = read(L->ifd, b + at, sizeof b - at); if (r <= 0 && errno != EINTR) break; if (r > 0) at += (size_t)r; }
        pthread_mutex_lock(&L->mu);
        if (L->istate == 0) { L->istate = at ? 1 : -1; pthread_cond_broadcast(&L->cv); }
        bool on = L->in_on; pthread_mutex_unlock(&L->mu);
        if (!at || !on) break;
        vow_live_heard(L, b, at);
        if (at < sizeof b) break;
    }
    return NULL;
}
static bool vow_live_in_start(VowLive *L, char *why) {
    if (!vow_dt_have("arecord")) { snprintf(why, 300, "needs arecord to listen (sudo apt install alsa-utils)"); return false; }
    L->ipid = vow_live_spawn("arecord", true, &L->ifd);
    if (L->ipid < 0) { snprintf(why, 300, "no microphone to listen with (arecord did not start)"); return false; }
    L->istate = 0; L->in_on = true;
    if (pthread_create(&L->ith, NULL, vow_live_in_main, L) != 0) { vow_live_reap(L->ipid, L->ifd); snprintf(why, 300, "no microphone to listen with (no thread)"); return false; }
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 3;   /* the first sound, or arecord giving up */
    pthread_mutex_lock(&L->mu);
    while (L->istate == 0 && pthread_cond_timedwait(&L->cv, &L->mu, &until) == 0) {}
    bool ok = L->istate >= 0; if (!ok) L->in_on = false;
    pthread_mutex_unlock(&L->mu);
    if (!ok) { pthread_join(L->ith, NULL); vow_live_reap(L->ipid, L->ifd); snprintf(why, 300, "no microphone to listen with (arecord stopped)"); }
    return ok;
}
static void vow_live_in_stop(VowLive *L) {
    pthread_mutex_lock(&L->mu); L->in_on = false; pthread_mutex_unlock(&L->mu);
    kill(L->ipid, SIGTERM);
    pthread_join(L->ith, NULL); vow_live_reap(L->ipid, L->ifd);
}
#endif

/* ---------- what the model sends ---------- */
static void vow_live_cry(const char *what, VS_u8 m) {
    fprintf(stderr, "realtime: %s%.*s\n", what, (int)(m.len > 300 ? 300 : m.len), (const char *)m.ptr);
}
/* one server event: words become events, sound is queued to play. Runs on the conversation's thread, or in
   realtime_next when replaying */
static void vow_live_server(VowLive *L, VowArena *a, const char *p, size_t n) {
    VS_u8 d = { (uint8_t *)p, (int64_t)n };
    if (!vow_json_valid(d, "realtime", 0)) return;
    VowMark mk = vow_arena_mark(a);
    VS_u8 ty = ai_str(a, d, "type", "realtime", 0);
    bool sound = ai_eq(ty, "response.output_audio.delta") || ai_eq(ty, "response.audio.delta");
    if (sound && L->mode != 1 && !L->mute) {                  /* replay has no sound; no speakers: the words still come */
        VS_u8 b = ai_str(a, d, "delta", "realtime", 0);
        uint8_t *pcm = (uint8_t *)malloc((size_t)b.len * 3 / 4 + 3);
        size_t k = pcm ? vow_live_unb64((const char *)b.ptr, (size_t)b.len, pcm) : 0;
        if (k && !L->out_on) {
            char why[300] = "";
            L->out_on = vow_live_out_start(L, why);
            if (!L->out_on) { L->mute = true; vow_live_cry(why, vow_lit("")); }
        }
        pthread_mutex_lock(&L->mu);
        if (k && !L->mute) vmb_put(&L->play, pcm, k);
        pthread_mutex_unlock(&L->mu);
        free(pcm);
    }
    pthread_mutex_lock(&L->mu);
    if (L->mode == 2 && !sound) { vmb_put(&L->tape, p, n); vmb_put(&L->tape, "\n", 1); }
    if (ai_eq(ty, "response.output_audio_transcript.delta") || ai_eq(ty, "response.audio_transcript.delta") ||
        ai_eq(ty, "response.output_text.delta") || ai_eq(ty, "response.text.delta")) {
        VS_u8 t = ai_str(a, d, "delta", "realtime", 0);
        if (t.len) vow_live_event(L, 'r', (const char *)t.ptr, (size_t)t.len);
    } else if (ai_eq(ty, "conversation.item.input_audio_transcription.completed")) {
        VS_u8 t = ai_str(a, d, "transcript", "realtime", 0);
        size_t s = 0, e = (size_t)t.len;
        while (s < e && isspace(t.ptr[s])) s++;
        while (e > s && isspace(t.ptr[e - 1])) e--;
        if (e > s) vow_live_event(L, 'h', (const char *)t.ptr + s, e - s);
    } else if (ai_eq(ty, "response.done")) {
        vow_live_event(L, 'd', "", 0);
    } else if (ai_eq(ty, "input_audio_buffer.speech_started")) {
        L->play.n = 0;                                          /* you spoke over the reply: it stops */
    }
    pthread_mutex_unlock(&L->mu);
    if (ai_eq(ty, "response.done")) {
        vow_ai_usage(vow_json_i64(d, ai_cs("response.usage.input_tokens"), 0, "realtime", 0),
                     vow_json_i64(d, ai_cs("response.usage.output_tokens"), 0, "realtime", 0));
        if (ai_eq(ai_str(a, d, "response.status", "realtime", 0), "failed"))
            vow_live_cry("the reply failed: ", ai_str(a, d, "response.status_details.error.message", "realtime", 0));
    } else if (ai_eq(ty, "error")) vow_live_cry("", ai_str(a, d, "error.message", "realtime", 0));
    vow_arena_reset(a, mk);
}
/* the conversation's thread: sends what is queued, reads what arrives, until realtime_close or the end */
static void *vow_live_main(void *p) {
    VowLive *L = (VowLive *)p;
    VowArena a = vow_arena_new(); VowMark m0 = vow_arena_mark(&a);
    VowMB msg = {0}, out = {0};
    for (;;) {
        pthread_mutex_lock(&L->mu);
        bool stop = L->stop;
        VowMB t = L->out; L->out = out; out = t;                      /* take the queue, hand back an empty one */
        pthread_mutex_unlock(&L->mu);
        /* what has arrived first: a model that answers and hangs up while the microphone still has sound to send
           would otherwise lose its answer to the failed send */
        int r = 0;
        while (!stop && (r = vow_wsc_recv(&L->w, 0, &msg)) > 0) vow_live_server(L, &a, msg.p, msg.n);
        bool ok = r == 0;
        for (size_t at = 0; ok && at + 4 <= out.n;) {
            uint32_t len; memcpy(&len, out.p + at, 4);
            ok = vow_wsc_send(&L->w, out.p + at + 4, len); at += 4 + (size_t)len;
        }
        out.n = 0;
        if (stop) break;
        if (ok) r = vow_wsc_recv(&L->w, 20, &msg);
        else if (r == 0) while ((r = vow_wsc_recv(&L->w, 200, &msg)) > 0) vow_live_server(L, &a, msg.p, msg.n);   /* the send failed: what is left */
        if (r > 0) vow_live_server(L, &a, msg.p, msg.n);
        if (r < 0 || !ok) {
            if (r >= 0) vow_wsc_shut(&L->w);                      /* recv shuts the connection when it ends it */
            pthread_mutex_lock(&L->mu);
            if (!L->stop) snprintf(L->why, sizeof L->why, "the connection to the model ended");
            L->ended = true; pthread_cond_broadcast(&L->cv);
            pthread_mutex_unlock(&L->mu);
            break;
        }
    }
    vmb_free(&msg); vmb_free(&out);
    vow_http_thread_done();
    vow_arena_reset(&a, m0); free(a.cur); free(a.spare);
    return NULL;
}

/* ---------- the library functions ---------- */
static VowLive *vow_live_get(int64_t h) { return h >= 1 && h <= VOW_LIVE_MAX ? vow_lives[h - 1] : NULL; }
static void vow_live_text(VS_u8 t, const char *fn, VOW_LOCP) {
    if (t.len > VOW_LIVE_TEXT_MAX) {
        char m[120]; snprintf(m, sizeof m, "%s: the text is at most %d bytes", fn, VOW_LIVE_TEXT_MAX); vow_panic(m, vf_, vl_);
    }
}
static int64_t vow_live_open(VS_u8 instructions, VOW_LOCP) {
    vow_live_text(instructions, "realtime_open", vf_, vl_);
    int slot = -1; for (int i = 0; i < VOW_LIVE_MAX; i++) if (!vow_lives[i]) { slot = i; break; }
    if (slot < 0) vow_panic("realtime_open: too many conversations open at once; close one with realtime_close", vf_, vl_);
    VowLive *L = (VowLive *)calloc(1, sizeof *L);
    if (!L) vow_panic("realtime_open: out of memory", vf_, vl_);
    pthread_mutex_init(&L->mu, NULL); pthread_cond_init(&L->cv, NULL);
    vow_lives[slot] = L;
    uint64_t k = vow_fnv((const uint8_t *)"realtime\x1f", 9, 1469598103934665603ULL);
    snprintf(L->key, sizeof L->key, "%016llx", (unsigned long long)vow_fnv(instructions.ptr, instructions.len, k));
    L->mode = vow_ai_mode();
    const char *url = getenv("VOW_REALTIME_URL");
    if (!url || !*url) url = "wss://api.openai.com/v1/realtime?model=gpt-realtime";
    char hu[4096], detail[200];
    snprintf(detail, sizeof detail, "a live voice conversation with %.150s", L->mode == 1 ? "a recording" : url);
    if (L->mode == 1) {
        L->rec = vow_ai_cas_get(L->key);
        if (!L->rec) snprintf(L->why, sizeof L->why, "no recorded conversation for these instructions in VOW_MODEL_CASSETTE (record it once with VOW_MODEL_MODE=record)");
        L->ended = !L->rec;
        vow_dt_done("realtime_open", detail, L->rec != NULL);
        return slot + 1;
    }
    const char *key = getenv("OPENAI_API_KEY");
    if (!key || !*key) key = vow_secret_value("OPENAI_API_KEY");   /* after secret() took it out of the environment */
    char *kv = NULL; size_t kl = 0;
    if (!key || !*key) key = kv = vow_kc_get("OPENAI_API_KEY", &kl);   /* typed into an app once */
    VS_u8 u = { (uint8_t *)url, (int64_t)strlen(url) };
    if (!vow_ws_as_http(u, hu, sizeof hu)) snprintf(L->why, sizeof L->why, "VOW_REALTIME_URL must start with ws:// or wss://");
    else if ((!key || !*key) && !vow_ai_local(hu))
        snprintf(L->why, sizeof L->why, "set OPENAI_API_KEY, VOW_REALTIME_URL for another service, or VOW_MODEL_CASSETTE to replay a recorded conversation");
    else if (!vow_dt_allow("realtime_open", detail)) snprintf(L->why, sizeof L->why, "declined");
    else {
        char auth[600] = "";
        if (key && *key) snprintf(auth, sizeof auth, "Authorization: Bearer %.500s", key);
        if (!vow_wsc_open(hu, auth[0] ? auth : NULL, &L->w)) snprintf(L->why, sizeof L->why, "could not connect to %.300s", url);
        volatile char *az = auth; for (size_t i = 0; i < sizeof auth; i++) az[i] = 0;
    }
    if (kv) { volatile char *z = kv; for (size_t i = 0; i < kl; i++) z[i] = 0; free(kv); }
    if (L->why[0]) { L->ended = true; vow_dt_done("realtime_open", detail, false); return slot + 1; }
    VowMB m = {0};
    vmb_str(&m, "{\"type\":\"session.update\",\"session\":{\"type\":\"realtime\",\"instructions\":"); vmb_q(&m, instructions);
    vmb_str(&m, ",\"output_modalities\":[\"audio\"],\"audio\":{\"input\":{\"format\":{\"type\":\"audio/pcm\",\"rate\":24000},"
                "\"transcription\":{\"model\":\"gpt-4o-mini-transcribe\"},\"turn_detection\":{\"type\":\"server_vad\"}},"
                "\"output\":{\"format\":{\"type\":\"audio/pcm\",\"rate\":24000}}}}}");
    vow_live_send(L, &m); vmb_free(&m);
    vow_http_warm();
    L->th_on = pthread_create(&L->th, NULL, vow_live_main, L) == 0;
    if (!L->th_on) { vow_wsc_shut(&L->w); snprintf(L->why, sizeof L->why, "could not start a thread"); L->ended = true; }
    vow_dt_done("realtime_open", detail, L->th_on);
    return slot + 1;
}
static bool vow_live_listen(int64_t h, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowLive *L = vow_live_get(h);
    if (!L || L->ended) return false;
    if (L->mode == 1 || L->in_on) return true;                 /* replay has no microphone: the recording has what was said */
    const char *detail = "stream the microphone to the model";
    if (!vow_dt_allow("realtime_listen", detail)) { vow_flush(); fprintf(stderr, "realtime_listen: declined\n"); return false; }
    char why[300] = "";
    L->in_on = vow_live_in_start(L, why);
    if (!L->in_on) { vow_flush(); fprintf(stderr, "realtime_listen: %s\n", why); }
    return vow_dt_done("realtime_listen", detail, L->in_on);
}
static bool vow_live_say(int64_t h, VS_u8 text, VOW_LOCP) {
    vow_live_text(text, "realtime_say", vf_, vl_);
    VowLive *L = vow_live_get(h);
    if (!L || L->ended) return false;
    if (L->mode == 1) { uint32_t n = (uint32_t)text.len; vmb_put(&L->said, &n, 4); vmb_put(&L->said, text.ptr, (size_t)text.len); return true; }
    VowMB m = {0};
    vmb_str(&m, "{\"type\":\"conversation.item.create\",\"item\":{\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":");
    vmb_q(&m, text); vmb_str(&m, "}]}}");
    uint32_t a = (uint32_t)m.n, b = 26;
    pthread_mutex_lock(&L->mu);
    vmb_put(&L->out, &a, 4); vmb_put(&L->out, m.p, m.n);
    vmb_put(&L->out, &b, 4); vmb_put(&L->out, "{\"type\":\"response.create\"}", 26);
    if (L->mode == 2) { vmb_str(&L->tape, "> say "); vmb_json(&L->tape, text.ptr, text.len); vmb_put(&L->tape, "\n", 1); }
    pthread_mutex_unlock(&L->mu);
    vmb_free(&m);
    return true;
}
/* replay: play the recording up to the next event, or to a place where the program typed something */
static void vow_live_replay(VowLive *L, VowArena *a, VOW_LOCP) {
    while (!L->ev.n && !L->ended) {
        char *line = L->rec + L->at, *nl = strchr(line, '\n');
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        if (!n && !nl) { L->ended = true; break; }
        if (n > 6 && !memcmp(line, "> say ", 6)) {
            if (L->said.n < 4) return;                            /* waits for the program to say it */
            uint32_t k; memcpy(&k, L->said.p, 4);
            VS_u8 want = vow_json_text(a, (VS_u8){ (uint8_t *)line + 6, (int64_t)n - 6 }, ai_cs(""), ai_cs(""), vf_, vl_);
            if ((int64_t)k != want.len || memcmp(L->said.p + 4, want.ptr, k)) {
                snprintf(L->why, sizeof L->why, "realtime_say: the recording said %.*s here, not \"%.*s\"",
                         (int)(n - 6 > 150 ? 150 : n - 6), line + 6, (int)(k > 150 ? 150 : k), L->said.p + 4);
                L->ended = true;
            }
            vmb_drop(&L->said, 4 + (size_t)k);
        } else vow_live_server(L, a, line, n);
        L->at += n + (nl ? 1 : 0);
    }
}
static S_RealtimeEvent vow_live_ev(VowArena *a, const char *kind, const char *p, size_t n, VOW_LOCP) {
    S_RealtimeEvent e; e.kind = (VS_u8){ (uint8_t *)kind, (int64_t)strlen(kind) }; e.text = ai_copy(a, p ? p : "", n, vf_, vl_);
    return e;
}
static S_RealtimeEvent vow_live_next(VowArena *a, int64_t h, int64_t ms, VOW_LOCP) {
    VowLive *L = vow_live_get(h);
    if (!L) return vow_live_ev(a, "closed", "", 0, vf_, vl_);
    if (ms < 0) ms = 0;
    vow_flush();
    if (L->mode == 1) {
        vow_live_replay(L, a, vf_, vl_);
        if (!L->ev.n && !L->ended) { vow_sleep_ms(ms, vf_, vl_); return vow_live_ev(a, "timeout", "", 0, vf_, vl_); }
    }
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (time_t)(ms / 1000); until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&L->mu);
    while (!L->ev.n && !L->ended && pthread_cond_timedwait(&L->cv, &L->mu, &until) == 0) {}
    S_RealtimeEvent e;
    if (L->ev.n) {
        char kind = L->ev.p[0]; uint32_t n; memcpy(&n, L->ev.p + 1, 4);
        e = vow_live_ev(a, kind == 'r' ? "reply" : kind == 'h' ? "heard" : "done", L->ev.p + 5, n, vf_, vl_);
        vmb_drop(&L->ev, 5 + (size_t)n);
    } else if (L->ended) e = vow_live_ev(a, "closed", L->why, strlen(L->why), vf_, vl_);
    else e = vow_live_ev(a, "timeout", "", 0, vf_, vl_);
    pthread_mutex_unlock(&L->mu);
    return e;
}
static void vow_live_close(int64_t h, VOW_LOCP) {
    (void)vf_; (void)vl_;
    VowLive *L = vow_live_get(h);
    if (!L) return;
    if (L->in_on) vow_live_in_stop(L);
    if (L->th_on) {
        pthread_mutex_lock(&L->mu); L->stop = true; pthread_mutex_unlock(&L->mu);
        pthread_join(L->th, NULL);
        if (L->w.open) vow_wsc_close(&L->w);
    }
    if (L->out_on) vow_live_out_stop(L);
    if (L->mode == 2 && L->tape.n) vow_ai_cas_put(L->key, (const uint8_t *)L->tape.p, (int64_t)L->tape.n);
    vow_lives[h - 1] = NULL;
    pthread_mutex_destroy(&L->mu); pthread_cond_destroy(&L->cv);
    vmb_free(&L->out); vmb_free(&L->ev); vmb_free(&L->play); vmb_free(&L->tape); vmb_free(&L->said); free(L->rec);
    free(L);
}

#endif
#endif
