/* yc_sysfont_variant: which Chinese variant a language tag asks for. Tags
 * come as BCP 47 (macOS, Windows: "zh-Hant-TW") or POSIX locales (Linux:
 * "zh_TW.UTF-8"). */
#include "os/sysfont.h"
#include <string.h>

int yc_sysfont_variant(const char *lang) {
    char t[64];
    size_t n = 0;
    for (; lang && lang[n] && lang[n] != '.' && lang[n] != '@' && n < sizeof t - 1; n++) {
        char c = lang[n];
        t[n] = c == '_' ? '-' : c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    t[n] = 0;
    if (strncmp(t, "zh", 2) || (t[2] && t[2] != '-')) return YC_ZH_SC;
    if (strstr(t, "-hk")) return YC_ZH_HK;
    if (strstr(t, "-hant") || strstr(t, "-tw") || strstr(t, "-mo")) return YC_ZH_TC;
    return YC_ZH_SC;
}
