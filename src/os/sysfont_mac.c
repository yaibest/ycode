/* yc_sysfont_chinese on macOS: CoreText says where each candidate face lives.
 *
 * PingFang comes first, but only the downloadable PingFang.ttc (CFF
 * outlines) can be drawn; the PingFang UI collection CoreText often answers
 * with uses Apple's private outline format, and ui/look/fontface.c skips it.
 * Hiragino Sans GB and STHeiti ship in /System/Library/Fonts on every Mac. */
#include "os/sysfont.h"
#include "base/util.h"
#include <CoreText/CoreText.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

/* PostScript names, best first, per variant and weight */
static const char *const CANDIDATES[3][2][4] = {
    [YC_ZH_SC] = { { "PingFangSC-Regular", "HiraginoSansGB-W3", "STHeitiSC-Light", NULL },
                   { "PingFangSC-Medium", "HiraginoSansGB-W6", "STHeitiSC-Medium", NULL } },
    [YC_ZH_TC] = { { "PingFangTC-Regular", "STHeitiTC-Light", NULL },
                   { "PingFangTC-Medium", "STHeitiTC-Medium", NULL } },
    [YC_ZH_HK] = { { "PingFangHK-Regular", "PingFangTC-Regular", "STHeitiTC-Light", NULL },
                   { "PingFangHK-Medium", "PingFangTC-Medium", "STHeitiTC-Medium", NULL } },
};

static bool cfstr(CFStringRef s, char *out, size_t cap) {
    return s && CFStringGetCString(s, out, (CFIndex)cap, kCFStringEncodingUTF8);
}

/* the user's first language, "zh-Hans-CN" say */
static int user_variant(void) {
    int v = YC_ZH_SC;
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    char tag[64];
    if (langs && CFArrayGetCount(langs) > 0 && cfstr(CFArrayGetValueAtIndex(langs, 0), tag, sizeof tag))
        v = yc_sysfont_variant(tag);
    if (langs) CFRelease(langs);
    return v;
}

/* the file and PostScript name of a font */
static bool describe(CTFontRef font, yc_sysfont *out) {
    bool ok = false;
    CFStringRef ps = CTFontCopyPostScriptName(font);
    CFURLRef url = CTFontCopyAttribute(font, kCTFontURLAttribute);
    if (cfstr(ps, out->psname, sizeof out->psname) && url &&
        CFURLGetFileSystemRepresentation(url, true, (UInt8 *)out->path, sizeof out->path)) {
        out->face = -1;
        ok = true;
    }
    if (ps) CFRelease(ps);
    if (url) CFRelease(url);
    return ok;
}

/* where the face with that PostScript name lives; false when CoreText would
 * substitute another font for it */
static bool locate(const char *psname, yc_sysfont *out) {
    CFStringRef name = CFStringCreateWithCString(NULL, psname, kCFStringEncodingUTF8);
    if (!name) return false;
    CTFontRef font = CTFontCreateWithName(name, 12, NULL);
    CFRelease(name);
    if (!font) return false;
    bool ok = describe(font, out) && !strcmp(out->psname, psname);
    CFRelease(font);
    return ok;
}

int yc_sysfont_chinese(int medium, yc_sysfont *out, int max) {
    int v = user_variant(), n = 0;
    /* the user's variant first, then Simplified Chinese as a backstop */
    const char *const *lists[2] = { CANDIDATES[v][medium != 0], v != YC_ZH_SC ? CANDIDATES[YC_ZH_SC][medium != 0] : NULL };
    for (int l = 0; l < 2 && lists[l]; l++)
        for (int i = 0; lists[l][i] && n < max; i++)
            if (locate(lists[l][i], &out[n])) n++;
    return n;
}

/* whether the font maps every UTF-16 unit of the character to a glyph */
static bool covers(CTFontRef font, const UniChar *u, CFIndex n) {
    CGGlyph g[2] = { 0, 0 };
    return CTFontGetGlyphsForCharacters(font, u, g, n) && g[0];
}

static int add_unique(CTFontRef font, yc_sysfont *out, int n) {
    if (!describe(font, &out[n])) return n;
    for (int i = 0; i < n; i++)
        if (!strcmp(out[i].path, out[n].path) && !strcmp(out[i].psname, out[n].psname)) return n;
    return n + 1;
}

int yc_sysfont_for_char(uint32_t cp, yc_sysfont *out, int max) {
    UniChar u[2];
    CFIndex len = 1;
    if (cp > 0xFFFF) { cp -= 0x10000; u[0] = (UniChar)(0xD800 + (cp >> 10)); u[1] = (UniChar)(0xDC00 + (cp & 0x3FF)); len = 2; }
    else u[0] = (UniChar)cp;
    CFStringRef s = CFStringCreateWithCharacters(NULL, u, len);
    CTFontRef base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 13, NULL);
    int n = 0;
    if (s && base) {
        /* what CoreText itself would draw it with */
        CTFontRef f = CTFontCreateForString(base, s, CFRangeMake(0, len));
        if (f) {
            if (covers(f, u, len) && n < max) n = add_unique(f, out, n);
            CFRelease(f);
        }
        /* then the rest of the cascade list: CoreText's choice is often a
         * system UI font whose outlines CUI cannot draw */
        CFArrayRef list = CTFontCopyDefaultCascadeListForLanguages(base, NULL);
        for (CFIndex i = 0; list && i < CFArrayGetCount(list) && n < max; i++) {
            CTFontRef c = CTFontCreateWithFontDescriptor(CFArrayGetValueAtIndex(list, i), 13, NULL);
            if (!c) continue;
            if (covers(c, u, len)) n = add_unique(c, out, n);
            CFRelease(c);
        }
        if (list) CFRelease(list);
    }
    if (s) CFRelease(s);
    if (base) CFRelease(base);
    return n;
}

/* ---- the interface and code fonts ---- */

static int add_existing(const char *path, yc_sysfont *out, int n, int max) {
    if (n >= max || access(path, R_OK) != 0) return n;
    yc_snprintf(out[n].path, sizeof out[n].path, "%s", path);
    out[n].psname[0] = 0;
    out[n].face = 0;
    return n + 1;
}

int yc_sysfont_interface(int mono, yc_sysfont *out, int max) {
    int n = 0;
    if (mono) {
        const char *home = yc_home_dir();
        char p[1024];
        static const char *const user[] = { "JetBrainsMono-Regular.ttf", "JetBrainsMono[wght].ttf" };
        for (int i = 0; i < 2; i++) {
            if (home) { yc_snprintf(p, sizeof p, "%s/Library/Fonts/%s", home, user[i]); n = add_existing(p, out, n, max); }
            yc_snprintf(p, sizeof p, "/Library/Fonts/%s", user[i]);
            n = add_existing(p, out, n, max);
        }
        n = add_existing("/System/Library/Fonts/SFNSMono.ttf", out, n, max);
        n = add_existing("/System/Library/Fonts/Menlo.ttc", out, n, max);
        n = add_existing("/System/Library/Fonts/Monaco.ttf", out, n, max);
    } else {
        n = add_existing("/System/Library/Fonts/SFNS.ttf", out, n, max);
        n = add_existing("/System/Library/Fonts/Helvetica.ttc", out, n, max);
    }
    return n;
}
