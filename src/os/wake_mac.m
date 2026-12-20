#import <Cocoa/Cocoa.h>
#include "os/wake.h"

/* An empty application-defined event ends CUI's wait in nextEventMatchingMask,
 * and CUI then runs a frame. postEvent:atStart: may be called from any thread. */
void yb_wake_init(void *native_window) { (void)native_window; }

void yb_wake_ui(void) {
    @autoreleasepool {
        NSEvent *e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                       timestamp:0 windowNumber:0 context:nil subtype:0x7963 data1:0 data2:0];
        [NSApp postEvent:e atStart:NO];
    }
}

void yb_attention(int badge, int bounce) {
    @autoreleasepool {
        NSApp.dockTile.badgeLabel = badge > 0 ? [NSString stringWithFormat:@"%d", badge] : nil;
        if (bounce) [NSApp requestUserAttention:NSInformationalRequest];
    }
}
