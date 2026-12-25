/* What an agent says after having a look for a bot (core/bot/lookrule.c, plan 29 BR7): any bytes; at most so many suggestions, each with
 * something to do, valid UTF-8 within its size and nothing in it that is not seen. */
#include "core/bot/lookrule.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void shown(const char *s, size_t most) {
    size_t n = strlen(s);
    if (n > most) abort();
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        size_t k = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
        if (!k || i + k > n || c < 0x20 || c == 0x7F) abort();
        for (size_t j = 1; j < k; j++) if (((unsigned char)s[i + j] & 0xC0) != 0x80) abort();
        if (k == 3 && c == 0xE2 && (unsigned char)s[i + 1] == 0x80 && ((unsigned char)s[i + 2] & 0x3F) >= 0x0B && ((unsigned char)s[i + 2] & 0x3F) <= 0x0F) abort();
        if (k == 4 && c == 0xF3 && (unsigned char)s[i + 1] == 0xA0) abort();
        i += k;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_suggestion out[YC_LOOK_MAX];
    int n = yc_look_parse((const char *)data, size, out);
    if (n < -1 || n > YC_LOOK_MAX) abort();
    for (int i = 0; i < n; i++) {
        shown(out[i].what, YC_LOOK_DO);
        shown(out[i].why, YC_LOOK_WHY);
        if (!out[i].what[0] || !yc_look_same(out[i].what, out[i].what)) abort();
        for (int j = 0; j < i; j++) if (yc_look_same(out[i].what, out[j].what)) abort();
    }
    return 0;
}
