/* The trash on macOS: NSFileManager puts the item in the Trash (the Finder's
 * Put Back works), and the Finder shows a file with `open -R`. */
#import <Foundation/Foundation.h>
#include "os/trash.h"
#include "base/util.h"   /* yc_snprintf */
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>

int yc_trash(const char *path, char *err, size_t cap) {
    int tr;
    if (yc_trash_test(path, err, cap, &tr)) return tr;   /* tests: their folder, never the user's trash */
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        NSError *e = nil;
        if ([[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:nil error:&e]) return 0;
        if (err && cap) yc_snprintf(err, cap, "%s", e ? e.localizedDescription.UTF8String : "\x01" "core-trash-failed" "\x1f");
        return -1;
    }
}

void yc_reveal(const char *path) {
    char *argv[] = { "open", "-R", (char *)path, NULL };
    char *out = NULL;
    yc_run(NULL, argv, NULL, &out, 4096);
    free(out);
}
