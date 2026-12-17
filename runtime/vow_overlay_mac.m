/* vow_overlay_mac.m - the overlay window and the open, folder and save dialogs on macOS, for runtime/vow_overlay.h.
   The overlay runs in its own process (this program started with --vow-overlay), so it has AppKit's main thread to
   itself; the dialogs run on this program's main thread, or are sent there when called from another. */
#import <AppKit/AppKit.h>
#include <stdbool.h>

typedef struct { char kind; int x, y, w, h; char text[256]; } VowOvShape;      /* as vow_overlay.h */
#define VOW_OV_SHAPES 500
int vow_ov_mac_apply(VowOvShape *s, int n, const char *line);

static VowOvShape shapes[VOW_OV_SHAPES];
static int count;

@interface VowOverlayView : NSView
@end
@implementation VowOverlayView
- (BOOL)isFlipped { return YES; }                    /* y from the top, as the window server counts */
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    NSColor *red = [NSColor colorWithSRGBRed:0.9 green:0.16 blue:0.16 alpha:1], *dark = [NSColor colorWithWhite:0.12 alpha:0.9];
    NSDictionary *attrs = @{ NSFontAttributeName: [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],
                             NSForegroundColorAttributeName: NSColor.whiteColor };
    for (int i = 0; i < count; i++) {
        VowOvShape *s = &shapes[i];
        NSString *t = [NSString stringWithUTF8String:s->text] ?: @"";
        NSSize sz = [t sizeWithAttributes:attrs];
        if (s->kind == 'B') {
            NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(s->x, s->y, s->w, s->h) xRadius:4 yRadius:4];
            p.lineWidth = 3; [red setStroke]; [p stroke];
            if (t.length) {
                NSRect plate = NSMakeRect(s->x - 1.5, s->y - sz.height - 8, sz.width + 12, sz.height + 6);
                [red setFill]; [[NSBezierPath bezierPathWithRoundedRect:plate xRadius:4 yRadius:4] fill];
                [t drawAtPoint:NSMakePoint(plate.origin.x + 6, plate.origin.y + 3) withAttributes:attrs];
            }
        } else {
            NSRect plate = NSMakeRect(s->x, s->y, sz.width + 16, sz.height + 10);
            [dark setFill]; [[NSBezierPath bezierPathWithRoundedRect:plate xRadius:6 yRadius:6] fill];
            [t drawAtPoint:NSMakePoint(s->x + 8, s->y + 5) withAttributes:attrs];
        }
    }
}
@end

int vow_ov_mac_child(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        NSScreen *main = NSScreen.screens.firstObject;
        if (!main) { printf("error: no screen\n"); fflush(stdout); return 1; }
        NSWindow *w = [[NSWindow alloc] initWithContentRect:main.frame styleMask:NSWindowStyleMaskBorderless
                                                    backing:NSBackingStoreBuffered defer:NO screen:main];
        w.releasedWhenClosed = NO;                           /* ARC owns it, not -close */
        w.opaque = NO; w.backgroundColor = NSColor.clearColor; w.hasShadow = NO;
        w.ignoresMouseEvents = YES;                          /* every click passes through */
        w.level = NSScreenSaverWindowLevel;
        w.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                               NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenAuxiliary;
        VowOverlayView *v = [[VowOverlayView alloc] initWithFrame:NSMakeRect(0, 0, main.frame.size.width, main.frame.size.height)];
        w.contentView = v;
        [w orderFrontRegardless];
        printf("ready\n"); fflush(stdout);
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            char line[1024];
            while (fgets(line, sizeof line, stdin)) {
                NSString *copy = [NSString stringWithUTF8String:line] ?: @"";
                dispatch_async(dispatch_get_main_queue(), ^{
                    count = vow_ov_mac_apply(shapes, count, copy.UTF8String);
                    v.needsDisplay = YES;
                });
            }
            exit(0);                                         /* the program has ended */
        });
        [NSApp run];
    }
    return 0;
}

static bool pick_here(int kind, const char *title, const char *name, char *out, char *why) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        if (NSApp.activationPolicy == NSApplicationActivationPolicyProhibited) [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp activateIgnoringOtherApps:YES];
        NSString *t = [NSString stringWithUTF8String:title] ?: @"";
        NSSavePanel *panel;
        if (kind == 2) {
            NSSavePanel *s = [NSSavePanel savePanel];
            NSString *n = [NSString stringWithUTF8String:name] ?: @"";
            if (n.length) s.nameFieldStringValue = n;
            panel = s;
        } else {
            NSOpenPanel *o = [NSOpenPanel openPanel];
            o.canChooseFiles = kind == 0; o.canChooseDirectories = kind == 1; o.allowsMultipleSelection = NO;
            panel = o;
        }
        if (t.length) { panel.title = t; panel.message = t; }
        out[0] = 0;
        if ([panel runModal] == NSModalResponseOK) {
            NSString *p = panel.URL.path;
            if (!p) { snprintf(why, 300, "the dialog gave no path"); return false; }
            snprintf(out, 4096, "%s", p.UTF8String);
        }
        return true;
    }
}
bool vow_pick_mac(int kind, const char *title, const char *name, char *out, char *why) {
    if (NSThread.isMainThread) return pick_here(kind, title, name, out, why);
    __block bool ok = false;
    dispatch_sync(dispatch_get_main_queue(), ^{ ok = pick_here(kind, title, name, out, why); });
    return ok;
}
