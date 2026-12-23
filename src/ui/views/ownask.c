/* The request to call one of ycode's own tools (plan 25, docs/design/agent/own-tools.md OT10), inside the request card
 * (views/chat.c ask_card): who is to do what, in words, and every argument the agent gave. The rows are made by going
 * through the arguments themselves, so one this file has no words for is there under its own name: nobody allows an
 * argument they were not shown. What the arguments leave out and matters (where the work goes, the branch, the project's
 * setup) has a row too. A title elsewhere (the list's row, a notification, the row once answered) is the same words, short.
 *
 * The arguments come with the summary, whole up to YC_ASK_QUESTIONS; past it from the request's own item, else its start is
 * shown and said to be that. */
#include "ui/views/chat_internal.h"
#include "client/owntool.h"
#include "proto/wtname.h"
#include "ui/settings.h"
#include "ui/term/term.h"
#include "base/util.h"
#include <yyjson.h>
#include <stdlib.h>
#include <string.h>

/* ---- the arguments, parsed once ---- */

#define KEPT 8   /* requests parsed: those waiting in the list, the rows answered in view; the least used goes */
static struct { int64_t thread; int seq; size_t len; unsigned used; int tool; bool cut; yyjson_doc *doc; } kept[KEPT];
static unsigned clock_;
typedef struct { int tool; bool cut; yyjson_val *args; } asked;   /* args NULL: none given, or (cut) not here whole */

static asked read_of(int64_t thread, int seq, const char *title, const char *text, size_t len) {
    asked a = { yc_own_titled(title), false, NULL };
    if (!a.tool) return a;
    int at = 0;
    for (int i = 0; i < KEPT; i++) {
        if (kept[i].used && kept[i].thread == thread && kept[i].seq == seq && kept[i].len == len && kept[i].tool == a.tool) { at = i; goto have; }
        if (kept[i].used < kept[at].used) at = i;
    }
    yyjson_doc_free(kept[at].doc);
    const char *json = text;   /* (Claude Code's reason may come first, then a blank line) */
    if (json && len && *json != '{') { json = strstr(text, "\n\n{"); if (json) json += 2; }
    size_t n = json ? len - (size_t)(json - text) : 0;
    kept[at].doc = n ? yyjson_read(json, n, 0) : NULL;
    kept[at].cut = n && !kept[at].doc;
    kept[at].thread = thread; kept[at].seq = seq; kept[at].len = len; kept[at].tool = a.tool;
have:
    kept[at].used = ++clock_;
    a.cut = kept[at].cut;
    a.args = yyjson_doc_get_root(kept[at].doc);
    if (!yyjson_is_obj(a.args)) a.args = NULL;
    return a;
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

static const int KIND[YC_OWN_COUNT] = {
    [YC_OWN_READ] = TR_chat_own_ask_read, [YC_OWN_START] = TR_chat_own_ask_start, [YC_OWN_SEND] = TR_chat_own_ask_send, [YC_OWN_WAIT] = TR_chat_own_ask_wait,
    [YC_OWN_STOP] = TR_chat_own_ask_stop, [YC_OWN_TELL] = TR_chat_own_ask_tell, [YC_OWN_THREADS] = TR_chat_own_ask_threads, [YC_OWN_ROLES] = TR_chat_own_ask_roles,
    [YC_OWN_PROJECTS] = TR_chat_own_ask_projects, [YC_OWN_WORKTREE] = TR_chat_own_ask_worktree,
};

static void kind_words(char *out, size_t cap, int tool) {
    if (KIND[tool]) yb_snprintf(out, cap, "%s", yc_tr(KIND[tool]));
    else TRF(out, cap, chat_own_ask_other, TS("name", yc_own_name(tool)));
}

static const char *str(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }

static void title_of(char *out, size_t cap, int64_t id) {
    const ui_thread *x = model_thread(id);
    if (x && x->title && *x->title) yb_snprintf(out, cap, "%.*s", (int)strcspn(x->title, "\n"), x->title);
    else TRF(out, cap, chat_own_nth, TN("n", (int)id));
}

static bool short_words(char *out, size_t cap, const asked *a) {
    if (!a->tool) return false;
    char kind[120], what[200] = "";
    kind_words(kind, sizeof kind, a->tool);
    int64_t id = yyjson_get_sint(yyjson_obj_get(a->args, "thread_id"));
    const char *said = a->tool == YC_OWN_START ? str(a->args, "task") : a->tool == YC_OWN_WORKTREE || !id ? str(a->args, "name") : "";
    said += strspn(said, " \n\r\t");
    if (id > 0) title_of(what, sizeof what, id);
    else yb_snprintf(what, sizeof what, "%.*s", (int)strcspn(said, "\r\n"), said);
    if (*what) TRF(out, cap, chat_own_ask_about, TS("what", kind), TS("name", what));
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

bool ui_own_ask_plain(const ui_thread *t) {   /* it only looks, or stops a turn that can be seen: its short words say all of it */
    int tool = t->ask_title ? yc_own_titled(t->ask_title) : 0;
    return tool == YC_OWN_READ || tool == YC_OWN_WAIT || tool == YC_OWN_THREADS || tool == YC_OWN_ROLES || tool == YC_OWN_PROJECTS || tool == YC_OWN_STOP || tool == YC_OWN_AUTOS;
}

/* ---- each argument ---- */

#define ROWS 32          /* arguments with a row each; past it the whole of them as the agent wrote it */
#define LONG_VALUE 120   /* bytes: a value longer, or with a line break, is a block under its name */

typedef struct { char label[72]; bool named, block; size_t at; int64_t thread; } row;   /* named: the label is the agent's own name for it; at: its value in the pool */
static struct { row r[ROWS]; int n; yb_buf pool; } B;   /* made again each time it is asked for, its memory kept */

static void put(const char *label, bool named, const char *value, bool block, int64_t thread) {
    if (B.n == ROWS) return;
    row *r = &B.r[B.n++];
    yb_snprintf(r->label, sizeof r->label, "%s", label);
    r->named = named;
    r->block = block;
    r->thread = thread;
    r->at = B.pool.len;
    yb_buf_append(&B.pool, value, strlen(value) + 1);
}
static void say(int label, const char *value) { put(yc_tr(label), false, value, false, 0); }

/* who does it: the role or the agent, its model, its effort, as given */
static void put_who(const ui_thread *t, yyjson_val *a) {
    const char *role = str(a, "role"), *agent = str(a, "agent"), *more[3] = { "", str(a, "model"), str(a, "effort") };
    const ui_role *r = *role ? ui_role_find(role) : NULL;
    const ui_agent *g = *agent ? model_agent(agent) : !*role && t->agent ? model_agent(t->agent) : r || !*role ? NULL : model_agent(role);
    const char *first = r ? r->name : *role ? (g ? g->name : role) : g ? g->name : *agent ? agent : t->agent ? t->agent : "";
    const ui_agent *on = r && !*agent && r->agent[0] ? model_agent(r->agent) : NULL;   /* (what the role runs on) */
    if (*role && *agent) more[0] = g ? g->name : agent;
    else if (on) more[0] = on->name;
    char who[400];
    size_t n = (size_t)yb_snprintf(who, sizeof who, "%s", first);
    for (int i = 0; i < 3 && n < sizeof who; i++) if (*more[i]) n += (size_t)yb_snprintf(who + n, sizeof who - n, " \xc2\xb7 %s", more[i]);
    say(TR_chat_own_ask_who, who);
}

static void put_mode(const ui_thread *t, yyjson_val *a) {
    const char *mode = str(a, "mode"), *name = mode;
    if (!*mode) { say(TR_chat_own_ask_mode, TR(chat_own_ask_mode_same)); return; }
    for (int c = 0; c < t->nconfigs; c++)
        for (int k = 0; t->configs[c].category && !strcmp(t->configs[c].category, "mode") && k < t->configs[c].nchoices; k++)
            if (!strcmp(t->configs[c].choices[k].value, mode)) name = yc_tr_core_rot(t->configs[c].names[k]);
    say(TR_chat_own_ask_mode, name);
}

static void put_where(yyjson_val *a) {
    yyjson_val *w = yyjson_obj_get(a, "worktree");
    char path[300];
    if (yyjson_is_str(w)) { ui_home_short(yyjson_get_str(w), path, sizeof path); say(TR_chat_own_ask_where, path); }
    else if (!w && *str(a, "role")) say(TR_chat_own_ask_where, TR(chat_own_ask_where_role));
    else say(TR_chat_own_ask_where, w && !yyjson_get_bool(w) ? TR(chat_own_ask_where_folder) : TR(chat_own_ask_where_new));
}

/* create_worktree: its branch, where it starts, the changes, the setup, what comes after */
static void put_tree(const ui_thread *t, yyjson_val *a) {
    char branch[120], line[600];
    const char *name = str(a, "name"), *base = str(a, "base");
    yc_wt_branch_name(ui_pref_text(PREF_TEXT_WT_PREFIX), *name ? name : t->title && t->title[0] != '\x01' ? t->title : NULL, t->id, branch, sizeof branch);
    say(TR_chat_own_ask_branch, branch);
    const ui_tree *in = model_tree_at(t);
    if (*base) say(TR_chat_own_ask_base, base);
    else {
        const char *of = in ? in->branch : t->branch;
        if (of && *of) TRF(line, sizeof line, chat_own_ask_base_now, TS("branch", of));
        else yb_snprintf(line, sizeof line, "%s", TR(chat_own_ask_base_head));
        say(TR_chat_own_ask_base, line);
    }
    say(TR_chat_own_ask_carry, yyjson_get_bool(yyjson_obj_get(a, "carry")) ? TR(chat_own_ask_carry_yes) : TR(chat_own_ask_carry_no));
    const ui_project *p = model_project(t->project);
    char cmd[400];
    bool wait, agreed;
    if (p && ui_term_setup(p->root, cmd, sizeof cmd, &wait, &agreed)) {
        if (agreed) TRF(line, sizeof line, chat_own_ask_setup_runs, TS("command", cmd));
        else TRF(line, sizeof line, chat_own_ask_setup_not, TS("command", cmd));
        say(TR_chat_own_ask_setup, line);
    }
}

static const struct { const char *key; int label; } LABELS[] = {
    { "thread_id", TR_chat_own_ask_thread }, { "task", TR_chat_own_ask_task }, { "message", TR_chat_own_ask_message }, { "project", TR_chat_own_ask_project },
    { "notify", TR_chat_own_ask_notify }, { "steer", TR_chat_own_ask_steer }, { "reply_to", TR_chat_own_ask_reply_to },
};

static bool said_already(int tool, const char *key) {   /* by the rows above */
    static const char *const start[] = { "role", "agent", "model", "effort", "mode", "worktree" }, *const tree[] = { "name", "base", "carry" };
    if (tool == YC_OWN_START) for (int i = 0; i < 6; i++) if (!strcmp(key, start[i])) return true;
    if (tool == YC_OWN_WORKTREE) for (int i = 0; i < 3; i++) if (!strcmp(key, tree[i])) return true;
    return false;
}

static void args_of(const ui_thread *t, const asked *a) {
    B.n = 0;
    B.pool.len = 0;
    if (a->tool == YC_OWN_START && a->args) { put_who(t, a->args); put_mode(t, a->args); put_where(a->args); }
    if (a->tool == YC_OWN_WORKTREE && !a->cut) put_tree(t, a->args);
    size_t i, n;
    yyjson_val *k, *v;
    if (yyjson_obj_size(a->args) > ROWS - 8) {   /* (no tool of ycode's has so many) */
        char *all = yyjson_val_write(a->args, YYJSON_WRITE_PRETTY, NULL);
        put(TR(chat_own_ask_all), false, all ? all : "", true, 0);
        free(all);
        return;
    }
    yyjson_obj_foreach(a->args, i, n, k, v) {
        const char *key = yyjson_get_str(k);
        if (said_already(a->tool, key)) continue;
        int label = 0;
        for (size_t j = 0; j < sizeof LABELS / sizeof LABELS[0]; j++) if (!strcmp(LABELS[j].key, key)) label = LABELS[j].label;
        int64_t id = !strcmp(key, "thread_id") ? yyjson_get_sint(v) : 0;
        char *json = NULL, title[200];
        const char *value;
        if (id > 0) { title_of(title, sizeof title, id); value = title; }
        else if (yyjson_is_str(v)) value = yyjson_get_str(v);
        else if (yyjson_is_bool(v)) value = yyjson_get_bool(v) ? TR(chat_own_ask_yes) : TR(chat_own_ask_no);
        else value = json = yyjson_val_write(v, 0, NULL);
        if (!value) value = "";
        bool words = !strcmp(key, "task") || !strcmp(key, "message");
        put(label ? yc_tr(label) : key, !label, value, words || strlen(value) > LONG_VALUE || strchr(value, '\n'), id > 0 ? id : 0);
        free(json);
    }
}

/* what fits a line first, then what may be long: an argument is not to be found only by scrolling past the task */
static void rows_of(const ui_thread *t, const asked *a) {
    args_of(t, a);
    row all[ROWS];
    int n = 0;
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < B.n; i++) if (B.r[i].block == (pass == 1)) all[n++] = B.r[i];
    memcpy(B.r, all, sizeof all[0] * (size_t)n);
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
        yb_buf_puts(&b, B.pool.p + B.r[i].at);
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
    *icon = tool == YC_OWN_THREADS || tool == YC_OWN_ROLES || tool == YC_OWN_PROJECTS ? KIT_TK_LIST : tool == YC_OWN_WORKTREE ? KIT_TK_OTHER : tool <= YC_OWN_TELL ? KIT_TK_AGENT : KIT_TK_OTHER;
    kind_words(words, sizeof words, tool);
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
    for (int i = 0; i < B.n; i++) if (at < sizeof drawn) at += (size_t)yb_snprintf(drawn + at, sizeof drawn - at, "%s=%s|", B.r[i].label, B.pool.p + B.r[i].at);
    cui_column(ui, .width = CUI_FILL, .gap = 4) {   /* close together: in a low window the task's start is seen under them */
        for (int i = 0; i < lines; i++) {
            const row *r = &B.r[i];
            const char *value = B.pool.p + r->at;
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
        const char *value = B.pool.p + r->at;
        cui_push_id_int(ui, i);
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            kit_text(ui, r->label, .small = true, .tone = KIT_TONE_MUTED, .mono = r->named, .nowrap = true);
            cui_box(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 7, .radius = 6, .bg = kit_over(p->popup_bg, p->hover)) {
                if (r->named) { cui_selectable(ui, "value") { kit_text(ui, value, .small = true, .mono = true, .fill = true, .anywhere = true); } }
                else ui_markdown_text(ui, "text", value, t->root, false);
            }
        }
        cui_pop_id(ui);
    }
    const ui_agent *g = t->agent ? model_agent(t->agent) : NULL;
    if (a.tool == YC_OWN_WORKTREE && g && g->driver && !strcmp(g->driver, "claude")) kit_text(ui, TR(chat_own_ask_then), .small = true, .tone = KIT_TONE_DIM, .fill = true);
}
