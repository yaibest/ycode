/* media/unxz.c: .xz streams made by xz 5.4.6 (-9e; --x86 and --arm64 with preset 9e) of 9600 bytes, unpacked; cut, a
 * byte changed, a limit below its size, junk after it and two streams one after another. */
#include "unit.h"
#include "media/unxz.h"
#include <stdlib.h>
#include <string.h>

static const unsigned char XZ_PLAIN[] = {253,55,122,88,90,0,0,4,230,214,180,70,2,0,33,1,28,0,0,0,16,207,88,204,224,37,127,0,69,93,0,60,152,202,68,7,119,169,6,25,219,51,167,159,20,63,116,74,127,155,5,244,197,113,199,75,242,198,138,4,94,184,122,123,36,138,192,122,237,229,32,166,249,247,186,17,167,254,236,94,75,136,28,106,232,47,147,5,249,79,195,93,105,136,116,150,117,18,34,0,0,0,0,0,116,116,193,145,97,139,50,238,0,1,97,128,75,0,0,0,140,103,14,253,177,196,103,251,2,0,0,0,0,4,89,90};
static const unsigned char XZ_X86[] = {253,55,122,88,90,0,0,4,230,214,180,70,2,1,4,0,33,1,28,0,135,110,218,229,224,37,127,0,69,93,0,60,152,202,68,7,119,169,6,25,219,51,167,159,20,63,116,74,127,155,5,244,197,113,199,75,242,198,138,4,94,184,122,123,36,138,192,122,237,229,32,166,249,247,186,17,167,254,236,94,75,136,28,106,232,47,147,5,249,79,195,93,105,136,116,150,117,18,34,0,0,0,0,0,116,116,193,145,97,139,50,238,0,1,97,128,75,0,0,0,140,103,14,253,177,196,103,251,2,0,0,0,0,4,89,90};
static const unsigned char XZ_ARM64[] = {253,55,122,88,90,0,0,4,230,214,180,70,2,1,10,0,33,1,28,0,247,15,208,223,224,37,127,0,69,93,0,60,152,202,68,7,119,169,6,25,219,51,167,159,20,63,116,74,127,155,5,244,197,113,199,75,242,198,138,4,94,184,122,123,36,138,192,122,237,229,32,166,249,247,186,17,167,254,236,94,75,136,28,106,232,47,147,5,249,79,195,93,105,136,116,150,117,18,34,0,0,0,0,0,116,116,193,145,97,139,50,238,0,1,97,128,75,0,0,0,140,103,14,253,177,196,103,251,2,0,0,0,0,4,89,90};

static bool unpacks_to_sample(const unsigned char *x, size_t n) {
    char *out = NULL;
    size_t got = 0;
    const char *why = NULL;
    bool ok = yc_unxz(x, n, 1 << 20, &out, &got, &why) && got == 9600 && !why && !memcmp(out, "ycoded host build \x7f" "ELF", 22) && out[got] == 0;
    free(out);
    return ok;
}

void test_unxz(void) {
    CHECK(unpacks_to_sample(XZ_PLAIN, sizeof XZ_PLAIN));
    CHECK(unpacks_to_sample(XZ_X86, sizeof XZ_X86));
    CHECK(unpacks_to_sample(XZ_ARM64, sizeof XZ_ARM64));
    char *out = NULL;
    size_t got = 0;
    const char *why = NULL;
    CHECK(!yc_unxz(XZ_PLAIN, sizeof XZ_PLAIN - 1, 1 << 20, &out, &got, &why) && !out && why);   /* cut */
    unsigned char bad[sizeof XZ_X86];
    memcpy(bad, XZ_X86, sizeof bad);
    bad[40] ^= 0x10;   /* a byte of the compressed data: the check fails */
    CHECK(!yc_unxz(bad, sizeof bad, 1 << 20, &out, &got, &why) && !out && why);
    CHECK(!yc_unxz(XZ_PLAIN, sizeof XZ_PLAIN, 9599, &out, &got, &why) && !out && why && strstr(why, "larger"));   /* the limit */
    CHECK(yc_unxz(XZ_PLAIN, sizeof XZ_PLAIN, 9600, &out, &got, &why) && got == 9600);   /* exactly at it */
    free(out);
    unsigned char two[sizeof XZ_PLAIN * 2 + 4], junk[sizeof XZ_PLAIN + 3];
    memcpy(two, XZ_PLAIN, sizeof XZ_PLAIN);
    memset(two + sizeof XZ_PLAIN, 0, 4);   /* stream padding */
    memcpy(two + sizeof XZ_PLAIN + 4, XZ_ARM64, sizeof XZ_ARM64);
    CHECK(yc_unxz(two, sizeof two, 1 << 20, &out, &got, &why) && got == 19200);
    free(out);
    memcpy(junk, XZ_PLAIN, sizeof XZ_PLAIN);
    memcpy(junk + sizeof XZ_PLAIN, "abc", 3);
    CHECK(!yc_unxz(junk, sizeof junk, 1 << 20, &out, &got, &why) && !out);
    CHECK(!yc_unxz("", 0, 100, &out, &got, &why) && !yc_unxz("hello", 5, 100, &out, &got, &why));
}
