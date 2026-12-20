/* The system's permissions on Windows and Linux (perms.h): none to ask for. */
#include "os/perms.h"

int yb_perm_full_disk(void) { return YB_PERM_UNKNOWN; }
int yb_perm_screen(void) { return YB_PERM_UNKNOWN; }
int yb_perm_accessibility(void) { return YB_PERM_UNKNOWN; }

bool yb_perm_owner(char *name, size_t cap) {
    (void)name; (void)cap;
    return false;
}

int yb_perm_signature(char *who, size_t cap) {
    if (cap) who[0] = 0;
    return YB_SIGN_NONE;
}
