/* vow_app_mac.m - the macOS shell for vowc build --app.
 *
 * A native window (AppKit: menus, title bar, full screen, dark mode) around the system web view (WKWebView).
 * The page is the app's ui/ folder, served on the app's own vow:// scheme with a Content Security Policy that
 * allows nothing else: no internet, no files, no devices. Everything the app does goes through its pub Vow
 * functions: vow.js turns vow.NAME(...) into a message, this file runs it on the Vow thread (one call at a time,
 * so the window never waits) and answers the page's promise.
 *
 * The page sets the window's chrome in its own <meta> tags (vowc reads them into vow_app_chrome): the smallest
 * size, and a menu bar item that opens a second page in a popover. Elements marked data-vow-drag move the window.
 *
 * Camera frames skip JSON: vow://app/_vow/camera/frame?after=N waits for a frame newer than N and answers with a
 * JPEG made on the GPU by Core Image, so the page draws each frame once, as soon as it exists.
 * Compiled with the program's C by vowc (clang -fobjc-arc), never on its own.
 */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#import <objc/message.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreImage/CoreImage.h>
#import <Carbon/Carbon.h>                /* RegisterEventHotKey: the menu bar key, with no permission asked */

typedef void (*VowAppDone)(void *ctx, bool ok, char *out, size_t n);
void vow_app_request(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done);
void vow_app_socket(const char *name, size_t nl, const char *args, size_t al, void *ctx, VowAppDone done);   /* _ws/...: vow_page_ws.h */
extern const char vow_app_js[];          /* generated: window.vow with one function per pub fn */
extern const char vow_app_ui[];          /* the ui/ folder, absolute, when it is not inside the bundle (vowc run) */
extern const bool vow_app_debug;         /* debug build: the Web Inspector is on */
extern const char vow_app_chrome[];      /* generated: {"window": {"min_width", "min_height"}, "menubar": {"icon", "page", "width", "height", "template"}} */

static dispatch_queue_t vowq;            /* the Vow thread: page calls start here, one at a time */
static NSString *uiRoot;
static WKWebView *mainWeb;               /* the main window's page: the one VOW_APP_PROBE runs in */
static BOOL probeLoaded;                 /* the page VOW_APP_PROBE waits for has loaded */
static void showMain(void);              /* brings the main window forward (the app delegate, below) */
static NSString *menuKeyProbe(bool press);   /* probes: (presses the menu bar key, then) "open", "closed" or "window" */
static NSStatusItem *menuItem;           /* the menu bar item, once vow-menubar has made it (main thread) */
static int menuReady;                    /* 1 once menuItem is set (atomic: the program's thread reads it) */
static NSString *menuDefault;            /* vow-menubar's icon, which menubar_icon("") goes back to */
static BOOL menuTemplate = YES;          /* its picture is tinted to match the menu bar (template=no: its own colours) */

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
    case AVAuthorizationStatusNotDetermined:          /* macOS asks the person; open when they say yes */
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL granted) {
            if (granted) dispatch_async(vowq, ^{ if (!camSession) camOpen(w, h); });
        }];
        return [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo] != nil;
    default:
        return false;                                  /* refused or restricted in System Settings */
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
/* page "call.html" uses ... calls f;: a second page, in a web view of its own (VowSide, below) */
typedef struct { const char *name, *js, *connect, *calls; bool mic, cam, screen, rtc; } VowAppPage;
extern const VowAppPage vow_app_pages[];
extern const unsigned long vow_app_npages;
bool vow_app_page_media_ok(const char *page, bool mic, bool cam, bool own_page, bool audio, bool video);
bool vow_app_page_screen_ok(const char *page, bool screen, bool own_page);
extern const char vow_app_connect[];     /* page uses Net("host"): "https://host wss://host", or "" */
extern const bool vow_app_rtc;           /* page uses WebRTC */
bool vow_app_media_ok(bool own_page, bool audio, bool video);
bool vow_app_screen_ok(bool own_page);
extern const bool vow_app_screen;        /* page uses Screen */
/* nothing but the app's own files, and the host page uses Net names. Only the app's own page may frame the sealed page */
static NSString *cspFor(const char *connect, bool sealed) {
    return [NSString stringWithFormat:@"default-src vow:; script-src vow: 'unsafe-inline'; style-src vow: 'unsafe-inline'; "
                                     @"img-src vow: data: blob:; media-src vow: blob: mediastream:; font-src vow: data:; connect-src vow:%s%s; "
                                     @"worker-src vow: blob:; frame-src %s; object-src 'none'",
                                     connect[0] ? " " : "", connect,
                                     sealed ? "vow://app" VOW_APP_SEALED_PATH : "'none'"];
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
@property (copy) NSString *csp;                       /* sent with every file */
@property const VowAppPage *page;                     /* a second page's files; NULL for the app's own page */
@end

@implementation VowScheme
- (instancetype)init { if ((self = [super init])) _live = [NSMutableSet set]; return self; }

- (void)answer:(id<WKURLSchemeTask>)task status:(NSInteger)status type:(NSString *)type body:(NSData *)body extra:(NSDictionary *)extra {
    NSValue *key = [NSValue valueWithNonretainedObject:task];
    if (![self.live containsObject:key]) return;          /* the page gave up on it (navigated, aborted) */
    [self.live removeObject:key];
    NSMutableDictionary *h = [@{@"Content-Type": type, @"Content-Length": [@(body.length) stringValue],
                                @"Content-Security-Policy": self.csp, @"Cache-Control": @"no-store",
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
        if (self.page || vow_app_rtc) {
            [self answer:task status:403 type:@"text/plain" body:[@VOW_APP_SEALED_NONE dataUsingEncoding:NSUTF8StringEncoding] extra:nil];
            return;
        }
        [self answer:task status:200 type:@"text/html" body:[NSData dataWithBytes:vow_app_sealed_page length:sizeof vow_app_sealed_page - 1]
               extra:@{@"Content-Security-Policy": @VOW_APP_SEALED_CSP}];
        return;
    }
    if (self.page && [path hasPrefix:@"/_vow/"]) {               /* the program's own camera is not a second page's to see */
        [self answer:task status:403 type:@"text/plain" body:nil extra:nil]; return;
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

/* ---------- the web view ---------- */
/* Unless the program says page uses WebRTC, the page has none, in any frame. A call goes to whatever address its SDP
   names and no CSP covers it, so page uses Net could not hold it to one host; a script guard is no answer either, since
   an empty iframe brings a fresh RTCPeerConnection. This is WebKit's own switch, for every frame of the view. A WebKit
   without it would leave the page that way out, so the app does not open. */
static void peerConnections(WKPreferences *p, bool rtc) {
    if (rtc) {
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

/* Remembers the last mouse down, so a page that asks to move the window (data-vow-drag) a moment later can
   start the drag from it, while the button is still held. */
static NSEvent *lastDown;
@interface VowWebView : WKWebView
@end
@implementation VowWebView
- (void)mouseDown:(NSEvent *)e { lastDown = e; [super mouseDown:e]; }
/* No floating button over the page's text fields: macOS 27's Write with Siri ignores writingToolsBehavior and
   places its button from where the selection and the text sit on screen, so the page reports neither. Typing,
   dictation and the menus' writing commands still work; only the floating button (and dictation's marker) go. */
- (NSRect)unionRectInVisibleSelectedRange { return NSZeroRect; }
- (NSRect)documentVisibleRect { return NSZeroRect; }
@end

/* ---------- the bridge ---------- */
@class VowSide;
@interface VowBridge : NSObject <WKScriptMessageHandlerWithReply, WKNavigationDelegate, WKUIDelegate>
@property const VowAppPage *page;                    /* a second page's bridge; NULL for the app's own page and its popover */
@property (weak) VowSide *side;
@end

/* ---------- a second page ----------
   Opened by the app's own page with vowPage("call.html"), for what that page must not have itself: WebRTC beside a
   sealed frame. It has a web view, a policy, a script and a bridge of its own, so nothing its line allows reaches the
   page that opened it, and it may call only the functions its line lists. The two exchange text, both ways, here on the
   main thread and past the queue of calls; no frame in either page can (each bridge answers its main frame only).
   WebKit lets a page capture and play sound only while it can be seen, so its view sits in a window of its own that is
   there but clear, takes no clicks and stays when the app hides. It ends, and lets go of the microphone, camera and
   screen, when either page closes it or the page that opened it reloads or goes. */
#define VOW_SIDE_MAX (8u << 20)                      /* text on its way to a page that is not taking it */
@interface VowSide : NSObject
@property const VowAppPage *page;
@property (weak) WKWebView *owner;
@property NSInteger number;                          /* the opening page's own name for it */
@property (strong) WKWebView *web;
@property (strong) NSWindow *window;
@property (strong) VowBridge *bridge;
@property (strong) VowScheme *scheme;
@property (strong) id<NSObject> awake;                    /* keeps the app from being slowed down while nothing of it shows */
@property (strong) NSMutableArray<NSString *> *early;     /* for the second page, before it has loaded */
@property BOOL ready, ended;
@property NSUInteger down, up;
@end
static NSMutableArray<VowSide *> *sides;             /* the open ones; main thread */
static void endSides(WKWebView *owner);
static BOOL openSide(WKWebView *owner, NSString *args, NSString **why);
@implementation VowSide
/* text for window.__vowPage(...) in wv: arguments as JSON */
- (void)tell:(WKWebView *)wv args:(NSArray *)args done:(void (^)(void))done {
    NSData *j = [NSJSONSerialization dataWithJSONObject:args options:0 error:nil];
    if (!j || !wv) { if (done) done(); return; }
    NSString *js = [NSString stringWithFormat:@"window.__vowPage && window.__vowPage(...%@)", [[NSString alloc] initWithData:j encoding:NSUTF8StringEncoding]];
    [wv evaluateJavaScript:js completionHandler:^(id r, NSError *e) { if (done) done(); }];
}
- (void)toSide:(NSString *)text {
    if (self.ended) return;
    self.down += text.length + 1;
    if (self.down > VOW_SIDE_MAX) { [self end:1009 why:@"more waiting for the page than fits (8 MiB)"]; return; }
    if (!self.ready) { [self.early addObject:text]; return; }
    [self tell:self.web args:@[@0, text] done:^{ self.down -= text.length + 1; }];
}
- (void)toOwner:(NSString *)text {
    if (self.ended) return;
    self.up += text.length + 1;
    if (self.up > VOW_SIDE_MAX) { [self end:1009 why:@"more waiting for the app's page than fits (8 MiB)"]; return; }
    [self tell:self.owner args:@[@(self.number), text] done:^{ self.up -= text.length + 1; }];
}
- (void)loaded {
    self.ready = YES;
    NSArray *first = self.early;
    self.early = [NSMutableArray array];
    for (NSString *t in first) { self.down -= t.length + 1; [self toSide:t]; }
}
- (void)end:(int)code why:(NSString *)why {
    if (self.ended) return;
    self.ended = YES;
    [self tell:self.owner args:@[@(self.number), NSNull.null, @(code), why] done:nil];
    WKWebView *web = self.web;
    [web setMicrophoneCaptureState:WKMediaCaptureStateNone completionHandler:nil];
    [web setCameraCaptureState:WKMediaCaptureStateNone completionHandler:nil];
    [web stopLoading];
    dispatch_async(dispatch_get_main_queue(), ^{               /* not from inside one of its own messages */
        [web.configuration.userContentController removeAllScriptMessageHandlers];
        [web removeFromSuperview];
        SEL shut = NSSelectorFromString(@"_close");          /* now, not when the last reference goes */
        if ([web respondsToSelector:shut]) ((void (*)(id, SEL))objc_msgSend)(web, shut);
        [self.window orderOut:nil];
        [NSProcessInfo.processInfo endActivity:self.awake];
        self.web = nil; self.window = nil;
        [sides removeObject:self];
    });
}
@end

/* the answer to a page call, from any thread, now or later */
static void answered(void *ctx, bool ok, char *out, size_t n) {
    void (^reply)(id, NSString *) = (__bridge_transfer void (^)(id, NSString *))ctx;
    NSString *text = out ? [[NSString alloc] initWithBytes:out length:n encoding:NSUTF8StringEncoding] : nil;
    free(out);
    dispatch_async(dispatch_get_main_queue(), ^{ if (ok) reply(text ?: @"", nil); else reply(nil, text ?: @"failed"); });
}
/* page_send: the page's vow.on handlers get the text */
void vow_app_push(const char *quoted, size_t n) {
    NSString *q = [[NSString alloc] initWithBytes:quoted length:n encoding:NSUTF8StringEncoding];
    if (!q) return;
    NSString *js = [NSString stringWithFormat:@"window.__vowPush && window.__vowPush(%@)", q];
    dispatch_async(dispatch_get_main_queue(), ^{ [mainWeb evaluateJavaScript:js completionHandler:nil]; });
}

/* page_picture: the page as it looks now, a JPEG w points wide the caller frees; NULL when there is none to give.
   Called on a Vow thread, never the main one, which draws it */
char *vow_app_picture(int w, size_t *n) {
    __block NSData *jpg = nil;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!mainWeb || !mainWeb.window) { dispatch_semaphore_signal(done); return; }
        WKSnapshotConfiguration *c = [WKSnapshotConfiguration new];
        CGFloat scale = mainWeb.window.backingScaleFactor;
        c.snapshotWidth = @(w / (scale > 0 ? scale : 1));
        [mainWeb takeSnapshotWithConfiguration:c completionHandler:^(NSImage *img, NSError *e) {
            NSBitmapImageRep *r = img ? [NSBitmapImageRep imageRepWithData:img.TIFFRepresentation] : nil;
            jpg = [r representationUsingType:NSBitmapImageFileTypeJPEG properties:@{NSImageCompressionFactor: @0.8}];
            dispatch_semaphore_signal(done);
        }];
    });
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC)) || !jpg.length) return NULL;
    char *out = malloc(jpg.length);
    if (out) { memcpy(out, jpg.bytes, jpg.length); *n = jpg.length; }
    return out;
}

@implementation VowBridge
- (void)userContentController:(WKUserContentController *)ucc didReceiveScriptMessage:(WKScriptMessage *)msg
                 replyHandler:(void (^)(id, NSString *))reply {
    /* WebKit gives the handler to every frame; only the app's own page may call its functions */
    if (!msg.frameInfo.isMainFrame) { reply(nil, @"vow: only the app's own page may call its functions"); return; }
    if (![msg.body isKindOfClass:[NSDictionary class]]) { reply(nil, @"vow: bad message"); return; }
    NSString *name = msg.body[@"name"], *args = msg.body[@"args"];
    if (![name isKindOfClass:[NSString class]] || ![args isKindOfClass:[NSString class]]) { reply(nil, @"vow: bad message"); return; }
    if (self.page) {                                     /* a second page: its line to the page that opened it, and the functions it was given */
        VowSide *side = self.side;
        if (!side || side.ended) { reply(nil, @"vow: this page has ended"); return; }
        if ([name isEqualToString:@"_page/say"]) { [side toOwner:args]; reply(@"", nil); return; }
        if ([name isEqualToString:@"_page/ready"]) { [side loaded]; reply(@"", nil); return; }
        if ([name isEqualToString:@"_page/bye"]) { [side end:1000 why:@""]; reply(@"", nil); return; }
        if ([name containsString:@","] || !strstr(self.page->calls, [NSString stringWithFormat:@",%@,", name].UTF8String ?: "?")) {
            reply(nil, [NSString stringWithFormat:@"vow: %s may not call %@; the program lists what it may: page \"%s\" uses ... calls %@;",
                        self.page->name, name, self.page->name, name]);
            return;
        }
    } else if ([name hasPrefix:@"_page/"]) {
        NSString *why = nil;
        if ([name isEqualToString:@"_page/open"]) { if (openSide(msg.webView, args, &why)) reply(@"", nil); else reply(nil, why); return; }
        NSScanner *sc = [NSScanner scannerWithString:args];
        NSInteger number = 0; [sc scanInteger:&number];
        for (VowSide *side in sides.copy) if (side.owner == msg.webView && side.number == number && !side.ended) {
            NSRange cut = [args rangeOfString:@"\n"];
            if ([name isEqualToString:@"_page/close"]) [side end:1000 why:@""];
            else if (cut.length) [side toSide:[args substringFromIndex:cut.location + 1]];
        }
        reply(@"", nil); return;
    }
    if ([name isEqualToString:@"_vow/click"] && vow_app_debug && getenv("VOW_APP_PROBE")) {   /* probes only */
        [self probeClick:args in:msg.webView]; reply(@"", nil); return;
    }
    if (([name isEqualToString:@"_vow/menukey"] || [name isEqualToString:@"_vow/menustate"]) && vow_app_debug && getenv("VOW_APP_PROBE")) {
        reply(menuKeyProbe([name isEqualToString:@"_vow/menukey"]), nil); return;   /* probes: the key's handler */
    }
    if ([name hasPrefix:@"_vow/"]) { [self shell:name from:msg.webView]; reply(@"", nil); return; }
    NSData *n = [name dataUsingEncoding:NSUTF8StringEncoding], *a = [args dataUsingEncoding:NSUTF8StringEncoding];
    void *ctx = (__bridge_retained void *)[reply copy];
    if ([name hasPrefix:@"_ws/"]) { vow_app_socket(n.bytes, n.length, a.bytes, a.length, ctx, answered); return; }   /* the page's sockets do not wait for calls */
    dispatch_async(vowq, ^{ vow_app_request(n.bytes, n.length, a.bytes, a.length, ctx, answered); });
}

/* the shell's own messages (no Vow function name has a /): moving the window, and showing it from the menu bar */
- (void)shell:(NSString *)name from:(WKWebView *)wv {
    if ([name isEqualToString:@"_vow/drag"]) {
        if (lastDown && lastDown.window == wv.window && (NSEvent.pressedMouseButtons & 1)) [wv.window performWindowDragWithEvent:lastDown];
    } else if ([name isEqualToString:@"_vow/zoom"]) {
        [wv.window performZoom:nil];
    } else if ([name isEqualToString:@"_vow/show"]) {
        showMain();
    } else if ([name isEqualToString:@"_vow/close"] && vow_app_debug && getenv("VOW_APP_PROBE")) {
        [wv.window performClose:nil];                            /* the tests' red button: probes only */
    }
}

/* VOW_APP_PROBE only: "x,y" in the page's CSS pixels, clicked as a mouse would (a real user gesture, so pickers
   and anything else that needs one can be checked without anyone clicking). Sent to this window alone. */
- (void)probeClick:(NSString *)args in:(WKWebView *)wv {
    NSArray *xy = [args componentsSeparatedByString:@","];
    if (xy.count != 2 || !wv.window) return;
    NSPoint at = [wv convertPoint:NSMakePoint([xy[0] doubleValue], [xy[1] doubleValue]) toView:nil];
    for (NSNumber *t in @[@(NSEventTypeLeftMouseDown), @(NSEventTypeLeftMouseUp)]) {
        NSEvent *e = [NSEvent mouseEventWithType:t.unsignedIntegerValue location:at modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime
                                    windowNumber:wv.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
        if (t.unsignedIntegerValue == NSEventTypeLeftMouseDown) [wv mouseDown:e]; else [wv mouseUp:e];   /* the window may be hidden */
    }
}

/* the page stays on vow://app; anything else opens in the default browser */
- (void)webView:(WKWebView *)wv decidePolicyForNavigationAction:(WKNavigationAction *)nav decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSURL *u = nav.request.URL;
    if (self.page) {                                             /* a second page stays itself, and opens nothing */
        BOOL itself = [u.scheme isEqualToString:@"vow"] && [u.host isEqualToString:@"app"]
                      && [u.path isEqualToString:[NSString stringWithFormat:@"/%s", self.page->name]];
        decide(itself ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel); return;
    }
    if ([u.scheme isEqualToString:@"vow"] || [u.scheme isEqualToString:@"about"] || [u.scheme isEqualToString:@"blob"] || [u.scheme isEqualToString:@"data"]) {
        decide(WKNavigationActionPolicyAllow); return;
    }
    /* only the app's own page opens the browser: a script in a sandboxed frame can press its own link, and an address
       can carry out anything the frame was shown */
    if (nav.sourceFrame.isMainFrame && nav.navigationType == WKNavigationTypeLinkActivated && ([u.scheme isEqualToString:@"https"] || [u.scheme isEqualToString:@"http"] || [u.scheme isEqualToString:@"mailto"]))
        [[NSWorkspace sharedWorkspace] openURL:u];
    decide(WKNavigationActionPolicyCancel);
}

/* the page that opened a second one has reloaded or gone somewhere else: its calls end with it */
- (void)webView:(WKWebView *)wv didCommitNavigation:(WKNavigation *)nav {
    if (self.page) self.side.ready = NO;                         /* a second page that reloads says when it listens again */
    else endSides(wv);
}
- (void)webViewWebContentProcessDidTerminate:(WKWebView *)wv {
    if (self.page) [self.side end:1006 why:@"the page stopped working"];
    else {                                                       /* what WebKit does by itself when nobody asks to be told: */
        static NSDate *last;                                     /* once, not for ever for a page that crashes as it loads */
        endSides(wv);
        if (!last || -last.timeIntervalSinceNow > 30) [wv reload];
        last = [NSDate date];
    }
}

/* VOW_APP_PROBE (debug builds only): run this JavaScript in the page once it loads, print what it returns as
   one JSON line, and quit. How the tests and agents check an app without anyone clicking. */
- (void)webView:(WKWebView *)wv didFinishNavigation:(WKNavigation *)nav {
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (!probe || !*probe || wv != mainWeb) return;
    probeLoaded = YES;
    NSString *body = [NSString stringWithFormat:@"return JSON.stringify(await (async () => { %@ })());", [NSString stringWithUTF8String:probe]];
    [wv callAsyncJavaScript:body arguments:@{} inFrame:nil inContentWorld:WKContentWorld.pageWorld
          completionHandler:^(id result, NSError *err) {
        if (err) { fprintf(stdout, "{\"probe_error\": \"%s\"}\n", [[err.userInfo[@"WKJavaScriptExceptionMessage"] ?: err.localizedDescription stringByReplacingOccurrencesOfString:@"\"" withString:@"'"] UTF8String]); }
        else fprintf(stdout, "%s\n", [result isKindOfClass:[NSString class]] ? [result UTF8String] : "null");
        fflush(stdout);
        exit(err ? 1 : 0);
    }];
}

/* <input type="file">: the system's open panel, for one file, several (multiple) or a folder (webkitdirectory), in
   the app's page, its popover and sealed frames alike. The page gets only what was chosen; Cancel gives nothing.
   VOW_APP_PICK (debug builds with VOW_APP_PROBE only) answers the panel unseen with those ;-separated paths, ""
   for Cancel: how the tests and agents check a picker without anyone clicking. */
- (void)webView:(WKWebView *)wv runOpenPanelWithParameters:(WKOpenPanelParameters *)params
        initiatedByFrame:(WKFrameInfo *)frame completionHandler:(void (^)(NSArray<NSURL *> *))done {
    if (self.page) { done(nil); return; }                        /* a page nobody sees asks nobody anything */
    const char *pick = vow_app_debug && getenv("VOW_APP_PROBE") ? getenv("VOW_APP_PICK") : NULL;
    if (pick) {
        NSMutableArray<NSURL *> *urls = [NSMutableArray array];
        for (NSString *f in [[NSString stringWithUTF8String:pick] componentsSeparatedByString:@";"])
            if (f.length) [urls addObject:[NSURL fileURLWithPath:f]];
        done(urls.count ? urls : nil);
        return;
    }
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = params.allowsMultipleSelection;
    panel.canChooseDirectories = params.allowsDirectories;
    panel.canChooseFiles = !params.allowsDirectories;
    [NSApp activateIgnoringOtherApps:YES];
    if (wv.window && wv.window.isVisible && ![wv.window isKindOfClass:NSClassFromString(@"_NSPopoverWindow")])
        [panel beginSheetModalForWindow:wv.window completionHandler:^(NSModalResponse r) { done(r == NSModalResponseOK ? panel.URLs : nil); }];
    else                                                         /* from the popover: a panel of its own */
        [panel beginWithCompletionHandler:^(NSModalResponse r) { done(r == NSModalResponseOK ? panel.URLs : nil); }];
}

/* target=_blank links: the same rule */
- (WKWebView *)webView:(WKWebView *)wv createWebViewWithConfiguration:(WKWebViewConfiguration *)c forNavigationAction:(WKNavigationAction *)nav windowFeatures:(WKWindowFeatures *)f {
    NSURL *u = nav.request.URL;
    if (!self.page && ([u.scheme isEqualToString:@"https"] || [u.scheme isEqualToString:@"http"])) [[NSWorkspace sharedWorkspace] openURL:u];
    return nil;
}

/* the microphone and camera: each only when the page declares it, and only for the app's own page */
- (void)webView:(WKWebView *)wv requestMediaCapturePermissionForOrigin:(WKSecurityOrigin *)origin initiatedByFrame:(WKFrameInfo *)frame
           type:(WKMediaCaptureType)type decisionHandler:(void (^)(WKPermissionDecision))decide API_AVAILABLE(macos(12.0)) {
    bool own = [origin.protocol isEqualToString:@"vow"] && [origin.host isEqualToString:@"app"];
    bool audio = type == WKMediaCaptureTypeMicrophone || type == WKMediaCaptureTypeCameraAndMicrophone;
    bool video = type == WKMediaCaptureTypeCamera || type == WKMediaCaptureTypeCameraAndMicrophone;
    const VowAppPage *p = self.page;
    decide((p ? vow_app_page_media_ok(p->name, p->mic, p->cam, own, audio, video) : vow_app_media_ok(own, audio, video)) ? WKPermissionDecisionGrant : WKPermissionDecisionDeny);
}

/* the screen: with page uses Screen this method is hidden from WebKit (respondsToSelector below), which then shows the
   system's own picker of screens and windows; without it every request ends here, refused */
- (void)_webView:(WKWebView *)wv requestDisplayCapturePermissionForOrigin:(WKSecurityOrigin *)origin initiatedByFrame:(WKFrameInfo *)frame
 withSystemAudio:(BOOL)audio decisionHandler:(void (^)(NSInteger))decide {
    bool own = [origin.protocol isEqualToString:@"vow"] && [origin.host isEqualToString:@"app"];
    if (self.page) vow_app_page_screen_ok(self.page->name, self.page->screen, own); else vow_app_screen_ok(own);
    decide(0);                                                          /* WKDisplayCapturePermissionDecisionDeny */
}
- (BOOL)respondsToSelector:(SEL)s {
    if ((self.page ? self.page->screen : vow_app_screen) && s == @selector(_webView:requestDisplayCapturePermissionForOrigin:initiatedByFrame:withSystemAudio:decisionHandler:)) return NO;
    return [super respondsToSelector:s];
}

/* alert, confirm and prompt as real sheets */
- (void)webView:(WKWebView *)wv runJavaScriptAlertPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(void))done {
    if (self.page) { done(); return; }
    NSAlert *a = [[NSAlert alloc] init]; a.messageText = m;
    [a beginSheetModalForWindow:wv.window completionHandler:^(NSModalResponse r) { done(); }];
}
- (void)webView:(WKWebView *)wv runJavaScriptConfirmPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(BOOL))done {
    if (self.page) { done(NO); return; }
    NSAlert *a = [[NSAlert alloc] init]; a.messageText = m; [a addButtonWithTitle:@"OK"]; [a addButtonWithTitle:@"Cancel"];
    [a beginSheetModalForWindow:wv.window completionHandler:^(NSModalResponse r) { done(r == NSAlertFirstButtonReturn); }];
}
@end

/* ---------- the title bar: the page runs underneath it, and this strip still moves the window ---------- */
@interface VowTitleStrip : NSView
@end
@implementation VowTitleStrip
- (BOOL)mouseDownCanMoveWindow { return YES; }
- (void)mouseDown:(NSEvent *)e {
    if (e.clickCount == 2) {                                     /* what the person set for a title-bar double click */
        NSString *a = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
        if ([a isEqualToString:@"Minimize"]) [self.window performMiniaturize:nil];
        else if (![a isEqualToString:@"None"]) [self.window performZoom:nil];
    } else [self.window performWindowDragWithEvent:e];
}
@end

static NSString *insetJS(CGFloat px) {
    return [NSString stringWithFormat:@"document.documentElement.style.setProperty('--vow-titlebar', '%.0fpx')", px];
}

/* ---------- the app ---------- */
@interface VowFill : NSView
@property (strong) NSColor *fill;
@end
@implementation VowFill
- (void)drawRect:(NSRect)r { [self.fill setFill]; NSRectFill(r); }
- (NSView *)hitTest:(NSPoint)p { return nil; }
@end
static NSColor *cssColor(NSString *css) {                      /* "rgb(r, g, b)" or "rgba(r, g, b, a)" */
    NSScanner *sc = [NSScanner scannerWithString:css ?: @""];
    sc.charactersToBeSkipped = [NSCharacterSet characterSetWithCharactersInString:@"rgba( ,)/"];
    double v[4] = { 0, 0, 0, 1 }; int n = 0;
    while (n < 4 && [sc scanDouble:&v[n]]) n++;
    if (n < 3 || v[3] <= 0) return nil;
    return [NSColor colorWithSRGBRed:v[0] / 255 green:v[1] / 255 blue:v[2] / 255 alpha:v[3]];
}
@interface VowAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property (strong) NSWindow *window;
@property (strong) WKWebView *web;
@property (strong) NSStatusItem *status;
@property (strong) NSPopover *popover;
@property (strong) WKWebView *popWeb;
@property (strong) VowBridge *bridge;
@property (strong) VowScheme *scheme;
@property (copy) NSString *name;
@property (strong) VowTitleStrip *strip;
@property CGFloat titlebar;
@end

static NSMenuItem *item(NSString *title, SEL action, NSString *key, NSEventModifierFlags mods) {
    NSMenuItem *i = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    i.keyEquivalentModifierMask = mods;
    return i;
}

@implementation VowAppDelegate
- (void)buildMenus {
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenu *app = [[NSMenu alloc] initWithTitle:self.name];
    [app addItem:item([@"About " stringByAppendingString:self.name], @selector(orderFrontStandardAboutPanel:), @"", 0)];
    [app addItem:[NSMenuItem separatorItem]];
    [app addItem:item([@"Hide " stringByAppendingString:self.name], @selector(hide:), @"h", NSEventModifierFlagCommand)];
    [app addItem:item(@"Hide Others", @selector(hideOtherApplications:), @"h", NSEventModifierFlagCommand | NSEventModifierFlagOption)];
    [app addItem:item(@"Show All", @selector(unhideAllApplications:), @"", 0)];
    [app addItem:[NSMenuItem separatorItem]];
    [app addItem:item([@"Quit " stringByAppendingString:self.name], @selector(terminate:), @"q", NSEventModifierFlagCommand)];
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItem:item(@"Undo", @selector(undo:), @"z", NSEventModifierFlagCommand)];
    [edit addItem:item(@"Redo", @selector(redo:), @"z", NSEventModifierFlagCommand | NSEventModifierFlagShift)];
    [edit addItem:[NSMenuItem separatorItem]];
    [edit addItem:item(@"Cut", @selector(cut:), @"x", NSEventModifierFlagCommand)];
    [edit addItem:item(@"Copy", @selector(copy:), @"c", NSEventModifierFlagCommand)];
    [edit addItem:item(@"Paste", @selector(paste:), @"v", NSEventModifierFlagCommand)];
    [edit addItem:item(@"Select All", @selector(selectAll:), @"a", NSEventModifierFlagCommand)];
    NSMenu *view = [[NSMenu alloc] initWithTitle:@"View"];
    [view addItem:item(@"Enter Full Screen", @selector(toggleFullScreen:), @"f", NSEventModifierFlagCommand | NSEventModifierFlagControl)];
    if (vow_app_debug) [view addItem:item(@"Reload Page", @selector(reload:), @"r", NSEventModifierFlagCommand)];
    NSMenu *win = [[NSMenu alloc] initWithTitle:@"Window"];
    [win addItem:item(@"Minimize", @selector(performMiniaturize:), @"m", NSEventModifierFlagCommand)];
    [win addItem:item(@"Zoom", @selector(performZoom:), @"", 0)];
    [win addItem:item(@"Close", @selector(performClose:), @"w", NSEventModifierFlagCommand)];
    for (NSMenu *m in @[app, edit, view, win]) {
        NSMenuItem *top = [[NSMenuItem alloc] init]; top.submenu = m; [bar addItem:top];
    }
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = win;
}

- (void)reload:(id)sender { [self.web reload]; [self.popWeb reload]; }

/* a web view on the app's vow:// pages, with window.vow; the main window and the menu bar popover each have one */
- (WKWebView *)webView:(NSRect)frame store:(WKWebsiteDataStore *)store { return [self webView:frame store:store scheme:self.scheme bridge:self.bridge]; }
/* bridge.page: which page it is for; a second page gets what its own line says and nothing of the app's page's */
- (WKWebView *)webView:(NSRect)frame store:(WKWebsiteDataStore *)store scheme:(VowScheme *)scheme bridge:(VowBridge *)bridge {
    const VowAppPage *page = bridge.page;
    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    [cfg setURLSchemeHandler:scheme forURLScheme:@"vow"];
    [cfg.userContentController addScriptMessageHandlerWithReply:bridge contentWorld:WKContentWorld.pageWorld name:@"vow"];
    WKUserScript *js = [[WKUserScript alloc] initWithSource:[NSString stringWithUTF8String:page ? page->js : vow_app_js]
                                              injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES];
    [cfg.userContentController addUserScript:js];
    cfg.websiteDataStore = store;                                /* no cookies or storage outlive the run */
    cfg.preferences.elementFullscreenEnabled = YES;
    peerConnections(cfg.preferences, page ? page->rtc : vow_app_rtc);
    /* WebKit puts a page to sleep once it is in no window, as the menu bar's is when closed. In an app with a second
       page either of its pages may have a call going, and must hear it */
    if (@available(macOS 14.0, *)) if (vow_app_npages) cfg.preferences.inactiveSchedulingPolicy = WKInactiveSchedulingPolicyNone;
    SEL share = NSSelectorFromString(@"_setScreenCaptureEnabled:");
    if ([cfg.preferences respondsToSelector:share]) ((void (*)(id, SEL, BOOL))objc_msgSend)(cfg.preferences, share, page ? page->screen : vow_app_screen);
    cfg.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
    if (@available(macOS 15.0, *)) cfg.writingToolsBehavior = NSWritingToolsBehaviorNone;   /* no Writing Tools button on text fields */
    /* VOW_APP_FAKE_MIC (debug builds only): WebKit's own stand-in devices, so tests reach the decision with no microphone */
    SEL mock = NSSelectorFromString(@"_setMockCaptureDevicesEnabled:");
    if (vow_app_debug && getenv("VOW_APP_FAKE_MIC")) {
        if ([cfg.preferences respondsToSelector:mock]) ((void (*)(id, SEL, BOOL))objc_msgSend)(cfg.preferences, mock, YES);
        else fprintf(stderr, "vow: this WebKit has no stand-in devices; VOW_APP_FAKE_MIC does nothing\n");
    }
    WKWebView *web = [[VowWebView alloc] initWithFrame:frame configuration:cfg];
    web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    web.navigationDelegate = bridge;
    web.UIDelegate = bridge;
    web.allowsMagnification = NO;
    [web setValue:@NO forKey:@"drawsBackground"];                /* no white flash before the page paints */
    if (@available(macOS 13.3, *)) web.inspectable = vow_app_debug;
    return web;
}

- (BOOL)open:(NSString *)name number:(NSInteger)number for:(WKWebView *)owner why:(NSString **)why {
    const VowAppPage *page = NULL;
    for (unsigned long i = 0; i < vow_app_npages; i++) if (!strcmp(vow_app_pages[i].name, name.UTF8String ?: "")) page = &vow_app_pages[i];
    if (!page) { *why = [NSString stringWithFormat:@"the program declares no page \"%@\": page \"%@\" uses ...;", name, name]; return NO; }
    for (VowSide *s in sides) if (s.page == page && !s.ended) { *why = [NSString stringWithFormat:@"%@ is open already; close it first", name]; return NO; }
    VowSide *s = [[VowSide alloc] init];
    s.page = page; s.owner = owner; s.number = number; s.early = [NSMutableArray array];
    s.scheme = [[VowScheme alloc] init];
    s.scheme.csp = cspFor(page->connect, false); s.scheme.page = page;
    s.bridge = [[VowBridge alloc] init];
    s.bridge.page = page; s.bridge.side = s;
    s.web = [self webView:NSMakeRect(0, 0, 1280, 720) store:WKWebsiteDataStore.nonPersistentDataStore scheme:s.scheme bridge:s.bridge];
    /* it is never looked at, so nothing about it may slow down when the app is hidden or behind others */
    WKPreferences *p = s.web.configuration.preferences;
    for (NSString *n in @[@"_setHiddenPageDOMTimerThrottlingEnabled:", @"_setPageVisibilityBasedProcessSuppressionEnabled:"]) {
        SEL off = NSSelectorFromString(n);
        if ([p respondsToSelector:off]) ((void (*)(id, SEL, BOOL))objc_msgSend)(p, off, NO);
    }
    SEL cover = NSSelectorFromString(@"_setWindowOcclusionDetectionEnabled:");
    if ([s.web respondsToSelector:cover]) ((void (*)(id, SEL, BOOL))objc_msgSend)(s.web, cover, NO);
    NSRect at = NSScreen.screens.firstObject.frame;
    NSWindow *w = s.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(NSMinX(at), NSMinY(at), 2, 2) styleMask:NSWindowStyleMaskBorderless
                                                           backing:NSBackingStoreBuffered defer:NO];
    w.releasedWhenClosed = NO; w.opaque = NO; w.backgroundColor = NSColor.clearColor; w.alphaValue = 0; w.hasShadow = NO;
    w.ignoresMouseEvents = YES; w.canHide = NO; w.excludedFromWindowsMenu = YES; w.sharingType = NSWindowSharingNone;
    w.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary
                         | NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenAuxiliary;
    w.accessibilityElement = NO;
    s.web.autoresizingMask = 0;                                  /* the page keeps its size in a window of two points */
    [w.contentView addSubview:s.web];
    [w orderBack:nil];
    [sides addObject:s];
    s.awake = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep reason:name];
    [s.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:[@"vow://app/" stringByAppendingString:name]]]];
    return YES;
}

/* Screens: the window stays on the screen it was last on. Opened from the menu bar (its item, or its popover's
   page), a hidden window comes up on that screen instead, where the person is looking. Nothing here centres on the
   main display: AppKit's center does, so the window is placed by hand. */
static NSScreen *screenWithMouse(void) {
    NSPoint m = NSEvent.mouseLocation;
    for (NSScreen *s in NSScreen.screens) if (NSMouseInRect(m, s.frame, NO)) return s;
    return NSScreen.mainScreen;
}
static void centreOn(NSWindow *w, NSScreen *s) {
    NSRect v = s.visibleFrame, f = w.frame;
    f.size.width = MIN(f.size.width, v.size.width); f.size.height = MIN(f.size.height, v.size.height);
    f.origin = NSMakePoint(NSMidX(v) - f.size.width / 2, NSMidY(v) - f.size.height / 2);
    [w setFrame:f display:NO];
}
static bool onScreen(NSRect f, NSScreen *s) { return NSIntersectsRect(f, s.visibleFrame); }
/* a hidden window moves to screen s, at the same place relative to it */
static void moveTo(NSWindow *w, NSScreen *s) {
    NSScreen *was = nil;
    for (NSScreen *o in NSScreen.screens) if (onScreen(w.frame, o)) { was = o; break; }
    if (was == s || onScreen(w.frame, s)) return;
    if (!was) { centreOn(w, s); return; }
    NSRect f = w.frame, a = was.visibleFrame, b = s.visibleFrame;
    f.size.width = MIN(f.size.width, b.size.width); f.size.height = MIN(f.size.height, b.size.height);
    CGFloat rx = a.size.width > f.size.width ? (f.origin.x - a.origin.x) / (a.size.width - f.size.width) : 0.5;
    CGFloat ry = a.size.height > f.size.height ? (f.origin.y - a.origin.y) / (a.size.height - f.size.height) : 0.5;
    f.origin = NSMakePoint(b.origin.x + MAX(0, MIN(1, rx)) * (b.size.width - f.size.width),
                           b.origin.y + MAX(0, MIN(1, ry)) * (b.size.height - f.size.height));
    [w setFrame:f display:NO];
}

- (void)showMain:(id)sender {
    NSScreen *from = nil;                                       /* the menu bar the person just used, if any */
    if (self.popover.shown) from = self.popWeb.window.screen;
    else if ([sender isKindOfClass:[NSView class]]) from = ((NSView *)sender).window.screen;
    [self.popover performClose:nil];
    if (from && !self.window.visible) moveTo(self.window, from);
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

/* a picture in ui/ sized for the menu bar, or nil if the name leaves ui/ or is not a picture */
static NSImage *menuPicture(NSString *name) {
    NSString *file = [[uiRoot stringByAppendingPathComponent:name] stringByStandardizingPath];
    if (![file hasPrefix:[uiRoot stringByAppendingString:@"/"]]) return nil;
    NSImage *img = [[NSImage alloc] initWithContentsOfFile:file];
    if (!img || img.size.height <= 0) return nil;
    CGFloat h = 18;
    img.size = NSMakeSize(img.size.width * h / img.size.height, h);
    img.template = menuTemplate;
    return img;
}

/* menubar_icon(name), from the program's thread: the picture is read there, then shown on the main thread */
bool vow_app_menubar_icon(const char *name) {
    NSString *n = [NSString stringWithUTF8String:name];
    if (!n || !__atomic_load_n(&menuReady, __ATOMIC_ACQUIRE)) return false;
    if (n.length == 0) n = menuDefault;
    NSImage *img = menuPicture(n);
    if (!img) return false;
    dispatch_async(dispatch_get_main_queue(), ^{ menuItem.button.image = img; });
    return true;
}

/* the menu bar item: its icon is a picture in ui/, drawn as a template so it follows the menu bar's colour
   (template=no: in its own colours).
   With a page, a click opens that page in a popover; without one, a click brings the window forward. */
- (void)menuBar:(NSDictionary *)mb store:(WKWebsiteDataStore *)store {
    menuTemplate = ![mb[@"template"] isEqual:@"no"];
    menuDefault = mb[@"icon"];
    NSImage *img = menuPicture(mb[@"icon"]);
    if (!img) { fprintf(stderr, "menu bar: could not read ui/%s as a picture\n", [mb[@"icon"] UTF8String]); return; }
    self.status = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    menuItem = self.status;
    [self menuKey:mb];
    __atomic_store_n(&menuReady, 1, __ATOMIC_RELEASE);
    self.status.button.image = img;
    self.status.button.toolTip = self.name;
    self.status.button.target = self;
    self.status.button.action = @selector(menuBarClicked:);
    NSString *page = mb[@"page"];
    if (![page isKindOfClass:[NSString class]]) return;
    NSSize size = NSMakeSize([mb[@"width"] doubleValue], [mb[@"height"] doubleValue]);
    WKWebView *web = [self webView:NSMakeRect(0, 0, size.width, size.height) store:store];
    NSURL *url = [NSURL URLWithString:[@"vow://app/" stringByAppendingString:[page stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.URLPathAllowedCharacterSet]]];
    [web loadRequest:[NSURLRequest requestWithURL:url]];
    NSViewController *vc = [[NSViewController alloc] init];
    vc.view = web;
    self.popWeb = web;
    self.popover = [[NSPopover alloc] init];
    self.popover.contentViewController = vc;
    self.popover.contentSize = size;
    self.popover.behavior = NSPopoverBehaviorTransient;       /* a click anywhere else closes it */
}

/* The popover's arrow is drawn by its frame in the system's glass, while the page paints only the part below it,
   so a page with its own background had an arrow of another colour. The frame takes the page's background
   instead: a view under the page fills the whole popover window, whose shape is the bubble and its arrow.
   A page with no background of its own keeps the system's glass. */
- (void)matchPopover {
    NSString *js = @"(function(){var c=getComputedStyle(document.body).backgroundColor;"
                    "if(/rgba\\([^)]*,\\s*0\\)$/.test(c)||c==='transparent')c=getComputedStyle(document.documentElement).backgroundColor;return c;})()";
    [self.popWeb evaluateJavaScript:js completionHandler:^(id got, NSError *err) {
        NSColor *c = [got isKindOfClass:[NSString class]] ? cssColor(got) : nil;
        NSView *frame = self.popWeb.window.contentView.superview;
        if (!frame) return;
        VowFill *fill = nil;
        for (NSView *v in frame.subviews) if ([v isKindOfClass:[VowFill class]]) fill = (VowFill *)v;
        if (!c) { [fill removeFromSuperview]; return; }
        if (!fill) {
            fill = [[VowFill alloc] initWithFrame:frame.bounds];
            fill.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            [frame addSubview:fill positioned:NSWindowBelow relativeTo:nil];
        }
        fill.fill = c;
        fill.needsDisplay = YES;
    }];
}

/* key=ctrl+option+k in vow-menubar: that key, whatever app is in front, does what a click on the item does */
static OSStatus menuKeyPressed(EventHandlerCallRef next, EventRef ev, void *data) {
    (void)next; (void)ev; (void)data;
    [(VowAppDelegate *)NSApp.delegate menuBarClicked:nil];
    return noErr;
}
static const struct { const char *name; UInt32 code; } menuKeyCodes[] = {
    {"a", 0}, {"s", 1}, {"d", 2}, {"f", 3}, {"h", 4}, {"g", 5}, {"z", 6}, {"x", 7}, {"c", 8}, {"v", 9}, {"b", 11},
    {"q", 12}, {"w", 13}, {"e", 14}, {"r", 15}, {"y", 16}, {"t", 17}, {"1", 18}, {"2", 19}, {"3", 20}, {"4", 21},
    {"6", 22}, {"5", 23}, {"9", 25}, {"7", 26}, {"8", 28}, {"0", 29}, {"o", 31}, {"u", 32}, {"i", 34}, {"p", 35},
    {"l", 37}, {"j", 38}, {"k", 40}, {"n", 45}, {"m", 46}, {"space", 49}, {"f1", 122}, {"f2", 120}, {"f3", 99},
    {"f4", 118}, {"f5", 96}, {"f6", 97}, {"f7", 98}, {"f8", 100}, {"f9", 101}, {"f10", 109}, {"f11", 103}, {"f12", 111},
};
- (void)menuKey:(NSDictionary *)mb {
    NSString *key = mb[@"key"];
    if (![key isKindOfClass:[NSString class]]) return;
    UInt32 code = UINT32_MAX, mods = 0;
    for (size_t i = 0; i < sizeof menuKeyCodes / sizeof *menuKeyCodes; i++)
        if (!strcmp(menuKeyCodes[i].name, key.UTF8String)) code = menuKeyCodes[i].code;
    for (NSString *m in mb[@"key_mods"]) {
        if ([m isEqual:@"ctrl"]) mods |= controlKey; else if ([m isEqual:@"option"]) mods |= optionKey;
        else if ([m isEqual:@"cmd"]) mods |= cmdKey; else if ([m isEqual:@"shift"]) mods |= shiftKey;
    }
    if (code == UINT32_MAX) return;
    EventTypeSpec spec = { kEventClassKeyboard, kEventHotKeyPressed };
    InstallApplicationEventHandler(NewEventHandlerUPP(menuKeyPressed), 1, &spec, NULL, NULL);
    EventHotKeyRef ref;
    OSStatus r = RegisterEventHotKey(code, mods, (EventHotKeyID){ 'vowk', 1 }, GetApplicationEventTarget(), 0, &ref);
    if (r != noErr) fprintf(stderr, "menu bar: the key %s is taken by another app\n", key.UTF8String);
    else if (vow_app_debug && getenv("VOW_APP_PROBE")) fprintf(stderr, "menu bar: key registered\n");
}

- (void)menuBarClicked:(id)sender {
    /* the button that was clicked: each screen's menu bar has its own copy of the item */
    NSView *button = [sender isKindOfClass:[NSView class]] && ((NSView *)sender).window ? sender : self.status.button;
    if (!self.popover) { [self showMain:button]; return; }
    if (self.popover.shown) { [self.popover performClose:nil]; return; }
    /* shown first, then the app activated: activating first can move the menu bar, and the popover with it,
       to the screen of the app's last window */
    [self.popover showRelativeToRect:button.bounds ofView:button preferredEdge:NSRectEdgeMinY];
    [self matchPopover];
    [NSApp activateIgnoringOtherApps:YES];
    [self.popWeb.window makeKeyWindow];
}

- (void)applicationDidFinishLaunching:(NSNotification *)n {
    [self buildMenus];
    self.scheme = [[VowScheme alloc] init];
    self.scheme.csp = cspFor(vow_app_connect, !vow_app_rtc);
    self.bridge = [[VowBridge alloc] init];
    WKWebsiteDataStore *store = [WKWebsiteDataStore nonPersistentDataStore];   /* shared by both pages, for this run */
    NSData *cj = [NSData dataWithBytes:vow_app_chrome length:strlen(vow_app_chrome)];
    NSDictionary *chrome = [NSJSONSerialization JSONObjectWithData:cj options:0 error:nil];
    if (![chrome isKindOfClass:[NSDictionary class]]) chrome = @{};

    NSRect frame = NSMakeRect(0, 0, 1100, 720);
    self.window = [[NSWindow alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                  | NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:NO];
    self.window.releasedWhenClosed = NO;                         /* closing hides it: the menu bar item and the Dock icon bring it back */
    self.window.title = self.name;
    self.window.titlebarAppearsTransparent = YES;                /* one surface, like Notes or Photos */
    self.window.titleVisibility = NSWindowTitleHidden;
    self.titlebar = NSHeight(self.window.frame) - NSHeight(self.window.contentLayoutRect);
    NSNumber *mw = chrome[@"window"][@"min_width"], *mh = chrome[@"window"][@"min_height"];   /* vow-window min=WxH */
    if ([mw isKindOfClass:[NSNumber class]] && [mh isKindOfClass:[NSNumber class]])
        self.window.contentMinSize = NSMakeSize(mw.doubleValue, mh.doubleValue);
    else self.window.minSize = NSMakeSize(420, 300);
    self.window.delegate = self;
    self.window.tabbingMode = NSWindowTabbingModeDisallowed;
    /* reopens where the person left it, on that screen; the first time, or if that screen is gone, in the middle of
       the screen the person is using */
    bool placed = [self.window setFrameUsingName:@"main"];
    bool seen = false;
    for (NSScreen *o in NSScreen.screens) if (onScreen(self.window.frame, o)) seen = true;
    if (!placed || !seen) centreOn(self.window, screenWithMouse());
    self.window.frameAutosaveName = @"main";

    self.web = mainWeb = [self webView:self.window.contentView.bounds store:store];
    /* the page learns the title bar's height as var(--vow-titlebar), to keep its content clear of the window buttons */
    NSString *inset = [NSString stringWithFormat:@"{ const s = new CSSStyleSheet(); s.replaceSync(':root { --vow-titlebar: %.0fpx; }'); "
                       @"document.adoptedStyleSheets = [...document.adoptedStyleSheets, s]; }", self.titlebar];
    [self.web.configuration.userContentController addUserScript:[[WKUserScript alloc] initWithSource:inset
        injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    self.window.backgroundColor = NSColor.windowBackgroundColor;
    [self.window.contentView addSubview:self.web];
    NSRect cb = self.window.contentView.bounds;
    self.strip = [[VowTitleStrip alloc] initWithFrame:NSMakeRect(0, NSHeight(cb) - self.titlebar, NSWidth(cb), self.titlebar)];
    self.strip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [self.window.contentView addSubview:self.strip positioned:NSWindowAbove relativeTo:self.web];

    [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:@"vow://app/"]]];
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (probe && *probe) {                                       /* a probe runs without showing the window */
        /* except with stand-in devices: WebKit holds getUserMedia back until the page can be seen
           (a second page is, in its own window: VOW_APP_FAKE_MIC=hidden) */
        if (getenv("VOW_APP_FAKE_MIC") && strcmp(getenv("VOW_APP_FAKE_MIC"), "hidden")) [self.window orderFrontRegardless];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            if (probeLoaded) return;                                 /* loaded: the probe runs as long as it needs */
            fprintf(stdout, "{\"probe_error\": \"the page did not load within 30 seconds\"}\n"); fflush(stdout); exit(1);
        });
    }
    if ([chrome[@"menubar"] isKindOfClass:[NSDictionary class]]) [self menuBar:chrome[@"menubar"] store:store];
    if (probe && *probe) return;
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (void)windowWillEnterFullScreen:(NSNotification *)n { self.strip.hidden = YES; [self.web evaluateJavaScript:insetJS(0) completionHandler:nil]; }
- (void)windowDidExitFullScreen:(NSNotification *)n { self.strip.hidden = NO; [self.web evaluateJavaScript:insetJS(self.titlebar) completionHandler:nil]; }

/* a second page's window is there but unseen, so it must not keep an app going that the person has closed */
- (void)windowWillClose:(NSNotification *)n {
    if (n.object == self.window && !self.status && sides.count) dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; });
}

/* with a menu bar item the app keeps running when its window closes; the item or the Dock icon brings it back */
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { return self.status == nil; }
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)visible {
    if (!visible) [self showMain:nil];
    return YES;
}
- (void)applicationWillTerminate:(NSNotification *)n { dispatch_sync(vowq, ^{ vow_app_camera_stop(); }); fflush(stdout); }
@end

static BOOL openSide(WKWebView *owner, NSString *args, NSString **why) {      /* "NUMBER\nNAME" */
    NSArray<NSString *> *a = [args componentsSeparatedByString:@"\n"];
    if (a.count != 2) { *why = @"vow: bad message"; return NO; }
    if (!sides) sides = [NSMutableArray array];
    return [(VowAppDelegate *)NSApp.delegate open:a[1] number:a[0].integerValue for:owner why:why];
}
static void endSides(WKWebView *owner) {
    for (VowSide *s in sides.copy) if (s.owner == owner) { s.owner = nil; [s end:1000 why:@""]; }
}
static void showMain(void) { [(VowAppDelegate *)NSApp.delegate showMain:nil]; }
static NSString *menuKeyProbe(bool press) {
    if (press) menuKeyPressed(NULL, NULL, NULL);
    VowAppDelegate *d = (VowAppDelegate *)NSApp.delegate;
    return d.popover ? (d.popover.shown ? @"open" : @"closed") : @"window";
}

int vow_app_run(const char *name) {
    @autoreleasepool {
        vowq = dispatch_queue_create("dev.vow.app", DISPATCH_QUEUE_SERIAL);
        dispatch_set_target_queue(vowq, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
        camq = dispatch_queue_create("dev.vow.camera", DISPATCH_QUEUE_SERIAL);
        camCond = [[NSCondition alloc] init];
        camCI = [CIContext contextWithOptions:@{kCIContextUseSoftwareRenderer: @NO}];
        NSString *res = [[NSBundle mainBundle] resourcePath];
        NSString *bundled = [res stringByAppendingPathComponent:@"ui"];
        BOOL isDir = NO;
        if ([[NSFileManager defaultManager] fileExistsAtPath:bundled isDirectory:&isDir] && isDir) uiRoot = bundled;
        else uiRoot = [NSString stringWithUTF8String:vow_app_ui];
        uiRoot = [uiRoot stringByStandardizingPath];
        NSApplication *app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        VowAppDelegate *d = [[VowAppDelegate alloc] init];
        d.name = [NSString stringWithUTF8String:name];
        app.delegate = d;
        [app run];
    }
    return 0;
}
