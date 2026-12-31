#include "base/util.h"
#include "ui/model.h"
#include "ui/desk/desk.h"
#include "proto/link.h"
#include "proto/route.h"
#include "ui/env.h"
#include "ui/term/term.h"
#include "proto/items.h"
#include "client/res.h"
#include "client/owntool.h"
#include "client/msgcard.h"
#include "text/searchmatch.h"
#include "ui/ui_internal.h"
#include "ui/desk/rtools.h"
#include "ui/servers.h"
#include "os/wake.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

ui_model M = { .diff_selected = -1, .sidebar_shown = true, .active_tab = -1, .threads_open = true };

/* ---- drafts ---- */

static ui_thread *drafts[UI_DRAFTS];
static int ndrafts;

ui_thread *model_draft(int64_t project, bool make) {
    for (int i = 0; i < ndrafts; i++) if (drafts[i]->project == project) return drafts[i];
    ui_project *p = make ? model_project(project) : NULL;
    if (!p) return NULL;
    if (ndrafts == UI_DRAFTS) {   /* B5: said, not silent (once in a while: a view asks every frame) */
        static double told;
        if (yb_now() - told > 3) { told = yb_now(); yb_replace(&M.toast_text, TR(drafts_too_many)); M.toast_tone = 2; }
        return NULL;
    }
    ui_thread *d = calloc(1, sizeof *d);
    if (!d) abort();
    d->is_draft = true;
    d->project = project;
    d->root = p->root;   /* the project's folder until it is sent (a worktree is made then) */
    d->at_bottom = true;
    drafts[ndrafts++] = d;
    return d;
}

static void free_thread(ui_thread *t);

void model_draft_drop(int64_t project) {
    for (int i = 0; i < ndrafts; i++)
        if (drafts[i]->project == project) {
            free_thread(drafts[i]);
            drafts[i] = drafts[--ndrafts];
            return;
        }
}

bool model_draft_written(int64_t project) {
    ui_thread *d = model_draft(project, false);
    return d && (ui_draft_has(d) || d->nattach || d->nquotes);
}

/* S3: thread id -> the thread (the list's and the sub-agents'), open addressing; grows at half full, so it never fills.
 * A removed one leaves a tombstone (TH_GONE), reused by an insert, cleared when the table is made again */
#define TH_GONE ((ui_thread *)1)
static struct { ui_thread **slot; int cap, used; } TH;   /* used: live and tombstones */

static unsigned th_hash(int64_t id) { uint64_t h = (uint64_t)id * 0x9E3779B97F4A7C15ull; return (unsigned)(h >> 32); }

static void th_put(ui_thread *t);

static void th_grow(void) {
    ui_thread **old = TH.slot;
    int n = TH.cap, live = 0;
    for (int i = 0; i < n; i++) live += old[i] && old[i] != TH_GONE;
    TH.cap = !TH.cap ? 256 : live * 4 >= TH.cap ? TH.cap * 2 : TH.cap;   /* mostly tombstones: the same size, cleared */
    TH.slot = calloc((size_t)TH.cap, sizeof *TH.slot);
    if (!TH.slot) abort();   /* small: fatal when it fails */
    TH.used = 0;
    for (int i = 0; i < n; i++) if (old[i] && old[i] != TH_GONE) th_put(old[i]);
    free(old);
}

static void th_put(ui_thread *t) {
    if ((TH.used + 1) * 2 > TH.cap) th_grow();
    unsigned mask = (unsigned)TH.cap - 1, i = th_hash(t->id) & mask;
    while (TH.slot[i] && TH.slot[i] != TH_GONE) i = (i + 1) & mask;
    if (!TH.slot[i]) TH.used++;
    TH.slot[i] = t;
}

static void th_drop(int64_t id) {
    if (!TH.cap) return;
    unsigned mask = (unsigned)TH.cap - 1;
    for (unsigned i = th_hash(id) & mask; TH.slot[i]; i = (i + 1) & mask)
        if (TH.slot[i] != TH_GONE && TH.slot[i]->id == id) { TH.slot[i] = TH_GONE; return; }
}

char *ui_draft(ui_thread *t) {
    if (!t->draft_buf) { t->draft_buf = calloc(1, UI_DRAFT_CAP); if (!t->draft_buf) abort(); }   /* small: fatal when it fails */
    return t->draft_buf;
}

bool ui_draft_has(const ui_thread *t) { return t->draft_buf && t->draft_buf[0]; }

const char *ui_draft_text(const ui_thread *t) { return t->draft_buf ? t->draft_buf : ""; }

ui_thread *model_thread(int64_t id) {
    if (id <= 0 || !TH.cap) return NULL;
    unsigned mask = (unsigned)TH.cap - 1;
    for (unsigned i = th_hash(id) & mask; TH.slot[i]; i = (i + 1) & mask)
        if (TH.slot[i] != TH_GONE && TH.slot[i]->id == id) return TH.slot[i];
    return NULL;
}

ui_thread *model_sub_thread(int64_t parent, int seq) {
    for (int i = 0; i < M.nsubs; i++) if (M.subs[i]->parent == parent && M.subs[i]->parent_seq == seq) return M.subs[i];
    return NULL;
}

/* the project the sidebar is about: the selected thread's, else the one picked last, else the first */
ui_project *model_current_project(void) {
    ui_thread *t = M.selected > 0 ? model_thread(M.selected) : NULL;
    if (t) return model_project(t->project);
    ui_project *p = M.current_project ? model_project(M.current_project) : NULL;
    return p ? p : M.nprojects ? &M.projects[0] : NULL;
}


/* the project whose list the window is at: the one whose list has the conversation shown (the core's t->home), not always the one
 * whose folder is shown: what a project group sent into a member stays among the group's while its files are the member's */
ui_project *ui_list_project(void) {
    const ui_thread *t = M.selected > 0 ? model_thread(M.selected) : NULL;
    const int64_t at = !t ? 0 : t->home ? t->home : ui_lead_page_of(t);
    ui_project *p = at ? model_project(at) : NULL;
    return p ? p : model_current_project();
}

ui_project *model_project(int64_t id) {
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].id == id) return &M.projects[i];
    return NULL;
}

const ui_agent *model_agent(const char *id) {
    for (int i = 0; i < M.nagents; i++) if (id && !strcmp(M.agents[i].id, id)) return &M.agents[i];
    return NULL;
}

ui_auth *model_auth(const char *agent, bool make) {
    for (int i = 0; i < UI_AUTHS; i++) if (M.auths[i].agent && !strcmp(M.auths[i].agent, agent)) return &M.auths[i];
    if (!make) return NULL;
    int at = 0;
    while (at < UI_AUTHS && M.auths[at].agent) at++;
    if (at == UI_AUTHS) {   /* full: the first goes */
        ui_auth *o = &M.auths[0];
        free(o->agent); free(o->email); free(o->plan); free(o->method); free(o->expires); free(o->url); free(o->user_code); free(o->error);
        memmove(&M.auths[0], &M.auths[1], sizeof M.auths[0] * (UI_AUTHS - 1));
        at = UI_AUTHS - 1;
    }
    memset(&M.auths[at], 0, sizeof M.auths[at]);
    M.auths[at].agent = yb_strdup(agent);
    return &M.auths[at];
}

const char *model_agent_brand(const char *id) {
    const ui_agent *a = id ? model_agent(id) : NULL;
    return a && a->brand ? a->brand : id;
}

static ui_item *thread_item(ui_thread *t, int seq, bool create) {
    /* items arrive in seq order, so the match is almost always near the end */
    for (int i = t->nitems - 1; i >= 0; i--) {
        if (t->items[i].seq == seq) return &t->items[i];
        if (t->items[i].seq < seq) break;
    }
    if (!create) return NULL;
    if (t->nitems == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 32;
        t->items = realloc(t->items, sizeof(ui_item) * (size_t)t->cap);
    }
    /* insert keeping seq order */
    int at = t->nitems;
    while (at > 0 && t->items[at - 1].seq > seq) at--;
    memmove(&t->items[at + 1], &t->items[at], sizeof(ui_item) * (size_t)(t->nitems - at));
    t->nitems++;
    ui_item *it = &t->items[at];
    memset(it, 0, sizeof *it);
    it->seq = seq;
    return it;
}

static void free_configs(ui_thread *t) {
    for (int i = 0; i < t->nconfigs; i++) {
        ui_config *c = &t->configs[i];
        free(c->id); free(c->name); free(c->category); free(c->current);
        for (int k = 0; k < c->nchoices; k++) { free(c->choices[k].value); free(c->choices[k].name); free(c->choices[k].description); }
        free(c->choices); free(c->names);
    }
    free(t->configs);
    t->configs = NULL;
    t->nconfigs = 0;
}

static void free_queue(ui_thread *t) {
    for (int i = 0; i < t->nqueue; i++) { free(t->queue[i].text); free(t->queue[i].files); free(t->queue[i].cards); }
    free(t->queue);
    t->queue = NULL;
    t->nqueue = 0;
}

static void parse_queue(ui_thread *t, const char *json) {
    free_queue(t);
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d), *q;
    size_t i, n;
    if (yyjson_is_arr(arr) && yyjson_arr_size(arr)) {
        t->queue = calloc(yyjson_arr_size(arr), sizeof *t->queue);
        if (!t->queue) abort();
        yyjson_arr_foreach(arr, i, n, q) {
            const char *text = yyjson_get_str(yyjson_obj_get(q, "text"));
            if (!text) continue;
            struct ui_queued *k = &t->queue[t->nqueue++];
            k->id = (int)yyjson_get_int(yyjson_obj_get(q, "id"));
            k->text = yb_strdup(text);
            k->files = yb_strdup(yyjson_get_str(yyjson_obj_get(q, "files")));
            yyjson_val *cards = yyjson_obj_get(q, "cards");
            if (yyjson_is_str(cards)) {   /* read once, when they come: drawn every frame */
                yc_card_view *c = calloc(YC_CARDS_MAX, sizeof *c);
                if (!c) abort();
                k->ncards = yc_cards_read(yyjson_get_str(cards), yyjson_get_len(cards), strlen(text), c, YC_CARDS_MAX);
                if (k->ncards) k->cards = c; else free(c);
            }
        }
    }
    yyjson_doc_free(d);
}

static void free_commands(ui_thread *t) {
    for (int i = 0; i < t->ncmds; i++) { free(t->cmds[i].name); free(t->cmds[i].description); free(t->cmds[i].hint); }
    free(t->cmds);
    t->cmds = NULL;
    t->ncmds = 0;
}

void model_commands(ui_thread *t, const char *json) {
    static const char *const groups[] = { "ycode", "builtin", "project", "user", "skill", "plugin", "other" };
    free_commands(t);
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d);
    if (yyjson_is_arr(arr) && yyjson_arr_size(arr)) {
        t->cmds = calloc(yyjson_arr_size(arr), sizeof *t->cmds);
        if (!t->cmds) abort();
        size_t i, n;
        yyjson_val *c;
        yyjson_arr_foreach(arr, i, n, c) {
            const char *name = yyjson_get_str(yyjson_obj_get(c, "name")), *group = yyjson_get_str(yyjson_obj_get(c, "group"));
            if (!name || !*name) continue;
            ui_command *k = &t->cmds[t->ncmds++];
            k->name = yb_strdup(name);
            k->description = yb_strdup(yyjson_get_str(yyjson_obj_get(c, "description")));
            k->hint = yb_strdup(yyjson_get_str(yyjson_obj_get(c, "hint")));
            k->group = UI_CMD_OTHER;
            for (int g = 0; group && g < UI_CMD_GROUPS; g++) if (!strcmp(group, groups[g])) k->group = g;
        }
    }
    yyjson_doc_free(d);
}

const ui_command *model_command(const ui_thread *t, const char *name, size_t n) {
    for (int i = 0; i < t->ncmds; i++) if (strlen(t->cmds[i].name) == n && !strncmp(t->cmds[i].name, name, n)) return &t->cmds[i];
    return NULL;
}

static const char *js(yyjson_val *o, const char *k) {
    yyjson_val *v = yyjson_obj_get(o, k);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}

static void parse_configs(ui_thread *t, const char *json);

/* a draft has no session: its agent's options last reported stand for them; a choice made in the draft
 * stays when they come again (another version, the same agent) as long as the value is still offered */
void model_draft_configs(ui_thread *d, const char *json) {
    char *ids[16], *vals[16];
    int n = 0;
    for (int i = 0; i < d->nconfigs && n < 16; i++)
        if (d->configs[i].id && d->configs[i].current) { ids[n] = yb_strdup(d->configs[i].id); vals[n++] = yb_strdup(d->configs[i].current); }
    parse_configs(d, json);
    for (int i = 0; i < d->nconfigs; i++) {
        ui_config *c = &d->configs[i];
        for (int k = 0; k < n; k++) {
            if (!c->id || strcmp(c->id, ids[k])) continue;
            for (int q = 0; q < c->nchoices; q++)
                if (!strcmp(c->choices[q].value, vals[k])) { c->selected = q; yb_replace(&c->current, vals[k]); }
        }
    }
    for (int k = 0; k < n; k++) { free(ids[k]); free(vals[k]); }
}

char *model_draft_choices(const ui_thread *d) {
    const ui_bot *hb = d->is_draft ? ui_bot_page_bot(d) : NULL;
    bool bot_home = hb && !hb->home_thread;   /* docs/design/bot/page.md: a bot's draft with no main conversation makes it */
    const ui_project *dp = d->is_draft ? model_project(d->project) : NULL;
    bool own = dp && dp->bot && d->draft_agent_own && d->agent;   /* P5b: the bot on the agent picked */
    const bool keeps = d->is_draft && d->draft_keeps;   /* plan 30: its project's main conversation */
    if (!d->nconfigs && !d->role && !bot_home && !own && !keeps && !d->auto_approve && !strchr(ui_draft((ui_thread *)d), '@')) return NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(doc);
    if (bot_home) yyjson_mut_obj_add_bool(doc, o, "bot_home", true);
    if (keeps) yyjson_mut_obj_add_bool(doc, o, "keeps", true);
    if (own) yyjson_mut_obj_add_strcpy(doc, o, "bot_agent", d->agent);
    if (d->role) yyjson_mut_obj_add_strcpy(doc, o, "role", d->role);   /* batch 8: the draft's executor a role */
    char *named = d->is_draft ? ui_named_in(ui_draft((ui_thread *)d)) : NULL;   /* J10: the roles its first message names */
    if (named) { yyjson_mut_obj_add_strcpy(doc, o, "named", named); free(named); }
    for (int i = 0; i < d->nconfigs; i++)
        if (d->configs[i].id && d->configs[i].current) yyjson_mut_obj_add_strcpy(doc, o, d->configs[i].id, d->configs[i].current);
    if (d->auto_approve) yyjson_mut_obj_add_str(doc, o, YC_AUTO_OPTION, "1");   /* batch 15 AA3: the core's, taken out before the agent sees it */
    yyjson_mut_doc_set_root(doc, o);
    char *json = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return json;
}

static void free_agents(ui_thread *t) {
    for (int k = 0; k < t->nagents; k++) { free(t->agents[k].what); free(t->agents[k].step); }
    t->nagents = t->agents_running = 0;
}

/* EV_SUMMARY's blob (msg.h): the background tasks' lines into bg, the sub-agents' ("@...") into agents */
static void summary_tasks(ui_thread *t, const char *blob, size_t n) {
    free_agents(t);
    yb_buf bg = { 0 }, ended = { 0 };
    t->nbg = t->nbg_ended = 0;
    for (size_t at = 0; blob && at < n;) {
        const char *line = blob + at, *end = memchr(line, '\n', n - at);
        size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        if (!len) continue;
        if (line[0] == '!') { yb_buf_append(&ended, line + 1, len - 1); yb_buf_puts(&ended, "\n"); t->nbg_ended++; continue; }
        if (line[0] != '@') { yb_buf_append(&bg, line, len); yb_buf_puts(&bg, "\n"); t->nbg++; continue; }
        if (t->nagents == YC_SUBAGENTS) continue;
        char *copy = yb_strndup(line + 1, len - 1), *f[9] = { 0 }, *c = copy;
        for (int k = 0; k < 9 && c; k++) { f[k] = c; c = strchr(c, '\t'); if (c) *c++ = 0; }
        if (f[7]) {
            ui_subagent *a = &t->agents[t->nagents++];
            a->seq = atoi(f[0]);
            a->status = atoi(f[1]);
            a->started = (double)strtoll(f[2], NULL, 10) / 1000.0;
            a->ended = (double)strtoll(f[3], NULL, 10) / 1000.0;
            a->steps = atoi(f[4]);
            a->tokens = atoi(f[5]);
            a->what = yb_strdup(f[6]);
            a->step = yb_strdup(f[7]);
            a->thread = f[8] ? strtoll(f[8], NULL, 10) : 0;
            t->agents_running += a->ended <= 0;
        }
        free(copy);
    }
    free(t->bg);
    t->bg = bg.len ? yb_buf_take(&bg) : (yb_buf_free(&bg), NULL);
    free(t->bg_ended);
    t->bg_ended = ended.len ? yb_buf_take(&ended) : (yb_buf_free(&ended), NULL);
}

static void parse_configs(ui_thread *t, const char *json) {
    free_configs(t);
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d);
    if (!yyjson_is_arr(arr)) { yyjson_doc_free(d); return; }
    t->configs = calloc(yyjson_arr_size(arr) + 1, sizeof(ui_config));
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(arr, i, n, o) {
        const char *type = js(o, "type");
        if (type && strcmp(type, "select")) continue;
        ui_config *c = &t->configs[t->nconfigs++];
        c->id = yb_strdup(js(o, "id"));
        c->name = yb_strdup(js(o, "name") ? js(o, "name") : js(o, "id"));
        c->category = yb_strdup(js(o, "category"));
        yyjson_val *cur = yyjson_obj_get(o, "currentValue");
        c->current = yb_strdup(yyjson_is_str(cur) ? yyjson_get_str(cur) : NULL);
        yyjson_val *opts = yyjson_obj_get(o, "options");
        /* options may be flat, or grouped as [{group, name, options: [...]}] */
        size_t cap = 0, j, m;
        yyjson_val *x;
        yyjson_arr_foreach(opts, j, m, x) {
            yyjson_val *sub = yyjson_obj_get(x, "options");
            cap += yyjson_is_arr(sub) ? yyjson_arr_size(sub) : 1;
        }
        c->choices = calloc(cap + 1, sizeof(ui_choice));
        c->names = calloc(cap + 1, sizeof(char *));
        c->selected = -1;
        yyjson_arr_foreach(opts, j, m, x) {
            yyjson_val *sub = yyjson_obj_get(x, "options");
            size_t q, qn;
            yyjson_val *y;
            if (yyjson_is_arr(sub)) {
                yyjson_arr_foreach(sub, q, qn, y) {
                    ui_choice *ch = &c->choices[c->nchoices];
                    ch->value = yb_strdup(js(y, "value"));
                    ch->name = yb_strdup(js(y, "name") ? js(y, "name") : js(y, "value"));
                    if (!ch->value) { free(ch->name); ch->name = NULL; continue; }
                    ch->description = yb_strdup(js(y, "description"));
                    c->names[c->nchoices] = ch->name;
                    if (c->current && !strcmp(c->current, ch->value)) c->selected = c->nchoices;
                    c->nchoices++;
                }
            } else {
                ui_choice *ch = &c->choices[c->nchoices];
                ch->value = yb_strdup(js(x, "value"));
                ch->name = yb_strdup(js(x, "name") ? js(x, "name") : js(x, "value"));
                if (!ch->value) { free(ch->name); ch->name = NULL; continue; }
                ch->description = yb_strdup(js(x, "description"));
                c->names[c->nchoices] = ch->name;
                if (c->current && !strcmp(c->current, ch->value)) c->selected = c->nchoices;
                c->nchoices++;
            }
        }
    }
    yyjson_doc_free(d);
}

static void free_agent_list(ui_agent *list, int n) {
    for (int i = 0; i < n; i++) {
        ui_agent *a = &list[i];
        free(a->id); free(a->name); free(a->detail); free(a->brand); free(a->base); free(a->home); free(a->missing);
        free(a->url); free(a->wire); free(a->models_url); free(a->key_hint); free(a->models); free(a->provider); free(a->driver); free(a->quota);
        free(a->args_text);
        for (int k = 0; k < a->nenv; k++) { free(a->env[k].name); free(a->env[k].value); }
        free(a->env); free(a->cmd); free(a->api); free(a->direct_why); free(a->cli); free(a->login_cmd);
    }
    free(list);
}

static void parse_agents(const char *json) {
    free_agent_list(M.agents, M.nagents);
    free_agent_list(M.direct, M.ndirect);
    M.agents = M.direct = NULL;
    M.nagents = M.ndirect = 0;
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d);
    if (yyjson_is_arr(arr)) {
        M.agents = calloc(yyjson_arr_size(arr) + 1, sizeof(ui_agent));
        M.direct = calloc(yyjson_arr_size(arr) + 1, sizeof(ui_agent));
        if (!M.agents || !M.direct) abort();
        size_t i, n;
        yyjson_val *o;
        yyjson_arr_foreach(arr, i, n, o) {
            bool direct_only = js(o, "driver") && !strcmp(js(o, "driver"), "api");   /* (AP3: never offered as an agent) */
            ui_agent *a = direct_only ? &M.direct[M.ndirect++] : &M.agents[M.nagents++];
            a->id = yb_strdup(js(o, "id"));
            a->name = yb_strdup(js(o, "name"));
            a->detail = yb_strdup(js(o, "detail"));
            a->available = yyjson_get_bool(yyjson_obj_get(o, "available"));
            a->brand = yb_strdup(js(o, "brand"));
            a->base = yb_strdup(js(o, "base"));
            a->home = yb_strdup(js(o, "home"));
            a->missing = yb_strdup(js(o, "missing"));
            a->no_instructions = yyjson_get_bool(yyjson_obj_get(o, "no_instructions"));
            a->user = yyjson_get_bool(yyjson_obj_get(o, "user"));
            a->url = yb_strdup(js(o, "url"));
            a->wire = yb_strdup(js(o, "wire"));
            a->models_url = yb_strdup(js(o, "models_url"));
            a->provider = yb_strdup(js(o, "provider"));
            a->quota = yb_strdup(js(o, "quota"));   /* batch 13: how its quota is asked (JSON), NULL by its URL */
            a->quota_cred_set = yyjson_get_bool(yyjson_obj_get(o, "quota_cred_set"));
            a->cmd = yb_strdup(js(o, "cmd"));
            a->disabled = yyjson_get_bool(yyjson_obj_get(o, "disabled"));
            a->builtin = yyjson_get_bool(yyjson_obj_get(o, "builtin"));
            a->installed = yyjson_get_bool(yyjson_obj_get(o, "installed"));
            yb_buf at = { 0 };
            size_t q, qn;
            yyjson_val *x;
            yyjson_arr_foreach(yyjson_obj_get(o, "args"), q, qn, x) if (yyjson_is_str(x)) { if (at.len) yb_buf_puts(&at, " "); yb_buf_puts(&at, yyjson_get_str(x)); }
            yyjson_val *env = yyjson_obj_get(o, "env"), *y;
            if (yyjson_arr_size(env) && !(a->env = calloc(yyjson_arr_size(env), sizeof *a->env))) abort();
            yyjson_arr_foreach(env, q, qn, x) {
                const char *kv = yyjson_get_str(x), *eq = kv ? strchr(kv, '=') : NULL;
                if (!eq) continue;
                a->env[a->nenv].name = yb_strndup(kv, (size_t)(eq - kv));
                a->env[a->nenv].value = yb_strdup(eq + 1);
                size_t w, wn;
                yyjson_arr_foreach(yyjson_obj_get(o, "env_kept"), w, wn, y) if (yyjson_equals_str(y, a->env[a->nenv].name)) a->env[a->nenv].kept = true;
                a->nenv++;
            }
            a->args_text = at.len ? yb_buf_take(&at) : NULL;
            yb_buf_free(&at);
            a->driver = yb_strdup(js(o, "driver"));
            a->cli = yb_strdup(js(o, "cli"));
            a->login_cmd = yb_strdup(js(o, "login_cmd"));
            a->key_hint = yb_strdup(js(o, "key_hint"));
            yyjson_val *mv = yyjson_obj_get(o, "models");
            a->models = yyjson_is_arr(mv) ? yyjson_val_write(mv, 0, NULL) : NULL;
            a->nmodels = (int)yyjson_arr_size(mv);
            a->api = yb_strdup(js(o, "api"));
            a->allow_lan = yyjson_get_bool(yyjson_obj_get(o, "allow_lan"));
            yyjson_val *dv = yyjson_obj_get(o, "direct");
            a->direct = yyjson_is_int(dv) ? (int)yyjson_get_int(dv) + 1 : 0;
            a->direct_why = yb_strdup(js(o, "direct_why"));
        }
    }
    yyjson_doc_free(d);
}

/* an item's content goes; its entry and height stay */
static void unload_item(ui_item *it) {
    yb_buf_free(&it->text);
    free(it->title); free(it->input); free(it->output); free(it->detail);
    it->title = it->input = it->output = it->detail = NULL;
    it->loaded = false;
}

static void free_items(ui_thread *t) {
    for (int i = 0; i < t->nitems; i++) unload_item(&t->items[i]);
    free(t->items);
    t->items = NULL;
    t->nitems = t->cap = 0;
    t->held_lo = 0;
    t->held_hi = -1;
}

static void held(ui_thread *t, int i) {   /* item i has its content: within the range model_items_window looks at */
    if (t->held_lo > t->held_hi) t->held_lo = t->held_hi = i;
    else { if (i < t->held_lo) t->held_lo = i; if (i > t->held_hi) t->held_hi = i; }
}

static void free_thread(ui_thread *t) {
    free(t->draft_buf);
    free(t->review_list);
    free(t->draft_wt_at);
    model_trees_free(t);
    free_items(t);
    free_configs(t);
    for (int i = 0; i < t->nattach; i++) { free(t->attach[i]); if (t->attach_tok) free(t->attach_tok[i]); }
    free(t->attach);
    free(t->attach_tok);
    free(t->insert);
    for (int i = 0; i < t->nquotes; i++) free(t->quotes[i].text);
    free(t->quotes);
    free(t->title); free(t->agent); free(t->branch); free(t->worktree); free(t->cost); free(t->spent_usd); free(t->kids_usd); free(t->wt_error); free(t->agent_next); free(t->role);
    free(t->ask_title); free(t->ask_options); free(t->ask_detail); free(t->opts_agent); free(t->opts_path); free(t->want_model); free(t->bg); free(t->bg_ended); free_agents(t); free_commands(t); free(t->cmds_agent); free_queue(t);
    free(t);
}



/* the folder the window is on: the selected thread's (a worktree, or its project's), else the current project's.
 * Its tabs, panes and terminals are the live ones (session.c keeps each root's) */
int64_t model_current_root(void) {
    ui_thread *t = M.selected > 0 ? model_thread(M.selected) : NULL;
    if (t && t->root) return t->root;
    ui_project *p = model_current_project();
    return p ? p->root : 0;
}

/* a root's folder: a worktree a thread is on, else a project's own; NULL none known */
const char *model_root_path(int64_t root) {
    if (!root) return NULL;
    for (int i = 0; i < M.nthreads; i++)
        if (M.threads[i]->root == root && M.threads[i]->worktree && *M.threads[i]->worktree) return M.threads[i]->worktree;
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].root == root) return M.projects[i].path;
    const ui_tree *w = model_tree_root(root, NULL);
    return w ? w->path : NULL;
}

int64_t model_root_by_path(const char *path) {
    if (!path || !*path) return 0;
    /* (yb_path_same: a window saved before 2026-12-08 on Windows names "C:\\a", the core now "C:/a") */
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && yb_path_same(M.projects[i].path, path)) return M.projects[i].root;
    for (int i = 0; i < M.nthreads; i++)
        if (M.threads[i]->worktree && yb_path_same(M.threads[i]->worktree, path)) return M.threads[i]->root;
    return model_tree_root_of_path(path);
}

ui_project *model_root_project(int64_t root) {   /* the project a root is, or the one of the threads on it */
    if (!root) return NULL;
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].root == root) return &M.projects[i];
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->root == root) return model_project(M.threads[i]->project);
    ui_thread *on;   /* (an attached worktree's) */
    return model_tree_root(root, &on) ? model_project(on->project) : NULL;
}

bool model_root_in_use(int64_t root) {
    if (!root) return false;
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].root == root) return true;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->root == root) return true;
    return model_tree_root(root, NULL) != NULL;
}

void model_files_reset(int64_t root) {
    ui_files *F = &M.files;
    for (int i = 0; i < F->nopen; i++) free(F->open[i]);
    free(F->open);
    free(F->path);
    memset(F, 0, sizeof *F);
    F->root = root;
}

void model_files_collapse(void) {
    ui_files *F = &M.files;
    for (int i = 0; i < F->nopen; i++) free(F->open[i]);
    free(F->open);
    F->open = NULL;
    F->nopen = 0;
}


/* ---- chat code block colors ---- */

#define CODE_COLORS 256

static struct {
    uint64_t key;
    cui_syntax_span *spans;   /* NULL: pending, or no colors */
    int n;
    uint64_t frame;           /* last asked for in this frame */
} g_code[CODE_COLORS];
static int g_ncode;
static uint64_t g_frame;

static int code_find(uint64_t key) {
    for (int i = 0; i < g_ncode; i++) if (g_code[i].key == key) return i;
    return -1;
}

void model_frame(void) { g_frame++; }

int model_code_colored(void) {
    int n = 0;
    for (int i = 0; i < g_ncode; i++) n += g_code[i].spans != NULL;
    return n;
}

bool model_code_spans(uint64_t key, const cui_syntax_span **spans, int *count) {
    int i = code_find(key);
    if (i < 0) return false;
    g_code[i].frame = g_frame;
    *spans = g_code[i].spans;
    *count = g_code[i].n;
    return true;
}

bool model_code_asked(uint64_t key) {
    int i = g_ncode < CODE_COLORS ? g_ncode++ : -1;
    if (i < 0) {   /* the entry used longest ago, unless every one is in view */
        for (int k = 0; k < CODE_COLORS; k++) if (g_code[k].frame + 1 < g_frame && (i < 0 || g_code[k].frame < g_code[i].frame)) i = k;
        if (i < 0) return false;
        free(g_code[i].spans);
    }
    g_code[i].key = key;
    g_code[i].spans = NULL;
    g_code[i].n = 0;
    g_code[i].frame = g_frame;
    return true;
}

void model_code_store(uint64_t key, cui_syntax_span *spans, int n) {
    if (!model_code_asked(key)) { free(spans); return; }
    int i = code_find(key);
    if (i < 0) { free(spans); return; }
    g_code[i].spans = spans;
    g_code[i].n = n;
}

/* RK_REPOS' "W" lines (core/git/gitrepos.c): path \t name \t branch \t current ... */
int model_worktrees(int64_t root, ui_wt_entry *out, int cap, int prio) {
    const ui_res *r = root ? ui_res_use(ui_rkey(RK_REPOS, root), prio) : NULL;
    const char *split = r && r->blob ? strstr(r->blob, "--\n") : NULL;
    int n = 0;
    for (const char *line = split ? split + 3 : NULL; line && *line && n < cap;) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        if (len > 2 && line[0] == 'W' && line[1] == '\t') {
            const char *f[5] = { 0 };
            int k = 0;
            for (const char *p = line + 2; k < 5 && p < line + len;) {
                f[k++] = p;
                const char *tab = memchr(p, '\t', (size_t)(line + len - p));
                if (!tab) break;
                p = tab + 1;
            }
            if (k >= 4) {
                ui_wt_entry *e = &out[n++];
                yb_snprintf(e->path, sizeof e->path, "%.*s", (int)strcspn(f[0], "\t\n"), f[0]);
                yb_snprintf(e->branch, sizeof e->branch, "%.*s", (int)strcspn(f[2], "\t\n"), f[2]);
                e->current = f[3][0] == '1';
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    return n;
}

/* ---- resources' data in the read model (ui/res.h) ---- */

static void agents_changed(const ui_res *r) { parse_agents(r->blob); }

/* RK_BRANCHES: "l|r|t \t name \t *?" a line each */
static void *branches_decode(const ui_res *r) {
    ui_branches *bs = calloc(1, sizeof *bs);
    if (!bs) abort();
    int cap = 0;
    for (const char *line = r->blob; line && *line;) {
        const char *nl = strchr(line, '\n');
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        const char *t1 = memchr(line, '\t', n), *t2 = t1 ? memchr(t1 + 1, '\t', n - (size_t)(t1 + 1 - line)) : NULL;
        if (t1 && t2) {
            if (bs->n == cap) { cap = cap ? cap * 2 : 32; bs->b = realloc(bs->b, sizeof *bs->b * (size_t)cap); if (!bs->b) abort(); }
            struct ui_branch *b = &bs->b[bs->n++];
            b->kind = line[0];
            b->name = yb_strndup(t1 + 1, (size_t)(t2 - t1 - 1));
            b->current = t2 + 1 < line + n && t2[1] == '*';
        }
        if (!nl) break;
        line = nl + 1;
    }
    return bs;
}

static void branches_free(void *data) {
    ui_branches *bs = data;
    for (int i = 0; i < bs->n; i++) free(bs->b[i].name);
    free(bs->b);
    free(bs);
}

/* a folder's branch, seen in its branch list: for a folder with no thread on it (model_root_branch) */
#define ROOT_BRANCHES 64   /* folders remembered; past them the oldest is forgotten (its list tells it again) */
static struct { int64_t root; char *name; } root_branch[ROOT_BRANCHES];
static int nroot_branch;

/* the threads on that folder show the branch checked out, and the folder keeps it */
static void branches_changed(const ui_res *r) {
    const ui_branches *bs = r->data;
    const char *current = NULL;
    for (int i = 0; bs && i < bs->n; i++) if (bs->b[i].current && bs->b[i].kind == 'l') current = bs->b[i].name;
    if (!current) return;
    for (int i = 0; i < M.nthreads; i++) {
        ui_thread *x = M.threads[i];
        if (x->root == r->key.id && (!x->branch || strcmp(x->branch, current))) yb_replace(&x->branch, current);
    }
    int k = 0;
    while (k < nroot_branch && root_branch[k].root != r->key.id) k++;
    if (k == nroot_branch) {
        if (nroot_branch == ROOT_BRANCHES) { free(root_branch[0].name); memmove(&root_branch[0], &root_branch[1], sizeof root_branch[0] * (ROOT_BRANCHES - 1)); nroot_branch--; k--; }
        k = nroot_branch++;
        root_branch[k].root = r->key.id;
        root_branch[k].name = NULL;
    }
    yb_replace(&root_branch[k].name, current);
}

const char *model_root_branch(int64_t root) {
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->root == root && M.threads[i]->branch) return M.threads[i]->branch;
    for (int i = 0; i < nroot_branch; i++) if (root_branch[i].root == root) return root_branch[i].name;
    const ui_tree *w = model_tree_root(root, NULL);
    return w && *w->branch ? w->branch : NULL;
}

/* RK_ITEMS: the index is in. The items become its entries; what was here of an item that is still there
 * stays (its height, and its content unless the entry is newer) */
static void items_changed(const ui_res *r) {
    ui_thread *t = model_thread(r->key.id);
    if (!t) return;
    int n = yc_index_count(r->n);
    ui_item *items = calloc((size_t)(n ? n : 1), sizeof *items);
    if (!items) abort();
    int j = 0;   /* the old items, in seq order as the new */
    for (int i = 0; i < n; i++) {
        yc_index_entry e;
        yc_index_get(r->blob, r->n, i, &e);
        ui_item *it = &items[i];
        while (j < t->nitems && t->items[j].seq < e.seq) unload_item(&t->items[j++]);
        if (j < t->nitems && t->items[j].seq == e.seq) {
            ui_item *old = &t->items[j++];
            it->height = old->height;
            if (old->loaded && old->ver >= e.ver) { *it = *old; continue; }   /* content and all */
            unload_item(old);
        }
        it->seq = e.seq;
        it->kind = e.kind;
        it->status = e.status;
        it->resolved = e.resolved;
        it->ver = e.ver;
        it->text_len = e.text_len;
        it->lines = e.lines;
        it->out_full = e.out_full;
    }
    while (j < t->nitems) unload_item(&t->items[j++]);
    free(t->items);
    t->items = items;
    t->nitems = n;
    t->cap = n ? n : 1;
    t->held_lo = 0;
    t->held_hi = n - 1;   /* some kept their content: the next window lets go of what it does not show */
}

/* RK_PAGE: its items, pointing into the copy's data */
typedef struct { yc_page_item *it; int n; } ui_page;

static void *page_decode(const ui_res *r) {
    ui_page *pg = calloc(1, sizeof *pg);
    if (!pg) abort();
    pg->it = calloc(YC_PAGE_ITEMS, sizeof *pg->it);
    if (!pg->it) abort();
    size_t at = 0;
    while (pg->n < YC_PAGE_ITEMS && yc_page_next(r->blob, r->n, &at, &pg->it[pg->n])) pg->n++;
    return pg;
}

static void page_free(void *data) {
    ui_page *pg = data;
    free(pg->it);
    free(pg);
}

static void whose_tool(ui_item *it) {   /* its content came: whose tool it is (asked every frame by what folds the rows) */
    it->own = it->kind == IT_TOOL ? (unsigned char)yc_own_tool_of(it->title, it->detail) : 0;
    it->handed = it->kind == IT_TOOL && yc_own_hands_out(it->text.p, it->text.len, it->own, it->detail);
}

/* a page's items into the thread's, where theirs is not newer; true when one of them is older than
 * what the thread knows (the copy is stale: ask again) */
static bool page_fill(ui_thread *t, int page, const ui_page *pg) {
    bool stale = false;
    for (int k = 0; k < pg->n; k++) {
        int i = page * YC_PAGE_ITEMS + k;
        if (i >= t->nitems) break;
        ui_item *it = &t->items[i];
        const yc_page_item *p = &pg->it[k];
        if (it->seq != p->e.seq) { stale = true; continue; }   /* not this item: the page is of before a change */
        if (it->loaded && it->ver >= p->e.ver) continue;
        if (p->e.ver < it->ver) { stale = true; continue; }
        unload_item(it);
        yb_buf_append(&it->text, p->text ? p->text : "", p->text ? p->text_n : 0);
        if (!it->text.p) yb_buf_append(&it->text, "", 0);
        it->title = yb_strdup(p->title);
        it->input = yb_strdup(p->input);
        it->output = yb_strdup(p->output);
        it->detail = yb_strdup(p->detail);
        it->kind = p->e.kind;
        it->status = p->e.status;
        it->resolved = p->e.resolved;
        it->ver = p->e.ver;
        it->text_len = (uint32_t)it->text.len;
        it->lines = p->e.lines;
        it->out_full = p->e.out_full;
        it->loaded = true;
        whose_tool(it);
        held(t, i);
    }
    return stale;
}

static void page_changed(const ui_res *r) {
    ui_thread *t = model_thread(r->key.id);
    if (t && r->data) page_fill(t, r->key.n, r->data);
}

static void use_page(ui_thread *t, int p, int prio) {
    bool missing = false;
    for (int i = p * YC_PAGE_ITEMS; i < (p + 1) * YC_PAGE_ITEMS && i < t->nitems && !missing; i++) missing = !t->items[i].loaded;
    const ui_res *r = ui_res_use((yc_rkey){ RK_PAGE, t->id, p, NULL }, prio);
    if (!missing || !r->data || !page_fill(t, p, r->data) || r->refreshing) return;
    /* the page is older than the index: asked for again once; the same version back (RES_SAME) means the core has
     * nothing newer and the index is what does not fit: that comes again whole, instead of asking for the page each frame */
    if (t->stale_page == p && t->stale_ver == r->ver && t->stale_ver) {
        t->stale_page = -1;
        t->stale_ver = 0;
        ui_res_resync(ui_rkey(RK_ITEMS, t->id));
        return;
    }
    t->stale_page = p;
    t->stale_ver = r->ver;
    ui_res_refresh(r->key);
}

static bool page_wanted(const ui_thread *t, int p) {   /* something of it is in sight, or its row says what is in it */
    for (int i = p * YC_PAGE_ITEMS; i < (p + 1) * YC_PAGE_ITEMS && i < t->nitems; i++) if (!t->items[i].away) return true;
    return false;
}

void model_items_window(ui_thread *t, int lo, int hi, int prio) {
    if (!t || t->id <= 0 || !t->nitems) return;
    if (lo < 0 || hi < lo) lo = hi = t->nitems - 1;
    if (hi >= t->nitems) hi = t->nitems - 1;
    int p0 = lo / YC_PAGE_ITEMS, p1 = hi / YC_PAGE_ITEMS, plast = (t->nitems - 1) / YC_PAGE_ITEMS;
    for (int p = p0; p <= p1; p++) if (p == plast || page_wanted(t, p)) use_page(t, p, prio);
    if (plast > p1) use_page(t, plast, prio);
    /* what is held outside the pages shown goes (the last page stays: the last item is always built) */
    int keep_lo = p0 * YC_PAGE_ITEMS, keep_hi = (p1 + 1) * YC_PAGE_ITEMS - 1, tail = plast * YC_PAGE_ITEMS;
    if (t->held_lo <= t->held_hi) {
        bool keep = false;
        for (int i = t->held_lo; i <= t->held_hi && i < tail; i++) {
            if (i == t->held_lo || i % YC_PAGE_ITEMS == 0) keep = i >= keep_lo && i <= keep_hi && page_wanted(t, i / YC_PAGE_ITEMS);
            if (!keep && t->items[i].loaded) unload_item(&t->items[i]);
        }
    }
    t->held_lo = keep_lo;
    t->held_hi = t->nitems - 1;   /* to the end: the tail's page, and what arrives as it changes */
}

const char *model_tool_output(ui_thread *t, const ui_item *it, size_t *n) {
    if (!it->out_full) { *n = it->output ? strlen(it->output) : 0; return it->output; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_TOOLOUT, t->id, it->seq, NULL }, YC_PRIO_VISIBLE);
    *n = r->blob ? r->n : 0;
    return r->blob;
}

static void items_dropped(const ui_res *r) {
    ui_thread *t = model_thread(r->key.id);
    if (t) free_items(t);
}

/* RK_DIR: "d" or "f" ("D", "F": ignored by git), tab, the name, a line each; a symbolic link "l" (to a folder),
 * "k" (to a file) or "b" (its target not there: a file), capitals when ignored */
static void *dir_decode(const ui_res *r) {
    ui_dir *d = calloc(1, sizeof *d);
    if (!d) abort();
    int cap = 0;
    for (const char *p = r->blob; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n > 2 && p[0] == 'm' && p[1] == '\t') d->more = atoi(p + 2);   /* B6: the rest not listed */
        else if (n > 2 && p[1] == '\t') {
            if (d->n == cap) {
                cap = cap ? cap * 2 : 64;
                d->names = realloc(d->names, sizeof *d->names * (size_t)cap);
                d->dirs = realloc(d->dirs, sizeof *d->dirs * (size_t)cap);
                d->ignored = realloc(d->ignored, sizeof *d->ignored * (size_t)cap);
                d->links = realloc(d->links, (size_t)cap);
                if (!d->names || !d->dirs || !d->ignored || !d->links) abort();
            }
            char c = p[0] >= 'A' && p[0] <= 'Z' ? (char)(p[0] + 32) : p[0];
            d->names[d->n] = yb_strndup(p + 2, n - 2);
            d->dirs[d->n] = c == 'd' || c == 'l';
            d->ignored[d->n] = p[0] >= 'A' && p[0] <= 'Z';
            d->links[d->n] = c == 'l' || c == 'k' ? UI_LINK_OK : c == 'b' ? UI_LINK_BROKEN : UI_LINK_NONE;
            d->n++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return d;
}

static void dir_free(void *data) {
    ui_dir *d = data;
    for (int i = 0; i < d->n; i++) free(d->names[i]);
    free(d->names);
    free(d->dirs);
    free(d->ignored);
    free(d->links);
    free(d->path);
    free(d);
}

/* RK_MARKS: first \t last \t color, a line each (computed by the core, core/fs/files.c); sorted by first (U16: the
 * editor looks a line's up by halves) */
static int mark_cmp(const void *a, const void *b) {
    const cui_line_mark *x = a, *y = b;
    return x->first < y->first ? -1 : x->first > y->first;
}

static void *marks_decode(const ui_res *r) {
    ui_marks *mk = calloc(1, sizeof *mk);
    if (!mk) abort();
    int cap = 0;
    for (const char *p = r->blob; p && *p;) {
        int a, b, c;
        if (sscanf(p, "%d\t%d\t%d", &a, &b, &c) == 3) {
            if (mk->n == cap) { cap = cap ? cap * 2 : 16; mk->m = realloc(mk->m, sizeof *mk->m * (size_t)cap); if (!mk->m) abort(); }
            mk->m[mk->n++] = (cui_line_mark){ a, b, c };   /* modified: accent; added: green */
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    if (mk->n > 1) yb_qsort(mk->m, (size_t)mk->n, sizeof *mk->m, mark_cmp);
    return mk;
}

/* RK_PROBLEMS: "line \t col \t len \t level \t rule \t source \t text" a line (core/fs/checkers.c) */
static void *problems_decode(const ui_res *r) {
    ui_problems *ps = calloc(1, sizeof *ps);
    if (!ps) abort();
    int cap = 0;
    for (const char *line = r->blob; line && *line;) {
        const char *nl = strchr(line, '\n');
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        char row[512];
        yb_snprintf(row, sizeof row, "%.*s", (int)(n < sizeof row - 1 ? n : sizeof row - 1), line);
        char *f[7] = { 0 };
        int k = 0;
        for (char *q = row; k < 7 && q;) { f[k++] = q; char *tab = k < 7 ? strchr(q, '\t') : NULL; if (tab) { *tab = 0; q = tab + 1; } else q = NULL; }
        if (k == 7 && ps->n < 256) {
            if (ps->n == cap) { cap = cap ? cap * 2 : 16; ps->p = realloc(ps->p, sizeof *ps->p * (size_t)cap); if (!ps->p) abort(); }
            yb_problem *pr = &ps->p[ps->n++];
            memset(pr, 0, sizeof *pr);
            pr->line = (uint32_t)strtoul(f[0], NULL, 10);
            pr->col = (uint32_t)strtoul(f[1], NULL, 10);
            pr->len = (uint32_t)strtoul(f[2], NULL, 10);
            pr->level = (uint8_t)atoi(f[3]);
            pr->rule = (uint8_t)atoi(f[4]);
            yb_snprintf(pr->source, sizeof pr->source, "%s", f[5]);
            yb_snprintf(pr->arg, sizeof pr->arg, "%s", f[6]);
        }
        line = nl ? nl + 1 : NULL;
    }
    return ps;
}

static void problems_free(void *data) { ui_problems *ps = data; if (ps) free(ps->p); free(ps); }

static void marks_free(void *data) {
    ui_marks *mk = data;
    free(mk->m);
    free(mk);
}

#define YC_BLAME_LINES_UI 200000   /* (the core's YC_BLAME_LINES) */

/* RK_BLAME (core/git/history.c): "c" commit lines, then "r" runs; the blob cut in place (its tabs and newlines NULs) */
static void *blame_decode(const ui_res *r) {
    ui_blame *b = calloc(1, sizeof *b);
    if (!b) abort();
    int cap = 0;
    char *p = (char *)r->blob;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        char *f[5] = { p };
        int k = 1;
        for (char *q = p; *q && k < 5; q++) if (*q == '\t') { *q = 0; f[k++] = q + 1; }
        if (p[0] == 'c' && !p[1] && k == 5) {
            if (b->nc == cap) { cap = cap ? cap * 2 : 64; b->c = realloc(b->c, sizeof *b->c * (size_t)cap); if (!b->c) abort(); }
            ui_blame_commit *c = &b->c[b->nc++];
            c->oid = f[1];
            c->time = strtoll(f[2], NULL, 10);
            c->author = f[3];
            c->summary = f[4];
            c->uncommitted = strspn(f[1], "0") == strlen(f[1]);   /* git's oid of zeros: not committed yet */
        } else if (p[0] == 'r' && !p[1] && k >= 4) {
            long first = strtol(f[1], NULL, 10), count = strtol(f[2], NULL, 10), ci = strtol(f[3], NULL, 10);
            if (first >= 0 && count > 0 && first + count <= YC_BLAME_LINES_UI && ci >= 0 && ci < b->nc) {
                if (first + count > b->nlines) {
                    int was = b->nlines;
                    b->nlines = (int)(first + count);
                    b->line = realloc(b->line, sizeof *b->line * (size_t)b->nlines);
                    if (!b->line) abort();
                    for (int i = was; i < b->nlines; i++) b->line[i] = -1;
                }
                for (long i = first; i < first + count; i++) b->line[i] = (int32_t)ci;
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    return b;
}

static void blame_free(void *data) { ui_blame *b = data; if (b) { free(b->c); free(b->line); } free(b); }

const ui_blame *model_blame(int64_t root, const char *path, int prio) {
    if (!root || !path) return NULL;
    return ui_res_use((yc_rkey){ RK_BLAME, root, 0, path }, prio)->data;
}

const ui_marks *model_marks(int64_t root, const char *path, int prio) {
    static const ui_marks none = { NULL, 0 };
    if (!root || !path) return &none;
    const ui_res *r = ui_res_use((yc_rkey){ RK_MARKS, root, 0, path }, prio);
    return r->data ? r->data : &none;
}

/* ---- git (RK_GITSTATUS, RK_AGENTCHG, RK_CHANGES, RK_DIFFFILE; core/fs/files.c, core/git/jobs.c) ---- */

static int git_rank(char c) { const char *order = "DUARM!"; const char *p = strchr(order, c); return p ? (int)(p - order) : -1; }

static int cmp_mark(const void *a, const void *b) { return strcmp(((const struct ui_git_mark *)a)->path, ((const struct ui_git_mark *)b)->path); }

/* letter \t path a line; each folder above a change gets the most prominent letter below it (Winc's decorations) */
static void *gitstatus_decode(const ui_res *r) {
    ui_gitstatus *gs = calloc(1, sizeof *gs);
    if (!gs) abort();
    yb_buf mem = { 0 };   /* the paths, each NUL ended; the marks hold offsets until it stops growing */
    size_t *at = NULL;
    int cap = 0;
    for (const char *p = r->blob; p && *p;) {
        size_t n = strcspn(p, "\n");
        if (n > 2 && p[1] == '\t') {
            char letter = p[0];
            for (size_t len = n - 2;;) {   /* the path, then each folder above it */
                if (gs->n == cap) {
                    cap = cap ? cap * 2 : 256;
                    gs->m = realloc(gs->m, sizeof *gs->m * (size_t)cap);
                    at = realloc(at, sizeof *at * (size_t)cap);
                    if (!gs->m || !at) abort();
                }
                at[gs->n] = mem.len;
                gs->m[gs->n++].letter = letter;
                yb_buf_append(&mem, p + 2, len);
                yb_buf_append(&mem, "", 1);
                if (letter == 'D') break;   /* a deleted file marks no folder */
                while (len > 0 && p[2 + len - 1] != '/') len--;
                if (!len) break;
                len--;
            }
        }
        p += n;
        if (*p) p++;
    }
    gs->mem = mem.len ? yb_buf_take(&mem) : NULL;
    yb_buf_free(&mem);
    for (int i = 0; i < gs->n; i++) gs->m[i].path = gs->mem + at[i];
    free(at);
    yb_qsort(gs->m, (size_t)gs->n, sizeof *gs->m, cmp_mark);
    int w = 0;   /* one per path: the most prominent */
    for (int i = 0; i < gs->n; i++) {
        if (w && !strcmp(gs->m[w - 1].path, gs->m[i].path)) {
            if (git_rank(gs->m[i].letter) > git_rank(gs->m[w - 1].letter)) gs->m[w - 1].letter = gs->m[i].letter;
        } else gs->m[w++] = gs->m[i];
    }
    gs->n = w;
    return gs;
}

static void gitstatus_free(void *data) {
    ui_gitstatus *gs = data;
    free(gs->m);
    free(gs->mem);
    free(gs);
}

const ui_gitstatus *model_git_status(int64_t root, int prio) {
    static const ui_gitstatus none = { NULL, 0, NULL };
    if (!root) return &none;
    const ui_res *r = ui_res_use(ui_rkey(RK_GITSTATUS, root), prio);
    return r->data ? r->data : &none;
}

char model_git_letter(const ui_gitstatus *gs, const char *path) {
    int lo = 0, hi = gs->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(gs->m[mid].path, path);
        if (!c) return gs->m[mid].letter;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static int cmp_path(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

/* a path a line: they point into the copy's data, its newlines made NULs */
static void *paths_decode(const ui_res *r) {
    ui_paths *ps = calloc(1, sizeof *ps);
    if (!ps) abort();
    int cap = 0;
    for (char *p = (char *)r->blob; p && *p;) {
        size_t n = strcspn(p, "\n");
        bool last = !p[n];
        p[n] = 0;
        if (n) {
            if (ps->n == cap) { cap = cap ? cap * 2 : 64; ps->p = realloc(ps->p, sizeof *ps->p * (size_t)cap); if (!ps->p) abort(); }
            ps->p[ps->n++] = p;
        }
        if (last) break;
        p += n + 1;
    }
    yb_qsort(ps->p, (size_t)ps->n, sizeof *ps->p, cmp_path);
    return ps;
}

static void paths_free(void *data) {
    ui_paths *ps = data;
    free(ps->p);
    free(ps);
}

const ui_paths *model_agent_changes(const ui_thread *t, int prio) {
    static const ui_paths none = { NULL, 0 };
    if (!t || (t->status != TH_RUNNING && t->status != TH_STARTING)) return &none;   /* only while a turn runs */
    const ui_res *r = ui_res_use(ui_rkey(RK_AGENTCHG, t->id), prio);
    return r->data ? r->data : &none;
}

bool model_agent_changed(const ui_paths *ac, const char *path) {
    return ac->n && bsearch(&path, ac->p, (size_t)ac->n, sizeof *ac->p, cmp_path) != NULL;
}

typedef struct { ui_diff_file *f; int n; } ui_changes;

/* status \t added \t removed \t staged \t path, a line each; the paths point into the copy's data */
static void *changes_decode(const ui_res *r) {
    ui_changes *c = calloc(1, sizeof *c);
    if (!c) abort();
    int cap = 0;
    for (char *p = (char *)r->blob; p && *p;) {
        size_t n = strcspn(p, "\n");
        bool last = !p[n];
        p[n] = 0;
        int added = 0, removed = 0, staged = 0, used = 0;
        if (n > 2 && p[1] == '\t' && sscanf(p + 2, "%d\t%d\t%d\t%n", &added, &removed, &staged, &used) == 3 && used > 0 && p[2 + used]) {
            if (c->n == cap) { cap = cap ? cap * 2 : 32; c->f = realloc(c->f, sizeof *c->f * (size_t)cap); if (!c->f) abort(); }
            c->f[c->n++] = (ui_diff_file){ p + 2 + used, p[0], added, removed, staged != 0 };
        }
        if (last) break;
        p += n + 1;
    }
    return c;
}

static void changes_free(void *data) {
    ui_changes *c = data;
    free(c->f);
    free(c);
}

/* a turn's changes are its thread's; the working tree's (turn 0) are the folder's, whoever looks; an attached worktree's its own */
static int64_t changes_target(void) { return M.diff_folder ? M.diff_folder : M.diff_turn == YC_TURN_TREE ? M.diff_tree : M.diff_turn ? M.diff_thread : M.diff_root; }   /* 0: no list asked for */
static int changes_n(void) { return M.diff_folder ? YC_TURN_FOLDER : M.diff_turn; }
static yc_rkey changes_key(void) { return (yc_rkey){ RK_CHANGES, changes_target(), changes_n(), NULL }; }

/* M.diff_files and the rest from the copy of the list shown; the selection follows its file */
void model_changes_point(void) {
    const ui_res *r = changes_target() ? ui_res_peek(changes_key()) : NULL;   /* A1: the working tree is thread 0, by its root */
    const ui_changes *c = r ? r->data : NULL;
    M.diff_files = c ? c->f : NULL;
    M.ndiff = c ? c->n : 0;
    M.diff_loading = changes_target() && (!r || (!r->data && r->state != RS_ERROR));
    M.diff_error = r && r->state == RS_ERROR ? r->error : NULL;
    /* the list the selection was made in: another one finds its file again. By its version (and the core's epoch) too:
     * a new list of the same length often gets the freed one's address, and its rows may be others */
    static const ui_diff_file *last;
    static uint64_t last_ver, last_epoch;
    uint64_t ver = r ? r->ver : 0, epoch = ui_res_epoch();
    if (M.diff_files != last || ver != last_ver || epoch != last_epoch) {
        last = M.diff_files;
        last_ver = ver;
        last_epoch = epoch;
        M.diff_gen++;
        int keep = -1;
        for (int i = 0; M.diff_keep && i < M.ndiff && keep < 0; i++) if (!strcmp(M.diff_files[i].path, M.diff_keep)) keep = i;
        if (keep >= 0) M.diff_selected = keep;
    }
    if (M.diff_selected >= M.ndiff) M.diff_selected = M.ndiff ? M.ndiff - 1 : -1;
    else if (M.diff_selected < 0 && M.ndiff) M.diff_selected = 0;
    const char *sel = M.diff_selected >= 0 ? M.diff_files[M.diff_selected].path : NULL;
    if (sel && (!M.diff_keep || strcmp(M.diff_keep, sel))) yb_replace(&M.diff_keep, sel);
}

static void changes_changed(const ui_res *r) { if (yc_rkey_eq(r->key, changes_key())) model_changes_point(); }

static void changes_dropped(const ui_res *r) {
    const ui_changes *c = r->data;
    if (c && M.diff_files == c->f) { M.diff_files = NULL; M.ndiff = 0; }
    if (M.diff_error && M.diff_error == r->error) M.diff_error = NULL;   /* freed with it */
}

const ui_diff_file *model_root_changes(int64_t root, int prio, int *n, uint64_t *ver) {
    const ui_res *r = ui_res_use(ui_rkey(RK_CHANGES, root), prio);
    const ui_changes *c = r->data;
    static const ui_diff_file none;
    *n = c ? c->n : 0;
    *ver = r->ver;
    return c && c->n ? c->f : c || r->state == RS_ERROR ? &none : NULL;
}

void model_changes_use(int prio) {
    if (!changes_target()) { model_changes_point(); return; }
    const ui_res *r = ui_res_use(changes_key(), prio);
    (void)r;
    model_changes_point();   /* the selection moved, or an error came: cheap (a list of at most hundreds) */
}

/* U11: a diff's two sides colored on a thread of the UI's own when they are over DIFF_LEX_INLINE together (500 KB: 20 ms
 * on the UI thread). One at a time, on copies of the texts (the resource's data may go first); a diff asked for while one
 * runs waits in `next` (a newer one takes its place). The result goes to its ui_diff_text if that is still there, picked
 * up each frame by model_diff_text. The view draws the sides plain until then */
#define DIFF_LEX_INLINE (32u << 10)
static struct {
    uv_mutex_t lock;   /* guards done (the thread sets it); the rest is the UI thread's, or the job's while it runs */
    bool lock_made, running, done;
    uv_thread_t th;
    ui_diff_text *d, *next;   /* the one it is for (NULL: gone), the one waiting */
    char *next_path;          /* the waiting one's file (its language) */
    char *text[2];
    size_t len[2];
    const yb_language *lang[2];
    const struct yb_syn_set *syn;   /* Y5: lang's set, held while the job runs */
    cui_syntax_span *spans[2];
    int n[2];
    long ran;   /* jobs run (self test, bench) */
} DL;

static void diff_lex_main(void *arg) {
    (void)arg;
    ui_syn_scratch *scr = ui_syn_scratch_new();
    for (int i = 0; i < 2; i++) DL.spans[i] = DL.text[i] ? ui_syntax_spans_with(DL.lang[i], DL.text[i], DL.len[i], &DL.n[i], scr) : NULL;
    free(scr);
    uv_mutex_lock(&DL.lock);
    DL.done = true;
    uv_mutex_unlock(&DL.lock);
    yb_wake_ui();
}

static void diff_lex_run(ui_diff_text *d, const char *path, const char **side, const size_t *n) {
    DL.d = d;
    DL.syn = ui_syn_hold();   /* (ui_syntax_for_path looks in the current set) */
    for (int i = 0; i < 2; i++) {
        DL.text[i] = side[i] ? yb_strndup(side[i], n[i]) : NULL;
        DL.len[i] = n[i];
        DL.lang[i] = side[i] ? ui_syntax_for_path(path, side[i]) : NULL;
        DL.spans[i] = NULL;
        DL.n[i] = 0;
    }
    DL.done = false;
    DL.ran++;
    DL.running = uv_thread_create(&DL.th, diff_lex_main, NULL) == 0;
    if (!DL.running) { for (int i = 0; i < 2; i++) { free(DL.text[i]); DL.text[i] = NULL; } DL.d = NULL; ui_syn_drop(DL.syn); DL.syn = NULL; }   /* stays plain */
}

static void diff_lex_start(ui_diff_text *d, const char *path, const char **side, const size_t *n) {
    if (!DL.lock_made) { uv_mutex_init(&DL.lock); DL.lock_made = true; }
    if (DL.running) {   /* (its texts read again when it starts: they are its resource's, alive with it) */
        DL.next = d;
        yb_replace(&DL.next_path, path);
        return;
    }
    diff_lex_run(d, path, side, n);
}

static void diff_lex_forget(ui_diff_text *d) {
    if (DL.d == d) DL.d = NULL;
    if (DL.next == d) DL.next = NULL;
}

/* each frame (model_diff_text): a finished job's colors given to their diff, the waiting one started */
static void diff_lex_poll(void) {
    if (!DL.running) return;
    uv_mutex_lock(&DL.lock);
    bool done = DL.done;
    uv_mutex_unlock(&DL.lock);
    if (!done) return;
    uv_thread_join(&DL.th);
    DL.running = false;
    ui_syn_drop(DL.syn);
    DL.syn = NULL;
    for (int i = 0; i < 2; i++) {
        free(DL.text[i]);
        DL.text[i] = NULL;
        if (DL.d) { DL.d->spans[i] = DL.spans[i]; DL.d->nspans[i] = DL.n[i]; }
        else free(DL.spans[i]);
    }
    DL.d = NULL;
    if (DL.next) {
        ui_diff_text *d = DL.next;
        DL.next = NULL;
        const char *side[2] = { d->old_text, d->new_text };
        size_t n[2] = { side[0] ? strlen(side[0]) : 0, side[1] ? strlen(side[1]) : 0 };
        diff_lex_run(d, DL.next_path ? DL.next_path : "", side, n);
    }
}

long ui_diff_lex_runs(void) { return DL.ran; }

/* "old \t new \t staged" lengths (-1: none), a newline, the three texts each ended by a NUL */
static void *difftext_decode(const ui_res *r) {
    ui_diff_text *d = calloc(1, sizeof *d);
    if (!d) abort();
    long long len[3];
    const char *nl = r->blob ? memchr(r->blob, '\n', r->n) : NULL;
    if (!nl || sscanf(r->blob, "%lld\t%lld\t%lld", &len[0], &len[1], &len[2]) != 3) return d;
    const char *p = nl + 1, *end = r->blob + r->n;
    const char **texts[3] = { &d->old_text, &d->new_text, &d->index_text };
    for (int i = 0; i < 3; i++) {
        const char *z = memchr(p, 0, (size_t)(end - p));
        if (!z) break;
        if (len[i] >= 0) *texts[i] = p;
        p = z + 1;
    }
    const char *path = r->key.path ? r->key.path : "";
    const char *side[2] = { d->old_text, d->new_text };
    size_t n[2] = { side[0] ? strlen(side[0]) : 0, side[1] ? strlen(side[1]) : 0 };
    if (n[0] + n[1] > DIFF_LEX_INLINE) { diff_lex_start(d, path, side, n); return d; }   /* U11: on a thread; plain until then */
    for (int i = 0; i < 2; i++)
        if (side[i]) d->spans[i] = ui_syntax_spans(ui_syntax_for_path(path, side[i]), side[i], n[i], &d->nspans[i]);
    return d;
}

static void difftext_free(void *data) {
    ui_diff_text *d = data;
    diff_lex_forget(d);
    free(d->spans[0]);
    free(d->spans[1]);
    free(d);
}

void model_changes_of(int64_t *id, int *n) { *id = changes_target(); *n = changes_n(); }

const ui_diff_text *model_diff_text(const ui_diff_file *f, int prio) {
    if (!f || !changes_target()) return NULL;
    diff_lex_poll();   /* U11: colors that came from the thread */
    const ui_res *r = ui_res_use((yc_rkey){ RK_DIFFFILE, changes_target(), changes_n(), f->path }, prio);
    return r->data;
}

/* ---- files as on disk (RK_FILE, core/fs/files.c) ---- */

/* "kind \t size \t mtime \t inode" and a newline, then the body: moved to the blob's start, so the
 * blob is the text, whole, for the editor to take */
static void *file_decode(const ui_res *r) {
    ui_file *f = calloc(1, sizeof *f);
    if (!f) abort();
    char *b = (char *)r->blob;
    const char *nl = b ? memchr(b, '\n', r->n) : NULL;
    if (!nl) { f->kind = FILE_BINARY; return f; }   /* not what the core sends: nothing to show */
    f->kind = atoi(b);
    const char *tab = memchr(b, '\t', (size_t)(nl - b));
    f->size = tab ? atoll(tab + 1) : 0;
    size_t head = (size_t)(nl + 1 - b);
    f->n = r->n - head;
    memmove(b, b + head, f->n);
    b[f->n] = 0;
    if (f->kind != FILE_TEXT && f->kind != FILE_IMAGE) f->n = 0;
    if (f->kind == FILE_TEXT && memchr(b, 0, f->n)) f->n = strlen(b);   /* a NUL after the first 8000 bytes: cut there */
    return f;
}

static yc_rkey file_key(int64_t root, const char *path, bool *ok) {
    *ok = root && path && *path;
    return (yc_rkey){ RK_FILE, root, 0, path };
}

ui_file_state model_file(int64_t root, const char *path, int prio) {
    ui_file_state fs = { 0 };
    bool ok;
    yc_rkey k = file_key(root, path, &ok);
    if (!ok) { fs.loading = true; return fs; }
    const ui_res *r = ui_res_use(k, prio);
    const ui_file *f = r->data;
    fs.error = r->state == RS_ERROR ? (r->error ? r->error : TR(file_unreadable))
 : NULL;
    fs.loading = !f && !fs.error;
    if (fs.loading && r->state == RS_LOADING) fs.since = r->loading_since;
    if (!f) return fs;
    fs.ver = r->ver;
    fs.kind = f->kind;
    fs.size = f->size;
    fs.taken = r->taken;
    if (r->blob && (f->kind == FILE_TEXT || f->kind == FILE_IMAGE)) { fs.body = r->blob; fs.n = f->n; }
    return fs;
}

char *model_file_take(int64_t root, const char *path, size_t *n) {
    bool ok;
    yc_rkey k = file_key(root, path, &ok);
    const ui_res *r = ok ? ui_res_peek(k) : NULL;
    const ui_file *f = r ? r->data : NULL;
    if (!f || f->kind != FILE_TEXT || !r->blob) return NULL;
    size_t len = f->n;
    char *b = ui_res_take(k, NULL);
    if (b && n) *n = len;
    return b;
}

void model_file_refetch(int64_t root, const char *path) {
    bool ok;
    yc_rkey k = file_key(root, path, &ok);
    if (ok) ui_res_refetch(k);
}

/* ---- search (RK_SEARCH, core/fs/search.c) and the file index (RK_FILEINDEX) ---- */

/* the hits of the copy's data from byte `from`: path \t line \t col \t len \t at \t text, a line each;
 * the path's tab and the line's end made NULs, the hits holding where they are */
static void search_take(const ui_res *r, ui_search *S, size_t from) {
    char *blob = (char *)r->blob;
    for (char *p = blob + from; p < blob + r->n && *p;) {
        char *end = memchr(p, '\n', (size_t)(blob + r->n - p));
        if (!end) break;   /* a batch ends with a whole line */
        *end = 0;
        if (*p == '\t') {   /* a control line */
            if (!strcmp(p, "\tdone")) S->done = true;
            else if (!strncmp(p, "\terror\t", 7)) S->error_at = (uint32_t)(p + 7 - blob);
            p = end + 1;
            continue;
        }
        char *f[6];
        int k = 0;
        f[k++] = p;
        for (char *q = p; k < 6 && (q = strchr(q, '\t')); ) { *q++ = 0; f[k++] = q; }
        if (k == 6) {
            if (S->nhits == S->cap) { S->cap = S->cap ? S->cap * 2 : 256; S->hits = realloc(S->hits, sizeof *S->hits * (size_t)S->cap); if (!S->hits) abort(); }
            ui_search_hit *h = &S->hits[S->nhits];
            int tl = (int)strlen(f[5]);
            h->path_at = (uint32_t)(f[0] - blob);
            h->text_at = (uint32_t)(f[5] - blob);
            h->line = atoi(f[1]);
            h->col = atoi(f[2]);
            h->len = atoi(f[3]);
            h->at = atoi(f[4]);
            if (h->col < 0) h->col = 0;
            if (h->len < 0) h->len = 0;
            if (h->col > tl) h->col = tl;
            if (h->col + h->len > tl) h->len = tl - h->col;
            if (!S->nhits || strcmp(blob + S->hits[S->nhits - 1].path_at, f[0])) S->files++;
            S->nhits++;
        }
        p = end + 1;
    }
    for (int i = 0; i < S->nhits; i++) { S->hits[i].path = blob + S->hits[i].path_at; S->hits[i].text = blob + S->hits[i].text_at; }
}

static void *search_decode(const ui_res *r) {
    ui_search *S = calloc(1, sizeof *S);
    if (!S) abort();
    search_take(r, S, 0);
    return S;
}

static void search_append(const ui_res *r, void *data, size_t from) { search_take(r, data, from); }

static void search_free(void *data) {
    ui_search *S = data;
    free(S->hits);
    free(S);
}

static yc_rkey search_rkey(const ui_search_key *k) { return (yc_rkey){ RK_SEARCH, k->root, k->flags, k->spec }; }

const ui_search *model_search(const ui_search_key *k, int prio, bool *running, const char **error) {
    static const ui_search none = { 0 };
    if (running) *running = false;
    if (error) *error = NULL;
    if (!k->spec || !k->root) return &none;
    const ui_res *r = ui_res_use(search_rkey(k), prio);
    const ui_search *S = r->data ? r->data : &none;
    /* idle: new this frame, subscribed at its end */
    if (running) *running = r->state == RS_IDLE || r->state == RS_LOADING || r->refreshing || (r->state == RS_READY && !S->done);
    if (error && r->state == RS_ERROR) *error = r->error;
    if (error && !*error && S->error_at && r->blob) *error = r->blob + S->error_at;   /* git could not list the files (A4) */
    return S;
}

void model_search_set(ui_search_key *k, int64_t root, int flags, const char *include, const char *exclude, const char *nav, const char *query) {
    char *spec = query && *query ? yb_search_spec(include, exclude, nav, query) : NULL;
    if (k->spec && (!spec || root != k->root || flags != k->flags || strcmp(spec, k->spec))) ui_res_let_go(search_rkey(k));
    free(k->spec);
    k->spec = spec;
    k->root = root;
    k->flags = flags;
}

void model_search_again(const ui_search_key *k) { if (k->spec) ui_res_refresh(search_rkey(k)); }

/* a path a line, in git's order: they point into the copy's data, its newlines made NULs */
static void *index_decode(const ui_res *r) {
    ui_paths *ps = calloc(1, sizeof *ps);
    if (!ps) abort();
    int cap = 0;
    for (char *p = (char *)r->blob, *end = p ? p + r->n : NULL; p && p < end;) {
        char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) nl = end;
        *nl = 0;
        if (nl > p) {
            if (ps->n == cap) { cap = cap ? cap * 2 : 1024; ps->p = realloc(ps->p, sizeof *ps->p * (size_t)cap); if (!ps->p) abort(); }
            if (nl[-1] != '/') ps->nfiles = ps->n + 1;   /* the files come first */
            ps->p[ps->n++] = p;
        }
        p = nl + 1;
    }
    return ps;
}

const ui_paths *model_file_index(int64_t root, int prio, uint64_t *ver) {
    if (ver) *ver = 0;
    if (!root) return NULL;
    const ui_res *r = ui_res_use(ui_rkey(RK_FILEINDEX, root), prio);
    if (ver) *ver = r->ver;
    return r->data;
}

void model_res_kinds(void) {
    ui_usage_kinds();   /* batch 13 */
    ui_lead_kinds();    /* plan 30 */
    ui_res_kind_set(RK_MARKS, &(ui_res_kind){ .decode = marks_decode, .free_data = marks_free });
    ui_res_kind_set(RK_BLAME, &(ui_res_kind){ .decode = blame_decode, .free_data = blame_free });
    ui_res_kind_set(RK_PROBLEMS, &(ui_res_kind){ .decode = problems_decode, .free_data = problems_free });
    ui_res_kind_set(RK_DIR, &(ui_res_kind){ .decode = dir_decode, .free_data = dir_free });
    ui_res_kind_set(RK_ITEMS, &(ui_res_kind){ .changed = items_changed, .dropped = items_dropped });
    ui_res_kind_set(RK_PAGE, &(ui_res_kind){ .decode = page_decode, .free_data = page_free, .changed = page_changed });
    ui_res_kind_set(RK_AGENTS, &(ui_res_kind){ .changed = agents_changed });
    ui_res_kind_set(RK_BRANCHES, &(ui_res_kind){ .decode = branches_decode, .free_data = branches_free, .changed = branches_changed });
    ui_res_kind_set(RK_GITSTATUS, &(ui_res_kind){ .decode = gitstatus_decode, .free_data = gitstatus_free });
    ui_turns_init();
    ui_res_kind_set(RK_AGENTCHG, &(ui_res_kind){ .decode = paths_decode, .free_data = paths_free });
    ui_res_kind_set(RK_CHANGES, &(ui_res_kind){ .decode = changes_decode, .free_data = changes_free, .changed = changes_changed, .dropped = changes_dropped });
    ui_res_kind_set(RK_DIFFFILE, &(ui_res_kind){ .decode = difftext_decode, .free_data = difftext_free });
    ui_res_kind_set(RK_FILE, &(ui_res_kind){ .decode = file_decode, .free_data = free });
    ui_res_kind_set(RK_SEARCH, &(ui_res_kind){ .decode = search_decode, .free_data = search_free, .append = search_append });
    ui_res_kind_set(RK_FILEINDEX, &(ui_res_kind){ .decode = index_decode, .free_data = paths_free });
}

static unsigned long seen_kinds[EV_KINDS];   /* events applied, by kind (the self test: what reached this client) */
unsigned long model_seen(int kind) { return kind >= 0 && kind < EV_KINDS ? seen_kinds[kind] : 0; }

/* M.threads newest first, by when each last worked (EV_THREAD i2, seconds, which the core moves when a turn starts and ends):
 * a running thread is never pushed down the list by older ones. fresh: a thread just listed, placed as the core's
 * load order has it (time, then id, both descending; the load comes in that order, so the place is found at the
 * end at once); else its time moved on: it goes before every thread of the same second or older */
static void thread_reorder(ui_thread *t, bool fresh) {
    int at = -1;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i] == t) { at = i; break; }
    if (at < 0) return;
    memmove(&M.threads[at], &M.threads[at + 1], sizeof(ui_thread *) * (size_t)(M.nthreads - at - 1));
    int n = M.nthreads - 1, to = 0;
    if (fresh) {
        to = n;
        while (to > 0) {
            const ui_thread *x = M.threads[to - 1];
            if (x->updated > t->updated || (x->updated == t->updated && x->id > t->id)) break;
            to--;
        }
    } else {
        while (to < n && M.threads[to]->updated > t->updated) to++;
    }
    memmove(&M.threads[to + 1], &M.threads[to], sizeof(ui_thread *) * (size_t)(n - to));
    M.threads[to] = t;
}

/* EV_ENVS s2: the platforms this computer keeps (their configs whole: the link to an environment on one needs it) */
static void platforms_read(const char *json) {
    for (int i = 0; i < M.nplatforms; i++) free(M.platforms[i].config);
    M.nplatforms = 0;
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, max;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, o) {
        if (M.nplatforms >= YC_PLATFORMS || !js(o, "id") || !js(o, "config")) continue;
        struct ui_platform *p = &M.platforms[M.nplatforms++];
        yb_snprintf(p->id, sizeof p->id, "%s", js(o, "id"));
        yb_snprintf(p->name, sizeof p->name, "%s", js(o, "name") ? js(o, "name") : p->id);
        p->config = yb_strdup(js(o, "config"));
    }
    yyjson_doc_free(d);
}

/* EV_ENVS: the environments this computer knows (msg.h) */
static void envs_read(const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, max;
    yyjson_val *o;
    M.nenvs = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, o) {
        if (M.nenvs >= YC_ENVS || !yyjson_is_obj(o)) continue;
        struct ui_env *e = &M.envs[M.nenvs++];
        memset(e, 0, sizeof *e);
        const char *v;
        if ((v = js(o, "id"))) yb_snprintf(e->id, sizeof e->id, "%s", v);
        if ((v = js(o, "name"))) yb_snprintf(e->name, sizeof e->name, "%s", v);
        if ((v = js(o, "route"))) yb_snprintf(e->route, sizeof e->route, "%s", v);
        if ((v = js(o, "machine"))) yb_snprintf(e->machine, sizeof e->machine, "%s", v);
        if ((v = js(o, "last_route"))) yb_snprintf(e->last_route, sizeof e->last_route, "%s", v);
        if ((v = js(o, "server"))) yb_snprintf(e->server, sizeof e->server, "%s", v);
        if ((v = js(o, "direct"))) yb_snprintf(e->direct, sizeof e->direct, "%s", v);
        e->last_at = yyjson_get_sint(yyjson_obj_get(o, "last_at"));
    }
    yyjson_doc_free(d);
    ui_env_listed();
}

/* batch 9: the old environment's read model gone, as if its core had said each was gone (the views let go of theirs) */
void model_forget_all(void) {
    ui_srv_asks_forget();   /* (the old environment's core asked) */
    ui_lead_forget();       /* (what is kept by a project's or an item's number: the next one's may have the same) */
    while (M.nsubs) { yc_msg g = { .kind = EV_THREAD_GONE, .thread = M.subs[M.nsubs - 1]->id }; model_apply(&g); }
    while (M.nthreads) {
        int before = M.nthreads;
        yc_msg g = { .kind = EV_THREAD_GONE, .thread = M.threads[M.nthreads - 1]->id };
        model_apply(&g);
        if (M.nthreads == before) { th_drop(M.threads[M.nthreads - 1]->id); free_thread(M.threads[M.nthreads - 1]); M.nthreads--; }
    }
    while (M.nprojects) { yc_msg g = { .kind = EV_PROJECT_GONE, .project = M.projects[M.nprojects - 1].id }; model_apply(&g); }
    while (M.nbots) { yc_msg g = { .kind = EV_BOT_GONE, .ver = (uint64_t)M.bots[M.nbots - 1].id }; model_apply(&g); }
    M.selected = 0;
    M.draft_project = 0;
    M.nbot_notes = 0;
    M.nspaces = 0;
    M.spaces_known = false;
}

/* EV_HELLO's s1 (proto/msg.h): which machine the core is on, its paths' ways, its clock (batch 9) */
static void hello_about(const yc_msg *m) {
    M.core.remote = false;
    M.core.notify_here = true;
    M.core.scope = YC_SCOPE_LOCAL;
    M.core.machine[0] = 0;
#ifdef _WIN32
    yb_snprintf(M.core.sep, sizeof M.core.sep, "\\");
#else
    yb_snprintf(M.core.sep, sizeof M.core.sep, "/");
#endif
    yyjson_doc *d = m->s1 ? yyjson_read(m->s1, strlen(m->s1), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (yyjson_is_obj(o)) {
        M.core.remote = yyjson_get_bool(yyjson_obj_get(o, "remote"));
        yyjson_val *sc = yyjson_obj_get(o, "scope");
        if (yyjson_is_int(sc)) M.core.scope = (int)yyjson_get_int(sc);
        const char *v;
        if ((v = yyjson_get_str(yyjson_obj_get(o, "machine")))) yb_snprintf(M.core.machine, sizeof M.core.machine, "%s", v);
        if ((v = yyjson_get_str(yyjson_obj_get(o, "os")))) yb_snprintf(M.core.os, sizeof M.core.os, "%s", v);
        if ((v = yyjson_get_str(yyjson_obj_get(o, "sep")))) yb_snprintf(M.core.sep, sizeof M.core.sep, "%s", v);
        yb_replace(&M.core.home, yyjson_get_str(yyjson_obj_get(o, "home")));
    }
    yyjson_doc_free(d);
    if (m->base) M.core.clock_skew = (double)m->base / 1000.0 - yb_now();
    if (!yc_link_remote_on()) yb_snprintf(M.home_machine, sizeof M.home_machine, "%s", M.core.machine);
}

void model_apply(yc_msg *m) {
    if (yc_link_remote_on() && m->from != YC_FROM_HOME && !M.applying_cache) ui_env_note(m);   /* batch 9: the display cache */
    if (m->kind >= 0 && m->kind < EV_KINDS) seen_kinds[m->kind]++;
    switch (m->kind) {
    case EV_PROJECT: {
        ui_project *p = model_project(m->project);
        bool fresh = !p;
        if (!p) {
            M.projects = realloc(M.projects, sizeof(ui_project) * (size_t)(M.nprojects + 1));
            p = &M.projects[M.nprojects++];
            memset(p, 0, sizeof *p);
            p->id = m->project;
        }
        yb_replace(&p->name, m->s1);
        yb_replace(&p->path, m->s2);
        yb_replace(&p->label, m->s3);
        p->root = m->i1;
        p->cached = M.applying_cache;
        p->bot = m->i2;
        p->space = (int64_t)m->ver;
        p->group = m->seq == 1;
        if (p->order != m->i3) {   /* its place (batch 14 D1): the list kept in the projects' order, then their ids' */
            p->order = m->i3;
            int i = (int)(p - M.projects);
            ui_project moved = *p;
            while (i > 0 && (M.projects[i - 1].order > moved.order || (M.projects[i - 1].order == moved.order && M.projects[i - 1].id > moved.id))) { M.projects[i] = M.projects[i - 1]; i--; }
            while (i < M.nprojects - 1 && (M.projects[i + 1].order < moved.order || (M.projects[i + 1].order == moved.order && M.projects[i + 1].id < moved.id))) { M.projects[i] = M.projects[i + 1]; i++; }
            M.projects[i] = moved;
        }
        ui_project_arrived(model_project(m->project), fresh);   /* (12-14: one the person just opened is switched to) */
        break;
    }
    case EV_SPACES: ui_spaces_apply(m); break;
    case EV_SPACE_DONE: ui_space_done(m); break;
    case EV_GROUP: ui_group_take(m); break;
    case EV_GROUP_DONE: ui_group_done(m); break;
    case EV_LEAD: ui_lead_take(m); break;
    case EV_LEAD_DONE: ui_lead_done(m); break;
    case EV_BOT_PACK: ui_bot_move_answer(m); break;
    case EV_PROJECT_SUMMARY: {
        ui_project *p = model_project(m->project);
        if (!p) break;
        if (p->sum_ver && !p->bot && m->i3 > p->sum_review && !p->sum_marked) M.dones++;
        p->sum_marked = false;
        p->sum_running = m->i1; p->sum_waiting = m->i2; p->sum_review = m->i3;
        p->sum_error = m->seq;
        p->sum_more = (int)m->base;
        p->sum_ver = m->ver;
        free(p->sum_list);
        p->sum_list = m->blob && m->nblob ? yb_strndup(m->blob, m->nblob) : NULL;
        break;
    }
    case EV_BOT: {
        ui_bot *b = (ui_bot *)model_bot((int64_t)m->ver);
        if (!b) {
            M.bots = realloc(M.bots, sizeof(ui_bot) * (size_t)(M.nbots + 1));
            if (!M.bots) abort();
            b = &M.bots[M.nbots++];
            memset(b, 0, sizeof *b);
            b->id = (int64_t)m->ver;
        }
        b->project = m->project;
        yb_replace(&b->name, m->s1);
        yb_replace(&b->agent, m->s2);
        yb_replace(&b->folder, m->s3);
        yb_replace(&b->role, m->s4);
        b->paused = m->i1 != 0;
        free(b->limits);   /* J51 */
        b->limits = m->blob && m->nblob ? yb_strndup(m->blob, m->nblob) : NULL;
        b->mem_pending = (m->i3 >> 8) & 0xff;
        b->waiting = (m->i3 >> 16) & 0xff;
        b->wait_asks = (m->seq >> 8) & 0xff;
        b->home_thread = m->thread;
        b->next_min = m->i2;
        ui_project *bp = model_project(b->project);
        if (bp) bp->bot = b->id;   /* (its EV_PROJECT came first, before the bot knew it) */
        ui_bot_arrived(b);
        break;
    }
    case EV_BOT_GONE:
        for (int i = 0; i < M.nbots; i++)
            if (M.bots[i].id == (int64_t)m->ver) {
                free(M.bots[i].name); free(M.bots[i].agent); free(M.bots[i].folder); free(M.bots[i].role);
                memmove(&M.bots[i], &M.bots[i + 1], sizeof(ui_bot) * (size_t)(M.nbots - i - 1));
                M.nbots--;
                break;
            }
        break;
    case EV_PROJECT_GONE:
        for (int i = 0; i < M.nprojects; i++)
            if (M.projects[i].id == m->project) {
                ui_group_free(&M.projects[i]);
                free(M.projects[i].name); free(M.projects[i].path); free(M.projects[i].sum_list); free(M.projects[i].label);
                memmove(&M.projects[i], &M.projects[i + 1], sizeof(ui_project) * (size_t)(M.nprojects - i - 1));
                M.nprojects--;
                break;
            }
        if (M.diff_project == m->project) { M.diff_project = M.diff_thread = M.diff_root = M.diff_tree = M.diff_folder = 0; M.diff_turn = 0; model_changes_point(); }
        ui_lead_gone(m->project);
        ui_term_reclaim();
        break;
    case EV_THREAD: {
        ui_thread *t = model_thread(m->thread);
        if (t) t->cached = M.applying_cache;
        if (!t && m->ver > 0) {   /* a sub-agent's conversation: in a list of its own */
            t = calloc(1, sizeof *t);
            if (!t) abort();
            t->id = m->thread;
            t->at_bottom = true;
            t->parent = (int64_t)m->ver;
            t->parent_seq = m->seq;
            M.subs = realloc(M.subs, sizeof(ui_thread *) * (size_t)(M.nsubs + 1));
            if (!M.subs) abort();
            M.subs[M.nsubs++] = t;
            th_put(t);
            t->cached = M.applying_cache;
        }
        bool fresh = false;
        if (!t) {
            t = calloc(1, sizeof *t);
            if (!t) abort();
            t->id = m->thread;
            t->at_bottom = true;
            M.threads = realloc(M.threads, sizeof(ui_thread *) * (size_t)(M.nthreads + 1));
            if (!M.threads) abort();
            M.threads[M.nthreads++] = t;   /* (placed by its time below) */
            th_put(t);
            t->cached = M.applying_cache;
            fresh = true;
            if (M.select_next_new == m->project) { M.selected = t->id; M.select_next_new = 0; }
        }
        int64_t was_updated = t->updated;
        t->project = m->project;
        t->origin = (int64_t)m->base;
        yb_replace(&t->title, m->s1 ? yc_tr_core_rot(m->s1) : NULL);   /* "New thread" comes as an id */
        if (t->agent && m->s2 && strcmp(t->agent, m->s2)) { free_configs(t); t->configs_live = false; }   /* switched: the new agent's last options */
        yb_replace(&t->agent, m->s2);
        yb_replace(&t->branch, m->s3);
        yb_replace(&t->worktree, m->s4);
        free(t->role);   /* blob "role \x1f driver \x1f back \x1f item" (msg.h) */
        t->role = NULL;
        t->driven = t->taken_from = t->work = 0;
        t->home = m->project;
        if (m->blob && m->nblob) {
            const char *us = memchr(m->blob, 0x1f, m->nblob);
            size_t rl = us ? (size_t)(us - m->blob) : m->nblob;
            if (rl) t->role = yb_strndup(m->blob, rl);
            if (us) t->driven = strtoll(us + 1, NULL, 10);
            const char *us2 = us ? memchr(us + 1, 0x1f, (size_t)(m->blob + m->nblob - us - 1)) : NULL;   /* J53: taken over from */
            if (us2) t->taken_from = strtoll(us2 + 1, NULL, 10);
            const char *us3 = us2 ? memchr(us2 + 1, 0x1f, (size_t)(m->blob + m->nblob - us2 - 1)) : NULL;
            if (us3) t->work = strtoll(us3 + 1, NULL, 10);
            const char *us4 = us3 ? memchr(us3 + 1, 0x1f, (size_t)(m->blob + m->nblob - us3 - 1)) : NULL;
            if (us4) t->home = strtoll(us4 + 1, NULL, 10);
        }
        t->updated = (int64_t)(uint32_t)m->i2;   /* (Unix seconds, msg.h) */
        if (!t->parent && (fresh || t->updated > was_updated)) thread_reorder(t, fresh);
        t->root = m->i3;
        /* its status as the core has it: a new core after one that died mid-turn sends it idle, and no EV_STATUS */
        t->status = m->i1;
        if (t->status != TH_RUNNING && t->status != TH_STARTING) t->unresponsive = false;
        break;
    }
    case EV_THREAD_GONE:
        for (int i = 0; i < M.nsubs; i++)
            if (M.subs[i]->id == m->thread) {
                for (int k = 0; k < M.nthreads; k++) if (M.threads[k]->sub_view == m->thread) M.threads[k]->sub_view = 0;
                th_drop(m->thread);
                free_thread(M.subs[i]);
                memmove(&M.subs[i], &M.subs[i + 1], sizeof(ui_thread *) * (size_t)(M.nsubs - i - 1));
                M.nsubs--;
                break;
            }
        for (int i = 0; i < M.nthreads; i++)
            if (M.threads[i]->id == m->thread) {
                th_drop(m->thread);
                free_thread(M.threads[i]);
                memmove(&M.threads[i], &M.threads[i + 1], sizeof(ui_thread *) * (size_t)(M.nthreads - i - 1));
                M.nthreads--;
                break;
            }
        if (M.selected == m->thread) M.selected = 0;
        ui_term_reclaim();   /* its folder's terminals stay while another thread or the project is on it */
        break;
    case EV_STATUS: {
        ui_thread *t = model_thread(m->thread);
        if (!t) break;
        t->status = m->i1;   /* the turn's start comes with EV_SUMMARY: the core's clock (R7) */
        t->unresponsive = m->i2 != 0;
        break;
    }
    case EV_SUMMARY: {
        ui_thread *t = model_thread(m->thread);
        if (!t) break;
        bool unseen = (m->base & YC_SUMMARY_UNSEEN) != 0;
        if (unseen && !t->unseen && t->turn_count == m->i3 && !t->driven && !ui_thread_busy(t)) {   /* the same turn, idle: marked unread, not done now */
            ui_project *p = model_project(t->project);
            if (p) p->sum_marked = true;
        }
        t->pending = m->i1;
        t->item_count = m->i2;
        t->turn_count = m->i3;
        t->sent_waiting = (int)(m->base & 0xffff);
        t->sent_running = (int)((m->base >> 16) & 0xffff);
        t->sent_all = (int)((m->base >> 32) & 0xffff);
        t->unseen = unseen;   /* 12-11: its last turn's end not looked at (ui_thread_to_review) */
        t->listed = (m->base & YC_SUMMARY_LISTED) != 0;
        t->auto_approve = (m->base & YC_SUMMARY_AUTO) != 0;   /* batch 15 AA */
        t->auto_count = (int)((m->base >> YC_SUMMARY_AUTO_SHIFT) & YC_SUMMARY_AUTO_MAX);
        t->started = m->ver ? (double)m->ver / 1000.0 : 0;
        t->ask_seq = m->seq;   /* the oldest request waiting: answered from the thread list */
        yb_replace(&t->ask_title, m->s1);
        yb_replace(&t->ask_options, m->s2);
        yb_replace(&t->ask_detail, m->s3);
        yc_review_get(m->s4, &t->review);
        yb_replace(&t->review_list, t->review.turn && *yc_review_list(m->s4) ? yc_review_list(m->s4) : NULL);   /* lint step 3 */
        summary_tasks(t, m->blob, m->nblob);
        break;
    }
    case EV_ITEM: {
        ui_thread *t = model_thread(m->thread);
        if (!t) break;
        ui_item *it = thread_item(t, m->seq, true);
        it->kind = m->i1;
        it->status = m->i2;
        it->resolved = m->i3;
        it->text.len = 0;
        yb_buf_puts(&it->text, m->s1);
        if (!it->text.p) yb_buf_append(&it->text, "", 0);
        yb_replace(&it->title, m->s2);
        yb_replace(&it->input, m->s3);
        yb_replace(&it->output, m->s4);
        yb_replace(&it->detail, m->blob && m->nblob ? m->blob : NULL);
        it->out_full = (uint32_t)m->base;
        it->ver = m->ver;
        it->text_len = (uint32_t)it->text.len;
        it->lines = yc_count_lines(it->text.p, it->text.len);
        it->loaded = true;
        whose_tool(it);
        held(t, (int)(it - t->items));
        ui_res_note_ver(ui_rkey(RK_ITEMS, t->id), m->ver);
        break;
    }
    case EV_APPEND: {   /* to an item whose content is not here: only its version and size (a page brings the rest) */
        ui_thread *t = model_thread(m->thread);
        ui_item *it = t ? thread_item(t, m->seq, false) : NULL;
        if (it && m->s1) {
            size_t n = strlen(m->s1);
            if (it->loaded) yb_buf_append(&it->text, m->s1, n);
            it->text_len += (uint32_t)n;
            it->lines += yc_count_lines(m->s1, n);
            it->ver = m->ver;
        }
        if (t) ui_res_note_ver(ui_rkey(RK_ITEMS, t->id), m->ver);
        break;
    }
    case EV_NOTIFIER: M.core.notify_here = m->i1 != 0 || !M.core.remote; break;
    case EV_PONG: if (m->base) M.core.clock_skew = (double)m->base / 1000.0 - yb_now(); break;
    case EV_MARKS: {
        ui_thread *t = model_thread(m->thread);
        if (t) { t->pinned = m->i1 != 0; t->archived = m->i2 != 0; t->snooze_until = (int64_t)m->ver; }
        break;
    }
    case EV_AGENT_NEXT: {
        ui_thread *t = model_thread(m->thread);
        if (t) yb_replace(&t->agent_next, m->s1);
        if (t && m->s1) t->configs_live = false;   /* the next agent's options shown (composer.c); undone, the core sends its own again */
        break;
    }
    case EV_WORKTREE: {
        ui_thread *t = model_thread(m->thread);
        if (t) { t->wt_state = m->i1; t->wt_id = (int64_t)m->ver; t->wt_merging = m->i2 != 0; yb_replace(&t->wt_error, m->s1); }
        break;
    }
    case EV_TREES: {
        ui_thread *t = model_thread(m->thread);
        if (t) model_trees_take(t, m->blob, m->nblob);
        break;
    }
    case EV_QUEUE: {
        ui_thread *t = model_thread(m->thread);
        if (t) { parse_queue(t, m->s1); t->queue_held = m->i1 != 0; }
        break;
    }
    case EV_COMMANDS: {
        ui_thread *t = model_thread(m->thread);
        if (t) { model_commands(t, m->s1); t->cmds_live = true; }
        break;
    }
    case EV_CONFIG: {
        ui_thread *t = model_thread(m->thread);
        if (!t || t->agent_next) break;   /* a switch chosen: the next agent's shown (the core sends these again when it is undone) */
        parse_configs(t, m->s1);
        t->configs_live = true;
        free(t->opts_agent); t->opts_agent = NULL;   /* (shown its agent's worked-out ones again later: from anew) */
        break;
    }
    case EV_USAGE: {
        ui_thread *t = model_thread(m->thread);
        if (t && m->i1 > 0) { t->used = m->i1; t->size = m->i2; yb_replace(&t->cost, m->s1); }   /* (0: only J54's totals came) */
        if (t) { t->spent_tokens = (int64_t)m->ver; t->kids_tokens = (int64_t)m->base; yb_replace(&t->spent_usd, m->s2); yb_replace(&t->kids_usd, m->s3); }
        break;
    }
    case EV_RES: ui_res_apply(m); break;
    case EV_HELLO: {
        uint64_t was = ui_res_epoch();
        ui_res_apply(m);
        hello_about(m);
        if (yc_link_remote_on() && m->from != YC_FROM_HOME) ui_rtools_hello(m);
        if (yc_link_remote_on() && m->from != YC_FROM_HOME) ui_env_hello();   /* batch 9: its identity checked, its window's state asked for */
        else if (!yc_link_remote_on()) ui_session_unhold();   /* (its state, when it had one, came before: EV_UI_STATE) */
        /* J50: a new core counts its items' versions from 1 again: what this window holds of before keeps its content but
         * not its version, or the new core's (an approval it found expired, a tool it found cut off) would lose to it. The
         * pages kept go: they say the old versions, and one put in while the new page is on its way would win over that */
        if (was && m->ver != was) {
            for (int i = 0; i < M.nthreads; i++)
                for (int k = 0; k < M.threads[i]->nitems; k++) M.threads[i]->items[k].ver = 0;
            ui_res_drop_copies(RK_PAGE);
        }
        /* a core that worked on with no window (it ran before this one came): said once, the first time */
        if (m->i3 > 0 && yc_link_state() != YC_LINK_LOCAL && !M.core.remote && !ui_pref(PREF_BG_TOLD)) {   /* (this computer's core only) */
            yb_replace(&M.toast_text, TR(app_background_note));
            M.toast_tone = 0;
            ui_pref_set(PREF_BG_TOLD, 1);
        }
        break;
    }
    case EV_CHECKPOINTS: {
        ui_thread *t = model_thread(m->thread);
        if (t) { t->turns = m->i1; t->can_revert = (m->i2 & YC_REVERT_NATIVE) != 0; t->can_restart = (m->i2 & YC_REVERT_FRESH) != 0; t->handoff_turn = m->i3; }
        break;
    }
    case EV_TRUNCATE: {
        ui_thread *t = model_thread(m->thread);
        if (!t) break;
        int keep = 0;
        while (keep < t->nitems && t->items[keep].seq < m->seq) keep++;
        for (int i = keep; i < t->nitems; i++) unload_item(&t->items[i]);
        t->nitems = keep;
        ui_res_note_ver(ui_rkey(RK_ITEMS, t->id), m->ver);
        break;
    }
    case EV_GIT_DONE:
        if (ui_group_commit_done(m)) break;   /* the dialog over several repositories' */
        if (m->i2 == CMD_GIT_MESSAGE) {   /* the message written: into the box (the person commits it) */
            M.git_writing = false;
            if (m->i1 && m->s1) yb_snprintf(M.commit_msg, sizeof M.commit_msg, "%s", m->s1);
            else { yb_replace(&M.toast_text, m->s1); M.toast_tone = 2; }
            break;
        }
        M.git_busy = false;
        M.git_net = false;
        yb_replace(&M.toast_text, m->s1);
        M.toast_tone = m->i1 ? 1 : 2;
        if (m->i1 && m->i2 == CMD_GIT_COMMIT) { M.commit_msg[0] = 0; M.commit_amend = false; yb_replace(&M.git_fail, NULL); }
        if (!m->i1 && m->i2 == CMD_GIT_COMMIT) { yb_replace(&M.git_fail, m->s1); M.git_fail_root = m->thread; }   /* for the agent to fix */
        break;
    case EV_RUN_CONFIGS: ui_term_run_configs_edited(m->thread); break;
    case EV_FORMATTED:   /* (no formatter for the language: said quietly) */
        kit_editor_formatted(m->thread, m->seq, m->s1, m->s2, m->s3, m->s3 && !strncmp(m->s3, YC_T("core-no-formatter"), strlen(YC_T("core-no-formatter"))));
        break;
    case EV_FILE_SAVED:
        if (m->s1) kit_editor_saved(m->thread, m->s1, m->i1);
        if (!m->i1 && m->s2) { yb_replace(&M.toast_text, m->s2); M.toast_tone = 2; }
        break;
    case EV_FILE_OP:
        if (m->i1 == FILE_OP_PICTURE) ui_md_pictured(m->seq, m->i2 ? m->s1 : NULL);
        ui_files_op_done(m->thread, m->i1, m->i2 != 0, m->s1, m->s2, m->s3); break;
    case EV_REPLACED: ui_search_replaced(m); break;
    case EV_UI_STATE:   /* batch 9: a remote environment's is kept by this computer's core (s2 its id); the remote core's own is not ours */
        if (m->s2 && *m->s2) { if (!strcmp(m->s2, M.env)) ui_session_restore(m->s1); }
        else if (!yc_link_remote_on()) ui_session_restore(m->s1);
        break;
    case EV_ENVS: platforms_read(m->s2); envs_read(m->s1); break;
    case EV_REMOTE_KEY:   /* batch 9: remoteview.c copies the key, shows the share code's link */
        if (m->i1 == 1) { yb_replace(&M.remote_share, m->s1); yb_replace(&M.remote_share_error, m->s2); }
        else if (m->i1 == 2) {   /* the browser login's page: opened here (the selftest only says it) */
            yb_replace(&M.remote_link_code, m->s3);
            M.remote_link_over = 0;
            if (getenv("YCODE_SELFTEST_LINK")) fprintf(stderr, "selftest: link url=%s code=%s\n", m->s1 ? m->s1 : "-", m->s3 ? m->s3 : "-");
            else ui_open_url(m->s1);
        } else if (m->i1 == 3) { yb_replace(&M.remote_link_code, NULL); M.remote_link_over = m->s2 ? 2 : 1; }
        else if (m->i1 == 4) { yb_replace(&M.platfetch_config, m->s1); yb_replace(&M.platfetch_info, m->s3); yb_replace(&M.platfetch_error, m->s2); M.platfetch_seq++; }
        else yb_replace(&M.remote_key, m->s1);
        break;
    case EV_ENV_CACHE: ui_env_cache_arrived(m->s1, m->blob, m->nblob); break;
    case EV_DIRECT_KEY: ui_env_direct_key(m->s2, m->i1, m->s1); break;
    case EV_DESK: ui_desk_event(m); break;   /* plan 19: a remote desktop's grant (ui/desk/deskui.c) */   /* batch 9: offline direct, kept with the environment */
    case EV_SRV_LINK: ui_env_srv_link(m); break;   /* plan 22: ui/env.c */
    case EV_SRV_ASK: ui_srv_ask_arrived(m); break;   /* plan 22: views/serverdlg.c asks */
    case EV_ASKPASS: M.askpass_seq = m->seq; yb_replace(&M.askpass_text, m->s1); break;   /* batch 9: envview.c asks */
    case EV_SETTINGS: ui_settings_received(m->s1, m->seq, m->from == YC_FROM_HOME); break;
    case EV_ATTACHED: ui_composer_attached(m->thread, m->project, m->seq, m->s1, m->s2); break;
    case EV_ENV_BACKUP: ui_env_backup_arrived(m); break;
    case EV_HOSTBUILD: ui_env_hostbuild(m); break;   /* (this computer's core: the SSH host's build, docs/remote.md "主机的构建") */
    case EV_FETCHED:   /* a remote file to open with this computer's app */
        if (m->blob && ui_open_fetched(m->seq, m->s1, m->blob, m->nblob)) { m->blob = NULL; m->nblob = 0; }
        else { yb_replace(&M.toast_text, m->s2 ? m->s2 : TR(files_open_failed)); M.toast_tone = 2; }
        break;
    case EV_TERM_DATA: {   /* thread: the root whose shell it is (msg.h) */
        term_feed(m->thread, m->i3, m->seq, m->ver, m->s1, (size_t)m->i1);
        /* taken (fed, or dropped for a terminal that is gone): tell the core each YC_TERM_ACK_STEP, so it keeps
         * reading the shell (termhost.c's credit). Acked here, not in term.c: data nobody shows is taken too. */
        uint64_t end = m->ver + (uint64_t)(m->i1 > 0 ? m->i1 : 0);
        uint64_t step = M.core.remote ? YC_TERM_ACK_STEP_REMOTE : YC_TERM_ACK_STEP;   /* (a remote core's credit is small) */
        if (end / step != m->ver / step) {
            yc_msg *a = yc_msg_new(CMD_TERM_ACK);
            a->thread = m->thread;
            a->i3 = m->i3;
            a->seq = m->seq;
            a->ver = end;
            yc_core_send(a);
        }
        break;
    }
    case EV_TERM_EXIT: term_exited(m->thread, m->i3, m->seq, m->i1, m->s1, m->i2 == 1, (int)m->ver); break;
    case EV_RAISE:   /* a second launch of the app: this window to the front, with what it was started for (main.c) */
        M.raise = true;
        yb_replace(&M.raise_args, m->s1);
        break;
    case EV_BYE: M.core_bye = true; break;   /* a complete quit (another client's): this window goes too (main.c) */
    case EV_LINK:   /* the link to the core went down or came back (ui/link_socket.c) */
        if (m->i1 != YC_LINK_UP && m->i1 != YC_LINK_STUCK && yc_link_remote_on()) ui_rtools_down();
        M.link_state = m->i1;
        if (m->i2) { ui_res_reconnected(false); term_reattach_all(); M.link_back_at = yb_now(); }   /* the hello went first */
        break;
    case EV_AGENT_AUTH: {   /* a login's state (the Accounts page) */
        ui_auth *a = m->s1 ? model_auth(m->s1, true) : NULL;
        if (!a) break;
        a->state = m->i1;
        yyjson_doc *d = m->s2 ? yyjson_read(m->s2, strlen(m->s2), 0) : NULL;
        yyjson_val *o = yyjson_doc_get_root(d);
        yb_replace(&a->email, js(o, "email")); yb_replace(&a->plan, js(o, "plan")); yb_replace(&a->method, js(o, "method"));
        yb_replace(&a->expires, js(o, "expires")); yb_replace(&a->url, js(o, "url")); yb_replace(&a->user_code, js(o, "user_code"));
        yb_replace(&a->error, js(o, "error"));
        a->needs_code = yyjson_get_bool(yyjson_obj_get(o, "needs_code"));
        a->codex = yyjson_get_bool(yyjson_obj_get(o, "codex"));
        a->no_logout = yyjson_get_bool(yyjson_obj_get(o, "no_logout"));
        yyjson_doc_free(d);
        break;
    }
    case EV_SKILL_STAGED: ui_skill_staged(m); break;   /* J31: to confirm (views/skillsview.c) */
    case EV_QUOTA_TEST: ui_provider_quota_answer(m->seq, m->i1 != 0, m->s1, m->s2); break;   /* batch 13: the dialog's "Test" (providerview.c) */
    case EV_PROVIDER_MODELS:   /* the provider dialog's request answered (settingsview.c) */
        M.provider_models.seq = m->seq;
        M.provider_models.ok = m->i1 != 0;
        yb_replace(&M.provider_models.json, m->s2);
        yb_replace(&M.provider_models.error, m->s1);
        break;
    case EV_TOAST:
        yb_replace(&M.toast_text, m->s1);
        M.toast_tone = m->i1;
        break;
    case EV_BOT_NOTE: {
        if (M.nbot_notes == UI_BOT_NOTES) memmove(M.bot_notes, M.bot_notes + 1, sizeof M.bot_notes[0] * (size_t)--M.nbot_notes);
        int k = M.nbot_notes++;
        M.bot_notes[k].bot = (int64_t)m->ver; M.bot_notes[k].thread = m->thread; M.bot_notes[k].tone = m->i1; M.bot_notes[k].asks = m->i2 != 0;
        yb_snprintf(M.bot_notes[k].title, sizeof M.bot_notes[k].title, "%s", m->s1 ? m->s1 : "");
        yb_snprintf(M.bot_notes[k].body, sizeof M.bot_notes[k].body, "%s", m->s2 ? m->s2 : "");
        break;
    }
    default: break;
    }
}
