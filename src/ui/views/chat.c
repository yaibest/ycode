/* The conversation: the header, the items of the selected thread (built only
 * near the view, so long threads stay fast), the composer, and the terminal. */
#include "ui/term/term.h"
#include "ui/res.h"
#include "ui/ui_internal.h"
#include "proto/items.h"
#include <cui/cui_app.h>
#include <string.h>
#include <yyjson.h>

#define ITEM_GAP 14.0f
#define BUILD_MARGIN 1200.0f   /* points above and below the view that are still built */
#define CONTENT_FADE 0.15      /* seconds an item's content takes to fade in over its placeholder */


/* ---- items ---- */

/* the plan: "Plan" and how far it is, then a row per step with its mark (done, running, waiting) */
typedef struct { char text[200]; int status; float turn; bool head; char count[24]; } plan_paint;

static void paint_plan_row(cui_ctx *ui, cui_rect r, void *user) {
    const plan_paint *w = user;
    const yc_palette *p = ui_pal();
    float cy = r.y + r.h / 2, x = r.x + 20, ty = ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h);
    if (w->head) {
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, r.y, r.h) }, ui_c(p->text_dim), TR(chat_plan), -1);
        float cw = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, w->count, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ r.x + r.w - 12 - cw, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, r.y, r.h) },
                      ui_c(p->text_dim), w->count, -1);
        return;
    }
    if (w->status == CUI_TASK_DONE) ui_icon_check(ui, x + 6, cy, 10, ui_c(p->git[YC_GIT_ADDED]));
    else if (w->status == CUI_TASK_RUNNING) ui_icon_refresh(ui, x + 6, cy, w->turn, ui_c(p->accent));
    else cui_draw_circle(ui, (cui_vec2){ x + 6, cy }, 2.5f, ui_c(p->text_dim));
    cui_push_clip(ui, (cui_rect){ x + 20, r.y, r.w - (x + 20 - r.x) - 8, r.h });
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ x + 20, ty }, ui_c(w->status == CUI_TASK_DONE ? p->text_muted : p->text), w->text, -1);
    cui_pop_clip(ui);
}

static void plan_item(cui_ctx *ui, ui_item *it) {
    yyjson_doc *d = it->text.p ? yyjson_read(it->text.p, it->text.len, 0) : NULL;
    size_t i, cnt;
    yyjson_val *e;
    int n = 0, done = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, cnt, e) {
        const char *st = yyjson_get_str(yyjson_obj_get(e, "status"));
        n++;
        done += st && !strcmp(st, "completed");
    }
    if (n) {
        plan_paint head;
        memset(&head, 0, sizeof head);
        head.head = true;
        TRF(head.count, sizeof head.count, chat_plan_count, TN("done", done), TN("n", n));
        ui_painted(ui, "plan-head", CUI_FILL, CUI_PX(UI_TREE_ROW), paint_plan_row, &head, sizeof head);
        int k = 0;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, cnt, e) {
            const char *st = yyjson_get_str(yyjson_obj_get(e, "status"));
            const char *c = yyjson_get_str(yyjson_obj_get(e, "content"));
            plan_paint pp;
            memset(&pp, 0, sizeof pp);
            snprintf(pp.text, sizeof pp.text, "%s", c ? c : "");
            pp.status = !st ? CUI_TASK_PENDING : !strcmp(st, "completed") ? CUI_TASK_DONE : !strcmp(st, "in_progress") ? CUI_TASK_RUNNING : CUI_TASK_PENDING;
            pp.turn = (float)cui_time(ui) * 1.25f;
            if (pp.status == CUI_TASK_RUNNING) cui_request_wakeup(ui, 1.0f / 30);
            char id[24];
            snprintf(id, sizeof id, "step-%d", k++);
            ui_painted(ui, id, CUI_FILL, CUI_PX(UI_TREE_ROW), paint_plan_row, &pp, sizeof pp);
        }
    }
    yyjson_doc_free(d);
}

/* ---- the agent's items in Winc's look (design 6) ---- */

/* which items are open (tool calls, thoughts) and since when, by thread and item */
#define MAX_OPEN 256
static struct { int64_t key; bool open; double since; } opened[MAX_OPEN];
static int nopened;

static int64_t item_key(const ui_thread *t, const ui_item *it) { return t->id * 1000003 + it->seq; }
static int64_t run_key(const ui_thread *t, const ui_item *head) { return -item_key(t, head) - 1; }   /* a run's row: not its first tool's own */

static int open_slot(int64_t key) {
    for (int i = 0; i < nopened; i++) if (opened[i].key == key) return i;
    return -1;
}

static bool item_open(int64_t key, bool fallback) {
    int i = open_slot(key);
    return i < 0 ? fallback : opened[i].open;
}

static void item_toggle(int64_t key, bool was, double now) {
    int i = open_slot(key);
    if (i < 0) {
        if (nopened == MAX_OPEN) { memmove(&opened[0], &opened[1], sizeof opened[0] * (MAX_OPEN - 1)); nopened--; }
        i = nopened++;
        opened[i].key = key;
    }
    opened[i].open = !was;
    opened[i].since = now;
}

/* the chevron's angle: right when closed, down when open, turning over 160 ms (design 6) */
static float chevron_angle(int64_t key, bool open, double now) {
    int i = open_slot(key);
    float t = i < 0 ? 1 : (float)((now - opened[i].since) / 0.16);
    if (t > 1) t = 1;
    float from = open ? 0 : 1.5707963f, to = open ? 1.5707963f : 0;
    return from + (to - from) * t;
}

/* a tool's kind (the ACP kind in its text, "list" ycode's own): its icon, verbs and the run's count */
enum { TK_READ, TK_EDIT, TK_SEARCH, TK_EXECUTE, TK_FETCH, TK_OTHER, TK_LIST, TK_AGENT, TK_COUNT };   /* list, agent: ycode's own */

/* a 14 point line mark for the kind, centered on (cx, cy) (research/ycode-对话页优化设计.html 6.1) */
static void tool_icon(cui_ctx *ui, int kind, float cx, float cy, cui_color c) {
    switch (kind) {
    case TK_READ: ui_icon_files(ui, cx, cy, 0.85f, c); break;
    case TK_EDIT:   /* a pencil: its body, the tip's edge, a line under it */
        cui_draw_line(ui, (cui_vec2){ cx - 4.0f, cy + 3.0f }, (cui_vec2){ cx + 3.0f, cy - 4.0f }, 2.4f, c);
        cui_draw_line(ui, (cui_vec2){ cx - 5.0f, cy + 4.6f }, (cui_vec2){ cx - 3.6f, cy + 1.8f }, 1.2f, c);
        cui_draw_line(ui, (cui_vec2){ cx - 1.0f, cy + 5.5f }, (cui_vec2){ cx + 5.5f, cy + 5.5f }, 1.2f, c);
        break;
    case TK_SEARCH: ui_icon_search(ui, cx, cy, 0.85f, c); break;
    case TK_EXECUTE: ui_icon_terminal(ui, cx, cy, c); break;
    case TK_FETCH:   /* a globe: the ring, the equator, a meridian */
        cui_draw_arc(ui, (cui_vec2){ cx, cy }, 5.6f, 0, 6.2832f, 1.2f, c);
        cui_draw_line(ui, (cui_vec2){ cx - 5.6f, cy }, (cui_vec2){ cx + 5.6f, cy }, 1.1f, c);
        cui_draw_arc(ui, (cui_vec2){ cx + 6.0f, cy }, 7.4f, 2.43f, 3.85f, 1.1f, c);
        cui_draw_arc(ui, (cui_vec2){ cx - 6.0f, cy }, 7.4f, -0.71f, 0.71f, 1.1f, c);
        break;
    case TK_LIST: ui_icon_folder_line(ui, cx, cy, c); break;
    case TK_AGENT: ui_icon_sessions(ui, cx, cy, 0.8f, c); break;   /* a sub-agent: a conversation of its own */
    default: ui_icon_gear(ui, cx, cy, c); break;
    }
}

/* a row of 24 like the files tree's: chevron, the kind's icon (or a mark), the verb, what it works on muted */
typedef struct {
    char verb[64], arg[192];
    int mark;               /* 0 waiting, 1 running, 2 done, 3 failed, 4 thought, 5 waiting for you */
    int icon;               /* TK_*, -1 the mark instead */
    float angle;
    double now;             /* the shimmer's clock */
    bool hovered, chevron, shimmer;
} item_row_paint;

#define SHIMMER_PERIOD 1.6   /* seconds a sweep takes (CUI's shimmer text: 0.6 a second) */
#define SHIMMER_SLICES 8

static void row_text(cui_ctx *ui, const item_row_paint *w, float x, float ty, cui_color verb_c, cui_color arg_c) {
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ x, ty }, verb_c, w->verb, -1);
    if (w->verb[0]) x += cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, w->verb, -1).width + 6;
    if (w->arg[0]) cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ x, ty }, arg_c, w->arg, -1);
}

static void paint_item_row(cui_ctx *ui, cui_rect r, void *user) {
    const item_row_paint *w = user;
    const yc_palette *p = ui_pal();
    if (w->hovered) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    float cy = r.y + r.h / 2, x = r.x + 6;
    if (w->chevron) ui_icon_chevron(ui, x + 4, cy, 6, w->angle, ui_c(p->text_dim));
    x += 14;
    if (w->icon >= 0)   /* the kind's icon, in the state's color */
        tool_icon(ui, w->icon, x + 6, cy, ui_c(w->mark == 3 ? p->error : w->mark == 5 ? p->warning : p->text_muted));
    else switch (w->mark) {
    case 2: ui_icon_check(ui, x + 6, cy, 10, ui_c(p->text_dim)); break;
    case 3: cui_draw_circle(ui, (cui_vec2){ x + 6, cy }, 3.5f, ui_c(p->error)); break;
    case 4: break;
    case 5: cui_draw_circle(ui, (cui_vec2){ x + 6, cy }, 3.5f, ui_c(p->warning)); break;
    default: cui_draw_circle(ui, (cui_vec2){ x + 6, cy }, 2.5f, ui_c(p->text_dim)); break;
    }
    if (w->icon >= 0 || w->mark != 4) x += 20;
    float ty = ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h);
    cui_rect clip = { x, r.y, r.x + r.w - 8 - x, r.h };
    cui_push_clip(ui, clip);
    if (!w->shimmer) row_text(ui, w, x, ty, ui_c(w->mark == 4 ? p->text_dim : p->text), ui_c(p->text_muted));
    else {   /* running: muted, a lighter band sweeping across it (drawn again in slices under the band) */
        cui_color base = ui_c(p->text_muted), hi = ui_c(p->text);
        row_text(ui, w, x, ty, base, base);
        float vw = w->verb[0] ? cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, w->verb, -1).width + 6 : 0;
        float span = vw + cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, w->arg, -1).width, band = UI_FONT * 3.2f;
        if (span > clip.w) span = clip.w;
        double f = fmod(w->now, SHIMMER_PERIOD) / SHIMMER_PERIOD;
        float at = x - band + (span + 2 * band) * (float)f, slice = band / SHIMMER_SLICES;
        for (int k = 0; k < SHIMMER_SLICES; k++) {
            float sx = at - band / 2 + (float)k * slice;
            if (sx + slice < x || sx > x + span) continue;
            cui_color c = cui_mix(base, hi, sinf(3.14159265f * ((float)k + 0.5f) / SHIMMER_SLICES));
            cui_push_clip(ui, (cui_rect){ sx, r.y, slice, r.h });
            row_text(ui, w, x, ty, c, c);
            cui_pop_clip(ui);
        }
    }
    cui_pop_clip(ui);
}

static int tool_kind_of(const ui_item *it) {   /* the ACP kind in its text */
    static const char *const kinds[] = { "read", "edit", "search", "execute", "fetch", "other", "list", "agent" };
    if (!it->loaded || !it->text.p) return TK_OTHER;
    size_t kn = strcspn(it->text.p, "\n");   /* its first line: a sub-agent's steps follow (yc_ev_tool_note) */
    for (int k = 0; k < TK_COUNT; k++) if (strlen(kinds[k]) == kn && !strncmp(it->text.p, kinds[k], kn)) return k;
    if (!strcmp(it->text.p, "delete") || !strcmp(it->text.p, "move")) return TK_EDIT;
    return TK_OTHER;
}

/* A tool's row: its kind's verb in the tense of its state, then what it works on ("Reading
 * src/main.c", "Read src/main.c", "Running make", a finished command just itself). The object comes
 * from the title the driver gave: "$ make" a command, "Read: a.c" (one word, a colon) a tool and its
 * argument; any other title (an ACP agent's own words) is shown as it is, the kind's icon beside it. */
/* what a tool's title says it works on: "$ make" -> "make", "Read: a.c" -> "a.c" (one word, a colon);
 * NULL for any other title (an agent's own words) */
static const char *title_object(const char *src) {
    if (src[0] == '$' && src[1] == ' ') return src + 2;
    size_t n = strcspn(src, "\n"), w = strcspn(src, ": ");
    if (w > 0 && w < 32 && w < n && src[w] == ':' && src[w + 1] == ' ') return src + w + 2;
    return NULL;
}

/* a kind from a title alone (a request whose tool row is not here): its tool's name */
static int title_kind(const char *src) {
    static const struct { const char *name; int kind; } names[] = {
        { "Bash", TK_EXECUTE }, { "run", TK_EXECUTE }, { "Read", TK_READ }, { "read", TK_READ }, { "Edit", TK_EDIT }, { "Write", TK_EDIT },
        { "MultiEdit", TK_EDIT }, { "write", TK_EDIT }, { "edit", TK_EDIT }, { "Grep", TK_SEARCH }, { "Search", TK_SEARCH }, { "Glob", TK_LIST },
        { "LS", TK_LIST }, { "List", TK_LIST }, { "WebFetch", TK_FETCH }, { "WebSearch", TK_FETCH }, { "Agent", TK_AGENT }, { "Task", TK_AGENT } };
    if (src[0] == '$' && src[1] == ' ') return TK_EXECUTE;
    size_t w = strcspn(src, ": \n");
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (strlen(names[i].name) == w && !strncmp(src, names[i].name, w)) return names[i].kind;
    return TK_OTHER;
}

/* a sub-agent's steps: the lines after the kind in its tool's text; *at their start (NULL: only counted) */
static int tool_steps(const ui_item *it, const char **at) {
    if (at) *at = NULL;
    if (!it->loaded || !it->text.p) return 0;
    const char *nl = memchr(it->text.p, '\n', it->text.len);
    if (!nl) return 0;
    if (at) *at = nl + 1;
    int n = 1;
    for (const char *q = nl + 1; q < it->text.p + it->text.len; q++) n += *q == '\n';
    return n;
}

static void tool_phrase(const ui_item *it, item_row_paint *rp) {
    static const int now_ids[TK_COUNT] = { TR_chat_tool_read_now, TR_chat_tool_edit_now, TR_chat_tool_search_now, TR_chat_tool_execute_now,
                                           TR_chat_tool_fetch_now, TR_chat_tool_other_now, TR_chat_tool_list_now, TR_chat_tool_agent_now };
    static const int done_ids[TK_COUNT] = { TR_chat_tool_read_done, TR_chat_tool_edit_done, TR_chat_tool_search_done, -1,
                                            TR_chat_tool_fetch_done, TR_chat_tool_other_done, TR_chat_tool_list_done, TR_chat_tool_agent_done };
    int kind = tool_kind_of(it);
    const char *src = it->title ? it->title : TR(chat_tool);
    size_t n = strcspn(src, "\n");
    const char *obj = title_object(src);
    if (kind == TK_OTHER) obj = src;   /* "server: tool", a tool's own name: all of it is what was called */
    bool running = it->status == CUI_TASK_RUNNING || it->status == CUI_TASK_PENDING, failed = it->status == CUI_TASK_FAILED;
    rp->icon = kind;
    rp->mark = running ? 1 : failed ? 3 : it->status == CUI_TASK_DONE ? 2 : 0;
    rp->shimmer = it->status == CUI_TASK_RUNNING;
    rp->verb[0] = rp->arg[0] = 0;
    if (!obj) { snprintf(rp->verb, sizeof rp->verb, "%.*s", (int)(n < 63 ? n : 63), src); return; }   /* the agent's own words */
    int id = running ? now_ids[kind] : kind == TK_EXECUTE ? (failed ? TR_chat_tool_execute_failed : -1) : done_ids[kind];
    if (id >= 0) snprintf(rp->verb, sizeof rp->verb, "%s", yc_tr(id));
    size_t an = (size_t)(src + n - obj);
    if (an > sizeof rp->arg - 1) an = sizeof rp->arg - 1;
    snprintf(rp->arg, sizeof rp->arg, "%.*s", (int)an, obj);
    int steps = tool_steps(it, NULL);
    if (kind == TK_AGENT && steps > 0) {   /* how far the sub-agent got: its tool calls */
        char more[64];
        TRF(more, sizeof more, chat_agent_steps, TN("n", steps));
        size_t at = strlen(rp->arg);
        snprintf(rp->arg + at, sizeof rp->arg - at, " \xc2\xb7 %s", more);
    }
}

static char phrase_said[256];   /* self test */
const char *ui_chat_test_phrase(const ui_item *it) {
    item_row_paint rp;
    memset(&rp, 0, sizeof rp);
    tool_phrase(it, &rp);
    snprintf(phrase_said, sizeof phrase_said, "%s%s%s", rp.verb, rp.verb[0] && rp.arg[0] ? " " : "", rp.arg);
    return phrase_said;
}

static void tool_item(cui_ctx *ui, ui_thread *t, ui_item *it) {
    int64_t key = item_key(t, it);
    double now = cui_time(ui);
    bool open = item_open(key, false);
    item_row_paint rp;
    memset(&rp, 0, sizeof rp);
    tool_phrase(it, &rp);
    rp.now = now;
    const char *steps = NULL;
    tool_steps(it, &steps);
    rp.chevron = (it->input && *it->input) || (it->output && *it->output) || steps;
    rp.angle = chevron_angle(key, open, now);
    rp.hovered = ui_hovering(ui, "row");
    if (rp.mark == 1 || (now - (open_slot(key) >= 0 ? opened[open_slot(key)].since : 0)) < 0.16) cui_request_wakeup(ui, 1.0f / 60);
    if (ui_painted(ui, "row", CUI_FILL, CUI_PX(UI_TREE_ROW), paint_item_row, &rp, sizeof rp).clicked && rp.chevron) item_toggle(key, open, now);
    if (open && rp.chevron)   /* what went in and what came out, as code; long output folds at 12 lines */
        cui_column(ui, .width = CUI_FILL, .pad_left = 26, .gap = 6) {
            if (steps) ui_code_view(ui, "steps", "text", steps, (int)(it->text.p + it->text.len - steps), 12);   /* a sub-agent's, then its report */
            else if (it->input && *it->input) ui_code_view(ui, "in", "json", it->input, (int)strlen(it->input), 12);
            if (it->output && *it->output) {   /* a long one came cut: whole once it is in (RK_TOOLOUT), cut meanwhile */
                size_t n = 0;
                const char *whole = model_tool_output(t, it, &n);
                if (!whole) { whole = it->output; n = strlen(it->output); }
                ui_code_view(ui, "out", "text", whole, (int)n, 12);
            }
        }
}

/* ---- runs of tool calls, folded into one row (research/ycode-界面形态.html 4.1) ----
 * Two or more tool calls in a row show as one: "Read 3 files, ran 2 commands", with the turning
 * mark while one runs (and what it is doing), opened to show them one by one. The run is laid out as
 * one item: its first carries the row, the others take no room while it is closed (FOLD_HIDDEN, not
 * built, no gap), so the conversation's virtualization goes on by item as before. A tool's kind is
 * in its text (yc_ev_tool); one whose page is not here yet counts as a tool until it is. */
enum { FOLD_NONE = 0, FOLD_HEAD, FOLD_HEAD_OPEN, FOLD_HIDDEN, FOLD_MEMBER };

static char group_label[160];   /* self test: the last run's row as built, and how many runs were built */
static int groups_built;
static int64_t toggle_last;      /* self test: this thread's last run opens or closes as a click would */
const char *ui_chat_test_group(int *built) { *built = groups_built; return group_label; }
void ui_chat_test_toggle_group(int64_t thread) { toggle_last = thread; }

/* this frame's runs, before anything is laid out: O(items), as the other passes over the index */
static void fold_runs(ui_thread *t, double now) {
    if (toggle_last == t->id) {
        toggle_last = 0;
        for (int i = t->nitems - 1; i > 0; i--)
            if (t->items[i].kind == IT_TOOL && t->items[i - 1].kind == IT_TOOL) {
                while (i > 0 && t->items[i - 1].kind == IT_TOOL) i--;
                int64_t key = run_key(t, &t->items[i]);
                item_toggle(key, item_open(key, false), now);
                break;
            }
    }
    for (int i = 0; i < t->nitems;) {
        int j = i;
        while (j < t->nitems && t->items[j].kind == IT_TOOL) j++;
        if (j - i >= 2) {
            bool open = item_open(run_key(t, &t->items[i]), false);
            t->items[i].fold = open ? FOLD_HEAD_OPEN : FOLD_HEAD;
            for (int k = i + 1; k < j; k++) t->items[k].fold = open ? FOLD_MEMBER : FOLD_HIDDEN;
        } else if (j > i) t->items[i].fold = FOLD_NONE;
        if (j == i) { t->items[i].fold = FOLD_NONE; j = i + 1; }
        i = j;
    }
}

/* A run's row. While one of it runs: that one, as its own row shows it (its icon, its verb, the
 * shimmer), so the closed run says what is happening now. Once all are done: what they did, counted
 * by kind ("Read 3 files, ran 2 commands"), with the icon of the kind it did most. */
static void tool_group(cui_ctx *ui, ui_thread *t, int head) {
    int counts[TK_COUNT] = { 0 }, last_running = -1, failed = 0, i = head;
    for (; i < t->nitems && t->items[i].kind == IT_TOOL; i++) {
        const ui_item *m = &t->items[i];
        counts[tool_kind_of(m)]++;
        if (m->status == CUI_TASK_RUNNING || m->status == CUI_TASK_PENDING) last_running = i;
        failed += m->status == CUI_TASK_FAILED;
    }
    static const int phrase[TK_COUNT] = { TR_chat_tools_read, TR_chat_tools_edit, TR_chat_tools_search, TR_chat_tools_execute, TR_chat_tools_fetch,
                                          TR_chat_tools_other, TR_chat_tools_list, TR_chat_tools_agent };
    static const int order[TK_COUNT] = { TK_READ, TK_LIST, TK_SEARCH, TK_EDIT, TK_EXECUTE, TK_FETCH, TK_AGENT, TK_OTHER };   /* the sentence's order */
    item_row_paint rp;
    memset(&rp, 0, sizeof rp);
    double now = cui_time(ui);
    if (last_running >= 0) tool_phrase(&t->items[last_running], &rp);
    else {
        size_t at = 0;
        int most = TK_OTHER;
        for (int o = 0; o < TK_COUNT; o++) {
            int k = order[o];
            if (!counts[k]) continue;
            if (counts[k] > counts[most] || !counts[most]) most = k;
            char part[64];
            yc_tr_fmt(part, sizeof part, phrase[k], 1, (const yc_targ[]){ TN("n", counts[k]) });
            at += (size_t)snprintf(rp.verb + at, at < sizeof rp.verb ? sizeof rp.verb - at : 0, "%s%s", at ? TR(chat_tools_sep) : "", part);
            if (at >= sizeof rp.verb) break;
        }
        if (rp.verb[0] >= 'a' && rp.verb[0] <= 'z') rp.verb[0] = (char)(rp.verb[0] - 32);   /* a sentence's start */
        rp.icon = most;
        rp.mark = failed ? 3 : 2;
    }
    rp.now = now;
    int64_t key = run_key(t, &t->items[head]);
    bool open = item_open(key, false);
    rp.chevron = true;
    rp.angle = chevron_angle(key, open, now);
    rp.hovered = ui_hovering(ui, "group");
    if (rp.mark == 1 || (now - (open_slot(key) >= 0 ? opened[open_slot(key)].since : 0)) < 0.16) cui_request_wakeup(ui, 1.0f / 60);
    bool clicked = ui_painted(ui, "group", CUI_FILL, CUI_PX(UI_TREE_ROW), paint_item_row, &rp, sizeof rp).clicked;
    if (clicked) item_toggle(key, open, now);
    groups_built++;
    if (rp.arg[0]) snprintf(group_label, sizeof group_label, "%s %s", rp.verb, rp.arg);
    else snprintf(group_label, sizeof group_label, "%s", rp.verb);
}

/* an open run's members hang from a line under its row (the files tree's guide), one level in */
static void paint_guide(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, (cui_rect){ r.x, r.y - ITEM_GAP, 1, r.h + ITEM_GAP }, CUI_CORNERS(0), ui_c(ui_pal()->separator));   /* through the gap above */
}

static void thought_item(cui_ctx *ui, ui_thread *t, ui_item *it, bool thinking) {
    int64_t key = item_key(t, it);
    double now = cui_time(ui);
    bool open = item_open(key, false);
    if (thinking) {   /* the shimmer while it thinks (CUI's text effect), the row once done */
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_TREE_ROW), .align = CUI_ALIGN_CENTER, .pad_left = 20) {
            kit_shimmer(ui, TR(chat_thinking));
        }
        return;
    }
    item_row_paint rp;
    memset(&rp, 0, sizeof rp);
    snprintf(rp.verb, sizeof rp.verb, "%s", TR(chat_thought));
    rp.icon = -1;   /* a mark, not a tool's icon */
    rp.mark = 4;
    rp.chevron = it->text.len > 0;
    rp.angle = chevron_angle(key, open, now);
    rp.hovered = ui_hovering(ui, "row");
    if (ui_painted(ui, "row", CUI_FILL, CUI_PX(UI_TREE_ROW), paint_item_row, &rp, sizeof rp).clicked && rp.chevron) item_toggle(key, open, now);
    if (now - (open_slot(key) >= 0 ? opened[open_slot(key)].since : 0) < 0.16) cui_request_wakeup(ui, 1.0f / 60);
    if (open && it->text.len)
        cui_box(ui, .width = CUI_FILL, .pad_left = 26) {
            kit_text(ui, it->text.p, .tone = KIT_TONE_MUTED, .fill = true);
        }
}

/* Winc's buttons: the primary on accent_fill, the others on selected_inactive; 26 high, radius 6 */
typedef struct { char label[64], keys[16]; bool primary, hovered; } wbutton_paint;

static void paint_wbutton(cui_ctx *ui, cui_rect r, void *user) {
    const wbutton_paint *b = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(b->primary ? p->accent_fill : p->selected_inactive));
    if (b->hovered) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, b->label, -1).width, kw = 0;
    if (b->keys[0]) kw = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, b->keys, -1).width + 6;
    float x = r.x + (r.w - w - kw) / 2;
    cui_color c = ui_c(b->primary ? p->text_on_accent : p->text);
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ x, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, c, b->label, -1);
    if (kw > 0)   /* the key that answers the same, lighter */
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x + w + 6, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, r.y, r.h) },
                      ui_c(b->primary ? yc_alpha(p->text_on_accent, 0.7f) : p->text_dim), b->keys, -1);
}

static bool wbutton_keys(cui_ctx *ui, const char *id, const char *label, const char *keys, bool primary) {
    wbutton_paint b;
    memset(&b, 0, sizeof b);
    snprintf(b.label, sizeof b.label, "%s", label);
    if (keys) snprintf(b.keys, sizeof b.keys, "%s", keys);
    b.primary = primary;
    b.hovered = ui_hovering(ui, id);
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, b.label, -1).width + 24;
    if (b.keys[0]) w += cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, b.keys, -1).width + 6;
    bool clicked = ui_painted(ui, id, CUI_PX(w), CUI_PX(26), paint_wbutton, &b, sizeof b).clicked;
    if (b.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return clicked;
}

static bool wbutton(cui_ctx *ui, const char *id, const char *label, bool primary) { return wbutton_keys(ui, id, label, NULL, primary); }

static void permission_options(cui_ctx *ui, ui_thread *t, ui_item *it) {
    yyjson_doc *d = it->input ? yyjson_read(it->input, strlen(it->input), 0) : NULL;
    cui_row(ui, .gap = 8, .wrap = true) {
        size_t i, n;
        yyjson_val *o;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
            const char *id = yyjson_get_str(yyjson_obj_get(o, "optionId"));
            const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
            const char *kind = yyjson_get_str(yyjson_obj_get(o, "kind"));
            if (!id) continue;
            char bid[80];
            snprintf(bid, sizeof bid, "opt-%s", id);
            if (wbutton(ui, bid, name ? yc_tr_core_rot(name) : id, kind && !strcmp(kind, "allow_once"))) ui_cmd(CMD_PERMISSION, 0, t->id, id, NULL, 0, it->seq);
        }
    }
    yyjson_doc_free(d);
}

/* when each permission card first showed, for its fade in */
static struct { int64_t key; double at; } shown_at[64];
static int nshown;

static double first_shown(int64_t key, double now) {
    for (int i = 0; i < nshown; i++) if (shown_at[i].key == key) return shown_at[i].at;
    if (nshown == 64) nshown = 0;
    shown_at[nshown].key = key;
    shown_at[nshown++].at = now;
    return now;
}

/* a floating card (popup_bg, popup_border, the shadow, radius 8) while it waits; a row once answered */
static void permission_item(cui_ctx *ui, ui_thread *t, ui_item *it) {
    const yc_palette *p = ui_pal();
    if (it->resolved) {
        item_row_paint rp;
        memset(&rp, 0, sizeof rp);
        snprintf(rp.verb, sizeof rp.verb, "%s", it->resolved == 2 ? TR(chat_not_allowed) : TR(chat_allowed));
        snprintf(rp.arg, sizeof rp.arg, "%s%s%s", it->title ? yc_tr_core_rot(it->title) : "", it->output ? " \xc2\xb7 " : "", it->output ? it->output : "");
        rp.icon = -1;   /* a mark, not a tool's icon */
        rp.mark = it->resolved == 2 ? 3 : 2;
        ui_painted(ui, "row", CUI_FILL, CUI_PX(UI_TREE_ROW), paint_item_row, &rp, sizeof rp);
        return;
    }
    if (t->ask_seq) {   /* the card is in the composer's place (ask_card): here a row saying it waits */
        item_row_paint rp;
        memset(&rp, 0, sizeof rp);
        snprintf(rp.verb, sizeof rp.verb, "%s", TR(chat_waiting_answer));
        snprintf(rp.arg, sizeof rp.arg, "%s", it->title ? yc_tr_core_rot(it->title) : "");
        rp.icon = -1;   /* a mark, not a tool's icon */
        rp.mark = 5;
        ui_painted(ui, "row", CUI_FILL, CUI_PX(UI_TREE_ROW), paint_item_row, &rp, sizeof rp);
        return;
    }
    /* no summary of it (an older core's thread, or not come yet): the card where it is */
    double now = cui_time(ui), since = now - first_shown(item_key(t, it), now);
    float in = since >= 0.22 ? 1 : (float)(since / 0.22);
    if (in < 1) cui_request_wakeup(ui, 1.0f / 60);
    cui_column(ui, .width = CUI_FILL, .pad = 14, .gap = 10, .bg = ui_c(p->popup_bg), .border = 1, .border_color = ui_over(p->popup_bg, p->popup_border),
               .radius = UI_RADIUS_POPUP, .elevation = CUI_ELEVATION_FLOATING, .opacity = in < 0.02f ? 0.02f : in) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(chat_allow_to), .nowrap = true);
            kit_text(ui, it->title ? yc_tr_core_rot(it->title) : "", .small = true, .tone = KIT_TONE_MUTED, .mono = true, .fill = true, .nowrap = true);
        }
        if (it->text.len) kit_text(ui, it->text.p, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        permission_options(ui, t, it);
    }
}

/* The request the thread waits on, in the composer's place (research/ycode-界面形态.html 4.1): always
 * in the same spot, answered from the keyboard: Esc the reject, Return allow once, the rest under ▾.
 * Its data is EV_SUMMARY's, the same the thread list's row answers from. */
static int asks_answered;   /* self test */
int ui_chat_test_asks_answered(void) { return asks_answered; }

static unsigned card_frames;   /* self test: frames the card was built in */
unsigned ui_chat_test_card_frames(void) { return card_frames; }

/* the request as the card shows it, from the summary's title and detail (EV_SUMMARY) and its tool's row */
typedef struct {
    int kind;                    /* TK_*: its tool's, else from the title */
    char reason[512];            /* the agent's words on why ("" none) */
    char object[1024];           /* the command, the path, or the tool's input ("" none) */
} ask_view;

static const int ask_kind_ids[TK_COUNT] = { TR_chat_ask_read, TR_chat_ask_edit, TR_chat_ask_search, TR_chat_ask_execute,
                                            TR_chat_ask_fetch, TR_chat_ask_other, TR_chat_ask_list, TR_chat_ask_agent };

static void paint_ask_kind(cui_ctx *ui, cui_rect r, void *user) {
    tool_icon(ui, *(const int *)user, r.x + r.w / 2, r.y + r.h / 2, ui_c(ui_pal()->text_muted));
}

/* The drivers differ: Claude's detail is the reason, a blank line, the tool's input as JSON; Codex's
 * the reason alone (the command in the title); an ACP agent's the input as JSON. The object is what
 * the title names ("$ make", "Bash: make", "write: a.c"); with none, the JSON input stands for it. */
static void ask_view_of(const ui_thread *t, ask_view *v) {
    memset(v, 0, sizeof *v);
    const char *title = t->ask_title ? t->ask_title : "", *detail = t->ask_detail ? t->ask_detail : "";
    v->kind = -1;
    for (int i = t->nitems - 1; i >= 0 && v->kind < 0; i--) {   /* its tool's row: the newest waiting one of that title */
        const ui_item *it = &t->items[i];
        if (it->kind == IT_TOOL && it->title && !strcmp(it->title, title) && (it->status == CUI_TASK_PENDING || it->status == CUI_TASK_RUNNING))
            v->kind = tool_kind_of(it);
    }
    if (v->kind < 0 || v->kind == TK_OTHER) v->kind = title_kind(title);
    const char *json = NULL;
    if (detail[0] == '{' || detail[0] == '[') json = detail;
    else {
        const char *gap = strstr(detail, "\n\n");
        size_t rn = gap ? (size_t)(gap - detail) : strlen(detail);
        snprintf(v->reason, sizeof v->reason, "%.*s", (int)(rn < sizeof v->reason - 1 ? rn : sizeof v->reason - 1), detail);
        if (gap && (gap[2] == '{' || gap[2] == '[')) json = gap + 2;
    }
    const char *obj = title_object(title);
    if (obj) snprintf(v->object, sizeof v->object, "%.*s", (int)strcspn(obj, "\n"), obj);
    else if (json && strcmp(json, "{}")) snprintf(v->object, sizeof v->object, "%s", json);   /* cut at the buffer (the summary sends its start) */
    else if (title[0]) snprintf(v->object, sizeof v->object, "%s", yc_tr_core_rot(title));
}

/* The agent's background tasks (research/ycode-对话页优化设计.html 9): "2 background tasks" over the
 * composer, opening the list (a shell's command, a sub-agent's description). The agent stops them;
 * ycode lists them (Claude's background_tasks_changed, Codex's commands left running). */
static int bg_lines_built;   /* self test */
int ui_chat_test_background(void) { return bg_lines_built; }

static void background_bar(cui_ctx *ui, ui_thread *t) {
    char label[64];
    TRF(label, sizeof label, chat_background, TN("n", t->nbg));
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
        kit_spinner(ui, 12);
        kit_dropdown(ui, "bg-tasks", .label = label, .placement = CUI_PLACE_TOP_START, .width = 360) {
            kit_menu_label(ui, TR(chat_background_title));
            bg_lines_built = 0;
            for (const char *line = t->bg; line && *line;) {
                const char *end = strchr(line, '\n');
                size_t n = end ? (size_t)(end - line) : strlen(line);
                const char *kind = memchr(line, '\t', n), *what = kind ? memchr(kind + 1, '\t', (size_t)(line + n - kind - 1)) : NULL;
                char item[YC_BG_WHAT + 32];
                bool agent = kind && !strncmp(kind + 1, "agent", 5);
                snprintf(item, sizeof item, "%s%.*s", agent ? TR(chat_background_agent) : "", what ? (int)(line + n - what - 1) : 0, what ? what + 1 : "");
                cui_push_id_int(ui, bg_lines_built++);
                kit_menu_item(ui, item, .disabled = true);
                cui_pop_id(ui);
                line = end ? end + 1 : NULL;
            }
        }
    }
}

static void ask_card(cui_ctx *ui, ui_thread *t, bool focused) {
    const yc_palette *p = ui_pal();
    card_frames++;
    ui_ask_option o[UI_ASK_OPTIONS];
    int n = ui_ask_options(t, o, UI_ASK_OPTIONS);
    int allow = n && o[0].role == UI_ASK_ALLOW ? 0 : -1, reject = -1;
    for (int k = 0; k < n && reject < 0; k++) if (o[k].role == UI_ASK_REJECT) reject = k;
    double now = cui_time(ui), since = now - first_shown(t->id * 1000003 + t->ask_seq, now);
    float in = since >= 0.18 ? 1 : (float)(since / 0.18);
    if (in < 1) cui_request_wakeup(ui, 1.0f / 60);
    const char *chosen = NULL;
    cui_push_id_int(ui, t->ask_seq);
    bool menu_open = cui_popover_is_open(ui, "ask-more-menu");   /* Esc closes it, it does not reject */
    cui_column(ui, .id = "ask-card", .width = CUI_FILL, .pad = 14, .gap = 10, .bg = ui_c(p->popup_bg), .border = 1,
               .border_color = ui_over(p->popup_bg, p->popup_border), .radius = 10, .elevation = CUI_ELEVATION_FLOATING,
               .opacity = in < 0.02f ? 0.02f : in) {
        /* what it is (research/ycode-对话页优化设计.html 7): the kind's icon and name; the agent's reason in
         * words; the command or the path it works on in a block of code */
        ask_view v;
        ask_view_of(t, &v);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            ui_painted(ui, "ask-kind", CUI_PX(16), CUI_PX(18), paint_ask_kind, &v.kind, sizeof v.kind);
            kit_text(ui, yc_tr(ask_kind_ids[v.kind]), .tone = KIT_TONE_MUTED, .fill = true, .nowrap = true);
            if (t->pending > 1) {
                char more[48];
                TRF(more, sizeof more, chat_asks_more, TN("n", t->pending - 1));
                kit_text(ui, more, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
        }
        if (v.reason[0]) kit_text(ui, v.reason, .fill = true);
        if (v.object[0])
            cui_box(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 7, .radius = 6, .bg = ui_over(p->popup_bg, p->hover)) {
                kit_text(ui, v.object, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true);
            }
        cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER) {
            if (reject >= 0 && wbutton_keys(ui, "ask-reject", o[reject].name, "Esc", false)) chosen = o[reject].id;
            if (allow >= 0 && wbutton_keys(ui, "ask-allow", o[allow].name, "\xe2\x86\xb5", true)) chosen = o[allow].id;
            if (n > (allow >= 0) + (reject >= 0))
                kit_dropdown(ui, "ask-more", .icon = CUI_ICON_CHEVRON_DOWN, .tip = TR(threads_more_options), .placement = CUI_PLACE_TOP_END, .width = 220) {
                    for (int k = 0; k < n; k++) if (k != allow && k != reject && kit_menu_item(ui, o[k].name)) chosen = o[k].id;
                }
        }
    }
    cui_pop_id(ui);
    /* the keys, while the keyboard is nobody else's (no field, no editor, no menu has it) */
    if (focused && !chosen && !menu_open && !cui_wants_keyboard(ui)) {
        if (allow >= 0 && cui_key_pressed(ui, CUI_KEY_ENTER)) chosen = o[allow].id;
        else if (reject >= 0 && cui_key_pressed(ui, CUI_KEY_ESCAPE)) chosen = o[reject].id;
    }
    if (chosen) { ui_ask_answer(t, chosen); asks_answered++; }
}

/* the files sent with a message */
static void attachment_chips(cui_ctx *ui, const char *json) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END, .gap = 6, .wrap = true) {
        size_t i, n;
        yyjson_val *x;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x)
            if (yyjson_is_str(x)) kit_badge(ui, yc_basename(yyjson_get_str(x)), CUI_ICON_FILE);
    }
    yyjson_doc_free(d);
}

/* over each of the user's messages: a thin line (the settings page's separator) with the turn in its
 * middle, what that turn changed and going back to before it (design 6) */
static void turn_rule(cui_ctx *ui, ui_thread *t, int turn, bool current) {
    const yc_palette *p = ui_pal();
    bool busy = ui_thread_busy(t);
    bool done = turn <= t->turns && !(busy && current);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 4) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = ui_c(p->separator)) {}
        char label[32];
        TRF(label, sizeof label, chat_turn, TN("n", turn));
        kit_text(ui, label, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        if (done) {
            kit_text(ui, "\xc2\xb7", .small = true, .tone = KIT_TONE_DIM);
            if (kit_button_ex(ui, "Changes", TR(common_changes), KIT_BUTTON_GHOST, true, TR(chat_turn_changes_tip))) {
                ui_show_changes(t, turn);
                ui_tab_open_diff(t->id, t->root);
            }
        }
        if (t->can_revert && !busy) {
            kit_text(ui, "\xc2\xb7", .small = true, .tone = KIT_TONE_DIM);
            if (kit_button_ex(ui, "back-here", TR(chat_back), KIT_BUTTON_GHOST, true, TR(chat_back_tip)))
                ui_confirm_revert(t, turn - 1);
        }
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = ui_c(p->separator)) {}
    }
}

/* the user's message: the settings page's group (group_bg, radius 8, 12 in), on the right, at most 80 % wide */
static void user_message(cui_ctx *ui, const char *text) {
    const yc_palette *p = ui_pal();
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END) {
        cui_box(ui, .bg = ui_c(p->group_bg), .radius = 8, .pad = 12, .max_width = UI_CONTENT_WIDTH * 0.8f) {
            kit_text(ui, text);
        }
    }
}

static void render_item(cui_ctx *ui, ui_thread *t, ui_item *it, bool last, bool running, int turn, bool current_turn) {
    cui_push_id_int(ui, it->seq);
    const char *text = it->text.p ? it->text.p : "";
    switch (it->kind) {
    case IT_USER:
        turn_rule(ui, t, turn, current_turn);
        user_message(ui, text);
        if (it->input) attachment_chips(ui, it->input);
        break;
    case IT_TEXT: {   /* Winc's markdown preview, 13; its code blocks the editor's (codeblock.c), plain while they stream */
        bool streaming = running && last;
        cui_markdown_result r = cui_markdown(ui, "md", text, .size = UI_FONT, .color = ui_c(ui_pal()->text), .streaming = streaming,
                                             .code_block = streaming ? NULL : ui_markdown_code);
        if (r.link) cui_app_open_url(r.link);
        if (!(running && last) && it->text.len) {
            if (kit_copy_action(ui, "actions", text)) kit_toast(ui, TR(common_copied), 1);
        }
        break;
    }
    case IT_THOUGHT: thought_item(ui, t, it, running && last); break;
    case IT_TOOL:
        if (it->fold == FOLD_HEAD || it->fold == FOLD_HEAD_OPEN) tool_group(ui, t, (int)(it - t->items));
        if (it->fold == FOLD_HEAD) break;
        if (it->fold == FOLD_NONE) tool_item(ui, t, it);
        else   /* in an open run: under its row, a level in, its line beside */
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
                cui_box(ui, .width = CUI_PX(26)) {}
                cui_canvas_ex(ui, "guide", CUI_PX(1), CUI_FILL, paint_guide, NULL, 0, &(cui_canvas_opts){ .unclipped = true });   /* past its box: the gap */
                cui_column(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT - 10) { tool_item(ui, t, it); }
            }
        break;
    case IT_PLAN: plan_item(ui, it); break;
    case IT_PERMISSION: permission_item(ui, t, it); break;
    case IT_ERROR: kit_alert(ui, TR(chat_error), yc_tr_core_rot(text), KIT_TONE_ERROR); break;   /* the core's notes come as ids */
    case IT_INFO: kit_text(ui, yc_tr_core_rot(text), .small = true, .tone = KIT_TONE_DIM, .fill = true); break;

    }
    cui_pop_id(ui);
}

/* ---- the conversation ---- */

/* a pane's own top: the title, and Winc's icon toggles for the terminal, the files and the changes
 * (the project, branch, status and context are in the sidebar and the status bar) */
static void header(cui_ctx *ui, ui_thread *t) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_TOP_BAR), .pad_left = 18, .pad_right = 8, .gap = UI_TAB_GAP, .align = CUI_ALIGN_CENTER) {
        const char *title = !t ? "ycode" : t->is_draft ? TR(draft_title) : t->title ? t->title : TR(common_thread);
        if (ui_layout_thread())   /* C: the page's bar is in the title bar's band: its title over a part that moves the window */
            cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
                ui_drag_area(ui, "drag-page", CUI_FILL);
                cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER) { kit_text(ui, title, .medium = true, .fill = true, .nowrap = true); }
            }
        else kit_text(ui, title, .medium = true, .fill = true, .nowrap = true);
        if (!t) continue;
        if (t->cost) kit_text(ui, t->cost, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        if (ui_layout_thread()) {   /* C: files, changes and the terminal open the panel beside the page (threadpage.c): each way in once,
                                     * so with the panel open they are its own (its drawer, its tabs), the page keeps its toggle */
            if (!M.panel_open) {
                if (ui_icon_toggle(ui, "h-files", ICON_FILES, UI_BUTTON, ui_tip(TR(view_files), UI_K_VIEW_FILES), false)) ui_panel_show_view(VIEW_FILES);
                if (ui_icon_toggle(ui, "h-git", ICON_GIT, UI_BUTTON, ui_tip(TR(common_changes), UI_K_CHANGES), false))
                    ui_panel_show_changes(t, t->review.turn ? t->review.turn : 0);
                if (t->review.turn) {   /* the turn waiting for review: its +/- by the changes */
                    char n[24];
                    snprintf(n, sizeof n, "+%d", t->review.added);
                    kit_text(ui, n, .small = true, .mono = true, .tone = KIT_TONE_ADDED, .nowrap = true);
                    snprintf(n, sizeof n, "\xe2\x88\x92%d", t->review.removed);
                    kit_text(ui, n, .small = true, .mono = true, .tone = KIT_TONE_DELETED, .nowrap = true);
                }
            }
            if ((!M.panel_open || !ui_term_in_panel()) && ui_icon_toggle(ui, "h-term", ICON_TERMINAL, UI_BUTTON, ui_tip(TR(chat_terminal), UI_K_TERMINAL), ui_term_shown()))
                ui_toggle_terminal(t->root);   /* at the bottom it is not the panel's: here always */
            if (ui_icon_toggle(ui, "h-panel", M.panel_open ? ICON_PANEL_OPEN : ICON_PANEL, UI_BUTTON, TR(panel_toggle), M.panel_open)) ui_panel_toggle();
            continue;
        }
        if (ui_icon_toggle(ui, "h-term", ICON_TERMINAL, UI_BUTTON, ui_tip(TR(chat_terminal), UI_K_TERMINAL), M.term_open)) ui_toggle_terminal(t->root);
        bool files = M.diff_open && M.panel == PANEL_FILES;
        if (ui_icon_toggle(ui, "h-files", ICON_FILES, UI_BUTTON, ui_tip(TR(chat_files_beside), UI_K_FILES_BESIDE), files)) {
            if (files) M.diff_open = false;
            else ui_show_files(t->root);
        }
        if (ui_icon_toggle(ui, "h-git", ICON_GIT, UI_BUTTON, ui_tip(TR(common_changes), UI_K_CHANGES), M.sidebar_shown && M.sidebar_view == VIEW_GIT)) ui_toggle_changes(t);
    }
}

static void empty_state(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 14) {
        if (!M.nprojects) {
            if (kit_empty(ui, TR(chat_add_project), CUI_ICON_FOLDER_OPEN, TR(chat_add_project_desc), TR(chat_add_project_action)))
                ui_add_project();
            continue;
        }
        kit_empty(ui, TR(chat_start), CUI_ICON_MESSAGE_SQUARE, TR(chat_start_desc), NULL);
        cui_row(ui, .gap = 8, .wrap = true, .justify = CUI_JUSTIFY_CENTER) {
            for (int i = 0; i < M.nprojects; i++) {
                cui_push_id_int(ui, (int)M.projects[i].id);
                if (kit_button(ui, M.projects[i].name, M.projects[i].name, KIT_BUTTON_NEUTRAL, true)) ui_new_thread(M.projects[i].id, false);
                cui_pop_id(ui);
            }
        }
    }
}

static struct { float to; bool want; cui_scroll_info si; } test_scroll;   /* self test and bench: from inside the chat's scope */

void ui_chat_test_scroll(float y) { test_scroll.to = y; test_scroll.want = true; }
cui_scroll_info ui_chat_test_scroll_info(void) { return test_scroll.si; }

/* Follows the newest content while the view is at the end; stops when the
 * user scrolls up and resumes once they are back at the end. */
static void follow(cui_ctx *ui, ui_thread *t) {
    cui_scroll_info si = cui_scroll_get(ui, "chat");   /* last frame's layout */
    t->view_top = cui_get_rect(ui, cui_make_id(ui, "chat")).y;
    t->view_h = si.view_h;
    t->view_w = si.view_w;
    t->jumped = false;
    float y = si.y;
    if (si.user_dy < 0) t->at_bottom = false;   /* the person scrolled up (an anchor or a jump moving the view is not them) */
    else if (si.content_h <= si.view_h + 4 || si.y + si.view_h >= si.content_h - 48) t->at_bottom = true;
    /* at the end it stays there (items(): cui_scroll_stick_end), as items stream in and get their heights */
    if (test_scroll.want) {   /* where it lands: within the content (cui_scroll_jump clamps the same way) */
        test_scroll.want = false;
        float end = si.content_h - si.view_h;
        y = test_scroll.to < end ? test_scroll.to : end > 0 ? end : 0;
        t->at_bottom = false;
        t->jumped = true;
        cui_scroll_jump(ui, "chat", y);
    }
    test_scroll.si = si;
    t->scroll_off = (y > 0 ? y : 0) - 24;   /* the content row's top padding; where it goes, when it jumped */
}

/* a height for an item not measured yet, from its index entry (its text's size): close enough that the
 * scroll bar hardly moves when it is; the scroll anchor keeps the view still when it does */
static float est_height(const ui_item *it, float width) {
    float w = width > 0 ? (width < UI_CONTENT_WIDTH ? width : UI_CONTENT_WIDTH) : UI_CONTENT_WIDTH;
    float per_line = w / 7.4f;   /* characters a line at the body size */
    float lines = (float)it->lines + 1 + (float)it->text_len / (per_line > 20 ? per_line : 20);
    switch (it->kind) {
    case IT_USER: return 36 + 24 + ((float)it->lines + 1 + (float)it->text_len / (per_line * 0.8f > 16 ? per_line * 0.8f : 16)) * 20;
    case IT_TEXT: return lines * 21 + 32;
    case IT_THOUGHT: case IT_TOOL: return UI_TREE_ROW;
    case IT_PLAN: return 32 + (float)it->lines * 24;
    case IT_PERMISSION: return 120;
    case IT_ERROR: return 56 + lines * 18;
    default: return lines * 18;
    }
}

static float height_of(const ui_item *it, float width) {
    if (it->fold == FOLD_HIDDEN) return 0;
    if (it->height > 0) return it->height;
    return est_height(it, width) + (it->fold == FOLD_HEAD_OPEN ? UI_TREE_ROW + 4 : 0);
}
/* its place in the column: its height and the gap after it; none for one folded into its run's row */
static float slot_of(const ui_item *it, float width) { return it->fold == FOLD_HIDDEN ? 0 : height_of(it, width) + ITEM_GAP; }

static struct { int seq; float y; int built, loaded, estimated; } last_view;   /* self test: last frame's anchor and items */

bool ui_chat_test_view(int *anchor_seq, float *anchor_y, int *built, int *loaded, int *estimated) {
    *anchor_seq = last_view.seq; *anchor_y = last_view.y; *built = last_view.built; *loaded = last_view.loaded; *estimated = last_view.estimated;
    return last_view.seq >= 0;
}

/* Items far outside the view become spacers: their measured height, or an estimate. The items near
 * it are built: their content comes in pages (model_items_window), and one whose page is not here
 * yet is an empty box of its height. The first item in view is the scroll's anchor, so items above
 * it that get their real height (built as the view nears them) move nothing on screen. */
static void items(cui_ctx *ui, ui_thread *t) {
    bool running = ui_thread_busy(t);
    fold_runs(t, cui_time(ui));
    groups_built = 0;
    int users = 0;
    for (int i = 0; i < t->nitems; i++) users += t->items[i].kind == IT_USER;
    float width = t->view_w - 48;   /* the content row's padding */
    int last_i = t->nitems - 1;
    /* The anchor: the first item of last frame's layout that reached into the view, and where it was on
     * screen. This frame's positions differ above it wherever heights got measured, and CUI moves the
     * offset to keep it in place (cui_scroll_anchor): the items to build are those around where it puts
     * the view, not around last frame's offset. */
    int anchor = -1;
    float anchor_screen = 0;
    unsigned prev = t->chat_frame++;   /* a rect is of the last frame its node was in: only the previous frame's count */
    /* first the heights of what was built last frame, before any position is worked out from them */
    for (int i = t->built_lo; prev && i >= 0 && i <= t->built_hi && i <= last_i; i++) {
        ui_item *it = &t->items[i];
        if (it->built != prev) continue;
        cui_push_id_int(ui, it->seq);
        cui_rect r = cui_get_rect(ui, cui_make_id(ui, it->loaded ? "item" : "wait"));
        cui_pop_id(ui);
        if (it->loaded && r.h > 0) it->height = r.h;
        if (anchor < 0 && !t->jumped && r.h > 0 && r.y + r.h > t->view_top) { anchor = i; anchor_screen = r.y; }
    }
    float off = t->scroll_off;
    if (t->at_bottom) {   /* the view is at the end of this frame's content (cui_scroll_stick_end): build around it */
        float total = 0;
        for (int i = 0; i < t->nitems; i++) total += slot_of(&t->items[i], width);
        off = total - (t->view_h - 48);   /* the content row's padding, above and below */
        anchor = -1;
    } else if (anchor >= 0) {
        float y = 0;
        for (int i = 0; i < anchor; i++) y += slot_of(&t->items[i], width);
        off = y - (anchor_screen - t->view_top);
    }
    /* the items to build, and those whose pages to have: a screen more on either side */
    float lo = off - BUILD_MARGIN, hi = off + t->view_h + BUILD_MARGIN, wlo = lo - t->view_h, whi = hi + t->view_h;
    int b0 = -1, b1 = -1, w0 = -1, w1 = -1;
    float y = 0;
    for (int i = 0; i < t->nitems; i++) {
        float h = height_of(&t->items[i], width);
        if (y + h >= lo && y <= hi) { if (b0 < 0) b0 = i; b1 = i; }
        if (y + h >= wlo && y <= whi) { if (w0 < 0) w0 = i; w1 = i; }
        if (anchor < 0 && !t->at_bottom && y + h > off && t->items[i].fold != FOLD_HIDDEN) anchor = i;   /* none laid out last frame: by this frame's positions */
        y += slot_of(&t->items[i], width);
    }
    model_items_window(t, w0, w1, YC_PRIO_VISIBLE);   /* and the last page: the last item is always built */
    last_view.seq = -1;
    last_view.built = last_view.loaded = last_view.estimated = 0;
    for (int i = 0; i < t->nitems; i++) last_view.estimated += t->items[i].height <= 0;
    float pending = 0;
    int turn = 0;
    t->built_lo = -1;
    if (t->at_bottom) cui_scroll_stick_end(ui);
    double now = cui_time(ui);
    bool waiting = false;
    for (int i = 0; i < t->nitems; i++) {
        ui_item *it = &t->items[i];
        if (it->kind == IT_USER) turn++;
        bool last = i == last_i;
        float h = height_of(it, width);
        if (it->fold == FOLD_HIDDEN) continue;   /* in its run's row */
        bool build = last || i == anchor || (b0 >= 0 && i >= b0 && i <= b1);
        if (!build) { pending += h + ITEM_GAP; continue; }
        if (pending > 0) { cui_box(ui, .width = CUI_FILL, .height = CUI_PX(pending - ITEM_GAP)) {} pending = 0; }
        cui_push_id_int(ui, it->seq);
        cui_id id = cui_make_id(ui, it->loaded ? "item" : "wait");
        if (i == anchor) { cui_scroll_anchor(ui, id); last_view.seq = it->seq; last_view.y = cui_get_rect(ui, id).y; }
        last_view.built++;
        last_view.loaded += it->loaded;
        it->built = t->chat_frame;
        if (t->built_lo < 0) t->built_lo = i;
        t->built_hi = i;
        if (it->loaded) {
            t->shown_once = true;
            if (it->waited) { it->waited = false; it->shown_at = now; }   /* it was a placeholder: it fades in */
            float k = 1;
            if (it->shown_at > 0 && now - it->shown_at < CONTENT_FADE) { k = (float)((now - it->shown_at) / CONTENT_FADE); cui_request_wakeup(ui, 0); }
            else it->shown_at = 0;
            cui_column(ui, .id = "item", .width = CUI_FILL, .gap = 4, .opacity = k < 0.02f ? 0.02f : k) { render_item(ui, t, it, last, running, turn, turn == users); }
        } else {   /* its page is on its way: a placeholder of its shape and height */
            if (!t->wait_since) t->wait_since = KIT_AT_ONCE(now);   /* an empty place anyway: placeholders at once */
            waiting = it->waited = true;
            cui_box(ui, .id = "wait", .width = CUI_FILL, .height = CUI_PX(h)) {
                kit_skeleton_box(ui, "skeleton", CUI_FILL, CUI_FILL, it->kind == IT_USER ? KIT_SKELETON_BUBBLE : KIT_SKELETON_TEXT, 21, t->wait_since);
            }
        }
        cui_pop_id(ui);
    }
    if (!waiting && t->nitems) t->wait_since = 0;   /* the next wait starts its 150 ms afresh */
    if (pending > 0) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(pending - ITEM_GAP)) {}
    /* While a turn runs, something at the end always moves (research/ycode-对话页优化设计.html 5): a
     * thought or a tool shimmers in its own row, streamed text is its own progress; between them (the
     * prompt just sent, a tool just done, a plan, an answer given) the line "Thinking" shimmers here. */
    const ui_item *end = t->nitems ? &t->items[t->nitems - 1] : NULL;
    bool moving = end && ((end->kind == IT_TOOL && (end->status == CUI_TASK_RUNNING || end->status == CUI_TASK_PENDING)) ||
                          end->kind == IT_THOUGHT || end->kind == IT_TEXT || (end->kind == IT_PERMISSION && t->ask_seq));
    if (running && !moving)
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_TREE_ROW), .align = CUI_ALIGN_CENTER, .pad_left = 20) {
            kit_shimmer(ui, t->status == TH_STARTING ? TR(chat_starting) : TR(chat_thinking));
        }
}

/* An empty thread (a draft, or one not started): the agent's mark and "What should we build in
 * <project>?", the project's name dotted under (research/ycode-对话页优化设计.html 4), in the middle. */
typedef struct { char before[96], name[96], after[96]; } idle_paint;
#define IDLE_FONT 20.0f

static void paint_idle(cui_ctx *ui, cui_rect r, void *user) {
    const idle_paint *w = user;
    const yc_palette *p = ui_pal();
    cui_color ink = ui_c(p->text), dim = ui_c(p->text_dim);
    float cx = r.x + r.w / 2, cy = r.y + 22;
    /* the mark: a soft ring with the prompt in it */
    cui_draw_arc(ui, (cui_vec2){ cx, cy }, 20, 0, 6.2832f, 1.6f, dim);
    ui_icon_terminal(ui, cx, cy, dim);
    float bw = cui_measure_text(ui, CUI_FONT_BODY, IDLE_FONT, w->before, -1).width,
          nw = cui_measure_text(ui, CUI_FONT_BODY, IDLE_FONT, w->name, -1).width,
          aw = cui_measure_text(ui, CUI_FONT_BODY, IDLE_FONT, w->after, -1).width;
    float x = cx - (bw + nw + aw) / 2, ty = r.y + 62;
    cui_draw_text(ui, CUI_FONT_BODY, IDLE_FONT, (cui_vec2){ x, ty }, ink, w->before, -1);
    cui_draw_text(ui, CUI_FONT_BODY, IDLE_FONT, (cui_vec2){ x + bw, ty }, ink, w->name, -1);
    for (float d = 0; d < nw; d += 3) cui_draw_rect(ui, (cui_rect){ x + bw + d, ty + IDLE_FONT * 1.3f, 1, 1 }, CUI_CORNERS(0), dim);   /* dotted */
    cui_draw_text(ui, CUI_FONT_BODY, IDLE_FONT, (cui_vec2){ x + bw + nw, ty }, ink, w->after, -1);
}

static char idle_said[192];   /* self test: the line last drawn */
const char *ui_chat_test_idle(void) { return idle_said; }

static void idle_line(cui_ctx *ui, ui_thread *t, float height) {
    ui_project *pr = model_project(t->project);
    idle_paint w;
    memset(&w, 0, sizeof w);
    char line[320];
    TRF(line, sizeof line, chat_idle_ask, TS("project", "\x1e"));   /* the name's place, cut out below */
    const char *mark = strchr(line, '\x1e');
    size_t bn = mark ? (size_t)(mark - line) : strlen(line);
    snprintf(w.before, sizeof w.before, "%.*s", (int)bn, line);
    if (mark) snprintf(w.after, sizeof w.after, "%s", mark + 1);
    snprintf(w.name, sizeof w.name, "%s", pr && pr->name ? pr->name : "");
    snprintf(idle_said, sizeof idle_said, "%s%s%s", w.before, w.name, w.after);
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(height), .justify = CUI_JUSTIFY_CENTER) {
        cui_canvas(ui, "idle", CUI_FILL, CUI_PX(96), paint_idle, &w, sizeof w);
    }
}

void ui_conversation(cui_ctx *ui) { ui_conversation_of(ui, ui_shown_thread(), true); }

#define CHAT_HOLD 0.15   /* seconds the last thread's conversation stays while the next one's comes */

static char drew_kind;   /* self test: what the focused body drew last: h held, e empty, s placeholders, c content */
char ui_chat_test_drew(void) { return drew_kind; }

/* a thread's conversation; in a pane without the focus (focused false) with no terminal */
void ui_conversation_of(cui_ctx *ui, ui_thread *t, bool focused) {
    static int64_t shown;      /* the thread whose conversation the focused view drew last */
    static double switched;    /* when another one was asked for, 0 none */
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        header(ui, t);
        kit_separator(ui);
        if (!t) { empty_state(ui); continue; }
        /* its items: here while a view uses them (RK_ITEMS), the core sends them and their changes */
        const ui_res *items_res = t->id > 0 ? ui_res_use(ui_rkey(RK_ITEMS, t->id), focused ? YC_PRIO_VISIBLE : YC_PRIO_BACKGROUND) : NULL;
        /* the index not here yet (idle: new this frame, asked at its end): placeholders, not "Send a message" */
        bool items_loading = items_res && (items_res->state == RS_LOADING || items_res->state == RS_IDLE) && !t->nitems && t->item_count > 0;
        /* another thread, with nothing of it to show yet: for a moment the last one's conversation stays
         * (its header is the new one's), so switching shows no empty frame; it comes in a frame or two */
        ui_thread *body = t;
        /* it opens at its end: that page asked for now, and once its last item is here it is drawn */
        bool nothing = items_loading || (t->nitems && !t->shown_once && !t->items[t->nitems - 1].loaded);
        if (nothing && t->nitems) model_items_window(t, t->nitems > YC_PAGE_ITEMS ? t->nitems - YC_PAGE_ITEMS : 0, t->nitems - 1, YC_PRIO_VISIBLE);
        if (focused && shown && shown != t->id && nothing) {
            double now = cui_time(ui);
            if (!switched) switched = now;
            ui_thread *was = model_thread(shown);
            if (was && was->nitems && now - switched < CHAT_HOLD) {
                body = was;
                ui_res_use(ui_rkey(RK_ITEMS, was->id), YC_PRIO_BACKGROUND);
                cui_request_wakeup(ui, (float)(CHAT_HOLD - (now - switched)));
            }
        }
        if (focused && body == t) { shown = t->id; switched = 0; }
        if (focused) drew_kind = body != t ? 'h' : items_loading ? (cui_time(ui) - t->wait_since >= 0.15 && t->wait_since ? 's' : 'e') : 'c';
        if (body != t) items_loading = false;
        ui_thread *self = t;   /* the composer is always its own */
        t = body;
        /* nothing held (the first look, or the hold ran out): placeholders at once, fading in */
        if (items_loading && !t->wait_since) t->wait_since = KIT_AT_ONCE(cui_time(ui));
        follow(ui, t);
        cui_scroll(ui, .id = "chat", .width = CUI_FILL, .height = CUI_FILL) {
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = 24, .pad_y = 24) {
                cui_column(ui, .width = CUI_FILL, .max_width = UI_CONTENT_WIDTH) {
                    if (items_loading) kit_skeleton(ui, "chat-loading", 6, 22, 0, t->wait_since);   /* from 150 ms on; the items' go on from it */
                    else if (!t->nitems && !ui_thread_busy(t))
                        idle_line(ui, t, t->view_h > 260 ? t->view_h - 48 - 60 : 200);   /* the middle of the page, a little above */
                    cui_selectable(ui, "chat-text", .gap = ITEM_GAP) { items(ui, t); }   /* drag to select, Cmd C to copy */
                }
            }
        }
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = 24, .pad_bottom = 16, .pad_top = 4) {
            cui_column(ui, .width = CUI_FILL, .max_width = UI_CONTENT_WIDTH, .gap = 8) {
                if (self->nbg) background_bar(ui, self);
                if (self->id > 0 && self->ask_seq) ask_card(ui, self, focused);   /* the composer (its draft kept) comes back once it is answered */
                else ui_composer(ui, self);
            }
        }
    }
}
