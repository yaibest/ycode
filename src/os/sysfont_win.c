/* yc_sysfont_chinese on Windows: the fonts every Windows 10 and later has,
 * in the Windows font folder. Microsoft YaHei and JhengHei have no medium
 * weight, so both weights get the regular face. */
#include "os/sysfont.h"
#include "base/util.h"   /* yc_snprintf */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

typedef struct { const char *file, *psname; } candidate;

static const candidate CANDIDATES[3][4] = {
    [YC_ZH_SC] = { { "msyh.ttc", "MicrosoftYaHei" }, { "simsun.ttc", "SimSun" }, { NULL, NULL } },
    [YC_ZH_TC] = { { "msjh.ttc", "MicrosoftJhengHei" }, { "mingliu.ttc", "MingLiU" }, { NULL, NULL } },
    [YC_ZH_HK] = { { "msjh.ttc", "MicrosoftJhengHei" }, { "mingliu.ttc", "MingLiU_HKSCS" }, { NULL, NULL } },
};

static int user_variant(void) {
    wchar_t w[LOCALE_NAME_MAX_LENGTH];
    char tag[LOCALE_NAME_MAX_LENGTH];
    if (!GetUserDefaultLocaleName(w, LOCALE_NAME_MAX_LENGTH)) return YC_ZH_SC;
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, tag, sizeof tag, NULL, NULL)) return YC_ZH_SC;
    return yc_sysfont_variant(tag);
}

int yc_sysfont_chinese(int medium, yc_sysfont *out, int max) {
    (void)medium;
    wchar_t wdir[MAX_PATH];
    char dir[MAX_PATH * 3];
    UINT len = GetWindowsDirectoryW(wdir, MAX_PATH);
    if (!len || len >= MAX_PATH || !WideCharToMultiByte(CP_UTF8, 0, wdir, -1, dir, sizeof dir, NULL, NULL)) return 0;
    int v = user_variant(), n = 0;
    const candidate *lists[2] = { CANDIDATES[v], v != YC_ZH_SC ? CANDIDATES[YC_ZH_SC] : NULL };
    for (int l = 0; l < 2 && lists[l]; l++)
        for (int i = 0; lists[l][i].file && n < max; i++) {
            yc_sysfont *f = &out[n];
            yc_snprintf(f->path, sizeof f->path, "%s\\Fonts\\%s", dir, lists[l][i].file);
            wchar_t wpath[MAX_PATH * 2];
            if (!MultiByteToWideChar(CP_UTF8, 0, f->path, -1, wpath, MAX_PATH * 2) ||
                GetFileAttributesW(wpath) == INVALID_FILE_ATTRIBUTES) continue;
            yc_snprintf(f->psname, sizeof f->psname, "%s", lists[l][i].psname);
            f->face = -1;
            n++;
        }
    return n;
}

/* Fonts every Windows 10 and later has, by the scripts they cover, roughly
 * DirectWrite's own fallback order. DirectWrite's IDWriteFontFallback would
 * pick for us, but its headers are C++ only; ui/look/fonts.c checks which of these
 * has the character. Face 0 of each file covers what the others do. */
static const char *const FOR_CHAR[] = {
    "segoeui.ttf",    /* Latin, Greek, Cyrillic, Arabic, Hebrew, Georgian, Armenian */
    "seguisym.ttf",   /* symbols, arrows, math, box drawing, Braille */
    "msyh.ttc",       /* Chinese */
    "YuGothR.ttc",    /* Japanese */
    "malgun.ttf",     /* Korean */
    "Nirmala.ttf",    /* Indic scripts */
    "LeelawUI.ttf",   /* Thai, Lao, Khmer, Buginese */
    "ebrima.ttf",     /* N'Ko, Ethiopic, Tifinagh, Vai, Osmanya */
    "gadugi.ttf",     /* Cherokee, Unified Canadian Aboriginal Syllabics */
    "mmrtext.ttf",    /* Myanmar */
    "himalaya.ttf",   /* Tibetan */
    "monbaiti.ttf",   /* Mongolian */
    "javatext.ttf",   /* Javanese */
    "seguihis.ttf",   /* historic scripts */
    "cambria.ttc",    /* math */
    "seguiemj.ttf",   /* emoji, drawn in one color */
    "simsun.ttc",     /* CJK Extension B and rarer Han */
    NULL,
};

int yc_sysfont_for_char(uint32_t cp, yc_sysfont *out, int max) {
    (void)cp;
    wchar_t wdir[MAX_PATH];
    char dir[MAX_PATH * 3];
    UINT len = GetWindowsDirectoryW(wdir, MAX_PATH);
    if (!len || len >= MAX_PATH || !WideCharToMultiByte(CP_UTF8, 0, wdir, -1, dir, sizeof dir, NULL, NULL)) return 0;
    int n = 0;
    for (int i = 0; FOR_CHAR[i] && n < max; i++) {
        yc_sysfont *f = &out[n];
        yc_snprintf(f->path, sizeof f->path, "%s\\Fonts\\%s", dir, FOR_CHAR[i]);
        f->psname[0] = 0;
        f->face = 0;
        n++;   /* missing files fail to map, and are skipped there */
    }
    return n;
}

/* ---- the interface and code fonts ---- */

int yc_sysfont_interface(int mono, yc_sysfont *out, int max) {
    static const char *const ui[] = { "segoeui.ttf", NULL }, *const code[] = { "CascadiaMono.ttf", "consola.ttf", NULL };
    wchar_t wdir[MAX_PATH];
    char dir[MAX_PATH * 3];
    UINT len = GetWindowsDirectoryW(wdir, MAX_PATH);
    if (!len || len >= MAX_PATH || !WideCharToMultiByte(CP_UTF8, 0, wdir, -1, dir, sizeof dir, NULL, NULL)) return 0;
    int n = 0;
    for (const char *const *f = mono ? code : ui; *f && n < max; f++) {
        yc_snprintf(out[n].path, sizeof out[n].path, "%s\\Fonts\\%s", dir, *f);
        wchar_t wpath[MAX_PATH * 2];
        if (!MultiByteToWideChar(CP_UTF8, 0, out[n].path, -1, wpath, MAX_PATH * 2) || GetFileAttributesW(wpath) == INVALID_FILE_ATTRIBUTES) continue;
        out[n].psname[0] = 0;
        out[n].face = 0;
        n++;
    }
    return n;
}
