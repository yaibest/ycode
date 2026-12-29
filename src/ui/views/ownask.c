/* The request to call one of ycode's own tools (plan 25, docs/design/agent/own-tools.md OT10), inside the request card
 * (views/chat.c ask_card): who is to do what, in words, and every argument the agent gave (client/ownask.h makes the rows;
 * here they get this window's language and what it knows: names, the branch, the project's setup). A title elsewhere (the
 * list's row, a notification, the row once answered) is the same words, short.
 *
 * The arguments come with the summary, whole up to YC_ASK_QUESTIONS; past it from the request's own item, else its start is
 * shown and said to be that. */
#include "ui/views/chat_internal.h"
#include "client/ownask.h"
#include "proto/wtname.h"
#include "ui/settings.h"
#include "ui/term/term.h"
#include "base/util.h"
#include <yyjson.h>
#include <stdlib.h>
#include <string.h>

/* ---- the arguments, parsed once ---- */

#define KEPT 8   /* requests parsed: those waiting in the list, the rows answered in view; the least used goes */
static struct { int64_t thread; int seq; size_t len; unsigned used; yc_own_asked a; yyjson_doc *doc; } kept[KEPT];
static unsigned clock_;
typedef yc_own_asked asked;

static asked read_of(int64_t thread, int seq, const char *title, const char *text, size_t len) {
    int tool = yc_own_titled(title), at = 0;
    if (!tool) return (asked){ 0, false, NULL };
    for (int i = 0; i < KEPT; i++) {
        if (kept[i].used && kept[i].thread == thread && kept[i].seq == seq && kept[i].len == len && kept[i].a.tool == tool) { kept[i].used = ++clock_; return kept[i].a; }
        if (kept[i].used < kept[at].used) at = i;
    }
    yyjson_doc_free(kept[at].doc);
    kept[at].a = yc_own_ask_read(title, text, len, &kept[at].doc);
    kept[at].thread = thread; kept[at].seq = seq; kept[at].len = len;
    kept[at].used = ++clock_;
    return kept[at].a;
}

static asked asked_of(const ui_thread *t) {
    const char *text = t->ask_detail ? t->ask_detail : "";
    asked a = read_of(t->id, t->ask_seq, t->ask_title, text, strlen(text));
    if (!a.tool || a.args) return a;
    for (int i = t->nitems - 1; i >= 0; i--) {   /* the item has it whole; an agent that says no arguments: its call's row */
        const ui_item *it = &t->items[i];
        if (!it->loaded) continue;
        if (a.cut && it->seq == t->ask_seq && it->text.p) return read_of(t->id, it->seq, t->ask_title, it->text.p, it->text.len);
        if (!a.cut && it->kind == IT_TOOL && it->own == a.tool && it->input && (it->status == CUI_TASK_PENDING || it->status == CUI_TASK_RUNNING))
            return read_of(t->id, it->seq, t->ask_title, it->input, strlen(it->input));
    }
    return a;
}

/* ---- in short ---- */

static void kind_words(char *out, size_t cap, const yc_own_ask_short *s) { yc_tr_fmt(out, cap, yc_tr_find(s->kind), 1, (const yc_targ[]){ TS("name", s->tool) }); }

static const char *title_known(void *u, int64_t id) {
    (void)u;
    static char out[200];
    const ui_thread *x = model_thread(id);
    if (!x || !x->title || !*x->title) return NULL;
    yb_snprintf(out, sizeof out, "%.*s", (int)strcspn(x->title, "\n"), x->title);
    return out;
}

static bool short_words(char *out, size_t cap, const asked *a) {
    if (!a->tool) return false;
    yc_own_ask_short s;
    yc_own_ask_short_of(a, &s);
    char kind[120];
    kind_words(kind, sizeof kind, &s);
    if (s.thread) {
        const char *title = title_known(NULL, s.thread);
        if (title) yb_snprintf(s.what, sizeof s.what, "%s", title);
        else TRF(s.what, sizeof s.what, chat_own_nth, TN("n", (int)s.thread));
    }
    if (s.what[0]) TRF(out, cap, chat_own_ask_about, TS("what", kind), TS("name", s.what));
    else yb_snprintf(out, cap, "%s", kind);
    return true;
}

bool ui_own_ask_title(int64_t thread, const ui_item *it, char *out, size_t cap) {
    if (!yc_own_titled(it->title)) return false;
    asked a = read_of(thread, it->seq, it->title, it->text.p ? it->text.p : "", it->text.p ? it->text.len : 0);
    return short_words(out, cap, &a);
}

bool ui_own_ask_short(const ui_thread *t, char *out, size_t cap) {
    if (!t->ask_title || !yc_own_titled(t->ask_title)) return false;
    asked a = asked_of(t);
    return short_words(out, cap, &a);
}

bool ui_own_ask_plain(const ui_thread *t) { return t->ask_title && yc_own_ask_plain(yc_own_titled(t->ask_title)); }

/* ---- each argument ---- */

typedef struct { char label[72]; const char *value; bool named, block, code; int64_t thread; } row;   /* named: the label is the agent's own name for it */
static struct { row r[YC_OWN_ASK_ROWS]; int n; yb_buf said; } B;   /* the rows in words, made again each time they are asked for */
static yc_own_ask_rows R;

static const char *role_known(void *u, const char *id, const char **agent) {
    (void)u;
    const ui_role *r = ui_role_find(id);
    if (r) *agent = r->agent;
    return r ? r->name : NULL;
}
static const char *agent_known(void *u, const char *id) { (void)u; const ui_agent *g = model_agent(id); return g ? g->name : NULL; }
static const char *project_known(void *u, int64_t id) { (void)u; const ui_project *p = id > 0 ? model_project(id) : NULL; return p ? p->name : NULL; }
static const char *mode_known(void *u, const char *id) {
    const ui_thread *t = u;
    for (int c = 0; c < t->nconfigs; c++)
        for (int k = 0; t->configs[c].category && !strcmp(t->configs[c].category, "mode") && k < t->configs[c].nchoices; k++)
            if (!strcmp(t->configs[c].choices[k].value, id)) return yc_tr_core_rot(t->configs[c].names[k]);
    return NULL;
}

static void rows_of(const ui_thread *t, const asked *a) {
    char branch[120], cmd[400];
    bool wait, agreed = false;
    yc_own_ask_know k = { (void *)t, title_known, role_known, agent_known, mode_known, t->agent, NULL, NULL, NULL, false, project_known };
    if (a->tool == YC_OWN_WORKTREE) {
        const char *name = yyjson_get_str(yyjson_obj_get(a->args, "name"));
        yc_wt_branch_name(ui_pref_text(PREF_TEXT_WT_PREFIX), name && *name ? name : t->title && t->title[0] != '\x01' ? t->title : NULL, t->id, branch, sizeof branch);
        k.branch = branch;
        const ui_tree *in = model_tree_at(t);
        const char *of = in ? in->branch : t->branch;
        k.from = of && *of ? of : NULL;
        const ui_project *p = model_project(t->project);
        if (p && ui_term_setup(p->root, cmd, sizeof cmd, &wait, &agreed)) { k.setup = cmd; k.agreed = agreed; }
    }
    yc_own_ask_rows_of(a, &k, &R);
    B.n = R.n;
    B.said.len = 0;
    size_t at[YC_OWN_ASK_ROWS];
    for (int i = 0; i < R.n; i++) {
        const yc_own_ask_row *r = &R.r[i];
        const char *value = R.pool.p + r->at;
        char line[600];
        if (r->text) {
            yc_tr_fmt(line, sizeof line, yc_tr_find(r->text), 1, (const yc_targ[]){ r->thread ? TN("n", atoi(value)) : TS(r->var ? r->var : "", value) });
            value = line;
        } else if (r->path) { ui_home_short(value, line, sizeof line); value = line; }
        B.r[i] = (row){ .named = !r->label, .block = r->block, .code = r->code, .thread = r->thread };
        yb_snprintf(B.r[i].label, sizeof B.r[i].label, "%s", r->label ? yc_tr(yc_tr_find(r->label)) : r->key);
        at[i] = B.said.len;
        yb_buf_append(&B.said, value, strlen(value) + 1);
    }
    for (int i = 0; i < R.n; i++) B.r[i].value = B.said.p + at[i];
}

char *ui_own_ask_words(const ui_thread *t) {
    asked a = asked_of(t);
    if (!a.tool) return NULL;
    if (a.cut) return yb_strdup(t->ask_detail);
    rows_of(t, &a);
    yb_buf b = { 0 };
    for (int i = 0; i < B.n; i++) {
        if (i) yb_buf_puts(&b, "\n");
        yb_buf_puts(&b, B.r[i].label);
        yb_buf_puts(&b, B.r[i].block ? "\n" : "  ");
        yb_buf_puts(&b, B.r[i].value);
    }
    yb_buf_append(&b, "", 1);
    return yb_buf_take(&b);
}

/* ---- in the card ---- */

#define LABEL_W 144.0f   /* "Uncommitted changes" in a line */
static int rows_drawn;   /* self test */
static char drawn[600];
int ui_own_ask_test(const char **words) { *words = drawn; return rows_drawn; }

const char *ui_own_ask_kind(const ui_thread *t, int *icon) {   /* NULL: not one of ycode's tools */
    static char words[120];
    int tool = t->ask_title ? yc_own_titled(t->ask_title) : 0;
    if (!tool) return NULL;
    yc_own_ask_short s;
    yc_own_ask_short_of(&(asked){ tool, false, NULL }, &s);
    *icon = tool == YC_OWN_THREADS || tool == YC_OWN_ROLES || tool == YC_OWN_PROJECTS ? KIT_TK_LIST : tool == YC_OWN_SEARCH ? KIT_TK_SEARCH : tool == YC_OWN_TASK || tool == YC_OWN_TASK_CHECK ? KIT_TK_EXECUTE : tool == YC_OWN_WORKTREE ? KIT_TK_OTHER : tool <= YC_OWN_TELL || tool == YC_OWN_LOOK ? KIT_TK_AGENT : KIT_TK_OTHER;
    kind_words(words, sizeof words, &s);
    return words;
}

void ui_own_ask_body(cui_ctx *ui, ui_thread *t) {
    const kit_palette *p = kit_pal();
    asked a = asked_of(t);
    if (a.cut) {   /* longer than what is here: its start, and that it is only that */
        kit_text(ui, TR(chat_own_ask_cut), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        cui_box(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 7, .radius = 6, .bg = kit_over(p->popup_bg, p->hover)) {
            kit_text(ui, t->ask_detail, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
        }
        return;
    }
    rows_of(t, &a);
    rows_drawn = B.n;
    size_t at = 0;
    drawn[0] = 0;
    int lines = 0;
    while (lines < B.n && !B.r[lines].block) lines++;
    for (int i = 0; i < B.n; i++) if (at < sizeof drawn) at += (size_t)yb_snprintf(drawn + at, sizeof drawn - at, "%s=%s|", B.r[i].label, B.r[i].value);
    cui_column(ui, .width = CUI_FILL, .gap = 4) {   /* close together: in a low window the task's start is seen under them */
        for (int i = 0; i < lines; i++) {
            const row *r = &B.r[i];
            const char *value = r->value;
            cui_push_id_int(ui, i);
            cui_row(ui, .width = CUI_FILL, .gap = 10) {
                cui_box(ui, .width = CUI_PX(LABEL_W), .pad_top = r->thread ? 4 : 0) { kit_text(ui, r->label, .small = true, .tone = KIT_TONE_MUTED, .mono = r->named, .fill = true, .anywhere = true); }
                cui_box(ui, .width = CUI_FILL) {
                    if (r->thread) ui_own_thread_row(ui, t, r->thread, value);
                    else kit_text(ui, value, .small = true, .tone = KIT_TONE_TEXT, .fill = true, .anywhere = true);
                }
            }
            cui_pop_id(ui);
        }
    }
    for (int i = lines; i < B.n; i++) {
        const row *r = &B.r[i];
        const char *value = r->value;
        cui_push_id_int(ui, i);
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, r->label, .small = true, .tone = KIT_TONE_MUTED, .mono = r->named, .nowrap = true);
            cui_box(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 7, .radius = 6, .bg = kit_over(p->popup_bg, p->hover)) {
                if (r->named || r->code) { cui_selectable(ui, "value") { kit_text(ui, value, .small = true, .mono = true, .fill = true, .anywhere = true); } }
                else ui_markdown_text(ui, "text", value, t->root, false);
            }
        }
        cui_pop_id(ui);
    }
    const ui_agent *g = t->agent ? model_agent(t->agent) : NULL;
    if (a.tool == YC_OWN_WORKTREE && g && g->driver && !strcmp(g->driver, "claude")) kit_text(ui, TR(chat_own_ask_then), .small = true, .tone = KIT_TONE_DIM, .fill = true);
}
