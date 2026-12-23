/* vow_control_mac.m - seeing the screen and controlling the Mac for runtime/vow_control.h: windows from the window
   server, pictures from ScreenCaptureKit (macOS 14 or later), the mouse and keyboard through CGEvent, and buttons
   through Accessibility. macOS asks the person once for each: Screen & System Audio Recording to see, Accessibility
   to control. Coordinates are points from the top-left of the main display, as the window server gives them. */
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct { char app[128], title[256]; uint64_t id; int pid, x, y, w, h; bool focused; } VowCtlWin;   /* as vow_control.h */
typedef struct { char *p; size_t n, cap; } VowMB;
void vow_mac_elem(VowMB *b, int *count, const char *role, const char *name, int x, int y, int w, int h);
bool vow_mac_has(const char *name, const char *text);

#define VOW_ELEMENTS 500
static void say(char *why, NSString *s) { snprintf(why, 300, "%s", s.UTF8String ?: "failed"); }
static void copy(char *to, size_t n, NSString *s) { snprintf(to, n, "%s", s.UTF8String ?: ""); }

/* ---------- permissions: the system asks once; after that the answer is in System Settings ---------- */
static bool may_control(char *why) {
    NSDictionary *ask = @{ (__bridge NSString *)kAXTrustedCheckOptionPrompt: @YES };
    if (AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)ask)) return true;
    say(why, @"not allowed to control the computer: allow this program (or the app that runs it, such as Terminal) in "
             @"System Settings, Privacy & Security, Accessibility");
    return false;
}
static bool may_see(char *why) {
    if (CGPreflightScreenCaptureAccess() || CGRequestScreenCaptureAccess()) return true;
    say(why, @"not allowed to see the screen: allow this program (or the app that runs it, such as Terminal) in "
             @"System Settings, Privacy & Security, Screen & System Audio Recording");
    return false;
}

/* ---------- windows, front to back ---------- */
bool vow_mac_list(VowCtlWin *out, int *n, int max, char *why) {
    @autoreleasepool {
        *n = 0;
        NSArray *all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
        if (!all) { say(why, @"the window server gave no windows"); return false; }
        pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
        bool marked = false;
        for (NSDictionary *d in all) {
            if (*n >= max) break;
            if ([d[(id)kCGWindowLayer] intValue] != 0) continue;          /* ordinary windows: not menus, the Dock or overlays */
            CGRect r;
            if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)d[(id)kCGWindowBounds], &r) || r.size.width < 2 || r.size.height < 2) continue;
            VowCtlWin *w = &out[*n]; memset(w, 0, sizeof *w);
            copy(w->app, sizeof w->app, d[(id)kCGWindowOwnerName] ?: @"");
            copy(w->title, sizeof w->title, d[(id)kCGWindowName] ?: @"");      /* "" until Screen Recording is allowed */
            w->id = [d[(id)kCGWindowNumber] unsignedLongLongValue];
            w->pid = [d[(id)kCGWindowOwnerPID] intValue];
            w->x = (int)r.origin.x; w->y = (int)r.origin.y; w->w = (int)r.size.width; w->h = (int)r.size.height;
            if (!marked && w->pid == front) { w->focused = true; marked = true; }
            (*n)++;
        }
        return true;
    }
}
bool vow_mac_size(int *w, int *h) {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    *w = (int)b.size.width; *h = (int)b.size.height;
    return *w > 0;
}

/* ---------- pictures ---------- */
bool vow_mac_grab(const VowCtlWin *t, uint8_t **rgba, int *pw, int *ph, char *why) {
    if (@available(macOS 14.0, *)) {
        if (!may_see(why)) return false;
        @autoreleasepool {
            __block SCShareableContent *content = nil; __block NSError *err = nil;
            dispatch_semaphore_t got = dispatch_semaphore_create(0);
            [SCShareableContent getShareableContentExcludingDesktopWindows:YES onScreenWindowsOnly:YES
                                                         completionHandler:^(SCShareableContent *c, NSError *e) { content = c; err = e; dispatch_semaphore_signal(got); }];
            dispatch_semaphore_wait(got, DISPATCH_TIME_FOREVER);
            if (!content) { say(why, err.localizedDescription ?: @"could not see the screen"); return false; }
            SCContentFilter *filter = nil; int w = 0, h = 0;
            if (t) {
                for (SCWindow *sw in content.windows) if (sw.windowID == (CGWindowID)t->id) { filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:sw]; break; }
                w = t->w; h = t->h;
            } else {
                for (SCDisplay *d in content.displays) if (d.displayID == CGMainDisplayID()) { filter = [[SCContentFilter alloc] initWithDisplay:d excludingWindows:@[]]; w = (int)d.width; h = (int)d.height; }
            }
            if (!filter || w < 1 || h < 1) { say(why, t ? @"that window is no longer on screen" : @"no main display"); return false; }
            SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
            cfg.width = (size_t)w; cfg.height = (size_t)h; cfg.showsCursor = NO;       /* points: a pixel is a place to click */
            __block CGImageRef img = NULL;
            dispatch_semaphore_t shot = dispatch_semaphore_create(0);
            [SCScreenshotManager captureImageWithFilter:filter configuration:cfg completionHandler:^(CGImageRef i, NSError *e) {
                if (i) img = CGImageRetain(i);
                err = e; dispatch_semaphore_signal(shot);
            }];
            dispatch_semaphore_wait(shot, DISPATCH_TIME_FOREVER);
            if (!img) { say(why, err.localizedDescription ?: @"could not capture the screen"); return false; }
            uint8_t *px = calloc((size_t)w * (size_t)h, 4);
            CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
            CGContextRef ctx = px ? CGBitmapContextCreate(px, (size_t)w, (size_t)h, 8, (size_t)w * 4, rgb, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big) : NULL;
            if (ctx) CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
            if (ctx) CGContextRelease(ctx);
            CGColorSpaceRelease(rgb); CGImageRelease(img);
            if (!ctx) { free(px); say(why, @"out of memory"); return false; }
            *rgba = px; *pw = w; *ph = h;
            return true;
        }
    }
    say(why, @"seeing the screen needs macOS 14 or later");
    return false;
}

/* ---------- bringing an app forward ---------- */
bool vow_mac_raise(const VowCtlWin *t, char *why) {
    if (!may_control(why)) return false;
    @autoreleasepool {
        AXUIElementRef app = AXUIElementCreateApplication(t->pid);
        AXUIElementSetAttributeValue(app, kAXFrontmostAttribute, kCFBooleanTrue);
        CFArrayRef wins = NULL;
        if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, (CFTypeRef *)&wins) == kAXErrorSuccess && wins && CFArrayGetCount(wins) > 0)
            AXUIElementPerformAction((AXUIElementRef)CFArrayGetValueAtIndex(wins, 0), kAXRaiseAction);
        if (wins) CFRelease(wins);
        CFRelease(app);
        [[NSRunningApplication runningApplicationWithProcessIdentifier:t->pid] activateWithOptions:NSApplicationActivateAllWindows];
        for (int i = 0; i < 40; i++) {
            if (NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == t->pid) return true;
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.025]];
        }
        snprintf(why, 300, "macOS would not bring %s forward", t->app);
        return false;
    }
}

/* ---------- mouse and keyboard ---------- */
static bool post(CGEventRef e) { if (!e) return false; CGEventPost(kCGHIDEventTap, e); CFRelease(e); return true; }
bool vow_mac_click(int x, int y, char *why) {
    if (!may_control(why)) return false;
    CGPoint p = CGPointMake(x, y);
    bool ok = post(CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, p, kCGMouseButtonLeft));
    usleep(20000);
    ok = ok && post(CGEventCreateMouseEvent(NULL, kCGEventLeftMouseDown, p, kCGMouseButtonLeft));
    usleep(20000);
    ok = ok && post(CGEventCreateMouseEvent(NULL, kCGEventLeftMouseUp, p, kCGMouseButtonLeft));
    if (!ok) say(why, @"could not click");
    return ok;
}
static bool tap_key(CGKeyCode k, CGEventFlags flags) {
    CGEventRef d = CGEventCreateKeyboardEvent(NULL, k, true), u = CGEventCreateKeyboardEvent(NULL, k, false);
    if (d) CGEventSetFlags(d, flags);
    if (u) CGEventSetFlags(u, flags);
    bool ok = post(d); usleep(8000); ok = post(u) && ok; usleep(8000);
    /* a posted modifier stays in the session's key state, and every key made after would carry it (typed text in
       Chrome came as cmd+h, cmd+t...): a plain change of flags puts it back */
    if (flags) { CGEventRef f = CGEventCreate(NULL); if (f) { CGEventSetType(f, kCGEventFlagsChanged); CGEventSetFlags(f, 0); post(f); usleep(8000); } }
    return ok;
}
bool vow_ctl_is_stopped(void);                            /* vow_control.h: Escape was pressed */
bool vow_mac_type(const char *s, char *why) {
    if (!may_control(why)) return false;
    @autoreleasepool {
        NSString *text = [NSString stringWithUTF8String:s];
        if (!text) { say(why, @"the text is not UTF-8"); return false; }
        NSUInteger at = 0, n = text.length;
        while (at < n) {
            if (vow_ctl_is_stopped()) { say(why, @"Escape was pressed"); return false; }
            unichar c = [text characterAtIndex:at];
            if (c == '\n') { tap_key(36, 0); at++; continue; }
            if (c == '\r') { at++; continue; }
            NSUInteger len = MIN((NSUInteger)16, n - at);
            NSRange nl = [text rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@"\r\n"] options:0 range:NSMakeRange(at, len)];
            if (nl.location != NSNotFound) len = nl.location - at;
            NSRange r = [text rangeOfComposedCharacterSequencesForRange:NSMakeRange(at, len)];   /* never split an emoji */
            len = MIN(r.location + r.length - at, (NSUInteger)64);
            unichar buf[64]; [text getCharacters:buf range:NSMakeRange(at, len)];
            CGEventRef d = CGEventCreateKeyboardEvent(NULL, 0, true), u = CGEventCreateKeyboardEvent(NULL, 0, false);
            if (d) { CGEventKeyboardSetUnicodeString(d, len, buf); CGEventSetFlags(d, 0); }   /* text, never a shortcut */
            if (u) { CGEventKeyboardSetUnicodeString(u, len, buf); CGEventSetFlags(u, 0); }
            if (!post(d) || !post(u)) { say(why, @"could not type"); return false; }
            usleep(10000);
            at += len;
        }
        return true;
    }
}
static int keycode(const char *k) {
    static const struct { const char *n; int c; } t[] = {
        {"a",0},{"s",1},{"d",2},{"f",3},{"h",4},{"g",5},{"z",6},{"x",7},{"c",8},{"v",9},{"b",11},{"q",12},{"w",13},{"e",14},
        {"r",15},{"y",16},{"t",17},{"1",18},{"2",19},{"3",20},{"4",21},{"6",22},{"5",23},{"=",24},{"9",25},{"7",26},{"-",27},
        {"8",28},{"0",29},{"]",30},{"o",31},{"u",32},{"[",33},{"i",34},{"p",35},{"enter",36},{"l",37},{"j",38},{"'",39},{"k",40},
        {";",41},{"\\",42},{",",43},{"/",44},{"n",45},{"m",46},{".",47},{"tab",48},{"space",49},{"`",50},{"backspace",51},
        {"escape",53},{"f1",122},{"f2",120},{"f3",99},{"f4",118},{"f5",96},{"f6",97},{"f7",98},{"f8",100},{"f9",101},{"f10",109},
        {"f11",103},{"f12",111},{"home",115},{"pageup",116},{"delete",117},{"end",119},{"pagedown",121},{"left",123},
        {"right",124},{"down",125},{"up",126} };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(k, t[i].n)) return t[i].c;
    return -1;
}
bool vow_mac_key(int mods, const char *key, char *why) {
    if (!may_control(why)) return false;
    int k = keycode(key);
    if (k < 0) { snprintf(why, 300, "no %s key", key); return false; }
    CGEventFlags f = 0;
    if (mods & 1) f |= kCGEventFlagMaskCommand;
    if (mods & 2) f |= kCGEventFlagMaskControl;
    if (mods & 4) f |= kCGEventFlagMaskAlternate;
    if (mods & 8) f |= kCGEventFlagMaskShift;
    if (!tap_key((CGKeyCode)k, f)) { say(why, @"could not press the keys"); return false; }
    return true;
}
int64_t vow_mac_idle_ms(void) {
    double s = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGAnyInputEventType);
    return s < 0 ? -1 : (int64_t)(s * 1000);
}
bool vow_mac_escape_down(void) { return CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, 53); }

/* ---------- buttons and fields by name (Accessibility) ---------- */
static NSString *text_of(AXUIElementRef e, CFStringRef attr) {
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(e, attr, &v) != kAXErrorSuccess || !v) return nil;
    NSString *s = CFGetTypeID(v) == CFStringGetTypeID() ? [(__bridge NSString *)v copy] : nil;
    CFRelease(v);
    return s.length ? s : nil;
}
static NSString *name_of(AXUIElementRef e) {
    return text_of(e, kAXTitleAttribute) ?: text_of(e, kAXDescriptionAttribute) ?: text_of(e, kAXValueAttribute) ?: @"";
}
static CGRect frame_of(AXUIElementRef e) {
    CGRect r = CGRectZero; CFTypeRef p = NULL, s = NULL;
    if (AXUIElementCopyAttributeValue(e, kAXPositionAttribute, &p) == kAXErrorSuccess && p) { AXValueGetValue(p, (AXValueType)kAXValueCGPointType, &r.origin); CFRelease(p); }
    if (AXUIElementCopyAttributeValue(e, kAXSizeAttribute, &s) == kAXErrorSuccess && s) { AXValueGetValue(s, (AXValueType)kAXValueCGSizeType, &r.size); CFRelease(s); }
    return r;
}
typedef bool (^Each)(AXUIElementRef e, NSString *role, NSString *name);
static bool walk(AXUIElementRef e, int depth, int *seen, Each each) {
    if (depth > 40 || ++*seen > 5000) return false;
    CFArrayRef kids = NULL;
    if (AXUIElementCopyAttributeValue(e, kAXChildrenAttribute, (CFTypeRef *)&kids) != kAXErrorSuccess || !kids) return true;
    bool more = true;
    for (CFIndex i = 0; more && i < CFArrayGetCount(kids); i++) {
        AXUIElementRef c = (AXUIElementRef)CFArrayGetValueAtIndex(kids, i);
        NSString *role = text_of(c, kAXRoleDescriptionAttribute) ?: text_of(c, kAXRoleAttribute) ?: @"";
        more = each(c, role, name_of(c)) && walk(c, depth + 1, seen, each);
    }
    CFRelease(kids);
    return more;
}
static AXUIElementRef app_of(const VowCtlWin *t) {
    AXUIElementRef a = AXUIElementCreateApplication(t->pid);
    AXUIElementSetMessagingTimeout(a, 2.0);
    return a;
}
bool vow_mac_find(const VowCtlWin *t, const char *text, VowMB *json, int *count, char *why) {
    if (!may_control(why)) return false;
    @autoreleasepool {
        AXUIElementRef app = app_of(t); int seen = 0;
        walk(app, 0, &seen, ^bool(AXUIElementRef e, NSString *role, NSString *name) {
            if (vow_mac_has(name.UTF8String ?: "", text)) {
                CGRect r = frame_of(e);
                vow_mac_elem(json, count, role.UTF8String ?: "", name.UTF8String ?: "", (int)r.origin.x, (int)r.origin.y, (int)r.size.width, (int)r.size.height);
            }
            return *count < VOW_ELEMENTS;
        });
        CFRelease(app);
        return true;
    }
}
int vow_mac_press(const VowCtlWin *t, const char *name, int rect[4], char *why) {
    if (!may_control(why)) return 0;
    @autoreleasepool {
        AXUIElementRef app = app_of(t); int seen = 0;
        NSString *want = [NSString stringWithUTF8String:name] ?: @"";
        __block int done = 0;
        walk(app, 0, &seen, ^bool(AXUIElementRef e, NSString *role, NSString *nm) {
            (void)role;
            if ([nm caseInsensitiveCompare:want] != NSOrderedSame) return true;
            CFArrayRef acts = NULL; bool can = false;
            if (AXUIElementCopyActionNames(e, &acts) == kAXErrorSuccess && acts) {
                can = CFArrayContainsValue(acts, CFRangeMake(0, CFArrayGetCount(acts)), kAXPressAction); CFRelease(acts);
            }
            if (!can) {                              /* no press action: where it is, so it can be clicked */
                CGRect r = frame_of(e);
                if (!done && r.size.width > 0) { done = 2; rect[0] = (int)r.origin.x; rect[1] = (int)r.origin.y; rect[2] = (int)r.size.width; rect[3] = (int)r.size.height; }
                return true;
            }
            done = AXUIElementPerformAction(e, kAXPressAction) == kAXErrorSuccess ? 1 : 3;
            return false;
        });
        CFRelease(app);
        if (done == 0 || done == 3) { snprintf(why, 300, done ? "%s would not press it" : "nothing called that in %s", t->app); return 0; }
        return done;
    }
}

/* ---------- the text of a window, and scrolling it, without bringing the app forward (Accessibility) ---------- */
bool vow_mac_line(void *out, const char *s, size_t n);
static bool same_frame(CGRect r, const VowCtlWin *t) {
    return fabs(r.origin.x - t->x) < 4 && fabs(r.origin.y - t->y) < 4 && fabs(r.size.width - t->w) < 4 && fabs(r.size.height - t->h) < 4;
}
/* the app's window that the window server listed as t; else its focused window */
static AXUIElementRef window_of(AXUIElementRef app, const VowCtlWin *t) {
    AXUIElementRef got = NULL; CFArrayRef wins = NULL;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, (CFTypeRef *)&wins) == kAXErrorSuccess && wins) {
        for (CFIndex i = 0; !got && i < CFArrayGetCount(wins); i++) {
            AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(wins, i);
            if (same_frame(frame_of(w), t)) got = (AXUIElementRef)CFRetain(w);
        }
        CFRelease(wins);
    }
    if (!got) AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, (CFTypeRef *)&got);
    return got;
}
/* Chrome, Edge, Arc and Electron apps build their web content's tree only for a screen reader: AXManualAccessibility
   asks for it (once per app, then it stays). AXEnhancedUserInterface does the same for older ones, but changes how
   some apps animate, so it is set only when a first read finds nothing, and put back after. */
static bool ask_for_tree(AXUIElementRef app, pid_t pid) {      /* true the first time: the tree may still be building */
    static pid_t asked[64]; static int nasked;
    for (int i = 0; i < nasked; i++) if (asked[i] == pid) return false;
    if (nasked < 64) asked[nasked++] = pid;
    AXUIElementSetAttributeValue(app, CFSTR("AXManualAccessibility"), kCFBooleanTrue);
    return true;
}
typedef struct { void *out; int seen; double until; } TextWalk;
static void read_text(AXUIElementRef e, int depth, TextWalk *w) {
    if (depth > 120 || ++w->seen > 40000 || CFAbsoluteTimeGetCurrent() > w->until) return;
    NSString *role = text_of(e, kAXRoleAttribute) ?: @"", *sub = text_of(e, kAXSubroleAttribute) ?: @"";
    if ([sub isEqualToString:@"AXSecureTextField"] || [role isEqualToString:@"AXSecureTextField"]) return;   /* never a password */
    NSString *say = nil; bool field = false;
    if ([role isEqualToString:@"AXStaticText"]) say = text_of(e, kAXValueAttribute) ?: text_of(e, kAXTitleAttribute);
    else if ([role isEqualToString:@"AXTextArea"] || [role isEqualToString:@"AXTextField"] || [role isEqualToString:@"AXComboBox"]) {
        say = text_of(e, kAXValueAttribute); field = say != nil;
    } else if ([role isEqualToString:@"AXHeading"] || [role isEqualToString:@"AXLink"]) say = text_of(e, kAXTitleAttribute) ?: text_of(e, kAXDescriptionAttribute);
    if (say) { const char *u = say.UTF8String; if (u && !vow_mac_line(w->out, u, strlen(u))) { w->until = 0; return; } }
    if (field) return;                                     /* its value already holds what is inside it */
    CFArrayRef kids = NULL;
    if (AXUIElementCopyAttributeValue(e, kAXChildrenAttribute, (CFTypeRef *)&kids) != kAXErrorSuccess || !kids) return;
    for (CFIndex i = 0; i < CFArrayGetCount(kids) && w->until > 0; i++) read_text((AXUIElementRef)CFArrayGetValueAtIndex(kids, i), depth + 1, w);
    CFRelease(kids);
}
bool vow_mac_text(const VowCtlWin *t, void *out, int *lines, char *why) {
    if (!may_control(why)) return false;
    @autoreleasepool {
        AXUIElementRef app = app_of(t);
        bool fresh = ask_for_tree(app, t->pid);
        AXUIElementRef win = window_of(app, t);
        if (!win) { CFRelease(app); snprintf(why, 300, "%s did not say which window is its own (Accessibility)", t->app); return false; }
        TextWalk w = { out, 0, CFAbsoluteTimeGetCurrent() + 5.0 };
        read_text(win, 0, &w);
        for (int i = 0; fresh && *lines < 3 && i < 8; i++) {   /* asked just now: web content builds its tree in a moment */
            usleep(250000);
            TextWalk again = { out, 0, CFAbsoluteTimeGetCurrent() + 5.0 };
            read_text(win, 0, &again);
        }
        if (*lines < 3) {                                   /* almost nothing: an older Chromium may need the other switch */
            CFTypeRef was = NULL;
            AXUIElementCopyAttributeValue(app, CFSTR("AXEnhancedUserInterface"), &was);
            if (AXUIElementSetAttributeValue(app, CFSTR("AXEnhancedUserInterface"), kCFBooleanTrue) == kAXErrorSuccess) {
                usleep(400000);
                TextWalk again = { out, 0, CFAbsoluteTimeGetCurrent() + 5.0 };
                read_text(win, 0, &again);
                AXUIElementSetAttributeValue(app, CFSTR("AXEnhancedUserInterface"), was ? was : kCFBooleanFalse);
            }
            if (was) CFRelease(was);
        }
        CFRelease(win); CFRelease(app);
        return true;
    }
}
/* the largest scroll area in the window */
static void biggest_scroll(AXUIElementRef e, int depth, int *seen, AXUIElementRef *best, double *area) {
    if (depth > 60 || ++*seen > 20000) return;
    NSString *role = text_of(e, kAXRoleAttribute) ?: @"";
    if ([role isEqualToString:@"AXScrollArea"]) {
        CGRect r = frame_of(e);
        if (r.size.width * r.size.height > *area) { *area = r.size.width * r.size.height; if (*best) CFRelease(*best); *best = (AXUIElementRef)CFRetain(e); }
    }
    CFArrayRef kids = NULL;
    if (AXUIElementCopyAttributeValue(e, kAXChildrenAttribute, (CFTypeRef *)&kids) != kAXErrorSuccess || !kids) return;
    for (CFIndex i = 0; i < CFArrayGetCount(kids); i++) biggest_scroll((AXUIElementRef)CFArrayGetValueAtIndex(kids, i), depth + 1, seen, best, area);
    CFRelease(kids);
}
bool vow_mac_scroll(const VowCtlWin *t, int pages, char *why) {
    if (!may_control(why)) return false;
    @autoreleasepool {
        AXUIElementRef app = app_of(t);
        if (ask_for_tree(app, t->pid)) usleep(500000);
        AXUIElementRef win = window_of(app, t), area = NULL; double size = 0; int seen = 0;
        if (win) biggest_scroll(win, 0, &seen, &area, &size);
        CGRect view = area ? frame_of(area) : (win ? frame_of(win) : CGRectMake(t->x, t->y, t->w, t->h));
        bool done = false;
        /* 1. the scroll bar's value, 0 at the top and 1 at the bottom: exact, and no event at all */
        AXUIElementRef bar = NULL; CFArrayRef contents = NULL;
        if (area && AXUIElementCopyAttributeValue(area, kAXVerticalScrollBarAttribute, (CFTypeRef *)&bar) == kAXErrorSuccess && bar
            && AXUIElementCopyAttributeValue(area, kAXContentsAttribute, (CFTypeRef *)&contents) == kAXErrorSuccess && contents && CFArrayGetCount(contents) > 0) {
            CGFloat whole = frame_of((AXUIElementRef)CFArrayGetValueAtIndex(contents, 0)).size.height;
            CFTypeRef v = NULL; Boolean settable = false;
            AXUIElementIsAttributeSettable(bar, kAXValueAttribute, &settable);
            if (settable && whole > view.size.height + 1 && AXUIElementCopyAttributeValue(bar, kAXValueAttribute, &v) == kAXErrorSuccess && v && CFGetTypeID(v) == CFNumberGetTypeID()) {
                double now = [(__bridge NSNumber *)v doubleValue];
                double to = fmin(1, fmax(0, now + pages * 0.9 * view.size.height / (whole - view.size.height)));
                done = AXUIElementSetAttributeValue(bar, kAXValueAttribute, (__bridge CFTypeRef)@(to)) == kAXErrorSuccess;
            }
            if (v) CFRelease(v);
        }
        if (bar) CFRelease(bar);
        if (contents) CFRelease(contents);
        /* 2. a scroll wheel event sent to the app alone, over its scroll area: the pointer stays where it is */
        if (!done && view.size.height > 0) {
            int32_t px = (int32_t)(-pages * 0.9 * view.size.height);
            CGEventRef ev = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 1, px);
            if (ev) {
                CGEventSetLocation(ev, CGPointMake(CGRectGetMidX(view), CGRectGetMidY(view)));
                CGEventPostToPid(t->pid, ev);
                CFRelease(ev);
                done = true;
            }
        }
        if (area) CFRelease(area);
        if (win) CFRelease(win);
        CFRelease(app);
        if (!done) snprintf(why, 300, "%s has nothing to scroll", t->app);
        return done;
    }
}

/* ---------- moving and sizing a window, and the room on its screen ---------- */
/* The program's own window goes through AppKit on the main thread: Accessibility on one's own process runs AppKit on the
   calling thread, or waits for a main thread that may be waiting for this one. */
static void nap(void) {
    if (NSThread.isMainThread) [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.025]];
    else usleep(25000);
}
static bool on_main(dispatch_block_t work) {                /* false if the main thread is too busy to do it within 3 s */
    if (NSThread.isMainThread || !NSApp.isRunning) { work(); return true; }
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{ work(); dispatch_semaphore_signal(done); });
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0;
}
static CGRect flipped(NSRect r) {                           /* AppKit counts up from the first screen's bottom left */
    return CGRectMake(r.origin.x, NSMaxY(NSScreen.screens.firstObject.frame) - NSMaxY(r), r.size.width, r.size.height);
}
static NSWindow *own_window(void) {                         /* on the main thread */
    for (NSWindow *w in [NSApp.orderedWindows arrayByAddingObjectsFromArray:NSApp.windows])
        if ((w.styleMask & NSWindowStyleMaskTitled) && ![w isKindOfClass:NSPanel.class] && (w.visible || w.miniaturized)) return w;
    return nil;
}
static bool flag_of(AXUIElementRef e, CFStringRef attr) {
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(e, attr, &v) != kAXErrorSuccess || !v) return false;
    bool yes = CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue(v);
    CFRelease(v);
    return yes;
}
static bool ordinary(AXUIElementRef w) {                    /* a minimised window calls itself a dialog until it is back */
    NSString *kind = text_of(w, kAXSubroleAttribute);
    return [kind isEqualToString:(__bridge NSString *)kAXStandardWindowSubrole]
        || ([kind isEqualToString:(__bridge NSString *)kAXDialogSubrole] && flag_of(w, kAXMinimizedAttribute));
}
static bool listed(AXUIElementRef app, AXUIElementRef win) {
    CFArrayRef wins = NULL; bool yes = false;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, (CFTypeRef *)&wins) == kAXErrorSuccess && wins) {
        yes = CFArrayContainsValue(wins, CFRangeMake(0, CFArrayGetCount(wins)), win); CFRelease(wins);
    }
    return yes;
}
/* the app's front ordinary window; one on another desktop is only given as its main window, and a minimised one comes last */
static AXUIElementRef ordinary_window(AXUIElementRef app) {
    AXUIElementRef got = NULL, small = NULL, first = NULL; CFArrayRef wins = NULL;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, (CFTypeRef *)&wins) == kAXErrorSuccess && wins) {
        for (CFIndex i = 0; !got && i < CFArrayGetCount(wins); i++) {
            AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(wins, i);
            if (!ordinary(w)) continue;
            if (!flag_of(w, kAXMinimizedAttribute)) got = (AXUIElementRef)CFRetain(w);
            else if (!small) small = (AXUIElementRef)CFRetain(w);
        }
        CFRelease(wins);
    }
    if (!got && AXUIElementCopyAttributeValue(app, kAXMainWindowAttribute, (CFTypeRef *)&first) == kAXErrorSuccess && first) {
        if (ordinary(first)) got = (AXUIElementRef)CFRetain(first);
        CFRelease(first);
    }
    if (!got && small) got = (AXUIElementRef)CFRetain(small);
    if (small) CFRelease(small);
    return got;
}
/* the programs called name that have a window, front first; front is where the first one on screen is */
static NSArray<NSNumber *> *programs(const char *name, CGRect *front) {
    NSMutableArray *pids = [NSMutableArray array];
    NSString *want = [NSString stringWithUTF8String:name] ?: @"";
    *front = CGRectNull;
    CGWindowListOption lists[] = { kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGWindowListOptionAll };
    for (int i = 0; i < 2; i++) {                           /* the second for windows minimised, hidden or on another desktop */
        for (NSDictionary *d in (NSArray *)CFBridgingRelease(CGWindowListCopyWindowInfo(lists[i], kCGNullWindowID))) {
            NSString *owner = d[(id)kCGWindowOwnerName]; NSNumber *pid = d[(id)kCGWindowOwnerPID]; CGRect r;
            if (!owner || !pid || [d[(id)kCGWindowLayer] intValue] != 0 || [owner caseInsensitiveCompare:want] != NSOrderedSame) continue;
            if (i == 0 && CGRectIsNull(*front) && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)d[(id)kCGWindowBounds], &r)) *front = r;
            if (![pids containsObject:pid]) [pids addObject:pid];
        }
    }
    return pids;
}

typedef CGRect (^Where)(void);                              /* null when the window is gone */
static bool near(CGRect a, CGRect b) { return !CGRectIsNull(a) && fabs(a.origin.x - b.origin.x) <= 2 && fabs(a.origin.y - b.origin.y) <= 2; }
static CGRect settled(Where where) {                        /* once it has stopped moving, waiting at most a second */
    CGRect was = where();
    for (int i = 0, same = 0; i < 40 && same < 4; i++) { nap(); CGRect now = where(); same = CGRectEqualToRect(now, was) ? same + 1 : 0; was = now; }
    return was;
}
static bool put(CGRect want, Where where, dispatch_block_t move, const char *app, char *why) {
    CGRect got = CGRectNull, last;
    for (int i = 0; i < 3; i++) {                           /* again if it fell short, until asking changes nothing */
        last = got; move(); got = settled(where);
        if (CGRectEqualToRect(got, want) || CGRectEqualToRect(got, last)) break;
    }
    if (near(got, want)) return true;
    if (CGRectIsNull(got)) snprintf(why, 300, "%s did not say where its window is", app);
    else snprintf(why, 300, "macOS kept %s at %d,%d", app, (int)got.origin.x, (int)got.origin.y);
    return false;
}
static Where own_where(void) {
    return ^CGRect{
        __block CGRect r = CGRectNull;
        if (!on_main(^{ NSWindow *w = own_window(); if (w) r = flipped(w.frame); })) return CGRectNull;
        return r;
    };
}
static bool place_own(CGRect want, const char *app, char *why) {
    __block bool found = false, full = false;
    bool answered = on_main(^{
        if (NSApp.hidden) [NSApp unhideWithoutActivation];
        NSWindow *w = own_window();
        if (!w) return;
        found = true;
        if (w.miniaturized) [w deminiaturize:nil];
        full = (w.styleMask & NSWindowStyleMaskFullScreen) != 0;
        if (!full) return;
        NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
        __block id token = [nc addObserverForName:NSWindowDidExitFullScreenNotification object:w queue:nil
                                       usingBlock:^(NSNotification *n) { (void)n; full = false; [nc removeObserver:token]; }];
        [w toggleFullScreen:nil];
    });
    if (!answered || !found) { snprintf(why, 300, answered ? "%s has no window" : "%s is too busy to move its window", app); return false; }
    for (int i = 0; full && i < 120; i++) nap();
    return put(want, own_where(), ^{
        on_main(^{
            NSWindow *w = own_window();
            /* setFrame does not hold a window to its size limits; a person's drag would */
            NSSize lo = [w frameRectForContentRect:(NSRect){ NSZeroPoint, w.contentMinSize }].size, hi = [w frameRectForContentRect:(NSRect){ NSZeroPoint, w.contentMaxSize }].size;
            CGFloat wide = fmin(fmax(want.size.width, fmax(lo.width, w.minSize.width)), fmin(hi.width, w.maxSize.width));
            CGFloat high = fmin(fmax(want.size.height, fmax(lo.height, w.minSize.height)), fmin(hi.height, w.maxSize.height));
            [w setFrame:flipped(CGRectMake(want.origin.x, want.origin.y, wide, high)) display:YES];
        });
    }, app, why);
}
static void set_value(AXUIElementRef e, CFStringRef attr, AXValueType type, const void *v) {
    AXValueRef x = AXValueCreate(type, v);
    if (x) { AXUIElementSetAttributeValue(e, attr, x); CFRelease(x); }
}
static bool place_other(AXUIElementRef app, AXUIElementRef win, CGRect want, const char *name, char *why) {
    if (flag_of(app, kAXHiddenAttribute)) AXUIElementSetAttributeValue(app, kAXHiddenAttribute, kCFBooleanFalse);
    if (flag_of(win, kAXMinimizedAttribute)) AXUIElementSetAttributeValue(win, kAXMinimizedAttribute, kCFBooleanFalse);
    if (flag_of(win, CFSTR("AXFullScreen"))) {
        AXUIElementSetAttributeValue(win, CFSTR("AXFullScreen"), kCFBooleanFalse);
        /* the flag clears at once, but the app leaves the window out of its list until it has shrunk back */
        nap();
        for (int i = 0; i < 120 && (flag_of(win, CFSTR("AXFullScreen")) || !listed(app, win)); i++) nap();
    }
    return put(want, ^CGRect{ CGRect r = frame_of(win); return r.size.width > 0 ? r : CGRectNull; }, ^{
        /* a window is held to the screen it is on, so the first size can fall short until it has moved */
        set_value(win, kAXSizeAttribute, (AXValueType)kAXValueCGSizeType, &want.size);
        set_value(win, kAXPositionAttribute, (AXValueType)kAXValueCGPointType, &want.origin);
        set_value(win, kAXSizeAttribute, (AXValueType)kAXValueCGSizeType, &want.size);
    }, name, why);
}
bool vow_mac_place(const char *name, const int r[4], char *why) {
    @autoreleasepool {
        CGRect front, want = CGRectMake(r[0], r[1], r[2], r[3]);
        for (NSNumber *pid in programs(name, &front)) {
            if (pid.intValue == getpid()) return place_own(want, name, why);
            if (!may_control(why)) return false;
            AXUIElementRef app = AXUIElementCreateApplication(pid.intValue);
            AXUIElementSetMessagingTimeout(app, 2.0);
            AXUIElementRef win = ordinary_window(app);
            bool ok = win && place_other(app, win, want, name, why);
            CFRelease(app);
            if (win) { CFRelease(win); return ok; }
        }
        snprintf(why, 300, "%s has no window", name);
        return false;
    }
}
bool vow_mac_room(const char *name, int r[4], char *why) {
    @autoreleasepool {
        CGRect front, at = CGRectNull;
        for (NSNumber *pid in programs(name, &front)) {
            if (pid.intValue == getpid()) at = own_where()();
            else if (AXIsProcessTrusted()) {                /* seeing needs no permission, so none is asked for here */
                AXUIElementRef app = AXUIElementCreateApplication(pid.intValue);
                AXUIElementSetMessagingTimeout(app, 2.0);
                AXUIElementRef win = ordinary_window(app);
                if (win) { CGRect f = frame_of(win); if (f.size.width > 0) at = f; CFRelease(win); }
                CFRelease(app);
            } else at = front;
            if (!CGRectIsNull(at)) break;
        }
        if (CGRectIsNull(at)) { snprintf(why, 300, "%s has no window", name); return false; }
        __block CGRect room = CGRectNull;
        on_main(^{
            [NSApplication sharedApplication];              /* without it, other screens' menu bars are not counted */
            CGFloat most = -1;
            for (NSScreen *s in NSScreen.screens) {
                CGRect in = CGRectIntersection(flipped(s.frame), at);
                CGFloat area = CGRectIsNull(in) ? 0 : in.size.width * in.size.height;
                if (area > most) { most = area; room = flipped(s.visibleFrame); }
            }
        });
        if (CGRectIsNull(room)) { say(why, @"macOS did not say how big the screen is"); return false; }
        r[0] = (int)room.origin.x; r[1] = (int)room.origin.y; r[2] = (int)room.size.width; r[3] = (int)room.size.height;
        return true;
    }
}
