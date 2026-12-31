/* The activity (动态; batch 23 SP7, docs/design/product/spaces.md): at the foot of the thread list once there are spaces,
 * the threads of every project, the bots' too, that wait for the person, stopped on an error, run, or are to review, in
 * that order, whichever space the list shows. It stands in the list's waiting group's place: a row waiting is answered
 * right there. From the projects' summaries (sum_list: YC_DOCK_ASKS of a kind each; the rest is a line "N more" that goes
 * to the project), put together again only when one changed: no walk over the threads a frame. The thread shown stays
 * where it was until it is left, though looking at it ended what it was listed for. */
#include "ui/views/threadlist_internal.h"
#include "base/util.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ACT_ROWS 1024          /* rows at most, over all projects; past them a project's are in its "N more" */
#define ACT_MORES 256          /* projects with such a line; past them the head's counts alone say it */
#define ACT_MARGIN 88.0f       /* rows built this far past the part in view */
#define ACT_PAD 4.0f

typedef struct { int64_t thread, project, time; char kind; } act_row;
static act_row rows[ACT_ROWS], held;   /* held: the one shown, as it was listed (thread 0 none) */
static struct { int64_t project; int n; } mores[ACT_MORES];
static int nrows, nmores;
static ui_space_sum total;
static uint64_t made_of;       /* what the rows were made of (key) */
static bool made;
static int builds, drawn;      /* self test */
static cui_rect head_rect, part_rect;

static int rank_of(char kind) { return kind == 'w' ? 0 : kind == 'e' ? 1 : kind == 'u' ? 2 : 3; }

static int by_need(const void *a, const void *b) {   /* waiting longest first; the others the latest first */
    const act_row *x = a, *y = b;
    int d = rank_of(x->kind) - rank_of(y->kind);
    if (d) return d;
    if (x->time != y->time) return (x->time < y->time) == (x->kind == 'w') ? -1 : 1;
    return x->thread < y->thread ? -1 : x->thread > y->thread;
}

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull; }

static uint64_t key(void) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        h = mix(mix(mix(h, (uint64_t)p->id), p->sum_ver), (uint64_t)(uintptr_t)p->sum_list);
    }
    return mix(mix(h, (uint64_t)held.thread), (uint64_t)M.nprojects);
}

static void put_together(void) {
    nrows = nmores = 0;
    memset(&total, 0, sizeof total);
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        int more = p->sum_more;
        total.waiting += p->sum_waiting; total.errors += p->sum_error; total.running += p->sum_running; total.review += p->sum_review;
        for (const char *s = p->sum_list; s && *s;) {   /* "thread \t kind \t time \t title" */
            char *e;
            act_row r = { .project = p->id };
            r.thread = strtoll(s, &e, 10);
            if (*e == '\t' && e[1] && e[2] == '\t') {
                r.kind = e[1];
                r.time = strtoll(e + 3, NULL, 10);
                if (nrows < ACT_ROWS) rows[nrows++] = r; else more++;
            }
            s = strchr(s, '\n');
            if (s) s++;
        }
        if (more > 0 && nmores < ACT_MORES) { mores[nmores].project = p->id; mores[nmores++].n = more; }
    }
    if (held.thread) {
        int i = 0;
        while (i < nrows && rows[i].thread != held.thread) i++;
        if (i < nrows) held = rows[i];
        else if (nrows < ACT_ROWS) rows[nrows++] = held;
    }
    yb_qsort(rows, (size_t)nrows, sizeof rows[0], by_need);
    builds++;
}

/* the one shown is held from the moment it is, as it is listed then */
static void hold(void) {
    if (held.thread == M.selected) return;
    memset(&held, 0, sizeof held);
    for (int i = 0; i < nrows && M.selected; i++) if (rows[i].thread == M.selected) { held = rows[i]; return; }
}

typedef struct { char title[48]; bool hovered, folded, lit; float turn; ui_space_sum sum; char none[64]; } act_head;

static void paint_head(cui_ctx *ui, cui_rect r, void *user) {
    const act_head *h = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, (cui_rect){ r.x, r.y, r.w, 1 }, CUI_CORNERS(0), kit_c(h->lit ? p->accent : p->separator));
    cui_rect row = { r.x, r.y + 3, r.w, KIT_TREE_ROW };
    kit_row_band(ui, row, false, false, h->hovered);
    const float x = kit_level_chevron(ui, kit_band_of(row), 0, h->turn);
    float ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, ty }, kit_c(p->text_muted), h->title, -1);
    float right = row.x + row.w - 16;
    if (h->none[0]) {
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, h->none, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, ty }, kit_c(p->text_dim), h->none, -1);
    } else ui_paint_counts(ui, row, right, &h->sum, 1);
}

static const char *place_of(int64_t project) {   /* (a row's: where it works, whoever's list it is in) */
    const ui_project *p = model_project(project);
    const ui_bot *b = p && p->bot ? model_bot(p->bot) : NULL;
    return b && b->name ? b->name : p && p->name ? p->name : "";
}

static float row_h(const ui_thread *t) { return ui_thread_waits(t) ? UI_WAIT_ROW : KIT_TREE_ROW; }

/* one put aside until later, or away, is not said unless it waits for the person (or is the one shown) */
static ui_thread *row_thread(const act_row *r) {
    ui_thread *t = model_thread(r->thread);
    if (t && (t->archived || t->snooze_until > 0) && !ui_thread_waits(t) && t->id != M.selected) return NULL;
    return t;
}

void ui_activity(cui_ctx *ui, bool *closed, float most, float roof, time_t now) {
    hold();
    uint64_t k = key();
    if (!made || k != made_of) { put_together(); made = true; made_of = k; }
    float full = nmores ? (float)nmores * KIT_TREE_ROW : 0;
    int shown = 0;
    for (int i = 0; i < nrows; i++) { const ui_thread *t = row_thread(&rows[i]); if (t) { full += row_h(t); shown++; } }
    bool any = shown || nmores;
    act_head h;
    memset(&h, 0, sizeof h);
    float fold = kit_fold_progress(ui, "activity-fold", !*closed && any);
    yb_snprintf(h.title, sizeof h.title, "%s", TR(activity_title));
    if (!any) yb_snprintf(h.none, sizeof h.none, "%s", TR(activity_none));
    h.sum = total;
    h.turn = *closed ? kit_fold_progress(ui, "activity-turn", false) : kit_fold_progress(ui, "activity-turn", true);
    h.hovered = kit_hovering(ui, "activity-head");
    float own = full + ACT_PAD, view;   /* as high as its rows, up to where it was dragged, or to most */
    if (roof > own) roof = own;
    if (roof < UI_WAIT_ROW) roof = UI_WAIT_ROW;
    view = M.activity_height > 0 ? M.activity_height : most;
    if (view > roof) view = roof;
    if (view < UI_WAIT_ROW) view = UI_WAIT_ROW;
    kit_grip g = { .id = "activity-grip", .up = true, .h = view, .min = UI_WAIT_ROW, .most = roof, .drag = &M.activity_height };
    view = g.h = kit_grip_height(ui, &g);
    h.lit = fold >= 0.998f && kit_grip_lit(ui, &g);
    cui_canvas_result r = { 0 };
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW + 5)) {
        r = kit_painted(ui, "activity-head", CUI_FILL, CUI_PX(KIT_TREE_ROW + 5), paint_head, &h, sizeof h);
        if (fold >= 0.998f) kit_grip_strip(ui, &g);   /* its top edge: dragged, its height */
    }
    head_rect = r.rect;
    if (any) ui_counts_wake(ui, &total);
    if (r.clicked) *closed = !*closed;
    if (r.hovered && any) {
        char tip[160];
        ui_space_sum_text(&total, tip, sizeof tip);
        if (tip[0]) kit_tooltip(ui, tip, UI_K_NONE);
    }
    drawn = 0;
    if (fold <= 0.002f) { part_rect = (cui_rect){ 0 }; return; }
    cui_box(ui, .id = "activity-view", .width = CUI_FILL, .height = CUI_PX(roundf(view * fold)), .clip = true) {
        part_rect = cui_get_rect(ui, cui_make_id(ui, "activity-view"));
        cui_scroll_info si = cui_scroll_get(ui, "activity-rows");
        float top = si.y - ACT_MARGIN, end = si.y + (si.view_h > view ? si.view_h : view) + ACT_MARGIN, y = 0, gap = 0;
        cui_scroll(ui, .id = "activity-rows", .width = CUI_FILL, .height = CUI_PX(view)) {
            #define GAP_DONE() do { if (gap > 0) { cui_box(ui, .width = CUI_FILL, .height = CUI_PX(gap)) {} gap = 0; } } while (0)
            for (int i = 0; i < nrows; i++) {   /* only those in view */
                ui_thread *t = row_thread(&rows[i]);
                if (!t) continue;
                float rh = row_h(t);
                if (y + rh < top || y > end) gap += rh;
                else {
                    GAP_DONE();
                    ui_thread_row(ui, t, ui_thread_waits(t) ? UI_ROW_ACT_WAIT : UI_ROW_ACT, place_of(t->project), now);
                    drawn++;
                }
                y += rh;
            }
            for (int i = 0; i < nmores; i++, y += KIT_TREE_ROW) {
                if (y + KIT_TREE_ROW < top || y > end) { gap += KIT_TREE_ROW; continue; }
                GAP_DONE();
                char line[200];
                TRF(line, sizeof line, activity_more, TS("project", place_of(mores[i].project)), TN("n", mores[i].n));
                cui_push_id_int(ui, (int)mores[i].project);
                if (ui_line_row(ui, "act-more", line, 38)) {
                    const ui_project *p = model_project(mores[i].project);
                    if (p && p->bot) ui_bot_page_open(p->bot); else if (p) ui_open_project(p->id);
                }
                cui_pop_id(ui);
            }
            GAP_DONE();
            #undef GAP_DONE
        }
    }
}

int ui_activity_test(cui_rect *part, cui_rect *head, int *rows_built, int *made_n) {   /* self test: its rows, drawn or not */
    *part = part_rect; *head = head_rect; *rows_built = drawn; *made_n = builds;
    return nrows;
}
bool ui_activity_test_has(int64_t thread, char *kind) {
    for (int i = 0; i < nrows; i++) if (rows[i].thread == thread) { *kind = rows[i].kind; return true; }
    return false;
}
