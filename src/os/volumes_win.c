/* The volumes on Windows (os/volumes.h): each drive letter, with the volume's name unless it is a network drive (asking
 * an offline server for it would hang) or an empty removable one (no system error dialog). */
#include "os/volumes.h"
#include "os/win32.h"
#include "base/util.h"
#include <stdlib.h>
#include <windows.h>

int yb_volumes(yb_volume *out, int cap) {
    DWORD drives = GetLogicalDrives();
    int k = 0;
    for (int i = 0; i < 26 && k < cap; i++) {
        if (!(drives & ((DWORD)1 << i))) continue;
        wchar_t root[] = L"A:\\", name[256] = { 0 };
        root[0] = (wchar_t)(L'A' + i);
        UINT type = GetDriveTypeW(root);
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        if (type != DRIVE_REMOTE) {
            DWORD previous;
            if (SetThreadErrorMode(SEM_FAILCRITICALERRORS, &previous)) {
                if (!GetVolumeInformationW(root, name, 256, NULL, NULL, NULL, NULL, 0)) name[0] = 0;
                SetThreadErrorMode(previous, NULL);
            }
        }
        yb_snprintf(out[k].path, sizeof out[k].path, "%c:\\", 'A' + i);
        char *u = name[0] ? yb_utf8(name) : NULL;
        yb_snprintf(out[k].name, sizeof out[k].name, "%s", u ? u : "");
        free(u);
        out[k].kind = type == DRIVE_REMOTE ? YB_VOL_NETWORK : type == DRIVE_REMOVABLE || type == DRIVE_CDROM ? YB_VOL_REMOVABLE : YB_VOL_DISK;
        k++;
    }
    return k;
}
