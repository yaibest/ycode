/* The kit's controls (kit.h): a switch, a stepper, a segmented control, a select, a modal card, a
 * page's section and setting rows, and the rows of a page list. They are the settings window's
 * (Winc's settings card: crates/winc-app/src/view/settings.rs draw_switch, draw_stepper, draw_mode,
 * draw_reset; view/controls.rs switch, segment_track, popup_value; layout/settings.rs and theme.rs
 * for the sizes; Apache-2.0), and any page that holds settings-like rows uses them too. */
#include "ui/kit/kit.h"
#include "ui/ui_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SWITCH_W 32.0f
#define SWITCH_H 18.0f
#define CONTROL_H 28.0f      /* SETTINGS_CONTROL_H */
#define STEP_W 28.0f
#define STEP_VALUE_W 36.0f
#define SEGMENT_PAD 12.0f    /* a segment's text from its edges */
#define SEGMENT_GAP 2.0f     /* SEGMENT_SPACING */
#define ROW_H 40.0f          /* SETTINGS_ROW */
#define ROW_TALL 54.0f       /* SETTINGS_ROW_TALL: a name and its description */
#define INSET KIT_SETTING_INSET   /* SETTINGS_INSET */
#define TITLE_H 26.0f        /* SETTINGS_TITLE */
#define NAV_ROW 32.0f        /* SETTINGS_NAV_ROW */

void kit_segment_colors(uint32_t track, cui_color *raised, cui_color *edge) {
    const yc_palette *p = ui_pal();
    if (p->dark) {   /* (the palette's ink, white or black in the theme's hue, as its hovers and lines) */
        uint32_t r = yc_over(track, yc_alpha(p->ink, 0.09f)), e = yc_over(track, yc_alpha(p->ink, 0.14f));
        *raised = (cui_color){ (uint8_t)(r >> 16), (uint8_t)(r >> 8), (uint8_t)r, 255 };
        *edge = (cui_color){ (uint8_t)(e >> 16), (uint8_t)(e >> 8), (uint8_t)e, 255 };
    } else {
        uint32_t e = yc_over(track, yc_alpha(p->ink, 0.08f));
        *raised = (cui_color){ 255, 255, 255, 255 };
        *edge = (cui_color){ (uint8_t)(e >> 16), (uint8_t)(e >> 8), (uint8_t)e, 255 };
    }
}

/* ---- the switch ---- */

typedef struct { float t; bool hovered; } switch_paint;

static void paint_switch(cui_ctx *ui, cui_rect r, void *user) {
    const switch_paint *s = user;
    const yc_palette *p = ui_pal();
    cui_rect track = { r.x + (r.w - SWITCH_W) / 2, roundf(r.y + (r.h - SWITCH_H) / 2), SWITCH_W, SWITCH_H };
    float radius = track.h / 2;
    cui_draw_rect(ui, track, CUI_CORNERS(radius), ui_c(p->switch_off));
    if (s->t > 0) cui_draw_rect(ui, track, CUI_CORNERS(radius), ui_c(yc_alpha(p->accent_fill, p->accent_fill.a * s->t)));
    if (s->hovered) cui_draw_rect(ui, track, CUI_CORNERS(radius), ui_c(yc_alpha(p->hover, p->hover.a * 0.6f)));
    float knob = track.h - 4, left = track.x + 2;
    float x = left + (track.x + track.w - 2 - knob - left) * s->t;
    cui_draw_rect(ui, (cui_rect){ x, track.y + 2, knob, knob }, CUI_CORNERS(knob / 2), ui_c(p->switch_knob));
}

bool kit_switch(cui_ctx *ui, const char *id, bool on) {
    char aid[96];
    yc_snprintf(aid, sizeof aid, "%s-slide", id);
    switch_paint s = { cui_animate_spring(ui, cui_make_id(ui, aid), on ? 1.0f : 0.0f, 0.14f, 0), ui_hovering(ui, id) };
    /* the hit area a ring larger than the switch, as Winc's */
    bool clicked = ui_painted(ui, id, CUI_PX(SWITCH_W + 12), CUI_PX(SWITCH_H + 12), paint_switch, &s, sizeof s).clicked;
    if (s.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return clicked;
}

/* ---- the stepper: − value + ---- */

typedef struct { char value[24]; int hovered; bool at_min, at_max; } stepper_paint;

static void paint_stepper(cui_ctx *ui, cui_rect r, void *user) {
    const stepper_paint *s = user;
    const yc_palette *p = ui_pal();
    for (int i = 0; i < 2; i++) {
        cui_rect b = { i ? r.x + r.w - STEP_W : r.x, r.y, STEP_W, r.h };
        bool enabled = i ? !s->at_max : !s->at_min;
        if (enabled && s->hovered == i) cui_draw_rect(ui, b, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
        yc_color c = enabled ? p->text_muted : yc_alpha(p->text_dim, p->text_dim.a * 0.5f);
        float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        cui_draw_rect(ui, (cui_rect){ cx - 4, cy - 0.6f, 8, 1.2f }, CUI_CORNERS(0.6f), ui_c(c));
        if (i) cui_draw_rect(ui, (cui_rect){ cx - 0.6f, cy - 4, 1.2f, 8 }, CUI_CORNERS(0.6f), ui_c(c));
    }
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, s->value, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ roundf(r.x + (r.w - w) / 2), ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(p->text), s->value, -1);
}

bool kit_stepper(cui_ctx *ui, const char *id, int *value, int min, int max, int step) {
    stepper_paint s;
    memset(&s, 0, sizeof s);
    yc_snprintf(s.value, sizeof s.value, "%d", *value);
    s.at_min = *value <= min;
    s.at_max = *value >= max;
    s.hovered = -1;
    cui_rect last = cui_get_rect(ui, cui_make_id(ui, id));
    if (ui_hovering(ui, id) && last.w > 0) {
        float mx = cui_mouse_pos(ui).x;
        s.hovered = mx < last.x + STEP_W ? 0 : mx >= last.x + last.w - STEP_W ? 1 : -1;
    }
    cui_canvas_result r = ui_painted(ui, id, CUI_PX(2 * STEP_W + STEP_VALUE_W), CUI_PX(CONTROL_H), paint_stepper, &s, sizeof s);
    if (s.hovered >= 0) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (!r.clicked || s.hovered < 0) return false;
    int v = *value + (s.hovered ? step : -step);
    if (v < min) v = min;
    if (v > max) v = max;
    if (v == *value) return false;
    *value = v;
    return true;
}

/* ---- the segmented control ---- */

#define SEG_MAX 6

typedef struct { char labels[SEG_MAX][48]; int n, index, hovered; float seg_w, slot_x; } segmented_paint;

static void paint_segmented(cui_ctx *ui, cui_rect r, void *user) {
    const segmented_paint *s = user;
    const yc_palette *p = ui_pal();
    /* under it: the group's color (a setting row's) */
    uint32_t track = yc_over(yc_argb(p->group_bg), p->hover);
    cui_color raised, edge;
    kit_segment_colors(track, &raised, &edge);
    cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW + 2), ui_over(p->group_bg, p->hover));
    if (s->index >= 0) {
        cui_rect slot = { r.x + 2 + s->slot_x, r.y + 2, s->seg_w, r.h - 4 };
        cui_draw_rect(ui, slot, CUI_CORNERS(UI_RADIUS_ROW), edge);
        cui_draw_rect(ui, (cui_rect){ slot.x + 0.5f, slot.y + 0.5f, slot.w - 1, slot.h - 1 }, CUI_CORNERS(UI_RADIUS_ROW - 0.5f), raised);
    }
    yc_color track_c = yc_rgb_hex(track & 0xffffff);
    for (int i = 0; i < s->n; i++) {
        cui_rect seg = { r.x + 2 + (float)i * (s->seg_w + SEGMENT_GAP), r.y + 2, s->seg_w, r.h - 4 };
        bool sel = i == s->index, hov = i == s->hovered;
        if (hov && !sel) cui_draw_rect(ui, seg, CUI_CORNERS(UI_RADIUS_ROW), ui_over(track_c, p->hover));
        float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, s->labels[i], -1).width;
        bool cut = w > seg.w - 8;   /* (kit_segmented_in, narrower than its labels: each clipped to its segment) */
        if (cut) cui_push_clip(ui, (cui_rect){ seg.x + 4, seg.y, seg.w - 8, seg.h });
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ roundf(cut ? seg.x + 4 : seg.x + (seg.w - w) / 2), ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, seg.y, seg.h) },
                      ui_c(sel || hov ? p->text : p->text_muted), s->labels[i], -1);
        if (cut) cui_pop_clip(ui);
    }
}

bool kit_segmented(cui_ctx *ui, const char *id, const char *const *labels, int n, int *index) { return kit_segmented_in(ui, id, labels, n, index, 0); }

bool kit_segmented_in(cui_ctx *ui, const char *id, const char *const *labels, int n, int *index, float most) {
    segmented_paint s;
    memset(&s, 0, sizeof s);
    s.n = n > SEG_MAX ? SEG_MAX : n;
    s.index = *index;
    s.hovered = -1;
    float widest = 0;
    for (int i = 0; i < s.n; i++) {
        yc_snprintf(s.labels[i], sizeof s.labels[i], "%s", labels[i]);
        float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, s.labels[i], -1).width;
        if (w > widest) widest = w;
    }
    s.seg_w = roundf(widest + 2 * SEGMENT_PAD);
    float total = (float)s.n * s.seg_w + (float)(s.n - 1) * SEGMENT_GAP + 4;
    if (most > 0 && total > most && s.n > 0) {   /* the segments share what there is (their labels clipped) */
        s.seg_w = floorf((most - 4 - (float)(s.n - 1) * SEGMENT_GAP) / (float)s.n);
        if (s.seg_w < 16) s.seg_w = 16;
        total = (float)s.n * s.seg_w + (float)(s.n - 1) * SEGMENT_GAP + 4;
    }
    char aid[96];
    yc_snprintf(aid, sizeof aid, "%s-slide", id);
    s.slot_x = cui_animate_spring(ui, cui_make_id(ui, aid), (float)(s.index < 0 ? 0 : s.index) * (s.seg_w + SEGMENT_GAP), 0.16f, 0);
    cui_rect last = cui_get_rect(ui, cui_make_id(ui, id));
    if (ui_hovering(ui, id) && last.w > 0) {
        int i = (int)floorf((cui_mouse_pos(ui).x - last.x - 2) / (s.seg_w + SEGMENT_GAP));
        s.hovered = i >= 0 && i < s.n ? i : -1;
    }
    cui_canvas_result r = ui_painted(ui, id, CUI_PX(total), CUI_PX(CONTROL_H), paint_segmented, &s, sizeof s);
    if (s.hovered >= 0) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (!r.clicked || s.hovered < 0 || s.hovered == *index) return false;
    *index = s.hovered;
    return true;
}

/* ---- the select: a value and up-down arrows, its choices in a menu ---- */

typedef struct { char text[96]; bool hovered, open; } select_paint;

static void paint_select(cui_ctx *ui, cui_rect r, void *user) {
    const select_paint *s = user;
    const yc_palette *p = ui_pal();
    if (s->hovered || s->open) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    float ax = r.x + r.w - 8 - 3, cy = r.y + r.h / 2;   /* Winc's up_down arrows at the right */
    ui_icon_chevron(ui, ax, cy - 3, 4.5f, -1.57079633f, ui_c(p->text_dim));
    ui_icon_chevron(ui, ax, cy + 3, 4.5f, 1.57079633f, ui_c(p->text_dim));
    float room = r.w - 10 - 8 - 16;
    char shown[96];
    ui_fit_text(ui, CUI_FONT_BODY, UI_FONT, s->text, room, false, shown, sizeof shown);
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, shown, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x + 10 + room - w, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(p->text_muted), shown, -1);
}

#define SELECT_FIELD_H 34.0f   /* a framed input's height (a dialog's form) */

typedef struct { char text[160]; bool hovered, open; } select_field_paint;

static void paint_select_field(cui_ctx *ui, cui_rect r, void *user) {
    const select_field_paint *s = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect_border(ui, r, CUI_CORNERS(UI_RADIUS_ROW), s->hovered || s->open ? ui_over(p->editor_bg, p->hover) : ui_c(p->editor_bg),
                         s->open ? ui_c(p->accent) : ui_c(p->border), 1.0f);
    float room = r.w - 12 - 30;
    char shown[160];
    ui_fit_text(ui, CUI_FONT_BODY, UI_FONT, s->text, room, false, shown, sizeof shown);
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x + 12, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(p->text), shown, -1);
    ui_icon_chevron(ui, r.x + r.w - 16, r.y + r.h / 2, 5.0f, 1.57079633f, ui_c(p->text_dim));
}

bool kit_select_field_begin(cui_ctx *ui, const char *id, const char *value) {
    char mid[96];
    yc_snprintf(mid, sizeof mid, "%s-menu", id);
    select_field_paint s;
    memset(&s, 0, sizeof s);
    yc_snprintf(s.text, sizeof s.text, "%s", value ? value : "");
    s.hovered = ui_hovering(ui, id);
    s.open = cui_popover_is_open(ui, mid);
    if (ui_painted(ui, id, CUI_FILL, CUI_PX(SELECT_FIELD_H), paint_select_field, &s, sizeof s).clicked) cui_popover_toggle(ui, mid);
    if (s.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    cui_rect at = cui_last_rect(ui);
    return kit_menu_begin_ex(ui, mid, &(kit_menu_opts){ .placement = CUI_PLACE_BOTTOM_START, .width = at.w > 160 ? at.w : 160 });
}

bool kit_select(cui_ctx *ui, const char *id, const char *const *labels, int n, int *index, float width) {
    char mid[96];
    yc_snprintf(mid, sizeof mid, "%s-menu", id);
    select_paint s;
    memset(&s, 0, sizeof s);
    yc_snprintf(s.text, sizeof s.text, "%s", *index >= 0 && *index < n ? labels[*index] : "");
    s.hovered = ui_hovering(ui, id);
    s.open = cui_popover_is_open(ui, mid);
    if (ui_painted(ui, id, CUI_PX(width > 0 ? width : 150), CUI_PX(CONTROL_H), paint_select, &s, sizeof s).clicked) cui_popover_toggle(ui, mid);
    if (s.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    bool changed = false;
    kit_menu(ui, mid, .placement = CUI_PLACE_BOTTOM_END, .width = width > 160 ? width : 160) {
        for (int i = 0; i < n; i++)
            if (kit_menu_item(ui, labels[i], .checked = i == *index) && i != *index) { *index = i; changed = true; }
    }
    return changed;
}

/* ---- a date range: the select's look, a popover of presets and months ---- */

static const int MONTH_SHORT[12] = { TR_cal_month_short_1, TR_cal_month_short_2, TR_cal_month_short_3, TR_cal_month_short_4, TR_cal_month_short_5,
                                     TR_cal_month_short_6, TR_cal_month_short_7, TR_cal_month_short_8, TR_cal_month_short_9, TR_cal_month_short_10,
                                     TR_cal_month_short_11, TR_cal_month_short_12 };

const char *kit_month_short(int m) { return yc_tr(MONTH_SHORT[((m % 12) + 12) % 12]); }

void kit_cui_strings(cui_ctx *ui) {
    static cui_strings t;
    static int built = -1;
    if (built != yc_tr_locale()) {   /* (TR's text is static a language: the pointers stay good) */
        static const int M[12] = { TR_cal_month_1, TR_cal_month_2, TR_cal_month_3, TR_cal_month_4, TR_cal_month_5, TR_cal_month_6,
                                   TR_cal_month_7, TR_cal_month_8, TR_cal_month_9, TR_cal_month_10, TR_cal_month_11, TR_cal_month_12 };
        static const int W[7] = { TR_cal_weekday_1, TR_cal_weekday_2, TR_cal_weekday_3, TR_cal_weekday_4, TR_cal_weekday_5, TR_cal_weekday_6, TR_cal_weekday_7 };
        memset(&t, 0, sizeof t);
        for (int i = 0; i < 12; i++) { t.month[i] = yc_tr(M[i]); t.month_short[i] = yc_tr(MONTH_SHORT[i]); }
        for (int i = 0; i < 7; i++) t.weekday_min[i] = yc_tr(W[i]);   /* (the others: CUI's English; no CUI part ycode uses shows them) */
        t.today = TR(cal_today);
        t.month_year = TR(cal_month_year);
        t.prev_month = TR(cal_prev_month);
        t.next_month = TR(cal_next_month);
        t.details = TR(md_details);   /* (the Markdown preview's <details> with no <summary>) */
        t.unchanged_line = TR(git_unchanged_line);   /* (a diff's folded rows) */
        t.unchanged_lines = TR(git_unchanged_lines);
        t.files_back = TR(files_back);   /* (the folder browser: a remote environment's "Add a project folder") */
        t.files_forward = TR(files_forward);
        t.files_up = TR(files_up);
        t.files_reload = TR(files_reload);
        t.files_filter = TR(files_filter);
        t.files_name = TR(files_name);
        t.files_modified = TR(files_modified);
        t.files_size = TR(files_size);
        t.files_unreadable = TR(files_unreadable);
        t.files_no_match = TR(files_no_match);
        t.files_empty = TR(files_empty);
        built = yc_tr_locale();
    }
    cui_set_strings(ui, &t);
}

typedef struct { cui_date_range draft; int opens; bool was_open; } range_state;

void kit_date_range_open(cui_ctx *ui, const char *id) {
    char mid[96];
    yc_snprintf(mid, sizeof mid, "%s-pop", id);
    cui_popover_open(ui, mid);
}

#define RANGE_MONTH_W (7 * 36 + 28)   /* a month of CUI's range calendar, with its padding */
#define RANGE_PRESETS_W 140.0f

int kit_date_range(cui_ctx *ui, const char *id, const char *text, const char *tip, cui_date_range *range, const kit_range_preset *presets, int n) {
    char mid[96];
    yc_snprintf(mid, sizeof mid, "%s-pop", id);
    select_paint s;
    memset(&s, 0, sizeof s);
    yc_snprintf(s.text, sizeof s.text, "%s", text ? text : "");
    s.hovered = ui_hovering(ui, id);
    s.open = cui_popover_is_open(ui, mid);
    float w = ceilf(cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, s.text, -1).width) + 10 + 8 + 16 + 2;
    if (ui_painted(ui, id, CUI_PX(w < 90 ? 90 : w), CUI_PX(CONTROL_H), paint_select, &s, sizeof s).clicked) cui_popover_toggle(ui, mid);
    if (s.hovered) {
        cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (tip && !s.open) kit_tooltip(ui, tip, 0);
    }
    range_state *st = cui_state(ui, cui_make_id(ui, mid), sizeof *st);
    bool open = cui_popover_is_open(ui, mid);
    if (open && !st->was_open) { st->draft = *range; st->opens++; }   /* opened: the months start on the range shown */
    st->was_open = open;
    int ret = -1;
    float vw = cui_viewport_size(ui).x;
    int months = vw >= RANGE_PRESETS_W + 2 * RANGE_MONTH_W + 24 + 48 ? 2 : 1;   /* two months side by side when the window has room */
    kit_popover(ui, mid, .placement = CUI_PLACE_BOTTOM_START, .pad = 6, .max_height = 460) {
        cui_row(ui, .gap = 6, .align = CUI_ALIGN_START) {
            cui_column(ui, .width = CUI_PX(RANGE_PRESETS_W), .pad_top = 44) {   /* (level with the months' first row) */
                for (int i = 0; i < n; i++) {
                    cui_push_id_int(ui, i);
                    if (kit_menu_item(ui, presets[i].label, .checked = presets[i].checked)) ret = i;
                    cui_pop_id(ui);
                }
            }
            cui_column(ui, .pad = 6) {
                cui_push_id_int(ui, st->opens);   /* (a new calendar each opening: no half-picked range left from before) */
                if (cui_range_calendar(ui, "months", &st->draft, months) && st->draft.start.year && st->draft.end.year) { *range = st->draft; ret = n; }
                cui_pop_id(ui);
            }
        }
    }
    if (ret >= 0) cui_popover_close(ui, mid);
    return ret;
}

/* ---- the modal card ---- */

bool kit_modal_begin_ex(cui_ctx *ui, const char *id, bool *open, const kit_modal_opts *o) {
    const yc_palette *p = ui_pal();
    return cui_modal_begin(ui, id, open, &(cui_modal_opts){ .width = o->width, .height = o->height, .margin = 32, .radius = UI_RADIUS_CARD,
                                                            .bg = ui_c(p->editor_bg), .border_color = ui_c(p->popup_border),
                                                            .scrim = ui_c(p->scrim_strong) });   /* Winc's settings: scrim_strong */
}

void kit_modal_end(cui_ctx *ui) { cui_modal_end(ui); }

/* ---- a page's sections and their rows ----
 * A section: its title over a box in the group color; rows in it with a separator between them
 * inset 14 from the box's edges. The row's name at the left (a description under it makes it 54
 * high), what changes it at the right. */

static struct { int rows; bool in; } SEC;

void kit_section_begin(cui_ctx *ui, const char *title) {
    const yc_palette *p = ui_pal();
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL });
    if (title && *title)
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(TITLE_H), .align = CUI_ALIGN_CENTER) { kit_text(ui, title, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .bg = ui_c(p->group_bg), .radius = UI_RADIUS_CARD });
    SEC.rows = 0;
    SEC.in = true;
}

void kit_section_head_begin(cui_ctx *ui, const char *title) {
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL });
    cui_row_begin(ui, &(cui_box){ .width = CUI_FILL, .min_height = TITLE_H, .align = CUI_ALIGN_CENTER, .gap = 8 });
    cui_row(ui, .width = CUI_FILL) { kit_text(ui, title ? title : "", .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
}

void kit_section_head_end(cui_ctx *ui) {
    cui_box_end(ui);
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .bg = ui_c(ui_pal()->group_bg), .radius = UI_RADIUS_CARD });
    SEC.rows = 0;
    SEC.in = true;
}

void kit_section_end(cui_ctx *ui) {
    cui_box_end(ui);
    cui_box_end(ui);
    SEC.in = false;
}

static void paint_rule(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, (cui_rect){ r.x + INSET, r.y, r.w - 2 * INSET, 1 }, CUI_CORNERS(0), ui_c(ui_pal()->separator));
}

typedef struct { bool hovered; } reset_paint;

static void paint_reset(cui_ctx *ui, cui_rect r, void *user) {
    const reset_paint *s = user;
    const yc_palette *p = ui_pal();
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x + 4, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(s->hovered ? p->accent : p->text_dim),
                  TR(settings_reset), -1);
}

static bool reset_clicked;

static void paint_setting_avatar(cui_ctx *ui, cui_rect r, void *user) { kit_paint_avatar(ui, user, r.x + r.w / 2, r.y + r.h / 2, r.w - 2); }

/* the rule between a section's rows, before every one but the first */
static void section_rule(cui_ctx *ui) {
    if (SEC.rows++ > 0) {   /* an id each, counted over the frame: rules of one id in a page (CUI's warning) */
        static uint64_t frame;
        static int rules;
        if (frame != (uint64_t)cui_frame_count(ui)) { frame = (uint64_t)cui_frame_count(ui); rules = 0; }
        cui_push_id_int(ui, ++rules);
        cui_canvas(ui, "kit-rule", CUI_FILL, CUI_PX(1), paint_rule, NULL, 0);
        cui_pop_id(ui);
    }
}

/* a section with nothing in it yet: one row as tall as a setting's, the sentence where a label would be (wrapping, muted) */
void kit_setting_empty(cui_ctx *ui, const char *text) {
    section_rule(ui);
    cui_row(ui, .width = CUI_FILL, .min_height = ROW_H, .align = CUI_ALIGN_CENTER, .pad_left = INSET, .pad_right = INSET, .pad_top = 10, .pad_bottom = 10) {
        kit_text(ui, text, .tone = KIT_TONE_MUTED, .fill = true);
    }
}

/* a sentence about the section's rows, inside its box: padded as a row is, small and dim */
void kit_section_note(cui_ctx *ui, const char *text) {
    section_rule(ui);
    cui_row(ui, .width = CUI_FILL, .pad_left = INSET, .pad_right = INSET, .pad_top = 10, .pad_bottom = 10) {
        kit_text(ui, text, .small = true, .tone = KIT_TONE_DIM, .fill = true);
    }
}

bool kit_setting_begin_ex(cui_ctx *ui, const char *id, const char *label, const kit_setting_opts *o) {
    section_rule(ui);
    bool tall = o->description && *o->description;
    cui_push_id(ui, id);
    cui_row_begin(ui, &(cui_box){ .width = CUI_FILL, .height = o->height > 0 ? CUI_PX(o->height) : tall ? CUI_FIT : CUI_PX(ROW_H), .align = CUI_ALIGN_CENTER,
                                  .pad_left = INSET, .pad_right = INSET - 6, .pad_top = tall ? 8 : 0, .pad_bottom = tall ? 8 : 0, .gap = 16 });
    if (o->avatar && o->avatar->on) ui_painted(ui, "kit-avatar", CUI_PX(24), CUI_PX(24), paint_setting_avatar, o->avatar, sizeof *o->avatar);   /* a role's row */
    cui_column(ui, .width = CUI_FILL, .gap = 2) {
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
            kit_text(ui, label, .nowrap = true);
            reset_clicked = false;
            if (o->reset) {
                reset_paint rp = { ui_hovering(ui, "kit-reset") };
                float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, TR(settings_reset), -1).width + 8;
                reset_clicked = ui_painted(ui, "kit-reset", CUI_PX(w), CUI_PX(20), paint_reset, &rp, sizeof rp).clicked;
                if (rp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
            }
        }
        if (tall) kit_text(ui, o->description, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    }
    return true;
}

bool kit_setting_end(cui_ctx *ui) {
    cui_box_end(ui);
    cui_pop_id(ui);
    bool r = reset_clicked;
    reset_clicked = false;
    return r;
}

/* ---- a page list's rows ---- */

typedef struct { char label[64]; const char *icon; bool selected, hovered; } nav_paint;

static void paint_nav(cui_ctx *ui, cui_rect r, void *user) {
    const nav_paint *n = user;
    const yc_palette *p = ui_pal();
    if (n->selected) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_TAB), ui_c(p->selected_inactive));
    else if (n->hovered) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_TAB), ui_c(p->hover));
    if (n->icon) cui_draw_icon(ui, n->icon, (cui_rect){ r.x + 8, r.y + (r.h - 16) / 2, 16, 16 }, 15, ui_c(p->text_muted));
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x + 32, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(p->text), n->label, -1);
}

bool kit_nav_item(cui_ctx *ui, const char *id, const char *label, const char *icon, bool selected) {
    nav_paint n;
    memset(&n, 0, sizeof n);
    yc_snprintf(n.label, sizeof n.label, "%s", label);
    n.icon = icon;
    n.selected = selected;
    n.hovered = ui_hovering(ui, id);
    return ui_painted(ui, id, CUI_FILL, CUI_PX(NAV_ROW), paint_nav, &n, sizeof n).clicked;
}

/* ---- fields and small pieces of a page ---- */

typedef struct { bool focused; } search_box_paint;

static void paint_search_icon(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    ui_icon_search(ui, r.x + r.w / 2, r.y + r.h / 2, 0.86f, ui_c(ui_pal()->text_dim));
}

/* Winc's settings search: the editor's color, an accent ring with the keyboard, else a thin border;
 * the magnifier at the left */
int kit_search_field(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *placeholder, bool autofocus, bool *focused) {
    const yc_palette *p = ui_pal();
    bool f = cui_focused_id(ui) == cui_make_id(ui, id) && cui_window_focused(ui);
    int r = 0;
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(CONTROL_H), .align = CUI_ALIGN_CENTER, .radius = UI_RADIUS_ROW, .bg = ui_c(p->editor_bg),
            .border = f ? 1.5f : 1.0f, .border_color = ui_c(f ? p->accent : p->border), .pad_left = 4, .pad_right = 8, .gap = 2) {
        cui_canvas(ui, "kit-search-icon", CUI_PX(20), CUI_FILL, paint_search_icon, NULL, 0);
        r = cui_input(ui, id, buf, cap, .bare = true, .placeholder = placeholder, .height = 20, .width = CUI_FILL, .autofocus = autofocus);
    }
    if (focused) *focused = f;
    return r;
}

typedef struct { char keys[40]; } keycap_paint;

static void paint_keycap(cui_ctx *ui, cui_rect r, void *user) {
    const keycap_paint *k = user;
    const yc_palette *p = ui_pal();
    cui_rect chip = { r.x, roundf(r.y + (r.h - 20) / 2), r.w, 20 };
    cui_draw_rect(ui, chip, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->selected_inactive));
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ chip.x + 7, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, chip.y, chip.h) }, ui_c(p->text_muted), k->keys, -1);
}

void kit_keycap(cui_ctx *ui, const char *keys) {
    keycap_paint k;
    yc_snprintf(k.keys, sizeof k.keys, "%s", keys ? keys : "");
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, k.keys, -1).width + 14;
    cui_canvas(ui, "kit-keycap", CUI_PX(w), CUI_PX(24), paint_keycap, &k, sizeof k);
}

void kit_title(cui_ctx *ui, const char *text) {
    cui_text(ui, text ? text : "", .size = UI_FONT + 7, .font = CUI_FONT_MEDIUM, .color = ui_c(ui_pal()->text), .nowrap = true);
}

typedef struct { char text[128]; bool hovered; } link_paint;

static void paint_link(cui_ctx *ui, cui_rect r, void *user) {
    const link_paint *l = user;
    const yc_palette *p = ui_pal();
    if (l->hovered) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x + 8, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(p->text_muted), l->text, -1);
}

bool kit_link(cui_ctx *ui, const char *id, const char *text) {
    link_paint l;
    memset(&l, 0, sizeof l);
    yc_snprintf(l.text, sizeof l.text, "%s", text ? text : "");
    l.hovered = ui_hovering(ui, id);
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, l.text, -1).width + 16;
    bool clicked = ui_painted(ui, id, CUI_PX(w), CUI_PX(CONTROL_H), paint_link, &l, sizeof l).clicked;
    if (l.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return clicked;
}

void kit_side_panel_begin(cui_ctx *ui, float width) {
    cui_column_begin(ui, &(cui_box){ .width = CUI_PX(width), .height = CUI_FILL, .bg = ui_c(ui_pal()->group_bg), .pad_left = 8, .pad_right = 8,
                                     .radius_tl = UI_RADIUS_CARD, .radius_bl = UI_RADIUS_CARD });   /* the card's left corners */
}

void kit_side_panel_end(cui_ctx *ui) { cui_box_end(ui); }

typedef struct { char a[64], b[96]; } crumb_paint;

static void paint_crumb(cui_ctx *ui, cui_rect r, void *user) {
    const crumb_paint *c = user;
    const yc_palette *p = ui_pal();
    float top = ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h);
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x, top }, ui_c(p->text_muted), c->a, -1);
    float x = r.x + cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, c->a, -1).width;
    ui_icon_chevron(ui, x + 10, r.y + r.h / 2, 6.5f, 0, ui_c(p->text_dim));
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ x + 20, top }, ui_c(p->text), c->b, -1);
}

void kit_breadcrumb(cui_ctx *ui, const char *first, const char *second) {
    crumb_paint c;
    yc_snprintf(c.a, sizeof c.a, "%s", first ? first : "");
    yc_snprintf(c.b, sizeof c.b, "%s", second ? second : "");
    cui_canvas(ui, "kit-crumb", CUI_FILL, CUI_PX(CONTROL_H), paint_crumb, &c, sizeof c);
}

/* the file browser's list while its lister has not answered: skeleton rows (at once on the first folder; past
 * 150 ms on a later one, CUI holding the rows it had until then) */
static void folder_browser_waiting(cui_ctx *ui, void *user, double since, bool first) {
    (void)user;
    kit_skeleton(ui, "fb-wait", 6, 30, 12, first ? KIT_AT_ONCE(since) : since);
}

cui_file_browser_result kit_file_browser_ex(cui_ctx *ui, const char *id, char *path, size_t cap, const kit_file_browser_opts *o) {
    return cui_file_browser(ui, id, path, cap, .height = o->fill ? CUI_FILL : CUI_PX(o->height > 0 ? o->height : 300), .folders_only = o->folders_only,
                            .filter = o->filter, .names_only = !o->dates && o->folders_only, .no_size = o->folders_only,
                            .no_places = !o->places || o->place_count <= 0, .place_list = o->places, .place_list_count = o->place_count,
                            .hidden = o->hidden, .list = o->list, .list_user = o->list_user, .max_entries = o->max_entries,
                            .waiting = folder_browser_waiting);
}
