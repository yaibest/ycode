/* The system's permissions on Windows and Linux (perms.h): none to ask for. */
#include "os/perms.h"

int yc_perm_full_disk(void) { return YC_PERM_UNKNOWN; }
int yc_perm_screen(void) { return YC_PERM_UNKNOWN; }
int yc_perm_accessibility(void) { return YC_PERM_UNKNOWN; }

bool yc_perm_owner(char *name, size_t cap) {
    (void)name; (void)cap;
    return false;
}

int yc_perm_signature(char *who, size_t cap) {
    if (cap) who[0] = 0;
    return YC_SIGN_NONE;
}
