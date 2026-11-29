/* The system's permissions for what ycode and the programs it starts touch (perms_mac.c; perms_other.c
 * elsewhere, where there are none to ask for). On macOS privacy permissions (TCC) are given to the
 * "responsible" app: ycode.app for itself and the core it starts (disclaimed, os/daemon.h), and for
 * every agent, shell and git under them; the terminal that started it when ycode runs as a bare
 * executable (build/ycode). They are kept by the app's code signature: an ad hoc signed build's is its
 * hash, new with every build, so the system forgets them after each one (yc_perm_signature).
 *
 * Nothing here shows a prompt but yc_perm_probe. Any thread. */
#ifndef YC_PERMS_H
#define YC_PERMS_H
#include <stdbool.h>
#include <stddef.h>

enum { YC_PERM_UNKNOWN, YC_PERM_GRANTED, YC_PERM_DENIED, YC_PERM_ABSENT /* nothing there to ask for */ };
enum { YC_PERM_DESKTOP, YC_PERM_DOCUMENTS, YC_PERM_DOWNLOADS, YC_PERM_REMOVABLE, YC_PERM_NETWORK };   /* a folder's kind */

#define YC_PERM_FOLDERS 12   /* folders listed: the three of the home folder, then up to 9 volumes */

typedef struct { int kind; char path[1024]; } yc_perm_folder;

/* whether this process can read what only Full Disk Access opens (macOS); UNKNOWN elsewhere. No prompt. */
int yc_perm_full_disk(void);
/* the folders the system asks about here: Desktop, Documents, Downloads, then the other volumes mounted
 * (removable and network ones); home NULL the user's. Returns how many. None elsewhere. */
int yc_perm_folders(const char *home, yc_perm_folder *out, int max);
/* a folder's listing read: GRANTED, DENIED or ABSENT. May show the system's prompt, and then waits
 * until it is answered: never on the core's loop or the UI thread. */
int yc_perm_probe(const char *path);
/* the app the system records this process's permissions for, when that is another one (a terminal,
 * for a bare executable): its name; false when it is this one, or elsewhere */
bool yc_perm_owner(char *name, size_t cap);

enum { YC_SIGN_NONE, YC_SIGN_ADHOC, YC_SIGN_CERT /* a certificate of one's own */, YC_SIGN_DEVID };
/* how this executable is signed, and by whom ("Developer ID Application: ...", "ycode dev"); NONE elsewhere */
int yc_perm_signature(char *who, size_t cap);

#endif
