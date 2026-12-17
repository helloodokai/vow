/* vow_voice_apple.m - speech recognition and the microphone on macOS and iOS, and the voice on iOS, for
   runtime/vow_voice.h. Recognition runs on the device only (requiresOnDeviceRecognition): audio never leaves it.
   A command-line program carries the words the system shows when it asks (its Info.plist, from vowc). */
#import <AVFoundation/AVFoundation.h>
#import <Speech/Speech.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* wait for done, spinning the run loop on the main thread so callbacks sent there still arrive */
static bool vow_voice_wait(dispatch_semaphore_t done, double secs) {
    if (!NSThread.isMainThread) return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(secs * NSEC_PER_SEC))) == 0;
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:secs];
    while (dispatch_semaphore_wait(done, DISPATCH_TIME_NOW) != 0) {
        if ([end timeIntervalSinceNow] <= 0) return false;
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
    }
    return true;
}

bool vow_voice_hear(const char *wav, char **text, char *why) {
    @autoreleasepool {
        *text = NULL;
        SFSpeechRecognizerAuthorizationStatus st = [SFSpeechRecognizer authorizationStatus];
        if (st == SFSpeechRecognizerAuthorizationStatusNotDetermined) {
            dispatch_semaphore_t asked = dispatch_semaphore_create(0);
            [SFSpeechRecognizer requestAuthorization:^(SFSpeechRecognizerAuthorizationStatus s) { (void)s; dispatch_semaphore_signal(asked); }];
            vow_voice_wait(asked, 120);
            st = [SFSpeechRecognizer authorizationStatus];
        }
        if (st != SFSpeechRecognizerAuthorizationStatusAuthorized) {
            snprintf(why, 300, "speech recognition is not allowed for this program (System Settings > Privacy & Security > Speech Recognition)");
            return false;
        }
        SFSpeechRecognizer *r = [[SFSpeechRecognizer alloc] init];
        if (!r || !r.isAvailable) { snprintf(why, 300, "speech recognition is not available for this language"); return false; }
        if (!r.supportsOnDeviceRecognition) { snprintf(why, 300, "this language has no on-device speech recognition, and audio is never sent off the device"); return false; }
        r.queue = [[NSOperationQueue alloc] init];
        SFSpeechURLRecognitionRequest *q = [[SFSpeechURLRecognitionRequest alloc] initWithURL:[NSURL fileURLWithPath:@(wav)]];
        q.requiresOnDeviceRecognition = YES;
        q.shouldReportPartialResults = NO;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block NSString *heard = nil; __block NSError *failed = nil; __block bool over = false;
        SFSpeechRecognitionTask *task = [r recognitionTaskWithRequest:q resultHandler:^(SFSpeechRecognitionResult *res, NSError *err) {
            if (over) return;
            if (res.isFinal) { heard = res.bestTranscription.formattedString; over = true; dispatch_semaphore_signal(done); }
            else if (err) { failed = err; over = true; dispatch_semaphore_signal(done); }
        }];
        if (!vow_voice_wait(done, 300)) { [task cancel]; snprintf(why, 300, "speech recognition took too long"); return false; }
        if (failed) {
            if ([failed.domain isEqualToString:@"kAFAssistantErrorDomain"] && failed.code == 1110) { *text = strdup(""); return true; }   /* no speech */
            snprintf(why, 300, "speech recognition failed: %s", failed.localizedDescription.UTF8String ?: "");
            return false;
        }
        *text = strdup(heard.UTF8String ?: "");
        return true;
    }
}

static bool vow_voice_mic_allowed(void) {
    dispatch_semaphore_t asked = dispatch_semaphore_create(0);
    __block bool ok = false;
#if TARGET_OS_IPHONE
    AVAudioSession *s = [AVAudioSession sharedInstance];
    [s requestRecordPermission:^(BOOL granted) { ok = granted; dispatch_semaphore_signal(asked); }];
    if (!vow_voice_wait(asked, 120)) return false;
    return ok && [s setCategory:AVAudioSessionCategoryPlayAndRecord error:nil] && [s setActive:YES error:nil];
#else
    AVAuthorizationStatus st = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if (st == AVAuthorizationStatusAuthorized) return true;
    if (st != AVAuthorizationStatusNotDetermined) return false;
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) { ok = granted; dispatch_semaphore_signal(asked); }];
    return vow_voice_wait(asked, 120) && ok;
#endif
}

bool vow_voice_record(int secs, const char *wav, char *why) {
    @autoreleasepool {
        if (!vow_voice_mic_allowed()) {
            snprintf(why, 300, "the microphone is not allowed for this program (System Settings > Privacy & Security > Microphone)");
            return false;
        }
        NSDictionary *fmt = @{ AVFormatIDKey: @(kAudioFormatLinearPCM), AVSampleRateKey: @16000.0, AVNumberOfChannelsKey: @1,
                               AVLinearPCMBitDepthKey: @16, AVLinearPCMIsFloatKey: @NO, AVLinearPCMIsBigEndianKey: @NO };
        NSError *err = nil;
        AVAudioRecorder *rec = [[AVAudioRecorder alloc] initWithURL:[NSURL fileURLWithPath:@(wav)] settings:fmt error:&err];
        if (!rec || ![rec prepareToRecord] || ![rec recordForDuration:secs]) {
            snprintf(why, 300, "no microphone to record from%s%s", err ? ": " : "", err ? err.localizedDescription.UTF8String : "");
            return false;
        }
        dispatch_semaphore_t never = dispatch_semaphore_create(0);
        NSDate *end = [NSDate dateWithTimeIntervalSinceNow:secs + 5];
        while (rec.isRecording && [end timeIntervalSinceNow] > 0) vow_voice_wait(never, 0.1);
        [rec stop];
        return true;
    }
}

#if TARGET_OS_IPHONE
@interface VowVoiceDone : NSObject <AVSpeechSynthesizerDelegate>
@property (nonatomic, strong) dispatch_semaphore_t done;
@end
@implementation VowVoiceDone
- (void)speechSynthesizer:(AVSpeechSynthesizer *)s didFinishSpeechUtterance:(AVSpeechUtterance *)u { (void)s; (void)u; dispatch_semaphore_signal(self.done); }
- (void)speechSynthesizer:(AVSpeechSynthesizer *)s didCancelSpeechUtterance:(AVSpeechUtterance *)u { (void)s; (void)u; dispatch_semaphore_signal(self.done); }
@end

/* aloud, or (wav set) into a 32-bit float WAV that vow_voice.h makes 16 kHz */
bool vow_voice_say(const char *text, const char *wav, char *why) {
    @autoreleasepool {
        static AVSpeechSynthesizer *syn;
        if (!syn) syn = [[AVSpeechSynthesizer alloc] init];
        AVSpeechUtterance *u = [AVSpeechUtterance speechUtteranceWithString:@(text) ?: @""];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        if (!wav) {
            VowVoiceDone *d = [[VowVoiceDone alloc] init]; d.done = done; syn.delegate = d;
            [syn speakUtterance:u];
            bool ok = vow_voice_wait(done, 600);
            syn.delegate = nil;
            if (!ok) snprintf(why, 300, "the voice did not finish");
            return ok;
        }
        NSMutableData *pcm = [NSMutableData data]; __block double rate = 0;
        [syn writeUtterance:u toBufferCallback:^(AVAudioBuffer *buf) {
            AVAudioPCMBuffer *p = (AVAudioPCMBuffer *)buf;
            if (![p isKindOfClass:[AVAudioPCMBuffer class]] || p.frameLength == 0) { dispatch_semaphore_signal(done); return; }
            rate = p.format.sampleRate;
            for (AVAudioFrameCount i = 0; i < p.frameLength; i++) {
                float v = 0;
                if (p.floatChannelData) v = p.floatChannelData[0][i * p.stride];
                else if (p.int16ChannelData) v = p.int16ChannelData[0][i * p.stride] / 32768.0f;
                [pcm appendBytes:&v length:4];
            }
        }];
        if (!vow_voice_wait(done, 600) || rate <= 0) { snprintf(why, 300, "the voice made no sound"); return false; }
        FILE *f = fopen(wav, "wb");
        if (!f) { snprintf(why, 300, "cannot write a temporary file"); return false; }
        uint32_t n = (uint32_t)pcm.length, r = (uint32_t)rate, riff = n + 36, br = r * 4;
        uint16_t fmt = 3, ch = 1, align = 4, bits = 32; uint32_t sixteen = 16;
        fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&sixteen, 4, 1, f);
        fwrite(&fmt, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&r, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
        fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(pcm.bytes, 1, n, f);
        fclose(f);
        return true;
    }
}
#endif
