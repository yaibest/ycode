/* Themes: the derivation of a palette from a theme's tokens, the built-in
 * themes and theme files. See theme.h.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc),
 * crates/winc-app/src/theme.rs (Palette::build, shade, the badge colors) and
 * crates/winc-app/src/theme/winc.rs (the two default themes), Apache-2.0.
 * Modified: C structs, a registry and a JSON theme format of our own. */
#include "ui/look/theme.h"
#include <string.h>
#include <yyjson.h>

/* ---- colors ---- */

yc_color yc_rgb_hex(uint32_t rgb) {
    yc_color c = { (float)((rgb >> 16) & 0xff) / 255.0f, (float)((rgb >> 8) & 0xff) / 255.0f, (float)(rgb & 0xff) / 255.0f, 1.0f };
    return c;
}

yc_color yc_alpha(yc_color c, float a) { c.a = a; return c; }

yc_color yc_mix(yc_color fg, yc_color bg, float t) {
    yc_color c = { bg.r + (fg.r - bg.r) * t, bg.g + (fg.g - bg.g) * t, bg.b + (fg.b - bg.b) * t, 1.0f };
    return c;
}

static uint32_t yc__byte(float v) {
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    return (uint32_t)(v * 255.0f + 0.5f);
}

uint32_t yc_argb(yc_color c) { return yc__byte(c.a) << 24 | yc__byte(c.r) << 16 | yc__byte(c.g) << 8 | yc__byte(c.b); }

static uint32_t yc__div255(uint32_t x) { return (x + 128 + ((x + 128) >> 8)) >> 8; }

uint32_t yc_over(uint32_t dst, yc_color src) {
    uint32_t s = yc_argb(src), a = s >> 24;
    if (a == 0) return dst | 0xff000000u;
    if (a >= 255) return s | 0xff000000u;
    uint32_t out = 0xff000000u;
    for (int sh = 0; sh <= 16; sh += 8)
        out |= yc__div255(((s >> sh) & 0xff) * a + ((dst >> sh) & 0xff) * (255 - a)) << sh;
    return out;
}

#define H(x) yc_rgb_hex(0x##x)

/* ---- the palette ---- */

static const uint32_t yc__badges_dark[YC_BADGE_COLORS] = { 0xF2949F, 0xF5B07E, 0xEBCB72, 0x9AD3A2, 0x7DD3CB,
                                                          0x86C5EE, 0x9FB4F7, 0xC4A8F2, 0xEBA0D2, 0xB6BFCC };
static const uint32_t yc__badges_light[YC_BADGE_COLORS] = { 0xD9475D, 0xDE7333, 0xB98618, 0x3E9C58, 0x1F948C,
                                                           0x2E86C7, 0x4767DB, 0x8454D4, 0xC14596, 0x637189 };

/* A kind of change in a diff: the mark color over the card in four strengths
 * (line, changed words, edge, gutter mark). */
static yc_diff_shade yc__shade(yc_color mark, yc_color card, bool dark) {
    static const float td[4] = { 0.21f, 0.36f, 0.46f, 0.75f }, tl[4] = { 0.16f, 0.30f, 0.42f, 0.62f };
    const float *t = dark ? td : tl;
    yc_diff_shade s = { yc_mix(mark, card, t[0]), yc_mix(mark, card, t[1]), yc_mix(mark, card, t[2]), yc_mix(mark, card, t[3]) };
    return s;
}

/* What the tints, lines and hovers are laid with: the text color moved up until its brightest channel is full (a
 * dark theme) or down until its darkest is empty (a light one). A gray text gives white or black; a tinted one
 * (One Dark's blue-gray, Solarized's teal) a white or black of its hue, so the derived colors keep the theme's tone
 * instead of washing it toward gray, at about the same strength. */
static yc_color yc__ink(yc_color text, bool dark) {
    float hi = text.r > text.g ? text.r : text.g, lo = text.r < text.g ? text.r : text.g;
    if (text.b > hi) hi = text.b;
    if (text.b < lo) lo = text.b;
    float shift = dark ? 1.0f - hi : -lo;
    yc_color c = { text.r + shift, text.g + shift, text.b + shift, 1.0f };
    return c;
}

void yc_palette_build(const yc_theme_tokens *t, yc_palette *p) {
    bool d = t->dark;
    yc_color white = H(FFFFFF), black = H(000000), ink = yc__ink(t->text, d);
    yc_color tab;
    float fill, edge;
    if (t->tinted_tab) { tab = t->accent_fill; fill = d ? 0.24f : 0.1f; edge = d ? 0.6f : 0.45f; }
    else { tab = ink; fill = d ? 0.085f : 0.04f; edge = d ? 0.14f : 0.11f; }
    memset(p, 0, sizeof *p);
    p->dark = d;
    p->frame_bg = t->frame;
    p->sidebar_bg = p->editor_bg = t->card;
    p->popup_bg = t->popup;
    p->tab_fill = yc_mix(tab, t->card, fill);
    p->tab_edge = yc_mix(tab, t->card, edge);
    p->ink = ink;
    p->group_bg = yc_mix(ink, t->card, d ? 0.035f : 0.03f);
    p->border = yc_mix(ink, t->card, d ? 0.07f : 0.09f);
    p->popup_border = yc_alpha(ink, d ? 0.09f : 0.08f);
    p->shadow = yc_alpha(black, d ? 0.5f : 0.14f);
    p->tab_divider = yc_alpha(ink, d ? 0.08f : 0.1f);
    p->scrim = yc_alpha(black, d ? 0.4f : 0.08f);
    p->scrim_strong = yc_alpha(black, d ? 0.5f : 0.3f);
    p->text = t->text;
    p->text_muted = t->text_muted;
    p->text_dim = t->text_dim;
    p->text_on_accent = white;
    p->accent = t->accent;
    p->accent_fill = t->accent_fill;
    p->error = t->error;
    p->warning = p->status_message = t->warning;
    p->hover = yc_alpha(ink, d ? 0.05f : 0.045f);
    p->selected = yc_mix(t->accent_fill, t->card, d ? 0.32f : 0.16f);
    p->selected_inactive = yc_mix(ink, t->card, d ? 0.12f : 0.07f);
    p->selected_unfocused = yc_mix(t->accent_fill, t->card, d ? 0.16f : 0.08f);
    p->switch_off = yc_alpha(ink, d ? 0.16f : 0.14f);
    p->switch_knob = white;
    p->separator = yc_alpha(ink, d ? 0.06f : 0.07f);
    p->folder = t->text_muted;
    p->gutter_text = t->gutter[0];
    p->gutter_text_current = t->gutter[1];
    p->current_line = yc_alpha(ink, d ? 0.03f : 0.025f);
    p->selection = t->selection;
    p->selection_inactive = yc_mix(t->selection, yc_mix(ink, t->card, d ? 0.12f : 0.08f), 0.3f);
    p->caret = d ? yc_mix(white, t->text, 0.4f) : black;
    p->indent_guide = yc_alpha(ink, d ? 0.07f : 0.08f);
    p->indent_guide_active = yc_alpha(ink, d ? 0.2f : 0.24f);
    /* find results use the theme's git green: a dim yellow on a dark card turns brown, blue clashes with the selection */
    p->search_match = yc_alpha(t->git[YC_GIT_ADDED], d ? 0.34f : 0.24f);
    p->search_current = yc_alpha(t->git[YC_GIT_ADDED], d ? 0.62f : 0.46f);
    p->match_brace = yc_alpha(ink, d ? 0.12f : 0.1f);
    p->occurrence = yc_alpha(t->accent, d ? 0.14f : 0.1f);
    p->scrollbar = yc_alpha(ink, d ? 0.16f : 0.18f);
    p->ruler_occurrence = yc_alpha(ink, d ? 0.34f : 0.24f);
    p->ruler_caret = yc_alpha(ink, d ? 0.55f : 0.45f);
    p->scrollbar_active = yc_alpha(ink, d ? 0.32f : 0.36f);
    p->drop_target = yc_alpha(t->accent, d ? 0.14f : 0.1f);
    p->modified_dot = t->text;
    for (int i = 0; i < YC_GIT_COUNT; i++) p->git[i] = t->git[i];
    p->diff_modified = yc__shade(t->git[YC_GIT_MODIFIED], t->card, d);
    p->diff_added = yc__shade(t->git[YC_GIT_ADDED], t->card, d);
    /* deletions are a neutral gray, not the theme's red: red is kept for conflicts */
    p->diff_deleted = yc__shade(d ? H(9DA1A8) : H(70737D), t->card, d);
    for (int i = 0; i < YC_BADGE_COLORS; i++) {
        p->badges[i].bg = yc_rgb_hex(d ? yc__badges_dark[i] : yc__badges_light[i]);
        p->badges[i].fg = d ? H(1A1B1F) : white;
    }
    for (int i = 0; i < YC_SC_COUNT; i++) p->syntax[i] = t->syntax[i];
    /* Y1: each token kind's color, the theme's own or the syntax color the kinds share (Winc's Palette::token) */
    static const signed char shared[YC_TOKEN_COLORS] = {
        YC_SC_TEXT, YC_SC_KEYWORD, YC_SC_BUILTIN, YC_SC_BUILTIN, YC_SC_STRING, YC_SC_NUMBER, YC_SC_NUMBER, YC_SC_COMMENT,
        YC_SC_FUNCTION, YC_SC_DECORATOR, YC_SC_PROPERTY, YC_SC_PROPERTY, YC_SC_KEYWORD, YC_SC_PROPERTY, YC_SC_DECORATOR,
        YC_SC_BUILTIN, YC_SC_KEYWORD, YC_SC_FUNCTION, YC_SC_STRING, -1, -2 };   /* deleted: the error color; warning: the warning one */
    for (int i = 0; i < YC_TOKEN_COLORS; i++)
        p->tok[i] = t->tok[i].a > 0 ? t->tok[i] : shared[i] == -1 ? t->error : shared[i] == -2 ? t->warning : t->syntax[(int)shared[i]];
    for (int i = 0; i < 16; i++) p->ansi[i] = t->ansi[i];
}

/* ---- built-in themes ---- */

static yc_theme_tokens yc__builtin[2];
static yc_theme_tokens yc__added[32];
static int yc__nadded;
static bool yc__ready;

static void yc__set(yc_color *dst, const uint32_t *src, int n) { for (int i = 0; i < n; i++) dst[i] = yc_rgb_hex(src[i]); }

static void yc__init(void) {
    if (yc__ready) return;
    yc__ready = true;
    /* Winc's "Winc Night": a blue-gray charcoal. Body text at least 7:1, muted
     * text and comments 4.5:1, other syntax colors 6:1; the syntax colors share
     * lightness and chroma in OKLCH and differ only in hue. */
    yc_theme_tokens *n = &yc__builtin[0], *l = &yc__builtin[1];
    memset(n, 0, sizeof *n);
    strcpy(n->id, "night"); strcpy(n->name, "Night");
    n->dark = true; n->tinted_tab = true;
    n->frame = H(15171C); n->card = H(1B1E24); n->popup = H(23272E);
    n->text = H(D4D8DF); n->text_muted = H(959CA8); n->text_dim = H(656C78);
    n->accent = H(78AEF2); n->accent_fill = H(3D6FC4); n->selection = H(2C4468);
    n->gutter[0] = H(4E5562); n->gutter[1] = H(A9B0BC);
    n->error = H(F07F7F); n->warning = H(E2BA6A);
    { static const uint32_t g[4] = { 0x72A7EC, 0x5FBFA0, 0xEB7F6C, 0xD898E0 }; yc__set(n->git, g, 4); }
    { static const uint32_t s[9] = { 0xD4D8DF, 0xD7915C, 0x6DDAD6, 0x75B18B, 0xC28EC4, 0x7F8796, 0x6FB7F0, 0xE4CF7A, 0xF9AEB9 }; yc__set(n->syntax, s, 9); }
    { static const uint32_t a[16] = { 0x2A2E36, 0xEC7A7A, 0x8EC48A, 0xDDBB6E, 0x6FA6EE, 0xC890D0, 0x5FC6C2, 0xC9CED6,
                                      0x6B7280, 0xF59A98, 0xA6D6A0, 0xEBCD88, 0x91BCF5, 0xDAAAE0, 0x80DAD6, 0xEEF0F4 }; yc__set(n->ansi, a, 16); }

    /* Winc's "Winc Day": the light counterpart, hues matching Night. */
    memset(l, 0, sizeof *l);
    strcpy(l->id, "day"); strcpy(l->name, "Day");
    l->dark = false; l->tinted_tab = true;
    l->frame = H(E9EBEF); l->card = H(FBFBFC); l->popup = H(FFFFFF);
    l->text = H(24272E); l->text_muted = H(5C6370); l->text_dim = H(9AA0AB);
    l->accent = H(2B66D2); l->accent_fill = H(2B66D2); l->selection = H(C9DCFA);
    l->gutter[0] = H(A4AAB5); l->gutter[1] = H(5A606B);
    l->error = H(C2373A); l->warning = H(9A6200);
    { static const uint32_t g[4] = { 0x2B66D2, 0x16805F, 0xC4432F, 0xA43F98 }; yc__set(l->git, g, 4); }
    { static const uint32_t s[9] = { 0x24272E, 0xA43E3A, 0x156686, 0x1D691A, 0x58309D, 0x6B717D, 0x0A59CA, 0x574504, 0x7E2166 }; yc__set(l->syntax, s, 9); }
    { static const uint32_t a[16] = { 0x24272E, 0xC23B3B, 0x2E7D32, 0x8A6400, 0x2563C9, 0x8E3FB0, 0x0F7480, 0x6B7280,
                                      0x575E6A, 0xD14B4B, 0x3C8F3F, 0x9E7400, 0x3577E0, 0xA052C4, 0x1A8794, 0xB4B9C2 }; yc__set(l->ansi, a, 16); }
}

/* the built-in ones: Night, Day, then the others (themes_builtin.c) */
static int yc__nbuiltin(const yc_theme_tokens **more) { return 2 + yc_themes_more(more); }

int yc_theme_count(void) { const yc_theme_tokens *m; yc__init(); return yc__nbuiltin(&m) + yc__nadded; }

const yc_theme_tokens *yc_theme_at(int i) {
    const yc_theme_tokens *more;
    yc__init();
    int nb = yc__nbuiltin(&more);
    if (i < 0 || i >= nb + yc__nadded) return NULL;
    return i < 2 ? &yc__builtin[i] : i < nb ? &more[i - 2] : &yc__added[i - nb];
}

const yc_theme_tokens *yc_theme_find(const char *id) {
    if (!id) return NULL;
    for (int i = yc_theme_count() - 1; i >= 0; i--)   /* added ones first: they may override a built-in id */
        if (!strcmp(yc_theme_at(i)->id, id)) return yc_theme_at(i);
    return NULL;
}

const yc_theme_tokens *yc_theme_default(bool dark) { yc__init(); return &yc__builtin[dark ? 0 : 1]; }

bool yc_theme_add(const yc_theme_tokens *t) {
    yc__init();
    for (int i = 0; i < yc__nadded; i++)
        if (!strcmp(yc__added[i].id, t->id)) { yc__added[i] = *t; return true; }
    if (yc__nadded >= (int)(sizeof yc__added / sizeof yc__added[0])) return false;
    yc__added[yc__nadded++] = *t;
    return true;
}

/* ---- theme files ---- */

typedef struct { char *err; size_t errlen; bool failed; } yc__perr;

static void yc__fail(yc__perr *e, const char *what, const char *key) {
    if (e->failed) return;
    e->failed = true;
    if (e->err && e->errlen) {
        size_t n = 0;
        const char *parts[3] = { what, key ? ": " : "", key ? key : "" };
        for (int i = 0; i < 3; i++)
            for (const char *s = parts[i]; *s && n + 1 < e->errlen; s++) e->err[n++] = *s;
        e->err[n] = 0;
    }
}

static int yc__hexdig(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* "#RRGGBB" or "#RRGGBBAA" */
static bool yc__color(yyjson_val *v, yc_color *out) {
    if (!yyjson_is_str(v)) return false;
    const char *s = yyjson_get_str(v);
    size_t n = yyjson_get_len(v);
    if (n != 7 && n != 9) return false;
    if (s[0] != '#') return false;
    uint32_t x = 0;
    for (size_t i = 1; i < n; i++) {
        int d = yc__hexdig(s[i]);
        if (d < 0) return false;
        x = x << 4 | (uint32_t)d;
    }
    if (n == 9) { *out = yc_rgb_hex(x >> 8); out->a = (float)(x & 0xff) / 255.0f; }
    else *out = yc_rgb_hex(x);
    return true;
}

static void yc__one(yyjson_val *obj, const char *key, yc_color *dst, yc__perr *e) {
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v && !yc__color(v, dst)) yc__fail(e, "not a color (#RRGGBB)", key);
}

/* An array of n colors, or an object with the given names. */
static void yc__list(yyjson_val *obj, const char *key, yc_color *dst, int n, const char *const *names, yc__perr *e) {
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (!v) return;
    if (yyjson_is_arr(v)) {
        if ((int)yyjson_arr_size(v) != n) { yc__fail(e, "wrong number of colors", key); return; }
        for (int i = 0; i < n; i++)
            if (!yc__color(yyjson_arr_get(v, (size_t)i), &dst[i])) { yc__fail(e, "not a color (#RRGGBB)", key); return; }
    } else if (yyjson_is_obj(v) && names) {
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        for (yyjson_val *k; (k = yyjson_obj_iter_next(&it));) {
            int i = 0;
            while (i < n && strcmp(names[i], yyjson_get_str(k))) i++;
            if (i == n) { yc__fail(e, "unknown name in", key); return; }
            if (!yc__color(yyjson_obj_iter_get_val(k), &dst[i])) { yc__fail(e, "not a color (#RRGGBB)", key); return; }
        }
    } else yc__fail(e, "expected a list of colors", key);
}

static void yc__copy_str(char *dst, size_t cap, yyjson_val *v) {
    size_t n = yyjson_get_len(v);
    if (n >= cap) n = cap - 1;
    memcpy(dst, yyjson_get_str(v), n);
    dst[n] = 0;
}

bool yc_theme_parse(const char *json, size_t len, yc_theme_tokens *out, char *err, size_t errlen) {
    static const char *const syn[YC_SC_COUNT] = { "text", "keyword", "builtin", "string", "number", "comment", "function", "decorator", "property" };
    static const char *const git[YC_GIT_COUNT] = { "modified", "added", "deleted", "conflict" };
    static const char *const toks[YC_TOKEN_COLORS] = { "text", "keyword", "builtin", "type", "string", "escape", "number", "comment",
        "function", "decorator", "property", "variable", "tag", "attribute", "heading", "emphasis", "strong", "link", "inserted",
        "deleted", "warning" };
    yc__perr e = { err, errlen, false };
    if (err && errlen) err[0] = 0;
    yyjson_doc *doc = yyjson_read(json, len, 0);
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
    if (!yyjson_is_obj(root)) { yc__fail(&e, "not a JSON object", NULL); yyjson_doc_free(doc); return false; }

    yyjson_val *id = yyjson_obj_get(root, "id"), *dark = yyjson_obj_get(root, "dark"), *base = yyjson_obj_get(root, "base");
    if (!yyjson_is_str(id) || !yyjson_get_len(id)) yc__fail(&e, "missing", "id");
    if (dark && !yyjson_is_bool(dark)) yc__fail(&e, "expected true or false", "dark");
    const yc_theme_tokens *from = NULL;
    if (base) {
        if (!yyjson_is_str(base) || !(from = yc_theme_find(yyjson_get_str(base)))) yc__fail(&e, "unknown base theme", yyjson_get_str(base));
    }
    if (e.failed) { yyjson_doc_free(doc); return false; }
    if (!from) from = yc_theme_default(dark ? yyjson_get_bool(dark) : true);

    yc_theme_tokens t = *from;
    yc__copy_str(t.id, sizeof t.id, id);
    yyjson_val *name = yyjson_obj_get(root, "name");
    if (yyjson_is_str(name)) yc__copy_str(t.name, sizeof t.name, name);
    else yc__copy_str(t.name, sizeof t.name, id);
    if (dark) t.dark = yyjson_get_bool(dark);
    yyjson_val *tint = yyjson_obj_get(root, "tinted_tab");
    if (tint) { if (yyjson_is_bool(tint)) t.tinted_tab = yyjson_get_bool(tint); else yc__fail(&e, "expected true or false", "tinted_tab"); }
    yc__one(root, "frame", &t.frame, &e);
    yc__one(root, "card", &t.card, &e);
    yc__one(root, "popup", &t.popup, &e);
    yc__one(root, "text", &t.text, &e);
    yc__one(root, "text_muted", &t.text_muted, &e);
    yc__one(root, "text_dim", &t.text_dim, &e);
    yc__one(root, "accent", &t.accent, &e);
    yc__one(root, "accent_fill", &t.accent_fill, &e);
    yc__one(root, "selection", &t.selection, &e);
    yc__one(root, "error", &t.error, &e);
    yc__one(root, "warning", &t.warning, &e);
    yc__list(root, "gutter", t.gutter, 2, NULL, &e);
    yc__list(root, "git", t.git, YC_GIT_COUNT, git, &e);
    yc__list(root, "syntax", t.syntax, YC_SC_COUNT, syn, &e);
    yyjson_val *tk = yyjson_obj_get(root, "tokens");
    if (tk && !yyjson_is_obj(tk)) yc__fail(&e, "expected an object of token colors", "tokens");
    else yc__list(root, "tokens", t.tok, YC_TOKEN_COLORS, toks, &e);   /* names only: an array would have to list all 21 */
    yc__list(root, "ansi", t.ansi, 16, NULL, &e);
    yyjson_doc_free(doc);
    if (e.failed) return false;
    *out = t;
    return true;
}

/* S6: the themes added from files forgotten (the folder read again): the built-in ones stay */
void yc_theme_clear_added(void) { yc__nadded = 0; }
