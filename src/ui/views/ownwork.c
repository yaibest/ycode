/* The rows of what was done with the project's list of work through worklist and set_work (plan 30, docs/design/lead/lead.md LD8), for ownrow.c. A
 * click goes to the item it was about, to the list when it was about several, or about how that goes on. Two or more put on the list at once are a
 * card, a row for each: where it stands now, not then, and a click to it. An item is never forgotten, so what is over is said too (RK_WORK). */
#include "ui/views/chat_internal.h"
#include "ui/views/lead_internal.h"
#include <string.h>

#define WORKS_SHOWN 8        /* rows in view, the rest scroll */

static struct { int rows; char last[400]; int64_t to; } T;   /* self test: the last card's rows built, the last of them; where the last click went (0 the list, -1 nowhere yet) */
const char *ui_ownwork_test_last(int *rows) { *rows = T.rows; return T.last; }
int64_t ui_ownwork_test_went(void) { const int64_t to = T.to; T.to = -1; return to; }

static int64_t one(const yc_own *o) { return o->count <= 1 ? o->item : 0; }

bool ui_ownwork_goes(const ui_thread *t, const yc_own *o, const char **tip) {
    const bool there = ui_lead_of(t->project) != NULL;   /* (a project that has none: the row only opens) */
    *tip = !there ? NULL : one(o) ? TR(chat_card_item) : TR(lead_open);
    return there;
}

void ui_ownwork_go(const ui_thread *t, const yc_own *o) {
    T.to = one(o);
    if (one(o)) ui_lead_open_item(t->project, one(o));
    else ui_lead_open(t->project);
}

/* ---- those it added ---- */

typedef struct { const ui_thread *t; const yc_own *o; lead_view v; } added;

static int mark_of(const ui_work *w) {   /* kit_tool_row.mark */
    if (!w) return 0;
    if (w->asked) return 5;
    return w->state == YC_WORK_DONE || w->state == YC_WORK_MERGED ? 2 : w->state == YC_WORK_DROPPED || w->state == YC_WORK_UNDONE ? 4 : w->state == YC_WORK_STUCK ? 3 : 0;
}

static void item_row(cui_ctx *ui, int k, void *user) {
    const added *a = user;
    const int64_t id = a->o->works[k].id;
    const ui_work *w = ui_work_in(a->v.list, id);
    if (!w && a->v.list) {   /* over, or past what the list says at once */
        const ui_work_whole *h = ui_work_use(id, NULL);
        if (h && h->w.id) w = &h->w;
    }
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    lead_cut(w ? w->title : a->o->works[k].name, sizeof rp.verb - 4, rp.verb, sizeof rp.verb);
    if (w) lead_waits(&a->v, w, rp.meta, sizeof rp.meta);
    rp.icon = -1;
    rp.mark = mark_of(w);
    rp.hovered = w && kit_hovering(ui, "work");
    const cui_canvas_result r = kit_painted(ui, "work", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp);
    if (rp.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, TR(chat_card_item), 0); }
    if (r.clicked && w) { T.to = id; ui_lead_open_item(a->t->project, id); }
    T.rows++;
    yb_snprintf(T.last, sizeof T.last, "%s|%s", rp.verb, rp.meta);
}

void ui_ownwork_rows(cui_ctx *ui, const ui_thread *t, const yc_own *o) {
    added a = { t, o, { .project = t->project, .p = model_project(t->project), .l = ui_lead_of(t->project) } };
    if (!a.v.p) return;
    a.v.group = a.v.p->group;
    a.v.hand = ui_lead_by_hand(a.v.l);
    a.v.list = a.v.l ? ui_lead_list_use(t->project, NULL) : NULL;
    T.rows = 0;
    ui_chat_rows(ui, "work-list", o->nworks, WORKS_SHOWN, item_row, &a);
}

float ui_ownwork_height(const ui_item *it) {   /* before it is measured, by the core's words (core/mcp/owncall.c): an item a "],[" more */
    const char *s = it->detail ? strstr(it->detail, "\"items\":[[") : NULL;
    int n = s ? 1 : 0;
    for (s = s ? strstr(s, "],[") : NULL; s && n < YC_OWN_WORKS; s = strstr(s + 3, "],[")) n++;
    return n < 2 ? 0 : 14 + KIT_TREE_ROW + 2 + (float)(n < WORKS_SHOWN ? n : WORKS_SHOWN) * KIT_TREE_ROW;
}
