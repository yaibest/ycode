/* yc_os_language on macOS: the first of the user's preferred languages. */
#include "os/locale.h"
#include <CoreFoundation/CoreFoundation.h>

void yc_os_language(char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    if (langs && CFArrayGetCount(langs) > 0) {
        CFStringRef s = CFArrayGetValueAtIndex(langs, 0);
        if (!s || !CFStringGetCString(s, out, (CFIndex)cap, kCFStringEncodingUTF8)) out[0] = 0;
    }
    if (langs) CFRelease(langs);
}
