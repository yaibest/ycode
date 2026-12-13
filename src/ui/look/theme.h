/* Themes: a theme is a small set of base tokens (frame, card, text, accent,
 * git and syntax colors...) and every other color is derived from them by
 * fixed ratios, so a new theme is only its tokens. Night and Day are built
 * in and the defaults, with twenty more after them (themes_builtin.c: common
 * IDEs' colors); more come from JSON files (yc_theme_parse).
 *
 * The derivation, the ratios and the two built-in themes are translated from
 * Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/theme.rs and
 * theme/winc.rs, Apache-2.0. The arithmetic follows it (f32 mixing, rounding
 * half up when packed); one change since: the tints are laid with white or
 * black in the text's hue (yc_palette.ink), not pure white or black, so a
 * tinted theme keeps its tone. This file does not depend on CUI; look.c hands
 * the palette to CUI. */
#ifndef YC_THEME_H
#define YC_THEME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { float r, g, b, a; } yc_color;   /* sRGB, not premultiplied, 0..1 */

enum { YC_SC_TEXT, YC_SC_KEYWORD, YC_SC_BUILTIN, YC_SC_STRING, YC_SC_NUMBER, YC_SC_COMMENT,
       YC_SC_FUNCTION, YC_SC_DECORATOR, YC_SC_PROPERTY, YC_SC_COUNT };
/* One color for each of the lexer's token kinds (yc_tok_kind, syntax/syntax.h, in its order; syncolor.c checks the
 * count): text, keyword, builtin, type, string, escape, number, comment, function, decorator, property, variable,
 * tag, attribute, heading, emphasis, strong, link, inserted, deleted, warning. */
#define YC_TOKEN_COLORS 21
enum { YC_GIT_MODIFIED, YC_GIT_ADDED, YC_GIT_DELETED, YC_GIT_CONFLICT, YC_GIT_COUNT };
#define YC_BADGE_COLORS 10

/* What a theme file sets. */
typedef struct {
    char id[32], name[64];
    bool dark;
    yc_color frame, card, popup;               /* window, the two cards, floating layers */
    yc_color text, text_muted, text_dim;
    yc_color accent, accent_fill;              /* lines and text / filled areas */
    yc_color selection;
    yc_color gutter[2];                        /* line numbers: other lines, the caret's line */
    yc_color error, warning;
    yc_color git[YC_GIT_COUNT];
    bool tinted_tab;                           /* the current tab carries the accent */
    yc_color syntax[YC_SC_COUNT];
    yc_color tok[YC_TOKEN_COLORS];             /* Y1: a token kind's own color; alpha 0: from syntax[] (yc_palette_build) */
    yc_color ansi[16];
} yc_theme_tokens;

typedef struct { yc_color line, word, edge, mark; } yc_diff_shade;
typedef struct { yc_color bg, fg; } yc_badge;

/* Every color the UI draws with. */
typedef struct {
    bool dark;
    yc_color frame_bg, sidebar_bg, editor_bg, popup_bg, tab_fill, tab_edge, group_bg;
    yc_color border, popup_border, shadow, tab_divider, scrim, scrim_strong;
    yc_color text, text_muted, text_dim, text_on_accent, accent, accent_fill, error, warning, status_message;
    yc_color ink;   /* what tints, lines and hovers are laid with: white or black in the text's hue (yc__ink) */
    yc_color hover, selected, selected_inactive, selected_unfocused, switch_off, switch_knob, separator, folder;
    yc_color gutter_text, gutter_text_current, current_line, selection, selection_inactive, caret;
    yc_color indent_guide, indent_guide_active, search_match, search_current, match_brace, occurrence;
    yc_color scrollbar, ruler_occurrence, ruler_caret, scrollbar_active, drop_target, modified_dot;
    yc_color git[YC_GIT_COUNT];
    yc_diff_shade diff_modified, diff_added, diff_deleted;
    yc_badge badges[YC_BADGE_COLORS];
    yc_color syntax[YC_SC_COUNT];
    yc_color tok[YC_TOKEN_COLORS];   /* by yc_tok_kind: the theme's own, else the syntax color it shares */
    yc_color ansi[16];
} yc_palette;

void yc_palette_build(const yc_theme_tokens *t, yc_palette *p);

/* The theme registry: the built-in ones first, then those added. */
int yc_theme_count(void);
const yc_theme_tokens *yc_theme_at(int i);
const yc_theme_tokens *yc_theme_find(const char *id);   /* NULL when unknown */
const yc_theme_tokens *yc_theme_default(bool dark);
bool yc_theme_add(const yc_theme_tokens *t);            /* replaces one with the same id; false when full */
void yc_theme_clear_added(void);                        /* S6: the added ones forgotten, the built-in ones kept */
/* The built-in themes after Night and Day (themes_builtin.c): common IDEs' and editors' colors. */
int yc_themes_more(const yc_theme_tokens **out);

/* A theme file: {"id", "name", "dark", "base", "frame": "#RRGGBB", ...,
 * "gutter": [2], "git": [4] or {"modified",...}, "syntax": [9] or
 * {"keyword",...}, "tokens": {"variable",...} (one of YC_TOKEN_COLORS' names
 * each, finer than "syntax"), "ansi": [16], "tinted_tab"}. "base" names a theme whose
 * tokens the file starts from (default: the built-in one of the same
 * darkness), so a file can set only what it changes. False with a message in
 * err on a malformed file. */
bool yc_theme_parse(const char *json, size_t len, yc_theme_tokens *out, char *err, size_t errlen);

/* Packing and blending, as Winc does them: round half up; src over an opaque
 * dst with integer division by 255 rounded. */
uint32_t yc_argb(yc_color c);                           /* 0xAARRGGBB */
uint32_t yc_over(uint32_t dst, yc_color src);           /* opaque result */
yc_color yc_rgb_hex(uint32_t rgb);
yc_color yc_alpha(yc_color c, float a);
yc_color yc_mix(yc_color fg, yc_color bg, float t);     /* fg over opaque bg by t, opaque */

#endif
