/* Putting a downloaded update in place (core/update/update.c; research/ycode-发布与更新设计.html 5.4). A program cannot
 * replace itself while it runs, so the core, as it ends, starts something else to do it:
 *   macOS    a copy of this app (update/ycode-apply.app; the executable alone is killed when signed with a Developer
 *            ID) run as `ycode --apply-update` (main.c), which waits for the core to be gone, swaps the app (the old
 *            one kept until the new one is in), and opens it again when asked to
 *   Windows  the installer itself, silent (/S): it closes ycode, replaces it, starts it again (YCODE_UPDATE_RELAUNCH)
 *   Linux    nothing: packages are the system's to update (these return false)
 * selfupdate_posix.c (macOS, Linux), selfupdate_win.c. */
#ifndef YC_SELFUPDATE_H
#define YC_SELFUPDATE_H
#include <stdbool.h>

/* macOS: the app zipped at zip unpacked into dir, its signature checked (and, when the running app is signed by a team,
 * signed by the same team). On the pool. Returns the app's path (malloc'd), NULL and *why when it will not do. */
char *yc_selfupdate_unpack(const char *zip, const char *dir, char **why);
/* At the core's end: package (the unpacked app, or the installer) put in place by a process of its own, relaunch: the
 * app started again after. False: not started (*why). */
bool yc_selfupdate_launch(const char *data_dir, const char *package, bool relaunch, char **why);
/* `ycode --apply-update`: the swap itself, from <data>/update/apply.plan (YCODE_DATA_DIR). Returns the exit status. */
int yc_selfupdate_apply(void);
/* a folder and everything in it removed (the old app, an old download); depth-limited, links not followed */
void yc_selfupdate_rmtree(const char *path);

#endif
