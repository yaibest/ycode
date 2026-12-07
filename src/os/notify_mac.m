/* System notifications on macOS (os/notify.h): UNUserNotificationCenter. It needs an app bundle (a bare
 * executable, as `build/ycode` runs, has no bundle identifier and the center throws), so without one
 * there are none. The person's answers come on the center's own queue: kept under a lock, the UI woken. */
#import <Cocoa/Cocoa.h>
#import <UserNotifications/UserNotifications.h>
#include "os/notify.h"
#include "base/util.h"   /* yc_snprintf */
#include "os/wake.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static bool available;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;   /* guards answers and status: the center's queue writes, the UI thread reads */
static int status = YC_NOTIFY_UNDECIDED;
static struct { char id[128]; int action; } answers[YC_NOTIFY_ANSWERS];
static int nanswers;

static void answered(NSString *ident, int action) {
    pthread_mutex_lock(&lock);
    if (nanswers == YC_NOTIFY_ANSWERS) { memmove(&answers[0], &answers[1], sizeof answers[0] * (YC_NOTIFY_ANSWERS - 1)); nanswers--; }
    yc_snprintf(answers[nanswers].id, sizeof answers[0].id, "%s", ident.UTF8String ? ident.UTF8String : "");
    answers[nanswers].action = action;
    nanswers++;
    pthread_mutex_unlock(&lock);
    yc_wake_ui();
}

@interface YcNotifyDelegate : NSObject <UNUserNotificationCenterDelegate>
@end

@implementation YcNotifyDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)center didReceiveNotificationResponse:(UNNotificationResponse *)response
         withCompletionHandler:(void (^)(void))completionHandler {
    (void)center;
    NSString *a = response.actionIdentifier;
    int action = [a isEqualToString:@"allow"] ? YC_NOTIFY_ALLOW : [a isEqualToString:@"reject"] ? YC_NOTIFY_REJECT : YC_NOTIFY_OPEN;
    answered(response.notification.request.identifier, action);
    completionHandler();
}
/* in front already: shown all the same (the UI posts only for what the person is not looking at) */
- (void)userNotificationCenter:(UNUserNotificationCenter *)center willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler {
    (void)center; (void)notification;
    completionHandler(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionSound);
}
@end

static YcNotifyDelegate *delegate;

bool yc_notify_init(const char *allow_label, const char *reject_label) {
    if (!NSBundle.mainBundle.bundleIdentifier) return false;   /* not an app bundle: the center would throw */
    @autoreleasepool {
        UNUserNotificationCenter *c = UNUserNotificationCenter.currentNotificationCenter;
        delegate = [YcNotifyDelegate new];
        c.delegate = delegate;
        UNNotificationAction *allow = [UNNotificationAction actionWithIdentifier:@"allow" title:@(allow_label ? allow_label : "Allow")
                                                                         options:UNNotificationActionOptionNone];
        UNNotificationAction *reject = [UNNotificationAction actionWithIdentifier:@"reject" title:@(reject_label ? reject_label : "Reject")
                                                                          options:UNNotificationActionOptionDestructive];
        UNNotificationCategory *ask = [UNNotificationCategory categoryWithIdentifier:@"ask" actions:@[ allow, reject ] intentIdentifiers:@[]
                                                                             options:UNNotificationCategoryOptionNone];
        [c setNotificationCategories:[NSSet setWithObject:ask]];
        [c requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
                         completionHandler:^(BOOL granted, NSError *error) { (void)granted; (void)error; yc_notify_refresh(); }];
    }
    available = true;
    return true;
}

void yc_notify_post(const char *id, const char *title, const char *body, bool ask) {
    if (!available || !id) return;
    @autoreleasepool {
        UNMutableNotificationContent *n = [UNMutableNotificationContent new];
        n.title = @(title ? title : "");
        n.body = @(body ? body : "");
        n.sound = UNNotificationSound.defaultSound;
        if (ask) n.categoryIdentifier = @"ask";
        UNNotificationRequest *r = [UNNotificationRequest requestWithIdentifier:@(id) content:n trigger:nil];
        [UNUserNotificationCenter.currentNotificationCenter addNotificationRequest:r withCompletionHandler:nil];
    }
}

void yc_notify_remove(const char *id) {
    if (!available || !id) return;
    @autoreleasepool {
        [UNUserNotificationCenter.currentNotificationCenter removeDeliveredNotificationsWithIdentifiers:@[ @(id) ]];
    }
}

bool yc_notify_take(char *id, size_t cap, int *action) {
    pthread_mutex_lock(&lock);
    bool got = nanswers > 0;
    if (got) {
        yc_snprintf(id, cap, "%s", answers[0].id);
        *action = answers[0].action;
        memmove(&answers[0], &answers[1], sizeof answers[0] * (size_t)(nanswers - 1));
        nanswers--;
    }
    pthread_mutex_unlock(&lock);
    return got;
}

int yc_notify_status(void) {
    if (!available) return YC_NOTIFY_NONE;
    pthread_mutex_lock(&lock);
    int s = status;
    pthread_mutex_unlock(&lock);
    return s;
}

void yc_notify_refresh(void) {
    if (!available) return;
    @autoreleasepool {
        [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
            UNAuthorizationStatus a = settings.authorizationStatus;
            int s = a == UNAuthorizationStatusNotDetermined ? YC_NOTIFY_UNDECIDED : a == UNAuthorizationStatusDenied ? YC_NOTIFY_DENIED : YC_NOTIFY_ALLOWED;
            pthread_mutex_lock(&lock);
            bool changed = s != status;
            status = s;
            pthread_mutex_unlock(&lock);
            if (changed) yc_wake_ui();
        }];
    }
}

void yc_notify_request(void) {
    if (!available) return;
    @autoreleasepool {
        [UNUserNotificationCenter.currentNotificationCenter requestAuthorizationWithOptions:(UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
                                                                          completionHandler:^(BOOL granted, NSError *error) { (void)granted; (void)error; yc_notify_refresh(); }];
    }
}
