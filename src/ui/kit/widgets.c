/* The kit's widgets (kit.h): CUI's widgets in ycode's look, so views never pick sizes or colors of
 * their own. Text in the theme's tones at 13 and 12; menus in the menu look (look.c); Winc's check
 * box (crates/winc-app/src/icons/search.rs checkbox, view/git/commit.rs the amend row, Apache-2.0). */
#include "ui/kit/kit.h"
#include "ui/ui_internal.h"
#include "ui/model.h"
#include "ui/look/brandicons.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- text ---- */

static yc_color tone_color(int tone) {
    const yc_palette *p = ui_pal();
    switch (tone) {
    case KIT_TONE_MUTED: return p->text_muted;
    case KIT_TONE_DIM: return p->text_dim;
    case KIT_TONE_WARNING: return p->warning;
    case KIT_TONE_ERROR: return p->error;
    case KIT_TONE_ACCENT: return p->accent;
    case KIT_TONE_ADDED: return p->git[YC_GIT_ADDED];
    case KIT_TONE_DELETED: return p->git[YC_GIT_DELETED];
    default: return p->text;
    }
}

void kit_text_ex(cui_ctx *ui, const char *text, const kit_text_opts *o) {
    cui_text(ui, text ? text : "", .size = o->small ? UI_FONT_SMALL : UI_FONT, .color = ui_c(tone_color(o->tone)),
             .font = o->mono ? CUI_FONT_MONO : o->medium ? CUI_FONT_MEDIUM : CUI_FONT_BODY, .width = o->fill ? CUI_FILL : CUI_FIT,
             .nowrap = o->nowrap, .align = o->center ? CUI_TEXT_CENTER : CUI_TEXT_START, .break_anywhere = o->anywhere);
}

/* ---- menus ---- */

bool kit_menu_begin_ex(cui_ctx *ui, const char *id, const kit_menu_opts *o) {
    if (o->anchor.w > 0) cui_popover_anchor(ui, id, o->anchor);
    return cui_popover_begin(ui, id, &(cui_popover_opts){ .placement = o->placement, .width = o->width, .menu = true, .motion = o->motion });
}

void kit_menu_end(cui_ctx *ui) { cui_popover_end(ui); }

bool kit_dropdown_begin_ex(cui_ctx *ui, const char *id, const kit_dropdown_opts *o) {
    char menu_id[96];
    yc_snprintf(menu_id, sizeof menu_id, "%s-menu", id);
    bool open = cui_popover_is_open(ui, menu_id), clicked;
    cui_push_id(ui, id);
    if (o->label) clicked = cui_button(ui, o->label, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM, .icon = o->icon, .icon_right = CUI_ICON_CHEVRON_DOWN,
                                       .selected = open, .tooltip = o->tip);
    else clicked = cui_icon_button(ui, o->icon ? o->icon : CUI_ICON_ELLIPSIS, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM, .selected = open,
                                   .tooltip = o->tip);
    cui_pop_id(ui);
    if (clicked) cui_popover_toggle(ui, menu_id);
    return cui_popover_begin(ui, menu_id, &(cui_popover_opts){ .placement = o->placement, .width = o->width, .menu = true });
}

bool kit_context_menu_begin(cui_ctx *ui, const char *id) { return cui_context_menu_begin(ui, id); }

typedef struct { char brand[64]; } menu_mark;

static void paint_menu_mark(cui_ctx *ui, cui_rect r, void *user) {
    const menu_mark *m = user;
    ui_icon_brand(ui, m->brand, r.x + 1, r.y + 1, r.w - 2, ui_c(ui_pal()->text_muted));
}

static void paint_menu_badge(cui_ctx *ui, cui_rect r, void *user) {
    int c = *(const int *)user;
    cui_draw_circle(ui, (cui_vec2){ r.x + r.w / 2, r.y + r.h / 2 }, r.w / 2 - 1, ui_c(ui_pal()->badges[(c - 1) % YC_BADGE_COLORS].bg));
}

static void paint_menu_avatar(cui_ctx *ui, cui_rect r, void *user) { kit_paint_avatar(ui, user, r.x + r.w / 2, r.y + r.h / 2, r.w); }

bool kit_menu_item_ex(cui_ctx *ui, const char *label, const kit_menu_item_opts *o) {
    const char *keys = o->shortcut ? o->shortcut : ui_keys(o->keys);
    if (o->avatar && o->avatar->on)
        return cui_menu_item(ui, label, .icon_paint = paint_menu_avatar, .icon_user = o->avatar, .icon_user_size = sizeof *o->avatar, .shortcut = keys,
                             .checked = o->checked, .disabled = o->disabled, .danger = o->danger);
    if (o->badge > 0)
        return cui_menu_item(ui, label, .icon_paint = paint_menu_badge, .icon_user = &o->badge, .icon_user_size = sizeof o->badge, .shortcut = keys,
                             .checked = o->checked, .disabled = o->disabled, .danger = o->danger);
    const char *brand = o->brand ? model_agent_brand(o->brand) : NULL;   /* a profile: its base's mark */
    if (o->brand && !(brand && yc_brand_for(brand)))   /* no mark of its own (OMP, one you added) */
        return cui_menu_item(ui, label, .icon = CUI_ICON_TERMINAL, .shortcut = keys, .checked = o->checked, .disabled = o->disabled, .danger = o->danger);
    if (o->brand) {
        menu_mark m;
        yc_snprintf(m.brand, sizeof m.brand, "%s", brand);
        return cui_menu_item(ui, label, .icon_paint = paint_menu_mark, .icon_user = &m, .icon_user_size = sizeof m, .shortcut = keys,
                             .checked = o->checked, .disabled = o->disabled, .danger = o->danger);
    }
    return cui_menu_item(ui, label, .icon = o->icon, .shortcut = keys, .checked = o->checked, .disabled = o->disabled, .danger = o->danger);
}

void kit_menu_separator(cui_ctx *ui) { cui_menu_separator(ui); }

/* ---- dialogs ---- */

/* A dialog never taller than the window: its body scrolls in the room the title, the footer and the margins leave,
 * as tall as its content up to that (the content's height as the last frame measured it; the first frame fits it,
 * hidden by the dialog's fade in); the footer is outside the scroll, always in view. */
#define DIALOG_DEPTH 8          /* dialogs open in one another; deeper ones are not limited */
#define DIALOG_CHROME 236.0f    /* the title, the footer, the padding and the margins around the body */
#define DIALOG_DESC 56.0f       /* a description's two lines */
static bool dialog_scroll[DIALOG_DEPTH];   /* each open dialog's body scroll still open (closed by the footer) */
static int dialog_depth;

bool kit_dialog_begin_ex(cui_ctx *ui, const char *title, bool *open, const kit_dialog_opts *o) {
    if (!cui_dialog_begin(ui, title, open, &(cui_dialog_opts){ .width = o->width > 0 ? o->width : 440, .description = o->description })) return false;
    bool limit = dialog_depth < DIALOG_DEPTH;
    if (limit) {
        float room = cui_viewport_size(ui).y - DIALOG_CHROME - (o->description ? DIALOG_DESC : 0);
        if (room < 120) room = 120;
        cui_scroll_info si = cui_scroll_get(ui, "kit-dialog-body");
        float h = si.content_h > 0 ? (si.content_h < room ? si.content_h : room) : 0;
        cui_scroll_begin(ui, &(cui_scroll_opts){ .id = "kit-dialog-body", .width = CUI_FILL, .height = h > 0 ? CUI_PX(h) : (cui_size){ 0 }, .gap = 12,
                                                 .fade_edges = true });
        dialog_scroll[dialog_depth] = true;
    }
    dialog_depth++;
    return true;
}

void kit_dialog_end(cui_ctx *ui) {
    if (dialog_depth > 0 && --dialog_depth < DIALOG_DEPTH && dialog_scroll[dialog_depth]) { cui_scroll_end(ui); dialog_scroll[dialog_depth] = false; }
    cui_dialog_end(ui);
}

void kit_dialog_footer_begin(cui_ctx *ui) {
    int top = dialog_depth - 1;
    if (top >= 0 && top < DIALOG_DEPTH && dialog_scroll[top]) { cui_scroll_end(ui); dialog_scroll[top] = false; }   /* the footer outside it */
    cui_dialog_footer_begin(ui);
}
void kit_dialog_footer_end(cui_ctx *ui) { cui_dialog_footer_end(ui); }

void kit_actions_begin(cui_ctx *ui, bool dialog) {
    if (dialog) kit_dialog_footer_begin(ui);
    else cui_row_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_top = 8 });
}
void kit_actions_end(cui_ctx *ui, bool dialog) { if (dialog) kit_dialog_footer_end(ui); else cui_box_end(ui); }

/* ---- small parts ---- */

void kit_tooltip(cui_ctx *ui, const char *text, int keys) { cui_tooltip(ui, ui_tip(text, keys)); }
void kit_tooltip_rect(cui_ctx *ui, const char *text, int keys, cui_rect r) { cui_tooltip_rect(ui, ui_tip(text, keys), r); }
bool kit_hover_card_rect_begin(cui_ctx *ui, const char *id, cui_rect r, float width) {
    return cui_hover_card_rect_begin(ui, id, r, &(cui_hover_card_opts){ .width = width, .placement = CUI_PLACE_TOP_START });
}
void kit_hover_card_rect_end(cui_ctx *ui) { cui_hover_card_end(ui); }

/* a 1 px line in the middle of 9: boxes, not a canvas (a canvas takes the pointer, and every separator
 * of a menu would be one part with one id) */
void kit_separator(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(9), .pad_top = 4) { cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = ui_c(ui_pal()->border)) {} }
}

void kit_toast(cui_ctx *ui, const char *text, int tone) {
    cui_toast(ui, text, .tone = tone == 1 ? CUI_TONE_SUCCESS : tone == 2 ? CUI_TONE_DANGER : CUI_TONE_NEUTRAL);
}

int kit_toast_action(cui_ctx *ui, const char *title, const char *description, const char *action, float seconds) {
    return cui_toast(ui, title, .description = description, .action = action, .duration = seconds, .tone = CUI_TONE_NEUTRAL);
}

bool kit_toast_clicked(cui_ctx *ui, int handle) { return handle > 0 && cui_toast_action_clicked(ui, handle); }
void kit_toast_dismiss(cui_ctx *ui, int handle) { if (handle > 0) cui_toast_dismiss(ui, handle); }

void kit_spinner(cui_ctx *ui, float size) { cui_spinner(ui, size); }

void kit_alert(cui_ctx *ui, const char *title, const char *description, int tone) {
    cui_alert(ui, title, .description = description, .tone = tone == KIT_TONE_ERROR ? CUI_TONE_DANGER : tone == KIT_TONE_WARNING ? CUI_TONE_WARNING : CUI_TONE_NEUTRAL,
              .icon = tone == KIT_TONE_ERROR ? CUI_ICON_CIRCLE_ALERT : NULL);
}

void kit_menu_label(cui_ctx *ui, const char *text) { cui_menu_label(ui, text); }
void kit_menu_keep_check_column(cui_ctx *ui) { cui_menu_keep_check_column(ui); }

void kit_shimmer(cui_ctx *ui, const char *text) { cui_shimmer_text(ui, text, .size = UI_FONT); }

void kit_badge(cui_ctx *ui, const char *text, const char *icon) { cui_badge(ui, text, .icon = icon, .size = CUI_SIZE_SM); }

bool kit_empty(cui_ctx *ui, const char *title, const char *icon, const char *description, const char *action) {
    return cui_empty_state(ui, title, .icon = icon, .description = description, .action = action);
}

/* ---- inputs ---- */

int kit_input_ex(cui_ctx *ui, const char *id, char *buf, size_t cap, const kit_input_opts *o) {
    return cui_input(ui, id, buf, cap, .bare = !o->framed, .placeholder = o->placeholder, .autofocus = o->autofocus, .disabled = o->disabled,
                     .password = o->password, .width = CUI_FILL, .height = o->height > 0 ? o->height : 24);
}

int kit_textarea_ex(cui_ctx *ui, const char *id, char *buf, size_t cap, const kit_input_opts *o) {
    return cui_textarea(ui, id, buf, cap, .bare = !o->framed, .placeholder = o->placeholder, .autofocus = o->autofocus, .disabled = o->disabled,
                        .width = CUI_FILL, .height = o->height > 0 ? o->height : 48);
}

/* ---- placeholders while loading ---- */

typedef struct { int n; float row_h, indent, k; } skeleton_paint;

static void paint_skeleton(cui_ctx *ui, cui_rect r, void *user) {
    const skeleton_paint *s = user;
    const yc_palette *p = ui_pal();
    static const float widths[] = { 0.62f, 0.44f, 0.71f, 0.38f, 0.55f, 0.66f };
    for (int i = 0; i < s->n; i++) {
        float y = r.y + (float)i * s->row_h + s->row_h / 2 - 4;
        float w = (r.w - s->indent - 16) * widths[i % 6];
        cui_draw_rect(ui, (cui_rect){ r.x + s->indent, y, w, 8 }, CUI_CORNERS(4), ui_c(yc_alpha(p->hover, p->hover.a * s->k)));
    }
}

/* how strongly placeholders show `age` seconds after the loading began: none for 150 ms, then in over
 * 150 ms and breathing (1.6 s a breath, between 60% and 100%); asks for the frames that needs */
static float skeleton_strength(cui_ctx *ui, double since) {
    double age = cui_time(ui) - since;
    float k = 0;
    if (age >= 0.15) {
        double ph = (age - 0.15) * 3.92699;
        k = 0.8f + 0.2f * (float)sin(ph);
        if (age < 0.3) k *= (float)((age - 0.15) / 0.15);   /* comes in */
    }
    cui_request_wakeup(ui, age < 0.15 ? (float)(0.15 - age) : 1.0f / 30);
    return k;
}

void kit_skeleton(cui_ctx *ui, const char *id, int n, float row_h, float indent, double since) {
    skeleton_paint s = { n, row_h, indent, skeleton_strength(ui, since) };
    cui_canvas(ui, id, CUI_FILL, CUI_PX((float)n * row_h), paint_skeleton, &s, sizeof s);
}

typedef struct { int shape; float row_h, k; } skeleton_box_paint;

static void paint_skeleton_box(cui_ctx *ui, cui_rect r, void *user) {
    const skeleton_box_paint *s = user;
    if (s->k <= 0) return;
    const yc_palette *p = ui_pal();
    cui_color c = ui_c(yc_alpha(p->hover, p->hover.a * s->k));
    if (s->shape == KIT_SKELETON_BUBBLE) {   /* the user's message: a bubble at the right */
        float w = r.w * 0.55f, h = r.h - 8 > 24 ? r.h - 8 : 24;
        cui_draw_rect(ui, (cui_rect){ r.x + r.w - w, r.y + 4, w, h }, CUI_CORNERS(12), c);
        return;
    }
    cui_push_clip(ui, r);
    static const float widths[] = { 0.62f, 0.44f, 0.71f, 0.38f, 0.55f, 0.66f, 0.30f, 0.58f };
    bool code = s->shape == KIT_SKELETON_CODE;
    float gutter = code ? 52 : 0, bar = code ? 6 : 8;
    int rows = (int)(r.h / s->row_h);
    if (rows > 80) rows = 80;
    for (int i = 0; i < rows; i++) {
        float y = r.y + (float)i * s->row_h + (s->row_h - bar) / 2;
        if (code) {
            if (i % 9 == 4) continue;   /* a blank line now and then */
            cui_draw_rect(ui, (cui_rect){ r.x + gutter - 30, y, 14, bar }, CUI_CORNERS(bar / 2), c);   /* the line number */
            float indent = (float)((i * 7) % 3) * 16;
            float w = (r.w - gutter - 40 - indent) * widths[i % 8];
            cui_draw_rect(ui, (cui_rect){ r.x + gutter + 6 + indent, y, w, bar }, CUI_CORNERS(bar / 2), c);
        } else {
            float w = (r.w - 16) * (i == rows - 1 && rows > 1 ? 0.4f : 0.72f + 0.25f * widths[i % 8]);   /* a paragraph's last line short */
            cui_draw_rect(ui, (cui_rect){ r.x, y, w, bar }, CUI_CORNERS(bar / 2), c);
        }
    }
    cui_pop_clip(ui);
}

void kit_skeleton_box(cui_ctx *ui, const char *id, cui_size width, cui_size height, int shape, float row_h, double since) {
    skeleton_box_paint s = { shape, row_h > 0 ? row_h : 18, skeleton_strength(ui, since) };
    cui_canvas(ui, id, width, height, paint_skeleton_box, &s, sizeof s);
}

/* ---- check box (Winc's) ---- */

typedef struct { char label[96]; bool on, hovered; } check_paint;

static void paint_check(cui_ctx *ui, cui_rect r, void *user) {
    const check_paint *c = user;
    const yc_palette *p = ui_pal();
    float cy = r.y + r.h / 2;
    /* hovered: the box's outline and the text darker, no band (the box lines up with what is under it) */
    yc_color border = yc_alpha(p->text_dim, p->text_dim.a * (c->hovered ? 1.0f : 0.55f));
    ui_icon_checkbox(ui, r.x + 7, cy, c->on ? 1 : -1, ui_c(p->accent_fill), ui_c(border), ui_c(p->text_on_accent));
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ r.x + 21, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, r.y, r.h) },
                  ui_c(c->hovered ? p->text : p->text_muted), c->label, -1);
}

bool kit_checkbox(cui_ctx *ui, const char *id, const char *label, bool *on) {
    check_paint c;
    memset(&c, 0, sizeof c);
    yc_snprintf(c.label, sizeof c.label, "%s", label);
    c.on = *on;
    c.hovered = ui_hovering(ui, id);
    float w = 21 + cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, c.label, -1).width + 6;
    bool clicked = ui_painted(ui, id, CUI_PX(w), CUI_PX(22), paint_check, &c, sizeof c).clicked;
    if (clicked) *on = !*on;
    if (c.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return clicked;
}

bool kit_icon_button(cui_ctx *ui, const char *icon, const char *tip) {
    return cui_icon_button(ui, icon, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM, .tooltip = tip);
}

bool kit_icon_button_on(cui_ctx *ui, const char *icon, const char *tip, bool enabled) {
    cui_push_disabled(ui, !enabled);
    bool r = cui_icon_button(ui, icon, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM, .tooltip = tip);
    cui_pop_disabled(ui);
    return r && enabled;
}

/* ---- lists and rich views ---- */

void kit_list_card_begin(cui_ctx *ui) { cui_card_begin(ui, &(cui_card_opts){ .width = CUI_FILL, .pad = 4, .gap = 0 }); }
void kit_list_card_end(cui_ctx *ui) { cui_card_end(ui); }

bool kit_list_item(cui_ctx *ui, const char *label, const char *icon, const char *group) {
    return cui_nav_item(ui, label, .icon = icon, .group = group);
}

bool kit_copy_button(cui_ctx *ui, const char *id, const char *text) { return cui_copy_button(ui, id, text); }

bool kit_copy_action(cui_ctx *ui, const char *id, const char *text) {
    return (cui_response_actions(ui, id, .copy_text = text, .no_regenerate = true, .no_share = true) & CUI_RESPONSE_COPY) != 0;
}

int kit_reply_actions(cui_ctx *ui, const char *id, const char *copy_text, int tr, const char *tr_tip) {
    int out = 0;
    cui_push_id(ui, id);
    cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
        out = cui_response_actions(ui, "actions", .copy_text = copy_text, .no_regenerate = true, .no_share = true);
        if (tr != KIT_TR_OFF) {   /* translate: a square to stop it while it runs; lit while its translation is open */
            const yc_palette *p = ui_pal();
            bool lit = tr == KIT_TR_OPEN || tr == KIT_TR_RUNNING;
            cui_color c = tr == KIT_TR_ERROR ? ui_c(p->error) : lit ? ui_c(p->accent) : CUI_RGBA(0x00000000);
            if (cui_icon_button(ui, tr == KIT_TR_RUNNING ? CUI_ICON_SQUARE : CUI_ICON_GLOBE, .variant = CUI_BUTTON_GHOST,
                                .size = CUI_SIZE_SM, .tooltip = tr_tip, .selected = lit, .color = c))
                out |= KIT_REPLY_TRANSLATE;
        }
    }
    cui_pop_id(ui);
    return out;
}

void kit_picture(cui_ctx *ui, cui_texture tex, float w, float h, float radius) {
    cui_image_ex(ui, tex, &(cui_image_opts){ .width = CUI_PX(w), .height = CUI_PX(h), .radius = radius });
}

void kit_image_view(cui_ctx *ui, const char *id, cui_texture tex, int w, int h, cui_image_view *view) {
    cui_image_viewer_ex(ui, id, tex, w, h, view, &(cui_image_viewer_opts){ .height = CUI_FILL, .checkerboard = true });
}

void kit_json_view(cui_ctx *ui, const char *id, const char *text) { cui_json_view(ui, id, text); }

#define SWEEP_PERIOD 1.6   /* seconds a sweep takes (CUI's shimmer text: 0.6 a second) */
#define SWEEP_SLICES 8

void kit_paint_sweep(cui_ctx *ui, cui_rect line, float x, float span, float size, double now, void (*draw)(cui_ctx *ui, cui_color c, void *u), void *u) {
    const yc_palette *p = ui_pal();
    cui_color base = ui_c(p->text_muted), hi = ui_c(p->text);
    draw(ui, base, u);
    float band = size * 3.2f;
    double f = fmod(now, SWEEP_PERIOD) / SWEEP_PERIOD;
    float at = x - band + (span + 2 * band) * (float)f, slice = band / SWEEP_SLICES;
    for (int k = 0; k < SWEEP_SLICES; k++) {
        float sx = at - band / 2 + (float)k * slice;
        if (sx + slice < x || sx > x + span) continue;
        cui_push_clip(ui, (cui_rect){ sx, line.y, slice, line.h });
        draw(ui, cui_mix(base, hi, sinf(3.14159265f * ((float)k + 0.5f) / SWEEP_SLICES)), u);
        cui_pop_clip(ui);
    }
}

void kit_paint_fade_edge(cui_ctx *ui, cui_rect line, float right, float width, yc_color under) {
    for (int k = 0; k < (int)width; k++)
        cui_draw_rect(ui, (cui_rect){ right - width + (float)k, line.y + 1, 1, line.h - 2 }, CUI_CORNERS(0), ui_c(yc_alpha(under, under.a * ((float)k + 1) / width)));
}

/* a token count with its unit (CLAUDE.md: token counts shown so, from this one place): 980, 9.8K, 45.2K, 105K, 1M, 1.5B (one decimal under 100 of the unit, ".0" left
 * off; a count that rounds up to 1000 of a unit is the next one's) */
void kit_count_text(char *out, size_t cap, long long n) {
    static const char units[] = "KMB";
    if (n < 0) n = 0;
    if (n < 1000) { yc_snprintf(out, cap, "%lld", n); return; }
    double v = (double)n;
    int u = -1;
    while (v >= 999.5 && u < 2) { v /= 1000.0; u++; }
    if (v < 99.95) {
        yc_snprintf(out, cap, "%.1f%c", v, units[u]);
        char *dot = strstr(out, ".0");
        if (dot && dot[2] == units[u]) memmove(dot, dot + 2, strlen(dot + 2) + 1);
    } else yc_snprintf(out, cap, "%.0f%c", v, units[u]);
}

/* "45s", "3m 10s" (status_elapsed) */
void kit_duration_text(char *out, size_t cap, int secs) {
    if (secs >= 60) TRF(out, cap, status_elapsed, TN("m", secs / 60), TN("s", secs % 60));
    else yc_snprintf(out, cap, "%ds", secs < 0 ? 0 : secs);
}

/* ---- the projects' Dock (batch 14 D3): CUI's dock, steady, each item a project tile (tile.c) ---- */

#define KIT_DOCK_MAGNIFY 1.6f   /* docs/design/product/project-dock.md, "放大" */

void kit_dock_begin(cui_ctx *ui, const char *id, const kit_dock_opts *o) {
    kit_dock_opts d = { 0 };
    if (!o) o = &d;
    cui_dock_begin(ui, id, &(cui_dock_opts){ .size = o->size > 0 ? o->size : 40, .magnify = KIT_DOCK_MAGNIFY, .max_width = o->max_width,
                                             .steady = true, .scroll = o->scroll, .hold = o->hold, .hold_x = o->hold_x });
}

static void paint_dock_tile(cui_ctx *ui, cui_rect r, void *user) { kit_tile_paint(ui, user, r); }

bool kit_dock_tile(cui_ctx *ui, const kit_tile *t, const char *label) {
    return cui_dock_item_ex(ui, NULL, label, &(cui_dock_item_opts){ .paint = paint_dock_tile, .paint_data = t, .paint_size = sizeof *t });
}

static void paint_dock_add(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    const yc_palette *p = ui_pal();
    float d = fminf(r.w, r.h);
    cui_rect box = { r.x + (r.w - d) / 2, r.y + (r.h - d) / 2, d, d };
    cui_draw_rect_border(ui, box, CUI_CORNERS(d * 0.28f), (cui_color){ 0 }, ui_c(p->separator), 1.5f);   /* (a tile's corners) */
    cui_draw_icon(ui, CUI_ICON_PLUS, box, d * 0.45f, ui_c(p->text_muted));
}

bool kit_dock_add(cui_ctx *ui, const char *label) {
    return cui_dock_item_ex(ui, NULL, label, &(cui_dock_item_opts){ .paint = paint_dock_add });
}

void kit_dock_end(cui_ctx *ui) { cui_dock_end(ui); }
