/* os/menubar.h on macOS: ycode's menus put into [NSApp mainMenu] (CUI made it: the application's menu first, Window
 * last), the ones put there before taken out first. A row's keys go after a tab, right-aligned and dim, as an
 * attributed title: an NSMenuItem key equivalent would also act on the key before the window sees it. */
#import <Cocoa/Cocoa.h>
#include "os/menubar.h"
#include "base/util.h"   /* yc_snprintf */
#include <stdio.h>

static void (*on_pick)(int id);
static NSMutableArray<NSMenuItem *> *ours;

@interface YCMenuTarget : NSObject
- (void)picked:(NSMenuItem *)sender;
@end
@implementation YCMenuTarget
- (void)picked:(NSMenuItem *)sender { if (on_pick) on_pick((int)sender.tag); }
@end
static YCMenuTarget *target;

static NSString *ns(const char *s) { return s ? [NSString stringWithUTF8String:s] ?: @"" : @""; }

static NSMenuItem *row(const yc_menubar_item *r) {
    NSMenuItem *mi = [[NSMenuItem alloc] initWithTitle:ns(r->label) action:r->id ? @selector(picked:) : nil keyEquivalent:@""];
    mi.target = target;
    mi.tag = r->id;
    mi.enabled = r->id && !r->disabled;
    if (r->keys && *r->keys) {
        NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
        ps.tabStops = @[ [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentRight location:280 options:@{}] ];
        NSString *keys = ns(r->keys);
        NSMutableAttributedString *t = [[NSMutableAttributedString alloc] initWithString:[NSString stringWithFormat:@"%@\t%@", ns(r->label), keys]
                                                                               attributes:@{ NSParagraphStyleAttributeName: ps, NSFontAttributeName: [NSFont menuFontOfSize:0] }];
        [t addAttribute:NSForegroundColorAttributeName value:[NSColor secondaryLabelColor] range:NSMakeRange(t.length - keys.length, keys.length)];
        mi.attributedTitle = t;
    }
    return mi;
}

void yc_menubar_set(const yc_menubar_item *items, int n, void (*picked)(int id)) {
    @autoreleasepool {
        NSMenu *bar = [NSApp mainMenu];
        if (!bar) return;
        on_pick = picked;
        if (!target) target = [YCMenuTarget new];
        if (!ours) ours = [NSMutableArray new];
        for (NSMenuItem *m in ours) if ([bar indexOfItem:m] >= 0) [bar removeItem:m];
        [ours removeAllObjects];
        NSInteger at = bar.numberOfItems > 1 ? bar.numberOfItems - 1 : bar.numberOfItems;   /* before Window */
        NSMenu *cur = nil;
        for (int i = 0; i < n; i++) {
            const yc_menubar_item *r = &items[i];
            if (r->menu) {
                cur = [[NSMenu alloc] initWithTitle:ns(r->label)];
                cur.autoenablesItems = NO;
                NSMenuItem *top = [[NSMenuItem alloc] initWithTitle:ns(r->label) action:nil keyEquivalent:@""];
                top.submenu = cur;
                [bar insertItem:top atIndex:at++];
                [ours addObject:top];
                continue;
            }
            if (!cur) continue;
            if (r->separator) [cur addItem:[NSMenuItem separatorItem]];
            else [cur addItem:row(r)];
        }
    }
}

int yc_menubar_test(char *out, int cap) {
    @autoreleasepool {
        if (cap > 0) out[0] = 0;
        if (![NSApp mainMenu]) return -1;
        NSMutableString *all = [NSMutableString new];
        for (NSMenuItem *m in ours) { if (all.length) [all appendString:@"|"]; [all appendString:m.title]; }
        if (cap > 0) yc_snprintf(out, (size_t)cap, "%s", all.UTF8String);
        return (int)ours.count;
    }
}

bool yc_menubar_test_pick(const char *menu, const char *label) {
    @autoreleasepool {
        for (NSMenuItem *m in ours) {
            if (![m.title isEqualToString:ns(menu)]) continue;
            NSMenu *sub = m.submenu;
            for (NSInteger i = 0; i < sub.numberOfItems; i++) {
                NSString *t = [sub itemAtIndex:i].title;
                NSRange tab = [t rangeOfString:@"\t"];
                if (tab.location != NSNotFound) t = [t substringToIndex:tab.location];
                if ([t isEqualToString:ns(label)]) { [sub performActionForItemAtIndex:i]; return true; }
            }
        }
        return false;
    }
}
