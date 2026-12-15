/* vow_app_mac.m - the macOS shell for vowc build --app.
 *
 * A native window (AppKit: menus, title bar, full screen, dark mode) around the system web view (WKWebView).
 * The page is the app's ui/ folder, served on the app's own vow:// scheme with a Content Security Policy that
 * allows nothing else: no internet, no files, no devices. Everything the app does goes through its pub Vow
 * functions: vow.js turns vow.NAME(...) into a message, this file runs it on the Vow thread (one call at a time,
 * so the window never waits) and answers the page's promise.
 *
 * Camera frames skip JSON: vow://app/_vow/camera/frame?after=N waits for a frame newer than N and answers with a
 * JPEG made on the GPU by Core Image, so the page draws each frame once, as soon as it exists.
 * Compiled with the program's C by vowc (clang -fobjc-arc), never on its own.
 */
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreImage/CoreImage.h>

bool vow_app_dispatch(const char *name, size_t nlen, const char *args, size_t alen, char **out, size_t *outlen);
extern const char vow_app_js[];          /* generated: window.vow with one function per pub fn */
extern const char vow_app_ui[];          /* the ui/ folder, absolute, when it is not inside the bundle (vowc run) */
extern const bool vow_app_debug;         /* debug build: the Web Inspector is on */

static dispatch_queue_t vowq;            /* the Vow thread: Vow code only ever runs here */
static NSString *uiRoot;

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
static NSString *const CSP = @"default-src vow:; script-src vow: 'unsafe-inline'; style-src vow: 'unsafe-inline'; "
                             @"img-src vow: data: blob:; media-src vow: blob:; font-src vow: data:; connect-src vow:; "
                             @"worker-src vow: blob:; frame-src 'none'; object-src 'none'";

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

/* ---------- the bridge ---------- */
@interface VowBridge : NSObject <WKScriptMessageHandlerWithReply, WKNavigationDelegate, WKUIDelegate>
@end

@implementation VowBridge
- (void)userContentController:(WKUserContentController *)ucc didReceiveScriptMessage:(WKScriptMessage *)msg
                 replyHandler:(void (^)(id, NSString *))reply {
    if (![msg.body isKindOfClass:[NSDictionary class]]) { reply(nil, @"vow: bad message"); return; }
    NSString *name = msg.body[@"name"], *args = msg.body[@"args"];
    if (![name isKindOfClass:[NSString class]] || ![args isKindOfClass:[NSString class]]) { reply(nil, @"vow: bad message"); return; }
    NSData *n = [name dataUsingEncoding:NSUTF8StringEncoding], *a = [args dataUsingEncoding:NSUTF8StringEncoding];
    dispatch_async(vowq, ^{
        char *out = NULL; size_t len = 0;
        bool ok = vow_app_dispatch(n.bytes, n.length, a.bytes, a.length, &out, &len);
        NSString *text = out ? [[NSString alloc] initWithBytes:out length:len encoding:NSUTF8StringEncoding] : @"";
        free(out);
        dispatch_async(dispatch_get_main_queue(), ^{ if (ok) reply(text ?: @"", nil); else reply(nil, text ?: @"failed"); });
    });
}

/* the page stays on vow://app; anything else opens in the default browser */
- (void)webView:(WKWebView *)wv decidePolicyForNavigationAction:(WKNavigationAction *)nav decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSURL *u = nav.request.URL;
    if ([u.scheme isEqualToString:@"vow"] || [u.scheme isEqualToString:@"about"] || [u.scheme isEqualToString:@"blob"] || [u.scheme isEqualToString:@"data"]) {
        decide(WKNavigationActionPolicyAllow); return;
    }
    if (nav.navigationType == WKNavigationTypeLinkActivated && ([u.scheme isEqualToString:@"https"] || [u.scheme isEqualToString:@"http"] || [u.scheme isEqualToString:@"mailto"]))
        [[NSWorkspace sharedWorkspace] openURL:u];
    decide(WKNavigationActionPolicyCancel);
}

/* VOW_APP_PROBE (debug builds only): run this JavaScript in the page once it loads, print what it returns as
   one JSON line, and quit. How the tests and agents check an app without anyone clicking. */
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

/* target=_blank links: the same rule */
- (WKWebView *)webView:(WKWebView *)wv createWebViewWithConfiguration:(WKWebViewConfiguration *)c forNavigationAction:(WKNavigationAction *)nav windowFeatures:(WKWindowFeatures *)f {
    NSURL *u = nav.request.URL;
    if ([u.scheme isEqualToString:@"https"] || [u.scheme isEqualToString:@"http"]) [[NSWorkspace sharedWorkspace] openURL:u];
    return nil;
}

/* alert, confirm and prompt as real sheets */
- (void)webView:(WKWebView *)wv runJavaScriptAlertPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(void))done {
    NSAlert *a = [[NSAlert alloc] init]; a.messageText = m;
    [a beginSheetModalForWindow:wv.window completionHandler:^(NSModalResponse r) { done(); }];
}
- (void)webView:(WKWebView *)wv runJavaScriptConfirmPanelWithMessage:(NSString *)m initiatedByFrame:(WKFrameInfo *)f completionHandler:(void (^)(BOOL))done {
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
@interface VowAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property (strong) NSWindow *window;
@property (strong) WKWebView *web;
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

- (void)reload:(id)sender { [self.web reload]; }

- (void)applicationDidFinishLaunching:(NSNotification *)n {
    [self buildMenus];
    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    self.scheme = [[VowScheme alloc] init];
    [cfg setURLSchemeHandler:self.scheme forURLScheme:@"vow"];
    self.bridge = [[VowBridge alloc] init];
    [cfg.userContentController addScriptMessageHandlerWithReply:self.bridge contentWorld:WKContentWorld.pageWorld name:@"vow"];
    WKUserScript *js = [[WKUserScript alloc] initWithSource:[NSString stringWithUTF8String:vow_app_js]
                                              injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES];
    [cfg.userContentController addUserScript:js];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];   /* no cookies or storage outlive the run */
    cfg.preferences.elementFullscreenEnabled = YES;
    cfg.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;

    NSRect frame = NSMakeRect(0, 0, 1100, 720);
    self.window = [[NSWindow alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                  | NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:NO];
    self.window.title = self.name;
    self.window.titlebarAppearsTransparent = YES;                /* one surface, like Notes or Photos */
    self.window.titleVisibility = NSWindowTitleHidden;
    self.titlebar = NSHeight(self.window.frame) - NSHeight(self.window.contentLayoutRect);
    /* the page learns the title bar's height as var(--vow-titlebar), to keep its content clear of the window buttons */
    NSString *inset = [NSString stringWithFormat:@"{ const s = new CSSStyleSheet(); s.replaceSync(':root { --vow-titlebar: %.0fpx; }'); "
                       @"document.adoptedStyleSheets = [...document.adoptedStyleSheets, s]; }", self.titlebar];
    [cfg.userContentController addUserScript:[[WKUserScript alloc] initWithSource:inset
        injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    self.window.minSize = NSMakeSize(420, 300);
    self.window.delegate = self;
    self.window.tabbingMode = NSWindowTabbingModeDisallowed;
    if (![self.window setFrameUsingName:@"main"]) [self.window center];   /* reopens where the person left it */
    self.window.frameAutosaveName = @"main";

    self.web = [[WKWebView alloc] initWithFrame:self.window.contentView.bounds configuration:cfg];
    self.web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.web.navigationDelegate = self.bridge;
    self.web.UIDelegate = self.bridge;
    self.web.allowsMagnification = NO;
    [self.web setValue:@NO forKey:@"drawsBackground"];           /* no white flash before the page paints */
    if (@available(macOS 13.3, *)) self.web.inspectable = vow_app_debug;
    self.window.backgroundColor = NSColor.windowBackgroundColor;
    [self.window.contentView addSubview:self.web];
    NSRect cb = self.window.contentView.bounds;
    self.strip = [[VowTitleStrip alloc] initWithFrame:NSMakeRect(0, NSHeight(cb) - self.titlebar, NSWidth(cb), self.titlebar)];
    self.strip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [self.window.contentView addSubview:self.strip positioned:NSWindowAbove relativeTo:self.web];

    [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:@"vow://app/"]]];
    const char *probe = vow_app_debug ? getenv("VOW_APP_PROBE") : NULL;
    if (probe && *probe) {                                       /* a probe runs without showing the window */
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            fprintf(stdout, "{\"probe_error\": \"the page did not load within 30 seconds\"}\n"); fflush(stdout); exit(1);
        });
        return;
    }
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (void)windowWillEnterFullScreen:(NSNotification *)n { self.strip.hidden = YES; [self.web evaluateJavaScript:insetJS(0) completionHandler:nil]; }
- (void)windowDidExitFullScreen:(NSNotification *)n { self.strip.hidden = NO; [self.web evaluateJavaScript:insetJS(self.titlebar) completionHandler:nil]; }

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { return YES; }
- (void)applicationWillTerminate:(NSNotification *)n { dispatch_sync(vowq, ^{ vow_app_camera_stop(); }); fflush(stdout); }
@end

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
