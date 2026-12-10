/* Changes in a root's folder, as events (research/ycode-异步资源设计.html 9): the resources on files
 * and folders are computed again when what they show changes, instead of being polled.
 *
 * macOS and Windows: one recursive watch per root (FSEvents, ReadDirectoryChangesW). Linux (inotify
 * does not recurse): a watch per folder asked for. A path that changed is gathered for WATCH_DELAY_MS
 * and handed to yc_res_paths_changed with the others of that moment; more than WATCH_PATHS_MAX of them
 * (a build, an install) hand over "everything under the root". Inside .git only HEAD, index,
 * packed-refs and refs/ count; our own save files (*.ycode-save) do not.
 *
 * Loop thread only. */
#ifndef YC_WATCH_H
#define YC_WATCH_H

#include <stdbool.h>
#include <stdint.h>

#define WATCH_DELAY_MS 75
#define WATCH_PATHS_MAX 256

/* Someone needs to hear of changes in the folder dir (relative to the root; "" the root itself). */
void yc_watch_ref(int64_t root, const char *dir);
void yc_watch_unref(int64_t root, const char *dir);
void yc_watch_shutdown(void);
/* the root's folders asked for whose watch could not start (not there yet): tried again now that the folder may be
 * (a new worktree made); the number started */
int yc_watch_retry(int64_t root);
bool yc_watch_recursive(void);   /* one watch covers the whole root on this platform */

#endif
