/* The volumes a person browses on this machine (volumes_posix.c, volumes_win.c): for a window on another machine adding
 * a project here (RK_BROWSE's places, core/remote/browse.c). Windows: its drive letters; macOS: the root and the volumes
 * under /Volumes that show in the Finder; Linux: the root and the disks and network shares mounted (not the kernel's,
 * the runtime's or a container's). Read on the thread pool; a network drive's name is not asked (its server may be off). */
#ifndef YC_OS_VOLUMES_H
#define YC_OS_VOLUMES_H

#include <stddef.h>

enum { YC_VOL_ROOT, YC_VOL_DISK, YC_VOL_NETWORK, YC_VOL_REMOVABLE };

typedef struct {
    char path[1024];   /* "C:\\", "/", "/Volumes/Data" */
    char name[256];    /* the system's name for it ("" none) */
    int kind;          /* YC_VOL_* */
} yc_volume;

int yc_volumes(yc_volume *out, int cap);   /* how many written, at most cap */

#endif
