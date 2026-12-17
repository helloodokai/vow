/* vow_notify_mac.m - notify() from a program inside an .app bundle, on macOS: posted through UNUserNotificationCenter,
   so it shows with the app's name and icon, and clicking it opens the app. Built in when a program uses Notify.
   The bundle comes from the executable's own path, so a run started straight by launchd from
   Kin.app/Contents/MacOS/kin counts too. Anything else (a plain command-line program) gets -1, and vow_desktop.h
   falls back to osascript. The first time, macOS asks the person to allow notifications, and notify waits up to a
   minute for the answer. */
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>
#import <CoreServices/CoreServices.h>

/* shown as a banner even while the app is in front */
@interface VowMacNotes : NSObject <UNUserNotificationCenterDelegate>
@end
@implementation VowMacNotes
- (void)userNotificationCenter:(UNUserNotificationCenter *)c willPresentNotification:(UNNotification *)n
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done {
    done(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList | UNNotificationPresentationOptionSound);
}
@end

/* 1 posted, 0 refused or failed, -1 not inside an app bundle */
int vow_mac_notify(const char *title, const char *body) {
    @autoreleasepool {
        NSBundle *b = NSBundle.mainBundle;
        if (!b.bundleIdentifier.length || ![b.bundlePath.pathExtension isEqualToString:@"app"]) return -1;
        /* macOS refuses an app it has never seen (never opened through Finder or open, as when launchd starts it
           straight from Contents/MacOS); registering it first is quick, and does nothing if it is already known */
        static dispatch_once_t known;
        dispatch_once(&known, ^{ LSRegisterURL((__bridge CFURLRef)b.bundleURL, false); });
        static VowMacNotes *notes;
        UNUserNotificationCenter *c = UNUserNotificationCenter.currentNotificationCenter;
        static dispatch_once_t once;
        dispatch_once(&once, ^{ notes = [VowMacNotes new]; c.delegate = notes; });
        static int allowed = -1;                       /* asked once per run; the system remembers the answer */
        if (allowed < 0) {
            __block BOOL yes = NO;
            dispatch_semaphore_t got = dispatch_semaphore_create(0);
            [c requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound
                             completionHandler:^(BOOL ok, NSError *e) { yes = ok; dispatch_semaphore_signal(got); }];
            /* the first time, this waits (up to a minute) while the person decides */
            if (dispatch_semaphore_wait(got, dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC)) != 0) return 0;
            allowed = yes ? 1 : 0;
        }
        if (!allowed) return 0;
        UNMutableNotificationContent *m = [UNMutableNotificationContent new];
        m.title = [NSString stringWithUTF8String:title] ?: @"";
        m.body = [NSString stringWithUTF8String:body] ?: @"";
        UNNotificationRequest *r = [UNNotificationRequest requestWithIdentifier:NSUUID.UUID.UUIDString content:m trigger:nil];
        __block BOOL sent = NO;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [c addNotificationRequest:r withCompletionHandler:^(NSError *e) { sent = e == nil; dispatch_semaphore_signal(done); }];
        /* waits, so a program that ends right after notify still has its notification posted */
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0) return 0;
        return sent ? 1 : 0;
    }
}
