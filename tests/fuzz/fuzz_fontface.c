/* Face lookup and character maps in font files (ui/look/fontface.c): damaged or
 * hostile files must never be read past their end, and an index it returns
 * must be a face the data has. */
#include "ui/look/fontface.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    unsigned char *d = malloc(size ? size : 1);   /* exactly size bytes */
    memcpy(d, data, size);
    int n = yc_font_face_count(d, size);
    if (n < 0 || n > YC_FONT_MAX_FACES) abort();
    static const char *const names[] = { "PingFangSC-Regular", "A", "MicrosoftYaHei" };
    for (int i = 0; i < 3; i++) {
        int f = yc_font_face_find(d, size, names[i]);
        if (f < -1 || f >= n || (f >= 0 && !yc_font_face_usable(d, size, f))) abort();
    }
    static const uint32_t cps[] = { 0x41, 0x4E2D, 0xD55C, 0xFFFF, 0x1F600, 0x20000, 0x10FFFF };
    for (int i = -1; i <= n; i++) {
        yc_font_face_usable(d, size, i);
        int upm, xh, ch;
        if (yc_font_face_heights(d, size, i, &upm, &xh, &ch) && upm <= 0) abort();
        for (int c = 0; c < (int)(sizeof cps / sizeof *cps); c++) yc_font_face_has_char(d, size, i, cps[c]);
        yc_face_info fi;   /* names NUL ended within their arrays, a face it reads a usable one */
        if (yc_font_face_info(d, size, i, &fi)) {
            if (!fi.family[0] || memchr(fi.family, 0, sizeof fi.family) == NULL || memchr(fi.style, 0, sizeof fi.style) == NULL) abort();
            if (!yc_font_face_usable(d, size, i)) abort();
        }
    }
    free(d);
    return 0;
}
