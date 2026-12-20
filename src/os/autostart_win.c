/* os/autostart.h for Windows: HKCU\Software\Microsoft\Windows\CurrentVersion\Run, the value "ycode-tray": the program
 * in quotes, then --core. (YCODE_DATA_DIR is not carried: a login starts the default data folder's.) */
#ifdef _WIN32
#include "os/autostart.h"
#include "base/app.h"
#include "os/win32.h"
#include "base/util.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
/* the Run value's name: "<app id>-tray" (ycode-tray) */
static const wchar_t *run_name(void) {
    static wchar_t name[64];
    if (!name[0]) { char n8[48]; yb_snprintf(n8, sizeof n8, "%s-tray", YB_APP.id); MultiByteToWideChar(CP_UTF8, 0, n8, -1, name, 64); }
    return name;
}
#define RUN_NAME run_name()

bool yb_autostart_get(char **exe) {
    if (exe) *exe = NULL;
    wchar_t buf[2048];
    DWORD n = sizeof buf, type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, RRF_RT_REG_SZ, &type, buf, &n) != ERROR_SUCCESS) return false;
    if (exe) {
        char *s = yb_utf8(buf);
        if (s && s[0] == '"') { char *e = strchr(s + 1, '"'); if (e) *e = 0; *exe = yb_strdup(s + 1); free(s); }
        else *exe = s;
    }
    return true;
}

bool yb_autostart_set(bool on, const char *exe) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return false;
    LSTATUS rc;
    if (!on) { rc = RegDeleteValueW(k, RUN_NAME); if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS; }
    else {
        char *q = yb_printf("\"%s\" --core", exe ? exe : "");
        wchar_t *w = yb_wide(q);
        rc = w ? RegSetValueExW(k, RUN_NAME, 0, REG_SZ, (const BYTE *)w, (DWORD)((wcslen(w) + 1) * sizeof(wchar_t))) : ERROR_OUTOFMEMORY;
        free(w);
        free(q);
    }
    RegCloseKey(k);
    return rc == ERROR_SUCCESS;
}

void yb_autostart_follow(const char *exe) {
    char *have = NULL;
    if (!exe || !yb_autostart_get(&have)) return;
    wchar_t buf[2048];   /* an entry of before batch 11 (ycode-tray, no argument) is written again too */
    DWORD n = sizeof buf, type = 0;
    bool args = RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, RRF_RT_REG_SZ, &type, buf, &n) == ERROR_SUCCESS && wcsstr(buf, L"--core");
    if (!have || strcmp(have, exe) || !args) yb_autostart_set(true, exe);
    free(have);
}
#endif
