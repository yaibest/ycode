/* The record of a project's list (lead_internal.h): a week's numbers, then what happened, the last first, by day; or only what was decided for the
 * person, each with a way to change it. A row's height is known (one line or two), so only those in view are built; the older pages are asked
 * for as they are wanted. */
#include "ui/views/lead_internal.h"
#include "ui/views/threadlist_internal.h"
#include <stdlib.h>
#include <string.h>

#define PAGES 10           /* the core's 50 each: the older ones are not shown (an item's own record is in its view) */
#define LINES (PAGES * YC_LEAD_PAGE * 2 + 1)   /* each with a day over it, at worst */
#define ROW1 26.0f
#define ROW2 43.0f
#define DAY_H 28.0f
#define MORE_H 28.0f
#define TIME_X 50.0f       /* the text; its time from the edge on */

static struct { int64_t project; bool decided; int pages, week; } LG;
void lead_log_forget(void) { memset(&LG, 0, sizeof LG); }

/* ---- in words ---- */

const char *lead_note_says(const ui_lead_note *r, char *more, size_t cap) {
    const bool person = r->whose == YC_BY_PERSON;
    const char *text = yc_tr_core_rot(r->text);
    char n[24];
    more[0] = 0;
    switch (r->kind) {
    case YC_WL_ADDED: return r->n == YC_WORK_ADDED || r->n == YC_WORK_AGREED ? TR(lead_l_found) : TR(lead_l_added);
    case YC_WL_HANDED: return TR(lead_l_handed);
    case YC_WL_YES: return TR(lead_l_yes);
    case YC_WL_LATER: lead_cut(text, 400, more, cap); return TR(lead_l_later);
    case YC_WL_READY: return TR(lead_l_ready);
    case YC_WL_GO: return TR(lead_l_go);
    case YC_WL_STARTED: return TR(lead_l_started);
    case YC_WL_BACK:
        kit_count_text(n, sizeof n, (long long)r->n);
        if (r->n) TRF(more, cap, lead_doer_tokens, TS("n", n));
        return TR(lead_l_back);
    case YC_WL_STUCK: lead_cut(text, 400, more, cap); return TR(lead_l_stuck);
    case YC_WL_STOPPED: return TR(lead_l_stopped);
    case YC_WL_AGAIN: return TR(lead_l_again);
    case YC_WL_PASSED: lead_cut(text, 400, more, cap); return person ? TR(lead_l_passed_you) : TR(lead_l_passed);
    case YC_WL_RETURNED: lead_cut(text, 400, more, cap); return person ? TR(lead_l_returned_you) : TR(lead_l_returned);
    case YC_WL_LOOKED: return TR(lead_l_looked);
    case YC_WL_MERGED: lead_cut(text, 400, more, cap); return TR(lead_l_merged);
    case YC_WL_BROUGHT: {
        const int c = atoi(r->text);   /* (files in conflict) */
        if (c > 0) TRF(more, cap, lead_l_brought_conflicts, TN("n", (int)r->n), TN("files", c));
        else if (r->n) TRF(more, cap, lead_l_brought_n, TN("n", (int)r->n));
        return TR(lead_l_brought);
    }
    case YC_WL_HOLDS:
        kit_count_text(n, sizeof n, (long long)r->n);
        if (r->n) TRF(more, cap, lead_doer_tokens, TS("n", n));
        return TR(lead_l_holds);
    case YC_WL_DROPPED: lead_cut(text, 400, more, cap); return TR(lead_l_dropped);
    case YC_WL_UNDONE: return TR(lead_l_undone);
    case YC_WL_DECIDED: lead_cut(r->what, 400, more, cap); return TR(lead_l_decided);
    case YC_WL_CHANGED: return TR(lead_l_changed);
    case YC_WL_TAKEN: return TR(lead_l_taken);
    case YC_WL_GIVEN: return TR(lead_l_given);
    case YC_WL_SPOKE: lead_cut(text, 400, more, cap); return TR(lead_l_spoke);
    case YC_WL_AGREED: lead_cut(text, 400, more, cap); return TR(lead_l_agreed);
    case YC_WL_KEEPER: return r->n ? TR(lead_l_keeper) : TR(lead_l_keeper_none);
    case YC_WL_MODE: return r->n == YC_LEAD_HAND ? TR(lead_l_by_hand) : TR(lead_l_automatic);
    case YC_WL_URGED: return TR(lead_l_urged);
    case YC_WL_NUDGED: return TR(lead_l_nudged);
    case YC_WL_SILENT: return TR(lead_l_silent);
    case YC_WL_MORE: lead_cut(text, 400, more, cap); return TR(lead_l_more);
    case YC_WL_HELD: lead_cut(text, 400, more, cap); return TR(lead_l_held);
    case YC_WL_PAUSE: return r->n == YC_LEAD_PAUSED ? TR(lead_l_pause) : r->n == YC_LEAD_BROKEN ? TR(lead_l_broken) : TR(lead_l_goes);
    default: return "";
    }
}

/* ---- a week's numbers ---- */

static void waited(int64_t secs, char *out, size_t cap) {   /* seconds count for minutes, minutes for an hour or two */
    char n[24];
    if (secs < 10 * 60) { kit_duration_text(out, cap, (int)secs); return; }
    const bool hours = secs >= 100 * 60;
    if (hours) yb_snprintf(n, sizeof n, secs < 10 * 3600 ? "%.1f" : "%.0f", (double)secs / 3600);
    else yb_snprintf(n, sizeof n, "%d", (int)((secs + 30) / 60));
    yc_tr_fmt(out, cap, hours ? TR_lead_n_hours : TR_lead_n_minutes, 1, (const yc_targ[]){ TS("n", n) });
}

typedef struct { char value[24]; } cell_paint;
static void paint_cell(cui_ctx *ui, cui_rect r, void *user) {
    const cell_paint *c = user;
    cui_draw_text(ui, CUI_FONT_MEDIUM, 18, (cui_vec2){ r.x, kit_text_top(ui, CUI_FONT_MEDIUM, 18, r.y, r.h) }, kit_c(kit_pal()->text), c->value, -1);
}

static void numbers(cui_ctx *ui, const ui_lead_log *g) {
    if (!g->nweeks) return;
    if (LG.week >= g->nweeks) LG.week = g->nweeks - 1;
    const ui_lead_week *w = &g->weeks[LG.week];
    char title[80], day[40];
    const int64_t today = ui_midnight(lead_now());
    lead_day(w->from, day, sizeof day);
    if (w->from <= today && today - w->from < 7 * 86400) yb_snprintf(title, sizeof title, "%s", TR(lead_week));
    else TRF(title, sizeof title, lead_week_of, TS("day", day));
    cell_paint c[6];
    memset(c, 0, sizeof c);
    yb_snprintf(c[0].value, sizeof c[0].value, "%d", w->done);
    if (w->done) yb_snprintf(c[1].value, sizeof c[1].value, "%.1f", (double)w->said / w->done);
    if (w->waited) waited(w->waited, c[2].value, sizeof c[2].value);
    yb_snprintf(c[3].value, sizeof c[3].value, "%d", w->returned);
    if (w->tokens) kit_count_text(c[4].value, sizeof c[4].value, (long long)w->tokens);
    if (w->tokens) yb_snprintf(c[5].value, sizeof c[5].value, "%d%%", (int)(100 * w->lead_tokens / w->tokens));
    const char *const label[] = { TR(lead_n_done), TR(lead_n_said), TR(lead_n_waited), TR(lead_n_returned), TR(lead_n_tokens), TR(lead_n_lead) };
    for (int i = 0; i < 6; i++) if (!c[i].value[0]) yb_snprintf(c[i].value, sizeof c[i].value, "\xe2\x80\x94");
    cui_column(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 10, .gap = 8) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(24), .align = CUI_ALIGN_CENTER, .gap = 2) {
            LEAD_HEAD(ui, title);
            cui_box(ui, .width = CUI_FILL) {}
            if (g->nweeks > 1) {
                if (kit_icon_button_on(ui, CUI_ICON_CHEVRON_LEFT, TR(lead_week_before), LG.week + 1 < g->nweeks)) LG.week++;
                if (kit_icon_button_on(ui, CUI_ICON_CHEVRON_RIGHT, TR(lead_week_after), LG.week > 0)) LG.week--;
            }
        }
        for (int k = 0; k < 2; k++)
            cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_START) {
                for (int i = k * 3; i < k * 3 + 3; i++) {
                    cui_push_id_int(ui, i);
                    cui_column(ui, .width = CUI_FILL) {   /* what it counts takes the lines it needs: three to a row are narrow beside a conversation */
                        kit_painted(ui, "cell", CUI_FILL, CUI_PX(24), paint_cell, &c[i], sizeof c[i]);
                        kit_text(ui, label[i], .small = true, .tone = KIT_TONE_MUTED, .fill = true);
                    }
                    cui_pop_id(ui);
                }
            }
    }
}

/* ---- the rows ---- */

typedef struct { const ui_lead_note *r; int64_t day; int left; float y, h; } line;   /* r; or a day; or how many older ones there are */

typedef struct { char at[8], one[400], two[500]; float room; bool hovered; } note_paint;
static void paint_note(cui_ctx *ui, cui_rect row, void *user) {
    const note_paint *n = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, false, false, n->hovered);
    const kit_color below = n->hovered ? kit_item_color(false, false, true) : p->editor_bg;
    const cui_rect one = n->two[0] ? (cui_rect){ row.x, row.y + 3, row.w, 20 } : row;
    const float right = row.x + row.w - LEAD_PAD - n->room;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ row.x + LEAD_PAD, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, one.y, one.h) }, kit_c(p->text_dim), n->at, -1);
    ui_faded_text(ui, row.x + TIME_X, right, one, KIT_FONT, p->text, below, n->one);
    if (n->two[0]) ui_faded_text(ui, row.x + TIME_X, right, (cui_rect){ row.x, row.y + 22, row.w, 17 }, KIT_FONT_SMALL, p->text_dim, below, n->two);
}

/* what a row says: what happened, with which one; under it what there is to say of that. What was decided for the person: that, and how it is undone */
static void note_of(const lead_view *v, const ui_lead_note *r, note_paint *n) {
    char more[500], title[240], s[400];
    const char *what = lead_note_says(r, more, sizeof more);
    memset(n, 0, sizeof *n);
    lead_time(r->at, n->at, sizeof n->at);
    lead_cut(r->title, 200, title, sizeof title);
    if (r->kind == YC_WL_DECIDED) {
        lead_cut(r->what, 300, n->one, sizeof n->one);
        s[0] = 0;
        if (*r->undo) TRF(s, sizeof s, lead_undo_how, TS("how", r->undo));
        lead_join(n->two, sizeof n->two, s, title);
        return;
    }
    if (*title) TRF(n->one, sizeof n->one, lead_l_says, TS("what", what), TS("more", title));
    else yb_snprintf(n->one, sizeof n->one, "%s", what);
    yb_snprintf(n->two, sizeof n->two, "%s", more);
    (void)v;
}
static float height_of(const ui_lead_note *r) {
    char more[500];
    if (r->kind == YC_WL_DECIDED) return *r->undo || *r->title ? ROW2 : ROW1 + 6;
    lead_note_says(r, more, sizeof more);
    return *more ? ROW2 : ROW1;
}

static struct { int64_t id; cui_rect r; } hot, hot_next;   /* the row under the pointer: it stays so over the button laid on it (leadlist.c's) */

static void note_row(cui_ctx *ui, const lead_view *v, const line *l) {
    const ui_lead_note *r = l->r;
    const cui_vec2 m = cui_mouse_pos(ui);
    const bool on = hot.id == r->id && m.x >= hot.r.x && m.x < hot.r.x + hot.r.w && m.y >= hot.r.y && m.y < hot.r.y + hot.r.h, decided = r->kind == YC_WL_DECIDED;
    note_paint n;
    note_of(v, r, &n);
    n.hovered = r->work && (kit_hovering(ui, "note") || on);
    if (decided) n.room = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, TR(lead_change), -1).width + 24 + 8;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(l->h)) {
        const cui_canvas_result c = kit_painted(ui, "note", CUI_FILL, CUI_PX(l->h), paint_note, &n, sizeof n);
        if (n.hovered) { hot_next.id = r->id; hot_next.r = c.rect; }
        const float room = c.rect.w - TIME_X - LEAD_PAD - n.room;
        if (c.hovered && (cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, n.one, -1).width > room || cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, n.two, -1).width > room)) {
            char *all = cui_frame_alloc(ui, sizeof n.one + sizeof n.two + 2);
            yb_snprintf(all, sizeof n.one + sizeof n.two + 2, "%s%s%s", n.one, n.two[0] ? "\n" : "", n.two);
            kit_tooltip(ui, all, UI_K_NONE);
        }
        if (c.clicked && r->work) lead_show_item(r->work);
        if (decided)
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = LEAD_PAD) {
                const ui_work *w = ui_work_in(v->list, r->work);
                if (kit_button(ui, "change", TR(lead_change), KIT_BUTTON_NEUTRAL, true)) lead_ask_change(v, r->work, w ? w->project : 0, r->title, r->what, r->undo);
            }
    }
}

static int built;
static cui_rect view_r;      /* what is seen of it, last frame */

static void rows(cui_ctx *ui, const lead_view *v, int *total) {
    static line at[LINES];
    int n = 0, shown = 0;
    float h = 0;
    int64_t from = INT64_MAX;
    *total = -1;
    for (int i = 0; i < LG.pages; i++) {
        const ui_lead_log *g = ui_lead_log_use(v->project, LG.decided, i, NULL);
        if (!g) break;
        *total = g->total;
        for (int k = 0; k < g->n && n + 2 < LINES; k++, shown++) {
            if (g->rows[k].at < from) { from = ui_midnight(g->rows[k].at); at[n++] = (line){ .day = from, .y = h, .h = DAY_H }; h += DAY_H; }
            at[n] = (line){ .r = &g->rows[k], .y = h, .h = height_of(&g->rows[k]) };
            h += at[n++].h;
        }
        if ((i + 1) * YC_LEAD_PAGE >= g->total) break;
    }
    if (*total > shown && LG.pages < PAGES) { at[n++] = (line){ .left = *total - shown, .y = h, .h = MORE_H }; h += MORE_H; }
    const cui_rect r = cui_get_rect(ui, cui_make_id(ui, "lg-rows"));
    float top = -100, bottom = 1000;   /* (its first frame: about a screen of them) */
    if (r.h > 0 && view_r.h > 0) { top = view_r.y - r.y - 100; bottom = view_r.y + view_r.h - r.y + 100; }
    cui_column(ui, .id = "lg-rows", .width = CUI_FILL, .height = CUI_PX(h)) {
        float y = 0;
        for (int i = 0; i < n; i++) {
            const line *l = &at[i];
            if (l->y + l->h < top || l->y > bottom) continue;
            if (l->y > y) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(l->y - y)) {}   /* (those above are not built) */
            y = l->y + l->h;
            built++;
            char s[80];
            if (l->r) {
                cui_push_id_int(ui, (int)l->r->id);
                note_row(ui, v, l);
                cui_pop_id(ui);
            } else if (l->left) {
                TRF(s, sizeof s, lead_log_more, TN("n", l->left));
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(l->h), .pad_left = TIME_X, .align = CUI_ALIGN_CENTER) { if (lead_link(ui, "lg-more", s)) LG.pages++; }
            } else {
                lead_day(l->day, s, sizeof s);
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(l->h), .pad_x = LEAD_PAD, .pad_top = 10, .align = CUI_ALIGN_CENTER) { kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
            }
        }
    }
}

void lead_log(cui_ctx *ui, const lead_view *v) {
    if (LG.project != v->project) { memset(&LG, 0, sizeof LG); LG.project = v->project; LG.pages = 1; }
    const ui_res *r;
    const ui_lead_log *g = ui_lead_log_use(v->project, false, 0, &r);
    hot = hot_next;
    memset(&hot_next, 0, sizeof hot_next);
    built = 0;
    if (!g) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 12) { ui_res_wait(ui, r, "lg-wait", 8, 34, 0); }
        return;
    }
    cui_push_id_int(ui, (int)v->project);
    view_r = cui_get_rect(ui, cui_make_id(ui, "lg-scroll"));
    cui_scroll(ui, .id = "lg-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_bottom = 14) {
            numbers(ui, g);
            char mine[80];
            TRF(mine, sizeof mine, lead_log_decided, TN("n", g->decided));
            const char *tabs[] = { TR(lead_log_all), mine };
            int which = LG.decided, total;
            cui_row(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14) { if (kit_segmented(ui, "lg-which", tabs, 2, &which)) { LG.decided = which; LG.pages = 1; } }
            rows(ui, v, &total);
            if (!total) cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14) { kit_text(ui, TR(lead_log_none), .tone = KIT_TONE_DIM, .fill = true); }
        }
    }
    cui_pop_id(ui);
}

/* ---- self test ---- */
int ui_lead_test_log(int decided) { if (decided >= 0 && LG.decided != (decided > 0)) { LG.decided = decided > 0; LG.pages = 1; } return built; }
