/* What a variable's or a header's name may be, and what it says of its value (envname.h). */
#include "proto/envname.h"
#include <string.h>

bool yc_env_name_secret(const char *name, size_t n) {
    static const char *const WORDS[] = { "KEY", "TOKEN", "SECRET", "PASSWORD", "AUTH" };
    for (size_t w = 0; w < sizeof WORDS / sizeof WORDS[0]; w++) {
        size_t wl = strlen(WORDS[w]);
        for (size_t i = 0; i + wl <= n; i++) {
            size_t k = 0;
            while (k < wl && (name[i + k] >= 'a' && name[i + k] <= 'z' ? name[i + k] - 32 : name[i + k]) == WORDS[w][k]) k++;
            if (k == wl) return true;
        }
    }
    return false;
}

bool yc_env_name_ok(const char *name) {
    size_t n = 0;
    for (; name && name[n]; n++) {
        unsigned char c = (unsigned char)name[n];
        if (c <= ' ' || c == 127 || c == '=' || c == ':') return false;
    }
    return n > 0 && n < 128;
}
