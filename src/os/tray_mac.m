/* os/tray.h on macOS: an accessory app (no Dock icon, no window) with an NSStatusItem whose NSMenu is built again from
 * the rows given. The dot and the warning mark are drawn over the template image (so they follow the menu bar's
 * color too). Wakes come through the main queue. */
#import <Cocoa/Cocoa.h>
#include "os/tray.h"

static NSStatusItem *item;
static NSImage *base;
static void (*on_click)(int id);
static void (*on_wake)(void);

@interface YCTrayTarget : NSObject
- (void)picked:(NSMenuItem *)sender;
@end
@implementation YCTrayTarget
- (void)picked:(NSMenuItem *)sender { if (on_click) on_click((int)sender.tag); }
@end
static YCTrayTarget *target;

/* Opening the app while this process is its only instance: Launch Services does not start another, it reopens this one
 * and makes it a regular app (a Dock icon of its own beside the window's, 2026-12-08). Back to an accessory, and the
 * window started instead. */
static void (*on_reopen)(void);

static void stay_accessory(void) {
    if (NSApp.activationPolicy != NSApplicationActivationPolicyAccessory) [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
}

@interface YCTrayDelegate : NSObject <NSApplicationDelegate>
@end
@implementation YCTrayDelegate
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)visible {
    (void)app; (void)visible;
    stay_accessory();
    if (on_reopen) on_reopen();
    return NO;
}
- (void)applicationDidBecomeActive:(NSNotification *)n { (void)n; stay_accessory(); }
@end
static YCTrayDelegate *delegate;

void yc_tray_on_reopen(void (*reopened)(void)) { on_reopen = reopened; }

static NSString *str(const char *s) { return s ? [NSString stringWithUTF8String:s] ?: @"" : @""; }

bool yc_tray_init(const unsigned char *rgba, int w, int h, bool template_image, void (*clicked)(int id)) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        delegate = [YCTrayDelegate new];
        NSApp.delegate = delegate;
        on_click = clicked;
        target = [YCTrayTarget new];
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8
                                                                   samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                                    colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:w * 4 bitsPerPixel:32];
        if (!rep) return false;
        memcpy(rep.bitmapData, rgba, (size_t)w * (size_t)h * 4);
        base = [[NSImage alloc] initWithSize:NSMakeSize(w / 2.0, h / 2.0)];   /* 36 px: 18 points, @2x */
        [base addRepresentation:rep];
        base.template = template_image;
        item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
        item.button.image = base;
        item.menu = [NSMenu new];
        return item != nil;
    }
}

void yc_tray_state(int state) {
    @autoreleasepool {
        if (!item) return;
        if (state == YC_TRAY_PLAIN) { item.button.image = base; return; }
        NSImage *img = [NSImage imageWithSize:base.size flipped:NO drawingHandler:^BOOL(NSRect r) {
            [base drawInRect:r];
            NSRect mark = NSMakeRect(r.size.width - 7, 0, 7, 7);
            [[NSColor blackColor] setFill];
            if (state == YC_TRAY_DOT) [[NSBezierPath bezierPathWithOvalInRect:mark] fill];
            else {   /* a small triangle */
                NSBezierPath *p = [NSBezierPath bezierPath];
                [p moveToPoint:NSMakePoint(NSMinX(mark), NSMinY(mark))];
                [p lineToPoint:NSMakePoint(NSMaxX(mark), NSMinY(mark))];
                [p lineToPoint:NSMakePoint(NSMidX(mark), NSMaxY(mark))];
                [p closePath];
                [p fill];
            }
            return YES;
        }];
        img.template = base.template;
        item.button.image = img;
    }
}

void yc_tray_show(bool shown) { if (item) item.visible = shown; }
bool yc_tray_available(void) { return true; }

void yc_tray_menu(const yc_tray_item *rows, int n) {
    @autoreleasepool {
        if (!item) return;
        NSMenu *m = [NSMenu new];
        m.autoenablesItems = NO;
        for (int i = 0; i < n; i++) {
            const yc_tray_item *r = &rows[i];
            if (r->separator) { [m addItem:[NSMenuItem separatorItem]]; continue; }
            NSMenuItem *mi = [[NSMenuItem alloc] initWithTitle:str(r->label) action:r->id ? @selector(picked:) : nil keyEquivalent:@""];
            mi.target = target;
            mi.tag = r->id;
            mi.enabled = r->id && !r->disabled;
            mi.state = r->checked ? NSControlStateValueOn : NSControlStateValueOff;
            mi.indentationLevel = r->child ? 1 : 0;
            if (r->detail) {   /* the detail at the right, dim: a tab stop at the menu's right */
                NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
                ps.tabStops = @[ [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentRight location:300 options:@{}] ];
                NSMutableAttributedString *t = [[NSMutableAttributedString alloc] initWithString:[NSString stringWithFormat:@"%@\t%@", str(r->label), str(r->detail)]
                                                                                       attributes:@{ NSParagraphStyleAttributeName: ps, NSFontAttributeName: [NSFont menuFontOfSize:0] }];
                NSRange dr = [t.string rangeOfString:str(r->detail) options:NSBackwardsSearch];
                if (dr.location != NSNotFound) [t addAttribute:NSForegroundColorAttributeName value:[NSColor secondaryLabelColor] range:dr];
                mi.attributedTitle = t;
            }
            [m addItem:mi];
        }
        item.menu = m;
    }
}

void yc_tray_run(void (*woken)(void)) {
    on_wake = woken;
    [NSApp run];
}

static id<NSObject> activity;   /* held while busy (yc_tray_busy): no App Nap */

void yc_tray_busy(bool busy) {
    if (busy == (activity != nil)) return;
    if (busy) activity = [[NSProcessInfo processInfo] beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                                                                         reason:@"ycode: windows connected or agents running"];
    else { [[NSProcessInfo processInfo] endActivity:activity]; activity = nil; }
}

void yc_tray_wake(void) {
    dispatch_async(dispatch_get_main_queue(), ^{ if (on_wake) on_wake(); });
}

void yc_tray_stop(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSApp stop:nil];
        /* stop takes effect after an event: post one */
        NSEvent *e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                    windowNumber:0 context:nil subtype:0 data1:0 data2:0];
        [NSApp postEvent:e atStart:YES];
    });
}

bool yc_tray_confirm(const char *title, const char *text, const char *ok, const char *cancel) {
    @autoreleasepool {
        [NSApp activateIgnoringOtherApps:YES];
        NSAlert *a = [NSAlert new];
        a.messageText = str(title);
        a.informativeText = str(text);
        [a addButtonWithTitle:str(ok)];
        [a addButtonWithTitle:str(cancel)];
        return [a runModal] == NSAlertFirstButtonReturn;
    }
}
