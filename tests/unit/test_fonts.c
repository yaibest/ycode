#include "os/sysfont.h"
#include "ui/look/fontface.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

/* ---- synthetic fonts: just a table directory, a 'name' table with one
 * PostScript name and empty outline tables ---- */

typedef struct { unsigned char b[4096]; size_t n; } fbuf;

static void be16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static void be32(unsigned char *p, size_t v) { be16(p, (unsigned)(v >> 16)); be16(p + 2, (unsigned)v); }

/* one face at b->n: outlines "glyf" (TrueType), "CFF " or "hvgl" (Apple's,
 * which CUI cannot draw); the name in UTF-16BE (Windows) or bytes (Mac) */
static size_t add_face(fbuf *b, const char *outlines, const char *psname, int mac) {
    size_t at = b->n, ntables = !strcmp(outlines, "glyf") ? 4 : 3;
    unsigned char *dir = b->b + at;
    be32(dir, 0x00010000);
    be16(dir + 4, (unsigned)ntables);
    size_t data = at + 12 + ntables * 16;
    const char *tags[4] = { "name", "cmap", outlines, "loca" };
    size_t len = strlen(psname), slen = mac ? len : len * 2;
    for (size_t t = 0; t < ntables; t++) {
        unsigned char *rec = dir + 12 + t * 16;
        memcpy(rec, tags[t], 4);
        size_t tlen = t == 0 ? 6 + 12 + slen : 4;
        be32(rec + 8, data);
        be32(rec + 12, tlen);
        if (t == 0) {
            unsigned char *nt = b->b + data;
            be16(nt, 0); be16(nt + 2, 1); be16(nt + 4, 18);
            unsigned char *r = nt + 6;
            be16(r, mac ? 1 : 3); be16(r + 2, mac ? 0 : 1); be16(r + 4, mac ? 0 : 0x409); be16(r + 6, 6);
            be16(r + 8, (unsigned)slen); be16(r + 10, 0);
            for (size_t i = 0; i < len; i++) {
                if (mac) nt[18 + i] = (unsigned char)psname[i];
                else { nt[18 + i * 2] = 0; nt[18 + i * 2 + 1] = (unsigned char)psname[i]; }
            }
        }
        data += tlen;
    }
    b->n = data;
    return at;
}

/* a collection of the faces add_face writes after the header */
static void collection(fbuf *b, int nfaces, const char *const *outlines, const char *const *names) {
    memset(b, 0, sizeof *b);
    memcpy(b->b, "ttcf", 4);
    be32(b->b + 4, 0x00010000);
    be32(b->b + 8, (size_t)nfaces);
    b->n = 12 + (size_t)nfaces * 4;
    for (int i = 0; i < nfaces; i++) be32(b->b + 12 + i * 4, add_face(b, outlines[i], names[i], i & 1));
}

void test_fonts(void) {
    printf("fonts: faces by PostScript name, Chinese variants by language\n");
    fbuf one = { .n = 0 };
    add_face(&one, "glyf", "NotoSansCJKsc-Regular", 0);
    CHECK(yc_font_face_count(one.b, one.n) == 1);
    CHECK(yc_font_face_find(one.b, one.n, "NotoSansCJKsc-Regular") == 0);
    CHECK(yc_font_face_find(one.b, one.n, "notosanscjksc-regular") == 0);   /* any case */
    CHECK(yc_font_face_find(one.b, one.n, "NotoSansCJKsc-Medium") == -1);
    CHECK(yc_font_face_find(one.b, one.n, "NotoSansCJKsc") == -1);
    CHECK(yc_font_face_find(one.b, one.n, "") == -1);

    static const char *const outl[4] = { "hvgl", "CFF ", "glyf", "CFF " };
    static const char *const names[4] = { "PingFangSC-Medium", "PingFangSC-Medium", "PingFangSC-Regular", "PingFangTC-Regular" };
    fbuf ttc;
    collection(&ttc, 4, outl, names);
    CHECK(yc_font_face_count(ttc.b, ttc.n) == 4);
    CHECK(yc_font_face_find(ttc.b, ttc.n, "PingFangSC-Medium") == 1);      /* face 0 has outlines CUI cannot draw */
    CHECK(yc_font_face_find(ttc.b, ttc.n, "PingFangSC-Regular") == 2);
    CHECK(yc_font_face_find(ttc.b, ttc.n, "PingFangTC-Regular") == 3);     /* a Mac-platform (one byte) name */
    CHECK(!yc_font_face_usable(ttc.b, ttc.n, 0) && yc_font_face_usable(ttc.b, ttc.n, 2) && !yc_font_face_usable(ttc.b, ttc.n, 4));

    /* damaged files find nothing, and read nothing outside the data */
    for (size_t cut = 0; cut < ttc.n; cut += 7) CHECK(yc_font_face_find(ttc.b, cut, "PingFangTC-Regular") == -1);
    fbuf bad = ttc;
    be32(bad.b + 8, 100000);   /* too many faces */
    CHECK(yc_font_face_count(bad.b, bad.n) == 0);
    bad = ttc;
    be32(bad.b + 12, bad.n);   /* a face past the end */
    CHECK(yc_font_face_find(bad.b, bad.n, "PingFangSC-Medium") == 1 && !yc_font_face_usable(bad.b, bad.n, 0));
    CHECK(yc_font_face_count((const unsigned char *)"not a font at all", 17) == 0);

    /* character maps: the fuzz seed has a format 4 segment U+4E00-4E2F and
     * format 12 groups U+1F600-1F64F and U+20000-2000F */
    FILE *f = fopen(YCODE_SOURCE_DIR "/tests/fuzz/corpus/fontface/seed-cmap", "rb");
    CHECK(f != NULL);
    if (f) {
        unsigned char cm[1024];
        size_t n = fread(cm, 1, sizeof cm, f);
        fclose(f);
        CHECK(yc_font_face_usable(cm, n, 0));
        CHECK(yc_font_face_has_char(cm, n, 0, 0x4E00) && yc_font_face_has_char(cm, n, 0, 0x4E2D) && !yc_font_face_has_char(cm, n, 0, 0x4E30));
        CHECK(!yc_font_face_has_char(cm, n, 0, 'A') && !yc_font_face_has_char(cm, n, 0, 0x4DFF));
        CHECK(yc_font_face_has_char(cm, n, 0, 0x1F600) && yc_font_face_has_char(cm, n, 0, 0x2000F) && !yc_font_face_has_char(cm, n, 0, 0x1F650));
        CHECK(!yc_font_face_has_char(cm, n, 1, 0x4E00) && !yc_font_face_has_char(cm, n, -1, 0x4E00));
        for (size_t cut = 0; cut < n; cut++) yc_font_face_has_char(cm, cut, 0, 0x2000F);   /* cut short: no reads past the end (ASan) */
    }

    /* a face's family, style and pitch: none without a family name (the synthetic faces have only the
     * PostScript one); a system font's where there is one (macOS: Menlo is monospaced, Helvetica is not) */
    yc_face_info fi;
    CHECK(!yc_font_face_info(one.b, one.n, 0, &fi) && !yc_font_face_info(ttc.b, ttc.n, 9, &fi));
    for (size_t cut = 0; cut < ttc.n; cut += 5) yc_font_face_info(ttc.b, cut, 2, &fi);   /* cut short: no reads past the end (ASan) */
    static const struct { const char *path, *family; int mono; } sys[] = {
        { "/System/Library/Fonts/Menlo.ttc", "Menlo", 1 }, { "/System/Library/Fonts/Helvetica.ttc", "Helvetica", 0 } };
    for (int k = 0; k < 2; k++) {
        FILE *sf = fopen(sys[k].path, "rb");
        if (!sf) continue;
        fseek(sf, 0, SEEK_END);
        long len = ftell(sf);
        fseek(sf, 0, SEEK_SET);
        unsigned char *d = len > 0 && len < (64L << 20) ? malloc((size_t)len) : NULL;
        size_t got = d ? fread(d, 1, (size_t)len, sf) : 0;
        fclose(sf);
        if (!d) continue;
        CHECK(yc_font_face_info(d, got, 0, &fi) && !strcmp(fi.family, sys[k].family) && fi.mono == sys[k].mono && fi.weight >= 100 && fi.weight <= 900);
        free(d);
    }

    /* the variant for the user's language */
    CHECK(yc_sysfont_variant("zh-Hans-CN") == YC_ZH_SC && yc_sysfont_variant("zh-CN") == YC_ZH_SC && yc_sysfont_variant("zh_SG.UTF-8") == YC_ZH_SC);
    CHECK(yc_sysfont_variant("zh-Hant-TW") == YC_ZH_TC && yc_sysfont_variant("zh-TW") == YC_ZH_TC && yc_sysfont_variant("zh_TW.UTF-8") == YC_ZH_TC);
    CHECK(yc_sysfont_variant("zh-MO") == YC_ZH_TC && yc_sysfont_variant("zh-Hant") == YC_ZH_TC);
    CHECK(yc_sysfont_variant("zh-HK") == YC_ZH_HK && yc_sysfont_variant("zh-Hant-HK") == YC_ZH_HK && yc_sysfont_variant("zh_HK") == YC_ZH_HK);
    CHECK(yc_sysfont_variant("en-US") == YC_ZH_SC && yc_sysfont_variant("zhx") == YC_ZH_SC && yc_sysfont_variant("") == YC_ZH_SC &&
          yc_sysfont_variant(NULL) == YC_ZH_SC && yc_sysfont_variant("C") == YC_ZH_SC);
}
