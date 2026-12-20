/* The system's permissions for what ycode and the programs it starts touch (perms_mac.c; perms_other.c
 * elsewhere, where there are none to ask for). On macOS privacy permissions (TCC) are given to the
 * "responsible" app: ycode.app for itself and the core it starts (disclaimed, os/daemon.h), and for
 * every agent, shell and git under them; the terminal that started it when ycode runs as a bare
 * executable (build/ycode). They are kept by the app's code signature: an ad hoc signed build's is its
 * hash, new with every build, so the system forgets them after each one (yb_perm_signature).
 *
 * Nothing here shows a prompt: a folder's the system asks about itself the first time it is touched (Info.plist
 * says what for). Any thread. */
#ifndef YB_PERMS_H
#define YB_PERMS_H
#include <stdbool.h>
#include <stddef.h>

enum { YB_PERM_UNKNOWN, YB_PERM_GRANTED, YB_PERM_DENIED };

/* whether this process can read what only Full Disk Access opens (macOS); UNKNOWN elsewhere. No prompt. */
int yb_perm_full_disk(void);
/* whether this process may record the screen (Screen Recording) / control the computer (Accessibility); macOS,
 * UNKNOWN elsewhere. Granted or denied only: the system tells no "not asked yet" apart. No prompt. */
int yb_perm_screen(void);
int yb_perm_accessibility(void);
/* the app the system records this process's permissions for, when that is another one (a terminal,
 * for a bare executable): its name; false when it is this one, or elsewhere */
bool yb_perm_owner(char *name, size_t cap);

enum { YB_SIGN_NONE, YB_SIGN_ADHOC, YB_SIGN_CERT /* a certificate of one's own */, YB_SIGN_DEVID };
/* how this executable is signed, and by whom ("Developer ID Application: ...", "ycode dev"); NONE elsewhere */
int yb_perm_signature(char *who, size_t cap);

#endif
