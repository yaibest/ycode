/* The conversation that does an item of a project's list of work (docs/design/lead/outcomes.md OC4): in its header whose it is, the way back to the main
 * conversation; under that a line of how it is and how far, which unfolds what is wanted and what became of it (workview.c); over its message box what it
 * asks of the person (workcards.c), nowhere else. A request of the conversation's own is that one's card, and one they took over says so itself (chat.c). */
#include "ui/views/lead_internal.h"
#include "ui/views/threadlist_internal.h"
#include "proto/link.h"
#include <math.h>
#include <string.h>

#define LINE_H 34.0f
#define SIDE 18.0f           /* as the header's title */
#define SHARE 0.45f          /* of the pane: what is unfolded, what is asked have so much at most, past it their own scroll; and the conversation keeps TALK */
#define TALK 160.0f
#define LEAST 84.0f
#define GUESS 120.0f         /* a card not measured yet */
#define CRUMB_MOST 200.0f    /* the project's name in the header */
#define NARROW 460.0f        /* the line without the words at its right */

static struct { int64_t item; bool open; float used; } H;   /* whose is unfolded; used: the card's height the last frame */
void lead_head_forget(void) { memset(&H, 0, sizeof H); }

static struct { int64_t card; float shown, whole; bool open; } T;   /* self test */
int64_t ui_lead_test_card(float *shown, float *whole) { *shown = T.shown; *whole = T.whole; return T.card; }
bool ui_lead_test_unfolded(void) { return T.open; }
void ui_lead_test_unfold(bool open) { H.open = open; }

/* the item whose conversation is drawn, NULL none is, or it is not here yet */
static const ui_work *shown_item(const lead_view **v, const ui_work_whole **whole) {
    *v = lead_page_view();
    *whole = NULL;
    if (!*v || (*v)->at <= 0) return NULL;
    if (H.item != (*v)->at) { memset(&H, 0, sizeof H); H.item = (*v)->at; }
    *whole = ui_work_use((*v)->at, NULL);
    const ui_work *w = (*v)->list ? ui_work_in((*v)->list, (*v)->at) : NULL;
    return w ? w : *whole && (*whole)->w.id ? &(*whole)->w : NULL;
}

/* ---- in the header ---- */
typedef struct { char s[200]; bool hovered; } crumb_paint;
static void paint_crumb(cui_ctx *ui, cui_rect r, void *user) {
    const crumb_paint *c = user;
    ui_faded_text(ui, r.x, r.x + r.w, r, KIT_FONT, c->hovered ? kit_pal()->text : kit_pal()->text_muted, kit_pal()->editor_bg, c->s);
}

bool ui_lead_title(cui_ctx *ui, const ui_thread *t) {
    const lead_view *v = lead_page_view();
    if (!v || !v->p || t->is_draft) return false;
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 7) {
        if (v->at <= 0) {   /* the main one: by the project's name */
            kit_text(ui, v->p->name ? v->p->name : "", .medium = true, .nowrap = true);
            kit_text(ui, TR(lead_main), .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
        } else {
            crumb_paint c;
            memset(&c, 0, sizeof c);
            yb_snprintf(c.s, sizeof c.s, "%s", v->p->name ? v->p->name : "");
            c.hovered = kit_hovering(ui, "lead-crumb");
            const float w = ceilf(cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, c.s, -1).width) + 1;
            const bool back = kit_painted(ui, "lead-crumb", CUI_PX(w < CRUMB_MOST ? w : CRUMB_MOST), CUI_PX(24), paint_crumb, &c, sizeof c).clicked;
            if (c.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, v->l && v->l->keeper ? TR(lead_to_main) : TR(lead_open), UI_K_NONE); }
            kit_text(ui, "\xe2\x80\xba", .tone = KIT_TONE_DIM, .nowrap = true);
            kit_text(ui, t->title ? t->title : "", .medium = true, .nowrap = true, .fill = true);
            if (back) ui_lead_open(v->project);
        }
    }
    return true;
}

/* ---- how it is, and how far ---- */
typedef struct { char says[420], more[80]; lead_mark mark; int at, of; float turn; bool hovered, warn; } line_paint;
static void paint_line(cui_ctx *ui, cui_rect r, void *user) {
    const line_paint *l = user;
    const kit_palette *p = kit_pal();
    if (l->hovered) cui_draw_rect(ui, (cui_rect){ r.x - 8, r.y + 4, r.w + 8, r.h - 8 }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(kit_item_color(false, false, true)));
    const kit_color below = l->hovered ? kit_item_color(false, false, true) : p->editor_bg;
    lead_mark_draw(ui, (cui_rect){ r.x, r.y, 14, r.h }, &l->mark);
    float right = r.x + r.w - 8;
    kit_icon_chevron(ui, right - 4, r.y + r.h / 2, 6, l->turn * 1.57079633f, kit_c(p->text_dim));
    right -= 16;
    if (r.w > NARROW) {
        const float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, l->more, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(l->hovered ? p->text : p->text_muted), l->more, -1);
        right -= w + 14;
    }
    if (l->of) {
        lead_pips(ui, (cui_rect){ r.x, r.y, right - r.x, r.h }, l->at, l->of);
        right -= lead_pips_w(ui, l->of) + 12;
    }
    ui_faded_text(ui, r.x + 22, right, r, KIT_FONT_SMALL, l->warn ? p->warning : p->text, below, l->says);
}

static void line(cui_ctx *ui, const lead_view *v, const ui_work *w, float turn) {
    const bool wait = lead_sent(ui, v, w->id), over = yc_work_over(w->state);
    line_paint l;
    memset(&l, 0, sizeof l);
    lead_how(v, w, l.says, sizeof l.says);
    if (over && w->ended) {
        char day[40], hm[16];
        lead_day(w->ended, day, sizeof day);
        lead_time(w->ended, hm, sizeof hm);
        yb_snprintf(l.says + strlen(l.says), sizeof l.says - strlen(l.says), " \xc2\xb7 %s %s", day, hm);
    }
    yb_snprintf(l.more, sizeof l.more, "%s", TR(lead_about));
    l.mark = lead_mark_of(w);
    l.at = w->at;
    l.of = over ? 0 : w->steps;
    l.turn = turn;
    l.warn = lead_asks(w) && w->why != YC_WAIT_TAKEN;
    l.hovered = kit_hovering(ui, "lead-line");
    if (!l.mark.icon) kit_wake_anim(ui, UI_STATE_FPS);
    if (kit_painted(ui, "lead-line", CUI_FILL, CUI_PX(LINE_H), paint_line, &l, sizeof l).clicked) H.open = !H.open;
    if (l.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (w->state == YC_WORK_DONE && w->why == YC_WAIT_LOOK && !lead_asks(w) && kit_button(ui, "lead-fine", TR(lead_fine), KIT_BUTTON_TINTED, !wait)) ui_work_send(v->project, YC_WORKCMD_LOOKED, w->id, NULL);
    if (w->state == YC_WORK_DONE && w->why == YC_WAIT_MERGE && !lead_asks(w) && kit_button(ui, "lead-merge", TR(lead_merge), KIT_BUTTON_TINTED, !wait)) ui_work_merge(v->project, w->id, false);
    if (!over && v->list) kit_dropdown(ui, "lead-more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .placement = CUI_PLACE_BOTTOM_END, .width = 200) { lead_menu(ui, v, w); }
}

void ui_lead_line(cui_ctx *ui, const ui_thread *t) {
    const lead_view *v;
    const ui_work_whole *whole;
    const ui_work *w = shown_item(&v, &whole);
    T.open = false;
    if (!v || v->at <= 0) return;
    cui_push_id(ui, "lead-head");
    cui_push_id_int(ui, (int)v->at);
    if (w && w->thread && w->thread != t->id) {   /* it did it, until somebody else was given it */
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(LINE_H), .pad_x = SIDE, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(lead_elsewhere), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
            if (lead_can_open(w->thread) && kit_button(ui, "lead-there", TR(lead_open_thread), KIT_BUTTON_GHOST, true)) lead_show_thread(w->thread);
        }
    } else {
        const bool open = H.open && w;
        const float k = kit_fold_progress(ui, "lead-about", open);
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(LINE_H), .pad_left = SIDE, .pad_right = 8, .gap = 4, .align = CUI_ALIGN_CENTER) { if (w) line(ui, v, w, k); }
        const float had = cui_scroll_get(ui, "lead-fields").content_h, most = fmaxf((t->pane_h > 0 ? t->pane_h : 600) * SHARE, LEAST), tall = fminf(had > 0 ? had : most, most);
        if (kit_fold_begin(ui, k, open, tall)) {
            cui_scroll(ui, .id = "lead-fields", .width = CUI_FILL, .height = CUI_PX(tall), .fade_edges = had > most) {
                cui_column(ui, .width = CUI_FILL, .max_width = UI_CONTENT_WIDTH, .pad_x = SIDE, .pad_top = 6, .pad_bottom = 16, .gap = 14) {
                    if (whole && whole->w.id) lead_item_fields(ui, v, whole, true);
                    else ui_res_wait(ui, NULL, "lead-wait", 4, 24, 0);
                }
            }
            kit_fold_end(ui);
        }
        T.open = open && whole;
    }
    kit_separator(ui);
    cui_pop_id(ui);
    cui_pop_id(ui);
}

/* ---- what it asks ---- */
void ui_lead_asks(cui_ctx *ui, const ui_thread *t) {
    const lead_view *v;
    const ui_work_whole *whole;
    const ui_work *w = shown_item(&v, &whole);
    T.card = 0;
    if (!v || v->at <= 0) return;
    const bool here = w && w->thread == t->id && lead_asks(w) && w->why != YC_WAIT_PERMIT && w->why != YC_WAIT_TAKEN;
    cui_push_id(ui, "lead-asks");
    cui_push_id_int(ui, (int)v->at);
    /* as high as it is, at most a part of the pane, and never so high that the conversation has less than TALK (its room now is that and what this took the last frame) */
    const float had = cui_scroll_get(ui, "asks-card").content_h, k = kit_fold_progress(ui, "asks", here);
    float most = (t->pane_h > 0 ? t->pane_h : 600) * SHARE;
    if (t->view_h > 0 && t->view_h + H.used - TALK < most) most = t->view_h + H.used - TALK;
    if (most < LEAST) most = LEAST;
    const float tall = fminf(had > 0 ? had : GUESS, most);
    H.used = 0;
    if (kit_fold_begin(ui, k, here, tall)) {
        cui_scroll(ui, .id = "asks-card", .width = CUI_FILL, .height = CUI_PX(tall), .fade_edges = had > most) {
            if (here) lead_card(ui, v, w);
            else cui_box(ui, .width = CUI_FILL, .height = CUI_PX(tall)) {}   /* (answered: the room it had goes) */
        }
        kit_fold_end(ui);
        H.used = tall * k;
        if (here) { T.card = w->id; T.shown = H.used; T.whole = had; }
    }
    cui_pop_id(ui);
    cui_pop_id(ui);
}

const char *ui_lead_says_to(const ui_thread *t) {
    static char s[300];   /* (drawn after this returns) */
    const lead_view *v = lead_page_view();
    if (!v || (v->at <= 0 && !(v->l && v->l->keeper == t->id) && !t->draft_keeps)) return NULL;
    if (v->at <= 0) return TR(lead_say_main);
    char title[120];
    lead_cut(t->title, 90, title, sizeof title);
    TRF(s, sizeof s, lead_say_to, TS("title", title));
    return s;
}
