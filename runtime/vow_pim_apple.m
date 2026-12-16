/* vow_pim_apple.m - the system's own Calendar, Reminders and Contacts on macOS and iOS (EventKit, Contacts).
   runtime/vow_pim.h calls these when no folder is set. The system asks the person the first time; a program that
   only adds events (Calendar(write) without read) asks for add-only access, so it never sees the calendar.
   Each answer is malloc'd JSON or an id; on failure NULL and *err (malloc'd), saying why. Times are seconds since
   1970; dates alone are the person's own calendar days. */
#import <Foundation/Foundation.h>
#import <EventKit/EventKit.h>
#import <Contacts/Contacts.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define VOW_PIM_MAX 2000
/* the older forms below are only reached on systems before macOS 14 and iOS 17 */
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static char *dup_ns(NSString *s) { const char *u = s.UTF8String ?: ""; return strdup(u); }
static char *fail(char **err, NSString *why) { *err = dup_ns(why); return NULL; }
static NSString *ns(const char *s) { return [NSString stringWithUTF8String:s ?: ""] ?: @""; }

static EKEventStore *store(void) {
    static EKEventStore *s; static dispatch_once_t once;
    dispatch_once(&once, ^{ s = [[EKEventStore alloc] init]; });
    return s;
}

/* asks once per run; the person's answer is remembered by the system */
static bool events_allowed(bool write_only, char **err) {
    EKAuthorizationStatus st = [EKEventStore authorizationStatusForEntityType:EKEntityTypeEvent];
    if (@available(macOS 14.0, iOS 17.0, *)) {
        if (st == EKAuthorizationStatusFullAccess || (write_only && st == EKAuthorizationStatusWriteOnly)) return true;
    } else if (st == EKAuthorizationStatusAuthorized) return true;
    if (st != EKAuthorizationStatusNotDetermined) {
        *err = dup_ns(@"not allowed to use the calendar: allow it in System Settings, Privacy & Security, Calendars");
        return false;
    }
    __block BOOL ok = NO; dispatch_semaphore_t done = dispatch_semaphore_create(0);
    void (^answer)(BOOL, NSError *) = ^(BOOL granted, NSError *e) { (void)e; ok = granted; dispatch_semaphore_signal(done); };
    if (@available(macOS 14.0, iOS 17.0, *)) {
        if (write_only) [store() requestWriteOnlyAccessToEventsWithCompletion:answer];
        else [store() requestFullAccessToEventsWithCompletion:answer];
    } else {
        [store() requestAccessToEntityType:EKEntityTypeEvent completion:answer];
    }
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    if (!ok) *err = dup_ns(@"not allowed to use the calendar");
    return ok;
}
static bool reminders_allowed(char **err) {
    EKAuthorizationStatus st = [EKEventStore authorizationStatusForEntityType:EKEntityTypeReminder];
    if (@available(macOS 14.0, iOS 17.0, *)) { if (st == EKAuthorizationStatusFullAccess) return true; }
    else if (st == EKAuthorizationStatusAuthorized) return true;
    if (st != EKAuthorizationStatusNotDetermined) {
        *err = dup_ns(@"not allowed to use reminders: allow it in System Settings, Privacy & Security, Reminders");
        return false;
    }
    __block BOOL ok = NO; dispatch_semaphore_t done = dispatch_semaphore_create(0);
    void (^answer)(BOOL, NSError *) = ^(BOOL granted, NSError *e) { (void)e; ok = granted; dispatch_semaphore_signal(done); };
    if (@available(macOS 14.0, iOS 17.0, *)) [store() requestFullAccessToRemindersWithCompletion:answer];
    else [store() requestAccessToEntityType:EKEntityTypeReminder completion:answer];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    if (!ok) *err = dup_ns(@"not allowed to use reminders");
    return ok;
}

/* ---------- times ---------- */
static NSDateFormatter *fmt(NSString *pattern, bool utc) {
    NSDateFormatter *f = [[NSDateFormatter alloc] init];
    f.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    f.calendar = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    f.timeZone = utc ? [NSTimeZone timeZoneWithAbbreviation:@"UTC"] : NSTimeZone.localTimeZone;
    f.dateFormat = pattern;
    return f;
}
static NSString *utc_text(NSDate *d) { return d ? [fmt(@"yyyy-MM-dd HH:mm", true) stringFromDate:d] : @""; }
static NSString *day_text(NSDate *d) { return d ? [fmt(@"yyyy-MM-dd", false) stringFromDate:d] : @""; }
/* a date alone (UTC midnight from vow_pim.h) means that day here */
static NSDate *day_here(int64_t secs) {
    NSCalendar *utc = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    utc.timeZone = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    NSDateComponents *c = [utc components:NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay
                                 fromDate:[NSDate dateWithTimeIntervalSince1970:(double)secs]];
    return [[NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian] dateFromComponents:c];
}
static char *json(id obj, char **err) {
    NSJSONWritingOptions o = NSJSONWritingSortedKeys | NSJSONWritingWithoutEscapingSlashes;
    NSError *e = nil; NSData *d = [NSJSONSerialization dataWithJSONObject:obj options:o error:&e];
    if (!d) return fail(err, e.localizedDescription ?: @"could not write the answer");
    char *s = malloc(d.length + 1); if (!s) return fail(err, @"out of memory");
    memcpy(s, d.bytes, d.length); s[d.length] = 0; return s;
}

/* ---------- events ---------- */
char *vow_apple_events(int64_t from, int64_t to, char **err) {
    @autoreleasepool {
        if (!events_allowed(false, err)) return NULL;
        NSDate *a = [NSDate dateWithTimeIntervalSince1970:(double)from], *b = [NSDate dateWithTimeIntervalSince1970:(double)to];
        NSArray<EKEvent *> *got = [store() eventsMatchingPredicate:[store() predicateForEventsWithStartDate:a endDate:b calendars:nil]];
        got = [got sortedArrayUsingSelector:@selector(compareStartDateWithEvent:)];
        NSMutableArray *out = [NSMutableArray array];
        for (EKEvent *e in got) {
            if (out.count >= VOW_PIM_MAX) break;
            [out addObject:@{ @"id": e.calendarItemIdentifier ?: @"", @"title": e.title ?: @"",
                              @"start": e.allDay ? day_text(e.startDate) : utc_text(e.startDate),
                              @"end": e.allDay ? day_text(e.endDate) : utc_text(e.endDate),
                              @"all_day": @(e.allDay), @"location": e.location ?: @"", @"notes": e.notes ?: @"",
                              @"calendar": e.calendar.title ?: @"", @"repeats": @(e.hasRecurrenceRules) }];
        }
        return json(out, err);
    }
}
char *vow_apple_event_add(const char *title, int64_t start, int64_t end, bool all_day, const char *notes, char **err) {
    @autoreleasepool {
#ifdef VOW_CALENDAR_WRITE_ONLY
        if (!events_allowed(true, err)) return NULL;
#else
        if (!events_allowed(false, err)) return NULL;
#endif
        EKCalendar *cal = store().defaultCalendarForNewEvents;
        if (!cal) return fail(err, @"there is no calendar to add to");
        EKEvent *e = [EKEvent eventWithEventStore:store()];
        e.title = ns(title); e.calendar = cal; e.allDay = all_day;
        if (*notes) e.notes = ns(notes);
        e.startDate = all_day ? day_here(start) : [NSDate dateWithTimeIntervalSince1970:(double)start];
        e.endDate = all_day ? day_here(end) : [NSDate dateWithTimeIntervalSince1970:(double)end];
        NSError *why = nil;
        if (![store() saveEvent:e span:EKSpanThisEvent commit:YES error:&why]) return fail(err, why.localizedDescription ?: @"could not save it");
        return dup_ns(e.calendarItemIdentifier ?: @"");
    }
}

/* ---------- reminders ---------- */
static NSString *due_text(NSDateComponents *c) {
    if (!c) return @"";
    NSCalendar *g = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    if (c.timeZone) g.timeZone = c.timeZone;
    NSDate *d = [g dateFromComponents:c];
    if (!d) return @"";
    return c.hour == NSDateComponentUndefined ? [fmt(@"yyyy-MM-dd", false) stringFromDate:d] : utc_text(d);
}
char *vow_apple_reminders(bool done, char **err) {
    @autoreleasepool {
        if (!reminders_allowed(err)) return NULL;
        NSPredicate *p = done ? [store() predicateForRemindersInCalendars:nil]
                              : [store() predicateForIncompleteRemindersWithDueDateStarting:nil ending:nil calendars:nil];
        __block NSArray<EKReminder *> *got = nil; dispatch_semaphore_t ready = dispatch_semaphore_create(0);
        [store() fetchRemindersMatchingPredicate:p completion:^(NSArray<EKReminder *> *r) { got = r; dispatch_semaphore_signal(ready); }];
        dispatch_semaphore_wait(ready, DISPATCH_TIME_FOREVER);
        NSMutableArray *out = [NSMutableArray array];
        for (EKReminder *r in got) {
            if (out.count >= VOW_PIM_MAX) break;
            [out addObject:@{ @"id": r.calendarItemIdentifier ?: @"", @"title": r.title ?: @"", @"due": due_text(r.dueDateComponents),
                              @"done": @(r.completed), @"notes": r.notes ?: @"", @"list": r.calendar.title ?: @"" }];
        }
        return json(out, err);
    }
}
char *vow_apple_reminder_add(const char *title, int64_t due, bool has_due, bool date_only, const char *notes, char **err) {
    @autoreleasepool {
        if (!reminders_allowed(err)) return NULL;
        EKCalendar *cal = store().defaultCalendarForNewReminders;
        if (!cal) return fail(err, @"there is no reminders list to add to");
        EKReminder *r = [EKReminder reminderWithEventStore:store()];
        r.title = ns(title); r.calendar = cal;
        if (*notes) r.notes = ns(notes);
        if (has_due) {
            NSCalendar *g = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
            NSCalendarUnit u = NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay;
            if (date_only) r.dueDateComponents = [g components:u fromDate:day_here(due)];
            else {
                NSDateComponents *c = [g components:u | NSCalendarUnitHour | NSCalendarUnitMinute fromDate:[NSDate dateWithTimeIntervalSince1970:(double)due]];
                c.timeZone = NSTimeZone.localTimeZone;
                r.dueDateComponents = c;
            }
        }
        NSError *why = nil;
        if (![store() saveReminder:r commit:YES error:&why]) return fail(err, why.localizedDescription ?: @"could not save it");
        return dup_ns(r.calendarItemIdentifier ?: @"");
    }
}
char *vow_apple_reminder_done(const char *id, char **err) {
    @autoreleasepool {
        if (!reminders_allowed(err)) return NULL;
        EKCalendarItem *it = [store() calendarItemWithIdentifier:ns(id)];
        if (![it isKindOfClass:[EKReminder class]]) return fail(err, @"no reminder has that id");
        EKReminder *r = (EKReminder *)it;
        r.completed = YES;
        NSError *why = nil;
        if (![store() saveReminder:r commit:YES error:&why]) return fail(err, why.localizedDescription ?: @"could not save it");
        return dup_ns(@"ok");
    }
}

/* ---------- contacts ---------- */
static CNContactStore *cards(void) {
    static CNContactStore *s; static dispatch_once_t once;
    dispatch_once(&once, ^{ s = [[CNContactStore alloc] init]; });
    return s;
}
static bool contacts_allowed(char **err) {
    CNAuthorizationStatus st = [CNContactStore authorizationStatusForEntityType:CNEntityTypeContacts];
    if (st == CNAuthorizationStatusAuthorized) return true;
#if TARGET_OS_IOS
    if (@available(iOS 18.0, *)) { if (st == CNAuthorizationStatusLimited) return true; }   /* the contacts the person chose */
#endif
    if (st != CNAuthorizationStatusNotDetermined) {
        *err = dup_ns(@"not allowed to use contacts: allow it in System Settings, Privacy & Security, Contacts");
        return false;
    }
    __block BOOL ok = NO; dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [cards() requestAccessForEntityType:CNEntityTypeContacts completionHandler:^(BOOL granted, NSError *e) {
        (void)e; ok = granted; dispatch_semaphore_signal(done);
    }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    if (!ok) *err = dup_ns(@"not allowed to use contacts");
    return ok;
}
char *vow_apple_contacts(const char *query, char **err) {
    @autoreleasepool {
        if (!contacts_allowed(err)) return NULL;
        NSString *q = ns(query);
        NSArray *keys = @[ [CNContactFormatter descriptorForRequiredKeysForStyle:CNContactFormatterStyleFullName],
                           CNContactEmailAddressesKey, CNContactPhoneNumbersKey, CNContactOrganizationNameKey ];
        CNContactFetchRequest *req = [[CNContactFetchRequest alloc] initWithKeysToFetch:keys];
        NSMutableArray *out = [NSMutableArray array];
        NSError *why = nil;
        BOOL ok = [cards() enumerateContactsWithFetchRequest:req error:&why usingBlock:^(CNContact *c, BOOL *stop) {
            NSString *name = [CNContactFormatter stringFromContact:c style:CNContactFormatterStyleFullName] ?: @"";
            NSMutableArray *emails = [NSMutableArray array], *phones = [NSMutableArray array];
            for (CNLabeledValue<NSString *> *e in c.emailAddresses) [emails addObject:e.value ?: @""];
            for (CNLabeledValue<CNPhoneNumber *> *p in c.phoneNumbers) [phones addObject:p.value.stringValue ?: @""];
            NSString *org = c.organizationName ?: @"";
            NSString *all = [@[name, org, [emails componentsJoinedByString:@"\n"], [phones componentsJoinedByString:@"\n"]] componentsJoinedByString:@"\n"];
            if (q.length && ![all localizedCaseInsensitiveContainsString:q]) return;
            [out addObject:@{ @"id": c.identifier ?: @"", @"name": name, @"emails": emails, @"phones": phones, @"org": org }];
            if (out.count >= VOW_PIM_MAX) *stop = YES;
        }];
        if (!ok) return fail(err, why.localizedDescription ?: @"could not read contacts");
        return json(out, err);
    }
}
char *vow_apple_contact_add(const char *name, const char *email, const char *phone, char **err) {
    @autoreleasepool {
        if (!contacts_allowed(err)) return NULL;
        CNMutableContact *c = [[CNMutableContact alloc] init];
        NSString *n = ns(name); NSRange sp = [n rangeOfString:@" " options:NSBackwardsSearch];
        if (sp.location == NSNotFound) c.givenName = n;
        else { c.givenName = [n substringToIndex:sp.location]; c.familyName = [n substringFromIndex:sp.location + 1]; }
        if (*email) c.emailAddresses = @[[CNLabeledValue labeledValueWithLabel:CNLabelHome value:ns(email)]];
        if (*phone) c.phoneNumbers = @[[CNLabeledValue labeledValueWithLabel:CNLabelPhoneNumberMobile value:[CNPhoneNumber phoneNumberWithStringValue:ns(phone)]]];
        CNSaveRequest *save = [[CNSaveRequest alloc] init];
        [save addContact:c toContainerWithIdentifier:nil];
        NSError *why = nil;
        if (![cards() executeSaveRequest:save error:&why]) return fail(err, why.localizedDescription ?: @"could not save it");
        return dup_ns(c.identifier ?: @"");
    }
}
