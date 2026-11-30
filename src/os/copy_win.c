/* yc_copy_file on Windows (copy.h): CopyFileExW (a ReFS volume's block cloning is the system's choice); a link
 * copied as a link (COPY_FILE_COPY_SYMLINK) */
#include "os/copy.h"
#include "os/win32.h"
#include <stdlib.h>
#include <windows.h>

int yc_copy_file(const char *from, const char *to, bool *cloned) {
    if (cloned) *cloned = false;
    wchar_t *f = yc_wide(from), *t = yc_wide(to);
    BOOL cancel = FALSE;
    BOOL ok = f && t && CopyFileExW(f, t, NULL, NULL, &cancel, COPY_FILE_FAIL_IF_EXISTS | COPY_FILE_COPY_SYMLINK);
    free(f);
    free(t);
    return ok ? 0 : -1;
}
