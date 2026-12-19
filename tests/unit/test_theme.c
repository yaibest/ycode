/* Themes: the derived colors match pixels measured in Winc's own screenshots
 * (research/winc-ref, 2x), and theme files parse. */
#include <cuikit/theme.h>
#include "ui/look/themefile.h"
int yc_themes_more(const yc_theme_tokens **out);   /* (ycode's: themes_builtin.c) */
#include "unit.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void palette_matches_winc_pixels(void) {
    yc_palette n, d;
    yc_palette_build(yc_theme_find("night"), &n);
    yc_palette_build(yc_theme_find("day"), &d);
    uint32_t card_n = yc_argb(n.editor_bg), card_d = yc_argb(d.editor_bg);
    CHECK(yc_argb(n.frame_bg) == 0xFF15171Cu);        /* tabs-dark.png (0, 0) */
    CHECK(card_n == 0xFF1B1E24u);                     /* (1200, 30) */
    CHECK(yc_argb(n.tab_fill) == 0xFF23314Au);        /* the current tab, (1000, 50) */
    CHECK(yc_over(card_n, n.current_line) == 0xFF22252Bu);   /* the caret's line, (1200, 100) */
    CHECK(yc_argb(d.frame_bg) == 0xFFE9EBEFu);        /* tabs-light.png (4, 4) */
    CHECK(card_d == 0xFFFBFBFCu);                     /* (300, 300) */
    CHECK(yc_argb(d.tab_fill) == 0xFFE6ECF8u);        /* (1000, 50) */
    CHECK(!d.dark && n.dark);
    CHECK(yc_argb(n.hover) >> 24 == 13);              /* 0.05 of 255, rounded half up */
}

static void blending(void) {
    CHECK(yc_over(0xFF000000u, yc_rgb_hex(0xFFFFFF)) == 0xFFFFFFFFu);
    CHECK(yc_over(0xFF123456u, yc_alpha(yc_rgb_hex(0xFFFFFF), 0)) == 0xFF123456u);
    /* Winc's div255: (x + 128 + ((x + 128) >> 8)) >> 8; half of 255 over black is 128 */
    CHECK((yc_over(0xFF000000u, yc_alpha(yc_rgb_hex(0xFF0000), 0.5f)) >> 16 & 0xff) == 128);
}

static void theme_files(void) {
    yc_theme_tokens t;
    char err[128];
    const char *ok = "{\"id\":\"mine\",\"name\":\"Mine\",\"base\":\"day\",\"accent\":\"#112233\","
                     "\"syntax\":{\"keyword\":\"#AA0000\"},\"git\":[\"#000001\",\"#000002\",\"#000003\",\"#00000480\"]}";
    CHECK(yc_theme_parse(ok, strlen(ok), &t, err, sizeof err));
    CHECK(!strcmp(t.id, "mine") && !strcmp(t.name, "Mine") && !t.dark);
    CHECK(yc_argb(t.accent) == 0xFF112233u);
    CHECK(yc_argb(t.syntax[YC_SC_KEYWORD]) == 0xFFAA0000u);
    CHECK(yc_argb(t.syntax[YC_SC_STRING]) == yc_argb(yc_theme_find("day")->syntax[YC_SC_STRING]));   /* from the base */
    CHECK(yc_argb(t.git[3]) == 0x80000004u);
    CHECK(yc_argb(t.card) == 0xFFFBFBFCu);
    int before = yc_theme_count();
    CHECK(yc_theme_add(&t) && yc_theme_find("mine") && yc_theme_count() == before + 1);

    /* Y1: a token kind's own color; the others share the theme's syntax colors */
    const char *toks = "{\"id\":\"tk\",\"syntax\":{\"property\":\"#00AA00\"},\"tokens\":{\"variable\":\"#0000AA\"}}";
    CHECK(yc_theme_parse(toks, strlen(toks), &t, err, sizeof err));
    yc_palette pal;
    yc_palette_build(&t, &pal);
    CHECK(yc_argb(pal.tok[11]) == 0xFF0000AAu);    /* variable: its own */
    CHECK(yc_argb(pal.tok[10]) == 0xFF00AA00u);    /* property: the syntax color */
    CHECK(yc_argb(pal.tok[13]) == 0xFF00AA00u);    /* attribute: shares property's */
    CHECK(yc_argb(pal.tok[19]) == yc_argb(pal.error) && yc_argb(pal.tok[20]) == yc_argb(pal.warning));

    const char *dark_default = "{\"id\":\"x\",\"dark\":true}";
    CHECK(yc_theme_parse(dark_default, strlen(dark_default), &t, err, sizeof err) && t.dark && !strcmp(t.name, "x"));
    CHECK(yc_argb(t.card) == 0xFF1B1E24u);

    const char *bad[] = { "", "[]", "{\"name\":\"no id\"}", "{\"id\":\"a\",\"accent\":\"red\"}", "{\"id\":\"a\",\"accent\":\"#12345\"}",
                          "{\"id\":\"a\",\"gutter\":[\"#000000\"]}", "{\"id\":\"a\",\"syntax\":{\"nope\":\"#000000\"}}",
                          "{\"id\":\"a\",\"base\":\"missing\"}", "{\"id\":\"a\",\"dark\":1}", "{\"id\":\"a\",\"git\":7}",
                          "{\"id\":\"a\",\"tokens\":{\"nope\":\"#000000\"}}", "{\"id\":\"a\",\"tokens\":[\"#000000\"]}" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err[0] = 0;
        CHECK(!yc_theme_parse(bad[i], strlen(bad[i]), &t, err, sizeof err));
        CHECK(err[0] != 0);
    }
}

/* WCAG contrast of two opaque colors */
static double lum1(float v) { return v <= 0.04045f ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }
static double lum(yc_color c) { return 0.2126 * lum1(c.r) + 0.7152 * lum1(c.g) + 0.0722 * lum1(c.b); }
static double contrast(yc_color a, yc_color b) {
    double x = lum(a), y = lum(b);
    return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05);
}

/* The built-in themes: Night and Day first and the defaults; the others distinct ids, named, each a whole palette
 * (no color left black by mistake), body text readable on the cards, white readable on the filled accent */
static void builtin_themes(void) {
    const yc_theme_tokens *more;
    int n = yc_themes_more(&more);
    CHECK(n == 20);
    CHECK(yc_theme_at(0) == yc_theme_default(true) && yc_theme_at(1) == yc_theme_default(false));
    int dark = 0;
    for (int i = 0; i < n; i++) {
        const yc_theme_tokens *t = &more[i];
        CHECK(t->id[0] && t->name[0]);
        CHECK(yc_theme_find(t->id) == t);
        for (int j = 0; j < i; j++) CHECK(strcmp(more[j].id, t->id) != 0);
        CHECK(strcmp(t->id, "night") && strcmp(t->id, "day"));
        dark += t->dark;
        double body = contrast(t->text, t->card), muted = contrast(t->text_muted, t->card), fill = contrast(yc_rgb_hex(0xFFFFFF), t->accent_fill);
        if (body < 4.0 || muted < 3.0 || fill < 3.0) fprintf(stderr, "theme %s: text %.2f muted %.2f on accent %.2f\n", t->id, body, muted, fill);
        CHECK(body >= 4.0 && muted >= 3.0 && fill >= 3.0);
        CHECK(t->dark ? lum(t->card) < 0.1 : lum(t->card) > 0.6);
        CHECK(yc_argb(t->frame) != yc_argb(t->text) && yc_argb(t->selection) != yc_argb(t->card));
        for (int k = 0; k < YC_SC_COUNT; k++) CHECK(t->syntax[k].a == 1.0f);
        for (int k = 0; k < 16; k++) CHECK(t->ansi[k].a == 1.0f);
        yc_palette p;
        yc_palette_build(t, &p);
        CHECK(p.dark == t->dark);
    }
    CHECK(dark == 12);   /* and 8 light */
}

void test_theme(void) {
    yc_themes_more_set(yc_themes_more);   /* (as ycode's start does: kithost.c) */
    builtin_themes();
    palette_matches_winc_pixels();
    blending();
    theme_files();
}
