/* The system's permissions on Windows and Linux (perms.h): none to ask for. A folder still reads as it
 * does (a probe tells what can be listed), so the settings page can say so. */
#include "os/perms.h"
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#endif

int yc_perm_full_disk(void) { return YC_PERM_UNKNOWN; }

int yc_perm_folders(const char *home, yc_perm_folder *out, int max) {
    (void)home; (void)out; (void)max;
    return 0;
}

int yc_perm_probe(const char *path) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    if (a == INVALID_FILE_ATTRIBUTES) return YC_PERM_ABSENT;
    return YC_PERM_GRANTED;
#else
    DIR *d = opendir(path);
    if (!d) return errno == ENOENT || errno == ENOTDIR ? YC_PERM_ABSENT : YC_PERM_DENIED;
    closedir(d);
    return YC_PERM_GRANTED;
#endif
}

bool yc_perm_owner(char *name, size_t cap) {
    (void)name; (void)cap;
    return false;
}

int yc_perm_signature(char *who, size_t cap) {
    if (cap) who[0] = 0;
    return YC_SIGN_NONE;
}
