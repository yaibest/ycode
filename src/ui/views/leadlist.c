/* The list itself (lead_internal.h), a row an item: what is for the person first; what is done, to look at or not in the main branch yet (merged from here); then what is being
 * done and how far that is, what is next in its order (dragged to another place), what an agent found and nobody decided; put off and over, folded. A row
 * goes to the item's conversation, where what it asks is answered. A row's height is known beforehand (one line or two): only those in view are built, and
 * one whose place changes glides there. */
#include "ui/views/lead_internal.h"
#include "ui/views/threadlist_internal.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>

/* the parts. What is done shares a box (LOOK, PILE), and so do being done, next and not decided: what goes from one to another glides */
enum { YOURS = 0, LOOK, PILE, DOING, NEXT, IDEAS, LATER, PARTS, FOUND, OVER };
#define BOXES(part) ((part) == NEXT || (part) == IDEAS ? DOING : (part) == PILE ? LOOK : (part))

#define ROW1 30.0f
#define ROW2 46.0f         /* ... with a line under its title */
#define HEAD_H 34.0f       /* a part's heading, the space over it included */
#define DAY_H 26.0f
#define MORE_H 26.0f
#define NOTE_H 22.0f
#define TEXT_X 38.0f       /* a row's text; its mark's middle at MARK_X */
#define MARK_X 22.0f
#define IN_X (KIT_ROW_INSET + KIT_LEVEL_PAD(1))   /* a line under a folded part's title: a level in from it; a row's mark there, its text */
#define MARK_IN (IN_X + 7)
#define TEXT_IN (IN_X + KIT_LEVEL_ICON)
#define TOOLS_RIGHT 11.0f  /* a row's buttons, from its right end */
#define TOOL (KIT_BUTTON_SMALL + 2)
#define STEP 12            /* what is for the person, what is to look at: so many, "N more" shows as many again */
#define FIND_FROM 20       /* more unfinished ones than this, or so many over: a field that finds one */
#define FIND_OVER 50
#define PAGES 10           /* pages of those over, at most (the core's 50 each): the older ones are found by their words */
#define LINES (UI_WORKS_MAX + 16)
#define OVER_LINES (PAGES * YC_LEAD_PAGE * 2 + 2)   /* each with a day over it, at worst */
#define GLIDE 0.2f         /* seconds */
static const int FIRST[PARTS] = { STEP, STEP, 4, UI_WORKS_MAX, 12, 4, UI_WORKS_MAX };   /* a part's first ones shown */

static bool own_doing(const ui_work *w) { return w->why == YC_WAIT_TAKEN || w->why == YC_WAIT_STOPPED; }   /* they took it over, or stopped it: they know, and nothing calls them (as the core counts) */
static int part_of(const ui_work *w) {
    if (w->asked && !own_doing(w)) return YOURS;
    if (w->why == YC_WAIT_LATER) return LATER;
    switch (w->state) {
    case YC_WORK_IDEA: return IDEAS;
    case YC_WORK_QUEUED: return NEXT;
    case YC_WORK_DONE: return w->why == YC_WAIT_LOOK ? LOOK : PILE;
    default: return DOING;
    }
}

/* ---- how the list is looked at: this window's, for the project shown last ---- */
static struct {
    int64_t project;
    int shown[PARTS];
    bool later, over;        /* unfolded */
    int pages;               /* of those over */
    char find[120], asked[120];   /* what is typed; what the core was asked for: once it rests */
    double typed;
    int64_t at;              /* the item whose conversation was beside it last: another one's row is scrolled to */
} UI_L;

static void look_at(int64_t project) {
    if (UI_L.project == project) return;
    memset(&UI_L, 0, sizeof UI_L);
    UI_L.project = project;
    UI_L.pages = 1;
    memcpy(UI_L.shown, FIRST, sizeof UI_L.shown);
}

/* ---- rows that came: they fade in ---- */
#define BORN 24
static struct { int64_t item; kit_clock c; } B[BORN];
static struct { int64_t project; uint64_t ver; int n; struct { int64_t item; int box; } was[UI_WORKS_MAX]; } WAS;

static void bear(cui_ctx *ui, int64_t item) {
    static unsigned next;
    const unsigned k = next++ % BORN;
    B[k].item = item;
    B[k].c = kit_clock_start(ui, GLIDE);
}

static void came(cui_ctx *ui, const lead_view *v, const ui_lead_list *l, uint64_t ver) {
    if (WAS.project == v->project && WAS.ver == ver) return;
    if (WAS.project == v->project && WAS.ver) {
        for (int i = 0; i < l->n; i++) {
            int box = -1;
            for (int k = 0; k < WAS.n; k++) if (WAS.was[k].item == l->works[i].id) box = WAS.was[k].box;
            if (box != BOXES(part_of(&l->works[i]))) bear(ui, l->works[i].id);
        }
        for (int k = 0; k < WAS.n; k++) if (!ui_work_in(l, WAS.was[k].item)) bear(ui, WAS.was[k].item);   /* (over now) */
    }
    WAS.project = v->project;
    WAS.ver = ver;
    WAS.n = 0;
    for (int i = 0; i < l->n && WAS.n < UI_WORKS_MAX; i++) { WAS.was[WAS.n].item = l->works[i].id; WAS.was[WAS.n++].box = BOXES(part_of(&l->works[i])); }
}

static float seen(cui_ctx *ui, int64_t item) {   /* how much of it shows */
    for (int i = 0; i < BORN; i++) if (item && B[i].item == item) return 0.1f + 0.9f * kit_clock_progress(ui, B[i].c);
    return 1;
}

/* ---- another order of what is next: dragged, or by the menu ---- */
static struct {
    int64_t item;            /* 0 none */
    bool on;                 /* on its way (pressed only, until it has moved) */
    float from, grab, y;     /* where it was pressed; the pointer's place in the row; its top in the box */
    int to;                  /* among those next */
    double sent;             /* let go: shown there until the core's list says so, two seconds at most */
    uint64_t ver, frame;     /* the list's version then; the frame it was let go in (no click) */
} DR;
#define DRAG_FROM 4.0f
#define DRAG_WAIT 2.0
#define DRAG_EDGE 28.0f      /* so near the end of what is seen the list goes on under it */
static cui_rect view_r;      /* what is seen of the list, last frame */

/* the place set_work knows: among those queued and not put off, itself taken out; behind `after`, 0 before them all */
static int place_behind(const ui_lead_list *l, int64_t item, int64_t after) {
    int n = 0;
    for (int i = 0; after && i < l->n; i++) {
        const ui_work *w = &l->works[i];
        if (w->state != YC_WORK_QUEUED || (w->flags & YC_WORKF_LATER) || w->id == item) continue;
        n++;
        if (w->id == after) break;
    }
    return n + 1;
}

/* what is next, in the order it is shown in */
static int next_in_order(cui_ctx *ui, const ui_lead_list *l, uint64_t ver, const ui_work **q) {
    int n = 0, at = -1;
    for (int i = 0; i < l->n; i++) {
        if (part_of(&l->works[i]) != NEXT) continue;
        if (l->works[i].id == DR.item) at = n;
        q[n++] = &l->works[i];
    }
    if (!DR.item) return n;
    if (at < 0 || (DR.sent > 0 && (DR.ver != ver || cui_time(ui) > DR.sent + DRAG_WAIT))) { DR.item = 0; DR.on = false; return n; }
    if (DR.on || DR.sent > 0) {
        const ui_work *w = q[at];
        const int to = DR.to >= n ? n - 1 : DR.to;
        memmove(&q[at], &q[at + 1], (size_t)(n - at - 1) * sizeof *q);
        memmove(&q[to + 1], &q[to], (size_t)(n - 1 - to) * sizeof *q);
        q[to] = w;
    }
    return n;
}

static void put_at(cui_ctx *ui, const lead_view *v, uint64_t ver, const ui_work *w, int to) {   /* w to the to-th of those next */
    const ui_work *q[UI_WORKS_MAX];
    int n = 0;
    for (int i = 0; i < v->list->n; i++) if (part_of(&v->list->works[i]) == NEXT && v->list->works[i].id != w->id) q[n++] = &v->list->works[i];
    if (to < 0 || to > n) return;
    int before = 0;
    for (int i = 0; i < v->list->n && v->list->works[i].id != w->id; i++) before += part_of(&v->list->works[i]) == NEXT;
    if (before == to) { DR.item = 0; DR.on = false; return; }   /* (back where it was) */
    ui_work_place(v->project, w->id, place_behind(v->list, w->id, to ? q[to - 1]->id : 0));
    DR.item = w->id;
    DR.on = false;
    DR.to = to;
    DR.sent = cui_time(ui);
    DR.ver = ver;
    cui_request_wakeup(ui, (float)DRAG_WAIT);
}

/* ---- what is said of one ---- */

static void drop(const lead_view *v, const ui_work *w) { ui_work_drop(v->project, w->id); }

void lead_menu(cui_ctx *ui, const lead_view *v, const ui_work *w) {
    if (!v->list) return;
    const bool taken = w->flags & YC_WORKF_TAKEN, going = w->state == YC_WORK_DOING || w->state == YC_WORK_CHECK, there = lead_can_open(w->thread);
    const int part = part_of(w);
    if (w->why == YC_WAIT_LATER) { if (kit_menu_item(ui, TR(lead_put_back), .icon = CUI_ICON_UNDO_2)) ui_work_send(v->project, YC_WORKCMD_READY, w->id, NULL); }
    else if (part == NEXT) {
        int at = 0, n = 0;
        for (int i = 0; i < v->list->n; i++) if (part_of(&v->list->works[i]) == NEXT) { if (v->list->works[i].id == w->id) at = n; n++; }
        if (kit_menu_item(ui, v->hand ? TR(lead_start) : TR(lead_now), .icon = CUI_ICON_PLAY, .disabled = v->hand && (w->flags & YC_WORKF_GO))) ui_work_start(v->project, w->id);
        if (kit_menu_item(ui, TR(lead_up), .icon = CUI_ICON_ARROW_UP, .disabled = !at)) put_at(ui, v, WAS.ver, w, at - 1);
        if (kit_menu_item(ui, TR(lead_down), .icon = CUI_ICON_ARROW_DOWN, .disabled = at + 1 >= n)) put_at(ui, v, WAS.ver, w, at + 1);
        if (kit_menu_item(ui, TR(lead_not_now), .icon = CUI_ICON_CLOCK)) ui_work_send(v->project, YC_WORKCMD_LATER, w->id, NULL);
    } else if (w->state == YC_WORK_IDEA) {
        if (kit_menu_item(ui, TR(lead_yes), .icon = CUI_ICON_CHECK)) ui_work_send(v->project, YC_WORKCMD_YES, w->id, NULL);
    } else if (w->state == YC_WORK_DONE && !taken) {
        if (w->why == YC_WAIT_LOOK && kit_menu_item(ui, TR(lead_fine), .icon = CUI_ICON_CHECK)) ui_work_send(v->project, YC_WORKCMD_LOOKED, w->id, NULL);
        if ((w->why == YC_WAIT_LOOK || w->why == YC_WAIT_MERGE) && kit_menu_item(ui, TR(lead_merge), .icon = CUI_ICON_GIT_BRANCH)) ui_work_merge(v->project, w->id, false);
        if (w->why == YC_WAIT_BUSY && kit_menu_item(ui, TR(lead_merge_now), .icon = CUI_ICON_GIT_BRANCH)) ui_work_merge(v->project, w->id, true);
        if (w->why == YC_WAIT_UNMERGED && kit_menu_item(ui, w->land == YC_LAND_BRANCH ? TR(lead_merge_anyway) : TR(lead_again), .icon = CUI_ICON_GIT_BRANCH)) ui_work_merge(v->project, w->id, w->land == YC_LAND_BRANCH);
        if (kit_menu_item(ui, TR(lead_merged), .icon = CUI_ICON_CHECK)) ui_work_send(v->project, YC_WORKCMD_MERGED, w->id, NULL);
    }
    if (there) {
        if (taken) { if (kit_menu_item(ui, TR(lead_give_back), .icon = CUI_ICON_UNDO_2)) ui_cmd(CMD_HANDBACK, 0, w->thread, NULL, NULL, 0, 0); }
        else {
            if (w->state != YC_WORK_QUEUED && kit_menu_item(ui, TR(lead_take_over), .icon = CUI_ICON_USER)) ui_cmd(CMD_TAKEOVER, 0, w->thread, NULL, NULL, 0, 0);
            if (going && !(w->flags & YC_WORKF_HALT) && kit_menu_item(ui, TR(lead_halt), .icon = CUI_ICON_SQUARE)) ui_cmd(CMD_CANCEL, 0, w->thread, NULL, NULL, 0, 0);
        }
    }
    if (!taken && (going || w->state == YC_WORK_STUCK || w->state == YC_WORK_BACK || part == NEXT) && kit_menu_item(ui, TR(lead_swap), .icon = CUI_ICON_USER)) lead_ask_swap(v, w);
    if (!taken) {
        kit_menu_separator(ui);
        if (kit_menu_item(ui, w->state == YC_WORK_IDEA ? TR(lead_no) : TR(lead_drop), .icon = CUI_ICON_X, .danger = true)) drop(v, w);
    }
}

/* ---- the lines of a box ---- */
enum { L_HEAD = 1, L_WORK, L_NOTE, L_MORE, L_DAY };
typedef struct {
    int kind, part, n;       /* n: a heading's number, a row's place among those next, how many more */
    const ui_work *w;
    const char *text, *act;  /* act: at a heading's right, to be pressed (what is done: merged) */
    int64_t day;
    float y, h;
    bool in;                 /* under a folded part's title */
} line;
typedef struct { line *l; int n, most; float h; bool in; } lines;

static line *put(lines *q, int kind, int part, float h) {
    static line none;        /* (past the most there can be: a mistake of this file's, and not a crash) */
    line *l = q->n < q->most ? &q->l[q->n++] : &none;
    *l = (line){ .kind = kind, .part = part, .y = q->h, .h = h, .in = q->in };
    if (l != &none) q->h += h;
    return l;
}
static line *put_head(lines *q, int part, const char *text, int n) { line *l = put(q, L_HEAD, part, HEAD_H); l->text = text; l->n = n; return l; }

/* what is under its title: why it goes on or not, where that is not said by its place in the list; "" nothing */
static const char *under(const lead_view *v, const ui_work *w, int part, char *out, size_t cap) {
    char s[320] = "";
    switch (part) {
    case YOURS: {
        const ui_thread *t = w->why == YC_WAIT_PERMIT ? model_thread(w->thread) : NULL;   /* (what it asks, where it is known) */
        lead_waits(v, w, s, sizeof s);
        if (t && t->ask_title) { char ask[200], one[200]; ui_ask_title(t, ask, sizeof ask); lead_cut(ask, sizeof one - 4, one, sizeof one); TRF(s, sizeof s, lead_l_says, TS("what", TR(lead_w_permit)), TS("more", one)); }
        break;
    }
    case DOING: if (w->why != YC_WAIT_WORK || w->fails || w->backs || *w->step) lead_how(v, w, s, sizeof s); break;
    case PILE: if (w->why != YC_WAIT_MERGE) lead_waits(v, w, s, sizeof s); break;   /* (that it is to be merged its button says) */
    case NEXT:
        if (w->why == YC_WAIT_LANDS || w->why == YC_WAIT_AFTER || w->why == YC_WAIT_CLASH || w->why == YC_WAIT_PILE || w->why == YC_WAIT_CROWD || w->why == YC_WAIT_TREE || w->why == YC_WAIT_LIMIT || w->why == YC_WAIT_NET || (v->hand && (w->flags & YC_WORKF_GO)))
            lead_waits(v, w, s, sizeof s);
        break;
    case IDEAS: yb_snprintf(s, sizeof s, "%s", TR(lead_found)); break;
    case LOOK: lead_cut(yc_tr_core_rot(w->report), 200, s, sizeof s); break;
    case FOUND: lead_waits(v, w, s, sizeof s); break;
    case OVER: if (w->state != YC_WORK_MERGED) lead_waits(v, w, s, sizeof s); break;
    default: break;
    }
    lead_join(out, cap, lead_repo(v, w->project), s);
    return out;
}

static line *put_work(lines *q, const lead_view *v, const ui_work *w, int part, int n) {
    char s[400];
    line *l = put(q, L_WORK, part, *under(v, w, part, s, sizeof s) ? ROW2 : ROW1);
    l->w = w;
    l->n = n;
    return l;
}
static void put_more(lines *q, int part, int left) { if (left > 0) put(q, L_MORE, part, MORE_H)->n = left; }

/* ---- a row ---- */
enum { M_RUN = 1, M_NUMBER, M_GRIP, M_ICON };
typedef struct { char title[204], under[400], right[24], number[8]; const char *icon; int mark, tone, at, of; float room, mark_x, text_x; bool hovered, selected, dim, lifted, warn; } row_paint;   /* room: what its buttons take, there or not (they come with the pointer: nothing moves for them); at, of: its plan's steps */

static void paint_row(cui_ctx *ui, cui_rect row, void *user) {
    const row_paint *r = user;
    const kit_palette *p = kit_pal();
    if (r->lifted) kit_card(ui, (cui_rect){ row.x + 8, row.y + 1, row.w - 16, row.h - 2 }, KIT_RADIUS_ROW, 1);
    else kit_row_band(ui, row, r->selected, false, r->hovered);
    const kit_color below = r->lifted ? p->popup_bg : r->hovered || r->selected ? kit_item_color(r->selected, false, r->hovered) : p->editor_bg;
    const cui_rect one = r->under[0] ? (cui_rect){ row.x, row.y + 4, row.w, 20 } : row;
    const float cx = row.x + r->mark_x, cy = one.y + one.h / 2;
    const cui_color tone = kit_c(r->tone == KIT_TONE_WARNING ? p->warning : r->tone == KIT_TONE_ADDED ? p->git[KIT_GIT_ADDED] : p->text_dim);
    if (r->mark == M_RUN) ui_state_icon(ui, TILE_RUNNING, (cui_vec2){ cx, cy }, 14, 1);
    else if (r->mark == M_NUMBER) {
        const float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->number, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ cx - w / 2, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, one.y, one.h) }, kit_c(p->text_dim), r->number, -1);
    } else if (r->icon) cui_draw_icon(ui, r->mark == M_GRIP ? CUI_ICON_GRIP_VERTICAL : r->icon, (cui_rect){ cx - 7, cy - 7, 14, 14 }, 14, r->mark == M_GRIP ? kit_c(p->text_dim) : tone);
    float right = row.x + row.w - LEAD_PAD - r->room;
    if (r->of) {
        const float w = lead_pips_w(ui, r->of);
        lead_pips(ui, (cui_rect){ one.x, one.y, right - one.x, one.h }, r->at, r->of);
        ui_faded_text(ui, row.x + r->text_x, right - w - 8, one, KIT_FONT, p->text, below, r->title);
    } else if (r->right[0]) {
        const float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->right, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, one.y, one.h) }, kit_c(p->text_dim), r->right, -1);
        ui_faded_text(ui, row.x + r->text_x, right - w - 8, one, KIT_FONT, r->dim ? p->text_muted : p->text, below, r->title);
    } else ui_faded_text(ui, row.x + r->text_x, right, one, KIT_FONT, r->dim ? p->text_muted : p->text, below, r->title);
    if (r->under[0]) ui_faded_text(ui, row.x + r->text_x, right, (cui_rect){ row.x, row.y + 23, row.w, 17 }, KIT_FONT_SMALL, r->warn ? p->warning : p->text_dim, below, r->under);
}

static void mark(const ui_work *w, int part, int n, bool hovered, row_paint *r) {
    r->mark = M_ICON;
    r->icon = CUI_ICON_CLOCK;
    switch (part) {
    case DOING:
        if (own_doing(w)) r->icon = w->why == YC_WAIT_TAKEN ? CUI_ICON_USER : CUI_ICON_SQUARE;
        else if (w->why != YC_WAIT_LIMIT && w->why != YC_WAIT_NET && w->why != YC_WAIT_CROWD) r->mark = M_RUN;
        break;
    case NEXT:
        r->mark = hovered ? M_GRIP : M_NUMBER;
        yb_snprintf(r->number, sizeof r->number, "%d", n);
        break;
    case IDEAS: r->icon = CUI_ICON_PLUS; break;
    case LOOK: r->icon = CUI_ICON_EYE; break;
    case PILE: if (w->why == YC_WAIT_LAND) r->mark = M_RUN; else if (w->why == YC_WAIT_MERGE) r->icon = CUI_ICON_CHECK; break;
    case YOURS: r->icon = CUI_ICON_MESSAGE_SQUARE; r->tone = KIT_TONE_WARNING; break;
    case OVER:
        r->icon = w->state == YC_WORK_MERGED ? CUI_ICON_CHECK : w->state == YC_WORK_UNDONE ? CUI_ICON_UNDO_2 : CUI_ICON_X;
        if (w->state == YC_WORK_MERGED) r->tone = KIT_TONE_ADDED;
        else r->dim = true;
        break;
    default: break;
    }
}

typedef struct { const char *icon, *tip; int does; } row_button;
enum { DO_START, DO_YES, DO_NO, DO_FINE, DO_MERGE };

static int buttons_of(const lead_view *v, const ui_work *w, int part, row_button b[2]) {
    int n = 0;
    if (part == NEXT && v->hand && !(w->flags & YC_WORKF_GO)) b[n++] = (row_button){ CUI_ICON_PLAY, TR(lead_start), DO_START };
    if (part == IDEAS) { b[n++] = (row_button){ CUI_ICON_CHECK, TR(lead_yes), DO_YES }; b[n++] = (row_button){ CUI_ICON_X, TR(lead_no), DO_NO }; }
    if (part == LOOK) b[n++] = (row_button){ CUI_ICON_CHECK, TR(lead_fine), DO_FINE };
    if (part == PILE && w->why == YC_WAIT_MERGE) b[n++] = (row_button){ CUI_ICON_GIT_BRANCH, TR(lead_merge), DO_MERGE };
    return n;
}

static void act(const lead_view *v, const ui_work *w, int does) {
    if (does == DO_START) ui_work_start(v->project, w->id);
    else if (does == DO_NO) drop(v, w);
    else if (does == DO_MERGE) ui_work_merge(v->project, w->id, false);
    else ui_work_send(v->project, does == DO_YES ? YC_WORKCMD_YES : YC_WORKCMD_LOOKED, w->id, NULL);
}

/* the row under the pointer, by last frame's place: it stays so while the pointer is on the buttons laid over it (threadlist.c's) */
static struct { int64_t item; int part; cui_rect r; } hot, hot_next;

/* the rows built this frame and the last, for the self test */
static struct { int64_t item; int part; cui_rect r; } rows_now[LINES], rows_was[LINES];
static int nrows_now, nrows_was, built;

static void work_row(cui_ctx *ui, const lead_view *v, const line *l, uint64_t ver, float box_y) {
    const ui_work *w = l->w;
    const int part = l->part == FOUND ? part_of(w) : l->part;
    const cui_vec2 m = cui_mouse_pos(ui);
    const bool drags = DR.on, lifted = drags && DR.item == w->id && l->part == NEXT, menu = cui_popover_is_open(ui, "more-menu") || cui_popover_is_open(ui, "work-menu");
    const bool on = hot.item == w->id && hot.part == l->part && m.x >= hot.r.x && m.x < hot.r.x + hot.r.w && m.y >= hot.r.y && m.y < hot.r.y + hot.r.h;
    const bool hovered = !drags && (kit_hovering(ui, "row") || on || menu), sent = l->part != OVER && lead_sent(ui, v, w->id);
    const bool has_more = (part == NEXT || part == LATER || part == PILE || part == DOING) && l->part != FOUND, has_now = l->part == NEXT && !v->hand;   /* (with the pointer; their room always) */
    const bool more = hovered && has_more, now = hovered && has_now;
    row_button b[2];
    const int nb = l->part == FOUND ? 0 : buttons_of(v, w, part, b);
    row_paint r;
    memset(&r, 0, sizeof r);
    lead_cut(w->title, sizeof r.title - 4, r.title, sizeof r.title);
    under(v, w, l->part, r.under, sizeof r.under);
    r.hovered = hovered;
    r.selected = v->at == w->id;
    r.warn = part == YOURS;
    r.lifted = lifted;
    mark(w, part, l->n, (hovered || lifted) && l->part == NEXT, &r);
    if (l->part == FOUND && r.mark == M_NUMBER) { r.mark = M_ICON; r.icon = CUI_ICON_CLOCK; }
    const int tools = nb + has_more + has_now;
    if (tools) r.room = tools * TOOL + TOOLS_RIGHT + 2 - LEAD_PAD;
    r.mark_x = l->in ? MARK_IN : MARK_X;
    r.text_x = l->in ? TEXT_IN : TEXT_X;
    if (part == DOING && w->steps) { r.at = w->at; r.of = w->steps; }
    else if (part == DOING && w->started && (w->state == YC_WORK_DOING || w->state == YC_WORK_CHECK)) {
        const int64_t s = lead_now() - w->started;
        kit_duration_text(r.right, sizeof r.right, s < 0 ? 0 : s > INT32_MAX ? INT32_MAX : (int)s);
        cui_request_wakeup(ui, 1);
    } else if (l->part == OVER && w->ended) lead_time(w->ended, r.right, sizeof r.right);
    if (r.mark == M_RUN) kit_wake_anim(ui, UI_STATE_FPS);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(l->h)) {
        const cui_canvas_result c = kit_painted(ui, "row", CUI_FILL, CUI_PX(l->h), paint_row, &r, sizeof r);
        if (nrows_now < LINES) { rows_now[nrows_now].item = w->id; rows_now[nrows_now].part = l->part; rows_now[nrows_now++].r = c.rect; }
        if (hovered && !menu) { hot_next.item = w->id; hot_next.part = l->part; hot_next.r = c.rect; }
        if (c.hovered && !menu && cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, r.title, -1).width > c.rect.w - r.text_x - LEAD_PAD - r.room) kit_tooltip(ui, w->title, UI_K_NONE);
        if (l->part == NEXT && c.hovered && !DR.on && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {   /* (a drag, once it has moved) */
            memset(&DR, 0, sizeof DR);
            DR.item = w->id;
            DR.from = m.y;
            DR.grab = m.y - c.rect.y;
            DR.y = c.rect.y - box_y;
            DR.to = l->n - 1;
            DR.ver = ver;
        }
        if (c.clicked && !drags && DR.frame != cui_frame_count(ui)) lead_show_item(w->id);
        if (l->part != OVER) kit_context_menu(ui, "work-menu") { lead_menu(ui, v, w); }
        if (nb || more || now)
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = TOOLS_RIGHT + (has_more && !more ? TOOL : 0), .gap = 2) {
                for (int i = 0; i < nb; i++) if (kit_icon_button_on(ui, b[i].icon, b[i].tip, !sent)) act(v, w, b[i].does);
                if (now && kit_icon_button_on(ui, CUI_ICON_PLAY, TR(lead_now_tip), !sent)) ui_work_start(v->project, w->id);
                if (more) kit_dropdown(ui, "more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .placement = CUI_PLACE_BOTTOM_END, .width = 200) { lead_menu(ui, v, w); }
            }
    }
}

static void show_more(int part, int pages_most) {
    if (part == OVER) { if (UI_L.pages < pages_most) UI_L.pages++; }
    else if (part < PARTS) UI_L.shown[part] = part <= LOOK ? UI_L.shown[part] + STEP : UI_WORKS_MAX;
}

static bool to_merge(const lead_view *v, int i) { return part_of(&v->list->works[i]) == PILE && v->list->works[i].why == YC_WAIT_MERGE; }

static void merge_link(cui_ctx *ui, const lead_view *v, const char *text) {   /* all that only wait for that, in their order (each once: what was asked for stands until the list says so) */
    if (!lead_link(ui, "ld-merge", text)) return;
    for (int i = 0; i < v->list->n; i++) if (to_merge(v, i) && ui_work_sent(v->project, v->list->works[i].id) <= 0) ui_work_merge(v->project, v->list->works[i].id, false);
}

static void one_line(cui_ctx *ui, const lead_view *v, const line *l, uint64_t ver, float box_y) {
    char s[120];
    switch (l->kind) {
    case L_HEAD:
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(l->h), .pad_x = LEAD_PAD, .pad_top = 14, .gap = 6, .align = CUI_ALIGN_CENTER) {
            lead_head(ui, l->text, l->n, l->part == YOURS ? KIT_TONE_WARNING : KIT_TONE_MUTED);
            if (l->act) { cui_box(ui, .width = CUI_FILL) {} merge_link(ui, v, l->act); }
        }
        break;
    case L_WORK: work_row(ui, v, l, ver, box_y); break;
    case L_NOTE: cui_row(ui, .width = CUI_FILL, .height = CUI_PX(l->h), .pad_x = LEAD_PAD, .align = CUI_ALIGN_CENTER) { kit_text(ui, l->text, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); } break;
    case L_DAY:
        lead_day(l->day, s, sizeof s);
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(l->h), .pad_left = l->in ? IN_X : LEAD_PAD, .pad_right = LEAD_PAD, .pad_top = 8, .align = CUI_ALIGN_CENTER) { kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
        break;
    case L_MORE: {
        const bool last = l->part == OVER && UI_L.pages >= PAGES;
        if (l->part != OVER) TRF(s, sizeof s, lead_more, TN("n", l->n));
        else if (last) TRF(s, sizeof s, lead_older_find, TN("n", l->n));
        else TRF(s, sizeof s, lead_older, TN("n", l->n));
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(l->h), .pad_left = (l->in ? TEXT_IN : TEXT_X) - (last ? 0 : 8), .align = CUI_ALIGN_CENTER) {
            if (last) kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            else if (kit_link(ui, "more", s)) show_more(l->part, PAGES);
        }
        break;
    }
    default: break;
    }
}

#define SEEK_FRAMES 120
static struct { int64_t item; int frames; bool added, found; float y, to; } seek;   /* one gone to from elsewhere, or just added: scrolled to, once its line is there; y: how far the list was scrolled as its lines were laid last, to: how far it is to be */

static void seek_in(const lines *q, cui_rect box) {   /* in view or not: every line's place is known. (Not scrolled from here: in the scrolled part its name is another) */
    if (!seek.item || box.h <= 0 || view_r.h <= 0) return;
    for (int i = 0; i < q->n; i++) {
        const line *l = &q->l[i];
        if (!l->w || l->w->id != seek.item) continue;
        const float y = box.y + l->y - view_r.y;
        if (y >= 0 && y + l->h <= view_r.h) { seek.item = 0; return; }
        seek.to = seek.y + y + l->h / 2 - view_r.h / 2;
        seek.found = true;
        return;
    }
}

/* the lines of a box, those in view: each a layer of the box as high as its end, the line at that layer's foot, so that it can glide over the others */
static void draw(cui_ctx *ui, const lead_view *v, const char *id, const lines *q, uint64_t ver) {
    if (!q->n) return;
    const cui_rect r = cui_get_rect(ui, cui_make_id(ui, id));
    seek_in(q, r);
    float top = -100, bottom = 1000;   /* (its first frame: about a screen of them) */
    if (r.h > 0 && view_r.h > 0) { top = view_r.y - r.y - 100; bottom = view_r.y + view_r.h - r.y + 100; }
    cui_box(ui, .id = id, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(q->h)) {
        const line *over = NULL;       /* the one that is dragged: last, over the others */
        for (int i = 0; i < q->n; i++) {
            const line *l = &q->l[i];
            if (l->kind == L_WORK && l->part == NEXT && DR.on && DR.item == l->w->id) { over = l; continue; }
            if (l->y + l->h < top || l->y > bottom) continue;
            built++;
            if (l->w) cui_push_id_int(ui, (int)l->w->id);
            else { cui_push_id_int(ui, -(l->kind * PARTS * 2 + l->part)); if (l->day) cui_push_id_int(ui, (int)(l->day / 3600)); }
            const float y = cui_animate_ease(ui, cui_make_id(ui, "y"), l->y, GLIDE);
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(y + l->h), .pad_top = y, .opacity = l->w ? seen(ui, l->w->id) : 1) { one_line(ui, v, l, ver, r.y); }
            if (l->day) cui_pop_id(ui);
            cui_pop_id(ui);
        }
        if (over) {
            built++;
            cui_push_id_int(ui, (int)over->w->id);
            cui_animate_ease(ui, cui_make_id(ui, "y"), DR.y, 0);   /* (let go, it glides from there) */
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(DR.y + over->h), .pad_top = DR.y) { one_line(ui, v, over, ver, r.y); }
            cui_pop_id(ui);
        }
    }
}

/* ---- the drag, each frame, before the lines are laid: first: where those next begin in their box ---- */
static void dragged(cui_ctx *ui, const lead_view *v, uint64_t ver, float first) {
    if (!DR.item || DR.sent > 0) return;
    const cui_vec2 m = cui_mouse_pos(ui);
    const cui_rect box = cui_get_rect(ui, cui_make_id(ui, "ld-rows"));
    const bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    if (!DR.on) {
        if (!down) { DR.item = 0; return; }
        if (m.y - DR.from < DRAG_FROM && DR.from - m.y < DRAG_FROM) return;
        DR.on = true;
    }
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) { DR.item = 0; DR.on = false; DR.frame = cui_frame_count(ui); return; }
    cui_set_cursor(ui, CUI_CURSOR_MOVE);
    DR.y = m.y - DR.grab - box.y;
    if (DR.y < first) DR.y = first;
    if (DR.y > box.h - ROW1) DR.y = box.h - ROW1;
    float y = first, own = ROW1;
    char s[400];
    int to = 0, n = 0;
    for (int i = 0; i < v->list->n; i++) if (v->list->works[i].id == DR.item) own = *under(v, &v->list->works[i], NEXT, s, sizeof s) ? ROW2 : ROW1;
    const float middle = DR.y + own / 2;
    const ui_work *w = NULL;
    for (int i = 0; i < v->list->n; i++) {
        const ui_work *x = &v->list->works[i];
        if (x->id == DR.item) w = x;
        if (x->id == DR.item || part_of(x) != NEXT) continue;
        const float h = *under(v, x, NEXT, s, sizeof s) ? ROW2 : ROW1;
        n++;
        if (middle > y + h / 2) to = n;
        y += h;
    }
    const int most = UI_L.shown[NEXT] - 1 < n ? UI_L.shown[NEXT] - 1 : n;
    DR.to = to > most ? most : to;
    if (down) {   /* near an end of what is seen: the list goes on under it */
        const cui_scroll_info sc = cui_scroll_get(ui, "ld-scroll");
        const float up = view_r.y + DRAG_EDGE - m.y, past = m.y - (view_r.y + view_r.h - DRAG_EDGE), by = (up > 0 ? -up : past > 0 ? past : 0) * 12 * cui_delta_time(ui);
        if (by) { cui_scroll_jump(ui, "ld-scroll", sc.y + by < 0 ? 0 : sc.y + by); cui_request_wakeup(ui, 0); }
        return;
    }
    DR.on = false;
    DR.frame = cui_frame_count(ui);
    if (w && part_of(w) == NEXT) put_at(ui, v, ver, w, DR.to);
    else DR.item = 0;
}

/* ---- the boxes ---- */

static int by_asked(const void *a, const void *b) {
    const ui_work *x = *(const ui_work *const *)a, *y = *(const ui_work *const *)b;
    return x->asked != y->asked ? (x->asked < y->asked ? -1 : 1) : (x->id > y->id) - (x->id < y->id);
}

static void yours(cui_ctx *ui, const lead_view *v, uint64_t ver) {   /* what waits for the person, the one that has waited longest first; the list itself, stopped by three in a row, before them */
    const ui_lead_list *l = v->list;
    const ui_work *w[UI_WORKS_MAX];
    int n = 0;
    bool paused = false;
    for (int i = 0; i < l->n; i++) {
        if (part_of(&l->works[i]) == YOURS) w[n++] = &l->works[i];
        paused |= l->works[i].why == YC_WAIT_PAUSE;
    }
    yb_qsort(w, (size_t)n, sizeof w[0], by_asked);
    if (paused && l->pause == YC_LEAD_BROKEN) cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 12) { lead_broken_card(ui, v); }
    if (!n) return;
    static line at[LINES];
    lines q = { at, 0, LINES, 0 };
    put_head(&q, YOURS, TR(lead_yours), n);
    for (int i = 0; i < n && i < UI_L.shown[YOURS]; i++) put_work(&q, v, w[i], YOURS, 0);
    put_more(&q, YOURS, n - UI_L.shown[YOURS]);
    draw(ui, v, "ld-yours", &q, ver);
}

static void ready(cui_ctx *ui, const lead_view *v, uint64_t ver, int looks, int pile) {   /* done: to look at, which holds nothing up; and those that only are not in the main branch yet */
    if (!looks && !pile) return;
    static line at[LINES];
    lines q = { at, 0, LINES, 0 };
    line *head = put_head(&q, LOOK, TR(lead_ready), looks + pile);
    int n = 0;
    for (int i = 0; i < v->list->n; i++) n += to_merge(v, i);
    if (n > 1) head->act = TR(lead_merge_all);
    for (int part = LOOK; part <= PILE; part++) {
        int k = 0;
        for (int i = 0; i < v->list->n; i++) if (part_of(&v->list->works[i]) == part && k++ < UI_L.shown[part]) put_work(&q, v, &v->list->works[i], part, 0);
        put_more(&q, part, k - UI_L.shown[part]);
    }
    draw(ui, v, "ld-ready", &q, ver);
}

/* why nothing is being done, where that is not plain from what is over it; NULL it is */
static const char *idle(const lead_view *v) {
    if (v->l && v->l->pause) return TR(lead_idle_stopped);
    if (v->hand) return NULL;   /* (said at the top: what they start is done) */
    return v->l && v->l->yours ? TR(lead_idle_yours) : TR(lead_idle_none);
}

static void main_rows(cui_ctx *ui, const lead_view *v, uint64_t ver) {   /* being done, next, not decided */
    static line at[LINES];
    lines q = { at, 0, LINES, 0 };
    const ui_lead_list *l = v->list;
    int n[PARTS] = { 0 };
    for (int i = 0; i < l->n; i++) n[part_of(&l->works[i])]++;
    if (n[DOING]) {
        put_head(&q, DOING, TR(lead_doing), n[DOING]);
        for (int i = 0; i < l->n; i++) if (part_of(&l->works[i]) == DOING) put_work(&q, v, &l->works[i], DOING, 0);
    } else if (n[NEXT] && idle(v)) {
        put_head(&q, DOING, TR(lead_doing), 0);
        put(&q, L_NOTE, DOING, NOTE_H)->text = idle(v);
    }
    if (n[NEXT]) {
        put_head(&q, NEXT, TR(lead_next), n[NEXT]);
        dragged(ui, v, ver, q.h);
        const ui_work *next[UI_WORKS_MAX];
        const int k = next_in_order(ui, l, ver, next);
        for (int i = 0; i < k && i < UI_L.shown[NEXT]; i++) put_work(&q, v, next[i], NEXT, i + 1);
        put_more(&q, NEXT, k - UI_L.shown[NEXT]);
    } else DR.item = 0;
    if (n[IDEAS]) {
        put_head(&q, IDEAS, TR(lead_ideas), n[IDEAS]);
        int k = 0;
        for (int i = 0; i < l->n; i++) if (part_of(&l->works[i]) == IDEAS && k++ < UI_L.shown[IDEAS]) put_work(&q, v, &l->works[i], IDEAS, 0);
        put_more(&q, IDEAS, k - UI_L.shown[IDEAS]);
    }
    draw(ui, v, "ld-rows", &q, ver);
}

static void later(cui_ctx *ui, const lead_view *v, int n, uint64_t ver) {
    if (!n) return;
    static line at[LINES];
    lines q = { at, 0, LINES, 0, true };
    float fold;
    char count[16];
    yb_snprintf(count, sizeof count, "%d", n);
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(10)) {}
    if (kit_group(ui, "ld-later", UI_L.later, &fold, .title = TR(lead_later), .count = count, .box = KIT_NO_BOX, .height = ROW1) == KIT_HIT_ROW) UI_L.later = !UI_L.later;
    for (int i = 0; i < v->list->n; i++) if (part_of(&v->list->works[i]) == LATER) put_work(&q, v, &v->list->works[i], LATER, 0);
    if (!kit_fold_begin(ui, fold, UI_L.later, q.h)) return;
    draw(ui, v, "ld-later-rows", &q, ver);
    kit_fold_end(ui);
}

/* those over, by the day they were: their first page is asked for all the time (how many there are), the others as they are scrolled for */
static lines over_lines(const lead_view *v, bool in, const char *find, int pages, int *total, bool *here) {
    static line at[OVER_LINES];
    lines q = { at, 0, OVER_LINES, 0, in };
    int64_t from = INT64_MAX;    /* the day's midnight */
    int n = 0;
    *total = 0;
    *here = false;
    for (int i = 0; i < pages; i++) {
        const ui_lead_over *p = ui_lead_over_use(v->project, find, i, NULL);
        if (!p) break;
        *here = true;
        *total = p->total;
        for (int k = 0; k < p->n; k++, n++) {
            if (p->works[k].ended < from) { from = ui_midnight(p->works[k].ended); put(&q, L_DAY, OVER, DAY_H)->day = from; }
            put_work(&q, v, &p->works[k], OVER, 0);
        }
        if ((i + 1) * YC_LEAD_PAGE >= p->total) break;
    }
    if (*total > n) put_more(&q, OVER, *total - n);
    return q;
}

static void over(cui_ctx *ui, const lead_view *v, const lines *q, int total, uint64_t ver) {
    if (!total) return;
    float fold;
    char count[16];
    yb_snprintf(count, sizeof count, "%d", total);
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(10)) {}
    if (kit_group(ui, "ld-over", UI_L.over, &fold, .title = TR(lead_over), .count = count, .box = KIT_NO_BOX, .height = ROW1) == KIT_HIT_ROW) UI_L.over = !UI_L.over;
    if (!kit_fold_begin(ui, fold, UI_L.over, q->h)) return;
    draw(ui, v, "ld-over-rows", q, ver);
    kit_fold_end(ui);
}

/* ---- one found by its words ---- */

static bool has(const char *text, const char *word) {   /* as the core looks among those over: a small letter is a capital one, of the Latin ones */
    const size_t n = strlen(word);
    for (; *text; text++) {
        size_t i = 0;
        while (i < n && text[i]) {
            const char a = text[i], b = word[i];
            if ((a >= 'A' && a <= 'Z' ? a + 32 : a) != (b >= 'A' && b <= 'Z' ? b + 32 : b)) break;
            i++;
        }
        if (i == n) return true;
    }
    return !n;
}

static const char *wanted(void) {   /* what is typed, without the spaces round it; the frame's */
    static char s[sizeof UI_L.find];
    const char *a = UI_L.find;
    while (*a == ' ') a++;
    size_t n = strlen(a);
    while (n && a[n - 1] == ' ') n--;
    memcpy(s, a, n);
    s[n] = 0;
    return s;
}

#define TYPED_REST 0.15
static void find_field(cui_ctx *ui) {
    char was[sizeof UI_L.find];
    memcpy(was, UI_L.find, sizeof was);
    cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 10) { kit_search_field(ui, "ld-find", UI_L.find, sizeof UI_L.find, TR(lead_find), false, NULL); }
    if (strcmp(was, UI_L.find)) UI_L.typed = cui_time(ui);
    if (!strcmp(UI_L.asked, wanted())) return;
    const double left = UI_L.typed + TYPED_REST - cui_time(ui);
    if (left > 0) cui_request_wakeup(ui, (float)left);
    else { yb_snprintf(UI_L.asked, sizeof UI_L.asked, "%s", wanted()); UI_L.pages = 1; }
}

static void found(cui_ctx *ui, const lead_view *v, uint64_t ver) {
    static line at[LINES];
    lines q = { at, 0, LINES, 0 };
    const char *find = wanted();
    int n = 0, total = 0;
    bool here = true;
    for (int i = 0; i < v->list->n; i++) n += has(v->list->works[i].title, find);
    if (n) put_head(&q, FOUND, TR(lead_not_over), n);
    for (int i = 0; i < v->list->n; i++) if (has(v->list->works[i].title, find)) put_work(&q, v, &v->list->works[i], FOUND, 0);
    draw(ui, v, "ld-found", &q, ver);
    lines o = { 0 };
    if (*UI_L.asked) o = over_lines(v, false, UI_L.asked, UI_L.pages, &total, &here);
    if (total) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(HEAD_H), .pad_x = LEAD_PAD, .pad_top = 14, .align = CUI_ALIGN_CENTER) { lead_head(ui, TR(lead_over), total, KIT_TONE_MUTED); }
        draw(ui, v, "ld-found-over", &o, ver);
    }
    if (!n && !total && here && !strcmp(UI_L.asked, find)) {
        char s[240];
        TRF(s, sizeof s, lead_find_none, TS("q", find));
        cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14) { kit_text(ui, s, .tone = KIT_TONE_DIM, .fill = true, .anywhere = true); }
    }
}

/* ---- all of it ---- */

void lead_list_seek(int64_t item) { seek.item = item; seek.frames = SEEK_FRAMES; seek.added = true; seek.found = false; UI_L.find[0] = 0; }
void lead_list_forget(void) {
    look_at(0);
    memset(&WAS, 0, sizeof WAS);
    memset(&DR, 0, sizeof DR);
    seek.item = 0;
}

/* before the lines are laid: it is among those shown. One gone to that is in a folded part stays there; one just added may not have come yet */
static void sought(cui_ctx *ui, const lead_view *v) {
    if (v->at != UI_L.at) {
        UI_L.at = v->at;
        if (v->at) { seek.item = v->at; seek.frames = SEEK_FRAMES; seek.added = seek.found = false; }
    }
    if (!seek.item) return;
    const ui_work *w = ui_work_in(v->list, seek.item);
    const int part = w ? part_of(w) : OVER;
    if ((!seek.added && (part == LATER ? !UI_L.later : part == OVER && !UI_L.over)) || --seek.frames <= 0) { seek.item = 0; return; }
    if (w) {
        int before = 0;
        for (int i = 0; i < v->list->n; i++) {
            const ui_work *x = &v->list->works[i];
            before += part_of(x) == part && (part == YOURS ? by_asked(&x, &w) < 0 : x < w);
        }
        if (part < PARTS && UI_L.shown[part] <= before) UI_L.shown[part] = before + 1;
    }
    seek.y = cui_scroll_get(ui, "ld-scroll").y;
    if (seek.found) {
        cui_scroll_to(ui, "ld-scroll", seek.to > 0 ? seek.to : 0);
        seek.found = false;
    }
    cui_request_wakeup(ui, 0.05f);
}

static float test_y = -1;    /* self test: the scroll moved there */
static int test_frames;
static double spent;

void lead_list(cui_ctx *ui, const lead_view *v) {
    const double from = yb_now();
    const ui_res *r;
    const ui_lead_list *l = ui_lead_list_use(v->project, &r);
    look_at(v->project);
    memcpy(rows_was, rows_now, sizeof rows_now[0] * (size_t)nrows_now);
    nrows_was = nrows_now;
    nrows_now = built = 0;
    hot = hot_next;
    memset(&hot_next, 0, sizeof hot_next);
    if (!l) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 12) { ui_res_wait(ui, r, "ld-wait", 7, 40, 0); }
        return;
    }
    came(ui, v, l, r->ver);
    int n[PARTS] = { 0 }, total = 0;
    bool here;
    for (int i = 0; i < l->n; i++) n[part_of(&l->works[i])]++;
    const lines o = over_lines(v, true, NULL, UI_L.over ? UI_L.pages : 1, &total, &here);
    if (l->n > FIND_FROM || total > FIND_OVER || UI_L.find[0]) find_field(ui);
    cui_push_id_int(ui, (int)v->project);   /* (another project's lines do not glide from this one's) */
    if (test_y >= 0 && test_frames > 0) { test_frames--; cui_scroll_jump(ui, "ld-scroll", test_y); }
    view_r = cui_get_rect(ui, cui_make_id(ui, "ld-scroll"));
    if (!UI_L.find[0]) sought(ui, v);
    cui_scroll(ui, .id = "ld-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_bottom = 14) {
            if (wanted()[0]) found(ui, v, r->ver);
            else if (!l->n && !total && here) {
                cui_column(ui, .width = CUI_FILL, .pad_x = 30, .pad_top = 40, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    kit_text(ui, TR(lead_none), .medium = true, .center = true);
                    kit_text(ui, v->whole ? TR(lead_none_hand) : TR(lead_none_says), .tone = KIT_TONE_MUTED, .center = true, .fill = true);
                }
            } else {
                yours(ui, v, r->ver);
                ready(ui, v, r->ver, n[LOOK], n[PILE]);
                main_rows(ui, v, r->ver);
                if (l->more) {
                    char s[80];
                    TRF(s, sizeof s, lead_left_out, TN("n", l->more));
                    cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 10) { kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .fill = true); }
                }
                later(ui, v, n[LATER], r->ver);
                over(ui, v, &o, total, r->ver);
            }
        }
    }
    cui_pop_id(ui);
    spent = (yb_now() - from) * 1000;
}

/* ---- self test ---- */
int ui_lead_test_built(double *ms) { *ms = spent; return built; }
cui_rect ui_lead_test_row(int64_t item) {   /* where its row was last frame; h 0: not built */
    for (int i = 0; i < nrows_was; i++) if (rows_was[i].item == item) return rows_was[i].r;
    return (cui_rect){ 0 };
}
bool ui_lead_test_in_view(int64_t item) { const cui_rect r = ui_lead_test_row(item); return r.h > 0 && r.y >= view_r.y - 1 && r.y + r.h <= view_r.y + view_r.h + 1; }
void ui_lead_test_list(const char *find, int later_open, int over_open, float y) {   /* -1: as it is */
    if (find) { yb_snprintf(UI_L.find, sizeof UI_L.find, "%s", find); UI_L.typed = 0; }
    if (later_open >= 0) UI_L.later = later_open;
    if (over_open >= 0) UI_L.over = over_open;
    if (y >= 0) { test_y = y; test_frames = 20; }
}
