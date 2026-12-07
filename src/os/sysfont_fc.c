/* The system fonts on Linux and the BSDs, from fontconfig's own ranking
 * (fc-match -s). The Chinese font keeps only fonts that cover the language,
 * then tries the usual paths of Noto Sans CJK and WenQuanYi when fontconfig
 * is not installed; a font for another character asks for its charset. */
#include "os/sysfont.h"
#include "base/util.h"   /* yc_snprintf */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *const LANGS[3] = { [YC_ZH_SC] = "zh-cn", [YC_ZH_TC] = "zh-tw", [YC_ZH_HK] = "zh-hk" };
static const char *const NOTO[3] = { [YC_ZH_SC] = "sc", [YC_ZH_TC] = "tc", [YC_ZH_HK] = "hk" };

static int user_variant(void) {
    const char *vars[3] = { "LC_ALL", "LC_CTYPE", "LANG" };
    for (int i = 0; i < 3; i++) {
        const char *v = getenv(vars[i]);
        if (v && *v) return yc_sysfont_variant(v);
    }
    return YC_ZH_SC;
}

/* whether lang (fontconfig's "aa|af|...|zh-cn|...") lists want */
static int covers(const char *langs, const char *want) {
    size_t n = strlen(want);
    for (const char *p = langs; (p = strstr(p, want)); p += n)
        if ((p == langs || p[-1] == '|') && (p[n] == '|' || p[n] == 0 || p[n] == '\n')) return 1;
    return 0;
}

/* fc-match's ranking for a pattern: file, face index, PostScript name and
 * languages of each font. want_lang keeps only fonts that cover it. */
static int fc_match(const char *pattern, const char *want_lang, yc_sysfont *out, int max) {
    char cmd[256];
    yc_snprintf(cmd, sizeof cmd, "fc-match -s -f '%%{file}\\t%%{index}\\t%%{postscriptname}\\t%%{lang}\\n' '%s' 2>/dev/null", pattern);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    int n = 0, seen = 0;
    static char line[1 << 16];
    while (n < max && seen < 64 && fgets(line, sizeof line, p)) {
        seen++;
        size_t len = strlen(line);
        if (len && line[len - 1] != '\n') {   /* longer than the buffer: drop the rest */
            int c;
            while ((c = fgetc(p)) != EOF && c != '\n') {}
        }
        char *file = line, *index = strchr(file, '\t'), *ps = index ? strchr(index + 1, '\t') : NULL, *langs = ps ? strchr(ps + 1, '\t') : NULL;
        if (!langs) continue;
        *index++ = 0; *ps++ = 0; *langs++ = 0;
        if ((want_lang && !covers(langs, want_lang)) || strlen(file) >= sizeof out->path) continue;
        yc_sysfont *f = &out[n++];
        yc_snprintf(f->path, sizeof f->path, "%s", file);
        yc_snprintf(f->psname, sizeof f->psname, "%s", ps);
        f->face = atoi(index);
    }
    pclose(p);
    return n;
}

static int from_fontconfig(int v, int medium, yc_sysfont *out, int max) {
    char pattern[96];
    yc_snprintf(pattern, sizeof pattern, "sans-serif:lang=%s:weight=%s", LANGS[v], medium ? "medium" : "regular");
    return fc_match(pattern, LANGS[v], out, max);
}

static int from_known_paths(int v, int medium, yc_sysfont *out, int max) {
    static const char *const dirs[] = { "/usr/share/fonts/opentype/noto", "/usr/share/fonts/noto-cjk",
                                        "/usr/share/fonts/google-noto-cjk", "/usr/share/fonts/OTF", NULL };
    int n = 0;
    for (int i = 0; dirs[i] && n < max; i++) {
        yc_sysfont *f = &out[n];
        yc_snprintf(f->path, sizeof f->path, "%s/NotoSansCJK-%s.ttc", dirs[i], medium ? "Medium" : "Regular");
        if (access(f->path, R_OK)) continue;
        yc_snprintf(f->psname, sizeof f->psname, "NotoSansCJK%s-%s", NOTO[v], medium ? "Medium" : "Regular");
        f->face = -1;
        n++;
    }
    static const char *const wqy[] = { "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc", "/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc", NULL };
    for (int i = 0; wqy[i] && n < max; i++) {
        if (access(wqy[i], R_OK)) continue;
        yc_sysfont *f = &out[n++];
        yc_snprintf(f->path, sizeof f->path, "%s", wqy[i]);
        f->psname[0] = 0;
        f->face = 0;
    }
    return n;
}

int yc_sysfont_chinese(int medium, yc_sysfont *out, int max) {
    int v = user_variant();
    int n = from_fontconfig(v, medium, out, max);
    return n + from_known_paths(v, medium, out + n, max - n);
}

int yc_sysfont_for_char(uint32_t cp, yc_sysfont *out, int max) {
    /* the fonts that have it come first; ui/look/fonts.c checks each */
    char pattern[64];
    yc_snprintf(pattern, sizeof pattern, "sans-serif:charset=%x", (unsigned)cp);
    return fc_match(pattern, NULL, out, max);
}

/* ---- the interface and code fonts ---- */

int yc_sysfont_interface(int mono, yc_sysfont *out, int max) {
    return fc_match(mono ? "monospace" : "sans", NULL, out, max < 2 ? max : 2);
}
