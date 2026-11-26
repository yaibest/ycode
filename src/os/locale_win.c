/* yc_os_language on Windows: the user's default locale name ("zh-CN"). */
#include "os/locale.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void yc_os_language(char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    wchar_t w[LOCALE_NAME_MAX_LENGTH];
    if (!GetUserDefaultLocaleName(w, LOCALE_NAME_MAX_LENGTH)) return;
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL)) out[0] = 0;
}
