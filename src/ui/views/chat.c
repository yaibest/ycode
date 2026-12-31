/* The conversation: the header, the items of the selected thread (built only
 * near the view, so long threads stay fast), the composer, and the terminal. */
#include "ui/views/projpick.h"
#include "ui/term/term.h"
#include "client/res.h"
#include "client/owntool.h"
#include "ui/ui_internal.h"
#include "ui/views/chat_internal.h"
#include "proto/sshtext.h"
#include <ykit/split.h>
#include <ykit/askcard.h>
#include "present/toolrow.h"
#include "proto/items.h"
#include "proto/evhead.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define ITEM_GAP 14.0f
#define BUILD_MARGIN 1200.0f   /* points above and below the view that are still built */
#define CONTENT_FADE 0.15      /* seconds an item's content takes to fade in over its placeholder */


/* ---- items ---- */

/* the plan: "Plan" and how far it is, then a row per step with its mark (done, running, waiting) */
typedef struct { char text[200]; int status; float turn; bool head; char count[24]; } plan_paint;

static void paint_plan_row(cui_ctx *ui, cui_rect r, void *user) {
    const plan_paint *w = user;
    const kit_palette *p = kit_pal();
    float cy = r.y + r.h / 2, x = r.x + 20, ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h);
    if (w->head) {
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), TR(chat_plan), -1);
        float cw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->count, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 12 - cw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                      kit_c(p->text_dim), w->count, -1);
        return;
    }
    if (w->status == CUI_TASK_DONE) kit_icon_check(ui, x + 6, cy, 10, kit_c(p->git[KIT_GIT_ADDED]));
    else if (w->status == CUI_TASK_RUNNING) kit_icon_refresh(ui, x + 6, cy, w->turn, kit_c(p->accent));
    else cui_draw_circle(ui, (cui_vec2){ x + 6, cy }, 2.5f, kit_c(p->text_dim));
    cui_push_clip(ui, (cui_rect){ x + 20, r.y, r.w - (x + 20 - r.x) - 8, r.h });
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x + 20, ty }, kit_c(w->status == CUI_TASK_DONE ? p->text_muted : p->text), w->text, -1);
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
        kit_painted(ui, "plan-head", CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_plan_row, &head, sizeof head);
        int k = 0;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, cnt, e) {
            const char *st = yyjson_get_str(yyjson_obj_get(e, "status"));
            const char *c = yyjson_get_str(yyjson_obj_get(e, "content"));
            plan_paint pp;
            memset(&pp, 0, sizeof pp);
            yb_snprintf(pp.text, sizeof pp.text, "%s", c ? c : "");
            pp.status = !st ? CUI_TASK_PENDING : !strcmp(st, "completed") ? CUI_TASK_DONE : !strcmp(st, "in_progress") ? CUI_TASK_RUNNING : CUI_TASK_PENDING;
            pp.turn = (float)kit_anim_time(ui) * 1.25f;
            if (pp.status == CUI_TASK_RUNNING) kit_wake_anim(ui, 0);
            char id[24];
            yb_snprintf(id, sizeof id, "step-%d", k++);
            kit_painted(ui, id, CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_plan_row, &pp, sizeof pp);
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

static bool turning(int64_t key, double now) { return now - (open_slot(key) >= 0 ? opened[open_slot(key)].since : 0) < 0.16; }

/* (views/ownrow.c: chat_internal.h) */
int64_t ui_chat_item_key(const ui_thread *t, const ui_item *it) { return item_key(t, it); }
bool ui_chat_item_open(int64_t key, bool fallback) { return item_open(key, fallback); }
void ui_chat_item_toggle(int64_t key, bool was, double now) { item_toggle(key, was, now); }
float ui_chat_chevron(cui_ctx *ui, int64_t key, bool open) {
    if (turning(key, cui_time(ui))) cui_request_wakeup(ui, 1.0f / 60);
    return chevron_angle(key, open, cui_time(ui));
}

/* a tool's kind (the ACP kind in its text, "list" ycode's own): its icon (KIT_TK_*: ykit/toolrow.h), verbs, the run's count;
 * its row: YKit's kit_tool_row */
static const char *const KIND_NAMES[KIT_TK_COUNT] = { "read", "edit", "search", "execute", "fetch", "other", "list", "agent" };

static int tool_kind_of(const ui_item *it) {   /* the ACP kind in its text */
    const char *const *kinds = KIND_NAMES;
    if (!it->loaded || !it->text.p) return KIT_TK_OTHER;
    size_t kn = strcspn(it->text.p, "\t\n");   /* its first line, to a tab: a sub-agent's time and tokens after it, its steps below */
    for (int k = 0; k < KIT_TK_COUNT; k++) if (strlen(kinds[k]) == kn && !strncmp(it->text.p, kinds[k], kn)) return k;
    if (!strcmp(it->text.p, "delete") || !strcmp(it->text.p, "move")) return KIT_TK_EDIT;
    return KIT_TK_OTHER;
}

/* A tool's row: its kind's verb in the tense of its state, then what it works on ("Reading
 * src/main.c", "Read src/main.c", "Running make", a finished command just itself). The object comes
 * from the title the driver gave: "$ make" a command, "Read: a.c" (one word, a colon) a tool and its
 * argument; any other title (an ACP agent's own words) is shown as it is, the kind's icon beside it. */
/* "web-1 $ df -h", "web-1 < yes": a command on a server (plan 22), its name kept with it */
static bool on_server(const char *src) {
    size_t w = strcspn(src, " \n");
    return w && src[w] == ' ' && (src[w + 1] == '$' || src[w + 1] == '<') && src[w + 2] == ' ';
}

/* what a tool's title says it works on: "$ make" -> "make", "Read: a.c" -> "a.c" (one word, a colon);
 * NULL for any other title (an agent's own words) */
static const char *title_object(const char *src) {
    if (src[0] == '$' && src[1] == ' ') return src + 2;
    size_t n = strcspn(src, "\n"), w = strcspn(src, ": ");
    if (on_server(src)) return src;
    if (w > 0 && w < 32 && w < n && src[w] == ':' && src[w + 1] == ' ') return src + w + 2;
    return NULL;
}

/* a kind from a title alone (a request whose tool row is not here): its tool's name */
static int title_kind(const char *src) {
    static const struct { const char *name; int kind; } names[] = {
        { "Bash", KIT_TK_EXECUTE }, { "run", KIT_TK_EXECUTE }, { "Read", KIT_TK_READ }, { "read", KIT_TK_READ }, { "Edit", KIT_TK_EDIT }, { "Write", KIT_TK_EDIT },
        { "MultiEdit", KIT_TK_EDIT }, { "write", KIT_TK_EDIT }, { "edit", KIT_TK_EDIT }, { "Grep", KIT_TK_SEARCH }, { "Search", KIT_TK_SEARCH }, { "Glob", KIT_TK_LIST },
        { "LS", KIT_TK_LIST }, { "List", KIT_TK_LIST }, { "WebFetch", KIT_TK_FETCH }, { "WebSearch", KIT_TK_FETCH }, { "Agent", KIT_TK_AGENT }, { "Task", KIT_TK_AGENT } };
    if ((src[0] == '$' && src[1] == ' ') || on_server(src)) return KIT_TK_EXECUTE;
    size_t w = strcspn(src, ": \n");
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (strlen(names[i].name) == w && !strncmp(src, names[i].name, w)) return names[i].kind;
    return KIT_TK_OTHER;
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

static void tool_phrase(const ui_thread *t, const ui_item *it, kit_tool_row *rp) {   /* t NULL: none (a sub-agent's step, a test) */
    if (it->own && ui_own_phrase(t, it, rp)) return;   /* plan 25: ycode's own tools (views/ownrow.c) */
    static const int now_ids[KIT_TK_COUNT] = { TR_chat_tool_read_now, TR_chat_tool_edit_now, TR_chat_tool_search_now, TR_chat_tool_execute_now,
                                           TR_chat_tool_fetch_now, TR_chat_tool_other_now, TR_chat_tool_list_now, TR_chat_tool_agent_now };
    static const int done_ids[KIT_TK_COUNT] = { TR_chat_tool_read_done, TR_chat_tool_edit_done, TR_chat_tool_search_done, -1,
                                            TR_chat_tool_fetch_done, TR_chat_tool_other_done, TR_chat_tool_list_done, TR_chat_tool_agent_done };
    int kind = tool_kind_of(it);
    const char *src = it->title ? it->title : TR(chat_tool);
    size_t n = strcspn(src, "\n");
    const char *obj = title_object(src);
    if (kind == KIT_TK_OTHER) obj = src;   /* "server: tool", a tool's own name: all of it is what was called */
    bool running = it->status == CUI_TASK_RUNNING || it->status == CUI_TASK_PENDING, failed = it->status == CUI_TASK_FAILED;
    rp->icon = kind;
    rp->mark = running ? 1 : failed ? 3 : it->status == CUI_TASK_DONE ? 2 : 0;
    rp->shimmer = it->status == CUI_TASK_RUNNING;
    rp->verb[0] = rp->arg[0] = 0;
    if (!obj) { yb_snprintf(rp->verb, sizeof rp->verb, "%.*s", (int)(n < 63 ? n : 63), src); return; }   /* the agent's own words */
    ya_mcp_name mcp;
    if (kind == KIT_TK_OTHER && ya_mcp_name_of(src, &mcp)) {   /* an MCP tool: "github \xc2\xb7 create_issue", and what it works on */
        yb_snprintf(rp->verb, sizeof rp->verb, "%s", yc_tr(running ? now_ids[kind] : done_ids[kind]));
        yb_snprintf(rp->arg, sizeof rp->arg, "%.*s \xc2\xb7 %.*s%.*s", (int)(mcp.server_n < 60 ? mcp.server_n : 60), mcp.server,
                    (int)(mcp.tool_n < 80 ? mcp.tool_n : 80), mcp.tool, (int)strcspn(mcp.rest, "\n"), mcp.rest);
        return;
    }
    int id = running ? now_ids[kind] : kind == KIT_TK_EXECUTE ? (failed ? TR_chat_tool_execute_failed : -1) : done_ids[kind];
    if (id >= 0) yb_snprintf(rp->verb, sizeof rp->verb, "%s", yc_tr(id));
    size_t an = (size_t)(src + n - obj);
    if (an > sizeof rp->arg - 1) an = sizeof rp->arg - 1;
    yb_snprintf(rp->arg, sizeof rp->arg, "%.*s", (int)an, obj);
    int steps = tool_steps(it, NULL);
    if (kind == KIT_TK_AGENT && steps > 0) {   /* how far the sub-agent got: its tool calls */
        char more[64];
        TRF(more, sizeof more, chat_agent_steps, TN("n", steps));
        size_t at = strlen(rp->arg);
        yb_snprintf(rp->arg + at, sizeof rp->arg - at, " \xc2\xb7 %s", more);
    }
}

static char phrase_said[256];   /* self test */
const char *ui_chat_test_phrase(const ui_item *it) {
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    tool_phrase(NULL, it, &rp);
    yb_snprintf(phrase_said, sizeof phrase_said, "%s%s%s", rp.verb, rp.verb[0] && rp.arg[0] ? " " : "", rp.arg);
    return phrase_said;
}

static void agent_card(cui_ctx *ui, ui_thread *t, ui_item *it);

static void agent_meta(char *out, size_t cap, int secs, int tokens);   /* below: "3:14 · 40k" */

#define TOOL_MD_MAX 4096   /* a tool's output drawn as markdown up to this long (and 40 lines); longer, as code that folds */

/* s, at most cap - 1 bytes of it, not cutting a character, its first line only */
static void copy_line(char *out, size_t cap, const char *s) {
    size_t n = strcspn(s, "\n");
    if (n > cap - 1) { n = cap - 1; while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80) n--; }
    memcpy(out, s, n);
    out[n] = 0;
}

/* what a tool's detail adds to its row: a command's own description for its words; at the right, how it ended (cut off,
 * a non-zero exit), how long it took, and what an edit added and removed */
static int live_tails;   /* self test: a running command's last lines drawn */
int ui_chat_test_live_tails(void) { return live_tails; }
static char detail_said[160];   /* self test: the last row that said what its detail's words say */
const char *ui_chat_test_detail_row(void) { return detail_said; }
static bool test_tools_open;
void ui_chat_test_open_tools(bool on) { test_tools_open = on; }
bool ui_chat_tools_open(void) { return test_tools_open; }

static void detail_row(const ui_thread *t, const ui_item *it, kit_tool_row *rp) {
    ui_tool_summary s;
    if (!ui_tool_sum(t, it, &s)) return;
    if (s.about && *s.about && s.line) {
        copy_line(rp->verb, sizeof rp->verb, s.about);
        rp->arg[0] = 0;
        yb_snprintf(detail_said, sizeof detail_said, "%s", rp->verb);
    }
    char how[48] = "", took[32] = "", counts[48] = "";
    if (s.interrupted) yb_snprintf(how, sizeof how, "%s", TR(chat_tool_interrupted));
    else if (s.exit_known && s.exit != 0) TRF(how, sizeof how, chat_tool_exit, TN("n", s.exit));
    if (s.ms >= 1000) yb_snprintf(took, sizeof took, "%.1fs", s.ms / 1000.0);
    if (s.files && (s.added || s.removed)) yb_snprintf(counts, sizeof counts, "+%d \xe2\x88\x92%d", s.added, s.removed);
    else if (s.read_path && s.read_from > 0 && s.read_lines > 0 && !(s.read_from <= 1 && s.read_total > 0 && s.read_lines >= s.read_total))
        TRF(counts, sizeof counts, chat_read_lines, TN("from", (int)s.read_from), TN("to", (int)(s.read_from + s.read_lines - 1)));   /* part of it */
    else if (s.found >= 0) TRF(counts, sizeof counts, chat_search_found, TN("n", (int)s.found));
    else if (s.code >= 400) yb_snprintf(counts, sizeof counts, "%d", s.code);   /* a fetch that failed */
    yb_snprintf(rp->meta, sizeof rp->meta, "%s%s%s%s%s", how, how[0] && took[0] ? " \xc2\xb7 " : "", took, (how[0] || took[0]) && counts[0] ? " \xc2\xb7 " : "", counts);
}

/* what went in and what came out, as code; long output folds at 12 lines */
static void tool_output(cui_ctx *ui, ui_thread *t, ui_item *it) {
    if (!it->output || !*it->output) return;   /* a long one came cut: whole once it is in (RK_TOOLOUT), cut meanwhile */
    size_t n = 0;
    const char *whole = model_tool_output(t, it, &n);
    if (!whole) { whole = it->output; n = strlen(it->output); }
    /* an MCP tool's (or any other's) words: as the agent's are, while short; JSON and long ones as code */
    if (tool_kind_of(it) == KIT_TK_OTHER && n <= TOOL_MD_MAX && n && whole[0] != '{' && whole[0] != '[' && yc_count_lines(whole, n) < 40) {
        char *md = cui_frame_alloc(ui, n + 1);
        memcpy(md, whole, n);
        md[n] = 0;
        ui_markdown_text(ui, "out-md", md, t->root, false);
    } else if (it->status == CUI_TASK_RUNNING && yc_count_lines(whole, n) > 12) {   /* printing still: its last lines */
        size_t at = n, lines = 0;
        if (at && whole[at - 1] == '\n') at--;
        while (at > 0 && lines < 12) if (whole[--at] == '\n' && ++lines == 12) { at++; break; }
        ui_code_view(ui, "out", "text", whole + at, (int)(n - at), 0);
        live_tails++;
    } else ui_code_view(ui, "out", "text", whole, (int)n, 12);
}

void ui_chat_tool_output(cui_ctx *ui, ui_thread *t, ui_item *it) {
    cui_column(ui, .width = CUI_FILL, .pad_left = UI_UNDER_ROW) { tool_output(ui, t, it); }
}

void ui_chat_tool_body(cui_ctx *ui, ui_thread *t, ui_item *it) {
    const char *steps = NULL;
    tool_steps(it, &steps);
    cui_column(ui, .width = CUI_FILL, .pad_left = UI_UNDER_ROW, .gap = 6) {
        bool output_too = true;   /* its detail drawn (a command whole, an edit's diffs), else its raw input */
        if (steps) ui_code_view(ui, "steps", "text", steps, (int)(it->text.p + it->text.len - steps), 12);   /* a sub-agent's, then its report */
        else if (ui_tool_body(ui, t, it, &output_too)) {}
        else if (ui_tool_input(ui, t, it)) {}   /* its arguments as rows (an MCP tool's) */
        else if (it->input && *it->input) ui_code_view(ui, "in", "json", it->input, (int)strlen(it->input), 12);
        if (output_too) tool_output(ui, t, it);
    }
}

static void tool_item(cui_ctx *ui, ui_thread *t, ui_item *it) {
    if (tool_kind_of(it) == KIT_TK_AGENT) { agent_card(ui, t, it); return; }
    if (it->own && ui_own_row(ui, t, it)) return;   /* plan 25: ycode's own (views/ownrow.c) */
    int64_t key = item_key(t, it);
    double now = cui_time(ui);
    bool open = test_tools_open || item_open(key, false);
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    tool_phrase(t, it, &rp);
    detail_row(t, it, &rp);
    rp.now = kit_anim_time(ui);
    const char *steps = NULL;
    tool_steps(it, &steps);
    rp.chevron = (it->input && *it->input) || (it->output && *it->output) || steps || it->detail;
    rp.angle = chevron_angle(key, open, now);
    rp.hovered = kit_hovering(ui, "row");
    if (rp.mark == 1) kit_wake_anim(ui, 0);
    if (turning(key, now)) cui_request_wakeup(ui, 1.0f / 60);
    if (kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked && rp.chevron) item_toggle(key, open, now);
    if (open && rp.chevron) ui_chat_tool_body(ui, t, it);
}

/* ---- sub-agents (research/ycode-对话页优化设计.html 8): the card in the conversation, the list over the composer ---- */



/* "12K tokens" */
static void tokens_text(char *out, size_t cap, int n) {
    char num[24];
    kit_count_text(num, sizeof num, n);
    TRF(out, cap, chat_agent_tokens, TS("n", num));
}

static const ui_subagent *listed_agent(const ui_thread *t, int seq) {
    for (int k = 0; k < t->nagents; k++) if (t->agents[k].seq == seq) return &t->agents[k];
    return NULL;
}

/* its time and tokens: the summary's while it is listed (the time going while it runs), else what its row
 * kept when it ended ("agent \t seconds \t tokens"); -1 not known */
static void agent_stats(const ui_thread *t, const ui_item *it, int *secs, int *tokens) {
    *secs = *tokens = -1;
    const ui_subagent *a = listed_agent(t, it->seq);
    if (a) {
        *secs = (int)((a->ended > 0 ? a->ended : yb_now()) - a->started);
        *tokens = a->tokens > 0 ? a->tokens : -1;
        return;
    }
    int s = 0, k = 0;
    if (it->text.p && sscanf(it->text.p, "agent\t%d\t%d", &s, &k) == 2) { *secs = s; *tokens = k > 0 ? k : -1; }
}

/* "2m 13s · 12k tokens" */
static void agent_meta(char *out, size_t cap, int secs, int tokens) {
    out[0] = 0;
    char a[48] = "", b[48] = "";
    if (secs >= 0) kit_duration_text(a, sizeof a, secs);
    if (tokens > 0) tokens_text(b, sizeof b, tokens);
    yb_snprintf(out, cap, "%s%s%s", a, a[0] && b[0] ? " \xc2\xb7 " : "", b);
}

void ui_chat_agent_meta(char *out, size_t cap, int secs, int tokens) { agent_meta(out, cap, secs, tokens); }

/* one step of a sub-agent ("Read: a.c", "$ make") as a tool row says it: its kind's icon and verb */
static void step_phrase(const char *line, size_t n, bool running, kit_tool_row *rp) {
    char title[320];
    yb_snprintf(title, sizeof title, "%.*s", (int)(n < sizeof title - 1 ? n : sizeof title - 1), line);
    ui_item tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.kind = IT_TOOL;
    tmp.loaded = true;
    tmp.title = title;
    int kind = title_kind(title);
    tmp.text.p = (char *)KIND_NAMES[kind];
    tmp.text.len = strlen(KIND_NAMES[kind]);
    tmp.status = running ? CUI_TASK_RUNNING : CUI_TASK_DONE;
    tool_phrase(NULL, &tmp, rp);
}

#define AGENT_STEPS_SHOWN 10   /* the last steps an open card lists; the earlier ones behind a link */
#define FLASH_SECONDS 1.4

static int64_t flash_key;      /* the card just gone to, and when */
static double flash_at;
static int cards_built, cards_open, flashed_in_view;   /* self test; the card gone to is on screen (last frame) */

/* A sub-agent's card: its row ("Delegating look around · 5 tools", its time and tokens at the right). With its own
 * conversation (a sub-thread, docs/subagents.md) a click opens that beside this one (over it when narrow), not the
 * card in place: one level, not a conversation folded inside another. Without one (a session from before them, a
 * Codex sub-agent's own sub-agent) it opens in place: its steps as tool rows (the last AGENT_STEPS_SHOWN, the
 * earlier ones behind a link), then its report as markdown. */
static void agent_card(cui_ctx *ui, ui_thread *t, ui_item *it) {
    int64_t key = item_key(t, it);
    double now = cui_time(ui);
    ui_thread *x = model_sub_thread(t->id, it->seq);   /* all of it, beside the conversation */
    bool open = !x && item_open(key, false);
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    tool_phrase(t, it, &rp);
    rp.now = kit_anim_time(ui);
    int secs, tokens;
    agent_stats(t, it, &secs, &tokens);
    agent_meta(rp.meta, sizeof rp.meta, secs, tokens);
    const char *steps = NULL;
    int nsteps = tool_steps(it, &steps);
    bool running = it->status == CUI_TASK_RUNNING || it->status == CUI_TASK_PENDING;
    rp.chevron = x || steps || (it->output && *it->output);
    rp.angle = x ? (ui_chat_host(t)->sub_view == x->id ? 1.5707963f : 0) : chevron_angle(key, open, now);
    rp.hovered = kit_hovering(ui, "row");
    if (key == flash_key && now - flash_at < FLASH_SECONDS) { rp.flash = 1 - (float)((now - flash_at) / FLASH_SECONDS); cui_request_wakeup(ui, 1.0f / 60); }
    if (running) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1); }
    else if (rp.flash <= 0 && turning(key, now)) cui_request_wakeup(ui, 1.0f / 60);
    if (kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked && rp.chevron) {
        if (x) ui_chat_beside(t, x->id);
        else item_toggle(key, open, now);
    }
    if (x && rp.hovered) kit_tooltip(ui, ui_chat_host(t)->sub_view == x->id ? TR(chat_agent_close) : TR(chat_agent_open), 0);
    cards_built++;
    if (key == flash_key) {
        cui_rect r = cui_get_rect(ui, cui_make_id(ui, "row"));
        flashed_in_view = r.h > 0 && r.y >= t->view_top && r.y + r.h <= t->view_top + t->view_h;
    }
    if (!open || !rp.chevron) return;
    cards_open++;
    cui_column(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT, .gap = 0) {   /* its steps: rows, a level in */
        int64_t all_key = -key - 1000000007LL;   /* its earlier steps shown */
        bool all = item_open(all_key, false);
        int skip = !all && nsteps > AGENT_STEPS_SHOWN ? nsteps - AGENT_STEPS_SHOWN : 0;
        if (skip > 0) {
            char more[64];
            TRF(more, sizeof more, chat_agent_earlier, TN("n", skip));
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW), .align = CUI_ALIGN_CENTER, .pad_left = UI_UNDER_ROW) {
                if (kit_link(ui, "earlier", more)) item_toggle(all_key, false, now);
            }
        }
        const char *end = it->text.p + it->text.len;
        int k = 0;
        for (const char *line = steps; line && line < end; k++) {
            const char *nl = memchr(line, '\n', (size_t)(end - line));
            size_t n = nl ? (size_t)(nl - line) : (size_t)(end - line);
            if (k >= skip) {
                kit_tool_row sp;
                memset(&sp, 0, sizeof sp);
                step_phrase(line, n, running && k == nsteps - 1, &sp);
                sp.now = kit_anim_time(ui);
                cui_push_id_int(ui, k);
                kit_painted(ui, "step", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &sp, sizeof sp);
                cui_pop_id(ui);
            }
            line = nl ? nl + 1 : NULL;
        }
        if (it->output && *it->output) {   /* its report, whole once it is in (RK_TOOLOUT) */
            size_t n = 0;
            const char *whole = model_tool_output(t, it, &n);
            if (!whole) whole = it->output;
            cui_column(ui, .width = CUI_FILL, .pad_left = UI_UNDER_ROW - KIT_CHILD_INDENT, .pad_top = 6, .pad_bottom = 4, .gap = 4) {   /* its words under the card's */
                kit_text(ui, TR(chat_agent_report), .small = true, .tone = KIT_TONE_DIM);
                ui_markdown_text(ui, "report", whole, t->root, false);
            }
        }
    }
}

/* ---- runs of tool calls, folded into one row (research/ycode-界面形态.html 4.1) ----
 * Two or more tool calls in a row show as one: "Read 3 files, ran 2 commands", with the turning
 * mark while one runs (and what it is doing), opened to show them one by one. The run is laid out as
 * one item: its first carries the row, the others take no room while it is closed (FOLD_HIDDEN, not
 * built, no gap), so the conversation's virtualization goes on by item as before. A tool's kind is
 * in its text (yc_ev_tool); one whose page is not here yet counts as a tool until it is. */

static char group_label[160];   /* self test: the last run's row as built, and how many runs were built */
static int groups_built;
static int64_t toggle_last;      /* self test: this thread's last run opens or closes as a click would */
const char *ui_chat_test_group(int *built) { *built = groups_built; return group_label; }
void ui_chat_test_toggle_group(int64_t thread) { toggle_last = thread; }

/* PREF_TOOL_DENSITY: 1 leaves out the tool calls that finished and worked, 2 every finished one and the
 * thoughts (only what runs now shows). Sub-agents' cards and threads sent out stay (what was handed out matters), as do
 * the open questions; a tool whose page is not here yet counts as a tool. By the index: no page needed. */
static bool gone_by_density(const ui_item *it, int density, bool streaming) {
    if (it->kind == IT_THOUGHT) return density == 2 && !streaming;   /* a thought has no status: the busy thread's last one streams */
    bool running = it->status == CUI_TASK_RUNNING || it->status == CUI_TASK_PENDING;
    if (it->kind != IT_TOOL || running) return false;
    if (it->handed) return false;
    return it->status == CUI_TASK_DONE || density == 2;
}

/* in a run: a tool call, not one that handed work out (a sub-agent, a thread started: it stands on its own, always in sight) */
static bool folds(const ui_item *it) { return it->kind == IT_TOOL && !it->handed; }

static int sent_run(const ui_thread *t, int head) {   /* the start_threads from there on, one after another */
    int j = head;
    while (j < t->nitems && t->items[j].kind == IT_TOOL && t->items[j].own == YC_OWN_START) j++;
    return j - head;
}

static void fold_tools(ui_thread *t, int from, int to) {   /* the runs among those items */
    for (int i = from; i < to;) {
        if (t->items[i].gone) { t->items[i].fold = FOLD_HIDDEN; i++; continue; }
        int j = i;
        while (j < to && folds(&t->items[j]) && !t->items[j].gone) j++;
        if (j - i >= 2) {
            bool open = item_open(run_key(t, &t->items[i]), false);
            t->items[i].fold = open ? FOLD_HEAD_OPEN : FOLD_HEAD;
            for (int k = i + 1; k < j; k++) t->items[k].fold = open ? FOLD_MEMBER : FOLD_HIDDEN;
        } else if (j > i) t->items[i].fold = FOLD_NONE;
        else if (sent_run(t, i) > UI_SENT_APART) {
            j = i + sent_run(t, i);
            t->items[i].fold = FOLD_SENT;
            for (int k = i + 1; k < j; k++) t->items[k].fold = FOLD_HIDDEN;
        }
        if (j == i) { t->items[i].fold = FOLD_NONE; j = i + 1; }
        i = j;
    }
}

/* this frame's runs, before anything is laid out: O(items), as the other passes over the index */
static void fold_runs(ui_thread *t, double now) {
    if (toggle_last == t->id) {
        toggle_last = 0;
        for (int i = t->nitems - 1; i > 0; i--)
            if (folds(&t->items[i]) && folds(&t->items[i - 1])) {
                while (i > 0 && folds(&t->items[i - 1])) i--;
                int64_t key = run_key(t, &t->items[i]);
                item_toggle(key, item_open(key, false), now);
                break;
            }
    }
    int density = ui_pref(PREF_TOOL_DENSITY);
    bool busy = ui_thread_busy(t);
    for (int i = 0; i < t->nitems; i++) t->items[i].gone = density && gone_by_density(&t->items[i], density, busy && i == t->nitems - 1);
    for (int i = 0; i < t->nitems;) {   /* turn by turn: no run goes past a message */
        bool open = false;
        const int n = ui_woke_fold(t, i, now, &open), from = n ? i + 1 : i;
        int j = i + (n ? n : 1);
        while (!n && j < t->nitems && t->items[j].kind != IT_USER) j++;
        if (!n) for (int k = i; k < j; k++) t->items[k].woken = t->items[k].away = false;
        if (!n || open) fold_tools(t, from, j);
        i = j;
    }
}

/* A run's row. While one of it runs: that one, as its own row shows it (its icon, its verb, the
 * shimmer), so the closed run says what is happening now. Once all are done: what they did, counted
 * by kind ("Read 3 files, ran 2 commands"), with the icon of the kind it did most. */
static void tool_group(cui_ctx *ui, ui_thread *t, int head) {
    int counts[KIT_TK_COUNT] = { 0 }, last_running = -1, failed = 0, i = head;
    for (; i < t->nitems && folds(&t->items[i]) && !t->items[i].gone; i++) {
        const ui_item *m = &t->items[i];
        counts[m->own >= YC_OWN_SSH_LIST && m->own <= YC_OWN_SSH_UPLOAD ? KIT_TK_OTHER : tool_kind_of(m)]++;   /* (a file sent to a server is no command) */
        if (m->status == CUI_TASK_RUNNING || m->status == CUI_TASK_PENDING) last_running = i;
        failed += m->status == CUI_TASK_FAILED;
    }
    static const int phrase[KIT_TK_COUNT] = { TR_chat_tools_read, TR_chat_tools_edit, TR_chat_tools_search, TR_chat_tools_execute, TR_chat_tools_fetch,
                                          TR_chat_tools_other, TR_chat_tools_list, TR_chat_tools_agent };
    static const int order[KIT_TK_COUNT] = { KIT_TK_READ, KIT_TK_LIST, KIT_TK_SEARCH, KIT_TK_EDIT, KIT_TK_EXECUTE, KIT_TK_FETCH, KIT_TK_AGENT, KIT_TK_OTHER };   /* the sentence's order */
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    double now = cui_time(ui);
    if (last_running >= 0) tool_phrase(t, &t->items[last_running], &rp);
    else {
        size_t at = 0;
        int most = KIT_TK_OTHER;
        for (int o = 0; o < KIT_TK_COUNT; o++) {
            int k = order[o];
            if (!counts[k]) continue;
            if (counts[k] > counts[most] || !counts[most]) most = k;
            char part[64];
            yc_tr_fmt(part, sizeof part, phrase[k], 1, (const yc_targ[]){ TN("n", counts[k]) });
            at += (size_t)yb_snprintf(rp.verb + at, at < sizeof rp.verb ? sizeof rp.verb - at : 0, "%s%s", at ? TR(chat_tools_sep) : "", part);
            if (at >= sizeof rp.verb) break;
        }
        if (rp.verb[0] >= 'a' && rp.verb[0] <= 'z') rp.verb[0] = (char)(rp.verb[0] - 32);   /* a sentence's start */
        rp.icon = most;
        rp.mark = failed ? 3 : 2;
    }
    rp.now = kit_anim_time(ui);
    int64_t key = run_key(t, &t->items[head]);
    bool open = item_open(key, false);
    rp.chevron = true;
    rp.angle = chevron_angle(key, open, now);
    rp.hovered = kit_hovering(ui, "group");
    if (rp.mark == 1) kit_wake_anim(ui, 0);
    if (turning(key, now)) cui_request_wakeup(ui, 1.0f / 60);
    bool clicked = kit_painted(ui, "group", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked;
    if (clicked) item_toggle(key, open, now);
    groups_built++;
    if (rp.arg[0]) yb_snprintf(group_label, sizeof group_label, "%s %s", rp.verb, rp.arg);
    else yb_snprintf(group_label, sizeof group_label, "%s", rp.verb);
}

/* an open run's members hang from a line under its row (the files tree's guide), one level in */
static void paint_guide(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, (cui_rect){ r.x, r.y - ITEM_GAP, 1, r.h + ITEM_GAP }, CUI_CORNERS(0), kit_c(kit_pal()->separator));   /* through the gap above */
}

static void thought_item(cui_ctx *ui, ui_thread *t, ui_item *it, bool thinking) {
    int64_t key = item_key(t, it);
    double now = cui_time(ui);
    bool open = item_open(key, false);
    if (thinking) {   /* the shimmer while it thinks (CUI's text effect), the row once done */
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW), .align = CUI_ALIGN_CENTER, .pad_left = 20, .gap = 8) {
            kit_loader(ui, KIT_LOADER_DOTS, 10);
            kit_shimmer(ui, TR(chat_thinking));
        }
        return;
    }
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    yb_snprintf(rp.verb, sizeof rp.verb, "%s", TR(chat_thought));
    rp.icon = -1;   /* a mark, not a tool's icon */
    rp.mark = 4;
    rp.chevron = it->text.len > 0;
    rp.angle = chevron_angle(key, open, now);
    rp.hovered = kit_hovering(ui, "row");
    if (kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked && rp.chevron) item_toggle(key, open, now);
    if (now - (open_slot(key) >= 0 ? opened[open_slot(key)].since : 0) < 0.16) cui_request_wakeup(ui, 1.0f / 60);
    if (open && it->text.len)
        cui_box(ui, .width = CUI_FILL, .pad_left = KIT_LEVEL_PAD(0)) {   /* (its row has no icon: under its word) */
            kit_text(ui, it->text.p, .tone = KIT_TONE_MUTED, .fill = true);
        }
}

/* Winc's buttons: the primary on accent_fill, the others on selected_inactive; 26 high, radius 6 */
/* buttons with the key answering the same: YKit's kit_key_button (ykit/askcard.h) */
#define wbutton_keys kit_key_button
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
            yb_snprintf(bid, sizeof bid, "opt-%s", id);
            if (wbutton(ui, bid, name ? yc_tr_core_rot(name) : id, kind && !strcmp(kind, "allow_once"))) ui_cmd(CMD_PERMISSION, 0, t->id, id, NULL, 0, it->seq);
        }
    }
    yyjson_doc_free(d);
}

/* when each permission card first showed, for its fade in */
static struct { int64_t key; double at; } shown_at[64];
static int nshown;

double ui_chat_first_shown(int64_t key, double now) {
    for (int i = 0; i < nshown; i++) if (shown_at[i].key == key) return shown_at[i].at;
    if (nshown == 64) nshown = 0;
    shown_at[nshown].key = key;
    shown_at[nshown++].at = now;
    return now;
}

#define first_shown ui_chat_first_shown

/* a floating card while it waits; a row once answered */
static void permission_item(cui_ctx *ui, ui_thread *t, ui_item *it) {
    if (it->resolved) {
        kit_tool_row rp;
        memset(&rp, 0, sizeof rp);
        bool form = it->text.len > 3 && !strncmp(it->text.p, "{\"" YC_QUESTIONS_KEY "\"", strlen(YC_QUESTIONS_KEY) + 3);   /* questions: answered */
        yb_snprintf(rp.verb, sizeof rp.verb, "%s", form ? (it->output && strstr(it->output, "core-question-skip") ? TR(chat_question_skipped) : TR(chat_question_answered))
                                                     : it->resolved == 2 ? TR(chat_not_allowed) : TR(chat_allowed));
        bool said = it->output && !(form && strstr(it->output, "core-question-skip"));   /* (skipped: the verb says it) */
        bool by_ycode = said && it->output[0] == '\x01' && strstr(it->output, "-approved");   /* not the person's answer: at the row's end, where a long path does not push it out */
        if (by_ycode) { yb_snprintf(rp.meta, sizeof rp.meta, "%s", yc_tr_core_rot(it->output)); said = false; }
        char own[300];   /* plan 25: a call of ycode's own tools in words */
        if (!ui_own_ask_title(t->id, it, own, sizeof own)) ui_ask_said(it->title, own, sizeof own);
        yb_snprintf(rp.arg, sizeof rp.arg, "%s%s%s", own, said ? " \xc2\xb7 " : "", said ? yc_tr_core_rot(it->output) : "");   /* the option's name: an id from the drivers */
        rp.icon = -1;   /* a mark, not a tool's icon */
        rp.mark = it->resolved == 2 ? 3 : 2;
        kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp);
        return;
    }
    if (t->ask_seq) {   /* the card is in the composer's place (ask_card): here a row saying it waits */
        kit_tool_row rp;
        memset(&rp, 0, sizeof rp);
        yb_snprintf(rp.verb, sizeof rp.verb, "%s", TR(chat_waiting_answer));
        if (!ui_own_ask_title(t->id, it, rp.arg, sizeof rp.arg)) ui_ask_said(it->title, rp.arg, sizeof rp.arg);
        rp.icon = -1;   /* a mark, not a tool's icon */
        rp.mark = 5;
        kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp);
        return;
    }
    /* no summary of it (an older core's thread, or not come yet): the card where it is */
    double now = cui_time(ui), since = now - first_shown(item_key(t, it), now);
    float in = since >= 0.22 ? 1 : (float)(since / 0.22);
    if (in < 1) cui_request_wakeup(ui, 1.0f / 60);
    kit_card_box(ui, .floating = true, .gap = 10, .opacity = in < 0.02f ? 0.02f : in) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(chat_allow_to), .nowrap = true);
            kit_text(ui, it->title ? yc_tr_core_rot(it->title) : "", .small = true, .tone = KIT_TONE_MUTED, .mono = true, .fill = true, .nowrap = true);
        }
        if (it->text.len) {
            char *json = yb_strndup(it->text.p, it->text.len), *srv = yc_srvask_text(json);   /* plan 22: in words */
            kit_text(ui, srv ? srv : json, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
            free(srv);
            free(json);
        }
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
static cui_rect card_rect, card_area, card_body;   /* self test: as laid out last frame */
#define ASK_CARD_SHARE 0.5f    /* the request card's most of the pane (the conversation and all under it): its body scrolls past it */
#define ASK_CARD_CHROME 100.0f /* the card's parts outside the body: its padding, the kind's row, the buttons and the gaps */
#define ASK_BODY_MIN 72.0f     /* the body's least, in a pane too low for its share: a few lines of the command */
float ui_ask_body_most(const ui_thread *t) {
    float most = (t->pane_h > 0 ? t->pane_h : 600) * ASK_CARD_SHARE - ASK_CARD_CHROME;
    return most < ASK_BODY_MIN ? ASK_BODY_MIN : most;
}
static void ask_card(cui_ctx *ui, ui_thread *t, bool focused);
void ui_chat_test_ask_card(cui_ctx *ui, ui_thread *t) { ask_card(ui, t, false); }   /* self test (KITSHOTS): a request's card, not focused */
void ui_chat_test_card_fit(cui_rect *card, cui_rect *area, cui_rect *body) { *card = card_rect; *area = card_area; *body = card_body; }

/* the request as the card shows it, from the summary's title and detail (EV_SUMMARY) and its tool's row */
typedef struct {
    int kind;                    /* TK_*: its tool's, else from the title */
    char reason[512];            /* the agent's words on why ("" none) */
    char object[1024];           /* the command, the path, or the tool's input ("" none) */
    const char *args;            /* an MCP tool's arguments, JSON: under its name; NULL none. Of the thread or its item: used at once */
    const ui_item *tool;         /* its tool's row (NULL not found): its detail draws the command or the diffs */
} ask_view;

static const int ask_kind_ids[KIT_TK_COUNT] = { TR_chat_ask_read, TR_chat_ask_edit, TR_chat_ask_search, TR_chat_ask_execute,
                                            TR_chat_ask_fetch, TR_chat_ask_other, TR_chat_ask_list, TR_chat_ask_agent };

static void paint_ask_kind(cui_ctx *ui, cui_rect r, void *user) {
    kit_tool_icon(ui, *(const int *)user, r.x + r.w / 2, r.y + r.h / 2, kit_c(kit_pal()->text_muted));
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
        if (it->kind == IT_TOOL && it->title && !strcmp(it->title, title) && (it->status == CUI_TASK_PENDING || it->status == CUI_TASK_RUNNING)) {
            v->kind = tool_kind_of(it);
            v->tool = it;
        }
    }
    if (v->kind < 0 || v->kind == KIT_TK_OTHER) v->kind = title_kind(title);
    const char *json = NULL;
    if (detail[0] == '{' || detail[0] == '[') json = detail;
    else {
        const char *gap = strstr(detail, "\n\n");
        size_t rn = gap ? (size_t)(gap - detail) : strlen(detail);
        yb_snprintf(v->reason, sizeof v->reason, "%.*s", (int)(rn < sizeof v->reason - 1 ? rn : sizeof v->reason - 1), detail);
        if (v->reason[0] == '\x01') yb_snprintf(v->reason, sizeof v->reason, "%s", yc_tr_core_rot(v->reason));   /* the core's words (agy's review, batch 15) */
        if (gap && (gap[2] == '{' || gap[2] == '[')) json = gap + 2;
    }
    const char *obj = title_object(title);
    ya_mcp_name mcp;
    if (ya_mcp_name_of(title, &mcp)) {   /* another server's tool: which, and what it is called with, whole when the item is here */
        ui_ask_said(title, v->object, sizeof v->object);
        v->args = json && strcmp(json, "{}") ? json : NULL;
        for (int i = t->nitems - 1; v->args && i >= 0; i--)
            if (t->items[i].seq == t->ask_seq && t->items[i].loaded && t->items[i].text.p) {
                const char *whole = strstr(t->items[i].text.p, v->args[0] == '{' ? "{" : "[");
                if (whole) v->args = whole;
                break;
            }
    } else if (obj) yb_snprintf(v->object, sizeof v->object, "%.*s", (int)strcspn(obj, "\n"), obj);
    else if (json && strcmp(json, "{}")) yb_snprintf(v->object, sizeof v->object, "%s", json);   /* cut at the buffer (the summary sends its start) */
    else if (title[0]) yb_snprintf(v->object, sizeof v->object, "%s", yc_tr_core_rot(title));
}

/* What goes on beside the conversation, over the composer (research/ycode-对话页优化设计.html 8, 9): this turn's
 * sub-agents and the agent's background tasks. Closed, one line ("2 sub-agents running · 1 background task");
 * open, a row each: a sub-agent's description, the step it is on, its tools, time and tokens, clicked to go
 * to its card; a background task's command or description. The agent stops them; ycode lists them. */
static int bg_lines_built, agent_rows_built, agent_rows_waiting, driven_rows_built;   /* self test */
int ui_chat_test_driven_rows(void) { return driven_rows_built; }
static bool behind_shown;
bool ui_chat_test_behind(void) { return behind_shown; }
static bool driven_tokens_shown;   /* self test: a child's row (the activity bar's, the panel's list) showed its tokens */
bool ui_chat_test_driven_tokens(void) { return driven_tokens_shown; }
#define SUB_LIST_ROWS 24   /* J19: a thread's children listed (the panel's list, the activity bar's): MCP_STARTS + YC_SUBAGENTS */
int ui_chat_test_background(void) { return bg_lines_built; }
static int bg_timed, bg_limited, bg_ended_built;   /* self test: background rows that showed how long they have run, their
                                                  * limit; ended ones shown */
int ui_chat_test_background_timed(void) { return bg_timed; }
int ui_chat_test_background_limited(void) { return bg_limited; }
int ui_chat_test_background_ended(void) { return bg_ended_built; }
static char bg_ask[48];           /* self test: the background task whose stop is pressed */
static bool bg_asking;            /* its question was on screen when its row was last built */
void ui_chat_test_bg_stop_click(int64_t thread, const char *id) { (void)thread; yb_snprintf(bg_ask, sizeof bg_ask, "%s", id ? id : ""); }
bool ui_chat_test_bg_stop_asking(void) { return bg_asking; }

/* field k of a background line (n bytes): its start and length, NULL (0) past its fields */
static const char *bg_field(const char *line, size_t n, int k, size_t *len) {
    const char *f = line, *end = line + n;
    for (int i = 0; i < k; i++) {
        const char *tab = memchr(f, '\t', (size_t)(end - f));
        if (!tab) { *len = 0; return NULL; }
        f = tab + 1;
    }
    const char *tab = memchr(f, '\t', (size_t)(end - f));
    *len = (size_t)((tab ? tab : end) - f);
    return f;
}

static double bg_num(const char *f, size_t n) {   /* a number field, 0 none */
    char b[24];
    yb_snprintf(b, sizeof b, "%.*s", f ? (int)(n < sizeof b - 1 ? n : sizeof b - 1) : 0, f ? f : "");
    return strtod(b, NULL);
}

/* the ended ones still to show (YC_BG_LINGER_MS from their end, the core's clock: R7) */
static int bg_ended_shown(const ui_thread *t) {
    int n = 0;
    double now = yb_now();
    for (const char *line = t->bg_ended; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line), fn;
        const char *f = bg_field(line, len, 5, &fn);
        if (f && (now - bg_num(f, fn) / 1000.0) * 1000.0 < YC_BG_LINGER_MS) n++;
        line = end ? end + 1 : NULL;
    }
    return n;
}

static void bg_limit_text(char *out, size_t cap, double ms) {   /* "1h", "40m", "30s" */
    long long s = (long long)(ms / 1000);
    if (s >= 3600 && s % 3600 == 0) TRF(out, cap, chat_background_limit_hours, TN("n", (int)(s / 3600)));
    else if (s >= 60) TRF(out, cap, chat_background_limit_minutes, TN("n", (int)((s + 30) / 60)));
    else TRF(out, cap, chat_background_limit_seconds, TN("n", (int)s));
}

void ui_chat_reveal(ui_thread *t, int seq) {   /* the conversation goes to its card, open */
    t->reveal_seq = seq;
    t->reveal_frames = 4;   /* again as the items above it get their heights */
}

void ui_chat_open_agent(ui_thread *t, int seq) {   /* its own conversation beside (its card gone to, tinted), else its card open */
    ui_thread *x = model_sub_thread(t->id, seq);
    if (x) t->sub_view = x->id;
    ui_chat_reveal(t, seq);
}

void ui_chat_test_agents(int *rows, int *cards, int *open) { *rows = agent_rows_built; *cards = flashed_in_view; *open = cards_open; }
int ui_chat_test_agents_waiting(void) { return agent_rows_waiting; }   /* rows over the composer that say their turn has not come */

/* F5: a background task's output (RK_BGOUT: its file's end), asked again each second while it is open; in a scroll area
 * as high as its text up to BG_OUT_H, at its end */
#define BG_OUT_H 150   /* (the bar sits over the composer: room for it there) */
static char bg_open[48];
static int64_t bg_open_thread;
static int bg_out_bytes = -1;   /* self test */
int ui_chat_test_bg_output(void) { return bg_out_bytes; }
void ui_chat_test_bg_open(int64_t thread, const char *id) { yb_snprintf(bg_open, sizeof bg_open, "%s", id); bg_open_thread = thread; }

/* an opened background task: its command whole (RK_BGCMD; the list's cut words until it is in), selectable, in a scroll area
 * as high as it is up to BG_CMD_H; then its output when it writes one (bg_output) */
#define BG_CMD_H 120
static int bg_cmd_shown = -1;   /* self test: the bytes of the command shown last, and its start */
static char bg_cmd_start[128];
int ui_chat_test_bg_command(void) { return bg_cmd_shown; }
const char *ui_chat_test_bg_command_text(void) { return bg_cmd_start; }

static void bg_command(cui_ctx *ui, ui_thread *t, const char *id, const char *what, size_t what_len) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_BGCMD, t->id, 0, (char *)id }, YC_PRIO_VISIBLE);
    const char *cmd = r->blob && r->n ? r->blob : NULL;
    size_t n = cmd ? r->n : what_len;
    char *shown = cui_frame_alloc(ui, n + 3);
    yb_snprintf(shown, n + 3, "$ %.*s", (int)n, cmd ? cmd : what ? what : "");
    bg_cmd_shown = (int)n;
    yb_snprintf(bg_cmd_start, sizeof bg_cmd_start, "%s", shown);
    cui_scroll_info si = cui_scroll_get(ui, "bg-cmd");
    float h = si.content_h > 0 && si.content_h < BG_CMD_H ? si.content_h : BG_CMD_H;
    const kit_palette *p = kit_pal();   /* inset in the tray (its group_bg): the conversation's own background, a line around */
    cui_box(ui, .width = CUI_FILL, .pad_left = UI_UNDER_ROW, .pad_right = 8, .pad_bottom = 6) {
        cui_box(ui, .width = CUI_FILL, .radius = 8, .bg = kit_c(p->editor_bg), .border = 1, .border_color = kit_over(p->editor_bg, p->border)) {
            cui_scroll(ui, .id = "bg-cmd", .width = CUI_FILL, .height = CUI_PX(h), .fade_edges = true) {
                cui_box(ui, .width = CUI_FILL, .pad_x = 12, .pad_y = 8) {
                    cui_selectable(ui, "bg-cmd-sel") { kit_text(ui, shown, .small = true, .mono = true, .fill = true, .anywhere = true); }
                }
            }
        }
    }
}

static void bg_output(cui_ctx *ui, ui_thread *t, const char *id) {
    yc_rkey key = { RK_BGOUT, t->id, 0, id };
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    static double asked;
    double now = cui_time(ui);
    if (now - asked >= 1) { asked = now; ui_res_refresh(key); }
    cui_request_wakeup(ui, 1);
    bg_out_bytes = r->blob ? (int)r->n : -1;
    const char *text = r->blob && *r->blob ? r->blob : TR(chat_background_no_output);
    cui_scroll_info si = cui_scroll_get(ui, "bg-out");
    float h = si.content_h > 0 && si.content_h < BG_OUT_H ? si.content_h : BG_OUT_H;
    cui_box(ui, .width = CUI_FILL, .pad_left = UI_UNDER_ROW, .pad_right = 8, .pad_bottom = 4) {
        cui_scroll(ui, .id = "bg-out", .width = CUI_FILL, .height = CUI_PX(h), .fade_edges = true) {   /* (at its end: the earlier lines fade above) */
            cui_selectable(ui, "bg-sel") { kit_text(ui, text, .small = true, .mono = true, .fill = true, .tone = r->blob && *r->blob ? KIT_TONE_TEXT : KIT_TONE_DIM); }
        }
    }
    if (si.content_h > h) cui_scroll_jump(ui, "bg-out", si.content_h - h);   /* its newest lines */
}

/* a background row's detail (its command, its output), opening and closing as a fold does (160 ms, kit_fold_*): as high as
 * it was last frame, growing from the row */
static void bg_detail(cui_ctx *ui, ui_thread *t, const char *id, const char *what, size_t what_len, bool has_out, float fold, bool open) {
    float full = cui_get_rect(ui, cui_make_id(ui, "bg-detail")).h;
    if (!kit_fold_begin(ui, fold, open, full > 0 ? full : BG_CMD_H)) return;
    cui_column(ui, .id = "bg-detail", .width = CUI_FILL) {
        bg_command(ui, t, id, what, what_len);
        if (has_out) bg_output(ui, t, id);
    }
    kit_fold_end(ui);
}

/* J19: the threads t drives (at most cap), their count. Not those that do an item of its list, or did: that is where they are (and there are more each day) */
static bool sent_by(const ui_thread *c, const ui_thread *t) { return c->driven == t->id && !c->work; }
static int driven_kids(const ui_thread *t, ui_thread **out, int cap) {
    int n = 0;
    for (int i = 0; t && t->id > 0 && i < M.nthreads && n < cap; i++) if (sent_by(M.threads[i], t)) out[n++] = M.threads[i];
    return n;
}

#define CHAT_MIN_VIEW 160.0f   /* the conversation's least height under an open tray */

static void activity_bar(cui_ctx *ui, ui_thread *t) {
    const kit_palette *p = kit_pal();
    char label[160] = "", part[64];
    size_t at = 0;
    ui_thread *kids[SUB_LIST_ROWS];
    int nkids = driven_kids(t, kids, SUB_LIST_ROWS), kids_running = 0;
    for (int k = 0; k < nkids; k++) kids_running += ui_thread_busy(kids[k]);
    if (t->agents_running) TRF(part, sizeof part, chat_agents_running, TN("n", t->agents_running));
    else if (t->nagents) TRF(part, sizeof part, chat_agents_done, TN("n", t->nagents));
    else part[0] = 0;
    if (part[0]) at += (size_t)yb_snprintf(label + at, sizeof label - at, "%s", part);
    if (nkids) {   /* J19: the threads it drives */
        if (kids_running) TRF(part, sizeof part, chat_driven_running, TN("n", nkids), TN("r", kids_running));
        else TRF(part, sizeof part, chat_driven_count, TN("n", nkids));
        at += (size_t)yb_snprintf(label + at, sizeof label - at, "%s%s", at ? " \xc2\xb7 " : "", part);
    }
    if (t->nbg) {
        TRF(part, sizeof part, chat_background, TN("n", t->nbg));
        at += (size_t)yb_snprintf(label + at, sizeof label - at, "%s%s", at ? " \xc2\xb7 " : "", part);
    }
    int ended_shown = bg_ended_shown(t);
    if (ended_shown) {   /* the ones that just ended: said, then gone (no bar vanishing without a word) */
        TRF(part, sizeof part, chat_background_ended, TN("n", ended_shown));
        yb_snprintf(label + at, sizeof label - at, "%s%s", at ? " \xc2\xb7 " : "", part);
    }
    bool live = t->agents_running || t->nbg || kids_running;
    if (ended_shown) cui_request_wakeup(ui, 1.0f / 30);   /* (their fade, their going) */
    cui_column(ui, .width = CUI_FILL, .bg = kit_c(p->group_bg), .radius = 8, .pad = 2, .border = 1, .border_color = kit_over(p->group_bg, p->border)) {
        kit_tool_row hp;
        memset(&hp, 0, sizeof hp);
        yb_snprintf(hp.verb, sizeof hp.verb, "%s", label);
        hp.icon = t->nagents ? KIT_TK_AGENT : KIT_TK_EXECUTE;
        hp.mark = live ? 1 : 2;
        hp.chevron = true;
        hp.angle = t->tray_open ? 1.5707963f : 0;
        hp.hovered = kit_hovering(ui, "tray-head");
        if (kit_painted(ui, "tray-head", CUI_FILL, CUI_PX(KIT_TREE_ROW + 2), kit_tool_row_paint, &hp, sizeof hp).clicked) t->tray_open = !t->tray_open;
        if (live) cui_request_wakeup(ui, 1);   /* the times */
        agent_rows_built = agent_rows_waiting = bg_lines_built = driven_rows_built = bg_timed = bg_limited = bg_ended_built = 0;
        if (!t->tray_open) continue;
        /* its rows in a scroll area as tall as they are, at most a third of the pane, and never so tall the conversation gets
         * under CHAT_MIN_VIEW: its room is the conversation's and its own of last frame (their sum the composer does not
         * change, so this is no loop) less that */
        float most = (t->pane_h > 0 ? t->pane_h : 600) / 3;
        float room = t->view_h > 0 ? t->view_h + cui_scroll_get(ui, "tray-rows").view_h - CHAT_MIN_VIEW : most;
        if (room < most) most = room;
        if (most < 2 * KIT_TREE_ROW) most = 2 * KIT_TREE_ROW;   /* (two rows at least: it says what is there) */
        float had = cui_scroll_get(ui, "tray-rows").content_h;
        float est = (float)(t->nagents + nkids + t->nbg + ended_shown) * KIT_TREE_ROW;
        float tall = had > 0 ? had : est;
        cui_scroll(ui, .id = "tray-rows", .width = CUI_FILL, .height = CUI_PX(tall < most ? tall : most))
        cui_column(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT) {   /* (a level in from the head) */
        for (int k = 0; k < t->nagents; k++) {
            const ui_subagent *a = &t->agents[k];
            bool running = a->ended <= 0, waits = running && a->started <= 0;   /* (an errand whose turn has not come) */
            kit_tool_row rp;
            memset(&rp, 0, sizeof rp);
            const char *what = a->what ? a->what : "", *obj = title_object(what);
            yb_snprintf(rp.verb, sizeof rp.verb, "%s", obj ? obj : what);
            if (running && a->step && a->step[0]) {   /* what it is doing now, as its card's step says it */
                kit_tool_row sp;
                memset(&sp, 0, sizeof sp);
                step_phrase(a->step, strlen(a->step), true, &sp);
                yb_snprintf(rp.arg, sizeof rp.arg, "%s%s%s", sp.verb, sp.verb[0] && sp.arg[0] ? " " : "", sp.arg);
            } else if (!running) yb_snprintf(rp.arg, sizeof rp.arg, "%s", a->status == CUI_TASK_FAILED ? TR(chat_agent_failed) : TR(chat_agent_finished));
            char steps[48] = "", meta[96];
            if (a->steps) TRF(steps, sizeof steps, chat_agent_steps, TN("n", a->steps));
            if (waits) { yb_snprintf(meta, sizeof meta, "%s", TR(chat_own_look_waits)); agent_rows_waiting++; }
            else agent_meta(meta, sizeof meta, a->started > 0 ? (int)((running ? yb_now() : a->ended) - a->started) : -1, a->tokens);
            yb_snprintf(rp.meta, sizeof rp.meta, "%s%s%s", steps, steps[0] && meta[0] ? " \xc2\xb7 " : "", meta);
            rp.icon = KIT_TK_AGENT;
            rp.mark = waits ? 4 : running ? 1 : a->status == CUI_TASK_FAILED ? 3 : 2;
            rp.shimmer = running && !waits;
            rp.now = kit_anim_time(ui);
            cui_push_id_int(ui, a->thread ? -(int)a->thread : a->seq);   /* (errands have no row: each its conversation) */
            rp.hovered = kit_hovering(ui, "agent");
            if (kit_painted(ui, "agent", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked) {
                if (!a->thread) ui_chat_open_agent(t, a->seq);
                else if (model_thread(a->thread)) ui_chat_beside(t, a->thread);
            }
            if (rp.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, a->thread || model_sub_thread(t->id, a->seq) ? TR(chat_agent_open) : TR(chat_agent_jump), 0); }
            cui_pop_id(ui);
            agent_rows_built++;
            if (running) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1); }
        }
        for (int k = 0; k < nkids; k++) {   /* J19: each thread it drives, a click shows it in the panel */
            ui_thread *c = kids[k];
            bool running = ui_thread_busy(c);
            kit_tool_row rp;
            memset(&rp, 0, sizeof rp);
            yb_snprintf(rp.verb, sizeof rp.verb, "%s", c->title ? c->title : TR(common_thread));
            yb_snprintf(rp.arg, sizeof rp.arg, "%s", c->pending ? TR(threads_chip_approval) : running ? TR(chat_sub_running) : TR(chat_sub_idle));
            agent_meta(rp.meta, sizeof rp.meta, running && c->started > 0 ? (int)(yb_now() - c->started) : -1, c->used);   /* its time running, its context */
            if (c->used > 0) driven_tokens_shown = true;
            rp.icon = KIT_TK_AGENT;
            const ui_role *crole = c->role ? ui_role_find(c->role) : NULL;
            if (crole) ui_role_kit_avatar(crole, &rp.av);
            rp.mark = c->pending ? 1 : running ? 1 : c->status == TH_ERROR ? 3 : 2;
            rp.shimmer = running;
            rp.now = kit_anim_time(ui);
            cui_push_id_int(ui, 100000 + (int)c->id);
            rp.hovered = kit_hovering(ui, "driven");
            if (kit_painted(ui, "driven", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked) t->sub_view = c->id;
            if (rp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
            cui_pop_id(ui);
            driven_rows_built++;
            if (running) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1); }
        }
        for (const char *line = t->bg; line && *line;) {   /* the background tasks: "id \t kind \t what \t flags \t output file \t limit \t since" */
            const char *end = strchr(line, '\n');
            size_t n = end ? (size_t)(end - line) : strlen(line);
            const char *f[7];   /* its fields */
            size_t len[7];
            for (int k = 0; k < 7; k++) f[k] = bg_field(line, n, k, &len[k]);
            bool agent = f[1] && !strncmp(f[1], "agent", 5), stoppable = f[3] && len[3] && f[3][0] == 's', has_out = f[4] && len[4];
            char id[48];
            yb_snprintf(id, sizeof id, "%.*s", (int)(len[0] < sizeof id ? len[0] : sizeof id - 1), line);
            bool open = !strcmp(bg_open, id) && bg_open_thread == t->id;
            kit_tool_row rp;
            memset(&rp, 0, sizeof rp);
            yb_snprintf(rp.verb, sizeof rp.verb, "%s%.*s", agent ? TR(chat_background_agent) : "", f[2] ? (int)len[2] : 0, f[2] ? f[2] : "");
            rp.icon = agent ? KIT_TK_AGENT : KIT_TK_EXECUTE;
            rp.mark = 1;
            rp.shimmer = true;
            rp.now = kit_anim_time(ui);
            rp.chevron = true;   /* opens: its command whole, its output when it has one */
            double since = bg_num(f[6], len[6]) / 1000.0, limit = bg_num(f[5], len[5]);   /* the core's (R7): how long it has run */
            if (since > 0) {   /* "12m 3s", and its limit when the agent gave one: "12m 3s / 1h", warned near it */
                double ran = yb_now() > since ? yb_now() - since : 0;
                agent_meta(rp.meta, sizeof rp.meta, (int)ran, 0);
                bg_timed++;
                if (limit > 0) {
                    char lim[48], ran_s[96];
                    bg_limit_text(lim, sizeof lim, limit);
                    yb_snprintf(ran_s, sizeof ran_s, "%s", rp.meta);
                    yb_snprintf(rp.meta, sizeof rp.meta, "%s / %s", ran_s, lim);
                    rp.meta_warn = ran * 1000.0 >= limit * 0.9;
                    bg_limited++;
                }
            }
            cui_push_id_int(ui, 100000 + bg_lines_built++);
            float fold = kit_fold_progress(ui, "bg-fold", open);
            rp.angle = fold * 1.5707963f;
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                rp.hovered = kit_hovering(ui, "bg");
                if (kit_painted(ui, "bg", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked) {   /* F5: its command, its output */
                    if (open) bg_open[0] = 0;
                    else { yb_snprintf(bg_open, sizeof bg_open, "%s", id); bg_open_thread = t->id; }
                    open = !open;
                }
                if (rp.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, TR(chat_background_output), 0); }
                if (stoppable) {   /* stop: asked first (the square sits by the row that opens the output) */
                    if (kit_icon_button(ui, CUI_ICON_SQUARE, TR(chat_background_stop)) || !strcmp(bg_ask, id)) { cui_popover_open(ui, "bg-ask"); bg_ask[0] = 0; }
                    char cmd[200];
                    yb_snprintf(cmd, sizeof cmd, "%.*s", f[2] ? (int)(len[2] < sizeof cmd ? len[2] : sizeof cmd - 1) : 0, f[2] ? f[2] : "");
                    bg_asking = cui_popover_is_open(ui, "bg-ask");
                    if (kit_confirm(ui, "bg-ask", .title = TR(chat_background_stop_title), .description = cmd, .action = TR(chat_background_stop_confirm))) ui_cmd(CMD_BG_STOP, 0, t->id, id, NULL, 0, 0);
                }
            }
            bg_detail(ui, t, id, f[2], f[2] ? len[2] : 0, has_out, fold, open);
            cui_pop_id(ui);
            kit_wake_anim(ui, 0);   /* (their times: a frame a second, below) */
            line = end ? end + 1 : NULL;
        }
        double wall = yb_now();
        for (const char *line = t->bg_ended; line && *line;) {   /* just ended: "id \t kind \t what \t how \t since \t ended \t limit", how it ended, fading out */
            const char *end = strchr(line, '\n');
            size_t n = end ? (size_t)(end - line) : strlen(line);
            const char *f[7];
            size_t len[7];
            for (int k = 0; k < 7; k++) f[k] = bg_field(line, n, k, &len[k]);
            line = end ? end + 1 : NULL;
            double ended = bg_num(f[5], len[5]) / 1000.0, since = bg_num(f[4], len[4]) / 1000.0, left = YC_BG_LINGER_MS / 1000.0 - (wall - ended);
            if (!f[5] || left <= 0) continue;
            int how = (int)bg_num(f[3], len[3]);
            char took[96] = "", lim[48];
            if (since > 0 && ended > since) kit_duration_text(took, sizeof took, (int)(ended - since));
            kit_tool_row rp;
            memset(&rp, 0, sizeof rp);
            yb_snprintf(rp.verb, sizeof rp.verb, "%.*s", f[2] ? (int)len[2] : 0, f[2] ? f[2] : "");
            switch (how) {
            case YC_BG_END_DONE: TRF(rp.meta, sizeof rp.meta, chat_background_done, TS("t", took)); break;
            case YC_BG_END_FAILED: TRF(rp.meta, sizeof rp.meta, chat_background_failed, TS("t", took)); break;
            case YC_BG_END_TIMEOUT: bg_limit_text(lim, sizeof lim, bg_num(f[6], len[6])); TRF(rp.meta, sizeof rp.meta, chat_background_timeout, TS("t", lim)); break;
            case YC_BG_END_STOPPED: yb_snprintf(rp.meta, sizeof rp.meta, "%s", TR(chat_background_stopped)); break;
            case YC_BG_END_AGENT: yb_snprintf(rp.meta, sizeof rp.meta, "%s", TR(chat_background_agent_stopped)); break;
            case YC_BG_END_KILLED: TRF(rp.meta, sizeof rp.meta, chat_background_killed, TS("t", took)); break;
            case YC_BG_END_GONE: yb_snprintf(rp.meta, sizeof rp.meta, "%s", TR(chat_background_gone)); break;
            default: TRF(rp.meta, sizeof rp.meta, chat_background_left, TS("t", took)); break;
            }
            bool bad = how == YC_BG_END_FAILED || how == YC_BG_END_TIMEOUT || how == YC_BG_END_KILLED || how == YC_BG_END_GONE;
            rp.meta_warn = bad;
            rp.icon = KIT_TK_EXECUTE;
            rp.mark = bad ? 3 : 2;
            char id[48];   /* opens as a running one does, while it is shown: its command whole */
            yb_snprintf(id, sizeof id, "%.*s", f[0] ? (int)(len[0] < sizeof id ? len[0] : sizeof id - 1) : 0, f[0] ? f[0] : "");
            bool open = id[0] && !strcmp(bg_open, id) && bg_open_thread == t->id;
            rp.chevron = id[0] != 0;
            cui_push_id_int(ui, 200000 + bg_ended_built++);
            float fold = kit_fold_progress(ui, "bg-fold", open);
            rp.angle = fold * 1.5707963f;
            cui_box(ui, .width = CUI_FILL, .opacity = left < 1 ? (float)(left > 0.02 ? left : 0.02) : 1) {   /* the last second: fading */
                rp.hovered = rp.chevron && kit_hovering(ui, "bg-ended");
                if (kit_painted(ui, "bg-ended", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked && rp.chevron) {
                    if (open) bg_open[0] = 0;
                    else { yb_snprintf(bg_open, sizeof bg_open, "%s", id); bg_open_thread = t->id; }
                    open = !open;
                }
                if (rp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                bg_detail(ui, t, id, f[2], f[2] ? len[2] : 0, false, fold, open);
            }
            cui_pop_id(ui);
        }
        }   /* (the rows' scroll area) */
    }
}

static void ask_card(cui_ctx *ui, ui_thread *t, bool focused) {
    card_frames++;
    ui_ask_option o[UI_ASK_OPTIONS];
    int n = ui_ask_options(t, o, UI_ASK_OPTIONS);
    int allow = n && o[0].role == UI_ASK_ALLOW ? 0 : -1, reject = -1;
    for (int k = 0; k < n && reject < 0; k++) if (o[k].role == UI_ASK_REJECT) reject = k;
    double now = cui_time(ui), since = now - first_shown(t->id * 1000003 + t->ask_seq, now);
    const char *chosen = NULL;
    cui_push_id_int(ui, t->ask_seq);
    bool menu_open = cui_popover_is_open(ui, "ask-more-menu");   /* Esc closes it, it does not reject */
    kit_ask_card(ui, since) {
        /* what it is (research/ycode-对话页优化设计.html 7): the kind's icon and name; the agent's reason in
         * words; the command or the path it works on in a block of code */
        ask_view v;
        ask_view_of(t, &v);
        bool srv = ui_ask_is_srv(t);   /* plan 22: on a server (views/srvask.c) */
        const char *own = srv ? NULL : ui_own_ask_kind(t, &v.kind);   /* plan 25: one of ycode's tools (views/ownask.c) */
        if (srv) { v.kind = KIT_TK_EXECUTE; v.tool = NULL; }
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_painted(ui, "ask-kind", CUI_PX(16), CUI_PX(18), paint_ask_kind, &v.kind, sizeof v.kind);
            kit_text(ui, srv ? ui_srvask_kind(t) : own ? own : yc_tr(ask_kind_ids[v.kind]), .tone = KIT_TONE_MUTED, .fill = true, .nowrap = true);
            if (t->pending > 1) {
                char more[48];
                TRF(more, sizeof more, chat_asks_more, TN("n", t->pending - 1));
                kit_text(ui, more, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
        }
        if (srv) ui_srvask_head(ui, t);
        /* the reason and the command (or the diffs) in a scroll area as tall as they are, at most what leaves the card
         * ASK_CARD_SHARE of the pane: a long command scrolls in it, the kind and the buttons stay seen */
        kit_ask_body(ui, ui_ask_body_most(t), 10) {
            ui_tool_summary ts;   /* the reason: the agent's own; else its words for the command */
            bool summed = v.tool && ui_tool_sum(t, v.tool, &ts);
            if (srv) ui_srvask_body(ui, t);
            else if (own) ui_own_ask_body(ui, t);
            else if (v.reason[0]) kit_text(ui, v.reason, .fill = true);
            else if (summed && ts.about && *ts.about) kit_text(ui, ts.about, .fill = true);
            if (srv || own) {}
            else if (summed && ui_tool_ask_body(ui, t, v.tool)) {}   /* the command whole, or the diffs to allow */
            else if (v.object[0])
                kit_well(ui) {
                    kit_text(ui, v.object, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
                    if (v.args) kit_text(ui, v.args, .small = true, .mono = true, .fill = true, .anywhere = true);
                }
        }
        card_body = cui_get_rect(ui, cui_make_id(ui, "ask-body"));
        cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER) {
            if (reject >= 0 && wbutton_keys(ui, "ask-reject", o[reject].name, "Esc", false)) chosen = o[reject].id;
            if (allow >= 0 && wbutton_keys(ui, "ask-allow", o[allow].name, "\xe2\x86\xb5", true)) chosen = o[allow].id;
            bool offer_auto = !srv && !t->auto_approve && ui_auto_offered(t);   /* batch 15 AA: the composer (its mode menu) is not here now */
            if (n > (allow >= 0) + (reject >= 0) || offer_auto)
                kit_dropdown(ui, "ask-more", .icon = CUI_ICON_CHEVRON_DOWN, .tip = TR(threads_more_options), .placement = CUI_PLACE_TOP_END, .width = 240) {
                    for (int k = 0; k < n; k++) if (k != allow && k != reject && kit_menu_item(ui, o[k].name)) chosen = o[k].id;
                    if (offer_auto) {
                        if (n > (allow >= 0) + (reject >= 0)) kit_menu_separator(ui);
                        if (kit_menu_item(ui, TR(composer_auto_from_now))) ui_auto_click(t);   /* on (confirmed): this one answered too */
                    }
                }
        }
    }
    card_rect = cui_get_rect(ui, cui_make_id(ui, "ask-card"));
    cui_pop_id(ui);
    /* the keys, while the keyboard is nobody else's (no field, no editor, no menu has it) */
    if (focused && !chosen && !menu_open && !cui_wants_keyboard(ui)) {
        if (allow >= 0 && cui_key_pressed(ui, CUI_KEY_ENTER)) chosen = o[allow].id;
        else if (reject >= 0 && cui_key_pressed(ui, CUI_KEY_ESCAPE)) chosen = o[reject].id;
    }
    if (chosen) { ui_ask_answer(t, chosen); asks_answered++; }
}

/* the files sent with a message */
/* a sent message's files under it: a picture as a card (its thumbnail, decoded by the core: RK_ATTACHIMAGE at
 * THUMB_SIDE; its placeholder's name under it), a click shows it; another file as a badge */
#define CARD_SIDE 64.0f
#define CARD_LABEL 18.0f
#define CARD_THUMB 160   /* the thumbnail's longer side asked of the core, pixels (sharp at 2x) */
typedef struct { cui_texture tex; int w, h; bool hovered, loading; char label[48]; } card_paint;

static void paint_card(cui_ctx *ui, cui_rect r, void *user) {
    const card_paint *c = user;
    const kit_palette *p = kit_pal();
    cui_rect img = { r.x, r.y, CARD_SIDE, CARD_SIDE };
    cui_draw_rect(ui, img, CUI_CORNERS(8), kit_c(p->group_bg));
    if (c->tex && c->w > 0 && c->h > 0) {   /* cover: the middle square */
        float a = (float)c->w / (float)c->h;
        cui_rect uv = a > 1 ? (cui_rect){ (1 - 1 / a) / 2, 0, 1 / a, 1 } : (cui_rect){ 0, (1 - a) / 2, 1, a };
        cui_draw_image(ui, c->tex, img, uv, CUI_CORNERS(8), (cui_color){ 255, 255, 255, 255 });
    } else cui_draw_icon(ui, CUI_ICON_IMAGE, img, 18, kit_c(p->text_dim));
    cui_draw_rect_border(ui, img, CUI_CORNERS(8), (cui_color){ 0, 0, 0, 0 }, kit_c(c->hovered ? p->accent : p->border), c->hovered ? 1.5f : 1);
    float tw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, c->label, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + (CARD_SIDE - tw) / 2, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y + CARD_SIDE + 2, CARD_LABEL) },
                  kit_c(c->hovered ? p->text : p->text_muted), c->label, -1);
}

static void attachment_chips(cui_ctx *ui, const char *json) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END, .gap = 8, .wrap = true) {
        size_t i, n;
        yyjson_val *x;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
            const char *path = yyjson_is_str(x) ? yyjson_get_str(x) : yyjson_is_obj(x) ? yyjson_get_str(yyjson_obj_get(x, "path")) : NULL;
            const char *label = yyjson_is_obj(x) ? yyjson_get_str(yyjson_obj_get(x, "label")) : NULL;
            if (!path) continue;
            if (!label) { kit_badge(ui, yb_basename(path), CUI_ICON_FILE); continue; }
            card_paint c;
            memset(&c, 0, sizeof c);
            size_t ln = strlen(label);
            yb_snprintf(c.label, sizeof c.label, "%.*s", ln > 2 && label[0] == '[' ? (int)ln - 2 : (int)ln, ln > 2 && label[0] == '[' ? label + 1 : label);
            ui_picture pic = ui_picture_use(ui, 0, path, CARD_THUMB, YC_PRIO_VISIBLE);
            if (pic.state == UI_PIC_READY) { c.tex = pic.tex; c.w = pic.w; c.h = pic.h; }
            char id[24];
            yb_snprintf(id, sizeof id, "pic-%d", (int)i);
            c.hovered = kit_hovering(ui, id);
            cui_canvas_result r = kit_painted(ui, id, CUI_PX(CARD_SIDE), CUI_PX(CARD_SIDE + CARD_LABEL), paint_card, &c, sizeof c);
            if (c.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, yb_basename(path), UI_K_NONE); }
            if (r.clicked) ui_show_picture(path);
        }
    }
    yyjson_doc_free(d);
}

/* "2m 13s", "45s" */

/* the end of a turn, under its last item: how long it worked (the core's, on its message), a line after it,
 * left so it reads as the turn's close, not as the next turn's rule */
static void turn_end(cui_ctx *ui, int secs) {
    char took[48], w[64];
    kit_duration_text(took, sizeof took, secs);
    TRF(w, sizeof w, chat_turn_worked, TS("time", took));
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_top = 6) {
        kit_text(ui, w, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(kit_pal()->separator)) {}
    }
}

/* over each of the user's messages: a thin line (the settings page's separator) with the turn in its
 * middle, what that turn changed and going back to before it (design 6) */
static void turn_rule(cui_ctx *ui, ui_thread *t, int turn, bool current) {
    const kit_palette *p = kit_pal();
    bool busy = ui_thread_busy(t);
    bool done = turn <= t->turns && !(busy && current);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 4) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(p->separator)) {}
        char label[96];
        TRF(label, sizeof label, chat_turn, TN("n", turn));
        kit_text(ui, label, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        if (done) {
            kit_text(ui, "\xc2\xb7", .small = true, .tone = KIT_TONE_DIM);
            if (kit_button_ex(ui, "Changes", TR(common_changes), KIT_BUTTON_GHOST, true, TR(chat_turn_changes_tip))) {
                ui_show_changes(t, turn);
                ui_tab_open_diff(t->id, t->root);
            }
        }
        int rk = busy ? 0 : ui_revert_kind(t, turn - 1);
        if (rk) {   /* G28: the agent rewinding itself, or a new session that gets the conversation up to here */
            kit_text(ui, "\xc2\xb7", .small = true, .tone = KIT_TONE_DIM);
            if (kit_button_ex(ui, "back-here", rk == YC_REVERT_FRESH ? TR(chat_back_fresh) : TR(chat_back), KIT_BUTTON_GHOST, true,
                              rk == YC_REVERT_FRESH ? TR(chat_back_fresh_tip) : TR(chat_back_tip)))
                ui_confirm_revert(t, turn - 1);
        }
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(p->separator)) {}
    }
}

/* the user's message: the settings page's group (group_bg, radius 8, 12 in), on the right, at most 80 % wide */
/* A message that starts with quotes (composer.c's: a header line ending in a colon, then "> " lines; a blank line
 * after each) shows each quote folded to a row: its header and first words; a click opens them all (in 160 ms).
 * quoted_len: the bytes of those quotes (0 none); *first, *nfirst: the first one's header line */
static size_t quoted_len(const char *text) {
    const char *p = text;
    size_t end = 0;
    for (;;) {
        size_t hn = strcspn(p, "\n");
        bool colon = hn >= 1 && hn < 160 && (p[hn - 1] == ':' || (hn >= 3 && !memcmp(p + hn - 3, "\xef\xbc\x9a", 3)));
        if (!colon || p[hn] != '\n' || strncmp(p + hn + 1, "> ", 2)) break;
        const char *q = p + hn + 1;
        while (!strncmp(q, "> ", 2)) { q += strcspn(q, "\n"); if (*q == '\n') q++; }
        if (*q == '\n') q++;   /* the blank line after it */
        end = (size_t)(q - text);
        p = q;
    }
    return end;
}

size_t ui_chat_test_quoted_len(const char *text) { return quoted_len(text); }   /* self test */

#define QUOTE_OPEN_MAX 32   /* quotes shown whole; past it the oldest folds */
static int64_t quote_open[QUOTE_OPEN_MAX];
static int nquote_open;
#define QUOTE_PEEK 2        /* a quote's lines shown before "Show all" */

/* the reply of a turn (the first item after its message): where a sent quote's "go to it" goes */
static int turn_reply_seq(const ui_thread *t, int turn) {
    int n = 0;
    for (int i = 0; i < t->nitems; i++)
        if (t->items[i].kind == IT_USER && ++n == turn) return i + 1 < t->nitems ? t->items[i + 1].seq : t->items[i].seq;
    return 0;
}

/* one quote of a sent message: a rail, its header (the turn), its first lines (all of them once opened), and a button to the
 * reply it quotes. q: its text (header line, "> " lines) and len; k: which of the message's */
static void quote_card(cui_ctx *ui, ui_thread *t, const ui_item *it, const char *q, size_t len, int k) {
    const kit_palette *p = kit_pal();
    size_t hn = strcspn(q, "\n");
    char head[160];
    size_t hl = hn;
    if (hl >= 3 && !memcmp(q + hl - 3, "\xef\xbc\x9a", 3)) hl -= 3;   /* its colon off */
    else if (hl && q[hl - 1] == ':') hl--;
    yb_snprintf(head, sizeof head, "%.*s", (int)(hl < sizeof head ? hl : sizeof head - 1), q);
    int turn = 0;
    for (const char *c = q; c < q + hn && !turn; c++) if (*c >= '0' && *c <= '9') turn = atoi(c);
    /* its lines, "> " taken off; the first QUOTE_PEEK unless open */
    int64_t key = (((int64_t)t->id << 20) ^ it->seq) * 16 + k;
    int o = 0;
    while (o < nquote_open && quote_open[o] != key) o++;
    bool open = o < nquote_open;
    char *peek = cui_frame_alloc(ui, len + 1), *rest = cui_frame_alloc(ui, len + 1), *w = peek, *v = rest;
    int lines = 0;
    for (const char *c = q + hn + 1; c < q + len;) {
        size_t n = strcspn(c, "\n");
        if (c + n > q + len) n = (size_t)(q + len - c);
        if (n >= 2 && !strncmp(c, "> ", 2)) {
            if (++lines <= QUOTE_PEEK) { if (w > peek) *w++ = '\n'; memcpy(w, c + 2, n - 2); w += n - 2; }
            else { if (v > rest) *v++ = '\n'; memcpy(v, c + 2, n - 2); v += n - 2; }
        }
        c += n + 1;
    }
    *w = 0;
    *v = 0;
    cui_push_id_int(ui, k);
    cui_row(ui, .width = CUI_FILL, .gap = 10) {
        cui_box(ui, .width = CUI_PX(3), .height = CUI_FILL, .radius = 2, .bg = kit_c(kit_alpha(p->accent, 0.55f))) {}
        cui_column(ui, .width = CUI_FILL, .gap = 2) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
                kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .fill = true);
                int to = turn ? turn_reply_seq(t, turn) : 0;
                if (to && kit_icon_button(ui, CUI_ICON_ARROW_UP_RIGHT, TR(chat_quote_jump))) { t->reveal_seq = to; t->reveal_frames = 4; }
            }
            kit_text(ui, peek, .tone = KIT_TONE_MUTED, .fill = true);
            if (lines > QUOTE_PEEK) {   /* the rest, opened and closed in 160 ms */
                float fold = kit_fold_progress(ui, "rest-fold", open);
                cui_rect was = cui_get_rect(ui, cui_make_id(ui, "rest"));
                if (kit_fold_begin(ui, fold, open, was.h > 0 ? was.h : 20.0f * (float)(lines - QUOTE_PEEK))) {
                    cui_box(ui, .id = "rest", .width = CUI_FILL) { kit_text(ui, rest, .tone = KIT_TONE_MUTED, .fill = true); }
                    kit_fold_end(ui);
                }
            }
            if (lines > QUOTE_PEEK && kit_link(ui, "more", open ? TR(chat_quote_less) : TR(chat_quote_more))) {
                if (open) { memmove(&quote_open[o], &quote_open[o + 1], sizeof quote_open[0] * (size_t)(nquote_open - o - 1)); nquote_open--; }
                else { if (nquote_open == QUOTE_OPEN_MAX) { memmove(&quote_open[0], &quote_open[1], sizeof quote_open[0] * (QUOTE_OPEN_MAX - 1)); nquote_open--; } quote_open[nquote_open++] = key; }
            }
        }
    }
    cui_pop_id(ui);
}

/* where a URL at c (from the text's start) ends, c when none starts there: what CUI's Markdown makes a link of */
static const char *url_end(const char *text, const char *c) {
    if (strncmp(c, "http://", 7) && strncmp(c, "https://", 8)) return c;
    if (c > text && isalnum((unsigned char)c[-1])) return c;
    const char *e = c + (c[4] == 's' ? 8 : 7), *from = e;
    while ((unsigned char)*e > ' ' && (unsigned char)*e < 0x7f && *e != '<') e++;
    while (e > from && strchr("?!.,:*_~'\";)]}", e[-1])) e--;
    return e > from ? e : c;
}

/* A message's text with its pictures' placeholders ("[Image 1]", the files JSON's labels) or URLs in it: drawn as markdown,
 * the person's text escaped (every ASCII mark, a hard break at each line end, leading spaces kept), each placeholder a thumbnail in the
 * line (cui_markdown's inline_image) and its name in a tint */
#define TOKENS_MAX 16   /* a message's pictures looked for in its text (ATTACH_MAX) */
typedef struct { const char *path[TOKENS_MAX]; int n; } msg_pics;

static bool msg_picture(cui_ctx *ui, void *user, const char *src, int slen, cui_md_picture *out) {
    const msg_pics *mp = user;
    if (slen < 8 || strncmp(src, "yc-pic:", 7)) return false;
    int i = atoi(src + 7);
    if (i < 0 || i >= mp->n) return false;
    ui_picture pic = ui_picture_use(ui, 0, mp->path[i], CARD_THUMB, YC_PRIO_VISIBLE);
    if (pic.state != UI_PIC_READY || pic.w <= 0 || pic.h <= 0) return false;
    float a = (float)pic.w / (float)pic.h;   /* the line's height (cui_markdown fits it), its shape kept, at most 48 wide */
    out->tex = pic.tex;
    out->h = 18;
    out->w = 18 * a;
    if (out->w > 48) { out->w = 48; out->h = 48 / a; }
    return true;
}

static bool user_text_rich(cui_ctx *ui, const char *text, const char *files_json) {
    bool pics = files_json && strstr(files_json, "\"label\""), urls = strstr(text, "http://") || strstr(text, "https://");
    if (!pics && !urls) return false;
    const char *label[TOKENS_MAX];
    msg_pics mp = { .n = 0 };
    yyjson_doc *d = pics ? yyjson_read(files_json, strlen(files_json), 0) : NULL;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        const char *l = yyjson_is_obj(x) ? yyjson_get_str(yyjson_obj_get(x, "label")) : NULL, *pa = yyjson_is_obj(x) ? yyjson_get_str(yyjson_obj_get(x, "path")) : NULL;
        if (l && pa && *l && mp.n < TOKENS_MAX && strstr(text, l)) { label[mp.n] = cui_frame_strdup(ui, l); mp.path[mp.n++] = cui_frame_strdup(ui, pa); }
    }
    yyjson_doc_free(d);
    if (!mp.n && !urls) return false;
    size_t len = strlen(text);
    char *md = cui_frame_alloc(ui, len * 3 + (size_t)mp.n * 80 + 1), *w = md;
    bool line_start = true;
    for (const char *c = text; *c;) {
        int hit = -1;
        for (int k = 0; k < mp.n && hit < 0; k++) if (!strncmp(c, label[k], strlen(label[k]))) hit = k;
        if (hit >= 0) {   /* the thumbnail, then its name as code (a tint) */
            size_t ll = strlen(label[hit]);
            const char *nm = label[hit][0] == '[' && ll > 2 ? label[hit] + 1 : label[hit];
            int nl = label[hit][0] == '[' && ll > 2 ? (int)ll - 2 : (int)ll;
            w += yb_snprintf(w, 80, "![\xe2\x96\xa2](yc-pic:%d)`%.*s`", hit, (int)yb_utf8_cut(nm, (size_t)nl, 60), nm);   /* (alt "▢": what shows while it loads) */
            c += ll;
            line_start = false;
            continue;
        }
        unsigned char ch = (unsigned char)*c;
        if (ch == '\n') {
            if (c[1] == '\n' || c[1] == 0) *w++ = '\n';   /* a blank line (a paragraph's end) or the end: as it is */
            else { *w++ = '\\'; *w++ = '\n'; }             /* a line's end: a hard break */
            line_start = true;
            c++;
            continue;
        }
        if (line_start && ch == ' ') { memcpy(w, "\xc2\xa0", 2); w += 2; c++; continue; }   /* indentation kept, not code */
        line_start = false;
        const char *ue = ch == 'h' ? url_end(text, c) : c;
        if (ue > c) { memcpy(w, c, (size_t)(ue - c)); w += ue - c; c = ue; continue; }   /* a URL: as it is, a link */
        if (ch < 0x80 && ch > ' ' && strchr("\\`*_{}[]()#+-.!|<>~&", ch)) *w++ = '\\';
        *w++ = *c++;
    }
    *w = 0;
    cui_markdown_result r = cui_markdown(ui, "text", md, .size = KIT_FONT, .color = kit_c(kit_pal()->text), .fit_content = true, .inline_image = msg_picture, .inline_image_user = &mp);
    if (r.link) ui_open_url(r.link);
    return true;
}

/* what ycode brings to a bot (an automation's run, a channel's message, an answer to what it asked) begins with a line for its
 * agent (proto/evhead.h): here a small one over the words, in the person's language; the words' start, or text as it is */
static const char *event_head(cui_ctx *ui, const char *text) {
    yc_evhead h;
    int kind = *text == '[' ? yc_evhead_read(text, strlen(text), &h) : YC_HEAD_NONE;
    if (!kind) return text;
    char line[320], what[200], when[16] = "";
    yb_snprintf(what, sizeof what, "%.*s", (int)yb_utf8_cut(h.what, h.nwhat, 160), h.what);
    if (h.nwhen >= 16) yb_snprintf(when, sizeof when, "%.5s %.5s", h.when + 5, h.when + 11);   /* "12-24 09:00" of "2026-12-24T09:00+0800" */
    const char *icon = kind == YC_HEAD_SCHEDULE ? CUI_ICON_CLOCK : kind == YC_HEAD_CHANNEL ? CUI_ICON_MESSAGE_SQUARE : kind == YC_HEAD_ANSWER ? CUI_ICON_CIRCLE_CHECK : CUI_ICON_INFO;
    if (kind == YC_HEAD_FIRST) yb_snprintf(line, sizeof line, "%s", TR(bothead_first));
    else if (kind == YC_HEAD_ANSWER) TRF(line, sizeof line, bothead_answer, TS("question", what));
    else if (kind == YC_HEAD_CHANNEL && h.nwho) yb_snprintf(line, sizeof line, "%s \xc2\xb7 %.*s", what, (int)yb_utf8_cut(h.who, h.nwho, 80), h.who);
    else yb_snprintf(line, sizeof line, "%s", what);
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END, .gap = 6, .align = CUI_ALIGN_CENTER, .pad_bottom = 4) {
        kit_text(ui, icon, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        cui_box(ui, .max_width = UI_CONTENT_WIDTH * 0.6f) { kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
        if (*when) kit_text(ui, when, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    }
    return text + h.body;
}

static void user_message(cui_ctx *ui, ui_thread *t, const ui_item *it, const char *text) {
    const kit_palette *p = kit_pal();
    if (ui_bot_page_bot(t)) { text = event_head(ui, text); if (!*text) return; }
    size_t ql = quoted_len(text);
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END) {
        cui_box(ui, .bg = kit_c(p->group_bg), .radius = 8, .pad = 12, .gap = 10, .max_width = UI_CONTENT_WIDTH * 0.8f) {
            /* its quotes: each from a header line to the blank line after its "> " lines */
            int k = 0;
            for (const char *q = text; q < text + ql && k < 8; k++) {
                const char *e = q + strcspn(q, "\n");
                if (*e) e++;
                while (e < text + ql && !strncmp(e, "> ", 2)) { e += strcspn(e, "\n"); if (*e) e++; }
                if (e < text + ql && *e == '\n') e++;
                quote_card(ui, t, it, q, (size_t)(e - q), k);
                q = e;
            }
            const char *rest = text + ql;
            if (!user_text_rich(ui, rest, it->input)) kit_text(ui, rest);
        }
    }
}

/* a message steered into a running turn: the person's, smaller, "Steered in" over it (or queued, too late); another conversation's as its card is */
static void steer_item(cui_ctx *ui, ui_thread *t, const ui_item *it) {
    const kit_palette *p = kit_pal();
    const bool card = ui_msgcard_is(it);
    cui_column(ui, .width = CUI_FILL, .align = card ? CUI_ALIGN_START : CUI_ALIGN_END, .gap = 3) {
        const bool news = card && it->resolved;   /* (a report of ycode's own, a background task's end: nobody put it in, and its card says what it is) */
        if (!news || it->status == CUI_TASK_SKIPPED) kit_text(ui, it->status == CUI_TASK_SKIPPED ? TR(chat_steer_queued) : TR(chat_steered), .small = true, .tone = KIT_TONE_DIM);
        if (card) ui_msgcard_item(ui, t, it);
        else cui_box(ui, .bg = kit_c(p->group_bg), .radius = 8, .pad_x = 12, .pad_y = 8, .max_width = UI_CONTENT_WIDTH * 0.8f) {
            kit_text(ui, it->text.p ? it->text.p : "", .tone = KIT_TONE_MUTED);
        }
    }
}

/* The messages waiting for the running turn to end (EV_QUEUE), after the conversation: each the person's,
 * outlined, with edit (back into the composer), remove and send now (steered in when the agent can); one from another
 * thread as a line of who it is from and how it ended (msgcard.c); held, a line saying why and "Go on". */
static int queued_built;   /* self test */
int ui_chat_test_queued(void) { return queued_built; }

static void queued_messages(cui_ctx *ui, ui_thread *t) {
    const kit_palette *p = kit_pal();
    queued_built = 0;
    if (!t->nqueue || t->id <= 0) return;
    cui_column(ui, .width = CUI_FILL, .gap = 8, .pad_top = ITEM_GAP) {
        if (t->queue_held)
            cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END) {
                kit_text(ui, TR(chat_queue_held), .small = true, .tone = KIT_TONE_WARNING);
                if (kit_button(ui, "queue-resume", TR(chat_queue_resume), KIT_BUTTON_TINTED, true)) ui_cmd(CMD_QUEUE, 0, t->id, NULL, NULL, YC_QUEUE_RESUME, 0);
            }
        for (int i = 0; i < t->nqueue; i++) {
            const struct ui_queued *q = &t->queue[i];
            cui_push_id_int(ui, q->id);
            if (q->ncards) {   /* from another thread (a report, a question): who and how it ended, not the words made for the agent */
                switch (ui_msgcard_queued(ui, t, q->cards, q->ncards)) {
                case YC_QUEUE_REMOVE: ui_cmd(CMD_QUEUE, 0, t->id, NULL, NULL, YC_QUEUE_REMOVE, q->id); break;
                case YC_QUEUE_SEND_NOW: ui_cmd(CMD_QUEUE, 0, t->id, NULL, NULL, YC_QUEUE_SEND_NOW, q->id); break;
                default: break;
                }
                cui_pop_id(ui);
                queued_built++;
                continue;
            }
            cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_END, .gap = 3) {
                cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
                    kit_text(ui, TR(chat_queued), .small = true, .tone = KIT_TONE_DIM);
                    if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(chat_queue_edit))) {   /* (J53: a driven thread's queue the person's too) */   /* back into the composer (when it is empty), out of the queue */
                        if (!ui_draft(t)[0]) yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s", q->text);
                        t->want_focus = true;
                        ui_cmd(CMD_QUEUE, 0, t->id, NULL, NULL, YC_QUEUE_REMOVE, q->id);
                    }
                    if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(chat_queue_remove))) ui_cmd(CMD_QUEUE, 0, t->id, NULL, NULL, YC_QUEUE_REMOVE, q->id);
                    if (kit_icon_button(ui, CUI_ICON_ARROW_UP, TR(chat_queue_send_now))) ui_cmd(CMD_QUEUE, 0, t->id, NULL, NULL, YC_QUEUE_SEND_NOW, q->id);
                }
                cui_box(ui, .radius = 8, .pad_x = 12, .pad_y = 8, .border = 1, .border_color = kit_c(p->border), .max_width = UI_CONTENT_WIDTH * 0.8f) {
                    kit_text(ui, q->text, .tone = KIT_TONE_MUTED);
                }
            }
            cui_pop_id(ui);
            queued_built++;
        }
    }
}

/* it did not stop when asked: say so, over the composer, with the force stop */
/* ---- quoting a reply (t3code's "cite in composer"): text selected in the conversation, a small "Quote"
 * floats under the selection's end once the drag is over and puts it in the composer as a chip (composer.c's quotes:
 * the turn it is from and its first words; sent before the message as "> " lines under a header). A press
 * on the button clears the selection (CUI clears it on a press outside the selectable, and the popover is
 * outside), so the text is kept here, and the button stays while the pointer is on it or the press goes on. */
#define QUOTE_MAX 4000   /* the selection quoted, cut there (at a character) */
/* the selection kept: YC_SELTR_IN and a byte more, so a translation of it knows it was cut (a quote takes QUOTE_MAX of it) */
#define QUOTE_KEEP (YC_SELTR_IN + 1)
static char quote_text[QUOTE_KEEP + 1];
static bool quote_down;   /* the pointer was down last frame with a quote kept */
static cui_rect quote_at; /* where the selection ended when it was last seen (window coordinates) */
static cui_selection_where quote_where;   /* the whole of it then: where it starts names its source */

/* where the items built last frame were on screen (items() reads them each frame): a quote's source by its place */
#define SHOWN_MAX 256   /* items kept; past it the rest are not looked at (a source not found: no jump, turn 1) */
typedef struct { int64_t thread; int seq, turn; float y, h; } shown_item;
static shown_item laid_out[SHOWN_MAX];
static int nlaid_out;
/* self test: where an item was laid out last frame (screen y and height), false when it was not */
bool ui_chat_test_item_y(int64_t thread, int seq, float *y, float *h) {
    for (int k = 0; k < nlaid_out; k++)
        if (laid_out[k].thread == thread && laid_out[k].seq == seq) { *y = laid_out[k].y; *h = laid_out[k].h; return true; }
    return false;
}

static bool item_at(ui_thread *t, float y, int *seq, int *turn) {
    for (int k = 0; k < nlaid_out; k++)
        if (laid_out[k].thread == t->id && y >= laid_out[k].y && y < laid_out[k].y + laid_out[k].h + ITEM_GAP) { *seq = laid_out[k].seq; *turn = laid_out[k].turn; return true; }
    return false;
}

/* the selection quoted: a chip in the composer, its source the item the selection starts in */
static void quote_into(cui_ctx *ui, ui_thread *t, const char *sel, const cui_selection_where *w, cui_rect view) {
    int seq = 0, turn = 1;
    (void)view;
    if (w) item_at(t, w->first.y + w->first.h * 0.5f, &seq, &turn);
    size_t n = strlen(sel);
    char *cut = yb_strndup(sel, n > QUOTE_MAX ? yb_utf8_cut(sel, n, QUOTE_MAX) : n);
    ui_composer_add_quote(t, cut, seq, turn);
    free(cut);
}

void ui_chat_test_quote(ui_thread *t, const char *sel) { ui_composer_add_quote(t, sel, 0, 1); }   /* self test: as the button */

static cui_rect quote_test_text, quote_btn;   /* last frame's text in view (self test) and the button (w 0: none) */
const char *ui_chat_test_selection(void) { return quote_text; }   /* self test: the selection as last kept */
bool ui_chat_test_quote_rects(cui_rect *text, cui_rect *button) { *text = quote_test_text; *button = quote_btn; return quote_btn.w > 0; }

/* view: the conversation's scroll area (window coordinates); the button only while the selection's end is in it */
static void quote_bar(cui_ctx *ui, ui_thread *t, cui_rect view) {
    const char *sel = cui_selectable_text(ui, "chat-text");
    cui_rect tr = cui_get_rect(ui, cui_make_id(ui, "chat-text"));
    float ty0 = tr.y > view.y ? tr.y : view.y, ty1 = tr.y + tr.h < view.y + view.h ? tr.y + tr.h : view.y + view.h;
    quote_test_text = (cui_rect){ tr.x, ty0, tr.w, ty1 > ty0 ? ty1 - ty0 : 0 };
    cui_vec2 m = cui_mouse_pos(ui);
    bool on_btn = quote_btn.w > 0 && m.x >= quote_btn.x && m.x < quote_btn.x + quote_btn.w && m.y >= quote_btn.y && m.y < quote_btn.y + quote_btn.h;
    quote_btn.w = 0;
    cui_selection_where w;
    bool where = cui_selectable_where(ui, "chat-text", &w);
    if (sel && *sel) {
        size_t n = strlen(sel);
        if (n > QUOTE_KEEP) n = yb_utf8_cut(sel, n, QUOTE_KEEP);
        if (n != strlen(quote_text) || memcmp(quote_text, sel, n)) { memcpy(quote_text, sel, n); quote_text[n] = 0; }
        if (where) { quote_at = (cui_rect){ w.last.x + w.last.w - 0.5f, w.last.y, 1, w.last.h }; quote_where = w; }
    } else if (!quote_down && !on_btn) quote_text[0] = 0;   /* the press on the button cleared the selection */
    quote_down = quote_text[0] && cui_mouse_down(ui, CUI_MOUSE_LEFT);
    float mid = quote_at.y + quote_at.h * 0.5f;
    bool show = quote_text[0] && !(where && w.dragging) && mid >= view.y && mid <= view.y + view.h;
    if (show) cui_popover_open(ui, "quote-pop"); else cui_popover_close(ui, "quote-pop");
    bool translate = show && ui_key(ui, UI_K_TRANSLATE_SEL);   /* translation-select.md SL1 */
    kit_popover(ui, "quote-pop", .anchor = quote_at, .placement = CUI_PLACE_BOTTOM, .pad = 4, .keep_open = true) {
        cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
            bool hit = kit_button(ui, "quote", TR(chat_quote), KIT_BUTTON_GHOST, true);
            if (show) quote_btn = cui_last_rect(ui);
            if (hit && quote_text[0]) {
                quote_into(ui, t, quote_text, &quote_where, view);
                quote_text[0] = 0; quote_down = false;
                cui_popover_close(ui, "quote-pop");
            }
            bool tr = kit_button(ui, "quote-tr", TR(chat_translate), KIT_BUTTON_GHOST, true);
            if (show) {   /* (the press clears the selection: the text kept while the pointer is on either button) */
                cui_rect b = cui_last_rect(ui);
                quote_btn.w = b.x + b.w - quote_btn.x;
            }
            translate |= tr;
        }
    }
    if (translate && quote_text[0]) {
        ui_seltr_open(ui, quote_text, strlen(quote_text), quote_at);
        quote_text[0] = 0; quote_down = false;
        cui_popover_close(ui, "quote-pop");
    }
}

/* J15, J18, J53: a thread sent out: who drives it ("it hears what you say too": the composer under it), to it, and "take over"
 * (its own again); taken over: "give it back" */
static void driven_bar(cui_ctx *ui, ui_thread *t, bool beside) {   /* beside: in its driver's side panel (no "open it") */
    ui_thread *by = model_thread(t->driven);
    char line[300];
    if (beside) TRF(line, sizeof line, chat_driven_by, TS("name", by && by->title ? by->title : "?"));
    else TRF(line, sizeof line, chat_driven_by_talk, TS("name", by && by->title ? by->title : "?"));
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 12, .pad_y = 8, .radius = 8, .bg = kit_c(kit_pal()->hover)) {
        kit_text(ui, line, .tone = KIT_TONE_MUTED, .fill = true);
        if (by && !beside && kit_button(ui, "to-driver", TR(chat_driven_open), KIT_BUTTON_GHOST, true)) ui_own_go(by->id, "thread", t->id);   /* (to its card there) */
        if (kit_button(ui, "take-over", TR(chat_take_over), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_TAKEOVER, 0, t->id, NULL, NULL, 0, 0);
    }
}

static void taken_bar(cui_ctx *ui, ui_thread *t) {   /* J53: taken over: give it back to the thread that drove it */
    ui_thread *by = model_thread(t->taken_from);
    if (!by) return;
    char line[300];
    TRF(line, sizeof line, chat_taken_from, TS("name", by->title ? by->title : "?"));
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 12, .pad_y = 6, .radius = 8, .bg = kit_c(kit_pal()->hover)) {
        kit_text(ui, line, .tone = KIT_TONE_MUTED, .fill = true);
        if (kit_button(ui, "give-back", TR(chat_give_back), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_HANDBACK, 0, t->id, NULL, NULL, 0, 0);
    }
}

static void unresponsive_bar(cui_ctx *ui, ui_thread *t) {
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 12, .pad_y = 6, .radius = 8, .bg = kit_c(kit_alpha(kit_pal()->error, 0.10f))) {
        kit_text(ui, TR(chat_unresponsive), .tone = KIT_TONE_ERROR, .fill = true);
        if (kit_button(ui, "force-stop", TR(chat_force_stop), KIT_BUTTON_DANGER, true)) ui_cmd(CMD_FORCE_STOP, 0, t->id, NULL, NULL, 0, 0);
    }
}

/* its worktree being made (the first message waits for it): cancel; or it could not be: why, try again, or run in
 * the project's folder instead (never done without asking, docs/design/worktree/model-create.md) */
static void worktree_bar(cui_ctx *ui, ui_thread *t) {
    if (t->wt_state == YC_WT_SETUP_FAILED) {   /* step 6: made, its setup failed: its output's end, again or go on without */
        const kit_palette *sp = kit_pal();
        cui_column(ui, .width = CUI_FILL, .gap = 6, .pad_x = 12, .pad_y = 8, .radius = 8, .bg = kit_c(kit_alpha(sp->error, 0.08f))) {
            kit_text(ui, TR(chat_worktree_setup_failed), .tone = KIT_TONE_ERROR, .fill = true);
            if (t->wt_error && *t->wt_error) {
                cui_scroll_info si = cui_scroll_get(ui, "setup-out");
                float h = si.content_h <= 0 ? 20 : si.content_h < 140 ? si.content_h : 140;   /* as high as its text, at most 140 */
                cui_scroll(ui, .id = "setup-out", .width = CUI_FILL, .height = CUI_PX(h)) {
                    cui_selectable(ui, "setup-sel") { kit_text(ui, t->wt_error, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true); }
                }
                if (si.content_h > h) cui_scroll_jump(ui, "setup-out", si.content_h - h);   /* its end: where it failed */
            }
            cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END) {
                if (kit_button(ui, "wt-setup-skip", TR(chat_worktree_setup_skip), KIT_BUTTON_GHOST, true)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_SETUP_SKIP, 0);
                if (kit_button(ui, "wt-setup-again", TR(chat_worktree_setup_again), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_SETUP_AGAIN, 0);
            }
        }
        return;
    }
    bool failed = t->wt_state == YC_WT_FAILED || t->wt_state == YC_WT_MISSING;
    bool missing = t->wt_state == YC_WT_MISSING;   /* its folder went: made again, never by itself (a queued message) */
    const kit_palette *p = kit_pal();
    cui_column(ui, .width = CUI_FILL, .gap = 6, .pad_x = 12, .pad_y = 8, .radius = 8,
               .bg = kit_c(kit_alpha(failed ? p->error : p->accent, 0.08f))) {
        if (!failed) {
            cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
                char line[200];
                TRF(line, sizeof line, chat_worktree_making, TS("branch", t->branch ? t->branch : ""));
                kit_text(ui, line, .tone = KIT_TONE_MUTED, .fill = true);
                if (kit_button(ui, "wt-cancel", TR(chat_worktree_cancel), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_CANCEL, 0, t->id, NULL, NULL, 0, 0);
            }
        } else {
            kit_text(ui, missing ? TR(chat_worktree_missing) : TR(chat_worktree_failed), .tone = KIT_TONE_ERROR, .fill = true);
            if (t->wt_error && *t->wt_error) {   /* git's own words (the core's own reason in this language) */
                char buf[480];
                const char *why = yc_tr_core(t->wt_error, buf, sizeof buf);
                char cut[480];
                yb_snprintf(cut, sizeof cut, "%s", why);
                kit_text(ui, cut, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true);
            }
            cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END) {
                if (missing) {
                    if (kit_button(ui, "wt-recreate", TR(chat_worktree_recreate), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_RECREATE, 0);
                } else if (kit_button(ui, "wt-retry", TR(chat_worktree_retry), KIT_BUTTON_NEUTRAL, true)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_RETRY, 0);
                if (kit_button(ui, "wt-here", TR(chat_worktree_in_project), KIT_BUTTON_NEUTRAL, true))
                    ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_IN_PROJECT, 0);
            }
        }
    }
}

/* under an error that was a usage limit, or a lost connection: when it goes on by itself (msg.h), and "Don't" */
static void limit_line(cui_ctx *ui, ui_thread *t, const ui_item *it) {
    const char *at = it->input ? strstr(it->input, "\"continue_at\":") : NULL;
    long long when = at ? atoll(at + 14) : 0;
    if (when <= 0) return;
    time_t tt = (time_t)when;
    struct tm lt;
    char hm[16];
#ifdef _WIN32
    localtime_s(&lt, &tt);
#else
    localtime_r(&tt, &lt);
#endif
    strftime(hm, sizeof hm, "%H:%M", &lt);
    char line[160];
    if (strstr(at, "\"net\":true")) TRF(line, sizeof line, chat_net_continue, TS("time", hm));
    else TRF(line, sizeof line, chat_limit_continue, TS("time", hm));
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_left = 4) {
        kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED);
        if (kit_link(ui, "limit-cancel", TR(chat_limit_cancel))) ui_cmd(CMD_NO_AUTO_CONTINUE, 0, t->id, NULL, NULL, 0, 0);
    }
}

/* The agent compacted its context (msg.h IT_COMPACT): a rule like a turn's, "Context compacted · asked for ·
 * 43K → 9.8K tokens" in its middle; while it compacts, the words shimmer. */
static void compact_item(cui_ctx *ui, const ui_item *it) {
    const kit_palette *p = kit_pal();
    char trigger[16] = "auto";
    int before = 0, after = 0;
    if (it->text.p) sscanf(it->text.p, "%15[^\t]\t%d\t%d", trigger, &before, &after);
    bool running = it->status == CUI_TASK_RUNNING || it->status == CUI_TASK_PENDING;
    char label[192];
    if (!running) {
        char how[64] = "", toks[96] = "", b[24], a[24];
        yb_snprintf(how, sizeof how, "%s", !strcmp(trigger, "manual") ? TR(chat_compact_manual) : TR(chat_compact_auto));
        if (before > 0 && after > 0) {
            kit_count_text(b, sizeof b, before);
            kit_count_text(a, sizeof a, after);
            TRF(toks, sizeof toks, chat_compact_tokens, TS("before", b), TS("after", a));
        }
        yb_snprintf(label, sizeof label, "%s \xc2\xb7 %s%s%s", it->status == CUI_TASK_FAILED ? TR(chat_compact_failed) : TR(chat_compacted), how,
                 toks[0] ? " \xc2\xb7 " : "", toks);
    }
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 4) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(p->separator)) {}
        if (running) { kit_loader(ui, KIT_LOADER_PULSE, 12); kit_shimmer(ui, TR(chat_compacting)); }
        else kit_text(ui, label, .small = true, .tone = it->status == CUI_TASK_FAILED ? KIT_TONE_ERROR : KIT_TONE_DIM, .nowrap = true);
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(p->separator)) {}
    }
}

/* a note; a switch's (G26) can show what was sent to the new agent: the handoff whole, in a box that scrolls */
#define SENT_MAX_H 320.0f
static void info_item(cui_ctx *ui, ui_thread *t, ui_item *it, const char *text) {
    if (ui_tree_card(ui, t, it)) return;   /* plan 25: a worktree its agent made (treecard.c) */
    if (ui_turn_note(ui, t, it, text)) return;   /* plan 26 step 3b (turnsview.c) */
    if (ui_bot_skill_note(ui, t, it, text)) return;   /* a skill its bot learned (botskills.c) */
    if (ui_bot_card(ui, t, it, text)) return;   /* an automation of its bot's, what its bot asks (botcards.c) */
    kit_text(ui, yc_tr_core_rot(text), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (it->title && !strcmp(it->title, "interrupted")) {   /* J50: cut off when the app went; "Continue" while nothing came after */
        if (t->nitems && t->items[t->nitems - 1].seq == it->seq && kit_link(ui, "continue", TR(chat_continue))) ui_cmd(CMD_CONTINUE, 0, t->id, NULL, NULL, 0, 0);
        return;
    }
    if (it->title && !strncmp(it->title, "direct:", 7)) {   /* J12: a named role the agent did not send it to */
        if (kit_link(ui, "direct", TR(chat_send_direct))) ui_cmd(CMD_DIRECT, 0, t->id, it->title + 7, it->output, 0, 0);
        return;
    }
    if (!it->input || !*it->input) return;
    if (kit_link(ui, "sent", it->open ? TR(chat_handoff_hide) : TR(chat_handoff_show))) it->open = !it->open;
    if (!it->open) return;
    int omitted = it->output ? atoi(it->output) : 0;
    kit_text(ui, omitted ? TRS(chat_handoff_omitted, TN("n", omitted)) : TR(chat_handoff_whole), .small = true, .tone = KIT_TONE_DIM);
    cui_scroll_info si = cui_scroll_get(ui, "sent-text");
    float h = si.content_h > 0 && si.content_h < SENT_MAX_H ? si.content_h : SENT_MAX_H;   /* its text's height, at most SENT_MAX_H */
    cui_scroll(ui, .id = "sent-text", .width = CUI_FILL, .height = CUI_PX(h)) {
        cui_selectable(ui, "sent-sel") { kit_text(ui, it->input, .small = true, .mono = true, .fill = true); }
    }
}

/* J10: the roles (or agents) the message named, as chips; what the agent was told of them behind a link (the user
 * item's output: ids a line each, \x1f, the note) */
static int named_avatars;   /* self test: "@" chips drawn with a role's avatar (J1) */
int ui_chat_test_named_avatars(bool reset) { int n = named_avatars; if (reset) named_avatars = 0; return n; }

static void named_chips(cui_ctx *ui, ui_item *it) {
    const char *sep = strchr(it->output, '\x1f');
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END, .gap = 6, .wrap = true) {
        int k = 0;
        for (const char *p = it->output; p < sep && k < 8; k++) {
            size_t n = strcspn(p, "\n\x1f");
            char id[64];
            yb_snprintf(id, sizeof id, "%.*s", (int)(n < sizeof id ? n : sizeof id - 1), p);
            const ui_role *r = ui_role_find(id);
            const ui_agent *a = r ? model_agent(r->agent) : model_agent(id);
            char label[96];
            yb_snprintf(label, sizeof label, "@%s", r ? r->name : a && a->name ? a->name : id);
            cui_push_id_int(ui, k);
            kit_avatar av = { 0 };   /* a role: its avatar (J1); an agent: its mark */
            if (r) { ui_role_kit_avatar(r, &av); named_avatars++; }
            kit_chip(ui, "named", .label = label, .brand = r ? r->agent : id, .avatar = r ? &av : NULL, .inert = true);
            cui_pop_id(ui);
            p += n;
            if (*p == '\n') p++;
        }
        if (kit_link(ui, "named-note", it->open ? TR(chat_named_hide) : TR(chat_named_show))) it->open = !it->open;
    }
    if (!it->open) return;
    cui_scroll_info si = cui_scroll_get(ui, "named-text");
    float h = si.content_h > 0 && si.content_h < SENT_MAX_H ? si.content_h : SENT_MAX_H;
    cui_scroll(ui, .id = "named-text", .width = CUI_FILL, .height = CUI_PX(h)) {
        cui_selectable(ui, "named-sel") { kit_text(ui, sep + 1, .small = true, .mono = true, .fill = true); }
    }
}

/* batch 8 J5: how many speakers its turns had (the agent's own, each role), recounted only when its items change */
static int speakers_of(ui_thread *t) {
    if (t->speakers_at == t->nitems) return t->speakers;
    const char *seen[8];
    int n = 0;
    for (int i = 0; i < t->nitems && n < 8; i++) {
        const ui_item *it = &t->items[i];
        if (it->kind != IT_USER || !it->loaded || (it->title && !strcmp(it->title, "report"))) continue;
        const char *who = it->title && (!strncmp(it->title, "role:", 5) || !strncmp(it->title, "agent:", 6)) ? it->title : "";
        bool known = false;
        for (int k = 0; k < n && !known; k++) known = !strcmp(seen[k], who);
        if (!known) seen[n++] = who;
    }
    t->speakers = n;
    t->speakers_at = t->nitems;
    return n;
}

static void render_item(cui_ctx *ui, ui_thread *t, ui_item *it, bool last, bool running, int turn, bool current_turn, int turn_ended) {
    cui_push_id_int(ui, it->seq);
    const char *text = it->text.p ? it->text.p : "";
    switch (it->kind) {
    case IT_USER:
        if (!t->parent) turn_rule(ui, t, turn, current_turn);   /* a sub-agent's conversation: its task, no turns of its own */
        if (ui_msgcard_item(ui, t, it)) break;   /* J60: from another thread (a report, a task, more work): cards (msgcard.c) */
        user_message(ui, t, it, text);
        if (it->input) attachment_chips(ui, it->input);
        if (it->detail) ui_sent_translation(ui, t, it);   /* translated before it was sent (views/translate.c) */
        if (it->output && strchr(it->output, '\x1f')) named_chips(ui, it);
        if (speakers_of(t) > 1) {   /* J5: several have spoken here: who answers this one */
            const ui_role *r = it->title && !strncmp(it->title, "role:", 5) ? ui_role_find(it->title) : NULL;
            const ui_agent *a = r ? model_agent(r->agent) : it->title && !strncmp(it->title, "agent:", 6) ? model_agent(it->title + 6) : NULL;
            char who[160];
            TRF(who, sizeof who, chat_answered_by, TS("name", r ? r->name : a && a->name ? a->name : TR(chat_its_agent)));
            kit_avatar av = { 0 };   /* a role: its avatar (J1, J5) */
            if (r) ui_role_kit_avatar(r, &av);
            kit_chip(ui, "answered-by", .label = who, .brand = a ? a->id : t->agent, .avatar = r ? &av : NULL, .inert = true);
        }
        break;
    case IT_TEXT: {   /* Winc's markdown preview, 13; its code blocks the editor's (mdtext.c, codeblock.c) */
        ui_markdown_text(ui, "md", text, t->root, running && last);
        if (!(running && last) && it->text.len) ui_reply_actions(ui, t, it, text);   /* copy, votes, translate (views/translate.c) */
        break;
    }
    case IT_THOUGHT: thought_item(ui, t, it, running && last); break;
    case IT_TOOL:
        if (it->fold == FOLD_HEAD || it->fold == FOLD_HEAD_OPEN) tool_group(ui, t, (int)(it - t->items));
        if (it->fold == FOLD_HEAD) break;
        if (it->fold == FOLD_SENT) ui_own_sent_many(ui, t, (int)(it - t->items), sent_run(t, (int)(it - t->items)));
        else if (it->fold == FOLD_NONE) tool_item(ui, t, it);
        else   /* in an open run: under its row, a level in, its line beside */
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
                cui_box(ui, .width = CUI_PX(KIT_LEVEL_CHEVRON)) {}   /* (the line under the chevron) */
                cui_canvas_ex(ui, "guide", CUI_PX(1), CUI_FILL, paint_guide, NULL, 0, &(cui_canvas_opts){ .unclipped = true });   /* past its box: the gap */
                cui_column(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT - KIT_LEVEL_CHEVRON - 1) { tool_item(ui, t, it); }
            }
        break;
    case IT_PLAN: plan_item(ui, it); break;
    case IT_COMPACT: compact_item(ui, it); break;
    case IT_STEER:
        steer_item(ui, t, it);
        if (it->detail) ui_sent_translation(ui, t, it);
        break;
    case IT_PERMISSION: permission_item(ui, t, it); break;
    case IT_ERROR:
        kit_alert(ui, TR(chat_error), yc_tr_core_rot(text), KIT_TONE_ERROR);   /* the core's notes come as ids */
        limit_line(ui, t, it);
        if (it->title && !strcmp(it->title, "account-stop") && t->nitems && t->items[t->nitems - 1].seq == it->seq
            && kit_link(ui, "account-go-on", TR(chat_account_go_on))) ui_cmd(CMD_CONTINUE, 0, t->id, NULL, NULL, 0, 0);   /* AC1 */
        break;
    case IT_INFO: info_item(ui, t, it, text); break;

    }
    if (turn_ended > 0) turn_end(ui, turn_ended);
    cui_pop_id(ui);
}

/* ---- the conversation ---- */

/* ---- the header's state: how the thread is doing, how full its context is ---- */

typedef struct { char label[96]; int tone; bool pulse; int loader; } status_paint;   /* tone: KIT_TONE_* of the dot; pulse: a loader (KIT_LOADER_*) in its place */
#define STATUS_LOADER 10.0f   /* the loader's height in the header */

static void paint_status(cui_ctx *ui, cui_rect r, void *user) {
    const status_paint *s = user;
    const kit_palette *p = kit_pal();
    kit_color dot = s->tone == KIT_TONE_ACCENT ? p->accent : s->tone == KIT_TONE_WARNING ? p->warning : s->tone == KIT_TONE_ERROR ? p->error : p->text_dim;
    float tx = r.x + 13;
    if (s->pulse) {   /* working: a loader where the dot is */
        float lw = kit_loader_width(s->loader, STATUS_LOADER);
        kit_paint_loader(ui, (cui_rect){ r.x, r.y + (r.h - STATUS_LOADER) / 2, lw, STATUS_LOADER }, s->loader, kit_c(dot), kit_anim_time(ui));
        tx = r.x + lw + 5;
    } else cui_draw_circle(ui, (cui_vec2){ r.x + 4, r.y + r.h / 2 }, 3.5f, kit_c(dot));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ tx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                  kit_c(s->tone == KIT_TONE_DIM ? p->text_dim : p->text_muted), s->label, -1);
}

/* running (with how long), starting, waiting for an answer, its background tasks, an error, or idle */
static void header_status(cui_ctx *ui, ui_thread *t) {
    status_paint s = { "", KIT_TONE_DIM, false, KIT_LOADER_DOTS };
    if (t->pending > 0) { yb_snprintf(s.label, sizeof s.label, "%s", TR(chat_status_waiting)); s.tone = KIT_TONE_WARNING; }
    else if (t->status == TH_STARTING) { yb_snprintf(s.label, sizeof s.label, "%s", ui_sent_translating(t) ? TR(chat_status_translating) : TR(chat_status_starting)); s.tone = KIT_TONE_ACCENT; s.pulse = true; s.loader = KIT_LOADER_ORBIT; }
    else if (t->nitems && t->items[t->nitems - 1].kind == IT_COMPACT && t->items[t->nitems - 1].status == CUI_TASK_RUNNING) {
        yb_snprintf(s.label, sizeof s.label, "%s", TR(chat_status_compacting)); s.tone = KIT_TONE_ACCENT; s.pulse = true; s.loader = KIT_LOADER_PULSE;
    }
    else if (t->status == TH_RUNNING) {
        int secs = t->started > 0 ? (int)(yb_now() - t->started) : 0;   /* started is on yb_now's clock (model.c) */
        char when[48] = "";
        if (secs > 0) kit_duration_text(when, sizeof when, secs);
        char subs[48] = "";
        if (t->agents_running) TRF(subs, sizeof subs, chat_agents_count, TN("n", t->agents_running));
        yb_snprintf(s.label, sizeof s.label, "%s%s%s%s%s", TR(chat_status_running), when[0] ? " \xc2\xb7 " : "", when, subs[0] ? " \xc2\xb7 " : "", subs);
        s.tone = KIT_TONE_ACCENT;
        s.pulse = true;
    }
    else if (t->status == TH_ERROR) { yb_snprintf(s.label, sizeof s.label, "%s", t->parent ? TR(chat_agent_failed) : TR(chat_status_error)); s.tone = KIT_TONE_ERROR; }
    else if (t->parent) yb_snprintf(s.label, sizeof s.label, "%s", TR(chat_agent_finished));   /* a sub-agent's conversation: it is over */
    else if (t->agents_running > 0) {   /* its turn over, sub-agents still working in the background (G11): not idle */
        TRF(s.label, sizeof s.label, chat_agents_running, TN("n", t->agents_running)); s.tone = KIT_TONE_ACCENT; s.pulse = true; s.loader = KIT_LOADER_BARS;
    }
    else if (t->nbg > 0) { TRF(s.label, sizeof s.label, chat_background, TN("n", t->nbg)); s.tone = KIT_TONE_ACCENT; }
    else yb_snprintf(s.label, sizeof s.label, "%s", TR(chat_status_idle));
    float w = (s.pulse ? kit_loader_width(s.loader, STATUS_LOADER) + 5 : 13) + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s.label, -1).width;
    bool listed = t->nagents || t->nbg;   /* clicked: the list over the composer opens */
    if (kit_painted(ui, "h-status", CUI_PX(ceilf(w)), CUI_PX(KIT_BUTTON), paint_status, &s, sizeof s).clicked && listed) t->tray_open = !t->tray_open;
    if (listed && kit_hovering(ui, "h-status")) cui_set_cursor(ui, CUI_CURSOR_HAND);
}

typedef struct { float k; char pct[8]; } meter_paint;

#define METER_W 40.0f

static void paint_meter(cui_ctx *ui, cui_rect r, void *user) {
    const meter_paint *m = user;
    const kit_palette *p = kit_pal();
    cui_rect bar = { r.x, roundf(r.y + r.h / 2 - 2), METER_W, 4 };
    cui_draw_rect(ui, bar, CUI_CORNERS(2), kit_c(p->selected_inactive));
    kit_color fill = m->k >= 0.9f ? p->error : m->k >= 0.75f ? p->warning : p->accent;
    if (m->k > 0) cui_draw_rect(ui, (cui_rect){ bar.x, bar.y, fmaxf(4, bar.w * fminf(m->k, 1)), bar.h }, CUI_CORNERS(2), kit_c(fill));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + METER_W + 6, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), m->pct, -1);
}

/* how much of the context window the conversation holds, as the agent last said (kept with the
 * thread); the numbers and the cost in its tip */
static void header_context(cui_ctx *ui, ui_thread *t) {
    if (t->size <= 0 || t->used <= 0) return;
    meter_paint m;
    m.k = (float)t->used / (float)t->size;
    int pct = (int)((long long)t->used * 100 / t->size);
    yb_snprintf(m.pct, sizeof m.pct, "%d%%", pct);
    float w = METER_W + 6 + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, m.pct, -1).width;
    bool can_compact = model_command(t, "compact", 7) != NULL;   /* the agent has it (its list, EV_COMMANDS) */
    if (kit_painted(ui, "h-context", CUI_PX(ceilf(w)), CUI_PX(KIT_BUTTON), paint_meter, &m, sizeof m).clicked && can_compact) cui_popover_toggle(ui, "ctx-menu");
    if (kit_menu_begin_ex(ui, "ctx-menu", &(kit_menu_opts){ .placement = CUI_PLACE_BOTTOM_END, .width = 220, .motion = true })) {
        if (kit_menu_item(ui, TR(chat_compact_now), .disabled = ui_thread_busy(t))) ui_compact(t);
        kit_menu_end(ui);
    }
    if (can_compact && kit_hovering(ui, "h-context")) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (kit_hovering(ui, "h-context") && !cui_popover_is_open(ui, "ctx-menu")) {
        char used[24], size[24], tip[256];
        kit_count_text(used, sizeof used, t->used);
        kit_count_text(size, sizeof size, t->size);
        TRF(tip, sizeof tip, chat_context_tip, TS("used", used), TS("size", size), TN("pct", pct));
        size_t n = strlen(tip);
        if (t->cost && *t->cost && n + 2 < sizeof tip) {   /* the agent's amount ("1.40 USD"; a thread from before has " this session" after it) */
            char amount[64], line[128];
            const char *old_tail = strstr(t->cost, " this session");
            yb_snprintf(amount, sizeof amount, "%.*s", (int)(old_tail ? (size_t)(old_tail - t->cost) : strlen(t->cost)), t->cost);
            TRF(line, sizeof line, chat_context_cost, TS("cost", amount));
            yb_snprintf(tip + n, sizeof tip - n, "\n%s", line);
        }
        for (int k = 0; k < 2; k++) {   /* J54: what this thread spent in all, and the threads it handed work to (the core's sums) */
            int64_t tokens = k ? t->kids_tokens : t->spent_tokens;
            const char *usd = k ? t->kids_usd : t->spent_usd;
            if (tokens <= 0) continue;
            char num[24], money[48] = "", line[160];
            kit_count_text(num, sizeof num, tokens);
            if (usd) yb_snprintf(money, sizeof money, " \xc2\xb7 %s USD", usd);
            if (k) TRF(line, sizeof line, chat_context_kids, TS("n", num), TS("cost", money));
            else TRF(line, sizeof line, chat_context_spent, TS("n", num), TS("cost", money));
            n = strlen(tip);
            if (n + 2 < sizeof tip) yb_snprintf(tip + n, sizeof tip - n, "\n%s", line);
        }
        kit_tooltip(ui, tip, 0);
    }
}

/* C: files, changes and the terminal open the panel beside the page (threadpage.c): each way in once, so with the
 * panel open they are its own (its drawer, its tabs), the page keeps its toggle */
static void bench_ways(cui_ctx *ui, ui_thread *t) {
    if (!M.panel_open) {
        if (ui_lay()->views_in_panel && ui_icon_toggle(ui, "h-files", ICON_FILES, KIT_BUTTON, ui_tip(TR(view_files), UI_K_VIEW_FILES), false))
            ui_panel_show_view(VIEW_FILES);   /* (the workbench: the sidebar's, not here too) */
        if (ui_icon_toggle(ui, "h-git", ICON_GIT, KIT_BUTTON, ui_tip(TR(common_changes), UI_K_CHANGES), false))
            ui_panel_show_changes(t, t->review.turn ? t->review.turn : 0);
        if (t->review.turn) {   /* the turn waiting for review: its +/- by the changes */
            char n[24];
            yb_snprintf(n, sizeof n, "+%d", t->review.added);
            kit_text(ui, n, .small = true, .mono = true, .tone = KIT_TONE_ADDED, .nowrap = true);
            yb_snprintf(n, sizeof n, "\xe2\x88\x92%d", t->review.removed);
            kit_text(ui, n, .small = true, .mono = true, .tone = KIT_TONE_DELETED, .nowrap = true);
        }
    }
    if ((!M.panel_open || !ui_term_in_panel()) && ui_icon_toggle(ui, "h-term", ICON_TERMINAL, KIT_BUTTON, ui_tip(TR(chat_terminal), UI_K_TERMINAL), ui_term_shown()))
        ui_toggle_terminal(t->root);   /* at the bottom it is not the panel's: here always */
}

typedef struct { char text[YCS_NAME_CAP + 200]; bool hovered; } title_project_paint;
static void paint_title_project(cui_ctx *ui, cui_rect r, void *user) {
    const title_project_paint *t = user;
    const kit_palette *p = kit_pal();
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(t->hovered ? p->text : p->text_dim), t->text, -1);
    if (t->hovered) cui_draw_rect(ui, (cui_rect){ r.x, r.y + r.h - 1, r.w, 1 }, CUI_CORNERS(0), kit_c(p->text_dim));
}
static cui_rect title_project_rect;   /* self test */
cui_rect ui_conversation_test_project(void) { return title_project_rect; }

static void title_project(cui_ctx *ui, const ui_project *in) {   /* "space / project" */
    title_project_paint tp;
    memset(&tp, 0, sizeof tp);
    const ui_space *s = ui_space_get(ui_space_of(in));
    yb_snprintf(tp.text, sizeof tp.text, "%s%s%s", s ? s->name : "", s ? " / " : "", in->name ? in->name : "");
    tp.hovered = kit_hovering(ui, "h-project");
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, tp.text, -1).width;
    cui_canvas_result r = kit_painted(ui, "h-project", CUI_PX(ceilf(w)), CUI_PX(14), paint_title_project, &tp, sizeof tp);
    title_project_rect = r.rect;
    if (r.clicked) ui_thread_list_locate(in->id);
    if (tp.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, TR(space_locate), UI_K_NONE); }
}

/* a pane's own top: the title, the thread's state and context; in C the ways into the panel beside it
 * (the A layout has the sidebar's views and the bottom terminal for those) */
static void header(cui_ctx *ui, ui_thread *t) {
    const ui_bot *pb = ui_bot_page_drawing();
    if (pb) {   /* the bot page: the bot, which conversation; files, changes, the terminal (P5a); its panel's toggle */
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .pad_left = 14, .pad_right = 8, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (ui_lay()->own_bars) ui_drag_area(ui, "drag-page", CUI_PX(1));
            ui_bot_page_header(ui, t, pb);
            if (t && !t->is_draft) { header_status(ui, t); header_context(ui, t); }
            if (t && ui_lay()->thread_page) bench_ways(ui, t);   /* P5a: its home is a folder like any (the workbench in the bot panel's place) */
            if (ui_icon_toggle(ui, "h-bot-panel", ui_bot_page_panel_open() ? ICON_PANEL_OPEN : ICON_PANEL, KIT_BUTTON, TR(panel_toggle), ui_bot_page_panel_open()))
                ui_bot_page_toggle();
        }
        return;
    }
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .pad_left = 18, .pad_right = 8, .gap = KIT_TAB_GAP, .align = CUI_ALIGN_CENTER) {
        const char *title = !t ? "YCode" : t->is_draft ? ui_draft_title(t) : t->title ? t->title : TR(common_thread);
        const bool of_list = t && !t->is_draft && ui_lead_page_drawing();   /* plan 30: the project's name, the way back to its main conversation */
        if (ui_lay()->own_bars)   /* C: the page's bar is in the title bar's band: its title over a part that moves the window */
            cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
                ui_drag_area(ui, "drag-page", CUI_FILL);
                const ui_project *in = t && ui_lay()->list_spaces && ui_spaces_on() ? model_project(t->project) : NULL;
                if (of_list && ui_lead_title(ui, t)) {}
                else if (!in) cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER) { kit_text(ui, title, .medium = true, .fill = true, .nowrap = true); }
                else cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {   /* batch 23: its project under it (the list may show another space): pressed, found in the list */
                    kit_text(ui, title, .medium = true, .fill = true, .nowrap = true);
                    title_project(ui, in);
                }
            }
        else if (of_list && ui_lead_title(ui, t)) {}
        else kit_text(ui, title, .medium = true, .fill = true, .nowrap = true);
        if (!t) continue;
        const ui_thread *from = !t->is_draft && !t->driven && t->origin ? model_thread(t->origin) : NULL;   /* plan 25 OT11: sent out, nobody drives it now (else the bar over the composer) */
        if (from && kit_icon_button(ui, CUI_ICON_ARROW_UP_RIGHT, TRS(chat_own_to_origin, TS("name", from->title && *from->title ? from->title : TR(common_thread))))) ui_own_go(from->id, "thread", t->id);
        if (!t->is_draft) {
            header_status(ui, t);
            header_context(ui, t);
            cui_box(ui, .width = CUI_PX(4)) {}
        }
        if (ui_lay()->thread_page) {   /* C: files, changes and the terminal open the panel beside the page (threadpage.c) */
            bench_ways(ui, t);
            if ((!ui_lay()->panel_auto || M.panel_open || ui_panel_has_tab()) &&   /* (the workbench: only with something to show) */
                ui_icon_toggle(ui, "h-panel", M.panel_open ? ICON_PANEL_OPEN : ICON_PANEL, KIT_BUTTON, TR(panel_toggle), M.panel_open)) ui_panel_toggle();
        }
        if (ui_lead_page_drawing()) ui_lead_header(ui);   /* plan 30: the project's list of work beside it */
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
        cui_box(ui, .width = CUI_PX(320)) {
            static ui_projpick_state pick = { .section = UI_PROJPICK_ALL, .at = -1 };
            static bool was;
            bool open = cui_popover_is_open(ui, "start-in-menu");
            if (open && !was) { ui_projpick_init(&pick, NULL, 0); pick.focus = true; }
            was = open;
            if (open) ui_projpick_escape(ui, &pick);
            kit_select_field(ui, "start-in", TR(projpick_one)) {
                int64_t in = ui_projpick_one(ui, "start-projects", &pick, .bots = ui_bots_on(), .groups = true);
                if (in) { cui_popover_close(ui, "start-in-menu"); ui_new_thread(in, false); }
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
    float given = ui_lead_page_drawing() ? ui_lead_page_room() : ui_bot_page_room();   /* (a row of the composer's that asks for more widens all of this, and then finds itself room enough) */
    if (given > 0 && t->view_w > given) t->view_w = given;
    t->jumped = false;
    float y = si.y;
    /* Following the end: stopped by any move up of the person's (the stick gives way to it the same frame, so one wheel
     * step or a trackpad's few points take), back when they move down to the very end (where the offset is going, not
     * where it glides now) or the content fits; "To the latest" and a message sent follow it again too. A band near the
     * end (it was 48, a wheel step is 44) pulled them back the next frame */
    if (si.user_dy < 0) t->at_bottom = false;   /* (an anchor or a jump moving the view is not them) */
    else if (si.content_h <= si.view_h + 4) t->at_bottom = true;   /* also a scroll state not laid out yet (0, 0): a thread
                                                                      * not shown for a while (CUI let its state go) opens at its end */
    else if (si.user_dy > 0 && si.target_y >= si.content_h - si.view_h - 1) t->at_bottom = true;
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
    case IT_USER: {
        float cards = it->loaded ? ui_msgcard_estimate(it, w) : 0;   /* J60: cards are drawn folded, not the text the agent got */
        if (cards > 0) return 36 + cards;
        return 36 + 24 + (it->detail ? 22 : 0) +((float)it->lines + 1 + (float)it->text_len / (per_line * 0.8f > 16 ? per_line * 0.8f : 16)) * 20;
    }
    case IT_TEXT: return lines * 21 + 32;
    case IT_TOOL: {   /* (one card of several: guessed at its full height) */
        float card = ui_own_height(it, it->fold == FOLD_SENT ? YC_OWN_IDS : 1);
        return card > 0 ? card : KIT_TREE_ROW;
    }
    case IT_THOUGHT: return KIT_TREE_ROW;
    case IT_COMPACT: return 30;
    case IT_STEER: {
        float cards = it->loaded ? ui_msgcard_estimate(it, w) : 0;
        if (cards > 0) return 22 + cards;
    }
        return 22 + 24 + ((float)it->lines + 1 + (float)it->text_len / (per_line * 0.8f > 16 ? per_line * 0.8f : 16)) * 20;
    case IT_PLAN: return 32 + (float)it->lines * 24;
    case IT_PERMISSION: return 120;
    case IT_ERROR: return 56 + lines * 18;
    default: return lines * 18;
    }
}

static float height_of(const ui_item *it, float width) {
    if (it->fold == FOLD_HIDDEN) return 0;
    if (it->height > 0) return it->height;
    if (it->fold == FOLD_WOKE) return KIT_TREE_ROW;
    return est_height(it, width) + (it->fold == FOLD_HEAD_OPEN || it->fold == FOLD_WOKE_OPEN ? KIT_TREE_ROW + 4 : 0);
}
/* its place in the column: its height and the gap after it; none for one folded into its run's row */
static float slot_of(const ui_item *it, float width) { return it->fold == FOLD_HIDDEN ? 0 : height_of(it, width) + ITEM_GAP; }

static struct { int seq; float y; int built, loaded, estimated; } last_view;   /* self test: last frame's anchor and items */

bool ui_chat_test_view(int *anchor_seq, float *anchor_y, int *built, int *loaded, int *estimated) {
    *anchor_seq = last_view.seq; *anchor_y = last_view.y; *built = last_view.built; *loaded = last_view.loaded; *estimated = last_view.estimated;
    return last_view.seq >= 0;
}

/* ---- ⌘F in a conversation (F3): its items whose text has the words (RK_THREADSEARCH with the thread, FTS5, 3 characters
 * at least), one after another: the view goes to each (reveal, which tints it). Items not yet written to the database
 * (the last second's) are not found ---- */
#define FIND_HITS 500
static struct { bool open, focus; int64_t thread; char query[128]; int cur; } CF;
static int find_seqs[FIND_HITS], nfind;
static bool test_find_open;
void ui_chat_test_find(const char *q) { test_find_open = true; yb_snprintf(CF.query, sizeof CF.query, "%s", q); CF.cur = -1; }
int ui_chat_test_find_hits(int *cur) { *cur = CF.cur; return nfind; }
void ui_chat_test_find_next(void) { CF.focus = false; if (nfind) CF.cur = (CF.cur + 1) % nfind; }

static void find_go(ui_thread *t) {
    if (CF.cur < 0 || CF.cur >= nfind) return;
    t->reveal_seq = find_seqs[CF.cur];
    t->reveal_frames = 4;
}

static void chat_find(cui_ctx *ui, ui_thread *t) {
    if ((ui_key(ui, UI_K_FIND) && !kit_editor_focused()) || test_find_open) {
        if (!test_find_open) CF.query[0] = 0;
        CF.open = CF.focus = true;
        CF.thread = t->id;
        CF.cur = test_find_open ? CF.cur : -1;
        test_find_open = false;
    }
    if (!CF.open || CF.thread != t->id || t->id <= 0) return;
    nfind = 0;
    if (strlen(CF.query) >= 3) {
        const ui_res *r = ui_res_use((yc_rkey){ RK_THREADSEARCH, t->id, 0, CF.query }, YC_PRIO_VISIBLE);
        for (const char *line = r->blob; line && *line && nfind < FIND_HITS;) {
            const char *tab = strchr(line, '\t');
            if (tab) find_seqs[nfind++] = atoi(tab + 1);
            const char *nl = strchr(line, '\n');
            line = nl ? nl + 1 : NULL;
        }
    }
    static int was_cur = -2;
    if (CF.cur >= nfind) CF.cur = nfind ? 0 : -1;
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 6, .gap = 6, .align = CUI_ALIGN_CENTER) {
        bool enter = (kit_search_field(ui, "chat-find", CF.query, sizeof CF.query, TR(chat_find), CF.focus, NULL) & CUI_SUBMITTED) != 0;
        CF.focus = false;
        char count[32] = "";
        if (strlen(CF.query) >= 3) yb_snprintf(count, sizeof count, nfind ? "%d/%d" : "0", CF.cur + 1, nfind);
        kit_text(ui, count, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        bool up = kit_icon_button(ui, CUI_ICON_CHEVRON_UP, TR(chat_find_prev));
        bool down = kit_icon_button(ui, CUI_ICON_CHEVRON_DOWN, TR(chat_find_next)) || enter;
        if (nfind && (up || down)) CF.cur = CF.cur < 0 ? 0 : (CF.cur + (up ? nfind - 1 : 1)) % nfind;
        if (kit_icon_button(ui, CUI_ICON_X, TR(chat_find_close)) || cui_key_pressed(ui, CUI_KEY_ESCAPE)) CF.open = false;
    }
    if (CF.cur != was_cur) { was_cur = CF.cur; find_go(t); }
    kit_separator(ui);
}

/* scrolled up from the end: a round button over the conversation's bottom, fading in and out (160 ms), back to the end.
 * Its layer takes no pointer of its own (a box, not a part): the wheel and the text under it are the conversation's */
static bool to_end_shown;   /* self test: built last frame, mostly in; where */
static cui_rect to_end_rect;
bool ui_chat_test_to_end(cui_rect *r) { if (r) *r = to_end_rect; return to_end_shown; }

/* its button: the arrow on a round hover, filling the round box it sits in (CUI's icon button hovers as a rounded square) */
typedef struct { bool hovered; } to_end_paint;
static void paint_to_end(cui_ctx *ui, cui_rect r, void *user) {
    const to_end_paint *g = user;
    const kit_palette *p = kit_pal();
    if (g->hovered) cui_draw_circle(ui, (cui_vec2){ r.x + r.w / 2, r.y + r.h / 2 }, r.w / 2, kit_over(p->popup_bg, p->hover));
    cui_draw_icon(ui, CUI_ICON_ARROW_DOWN, r, 16, kit_c(g->hovered ? p->text : p->text_muted));
}

static void to_end_button(cui_ctx *ui, ui_thread *t) {
    bool want = !t->at_bottom && t->nitems > 0;
    float k = kit_fold_progress(ui, "to-end", want);
    to_end_shown = k > 0.5f && want;
    if (k <= 0.01f) return;
    const kit_palette *p = kit_pal();
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_bottom = 14 + 10 * (1 - k)) {
        cui_box(ui, .radius = 16, .bg = kit_c(p->popup_bg), .border = 1, .border_color = kit_c(p->popup_border), .elevation = CUI_ELEVATION_FLOATING,   /* 28 + 2 + 2: a circle */
                .opacity = k, .pad = 2) {
            to_end_paint tp = { kit_hovering(ui, "to-end-button") };
            cui_canvas_result r = kit_painted(ui, "to-end-button", CUI_PX(28), CUI_PX(28), paint_to_end, &tp, sizeof tp);
            bool hit = r.clicked;
            if (r.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, TR(chat_to_end), 0); }
            to_end_rect = r.rect;
            if (hit && want) { t->at_bottom = true; cui_request_redraw(ui); }
        }
    }
}

/* Going to an item (a sub-agent's card from the list over the composer): its run and itself opened and it
 * tinted (the first frame), the view put a little above it; done again for a few frames, as the items
 * between get their real heights. */
static void reveal(cui_ctx *ui, ui_thread *t) {
    int i = 0;
    while (i < t->nitems && t->items[i].seq != t->reveal_seq) i++;
    if (i == t->nitems) { t->reveal_frames = 0; return; }
    double now = cui_time(ui);
    if (t->reveal_frames == 4 && ui_woke_open(t, i, now)) fold_runs(t, now);   /* (in a turn the list of work woke it for) */
    while (i > 0 && t->items[i].fold == FOLD_HIDDEN && t->items[i].own == YC_OWN_START) i--;   /* (one of a card's: the card) */
    if (t->reveal_frames == 4) {
        int head = i, tail = i;
        while (head > 0 && folds(&t->items[head - 1]) && folds(&t->items[i])) head--;
        while (tail + 1 < t->nitems && folds(&t->items[tail + 1]) && folds(&t->items[i])) tail++;
        if (tail > head && !item_open(run_key(t, &t->items[head]), false)) { item_toggle(run_key(t, &t->items[head]), false, now); fold_runs(t, now); }
        int64_t key = item_key(t, &t->items[i]);
        if (!item_open(key, false)) item_toggle(key, false, now);
        flash_key = key;
        flash_at = now;
    }
    t->reveal_frames--;
    float width = t->view_w - 48, y = 0;
    for (int k = 0; k < i; k++) y += slot_of(&t->items[k], width);
    if (t->items[i].fold == FOLD_MEMBER) y += KIT_TREE_ROW + 4;   /* under its run's row */
    float to = y + 24 - 72;   /* the content row's padding; a little room above it */
    if (to < 0) to = 0;
    cui_scroll_jump(ui, "chat", to);
    t->at_bottom = false;
    t->jumped = true;
    t->scroll_off = to - 24;
}

/* Items far outside the view become spacers: their measured height, or an estimate. The items near
 * it are built: their content comes in pages (model_items_window), and one whose page is not here
 * yet is an empty box of its height. The first item in view is the scroll's anchor, so items above
 * it that get their real height (built as the view nears them) move nothing on screen. */
static void items(cui_ctx *ui, ui_thread *t) {
    bool running = ui_thread_busy(t);
    fold_runs(t, cui_time(ui));
    groups_built = cards_built = cards_open = 0;
    if (t->reveal_frames > 0) reveal(ui, t);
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
    int turns_before = 0;
    for (int i = 0; i < t->built_lo && i <= last_i; i++) turns_before += t->items[i].kind == IT_USER;
    { int keep = 0; for (int k = 0; k < nlaid_out; k++) if (laid_out[k].thread != t->id) laid_out[keep++] = laid_out[k]; nlaid_out = keep; }   /* (other panes' stay) */
    for (int i = t->built_lo; prev && i >= 0 && i <= t->built_hi && i <= last_i; i++) {
        ui_item *it = &t->items[i];
        turns_before += it->kind == IT_USER;
        if (it->built != prev) continue;
        cui_push_id_int(ui, it->seq);
        const bool here = it->loaded || it->fold == FOLD_WOKE;
        cui_rect r = cui_get_rect(ui, cui_make_id(ui, here ? "item" : "wait"));
        cui_pop_id(ui);
        if (r.h > 0 && nlaid_out < SHOWN_MAX) { shown_item si = { t->id, it->seq, turns_before > 0 ? turns_before : 1, r.y, r.h }; laid_out[nlaid_out++] = si; }
        if (here && r.h > 0) it->height = r.h;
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
    /* while a turn runs the content never gets shorter (a run folding into its row, the "Thinking" line going, streamed
     * markdown laid out again): what shrinks leaves room at the end instead of moving the followed view down and up again;
     * once it is over the room eases away. Keyed by the thread: another one in this area starts with none. Only while it
     * follows the end; not just after a click: a row the person folds is meant to shrink (kept, it left a screen of empty
     * room below until the turn ended); and not in the first second the conversation is shown here: its items laid out at
     * their estimated heights shrink to their real ones then (kept, a reopened or reconnected conversation showed a screen
     * of empty room). CUI lets the room go anyway after CUI_HOLD_SECONDS */
    static double clicked_at = -1, view_since;
    static int64_t view_id;
    if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) clicked_at = cui_time(ui);
    if (view_id != t->id || t->nitems == 0) { view_id = t->id; view_since = cui_time(ui); }
    cui_scroll_hold(ui, (cui_id)((uint64_t)t->id * 2654435761u), running && t->at_bottom && cui_time(ui) - view_since > 1.0 &&
                                                                  (clicked_at < 0 || cui_time(ui) - clicked_at > 0.5));
    double now = cui_time(ui);
    bool waiting = false;
    const ui_res *page_failed = NULL;   /* the page whose error is drawn */
    int worked = 0;   /* the current turn's working time (its message's status: the index has it) */
    bool in_row = false;   /* the turn is folded into a row of those the list of work woke it for */
    for (int i = 0; i < t->nitems; i++) {
        ui_item *it = &t->items[i];
        if (it->kind == IT_USER) { turn++; worked = it->status; if (it->fold != FOLD_HIDDEN) in_row = it->fold == FOLD_WOKE; }
        bool last = i == last_i;
        float h = height_of(it, width);
        if (it->fold == FOLD_HIDDEN) continue;   /* in its run's row */
        bool build = last || i == anchor || (b0 >= 0 && i >= b0 && i <= b1);
        if (!build) { pending += h + ITEM_GAP; continue; }
        if (pending > 0) { cui_box(ui, .width = CUI_FILL, .height = CUI_PX(pending - ITEM_GAP)) {} pending = 0; }
        cui_push_id_int(ui, it->seq);
        const bool here = it->loaded || it->fold == FOLD_WOKE;   /* (a row says what the index has: more once the message is here) */
        cui_id id = cui_make_id(ui, here ? "item" : "wait");
        if (i == anchor) { cui_scroll_anchor(ui, id); last_view.seq = it->seq; last_view.y = cui_get_rect(ui, id).y; }
        last_view.built++;
        last_view.loaded += it->loaded;
        it->built = t->chat_frame;
        if (t->built_lo < 0) t->built_lo = i;
        t->built_hi = i;
        if (here) {
            t->shown_once = true;
            if (it->waited) { it->waited = false; it->shown_at = now; }   /* it was a placeholder: it fades in */
            float k = 1;
            if (it->shown_at > 0 && now - it->shown_at < CONTENT_FADE) { k = (float)((now - it->shown_at) / CONTENT_FADE); cui_request_wakeup(ui, 0); }
            else it->shown_at = 0;
            int j = i + 1;   /* the turn's last item shown: its close under it, once the turn is over */
            while (j < t->nitems && t->items[j].fold == FOLD_HIDDEN) j++;
            bool turn_last = it->kind != IT_USER && (j == t->nitems || t->items[j].kind == IT_USER) && !(running && turn == users);
            if (it->fold == FOLD_SEEN) turn_last = false;   /* (its row is the turn's end) */
            const int ended = turn_last && !t->parent ? worked : 0;
            cui_column(ui, .id = "item", .width = CUI_FILL, .gap = 4, .opacity = k < 0.02f ? 0.02f : k) {
                if (it->fold == FOLD_WOKE || it->fold == FOLD_WOKE_OPEN) ui_woke_row(ui, t, i);
                if (it->fold == FOLD_WOKE) {}
                else if (it->woken)   /* under that row, a level in, its line beside */
                    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
                        cui_box(ui, .width = CUI_PX(KIT_LEVEL_CHEVRON)) {}   /* (the line under the chevron) */
                        cui_canvas_ex(ui, "woke-guide", CUI_PX(1), CUI_FILL, paint_guide, NULL, 0, &(cui_canvas_opts){ .unclipped = true });
                        cui_column(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT - KIT_LEVEL_CHEVRON - 1, .gap = 4) { render_item(ui, t, it, last, running, turn, turn == users, ended); }
                    }
                else render_item(ui, t, it, last, running, turn, turn == users, ended);
            }
        } else {   /* its page is on its way: a placeholder of its shape and height */
            if (it->fold == FOLD_WOKE_OPEN) ui_woke_row(ui, t, i);
            if (!t->wait_since) t->wait_since = KIT_AT_ONCE(now);   /* an empty place anyway: placeholders at once */
            waiting = it->waited = true;
            const ui_res *page = ui_res_peek((yc_rkey){ RK_PAGE, t->id, i / YC_PAGE_ITEMS, NULL });
            if (page && page->state == RS_ERROR && !page->data) {   /* it cannot be read: why, at the first of its items built */
                if (page_failed != page) { cui_box(ui, .id = "wait", .width = CUI_FILL) { ui_res_failed(ui, page, "page-failed"); } page_failed = page; }
            } else cui_box(ui, .id = "wait", .width = CUI_FILL, .height = CUI_PX(h)) {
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
    bool moving = end && (((end->kind == IT_TOOL || end->kind == IT_COMPACT) && (end->status == CUI_TASK_RUNNING || end->status == CUI_TASK_PENDING)) ||
                          end->kind == IT_THOUGHT || end->kind == IT_TEXT || (end->kind == IT_PERMISSION && t->ask_seq));
    if (running && !moving && !in_row && !(t->status == TH_STARTING && ui_sent_translating(t)))   /* (translating: its message says so; in a row of its own: that one does) */
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW), .align = CUI_ALIGN_CENTER, .pad_left = 20, .gap = 8) {
            kit_loader(ui, t->status == TH_STARTING ? KIT_LOADER_ORBIT : KIT_LOADER_DOTS, 10);
            kit_shimmer(ui, t->status == TH_STARTING ? TR(chat_starting) : TR(chat_thinking));
        }
}

/* An empty thread (a draft, or one not started): the agent's mark and "What should we build in
 * <project>?", the project's name dotted under (research/ycode-对话页优化设计.html 4), in the middle. */
typedef struct { char before[96], name[96], after[96]; } idle_paint;
#define IDLE_FONT 20.0f

static void paint_idle(cui_ctx *ui, cui_rect r, void *user) {
    const idle_paint *w = user;
    const kit_palette *p = kit_pal();
    cui_color ink = kit_c(p->text), dim = kit_c(p->text_dim);
    float cx = r.x + r.w / 2, cy = r.y + 22;
    /* the mark: a soft ring with the prompt in it */
    cui_draw_arc(ui, (cui_vec2){ cx, cy }, 20, 0, 6.2832f, 1.6f, dim);
    kit_icon_terminal(ui, cx, cy, dim);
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
    yb_snprintf(w.before, sizeof w.before, "%.*s", (int)bn, line);
    if (mark) yb_snprintf(w.after, sizeof w.after, "%s", mark + 1);
    yb_snprintf(w.name, sizeof w.name, "%s", pr && pr->name ? pr->name : "");
    yb_snprintf(idle_said, sizeof idle_said, "%s%s%s", w.before, w.name, w.after);
    bool group = pr && pr->group && pr->nmembers;   /* a project group: its members under the question */
    float list = group ? ui_group_idle_height(pr, height - 96 - 40) : 0;
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(group ? fmaxf(height, 96 + 40 + list) : height), .justify = CUI_JUSTIFY_CENTER) {
        cui_canvas(ui, "idle", CUI_FILL, CUI_PX(96), paint_idle, &w, sizeof w);
        if (group) ui_group_idle(ui, pr, t->id, list);
        if (t->is_draft && t->draft_keeps) {   /* it will be the main conversation: what to say to it; or why nothing chosen here makes one */
            const ui_agent *a = model_agent(t->agent);
            const bool off = !ui_pref(PREF_AGENT_TOOLS), cannot = a && a->driver && !strcmp(a->driver, "pi");
            char says[320];
            if (off) yb_snprintf(says, sizeof says, "%s", TR(lead_tools_off));
            else if (cannot) TRF(says, sizeof says, lead_keeper_cannot, TS("agent", a->name));
            else yb_snprintf(says, sizeof says, "%s", TR(lead_draft_says));
            cui_row(ui, .width = CUI_FILL, .pad_x = 24, .justify = CUI_JUSTIFY_CENTER) {
                cui_box(ui, .max_width = 460) { kit_text(ui, says, .small = true, .tone = off || cannot ? KIT_TONE_WARNING : KIT_TONE_MUTED, .fill = true, .center = true); }
            }
        }
        if (!M.nthreads)   /* the first look: what the agents did before ycode can come in */
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                if (kit_link(ui, "idle-import", TR(chat_idle_import))) ui_import_open();
            }
    }
}

/* A sub-agent's own conversation (research/ycode-对话页优化设计.html 8), beside its parent's: its task, its
 * text, thinking and tool calls with their output, as they come; read only (the agent writes to it). */
static int sub_items_built;   /* self test */
int ui_chat_test_sub_items(void) { return sub_items_built; }

typedef struct { int mark; } sub_mark_paint;

static void paint_sub_mark(cui_ctx *ui, cui_rect r, void *user) {
    const sub_mark_paint *m = user;
    kit_tool_icon(ui, KIT_TK_AGENT, r.x + r.w / 2, r.y + r.h / 2, kit_c(m->mark == 3 ? kit_pal()->error : kit_pal()->text_muted));
}

/* J19: a thread's children (the threads it drives, its native sub-agents) listed above the panel when there are two
 * or more. Closed (as it opens, per parent: sub_list_open) it is one line, "Sub-agents  12 · 2 running"; open, a row each:
 * its avatar or mark, its title, how it is doing and when it last worked, a stop while it runs, and for a native one that
 * ended a remove (CMD_THREAD_MARK archive: off the list, its conversation kept, its card still opens it). Running ones
 * first, then the newest; at most SUB_LIST_ROWS of them, SUB_LIST_SHOWN rows high, the rest scroll; only the rows in view
 * are built. Without this the list grew by every sub-agent the thread ever had and squeezed its conversation. */
#define SUB_LIST_SHOWN 5

static void paint_list_row(cui_ctx *ui, cui_rect r, void *user) {
    const ui_list_row *p = user;
    const kit_palette *pal = kit_pal();
    kit_row_band(ui, r, p->selected, false, p->hovered);
    float cy = r.y + r.h / 2, x = p->level ? kit_level_x(kit_band_of(r), p->level) : r.x + 12;
    if (p->role.id[0]) ui_role_avatar(ui, &p->role, x + 7, cy, 14);
    else if (p->folder) kit_icon_folder_line(ui, x + 7, cy, kit_c(pal->text_dim));
    else if (p->server) cui_draw_icon(ui, CUI_ICON_SERVER, (cui_rect){ x, cy - 7, 14, 14 }, 14, kit_c(pal->text_dim));
    else if (!ui_icon_brand(ui, model_agent_brand(p->agent), x, cy - 7, 14, kit_c(pal->text_dim))) kit_icon_sessions(ui, x + 7, cy, 0.86f, kit_c(pal->text_dim));
    x += 24;
    float right = r.x + r.w - 10;
    float ww = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, p->what, -1).width;
    kit_color wc = p->waiting ? pal->warning : p->status == TH_ERROR ? pal->error : pal->text_dim;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - ww, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(wc), p->what, -1);
    cui_push_clip(ui, (cui_rect){ x, r.y, right - ww - 12 - x, r.h });   /* (a long title cut at the status) */
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->dim ? pal->text_dim : pal->text), p->title, -1);
    cui_pop_clip(ui);
}

void ui_list_row_of(ui_list_row *rp, const ui_thread *c) {
    yb_snprintf(rp->title, sizeof rp->title, "%s", c->title ? c->title : TR(common_thread));
    yb_snprintf(rp->agent, sizeof rp->agent, "%s", c->agent ? c->agent : "");
    const ui_role *role = c->role ? ui_role_find(c->role) : NULL;
    if (role) rp->role = *role;
    rp->status = c->status;
    rp->waiting = c->pending > 0;
    char ago[32] = "", tok[96] = "";
    bool busy = ui_thread_busy(c);
    if (c->updated && !busy) ui_ago(c->updated, time(NULL), ago, sizeof ago);   /* (running: its time so far instead) */
    agent_meta(tok, sizeof tok, busy && c->started > 0 ? (int)(yb_now() - c->started) : -1, c->used);   /* J19: time, tokens */
    yb_snprintf(rp->what, sizeof rp->what, "%s%s%s%s%s", rp->waiting ? TR(threads_chip_approval) : busy ? TR(chat_sub_running) : TR(chat_sub_idle),
                tok[0] ? " \xc2\xb7 " : "", tok, ago[0] ? " \xc2\xb7 " : "", ago);
}

cui_canvas_result ui_list_row_draw(cui_ctx *ui, const char *id, ui_list_row *r) {
    r->hovered = kit_hovering(ui, id);
    cui_canvas_result cr = kit_painted(ui, id, CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_list_row, r, sizeof *r);
    if (r->hovered && !r->dim) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (r->hovered && cr.rect.w > 0 && cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, r->title, -1).width >   /* (cut at the status: whole here) */
                                           cr.rect.w - 58 - cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->what, -1).width) kit_tooltip(ui, r->title, 0);
    return cr;
}

static int sub_list_shown, sub_list_heads;   /* self test: rows of the children's list built last frame; its header */
int ui_chat_test_sub_list(void) { return sub_list_shown; }
int ui_chat_test_sub_list_head(void) { return sub_list_heads; }

static int sub_kid_order(const void *a, const void *b) {   /* running first, then the newest (ids grow) */
    const ui_thread *x = *(ui_thread *const *)a, *y = *(ui_thread *const *)b;
    int bx = ui_thread_busy(x) || x->pending, by = ui_thread_busy(y) || y->pending;
    if (bx != by) return by - bx;
    return x->id < y->id ? 1 : x->id > y->id ? -1 : 0;
}

static void sub_remove(ui_thread *parent, ui_thread *c) {   /* off the list (its conversation kept); the one shown: the panel closes */
    ui_cmd(CMD_THREAD_MARK, 0, c->id, NULL, NULL, YC_MARK_ARCHIVE, 1);
    c->archived = true;   /* (at once; EV_MARKS says so too) */
    if (parent->sub_view == c->id) parent->sub_view = 0;
}

static void sub_list(cui_ctx *ui, ui_thread *parent) {
    sub_list_shown = sub_list_heads = 0;
    /* its children: native sub-agents not removed (the one shown even so), the threads it drives; bounded by the model's
     * own lists, sorted, the first SUB_LIST_ROWS kept */
    int cap = M.nsubs + M.nthreads, n = 0, running = 0, ended = 0;
    if (cap <= 0) return;
    ui_thread **all = cui_frame_alloc(ui, sizeof *all * (size_t)cap);
    for (int i = 0; i < M.nsubs; i++) {
        ui_thread *c = M.subs[i];
        if (c->parent == parent->id && (!c->archived || parent->sub_view == c->id)) all[n++] = c;
    }
    for (int i = 0; i < M.nthreads; i++) if (sent_by(M.threads[i], parent)) all[n++] = M.threads[i];
    if (n < 2) return;
    yb_qsort(all, (size_t)n, sizeof *all, sub_kid_order);
    for (int i = 0; i < n; i++) {
        if (ui_thread_busy(all[i]) || all[i]->pending) running++;
        else if (all[i]->parent && all[i]->id != parent->sub_view) ended++;   /* (what "clear" would take) */
    }
    int total = n;
    if (n > SUB_LIST_ROWS) n = SUB_LIST_ROWS;
    ui_thread **kids = all;
    char count[64];
    if (running) TRF(count, sizeof count, chat_sub_list_running, TN("n", total), TN("r", running));
    else yb_snprintf(count, sizeof count, "%d", total);
    float fold = 0;
    sub_list_heads = 1;
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_right = 8) {
        if (kit_group(ui, "sub-list-head", parent->sub_list_open, &fold, .title = TR(chat_sub_list), .count = count, .box = KIT_NO_BOX))
            parent->sub_list_open = !parent->sub_list_open;
        if (parent->sub_list_open && ended && kit_link(ui, "sub-clear", TR(chat_sub_clear)))
            for (int i = 0; i < n; i++)
                if (kids[i]->parent && kids[i]->id != parent->sub_view && !ui_thread_busy(kids[i]) && !kids[i]->pending) sub_remove(parent, kids[i]);
        if (parent->sub_list_open && ended && kit_hovering(ui, "sub-clear")) kit_tooltip(ui, TR(chat_sub_clear_tip), 0);
    }
    cui_scroll_info si = cui_scroll_get(ui, "sub-list");
    float all_h = (float)n * KIT_TREE_ROW, h = all_h < SUB_LIST_SHOWN * KIT_TREE_ROW ? all_h : SUB_LIST_SHOWN * KIT_TREE_ROW;
    if (kit_fold_begin(ui, fold, parent->sub_list_open, h)) {
        int first = (int)(si.y / KIT_TREE_ROW) - 1, last = (int)((si.y + h) / KIT_TREE_ROW) + 1;
        if (first < 0) first = 0;
        if (last > n) last = n;
        cui_scroll(ui, .id = "sub-list", .width = CUI_FILL, .height = CUI_PX(h)) {
            if (first) cui_box(ui, .width = CUI_FILL, .height = CUI_PX((float)first * KIT_TREE_ROW)) {}
            for (int i = first; i < last; i++) {
                ui_thread *c = kids[i];
                cui_push_id_int(ui, (int)c->id);
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW), .align = CUI_ALIGN_CENTER, .gap = 4, .pad_right = 4) {
                    ui_list_row rp;
                    memset(&rp, 0, sizeof rp);
                    ui_list_row_of(&rp, c);
                    rp.selected = parent->sub_view == c->id;
                    rp.level = 1;   /* under "Conversations" (the group's head) */
                    bool busy = ui_thread_busy(c);
                    if (c->used > 0) driven_tokens_shown = true;
                    if (busy) cui_request_wakeup(ui, 1);
                    if (ui_list_row_draw(ui, "row", &rp).clicked) parent->sub_view = c->id;
                    if (busy && kit_icon_button(ui, CUI_ICON_SQUARE, TR(chat_sub_stop))) ui_cmd(CMD_CANCEL, 0, c->id, NULL, NULL, 0, 0);
                    else if (!busy && !c->pending && c->parent && kit_icon_button(ui, CUI_ICON_X, TR(chat_sub_remove))) sub_remove(parent, c);
                }
                cui_pop_id(ui);
                sub_list_shown++;
            }
            if (last < n) cui_box(ui, .width = CUI_FILL, .height = CUI_PX((float)(n - last) * KIT_TREE_ROW)) {}
        }
        kit_fold_end(ui);
    }
    kit_separator(ui);
}

void ui_chat_test_sub_list_open(ui_thread *parent, bool open) { if (parent) parent->sub_list_open = open; }
void ui_chat_test_sub_remove(ui_thread *parent, ui_thread *c) { if (parent && c) sub_remove(parent, c); }

#define SUB_SIDE_MIN 820.0f   /* J19: the conversation's area narrower than this: the panel over it (its close goes back), not beside */
#define SUB_SIDE_SHARE 0.46f  /* beside: this much of the area, at least SUB_SIDE_W */
#define SUB_SIDE_W 360.0f
#define SUB_SIDE_REST 400.0f  /* the conversation keeps this much as the edge between them is dragged */

static ui_thread *panel_host;   /* while the panel beside a conversation is built: that conversation */
ui_thread *ui_chat_host(ui_thread *t) { return panel_host ? panel_host : t; }
void ui_chat_beside(ui_thread *t, int64_t id) {
    ui_thread *host = ui_chat_host(t);
    host->sub_view = host->sub_view == id ? 0 : id;
}

static void sub_panel(cui_ctx *ui, ui_thread *parent, ui_thread *x) {   /* (in the split's sized part: as wide as it is laid out) */
    bool kid = x->parent == parent->id || x->driven == parent->id || x->origin == parent->id;   /* (else one it read or wrote to: OT5) */
    if (parent->sub_shown != x->id) { parent->sub_since = parent->sub_shown ? cui_time(ui) : 0; parent->sub_shown = x->id; }   /* another one: it fades in */
    float in = parent->sub_since > 0 ? (float)((cui_time(ui) - parent->sub_since) / CONTENT_FADE) : 1;
    if (in < 1) cui_request_wakeup(ui, 1.0f / 60);
    panel_host = parent;
    cui_push_id(ui, "sub");
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .pad_left = 16, .pad_right = 8, .gap = 8, .align = CUI_ALIGN_CENTER) {
            sub_mark_paint m = { x->status == TH_ERROR ? 3 : 0 };
            kit_painted(ui, "sub-mark", CUI_PX(16), CUI_PX(18), paint_sub_mark, &m, sizeof m);
            kit_text(ui, x->title ? x->title : "", .medium = true, .fill = true, .nowrap = true);
            header_status(ui, x);
            if (!x->parent && ui_icon_button(ui, "sub-main", ICON_MAXIMIZE, KIT_BUTTON, TR(chat_own_open_main))) ui_select_thread(x->id);
            if (ui_icon_button(ui, "sub-close", ICON_CLOSE, KIT_BUTTON, TR(chat_agent_close))) parent->sub_view = 0;
        }
        kit_separator(ui);
        if (kid) sub_list(ui, parent); else sub_list_shown = sub_list_heads = 0;
        const ui_res *r = ui_res_use(ui_rkey(RK_ITEMS, x->id), YC_PRIO_VISIBLE);
        bool loading = r && (r->state == RS_LOADING || r->state == RS_IDLE) && !x->nitems && x->item_count > 0;
        if (x->nitems && !x->shown_once && !x->items[x->nitems - 1].loaded)
            model_items_window(x, x->nitems > YC_PAGE_ITEMS ? x->nitems - YC_PAGE_ITEMS : 0, x->nitems - 1, YC_PRIO_VISIBLE);
        if (loading && !x->wait_since) x->wait_since = KIT_AT_ONCE(cui_time(ui));
        cui_push_id_int(ui, (int)x->id);   /* its own scroll state and item ids (see the main conversation's) */
        follow(ui, x);
        cui_scroll(ui, .id = "chat", .width = CUI_FILL, .height = CUI_FILL) {
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = 24, .pad_y = 24) {
                cui_column(ui, .width = CUI_FILL, .max_width = UI_CONTENT_WIDTH, .opacity = in < 0.02f ? 0.02f : in < 1 ? in : 1) {
                    if (loading) kit_skeleton(ui, "sub-loading", 6, 22, 0, x->wait_since);
                    else if (!x->nitems && !ui_thread_busy(x)) kit_text(ui, TR(chat_agent_nothing), .tone = KIT_TONE_DIM);
                    cui_selectable(ui, "chat-text", .gap = ITEM_GAP) { items(ui, x); }
                    sub_items_built = last_view.built;
                }
            }
        }
        cui_pop_id(ui);
        if (x->driven)   /* J19: no composer: who drives it, take over (its requests answered in the conversation above) */
            cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_bottom = 12) { driven_bar(ui, x, true); }
    }
    cui_pop_id(ui);
    panel_host = NULL;
}

void ui_conversation(cui_ctx *ui) { ui_conversation_of(ui, ui_shown_thread(), true); }

#define CHAT_HOLD 0.15   /* seconds the last thread's conversation stays while the next one's comes */

static char drew_kind;   /* self test: what the focused body drew last: h held, e empty, s placeholders, c content */
char ui_chat_test_drew(void) { return drew_kind; }
void ui_chat_test_reset(void) { drew_kind = 0; }

/* a thread's conversation; in a pane without the focus (focused false) with no terminal */
void ui_conversation_of(cui_ctx *ui, ui_thread *t, bool focused) {
    static int64_t shown;      /* the thread whose conversation the focused view drew last */
    static double switched;    /* when another one was asked for, 0 none */
    const ui_bot *page_bot = focused && !ui_bot_page_drawing() ? ui_bot_page_bot(t) : NULL;
    if (page_bot) { ui_bot_page(ui, t, page_bot); return; }   /* a bot's home: its page (docs/design/bot/page.md) */
    if (focused && !ui_lead_page_drawing() && ui_lead_page_of(t)) { ui_lead_page(ui, t); return; }   /* the main conversation, one that does an item: the project's list of work beside it (plan 30) */
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        header(ui, t);
        kit_separator(ui);
        if (t && ui_lead_page_drawing()) ui_lead_line(ui, t);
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
        ui_thread *subv = t->sub_view && body == t ? model_thread(t->sub_view) : NULL;
        if (t->sub_view && body == t && !subv) t->sub_view = 0;   /* gone */
        if (focused && body == t) { shown = t->id; switched = 0; }
        if (focused) drew_kind = body != t ? 'h' : items_loading ? (cui_time(ui) - t->wait_since >= 0.15 && t->wait_since ? 's' : 'e') : 'c';
        if (body != t) items_loading = false;
        ui_thread *self = t;   /* the composer is always its own */
        t = body;
        /* nothing held (the first look, or the hold ran out): placeholders at once, fading in */
        if (items_loading && !t->wait_since) t->wait_since = KIT_AT_ONCE(cui_time(ui));
        if (focused && self == t) chat_find(ui, t);   /* F3: ⌘F, the conversation's own words */
        cui_rect area = cui_get_rect(ui, cui_make_id(ui, "chat-area"));   /* (last frame's) */
        float area_w = area.w > 0 ? area.w : ui_main_width(ui);
        if (focused) card_area = area;   /* (self test) */
        self->pane_h = area.h;   /* the composer's and the tray's room are parts of it, not of the conversation they squeeze */
        static cui_vec2 seen;   /* the window has another size: what is measured by the pane (the request card's most) is the last frame's yet, so one more */
        const cui_vec2 vp = cui_viewport_size(ui);
        if (vp.x != seen.x || vp.y != seen.y) { seen = vp; cui_request_redraw(ui); }
        /* its sub-agent's conversation (or a thread it drives) beside it, over it when narrow (ui/layout/split.c): opens and
         * closes in 160 ms, laid out at its full width and revealed as it grows; closing, the one it showed stays drawn
         * (sub_was). Per thread: coming to a thread whose panel is open shows it at once (a spring starts where it is asked). */
        if (subv) self->sub_was = subv->id;
        cui_push_id_int(ui, (int)self->id);
        float k = kit_fold_progress(ui, "sub-fold", subv != NULL);
        cui_pop_id(ui);
        ui_thread *subw = subv ? subv : body == self && self->sub_was ? model_thread(self->sub_was) : NULL;
        if (!subw) k = 0;
        else if (k > 0.002f && k < 0.998f) cui_request_wakeup(ui, 1.0f / 60);
        if (focused && k <= 0.002f) sub_items_built = 0;   /* (self test: nothing of it built) */
        float side_w = M.sub_width > 0 ? M.sub_width : roundf(area_w * SUB_SIDE_SHARE), side_most = area_w - SUB_SIDE_REST;
        side_w = fmaxf(SUB_SIDE_W, fminf(side_w, side_most));
        kit_split_begin(ui, &(kit_split_opts){ .box = { .id = "chat-area" }, .total = area_w, .size = side_w, .k = k, .over = area_w < SUB_SIDE_MIN,
                                             .div = KIT_DIV_GRIP, .div_id = "sub-edge", .drag = &M.sub_width, .drag_from = side_w, .drag_min = SUB_SIDE_W,
                                             .drag_max = side_most, .drag_back = true, .drag_round = true, .other = { .clip = true } }, NULL);
        {
            if (kit_split_part(ui, 0)) { cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                /* the scroll state and the items' ids are the thread's own: one "chat" for all of them carried the last
                 * thread's offset into the next, and its items' rects (an item's id is its seq, numbered per thread) gave
                 * the next one's items their heights and its anchor, so a switch landed anywhere, often at the top */
                cui_push_id_int(ui, (int)t->id);
                follow(ui, t);
                cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {   /* the conversation, and over it the way to its end */
                    cui_scroll(ui, .id = "chat", .width = CUI_FILL, .height = CUI_FILL) {
                        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = 24, .pad_y = 24) {
                            cui_column(ui, .width = CUI_FILL, .max_width = UI_CONTENT_WIDTH) {
                                if (items_res && !t->nitems && t->item_count > 0 && body == self && ui_res_failed(ui, items_res, "chat-failed")) {}
                                else if (items_loading) kit_skeleton(ui, "chat-loading", 6, 22, 0, t->wait_since);   /* from 150 ms on; the items' go on from it */
                                else if (!t->nitems && !ui_thread_busy(t))
                                    idle_line(ui, t, t->view_h > 260 ? t->view_h - 48 - 60 : 200);   /* the middle of the page, a little above */
                                cui_selectable(ui, "chat-text", .gap = ITEM_GAP) { items(ui, t); }   /* drag to select, Cmd C to copy */
                                if (body == self) queued_messages(ui, t);
                            }
                        }
                    }
                    cui_pop_id(ui);
                    to_end_button(ui, t);
                }
                cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_x = 24, .pad_bottom = 16, .pad_top = 4) {
                    cui_column(ui, .width = CUI_FILL, .max_width = UI_CONTENT_WIDTH, .gap = 8) {
                        if (body == self && !self->ask_seq) {   /* (in the thread's scope: its "chat" and "chat-text") */
                            cui_push_id_int(ui, (int)t->id);
                            quote_bar(ui, self, cui_get_rect(ui, cui_make_id(ui, "chat")));
                            cui_pop_id(ui);
                        }
                        if (self->wt_state == YC_WT_PREPARING || self->wt_state == YC_WT_FAILED || self->wt_state == YC_WT_MISSING || self->wt_state == YC_WT_SETUP_FAILED) worktree_bar(ui, self);
                        if (self->unresponsive && ui_thread_busy(self)) unresponsive_bar(ui, self);
                        ui_thread *any_kid;
                        behind_shown = self->nbg || self->nagents || driven_kids(self, &any_kid, 1) || bg_ended_shown(self);
                        if (behind_shown) activity_bar(ui, self);
                        ui_group_strip(ui, self, fminf(area_w - 48, UI_CONTENT_WIDTH));   /* plan 26: a project group's members with changes */
                        if (!(self->id > 0 && self->ask_seq)) ui_lead_asks(ui, self);   /* plan 30: what the item it does asks of the person */
                        if (self->id > 0 && self->ask_seq && ui_ask_is_form(self)) ui_question_card(ui, self, focused);   /* questions: a form */
                        else if (self->id > 0 && self->ask_seq) ask_card(ui, self, focused);   /* the composer (its draft kept) comes back once it is answered */
                        else {   /* J53: driven, the person may talk to it too (its driver is told); taken over: it may be given back */
                            if (self->driven) { if (!ui_lead_page_item()) driven_bar(ui, self, false); }   /* (an item's: who had it done is over it) */
                            else if (self->taken_from) taken_bar(ui, self);
                            ui_composer(ui, self);
                        }
                        ui_picture_dialog(ui);   /* (a sent message's picture too, when no composer is built) */
                    }
                }
            }
            kit_split_part_end(ui); }
            if (kit_split_part(ui, 1)) { sub_panel(ui, self, subw); kit_split_part_end(ui); }
        }
        kit_split_end(ui);
    }
}
