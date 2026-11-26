/* yc_file_map on Windows: a read-only file mapping. */
#include "os/filemap.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

const void *yc_file_map(const char *path, size_t *size) {
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) return NULL;
    HANDLE f = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER n;
    const void *p = NULL;
    if (GetFileSizeEx(f, &n) && n.QuadPart > 0 && (unsigned long long)n.QuadPart <= (size_t)-1) {
        HANDLE m = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
        if (m) {
            p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(m);   /* the view keeps the mapping */
        }
    }
    CloseHandle(f);
    if (p) *size = (size_t)n.QuadPart;
    return p;
}

void yc_file_unmap(const void *data, size_t size) {
    (void)size;
    if (data) UnmapViewOfFile(data);
}
