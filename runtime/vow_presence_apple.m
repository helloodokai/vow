/* vow_presence_apple.m - is the person there, on macOS and iOS, for runtime/vow_presence.h: LocalAuthentication's
   own sheet, which shows the reason the program gives. macOS asks for Touch ID (or a paired Apple Watch) and lets the
   person type their login password instead; iOS asks for Face ID or Touch ID and lets them use the passcode. The
   program never sees the fingerprint, face or password, only whether the check passed. */
#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#include <stdbool.h>
#include <stdio.h>

/* wait for done, spinning the run loop on the main thread so callbacks sent there still arrive */
static bool wait_for(dispatch_semaphore_t done, double secs) {
    if (!NSThread.isMainThread) return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(secs * NSEC_PER_SEC))) == 0;
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:secs];
    while (dispatch_semaphore_wait(done, DISPATCH_TIME_NOW) != 0) {
        if ([end timeIntervalSinceNow] <= 0) return false;
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
    }
    return true;
}

/* true only if the person passed; otherwise false with why (at most 300 bytes) */
bool vow_presence_check(const char *reason, char *why) {
    @autoreleasepool {
        LAContext *ctx = [[LAContext alloc] init];
        /* the device password (macOS login password, iOS passcode) is the fallback: it proves the same person, and a
           Mac with no Touch ID (most desktops, or a laptop with its lid shut) can still check */
        LAPolicy policy = LAPolicyDeviceOwnerAuthentication;
        NSError *err = nil;
        if (![ctx canEvaluatePolicy:policy error:&err]) {
            snprintf(why, 300, "no check is available here (%s)", err ? err.localizedDescription.UTF8String : "LocalAuthentication said no");
            return false;
        }
        NSString *r = [NSString stringWithUTF8String:reason];
        if (!r) { snprintf(why, 300, "the reason is not UTF-8 text"); return false; }
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block bool passed = false;
        __block NSString *fail = nil;
        [ctx evaluatePolicy:policy localizedReason:r reply:^(BOOL ok, NSError *e) {
            passed = ok;
            if (!ok) fail = e ? [e.localizedDescription copy] : @"the check did not pass";
            dispatch_semaphore_signal(done);
        }];
        if (!wait_for(done, 300)) {
            [ctx invalidate];
            snprintf(why, 300, "no answer within five minutes");
            return false;
        }
        if (!passed) snprintf(why, 300, "%s", fail ? fail.UTF8String : "the check did not pass");
        return passed;
    }
}
