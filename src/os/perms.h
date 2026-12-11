/* The system's permissions for what ycode and the programs it starts touch (perms_mac.c; perms_other.c
 * elsewhere, where there are none to ask for). On macOS privacy permissions (TCC) are given to the
 * "responsible" app: ycode.app for itself and the core it starts (disclaimed, os/daemon.h), and for
 * every agent, shell and git under them; the terminal that started it when ycode runs as a bare
 * executable (build/ycode). They are kept by the app's code signature: an ad hoc signed build's is its
 * hash, new with every build, so the system forgets them after each one (yc_perm_signature).
 *
 * Nothing here shows a prompt: a folder's the system asks about itself the first time it is touched (Info.plist
 * says what for). Any thread. */
#ifndef YC_PERMS_H
#define YC_PERMS_H
#include <stdbool.h>
#include <stddef.h>

enum { YC_PERM_UNKNOWN, YC_PERM_GRANTED, YC_PERM_DENIED };

/* whether this process can read what only Full Disk Access opens (macOS); UNKNOWN elsewhere. No prompt. */
int yc_perm_full_disk(void);
/* whether this process may record the screen (Screen Recording) / control the computer (Accessibility); macOS,
 * UNKNOWN elsewhere. Granted or denied only: the system tells no "not asked yet" apart. No prompt. */
int yc_perm_screen(void);
int yc_perm_accessibility(void);
/* the app the system records this process's permissions for, when that is another one (a terminal,
 * for a bare executable): its name; false when it is this one, or elsewhere */
bool yc_perm_owner(char *name, size_t cap);

enum { YC_SIGN_NONE, YC_SIGN_ADHOC, YC_SIGN_CERT /* a certificate of one's own */, YC_SIGN_DEVID };
/* how this executable is signed, and by whom ("Developer ID Application: ...", "ycode dev"); NONE elsewhere */
int yc_perm_signature(char *who, size_t cap);

#endif
