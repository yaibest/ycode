/* The trash on macOS: NSFileManager puts the item in the Trash (the Finder's
 * Put Back works), and the Finder shows a file with `open -R`. */
#import <Foundation/Foundation.h>
#include "os/trash.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>

int yc_trash(const char *path, char *err, size_t cap) {
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        NSError *e = nil;
        if ([[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:nil error:&e]) return 0;
        if (err && cap) snprintf(err, cap, "%s", e ? e.localizedDescription.UTF8String : "It could not be moved to the Trash.");
        return -1;
    }
}

void yc_reveal(const char *path) {
    char *argv[] = { "open", "-R", (char *)path, NULL };
    char *out = NULL;
    yc_run(NULL, argv, NULL, &out, 4096);
    free(out);
}
