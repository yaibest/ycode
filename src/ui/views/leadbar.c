/* What waits for the person on a project's list of work, over the message box of its main conversation while the list is not beside it
 * (docs/design/lead/lead.md LD8): how many, and the card of one at a time -- the list's own (workcards.c), in the list's order --, the others by the
 * arrows; answered, the next is there. Folded it is its first line. Folding it says "not these now": one that comes later unfolds it, but for what
 * waits by the person's own doing (taken over, stopped). With the panel there the cards are in it, and a request of the conversation's own takes this
 * place: nothing is asked twice. */
#include "ui/views/lead_internal.h"
#include <math.h>
#include <string.h>

#define SHARE 0.42f          /* of the pane, a card's most: past it its own scroll; and the conversation keeps TALK over it */
#define TALK 160.0f
#define LEAST 84.0f          /* ... a card's, whatever the pane is */
#define GUESS 120.0f         /* a card not measured yet */
#define FADE 0.18f
#define BROKEN (-1)          /* the list itself, that stopped: before the items */

static struct {
    int64_t project;
    int64_t item;            /* the one shown, BROKEN; 0 none yet */
    int at;                  /* its place: the next one's, once it is answered */
    int64_t folded;          /* when they folded it (the core's clock), 0 never */
    bool opened, was;        /* unfolded by hand since then; as it was the last frame */
    float used;              /* the card's height the last frame, as far as it was open */
    kit_clock came;          /* the card shown fades in */
} B;
void lead_bar_forget(void) { memset(&B, 0, sizeof B); }

static struct { int n, at; int64_t item; bool open; int does; float shown, whole; } T;   /* self test */
void ui_lead_test_bar_card(float *shown, float *whole) { *shown = T.shown; *whole = T.whole; }
int ui_lead_test_bar(int64_t *item, int *at, bool *open) { *item = T.item; *at = T.at; *open = T.open; return T.n; }
void ui_lead_test_bar_does(int what) { T.does = what; }   /* as a click on it would: 1 the next, 2 the one before, 3 folded or unfolded, 4 the list */
static bool does(int what) { if (T.does != what) return false; T.does = 0; return true; }

static bool news(const ui_work *w) { return !lead_own_doing(w) && w->asked > B.folded; }   /* it came after they folded this */

typedef struct { char s[96]; bool hovered; } head_paint;
static void paint_head(cui_ctx *ui, cui_rect r, void *user) {
    const head_paint *h = user;
    const kit_palette *p = kit_pal();
    const cui_color c = kit_c(h->hovered ? p->text : p->warning);
    cui_draw_icon(ui, CUI_ICON_LIST_CHECKS, (cui_rect){ r.x + 6, r.y + (r.h - 14) / 2, 14, 14 }, 14, c);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + 26, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, c, h->s, -1);
}

static bool head(cui_ctx *ui, int n) {   /* "3 on its list for you": to the list */
    head_paint h;
    memset(&h, 0, sizeof h);
    TRF(h.s, sizeof h.s, lead_waits_in, TN("n", n));
    h.hovered = kit_hovering(ui, "asks-head");
    const float w = 26 + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, h.s, -1).width + 6;
    const bool hit = kit_painted(ui, "asks-head", CUI_PX(w), CUI_PX(KIT_BUTTON_SMALL), paint_head, &h, sizeof h).clicked;
    if (h.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, TR(lead_open), 0); }
    return hit;
}

static void show(cui_ctx *ui, int64_t item, int at) {
    if (B.item && B.item != item) B.came = kit_clock_start(ui, FADE);
    B.item = item;
    B.at = at;
}

void ui_lead_asks(cui_ctx *ui, const ui_thread *t) {
    const lead_view *v = lead_page_view();
    T.n = 0;
    if (!v || !v->list) return;   /* (not here yet: whether anything waits is not known) */
    if (B.project != v->project) { memset(&B, 0, sizeof B); B.project = v->project; }
    const ui_work *w[UI_WORKS_MAX];
    bool broken;
    const int n = lead_yours(v->list, w, &broken) + broken;
    const bool here = n > 0 && !ui_lead_panel_open();
#define ITEM(i) ((i) < broken ? BROKEN : w[(i) - broken]->id)
    int first = -1, at = -1;   /* the first that is news; the one shown */
    if (broken && (!B.folded || (v->l && !v->l->call && v->l->since > B.folded))) first = 0;
    for (int i = broken; i < n; i++) if (first < 0 && news(w[i - broken])) first = i;
    const bool open = B.opened || first >= 0;
    if (open && !B.was && !B.opened) B.item = 0;   /* (it unfolds for that one) */
    for (int i = 0; i < n; i++) if (ITEM(i) == B.item) at = i;
    if (n && at < 0) {
        at = B.item ? (B.at < n ? B.at : n - 1) : first > 0 ? first : 0;   /* (it was answered: the one in its place now) */
        show(ui, ITEM(at), at);
    }
    B.at = at < 0 ? 0 : at;
    B.was = open && n > 0;
    cui_push_id(ui, "lead-bar");   /* (while the panel comes or goes its cards are there too) */
    cui_push_id_int(ui, (int)v->project);
    const float k = kit_fold_progress(ui, "asks", here);
    const cui_rect was = cui_get_rect(ui, cui_make_id(ui, "asks-box"));
    float used = 0;
    if (kit_fold_begin(ui, k, here, was.h > 0 ? was.h : KIT_BUTTON_SMALL + 4 + GUESS)) {
        cui_column(ui, .id = "asks-box", .width = CUI_FILL, .gap = 4) {
            bool list = false, fold = false;
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_BUTTON_SMALL), .gap = 2, .align = CUI_ALIGN_CENTER) {
                if (n) list = head(ui, n);
                cui_spacer(ui);
                if (n > 1 && open) {
                    char s[24];
                    yb_snprintf(s, sizeof s, "%d/%d", at + 1, n);
                    if ((kit_icon_button_on(ui, CUI_ICON_CHEVRON_LEFT, TR(lead_ask_before), at > 0) || does(2)) && at > 0) show(ui, ITEM(at - 1), at - 1);
                    kit_text(ui, s, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
                    if ((kit_icon_button_on(ui, CUI_ICON_CHEVRON_RIGHT, TR(lead_ask_after), at + 1 < n) || does(1)) && at + 1 < n) show(ui, ITEM(at + 1), at + 1);
                }
                if (n) fold = kit_icon_button(ui, open ? CUI_ICON_CHEVRON_DOWN : CUI_ICON_CHEVRON_UP, open ? TR(lead_ask_fold) : TR(lead_ask_show)) || does(3);
            }
            /* the card: as high as it is, at most a part of the pane, and never so high that the conversation has less than TALK left (its room now is that and
             * what this took of it the last frame) */
            const float had = cui_scroll_get(ui, "asks-card").content_h;
            float most = (t->pane_h > 0 ? t->pane_h : 600) * SHARE;
            if (t->view_h > 0 && t->view_h + B.used - TALK < most) most = t->view_h + B.used - TALK;
            if (most < LEAST) most = LEAST;
            const float tall = had > 0 ? fminf(had, most) : fminf(GUESS, most), kc = kit_fold_progress(ui, "asks-open", open);
            if (kit_fold_begin(ui, kc, open, tall)) {
                cui_scroll(ui, .id = "asks-card", .width = CUI_FILL, .height = CUI_PX(tall), .fade_edges = had > most) {
                    cui_box(ui, .width = CUI_FILL, .opacity = 0.1f + 0.9f * kit_clock_progress(ui, B.came)) {
                        const int64_t shown = n ? ITEM(B.at) : 0;
                        if (shown == BROKEN) lead_broken_card(ui, v);
                        else if (shown) { cui_push_id_int(ui, (int)shown); lead_card(ui, v, w[B.at - broken], false); cui_pop_id(ui); }
                        else cui_box(ui, .width = CUI_FILL, .height = CUI_PX(tall)) {}   /* (the last one was answered: the room it had goes) */
                    }
                }
                kit_fold_end(ui);
            }
            used = tall * kc * k;
            T.shown = used;
            T.whole = had;
            if (fold) { B.opened = !open; if (open) B.folded = lead_now(); }
            if (list || does(4)) lead_show(LEAD_LIST);
        }
        kit_fold_end(ui);
    }
    B.used = used;
    T.n = here ? n : 0;
    T.at = B.at;
    T.item = B.item;
    T.open = open;
    cui_pop_id(ui);
    cui_pop_id(ui);
#undef ITEM
}
