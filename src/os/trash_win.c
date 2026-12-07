/* The Recycle Bin on Windows: the shell's delete with undo allowed, no
 * confirmation or progress window; Explorer shows a file with /select. */
#include "os/trash.h"
#include "base/util.h"   /* yc_snprintf */
#include "os/win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>

int yc_trash(const char *path, char *err, size_t cap) {
    int tr;
    if (yc_trash_test(path, err, cap, &tr)) return tr;   /* tests: their folder, never the user's trash */
    wchar_t *w = yc_wide(path);
    if (!w) return -1;
    size_t n = wcslen(w);
    wchar_t *list = calloc(n + 2, sizeof *list);   /* the list ends with two NULs */
    memcpy(list, w, n * sizeof *w);
    for (size_t i = 0; i < n; i++) if (list[i] == L'/') list[i] = L'\\';
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = list;
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    int r = SHFileOperationW(&op);
    free(list);
    free(w);
    if (r == 0 && !op.fAnyOperationsAborted) return 0;
    if (err && cap) yc_snprintf(err, cap, "\x01" "core-trash-failed" "\x1f" "error %d", r);   /* an id as YC_T makes them: os/ is below proto */
    return -1;
}

void yc_reveal(const char *path) {
    char *arg = malloc(strlen(path) + 16);
    sprintf(arg, "/select,%s", path);
    for (char *p = arg; *p; p++) if (*p == '/') *p = '\\';
    wchar_t *w = yc_wide(arg);
    ShellExecuteW(NULL, L"open", L"explorer.exe", w, NULL, SW_SHOWNORMAL);
    free(w);
    free(arg);
}
