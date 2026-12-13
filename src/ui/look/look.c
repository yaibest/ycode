/* The look: the palette of the current theme (theme.c) handed to CUI through
 * its theme builder, so CUI's own components (menus, fields, tooltips) take
 * the same colors and sizes, and the light/dark switch animates.
 *
 * Sizes are Winc's (https://github.com/DEEIX-AI/Winc, crates/winc-app/src/theme.rs,
 * Apache-2.0): rows 6, tabs and popups 8, cards 12; buttons 24 and 28; text
 * 12 and 13. */
#include "ui/ui_internal.h"
#include <string.h>

static struct {
    const yc_theme_tokens *dark, *light;   /* the themes chosen for each mode */
    yc_palette pal;                        /* the palette of the mode in use */
    bool pal_dark;
} L;

cui_color ui_c(yc_color c) {
    uint32_t v = yc_argb(c);
    return (cui_color){ (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(v >> 24) };
}

cui_color ui_over(yc_color under, yc_color c) {
    uint32_t v = yc_over(yc_argb(under), c);
    return (cui_color){ (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, 255 };
}

static void build_palette(bool dark) {
    const yc_theme_tokens *t = dark ? L.dark : L.light;
    if (!t) t = yc_theme_default(dark);
    yc_palette_build(t, &L.pal);
    L.pal_dark = dark;
}

const yc_palette *ui_pal(void) { return &L.pal; }

static void builder(cui_theme *t, cui_theme_mode mode, cui_accent accent, void *user) {
    (void)accent; (void)user;
    build_palette(mode == CUI_THEME_DARK);
    const yc_palette *p = &L.pal;
    cui_color *c = t->colors;
    c[CUI_TOKEN_BACKGROUND] = ui_c(p->frame_bg);
    c[CUI_TOKEN_SURFACE] = ui_c(p->editor_bg);
    c[CUI_TOKEN_SURFACE_RAISED] = ui_c(p->popup_bg);
    c[CUI_TOKEN_SURFACE_MUTED] = ui_c(p->group_bg);
    c[CUI_TOKEN_FOREGROUND] = ui_c(p->text);
    c[CUI_TOKEN_TEXT_SECONDARY] = ui_c(p->text_muted);
    c[CUI_TOKEN_TEXT_MUTED] = ui_c(p->text_dim);
    c[CUI_TOKEN_BORDER] = ui_c(p->border);
    c[CUI_TOKEN_BORDER_SUBTLE] = ui_over(p->editor_bg, p->separator);
    c[CUI_TOKEN_BORDER_STRONG] = ui_over(p->editor_bg, p->scrollbar_active);
    c[CUI_TOKEN_ACCENT] = ui_c(p->accent_fill);
    c[CUI_TOKEN_ACCENT_STRONG] = ui_c(p->accent);
    c[CUI_TOKEN_ACCENT_SUBTLE] = ui_c(p->selected);
    c[CUI_TOKEN_ACCENT_FOREGROUND] = ui_c(p->text_on_accent);
    c[CUI_TOKEN_SUCCESS] = ui_c(p->git[YC_GIT_ADDED]);
    c[CUI_TOKEN_WARNING] = ui_c(p->warning);
    c[CUI_TOKEN_DANGER] = ui_c(p->error);
    c[CUI_TOKEN_INFO] = ui_c(p->accent);
    c[CUI_TOKEN_CONTROL_ON] = ui_c(p->accent_fill);
    c[CUI_TOKEN_CONTROL_GLYPH] = ui_c(p->text_on_accent);
    c[CUI_TOKEN_CONTROL_TRACK] = ui_over(p->editor_bg, p->switch_off);
    c[CUI_TOKEN_CONTROL_TRACK_HOVER] = ui_over(p->editor_bg, p->scrollbar_active);
    c[CUI_TOKEN_CONTROL_THUMB] = ui_c(p->switch_knob);
    c[CUI_TOKEN_CONTROL_THUMB_ON] = ui_c(p->switch_knob);
    c[CUI_TOKEN_HOVER] = ui_c(p->hover);
    c[CUI_TOKEN_ACTIVE] = ui_c(p->selected);
    c[CUI_TOKEN_SCRIM] = ui_c(p->scrim);
    c[CUI_TOKEN_FOCUS_RING] = ui_c(p->accent);
    t->radius_control = UI_RADIUS_ROW;
    t->radius_panel = UI_RADIUS_POPUP;
    t->radius_surface = UI_RADIUS_CARD;
    t->control_sm = UI_BUTTON_SMALL;
    t->control_md = UI_BUTTON;
    t->control_lg = UI_BAR_HEIGHT;
    t->text_xs = 11;
    t->text_sm = UI_FONT_SMALL;
    t->text_body = UI_FONT;
    t->text_lg = 15;
    /* menus as Winc draws its own (winc-app view/popup_menu.rs, Apache-2.0): rows of 24, 5 above
     * and below, separators of 9; and no motion, a menu answers a click at once. The highlighted
     * item looks as a hovered row of a list does (kit_item_color: the hover tint, the text as it
     * is, the rows' corners), not Winc's accent band */
    t->menu = (cui_menu_look){ .row_h = 24, .pad = 5, .min_w = 160, .text_size = UI_FONT, .item_pad = 10, .item_radius = UI_RADIUS_ROW,
                               .separator_h = 9, .radius = UI_RADIUS_POPUP, .bg = ui_c(p->popup_bg), .highlight = ui_c(p->hover),
                               .instant = true, .check_left = true };
    /* code on the theme's colors, as the editor and the conversation's code blocks have it: the diff and the editor
     * on the editor's color, a code block on the groups' (codeblock.c), inline code as the conversation's */
    t->code = (cui_code_look){ .editor_bg = ui_c(p->editor_bg), .block_bg = ui_c(p->group_bg), .inline_bg = ui_c(p->selected_inactive) };
    ui_syntax_colors(t, p);
}

void ui_look_install(cui_ctx *ui) { cui_set_theme_builder(ui, builder, NULL); }

void ui_look_choose(cui_ctx *ui, const char *dark_id, const char *light_id) {
    const yc_theme_tokens *d = dark_id ? yc_theme_find(dark_id) : NULL, *l = light_id ? yc_theme_find(light_id) : NULL;
    L.dark = d && d->dark ? d : NULL;
    L.light = l && !l->dark ? l : NULL;
    cui_set_theme_builder(ui, builder, NULL);
}

bool ui_look_dark(void) { return L.pal_dark; }
