/* The system's fonts for CUI's fallback (ui/look/fonts.c): the Chinese font set up
 * at start, and a font for any other character when it first turns up.
 * sysfont_mac.c asks CoreText (its fallback for a string, then the cascade
 * list), sysfont_win.c looks in the Windows font folder, sysfont_fc.c asks
 * fontconfig (fc-match) and then known paths. A font file is mapped into
 * memory with filemap.h.
 *
 * The variant follows the user's language (yb_sysfont_variant, in
 * sysfont_lang.c): Traditional Chinese for zh-Hant, zh-TW and zh-MO, Hong Kong
 * for zh-HK, Simplified otherwise. */
#ifndef YB_SYSFONT_H
#define YB_SYSFONT_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char path[1024];   /* UTF-8 */
    char psname[128];  /* the face's PostScript name; "" to use `face` */
    int face;          /* index in a collection when psname is ""; -1 = unknown */
} yb_sysfont;

#define YB_SYSFONT_MAX 8

enum { YB_ZH_SC, YB_ZH_TC, YB_ZH_HK };
/* The variant for a language tag: "zh-Hant-TW", "zh_HK.UTF-8", "en-US"... */
int yb_sysfont_variant(const char *lang);

/* Chinese fonts installed here, best first, in a regular weight (medium 0) or
 * a medium one (medium 1). Returns how many were written to out. UI thread. */
int yb_sysfont_chinese(int medium, yb_sysfont *out, int max);

/* The interface font (mono 0) or the code font (mono 1), best first, as Winc
 * picks them (https://github.com/DEEIX-AI/Winc, crates/winc-render/src/text/font.rs,
 * Apache-2.0): macOS SF Pro / JetBrains Mono, SF Mono, Menlo; Windows Segoe UI /
 * Cascadia Mono, Consolas; Linux fontconfig's sans / monospace. UI thread. */
int yb_sysfont_interface(int mono, yb_sysfont *out, int max);

/* Fonts that may have the character cp, best first; the caller checks which
 * one really has it (ui/look/fontface.c). Returns how many were written. UI thread. */
int yb_sysfont_for_char(uint32_t cp, yb_sysfont *out, int max);

#endif
