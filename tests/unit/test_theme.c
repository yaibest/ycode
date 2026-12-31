/* Themes: the derived colors match pixels measured in Winc's own screenshots
 * (research/winc-ref, 2x), and theme files parse. */
#include <ykit/theme.h>
#include "ui/look/themefile.h"
int yc_themes_more(const kit_theme_tokens **out);   /* (ycode's: themes_builtin.c) */
#include "unit.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void palette_matches_winc_pixels(void) {
    kit_palette n, d;
    kit_palette_build(kit_theme_find("night"), &n);
    kit_palette_build(kit_theme_find("day"), &d);
    uint32_t card_n = kit_argb(n.editor_bg), card_d = kit_argb(d.editor_bg);
    CHECK(kit_argb(n.frame_bg) == 0xFF15171Cu);        /* tabs-dark.png (0, 0) */
    CHECK(card_n == 0xFF1B1E24u);                     /* (1200, 30) */
    CHECK(kit_argb(n.tab_fill) == 0xFF23314Au);        /* the current tab, (1000, 50) */
    CHECK(kit_argb_over(card_n, n.current_line) == 0xFF22252Bu);   /* the caret's line, (1200, 100) */
    CHECK(kit_argb(d.frame_bg) == 0xFFE9EBEFu);        /* tabs-light.png (4, 4) */
    CHECK(card_d == 0xFFFBFBFCu);                     /* (300, 300) */
    CHECK(kit_argb(d.tab_fill) == 0xFFE6ECF8u);        /* (1000, 50) */
    CHECK(!d.dark && n.dark);
    CHECK(kit_argb(n.hover) >> 24 == 13);              /* 0.05 of 255, rounded half up */
}

static void blending(void) {
    CHECK(kit_argb_over(0xFF000000u, kit_rgb_hex(0xFFFFFF)) == 0xFFFFFFFFu);
    CHECK(kit_argb_over(0xFF123456u, kit_alpha(kit_rgb_hex(0xFFFFFF), 0)) == 0xFF123456u);
    /* Winc's div255: (x + 128 + ((x + 128) >> 8)) >> 8; half of 255 over black is 128 */
    CHECK((kit_argb_over(0xFF000000u, kit_alpha(kit_rgb_hex(0xFF0000), 0.5f)) >> 16 & 0xff) == 128);
}

static void theme_files(void) {
    kit_theme_tokens t;
    char err[128];
    const char *ok = "{\"id\":\"mine\",\"name\":\"Mine\",\"base\":\"day\",\"accent\":\"#112233\","
                     "\"syntax\":{\"keyword\":\"#AA0000\"},\"git\":[\"#000001\",\"#000002\",\"#000003\",\"#00000480\"]}";
    CHECK(yc_theme_parse(ok, strlen(ok), &t, err, sizeof err));
    CHECK(!strcmp(t.id, "mine") && !strcmp(t.name, "Mine") && !t.dark);
    CHECK(kit_argb(t.accent) == 0xFF112233u);
    CHECK(kit_argb(t.syntax[KIT_SC_KEYWORD]) == 0xFFAA0000u);
    CHECK(kit_argb(t.syntax[KIT_SC_STRING]) == kit_argb(kit_theme_find("day")->syntax[KIT_SC_STRING]));   /* from the base */
    CHECK(kit_argb(t.git[3]) == 0x80000004u);
    CHECK(kit_argb(t.card) == 0xFFFBFBFCu);
    int before = kit_theme_count();
    CHECK(kit_theme_add(&t) && kit_theme_find("mine") && kit_theme_count() == before + 1);

    /* Y1: a token kind's own color; the others share the theme's syntax colors */
    const char *toks = "{\"id\":\"tk\",\"syntax\":{\"property\":\"#00AA00\"},\"tokens\":{\"variable\":\"#0000AA\"}}";
    CHECK(yc_theme_parse(toks, strlen(toks), &t, err, sizeof err));
    kit_palette pal;
    kit_palette_build(&t, &pal);
    CHECK(kit_argb(pal.tok[11]) == 0xFF0000AAu);    /* variable: its own */
    CHECK(kit_argb(pal.tok[10]) == 0xFF00AA00u);    /* property: the syntax color */
    CHECK(kit_argb(pal.tok[13]) == 0xFF00AA00u);    /* attribute: shares property's */
    CHECK(kit_argb(pal.tok[19]) == kit_argb(pal.error) && kit_argb(pal.tok[20]) == kit_argb(pal.warning));

    const char *dark_default = "{\"id\":\"x\",\"dark\":true}";
    CHECK(yc_theme_parse(dark_default, strlen(dark_default), &t, err, sizeof err) && t.dark && !strcmp(t.name, "x"));
    CHECK(kit_argb(t.card) == 0xFF1B1E24u);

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
static double lum(kit_color c) { return 0.2126 * lum1(c.r) + 0.7152 * lum1(c.g) + 0.0722 * lum1(c.b); }
static double contrast(kit_color a, kit_color b) {
    double x = lum(a), y = lum(b);
    return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05);
}

/* The built-in themes: Night and Day first and the defaults; the others distinct ids, named, each a whole palette
 * (no color left black by mistake), body text readable on the cards, white readable on the filled accent */
static void builtin_themes(void) {
    const kit_theme_tokens *more;
    int n = yc_themes_more(&more);
    CHECK(n == 20);
    CHECK(kit_theme_at(0) == kit_theme_default(true) && kit_theme_at(1) == kit_theme_default(false));
    int dark = 0;
    for (int i = 0; i < n; i++) {
        const kit_theme_tokens *t = &more[i];
        CHECK(t->id[0] && t->name[0]);
        CHECK(kit_theme_find(t->id) == t);
        for (int j = 0; j < i; j++) CHECK(strcmp(more[j].id, t->id) != 0);
        CHECK(strcmp(t->id, "night") && strcmp(t->id, "day"));
        dark += t->dark;
        double body = contrast(t->text, t->card), muted = contrast(t->text_muted, t->card), fill = contrast(kit_rgb_hex(0xFFFFFF), t->accent_fill);
        if (body < 4.0 || muted < 3.0 || fill < 3.0) fprintf(stderr, "theme %s: text %.2f muted %.2f on accent %.2f\n", t->id, body, muted, fill);
        CHECK(body >= 4.0 && muted >= 3.0 && fill >= 3.0);
        CHECK(t->dark ? lum(t->card) < 0.1 : lum(t->card) > 0.6);
        CHECK(kit_argb(t->frame) != kit_argb(t->text) && kit_argb(t->selection) != kit_argb(t->card));
        for (int k = 0; k < KIT_SC_COUNT; k++) CHECK(t->syntax[k].a == 1.0f);
        for (int k = 0; k < 16; k++) CHECK(t->ansi[k].a == 1.0f);
        kit_palette p;
        kit_palette_build(t, &p);
        CHECK(p.dark == t->dark);
    }
    CHECK(dark == 12);   /* and 8 light */
}

/* What floats in any theme (docs/design/ui/surfaces.md): it stands off the card under it by its line, its text reads on it,
 * and what is set in it, its fields and a row under the pointer are each to be told from it */
static void floats_stand_off(const kit_theme_tokens *t) {
    kit_palette p;
    kit_palette_build(t, &p);
    uint32_t pop = kit_argb(p.popup_bg);
    double line = contrast(p.popup_border, p.popup_bg), text = contrast(p.text, p.popup_bg), muted = contrast(p.text_muted, p.popup_bg), field = contrast(p.text, p.field_bg);
    float up = kit_lightness(p.popup_bg) - kit_lightness(t->card);
    bool ok = p.popup_bg.a == 1.0f && p.popup_border.a == 1.0f && line >= 1.3 && contrast(p.popup_border, t->card) >= 1.3 && text >= 4.0 && muted >= 2.9 && field >= 4.0 &&
              up > -0.6f && (!t->dark || up >= 1.5f) && kit_argb_over(pop, p.popup_hover) != pop && kit_argb_over(pop, p.popup_rule) != pop && kit_argb(p.field_border) != kit_argb(p.field_bg) &&
              kit_argb(p.button_border) != kit_argb(p.button_bg) && contrast(kit_rgb_hex(0xFFFFFF), p.error_fill) >= 3.0;
    if (!ok) fprintf(stderr, "theme %s: line %.2f (card %.2f) text %.2f muted %.2f field %.2f up %.1f white on red %.2f\n", t->id, line, contrast(p.popup_border, t->card), text, muted, field, up, contrast(kit_rgb_hex(0xFFFFFF), p.error_fill));
    CHECK(ok);
}

static void floats_in_every_theme(void) {
    const kit_theme_tokens *more;
    int n = yc_themes_more(&more);
    floats_stand_off(kit_theme_default(true));
    floats_stand_off(kit_theme_default(false));
    for (int i = 0; i < n; i++) floats_stand_off(&more[i]);
    /* two themes as people write them into themes/: Rosé Pine and Everforest Light, their published palettes */
    static const char *const files[2] = {
        "{\"id\":\"rose-pine\",\"name\":\"Rose Pine\",\"base\":\"night\",\"frame\":\"#191724\",\"card\":\"#1f1d2e\",\"popup\":\"#26233a\",\"text\":\"#e0def4\",\"text_muted\":\"#908caa\",\"text_dim\":\"#6e6a86\",\"accent\":\"#c4a7e7\"}",
        "{\"id\":\"everforest\",\"name\":\"Everforest Light\",\"base\":\"day\",\"frame\":\"#f4f0d9\",\"card\":\"#fdf6e3\",\"popup\":\"#efebd4\",\"text\":\"#5c6a72\",\"text_muted\":\"#829181\",\"text_dim\":\"#a6b0a0\",\"accent\":\"#8da101\"}" };
    for (int i = 0; i < 2; i++) {
        kit_theme_tokens t;
        char why[200] = "";
        bool read = yc_theme_parse(files[i], strlen(files[i]), &t, why, sizeof why);
        if (!read) fprintf(stderr, "theme file %d: %s\n", i, why);
        CHECK(read);
        if (read) floats_stand_off(&t);
    }
}

void test_theme(void) {
    kit_themes_more_set(yc_themes_more);   /* (as ycode's start does: kithost.c) */
    builtin_themes();
    floats_in_every_theme();
    palette_matches_winc_pixels();
    blending();
    theme_files();
}
