/* vow_media_apple.m - where this device is (CoreLocation) and the Photos library (PhotoKit), on macOS and iOS, for
   runtime/vow_media.h. Read-only: nothing here changes the library. A command-line program carries the words the
   system shows when it asks (its Info.plist, from vowc). */
#import <Foundation/Foundation.h>
#import <CoreLocation/CoreLocation.h>
#import <Photos/Photos.h>
#import <ImageIO/ImageIO.h>
#include <stdbool.h>
#include <stdio.h>

typedef struct { char *p; size_t n, cap; } VowDtBuf;          /* as vow_desktop.h */
static void put(VowDtBuf *b, const void *p, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->n + n + 1) c *= 2;
        char *q = realloc(b->p, c); if (!q) return;
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, p, n); b->n += n; b->p[b->n] = 0;
}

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

@interface VowWhere : NSObject <CLLocationManagerDelegate>
@property (nonatomic, strong) CLLocationManager *m;
@property (nonatomic, strong) dispatch_semaphore_t done;
@property (nonatomic, strong) CLLocation *got;
@property (nonatomic, strong) NSError *err;
@property (nonatomic) bool asked;
@end
@implementation VowWhere
- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)m {
    CLAuthorizationStatus s = m.authorizationStatus;
    if (s == kCLAuthorizationStatusNotDetermined) return;
    if (s == kCLAuthorizationStatusDenied || s == kCLAuthorizationStatusRestricted) { dispatch_semaphore_signal(self.done); return; }
    if (!self.asked) { self.asked = true; [m requestLocation]; }
}
- (void)locationManager:(CLLocationManager *)m didUpdateLocations:(NSArray<CLLocation *> *)locs {
    (void)m; self.got = locs.lastObject; dispatch_semaphore_signal(self.done);
}
- (void)locationManager:(CLLocationManager *)m didFailWithError:(NSError *)e {
    (void)m; self.err = e; dispatch_semaphore_signal(self.done);
}
@end

bool vow_media_where(double *lat, double *lon, double *meters, char *why) {
    @autoreleasepool {
        if (![CLLocationManager locationServicesEnabled]) { snprintf(why, 300, "location services are off (System Settings > Privacy & Security > Location Services)"); return false; }
        __block VowWhere *w = [[VowWhere alloc] init];
        w.done = dispatch_semaphore_create(0);
        void (^start)(void) = ^{
            w.m = [[CLLocationManager alloc] init];
            w.m.delegate = w;
            w.m.desiredAccuracy = kCLLocationAccuracyHundredMeters;
            if (w.m.authorizationStatus == kCLAuthorizationStatusNotDetermined) [w.m requestWhenInUseAuthorization];
            else [w locationManagerDidChangeAuthorization:w.m];
        };
        if (NSThread.isMainThread) start(); else dispatch_sync(dispatch_get_main_queue(), start);   /* the manager needs a run loop */
        bool in_time = wait_for(w.done, 60);
        CLAuthorizationStatus s = w.m.authorizationStatus;
        dispatch_async(dispatch_get_main_queue(), ^{ [w.m stopUpdatingLocation]; w.m.delegate = nil; });
        if (s == kCLAuthorizationStatusDenied || s == kCLAuthorizationStatusRestricted || s == kCLAuthorizationStatusNotDetermined) {
            snprintf(why, 300, "location is not allowed for this program (System Settings > Privacy & Security > Location Services)");
            return false;
        }
        if (!w.got) {
            snprintf(why, 300, "%s", !in_time ? "no location came in a minute" : w.err ? w.err.localizedDescription.UTF8String : "no location");
            return false;
        }
        *lat = w.got.coordinate.latitude; *lon = w.got.coordinate.longitude; *meters = w.got.horizontalAccuracy;
        return true;
    }
}

static bool photos_allowed(char *why) {
    PHAuthorizationStatus s = [PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelReadWrite];
    if (s == PHAuthorizationStatusNotDetermined) {
        dispatch_semaphore_t asked = dispatch_semaphore_create(0);
        [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelReadWrite handler:^(PHAuthorizationStatus st) { (void)st; dispatch_semaphore_signal(asked); }];
        wait_for(asked, 120);
        s = [PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelReadWrite];
    }
    if (s == PHAuthorizationStatusAuthorized || s == PHAuthorizationStatusLimited) return true;
    snprintf(why, 300, "the Photos library is not allowed for this program (System Settings > Privacy & Security > Photos)");
    return false;
}
static void q(VowDtBuf *b, NSString *s) {
    NSData *d = [NSJSONSerialization dataWithJSONObject:@[ s ?: @"" ] options:0 error:nil];
    if (d.length > 2) put(b, (const char *)d.bytes + 1, d.length - 2);              /* the string out of ["..."] */
    else put(b, "\"\"", 2);
}

bool vow_media_photos(int limit, VowDtBuf *json, char *why) {
    @autoreleasepool {
        if (!photos_allowed(why)) return false;
        PHFetchOptions *o = [[PHFetchOptions alloc] init];
        o.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"creationDate" ascending:NO] ];
        o.fetchLimit = (NSUInteger)limit;
        PHFetchResult<PHAsset *> *r = [PHAsset fetchAssetsWithMediaType:PHAssetMediaTypeImage options:o];
        NSISO8601DateFormatter *f = [[NSISO8601DateFormatter alloc] init];
        put(json, "[", 1);
        [r enumerateObjectsUsingBlock:^(PHAsset *a, NSUInteger i, BOOL *stop) {
            (void)stop;
            NSString *name = [PHAssetResource assetResourcesForAsset:a].firstObject.originalFilename ?: @"";
            if (i) put(json, ", ", 2);
            put(json, "{\"id\": ", 7); q(json, a.localIdentifier);
            put(json, ", \"name\": ", 10); q(json, name);
            put(json, ", \"taken\": ", 11); q(json, a.creationDate ? [f stringFromDate:a.creationDate] : @"");
            put(json, "}", 1);
        }];
        put(json, "]", 1);
        return true;
    }
}

/* the photo as a JPEG (HEIC and the rest are converted), from iCloud too if it is only there */
bool vow_media_photo(const char *ident, VowDtBuf *bytes, char *why) {
    @autoreleasepool {
        if (!photos_allowed(why)) return false;
        PHAsset *a = [PHAsset fetchAssetsWithLocalIdentifiers:@[ @(ident) ] options:nil].firstObject;
        if (!a || a.mediaType != PHAssetMediaTypeImage) { snprintf(why, 300, "not a photo that photos() gives: %.200s", ident); return false; }
        PHImageRequestOptions *o = [[PHImageRequestOptions alloc] init];
        o.synchronous = NO; o.networkAccessAllowed = YES; o.version = PHImageRequestOptionsVersionCurrent;
        o.deliveryMode = PHImageRequestOptionsDeliveryModeHighQualityFormat;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block NSData *got = nil;
        [[PHImageManager defaultManager] requestImageDataAndOrientationForAsset:a options:o
            resultHandler:^(NSData *d, NSString *uti, CGImagePropertyOrientation ori, NSDictionary *info) {
                (void)uti; (void)ori; (void)info; got = d; dispatch_semaphore_signal(done);
            }];
        if (!wait_for(done, 120) || !got) { snprintf(why, 300, "the photo could not be read"); return false; }
        CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)got, NULL);
        NSMutableData *jpeg = [NSMutableData data];
        CGImageDestinationRef dst = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)jpeg, CFSTR("public.jpeg"), 1, NULL);
        bool ok = src && dst;
        if (ok) {
            CGImageDestinationAddImageFromSource(dst, src, 0, (__bridge CFDictionaryRef)@{ (__bridge NSString *)kCGImageDestinationLossyCompressionQuality: @0.9 });
            ok = CGImageDestinationFinalize(dst);
        }
        if (src) CFRelease(src);
        if (dst) CFRelease(dst);
        if (!ok) { snprintf(why, 300, "the photo could not be made a JPEG"); return false; }
        put(bytes, jpeg.bytes, jpeg.length);
        return true;
    }
}
