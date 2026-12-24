/* vow_app_ios.m - the iPhone and iPad shell for vowc build --app --target ios.
 *
 * The same app as vow_app_mac.m on UIKit: one full-screen WKWebView showing the app's ui/ folder on its own
 * vow:// scheme, with a Content Security Policy that allows nothing else. vow.js turns vow.NAME(...) into a
 * message; this file runs it on the Vow thread (one call at a time, so the screen never waits) and answers the
 * page's promise. The page runs under the status bar and home indicator: it learns their heights as
 * var(--vow-titlebar) and var(--vow-bottom), and gets a phone-width viewport if it did not ask for one.
 *
 * iOS has no libcurl, so Vow's HTTP (and with it every model call) goes through NSURLSession here: vow_http.h
 * calls vow_ios_http for one request, and keeps its own rules (hosts, redirects, secrets, size limit) as on
 * every other system. Compiled with the program's C by vowc (clang -fobjc-arc -DVOW_IOS), never on its own.
 */
#import <UIKit/UIKit.h>
#import <WebKit/WebKit.h>
#import <objc/message.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreImage/CoreImage.h>
#import <UserNotifications/UserNotifications.h>

typedef void (*VowAppDone)(void *ctx, bool ok, char *out, size_t n);
void vow_app_request(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done);
void vow_app_socket(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done);   /* _ws/...: vow_page_ws.h */
extern const char vow_app_js[];          /* generated: window.vow with one function per pub fn */
extern const bool vow_app_debug;         /* debug build: the Web Inspector and VOW_APP_PROBE are on */

static dispatch_queue_t vowq;            /* the Vow thread: page calls start here, one at a time */
static WKWebView *iosWeb;                /* the page, for page_send */
static NSString *uiRoot;

/* ---------- HTTP, for vow_http.h ---------- */
#define VOW_IOS_HTTP_MAX ((NSUInteger)512 << 20)

@interface VowFetch : NSObject <NSURLSessionDataDelegate>
@property (strong) NSMutableData *body;
@property (strong) NSHTTPURLResponse *response;
@property (strong) NSError *error;
@property bool tooBig;
@property (strong) dispatch_semaphore_t done;
@property void (*sink)(void *ctx, const char *p, size_t n);
@property void *sinkCtx;
@end

@implementation VowFetch
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveResponse:(NSURLResponse *)r
 completionHandler:(void (^)(NSURLSessionResponseDisposition))go {
    self.response = (NSHTTPURLResponse *)r;
    go(NSURLSessionResponseAllow);
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveData:(NSData *)d {
    if (self.body.length + d.length > VOW_IOS_HTTP_MAX) { self.tooBig = true; [t cancel]; return; }
    [self.body appendData:d];
    if (self.sink) [d enumerateByteRangesUsingBlock:^(const void *p, NSRange r, BOOL *stop) { self.sink(self.sinkCtx, p, r.length); }];
}
/* vow_http.h follows redirects itself, checking every hop: hand the 3xx back as it is */
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r
        newRequest:(NSURLRequest *)req completionHandler:(void (^)(NSURLRequest *))go {
    go(nil);
}
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)e {
    self.error = e;
    dispatch_semaphore_signal(self.done);
}
@end

static char *vow_ios_copy(NSData *d, size_t *n) {
    *n = d.length;
    char *p = (char *)malloc(d.length + 1);
    if (p) { memcpy(p, d.bytes, d.length); p[d.length] = 0; }
    return p;
}

/* One request, no redirects followed. Answers 0 with the status, the raw header text, the body and any Location;
   or -1 with err filled in. hdr and body are malloc'd for the caller. */
int vow_ios_http(const char *method, const char *url, const char *const *hdrs, int nh, const uint8_t *body, size_t bl,
                 long timeout, void (*sink)(void *, const char *, size_t), void *sink_ctx,
                 long *status, char **hdr, size_t *hdr_n, char **out, size_t *out_n,
                 char *err, size_t errn, char *loc, size_t locn) {
    @autoreleasepool {
        *hdr = *out = NULL; *hdr_n = *out_n = 0; loc[0] = 0;
        NSURL *u = [NSURL URLWithString:[NSString stringWithUTF8String:url]];
        if (!u) { snprintf(err, errn, "not a URL this system can open: %.200s", url); return -1; }
        NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:u];
        req.HTTPMethod = [NSString stringWithUTF8String:method];
        req.timeoutInterval = timeout;
        [req setValue:@"vow" forHTTPHeaderField:@"User-Agent"];
        for (int i = 0; i < nh; i++) {
            const char *c = strchr(hdrs[i], ':');
            if (!c) continue;
            NSString *k = [[NSString alloc] initWithBytes:hdrs[i] length:(NSUInteger)(c - hdrs[i]) encoding:NSUTF8StringEncoding];
            NSString *v = [[NSString stringWithUTF8String:c + 1] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
            if (k && v) [req setValue:v forHTTPHeaderField:k];
        }
        if (bl) req.HTTPBody = [NSData dataWithBytes:body length:bl];
        /* one session for the whole run, so a speaker or API is reached over a connection already open; each
           request has its own delegate (iOS 15+) and its own deadline */
        static NSURLSession *shared;
        static dispatch_once_t once;
        dispatch_once(&once, ^{
            NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
            cfg.HTTPCookieStorage = nil;
            cfg.URLCache = nil;
            cfg.HTTPMaximumConnectionsPerHost = 16;
            shared = [NSURLSession sessionWithConfiguration:cfg];
        });
        VowFetch *f = [[VowFetch alloc] init];
        f.body = [NSMutableData data];
        f.done = dispatch_semaphore_create(0);
        f.sink = sink; f.sinkCtx = sink_ctx;      /* the caller waits below, so its sink may run on the session's queue */
        NSURLSessionDataTask *task = [shared dataTaskWithRequest:req];
        task.delegate = f;
        [task resume];
        if (dispatch_semaphore_wait(f.done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout * NSEC_PER_SEC))) {
            [task cancel];                        /* the whole request took too long, not just one quiet moment */
            dispatch_semaphore_wait(f.done, DISPATCH_TIME_FOREVER);
            snprintf(err, errn, "timed out after %ld s", timeout);
            return -1;
        }
        if (f.tooBig) { snprintf(err, errn, "the response is larger than %lu bytes", (unsigned long)VOW_IOS_HTTP_MAX); return -1; }
        if (f.error && !f.response) {
            snprintf(err, errn, "%s", f.error.code == NSURLErrorTimedOut ? [NSString stringWithFormat:@"timed out after %ld s", timeout].UTF8String
                                                                         : f.error.localizedDescription.UTF8String);
            return -1;
        }
        NSHTTPURLResponse *r = f.response;
        *status = r.statusCode;
        NSMutableString *h = [NSMutableString stringWithFormat:@"HTTP/1.1 %ld\r\n", (long)r.statusCode];
        [r.allHeaderFields enumerateKeysAndObjectsUsingBlock:^(id k, id v, BOOL *stop) { [h appendFormat:@"%@: %@\r\n", k, v]; }];
        [h appendString:@"\r\n"];
        *hdr = vow_ios_copy([h dataUsingEncoding:NSUTF8StringEncoding], hdr_n);
        *out = vow_ios_copy(f.body, out_n);
        NSString *where = [r valueForHTTPHeaderField:@"Location"];
        if (where) snprintf(loc, locn, "%s", where.UTF8String);
        return 0;
    }
}

/* ---------- the desktop on a phone, for vow_desktop.h: the clipboard, notifications, links ---------- */
char *vow_app_clip_get(size_t *n) {
    NSString *s = UIPasteboard.generalPasteboard.string;      /* iOS shows its own "pasted from" notice */
    const char *u = s ? s.UTF8String : "";
    *n = strlen(u);
    char *r = (char *)malloc(*n + 1);
    if (r) memcpy(r, u, *n + 1);
    return r;
}
bool vow_app_clip_set(const char *p, size_t n) {
    NSString *s = [[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding];
    if (!s) return false;
    UIPasteboard.generalPasteboard.string = s;
    return true;
}
/* shown as a banner even while the app is in front */
@interface VowNotes : NSObject <UNUserNotificationCenterDelegate>
@end
@implementation VowNotes
- (void)userNotificationCenter:(UNUserNotificationCenter *)c willPresentNotification:(UNNotification *)n
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done {
    done(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList | UNNotificationPresentationOptionSound);
}
@end
static VowNotes *vowNotes;
bool vow_app_notify(const char *title, const char *body) {
    UNUserNotificationCenter *c = UNUserNotificationCenter.currentNotificationCenter;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ vowNotes = [VowNotes new]; c.delegate = vowNotes; });
    __block UNAuthorizationStatus st = UNAuthorizationStatusNotDetermined;
    dispatch_semaphore_t got = dispatch_semaphore_create(0);
    [c getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *s) { st = s.authorizationStatus; dispatch_semaphore_signal(got); }];
    dispatch_semaphore_wait(got, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
    if (st == UNAuthorizationStatusDenied) return false;
    UNMutableNotificationContent *m = [UNMutableNotificationContent new];
    m.title = [NSString stringWithUTF8String:title] ?: @"";
    m.body = [NSString stringWithUTF8String:body] ?: @"";
    UNNotificationRequest *r = [UNNotificationRequest requestWithIdentifier:NSUUID.UUID.UUIDString content:m trigger:nil];
    void (^post)(void) = ^{ [c addNotificationRequest:r withCompletionHandler:nil]; };
    if (st == UNAuthorizationStatusNotDetermined)        /* the first time, iOS asks the person; it shows once they say yes */
        [c requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound
                         completionHandler:^(BOOL yes, NSError *e) { if (yes) post(); }];
    else post();
    return true;
}
bool vow_app_open_url(const char *url) {
    NSURL *u = [NSURL URLWithString:[NSString stringWithUTF8String:url] ?: @""];
    if (!u) return false;
    dispatch_async(dispatch_get_main_queue(), ^{ [UIApplication.sharedApplication openURL:u options:@{} completionHandler:nil]; });
    return true;
}

/* ---------- camera ---------- */
@interface VowCamera : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@end
static AVCaptureSession *camSession;
static VowCamera *camDelegate;
static dispatch_queue_t camq;
static CIContext *camCI;
static NSCondition *camCond;
static NSData *camFrame;                 /* the newest JPEG */
static uint64_t camSeq;                  /* how many frames so far; 0 means none yet */
static bool camRunning;

@implementation VowCamera
- (void)captureOutput:(AVCaptureOutput *)output didOutputSampleBuffer:(CMSampleBufferRef)sb fromConnection:(AVCaptureConnection *)c {
    CVPixelBufferRef px = CMSampleBufferGetImageBuffer(sb);
    if (!px) return;
    CIImage *img = [CIImage imageWithCVPixelBuffer:px];
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    NSData *jpg = [camCI JPEGRepresentationOfImage:img colorSpace:cs
                                           options:@{(id)kCGImageDestinationLossyCompressionQuality: @0.8}];
    CGColorSpaceRelease(cs);
    if (!jpg) return;
    [camCond lock]; camFrame = jpg; camSeq++; [camCond broadcast]; [camCond unlock];
}
@end

static NSString *camPreset(int64_t w, int64_t h) {
    if (w >= 3840 || h >= 2160) return AVCaptureSessionPreset3840x2160;
    if (w >= 1920 || h >= 1080) return AVCaptureSessionPreset1920x1080;
    if (w >= 1280 || h >= 720) return AVCaptureSessionPreset1280x720;
    return AVCaptureSessionPreset640x480;
}

static bool camOpen(int64_t w, int64_t h) {
    AVCaptureDevice *dev = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
    if (!dev) return false;
    NSError *err = nil;
    AVCaptureDeviceInput *in = [AVCaptureDeviceInput deviceInputWithDevice:dev error:&err];
    if (!in) { fprintf(stderr, "camera: %s\n", err.localizedDescription.UTF8String); return false; }
    AVCaptureSession *s = [[AVCaptureSession alloc] init];
    NSString *preset = camPreset(w, h);
    s.sessionPreset = [s canSetSessionPreset:preset] ? preset : AVCaptureSessionPresetHigh;
    if (![s canAddInput:in]) return false;
    [s addInput:in];
    AVCaptureVideoDataOutput *out = [[AVCaptureVideoDataOutput alloc] init];
    out.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)};
    out.alwaysDiscardsLateVideoFrames = YES;          /* never queue up: late frames are dropped, not drawn late */
    if (!camDelegate) camDelegate = [[VowCamera alloc] init];
    [out setSampleBufferDelegate:camDelegate queue:camq];
    if (![s canAddOutput:out]) return false;
    [s addOutput:out];
    AVCaptureConnection *c = [out connectionWithMediaType:AVMediaTypeVideo];
    if (@available(iOS 17.0, *)) { if ([c isVideoRotationAngleSupported:90]) c.videoRotationAngle = 90; }   /* upright on a phone held upright */
    [s startRunning];
    camSession = s;
    [camCond lock]; camRunning = true; [camCond broadcast]; [camCond unlock];
    return true;
}

bool vow_app_camera_start(int64_t w, int64_t h) {
    if (camSession) return true;
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo]) {
    case AVAuthorizationStatusAuthorized:
        return camOpen(w, h);
    case AVAuthorizationStatusNotDetermined:          /* iOS asks the person; open when they say yes */
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL granted) {
            if (granted) dispatch_async(vowq, ^{ if (!camSession) camOpen(w, h); });
        }];
        return [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo] != nil;
    default:
        return false;                                  /* refused or restricted in Settings */
    }
}

void vow_app_camera_stop(void) {
    if (!camSession) return;
    [camSession stopRunning];
    camSession = nil;
    [camCond lock]; camRunning = false; camFrame = nil; [camCond broadcast]; [camCond unlock];
}

/* ---------- the page ---------- */
#include "vow_app_sealed.h"
extern const char vow_app_connect[];     /* page uses Net("host"): "https://host wss://host", or "" */
extern const bool vow_app_rtc;           /* page uses WebRTC */
bool vow_app_media_ok(bool own_page, bool audio, bool video);
static NSString *CSP;                    /* nothing but the app's own files, and the host page uses Net names */
static void makeCSP(void) {
    CSP = [NSString stringWithFormat:@"default-src vow:; script-src vow: 'unsafe-inline'; style-src vow: 'unsafe-inline'; "
                                     @"img-src vow: data: blob:; media-src vow: blob: mediastream:; font-src vow: data:; connect-src vow:%s%s; "
                                     @"worker-src vow: blob:; frame-src %s; object-src 'none'",
                                     vow_app_connect[0] ? " " : "", vow_app_connect,
                                     vow_app_rtc ? "'none'" : "vow://app" VOW_APP_SEALED_PATH];
}

static NSString *mimeFor(NSString *ext) {
    NSDictionary *m = @{@"html": @"text/html", @"htm": @"text/html", @"css": @"text/css", @"js": @"text/javascript",
                        @"mjs": @"text/javascript", @"json": @"application/json", @"svg": @"image/svg+xml",
                        @"png": @"image/png", @"jpg": @"image/jpeg", @"jpeg": @"image/jpeg", @"gif": @"image/gif",
                        @"webp": @"image/webp", @"ico": @"image/x-icon", @"woff": @"font/woff", @"woff2": @"font/woff2",
                        @"ttf": @"font/ttf", @"otf": @"font/otf", @"wasm": @"application/wasm", @"mp4": @"video/mp4",
                        @"webm": @"video/webm", @"mp3": @"audio/mpeg", @"wav": @"audio/wav", @"txt": @"text/plain"};
    return m[ext.lowercaseString] ?: @"application/octet-stream";
}

@interface VowScheme : NSObject <WKURLSchemeHandler>
@property (strong) NSMutableSet<NSValue *> *live;     /* tasks the page still wants; answer only these */
@end

@implementation VowScheme
- (instancetype)init { if ((self = [super init])) _live = [NSMutableSet set]; return self; }

- (void)answer:(id<WKURLSchemeTask>)task status:(NSInteger)status type:(NSString *)type body:(NSData *)body extra:(NSDictionary *)extra {
    NSValue *key = [NSValue valueWithNonretainedObject:task];
    if (![self.live containsObject:key]) return;          /* the page gave up on it (navigated, aborted) */
    [self.live removeObject:key];
    NSMutableDictionary *h = [@{@"Content-Type": type, @"Content-Length": [@(body.length) stringValue],
                                @"Content-Security-Policy": CSP, @"Cache-Control": @"no-store",
                                @"X-Content-Type-Options": @"nosniff"} mutableCopy];
    [h addEntriesFromDictionary:extra ?: @{}];
    NSHTTPURLResponse *r = [[NSHTTPURLResponse alloc] initWithURL:task.request.URL statusCode:status HTTPVersion:@"HTTP/1.1" headerFields:h];
    [task didReceiveResponse:r];
    if (body.length) [task didReceiveData:body];
    [task didFinish];
}

- (void)webView:(WKWebView *)wv startURLSchemeTask:(id<WKURLSchemeTask>)task {
    [self.live addObject:[NSValue valueWithNonretainedObject:task]];
    NSURL *u = task.request.URL;
    NSString *path = u.path.length ? u.path : @"/";
    if (![u.host isEqualToString:@"app"]) { [self answer:task status:404 type:@"text/plain" body:nil extra:nil]; return; }
    if ([path isEqualToString:@VOW_APP_SEALED_PATH]) {
        if (vow_app_rtc) {
            [self answer:task status:403 type:@"text/plain" body:[@VOW_APP_SEALED_NONE dataUsingEncoding:NSUTF8StringEncoding] extra:nil];
            return;
        }
        [self answer:task status:200 type:@"text/html" body:[NSData dataWithBytes:vow_app_sealed_page length:sizeof vow_app_sealed_page - 1]
               extra:@{@"Content-Security-Policy": @VOW_APP_SEALED_CSP}];
        return;
    }
    if ([path isEqualToString:@"/_vow/camera/frame"]) { [self cameraFrame:task url:u]; return; }
    if ([path hasSuffix:@"/"]) path = [path stringByAppendingString:@"index.html"];
    NSString *file = [[uiRoot stringByAppendingPathComponent:path] stringByStandardizingPath];
    if (![file hasPrefix:[uiRoot stringByAppendingString:@"/"]]) {      /* ../ cannot leave ui/ */
        [self answer:task status:403 type:@"text/plain" body:nil extra:nil]; return;
    }
    NSData *d = [NSData dataWithContentsOfFile:file];
    if (!d) { [self answer:task status:404 type:@"text/plain" body:[@"not found" dataUsingEncoding:NSUTF8StringEncoding] extra:nil]; return; }
    [self answer:task status:200 type:mimeFor(file.pathExtension) body:d extra:nil];
}

- (void)cameraFrame:(id<WKURLSchemeTask>)task url:(NSURL *)u {
    uint64_t after = 0;
    for (NSURLQueryItem *q in [NSURLComponents componentsWithURL:u resolvingAgainstBaseURL:NO].queryItems)
        if ([q.name isEqualToString:@"after"]) after = (uint64_t)q.value.longLongValue;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        NSData *jpg = nil; uint64_t seq = 0; bool running;
        NSDate *until = [NSDate dateWithTimeIntervalSinceNow:2];
        [camCond lock];
        while (camRunning && camSeq <= after && [camCond waitUntilDate:until]) {}
        if (camSeq > after) { jpg = camFrame; seq = camSeq; }
        running = camRunning;
        [camCond unlock];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (jpg) [self answer:task status:200 type:@"image/jpeg" body:jpg extra:@{@"X-Vow-Frame": [@(seq) stringValue]}];
            else [self answer:task status:204 type:@"text/plain" body:nil extra:@{@"X-Vow-Camera": running ? @"waiting" : @"off"}];
        });
    });
}

- (void)webView:(WKWebView *)wv stopURLSchemeTask:(id<WKURLSchemeTask>)task {
    [self.live removeObject:[NSValue valueWithNonretainedObject:task]];
}
@end

/* Unless the program says page uses WebRTC, the page has none, in any frame. A call goes to whatever address its SDP
   names and no CSP covers it, so page uses Net could not hold it to one host; a script guard is no answer either, since
   an empty iframe brings a fresh RTCPeerConnection. This is WebKit's own switch, for every frame of the view. A WebKit
   without it would leave the page that way out, so the app does not open. */
static void peerConnections(WKPreferences *p) {
    if (vow_app_rtc) {
        SEL on = NSSelectorFromString(@"_setPeerConnectionEnabled:");
        if ([p respondsToSelector:on]) ((void (*)(id, SEL, BOOL))objc_msgSend)(p, on, YES);
        return;
    }
    SEL off = NSSelectorFromString(@"_setPeerConnectionEnabled:"), state = NSSelectorFromString(@"_peerConnectionEnabled");
    if ([p respondsToSelector:off]) ((void (*)(id, SEL, BOOL))objc_msgSend)(p, off, NO);
    if (![p respondsToSelector:state] || ((BOOL (*)(id, SEL))objc_msgSend)(p, state)) {
        fprintf(stderr, "vow: this WebKit cannot turn WebRTC off for the app's page, so the app does not open\n");
        exit(1);
    }
}

/* ---------- the bridge ---------- */
@interface VowBridge : NSObject <WKScriptMessageHandlerWithReply, WKNavigationDelegate, WKUIDelegate>
@property (weak) UIViewController *host;
@end

static void openOutside(NSURL *u) {
    [[UIApplication sharedApplication] openURL:u options:@{} completionHandler:nil];
}
/* schemes that leave the app: web links and other apps' links; never the page's own or local ones */
static bool outsideScheme(NSString *s) {
    return s.length && ![@[@"vow", @"about", @"blob", @"data", @"file", @"javascript"] containsObject:s];
}

/* the answer to a page call, from any thread, now or later */
static void answered(void *ctx, bool ok, char *out, size_t n) {
    void (^reply)(id, NSString *) = (__bridge_transfer void (^)(id, NSString *))ctx;
    NSString *text = out ? [[NSString alloc] initWithBytes:out length:n encoding:NSUTF8StringEncoding] : nil;
    free(out);
    dispatch_async(dispatch_get_main_queue(), ^{ if (ok) reply(text ?: @"", nil); else reply(nil, text ?: @"failed"); });
}
/* page_picture: this shell has none to give yet */
char *vow_app_picture(int w, size_t *n) { (void)w; (void)n; return NULL; }
/* page_send: the page's vow.on handlers get the text */
/* menubar_icon: no menu bar item on this system yet (vow-menubar makes one on macOS) */
bool vow_app_menubar_icon(const char *name) { (void)name; return false; }

void vow_app_push(const char *quoted, size_t n) {
    NSString *q = [[NSString alloc] initWithBytes:quoted length:n encoding:NSUTF8StringEncoding];
    if (!q) return;
    NSString *js = [NSString stringWithFormat:@"window.__vowPush && window.__vowPush(%@)", q];
    dispatch_async(dispatch_get_main_queue(), ^{ [iosWeb evaluateJavaScript:js completionHandler:nil]; });
}

@implementation VowBridge
- (void)userContentController:(WKUserContentController *)ucc didReceiveScriptMessage:(WKScriptMessage *)msg
                 replyHandler:(void (^)(id, NSString *))reply {
    /* WebKit gives the handler to every frame; only the app's own page may call its functions */
    if (!msg.frameInfo.isMainFrame) { reply(nil, @"vow: only the app's own page may call its functions"); return; }
    if (![msg.body isKindOfClass:[NSDictionary class]]) { reply(nil, @"vow: bad message"); return; }
    NSString *name = msg.body[@"name"], *args = msg.body[@"args"];
    if (![name isKindOfClass:[NSString class]] || ![args isKindOfClass:[NSString class]]) { reply(nil, @"vow: bad message"); return; }
    NSData *n = [name dataUsingEncoding:NSUTF8StringEncoding], *a = [args dataUsingEncoding:NSUTF8StringEncoding];
    void *ctx = (__bridge_retained void *)[reply copy];
    if ([name hasPrefix:@"_page/"]) { reply(nil, @"a second page (page \"call.html\" uses ...) opens on macOS only for now"); return; }
    if ([name hasPrefix:@"_ws/"]) { vow_app_socket(n.bytes, n.length, a.bytes, a.length, ctx, answered); return; }   /* the page's sockets do not wait for calls */
    dispatch_async(vowq, ^{ vow_app_request(n.bytes, n.length, a.bytes, a.length, ctx, answered); });
}

/* the page stays on vow://app; a tapped web link opens in Safari, an app link (spotify:, music:) in its app */
- (void)webView:(WKWebView *)wv decidePolicyForNavigationAction:(WKNavigationAction *)nav decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSURL *u = nav.request.URL;
    NSString *s = u.scheme.lowercaseString;
    if ([s isEqualToString:@"vow"] || [s isEqualToString:@"about"] || [s isEqualToString:@"blob"] || [s isEqualToString:@"data"]) {
        decide(WKNavigationActionPolicyAllow); return;
    }
    if (nav.sourceFrame.isMainFrame && nav.navigationType == WKNavigationTypeLinkActivated && outsideScheme(s)) openOutside(u);   /* never a frame's own script */
    decide(WKNavigationActionPolicyCancel);
}

/* VOW_APP_PROBE (debug builds only): run this JavaScript in the page once it loads, print what it returns as
   one JSON line, and quit. How the tests and agents check an app without anyone tapping. */
- (void)webView:(WKWebView *)wv didFinishNavigation:(WKNavigation *)nav {
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (!probe || !*probe) return;
    NSString *body = [NSString stringWithFormat:@"return JSON.stringify(await (async () => { %s })());", probe];
    [wv callAsyncJavaScript:body arguments:@{} inFrame:nil inContentWorld:WKContentWorld.pageWorld
          completionHandler:^(id result, NSError *err) {
        if (err) { fprintf(stdout, "{\"probe_error\": \"%s\"}\n", [[err.userInfo[@"WKJavaScriptExceptionMessage"] ?: err.localizedDescription stringByReplacingOccurrencesOfString:@"\"" withString:@"'"] UTF8String]); }
        else fprintf(stdout, "%s\n", [result isKindOfClass:[NSString class]] ? [result UTF8String] : "null");
        fflush(stdout);
        exit(err ? 1 : 0);
    }];
}

/* target=_blank links and window.open(url): the same rule, so a page opens https:// in Safari and spotify: in Spotify */
- (WKWebView *)webView:(WKWebView *)wv createWebViewWithConfiguration:(WKWebViewConfiguration *)c forNavigationAction:(WKNavigationAction *)nav windowFeatures:(WKWindowFeatures *)f {
    if (outsideScheme(nav.request.URL.scheme.lowercaseString)) openOutside(nav.request.URL);
    return nil;
}

/* the microphone and camera: each only when the page declares it, and only for the app's own page */
- (void)webView:(WKWebView *)wv requestMediaCapturePermissionForOrigin:(WKSecurityOrigin *)origin initiatedByFrame:(WKFrameInfo *)frame
           type:(WKMediaCaptureType)type decisionHandler:(void (^)(WKPermissionDecision))decide API_AVAILABLE(ios(15.0)) {
    bool own = [origin.protocol isEqualToString:@"vow"] && [origin.host isEqualToString:@"app"];
    bool audio = type == WKMediaCaptureTypeMicrophone || type == WKMediaCaptureTypeCameraAndMicrophone;
    bool video = type == WKMediaCaptureTypeCamera || type == WKMediaCaptureTypeCameraAndMicrophone;
    decide(vow_app_media_ok(own, audio, video) ? WKPermissionDecisionGrant : WKPermissionDecisionDeny);
}
/* alert, confirm and prompt as the system's own */
- (void)webView:(WKWebView *)wv runJavaScriptAlertPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(void))done {
    UIAlertController *a = [UIAlertController alertControllerWithTitle:nil message:m preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { done(); }]];
    [self.host presentViewController:a animated:YES completion:nil];
}
- (void)webView:(WKWebView *)wv runJavaScriptConfirmPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(BOOL))done {
    UIAlertController *a = [UIAlertController alertControllerWithTitle:nil message:m preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction *x) { done(NO); }]];
    [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { done(YES); }]];
    [self.host presentViewController:a animated:YES completion:nil];
}
- (void)webView:(WKWebView *)wv runJavaScriptTextInputPanelWithPrompt:(NSString *)p defaultText:(NSString *)t initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(NSString *))done {
    UIAlertController *a = [UIAlertController alertControllerWithTitle:nil message:p preferredStyle:UIAlertControllerStyleAlert];
    [a addTextFieldWithConfigurationHandler:^(UITextField *field) { field.text = t; }];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction *x) { done(nil); }]];
    [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { done(a.textFields.firstObject.text); }]];
    [self.host presentViewController:a animated:YES completion:nil];
}
@end

/* ---------- the screen ---------- */
/* a phone-width page that runs edge to edge, unless the page set its own viewport */
static NSString *const ViewportJS =
    @"if (!document.querySelector('meta[name=viewport]')) { const m = document.createElement('meta'); m.name = 'viewport'; "
    @"m.content = 'width=device-width, initial-scale=1, viewport-fit=cover'; document.head.prepend(m); }";

static NSString *insetsJS(UIEdgeInsets e) {
    return [NSString stringWithFormat:@"{ const r = document.documentElement.style; r.setProperty('--vow-titlebar', '%.0fpx'); "
                                      @"r.setProperty('--vow-bottom', '%.0fpx'); }", e.top, e.bottom];
}

@interface VowViewController : UIViewController
@property (strong) WKWebView *web;
@property (strong) VowBridge *bridge;
@property (strong) VowScheme *scheme;
@end

@implementation VowViewController
- (void)loadView {
    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    self.scheme = [[VowScheme alloc] init];
    [cfg setURLSchemeHandler:self.scheme forURLScheme:@"vow"];
    self.bridge = [[VowBridge alloc] init];
    self.bridge.host = self;
    [cfg.userContentController addScriptMessageHandlerWithReply:self.bridge contentWorld:WKContentWorld.pageWorld name:@"vow"];
    [cfg.userContentController addUserScript:[[WKUserScript alloc] initWithSource:[NSString stringWithUTF8String:vow_app_js]
        injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    [cfg.userContentController addUserScript:[[WKUserScript alloc] initWithSource:ViewportJS
        injectionTime:WKUserScriptInjectionTimeAtDocumentEnd forMainFrameOnly:YES]];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];   /* no cookies or storage outlive the run */
    cfg.allowsInlineMediaPlayback = YES;
    peerConnections(cfg.preferences);
    cfg.preferences.javaScriptCanOpenWindowsAutomatically = YES;   /* window.open after an await still opens; the rule above decides where */
    cfg.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
    if (@available(iOS 18.0, *)) cfg.writingToolsBehavior = UIWritingToolsBehaviorNone;   /* no Writing Tools button on text fields */
    /* VOW_APP_FAKE_MIC (debug builds only): WebKit's own stand-in devices, as on the Mac */
    SEL mock = NSSelectorFromString(@"_setMockCaptureDevicesEnabled:");
    if (vow_app_debug && getenv("VOW_APP_FAKE_MIC") && [cfg.preferences respondsToSelector:mock])
        ((void (*)(id, SEL, BOOL))objc_msgSend)(cfg.preferences, mock, YES);
    self.web = iosWeb = [[WKWebView alloc] initWithFrame:UIScreen.mainScreen.bounds configuration:cfg];
    self.web.navigationDelegate = self.bridge;
    self.web.UIDelegate = self.bridge;
    self.web.opaque = NO;                                   /* no white flash before the page paints */
    self.web.backgroundColor = UIColor.systemBackgroundColor;
    self.web.scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;  /* the page owns the edges */
    self.web.scrollView.bounces = NO;
    if (@available(iOS 16.4, *)) self.web.inspectable = vow_app_debug;
    self.view = self.web;
    [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:@"vow://app/"]]];
}

/* the status bar and home indicator, as var(--vow-titlebar) and var(--vow-bottom); kept current on rotation */
- (void)viewSafeAreaInsetsDidChange {
    [super viewSafeAreaInsetsDidChange];
    NSString *js = insetsJS(self.view.safeAreaInsets);
    WKUserContentController *ucc = self.web.configuration.userContentController;
    [ucc removeAllUserScripts];
    [ucc addUserScript:[[WKUserScript alloc] initWithSource:[NSString stringWithUTF8String:vow_app_js]
        injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    [ucc addUserScript:[[WKUserScript alloc] initWithSource:js injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    [ucc addUserScript:[[WKUserScript alloc] initWithSource:ViewportJS injectionTime:WKUserScriptInjectionTimeAtDocumentEnd forMainFrameOnly:YES]];
    [self.web evaluateJavaScript:js completionHandler:nil];
}

- (UIStatusBarStyle)preferredStatusBarStyle { return UIStatusBarStyleDefault; }
@end

@interface VowAppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation VowAppDelegate
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)opts {
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    self.window.rootViewController = [[VowViewController alloc] init];
    [self.window makeKeyAndVisible];
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (probe && *probe)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            fprintf(stdout, "{\"probe_error\": \"the page did not load within 60 seconds\"}\n"); fflush(stdout); exit(1);
        });
    return YES;
}
- (void)applicationWillTerminate:(UIApplication *)app { dispatch_sync(vowq, ^{ vow_app_camera_stop(); }); fflush(stdout); }
@end

int vow_app_run(const char *name) {
    @autoreleasepool {
        vowq = dispatch_queue_create("dev.vow.app", DISPATCH_QUEUE_SERIAL);
        makeCSP();
        dispatch_set_target_queue(vowq, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
        camq = dispatch_queue_create("dev.vow.camera", DISPATCH_QUEUE_SERIAL);
        camCond = [[NSCondition alloc] init];
        camCI = [CIContext contextWithOptions:@{kCIContextUseSoftwareRenderer: @NO}];
        uiRoot = [[[NSBundle mainBundle].bundlePath stringByAppendingPathComponent:@"ui"] stringByStandardizingPath];
        setvbuf(stdout, NULL, _IOLBF, 0);
        /* HOME is the app's own Application Support folder: the top of an app's container cannot be written on an
           iPhone, so a program that keeps files under HOME (as on a computer) keeps them here, with the app */
        NSString *home = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
        if (home && [NSFileManager.defaultManager createDirectoryAtPath:home withIntermediateDirectories:YES attributes:nil error:nil])
            setenv("HOME", home.fileSystemRepresentation, 1);
        char *argv[] = { (char *)name, NULL };
        return UIApplicationMain(1, argv, nil, NSStringFromClass([VowAppDelegate class]));
    }
}
