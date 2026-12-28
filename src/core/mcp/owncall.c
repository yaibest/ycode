/* ycode's own tools' calls and their rows told together (owncall.h; docs/design/agent/own-tools.md OT2, OT3).
 *
 * Which row is a call's: by the number the agent gave the call where it says it (Claude Code: _meta "claudecode/toolUseId",
 * Codex: _meta "callId": the row's own tool id), in the thread whose token it is and in its sub-agents' (they use the same
 * token, their rows are in their own threads). An agent that says none (ACP): the thread's oldest row that still runs, names
 * the tool and has no call yet -- by its name only: the arguments are not written alike on both sides. Neither: the row stays
 * the plain one, nothing is guessed. A result's own _meta, which comes back through the agent's stream, is not believed: any
 * other server could write the same.
 *
 * A call may come before its row does: it is kept (at most OWN_WAITING a thread, the oldest let go) until yc_ev_tool makes it. */
#include "core/core_internal.h"
#include "core/mcp/owncall.h"
#include "core/bot/toolargs.h"
#include "core/res.h"
#include "core/store.h"
#include "core/ssh/ssh.h"
#include "tool/tooldetail.h"
#include <stdlib.h>
#include <string.h>

#define OWN_WAITING 32          /* a thread's calls no row was found for; past it the oldest is let go (its row stays plain) */
#define OWN_IDS 50              /* a list's threads kept; the rest counted */
#define OWN_NAME 120
#define OWN_SRV 24              /* a server's id (ssh.h) */
#define OWN_MAX (4u << 10)      /* the JSON's bytes at most: past it the list halved, then the name, then the paths left out */
#define OWN_LOOK 400            /* rows looked at from the end for a call's own: a turn's last ones */

typedef struct own_call {
    struct own_call *next;      /* oldest first */
    unsigned no;
    int64_t caller;             /* the thread whose token it is */
    char id[96];                /* the agent's number for it, "" none said */
    char tool[24];
    char *shown;                /* a server's tool: its row's title as ycode writes it ("web-1 $ df -h"), NULL */
    int64_t row_thread;         /* its row, once found: 0 not yet */
    int row;
    bool ended;                 /* answered (or its connection went) */
    double began;
    /* what the row says of it (OT2) */
    int64_t thread, ids[OWN_IDS];
    bool thread_said;           /* thread is written, 0 too (one that came to nothing) */
    int nids, more;
    int64_t what[YC_OWNCALL_ASK + 1];
    char host[64], path[256], to[256], name[OWN_NAME + 1], end[12];
    char srv[OWN_IDS][OWN_SRV]; /* the servers: one, or ssh_hosts' */
    int nsrvs, count;           /* count: a folder's entries, how many of what was done with the list of work; -1 not said */
    int64_t item;               /* plan 30: of the list of work, 0 none */
    char did[8], *items;        /* ... what was done with it, "" it was looked at; those added (JSON), NULL */
    bool exit_known;
    int exit;
    long ms;                    /* -1 not yet */
} own_call;

static own_call *calls;         /* those not answered, or answered with no row yet */
static unsigned last_no;
static yc_owncall_stats ST;

static own_call *call_of(unsigned no) {
    for (own_call *c = no ? calls : NULL; c; c = c->next) if (c->no == no) return c;
    return NULL;
}

static void let_go(own_call *c) {
    for (own_call **p = &calls; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    free(c->shown);
    free(c->items);
    free(c);
}

/* a string into a field, cut at a whole character */
static void put(char *out, size_t cap, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n >= cap) n = yb_utf8_cut(s, n, cap - 1);
    if (n) memcpy(out, s, n);
    out[n] = 0;
}

/* ---- its words on the row ---- */

static char *own_json(const own_call *c, int ids, bool name, bool paths) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "own", o);
    yyjson_mut_obj_add_str(d, o, "t", c->tool);   /* first: the window reads it off without parsing (yc_own_tool_of) */
    if (c->did[0]) yyjson_mut_obj_add_str(d, o, "did", c->did);   /* (and this next: yc_own_hands_out) */
    if (c->item) yyjson_mut_obj_add_sint(d, o, "item", c->item);
    if (paths && c->items) yyjson_mut_obj_add_val(d, o, "items", yyjson_mut_raw(d, c->items));
    if (c->did[0] && c->more) yyjson_mut_obj_add_int(d, o, "more", c->more);
    if (c->thread_said) yyjson_mut_obj_add_sint(d, o, "thread", c->thread);
    if (c->nids) {
        yyjson_mut_val *arr = yyjson_mut_arr(d);
        for (int i = 0; i < ids; i++) yyjson_mut_arr_add_sint(d, arr, c->ids[i]);
        yyjson_mut_obj_add_val(d, o, "threads", arr);
        if (c->more + c->nids - ids > 0) yyjson_mut_obj_add_int(d, o, "more", c->more + c->nids - ids);
    }
    static const char *const keys[] = { [YC_OWNCALL_WT] = "wt", [YC_OWNCALL_JOB] = "job", [YC_OWNCALL_LOG] = "log", [YC_OWNCALL_AUTO] = "auto", [YC_OWNCALL_ASK] = "ask" };
    if (c->nsrvs && !strcmp(c->tool, "ssh_hosts")) {
        yyjson_mut_val *arr = yyjson_mut_arr(d);
        for (int i = 0; i < c->nsrvs; i++) yyjson_mut_arr_add_str(d, arr, c->srv[i]);
        yyjson_mut_obj_add_val(d, o, "srvs", arr);
        if (c->more) yyjson_mut_obj_add_int(d, o, "more", c->more);
    } else if (c->nsrvs) yyjson_mut_obj_add_str(d, o, "srv", c->srv[0]);
    for (int i = 0; i <= YC_OWNCALL_ASK; i++) if (c->what[i]) yyjson_mut_obj_add_sint(d, o, keys[i], c->what[i]);
    if (c->host[0]) yyjson_mut_obj_add_str(d, o, "host", c->host);
    if (paths && c->path[0]) yyjson_mut_obj_add_str(d, o, "path", c->path);
    if (paths && c->to[0]) yyjson_mut_obj_add_str(d, o, "to", c->to);
    if (name && c->name[0]) yyjson_mut_obj_add_str(d, o, "name", c->name);
    if (c->end[0]) yyjson_mut_obj_add_str(d, o, "end", c->end);
    if (c->exit_known) yyjson_mut_obj_add_int(d, o, "exit", c->exit);
    if (c->ms >= 0) yyjson_mut_obj_add_sint(d, o, "ms", c->ms);
    if (c->count >= 0) yyjson_mut_obj_add_int(d, o, "n", c->count);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!s) abort();
    return s;
}

/* into the row's detail; true: it changed */
static bool write_on(own_call *c, yc_item *it) {
    int ids = c->nids;
    bool name = true, paths = true;
    char *add = own_json(c, ids, name, paths);
    while (strlen(add) > OWN_MAX && (ids || name || paths)) {
        if (ids) ids /= 2; else if (name) name = false; else paths = false;
        free(add);
        add = own_json(c, ids, name, paths);
    }
    char *merged = ya_detail_merge(it->detail, add);
    free(add);
    if (!merged || (it->detail && !strcmp(it->detail, merged))) { free(merged); return false; }
    free(it->detail);
    it->detail = merged;
    return true;
}

static void place(own_call *c, const yc_thread *t, const yc_item *it) {
    c->row_thread = t->id;
    c->row = it->seq;
    ST.placed++;
}

/* something of it is known now: onto its row, if that is known */
static void say(own_call *c) {
    yc_thread *t = c->row_thread ? yc_thread_get(c->row_thread) : NULL;
    yc_item *it = t ? yc_item_get(t, c->row) : NULL;
    if (it && write_on(c, it)) yc_item_emit(t, it);
}

/* ---- which row ---- */

static bool has_own(const yc_item *it) { return it->detail && strstr(it->detail, "\"own\":{"); }

/* does this name a call of ycode's `tool`: "mcp__ycode__read_thread", "ycode: read_thread", "$ mcp__ycode_read_thread -j ...",
 * "ycode_read_thread", "read_thread (ycode MCP Server)", or the name alone */
static bool names(const char *s, const char *tool) {
    size_t n = strlen(tool);
    if (!s) return false;
    if (!strncmp(s, tool, n) && (!s[n] || (s[n] == ' ' && strstr(s + n, YB_APP.id)))) return true;
    for (const char *p = strstr(s, YB_APP.id); p; p = strstr(p + 1, YB_APP.id)) {
        const char *q = p + strlen(YB_APP.id);
        size_t gap = strspn(q, "_:. /-");
        q += gap;
        if (gap && gap <= 4 && !strncmp(q, tool, n) && !(q[n] >= 'a' && q[n] <= 'z') && q[n] != '_') return true;
    }
    return false;
}

static bool is_row(const own_call *c, const yc_item *it, const char *title) {   /* title: the agent's own words for it, this time's */
    if (it->kind != IT_TOOL) return false;
    if (c->id[0]) return it->tool_id && !strcmp(it->tool_id, c->id);
    if ((it->status != TS_RUNNING && it->status != TS_PENDING) || has_own(it)) return false;
    if (names(title ? title : it->title, c->tool) || (c->shown && it->title && !strcmp(c->shown, it->title))) return true;
    return it->input && strlen(it->input) < 4096 && names(it->input, c->tool);
}

static yc_item *find_in(const own_call *c, yc_thread *t) {
    yc_item *got = NULL;
    int from = t->nitems - OWN_LOOK > 0 ? t->nitems - OWN_LOOK : 0;
    for (int i = t->nitems - 1; i >= from; i--)
        if (is_row(c, &t->items[i], NULL)) { got = &t->items[i]; if (c->id[0]) break; }   /* (no number: on to the oldest) */
    return got;
}

static yc_thread *root_of(yc_thread *t) {   /* a sub-agent's own thread: the one whose agent it is */
    for (int i = 0; i < 8 && t && t->parent; i++) t = yc_thread_get(t->parent);
    return t;
}

static bool find_row(own_call *c, yc_thread *caller) {
    yc_item *it = find_in(c, caller);
    yc_thread *in = caller;
    for (yc_thread *x = CORE.threads; x && !it; x = x->next)
        if (x->parent && x != caller && x->loaded && root_of(x) == caller) { it = find_in(c, x); in = x; }
    if (!it) return false;
    place(c, in, it);
    return true;
}

bool yc_owncall_row(yc_thread *t, yc_item *it, const char *title) {
    if (!calls) return false;
    const yc_thread *root = root_of(t);
    for (own_call *c = calls; root && c; c = c->next) {
        if (c->row_thread || c->caller != root->id || !is_row(c, it, title)) continue;
        place(c, t, it);
        ST.late++;
        bool changed = write_on(c, it);
        if (c->ended) let_go(c);
        return changed;
    }
    return false;
}

/* ---- a call ---- */

unsigned yc_owncall_begin(yc_thread *caller, const char *tool, yyjson_val *args, yyjson_val *meta) {
    if (!caller || !tool || strlen(tool) >= sizeof ((own_call *)0)->tool) return 0;
    int waiting = 0;
    own_call *oldest = NULL;
    for (own_call *c = calls; c; c = c->next) if (c->caller == caller->id && !c->row_thread) { if (!oldest) oldest = c; waiting++; }
    if (waiting >= OWN_WAITING) { ST.dropped++; let_go(oldest); }
    own_call *c = calloc(1, sizeof *c);
    if (!c) abort();
    if (!++last_no) last_no = 1;
    c->no = last_no;
    c->caller = caller->id;
    c->began = yb_now();
    c->ms = c->count = -1;
    put(c->tool, sizeof c->tool, tool);
    const char *num = yyjson_get_str(yyjson_obj_get(meta, "claudecode/toolUseId"));
    if (!num) num = yyjson_get_str(yyjson_obj_get(meta, "callId"));
    if (num && strlen(num) < sizeof c->id) put(c->id, sizeof c->id, num);
    /* what the arguments name */
    yyjson_val *v = yyjson_obj_get(args, "thread_id");
    const yc_thread *t = yyjson_is_int(v) ? yc_thread_get(yyjson_get_sint(v)) : !strcmp(tool, "tell_driver") && caller->driven > 0 ? yc_thread_get(caller->driven) : NULL;
    if (t && !t->parent) { c->thread = t->id; c->thread_said = true; put(c->name, sizeof c->name, t->title); }
    if (!strcmp(tool, "update_automation") || !strcmp(tool, "delete_automation")) {   /* (one of its own only: the tool refuses another's) */
        int64_t id = yc_arg_id(args, "id");
        if (id && yc_auto_bot(id) == yc_bot_of_project(caller->project)) put(c->name, sizeof c->name, yc_auto_name(id));
    }
    put(c->host, sizeof c->host, yyjson_get_str(yyjson_obj_get(args, "host")));
    put(c->path, sizeof c->path, yyjson_get_str(yyjson_obj_get(args, "path")));
    if (!strncmp(tool, "ssh_", 4)) {
        char *as = yb_printf("mcp__%s__%s", YB_APP.id, tool), *json = args ? yyjson_val_write(args, 0, NULL) : NULL;
        c->shown = yc_srvtool_title(as, json);
        free(as);
        free(json);
    }
    own_call **p = &calls;
    while (*p) p = &(*p)->next;
    *p = c;
    ST.calls++;
    find_row(c, caller);
    say(c);
    return c->no;
}

static void over(own_call *c) {
    c->ended = true;
    if (c->row_thread) let_go(c);   /* (else kept for its row: yc_owncall_row) */
}

void yc_owncall_end(unsigned no, bool error) {
    own_call *c = call_of(no);
    if (!c) return;
    if (c->ms < 0) c->ms = (long)((yb_now() - c->began) * 1000);
    if (error) put(c->end, sizeof c->end, "error");
    say(c);
    over(c);
}

void yc_owncall_left(unsigned no) {
    own_call *c = call_of(no);
    if (c) over(c);
}

void yc_owncall_thread(unsigned no, const yc_thread *t) {
    own_call *c = call_of(no);
    if (!c) return;
    c->thread = t ? t->id : 0;
    c->thread_said = true;
    put(c->name, sizeof c->name, t ? t->title : NULL);
    say(c);
}

void yc_owncall_listed(unsigned no, int64_t thread) {   /* (said with its end) */
    own_call *c = call_of(no);
    if (c && c->nids < OWN_IDS) c->ids[c->nids++] = thread;
    else if (c) c->more++;
}

void yc_owncall_say(unsigned no) {
    own_call *c = call_of(no);
    if (c) say(c);
}

void yc_owncall_about(unsigned no, int what, int64_t id) {
    own_call *c = call_of(no);
    if (!c || what < 0 || what > YC_OWNCALL_ASK || c->what[what] == id) return;
    c->what[what] = id;
    say(c);
}

void yc_owncall_name(unsigned no, const char *name) {
    own_call *c = call_of(no);
    if (c) put(c->name, sizeof c->name, name);
}

void yc_owncall_place(unsigned no, const char *host, const char *path, const char *to) {
    own_call *c = call_of(no);
    if (!c) return;
    if (host) put(c->host, sizeof c->host, host);
    if (path) put(c->path, sizeof c->path, path);
    if (to) put(c->to, sizeof c->to, to);
}

void yc_owncall_server(unsigned no, const char *id) {
    own_call *c = call_of(no);
    if (!c) return;
    if (strcmp(c->tool, "ssh_hosts")) c->nsrvs = 0;
    if (c->nsrvs < OWN_IDS) put(c->srv[c->nsrvs++], OWN_SRV, id);
    else c->more++;
}

void yc_owncall_count(unsigned no, int n) {
    own_call *c = call_of(no);
    if (c) c->count = n;
}

void yc_owncall_took(unsigned no, double seconds) {
    own_call *c = call_of(no);
    if (c) c->ms = seconds > 0 ? (long)(seconds * 1000) : 0;
}

void yc_owncall_ended(unsigned no, const char *how) {
    own_call *c = call_of(no);
    if (c) put(c->end, sizeof c->end, how);
}

void yc_owncall_exit(unsigned no, int code) {
    own_call *c = call_of(no);
    if (c) { c->exit = code; c->exit_known = true; }
}

static unsigned now_no;
void yc_owncall_now(unsigned no) { now_no = no; }

bool yc_owncall_card(const yc_thread *t, int what, int64_t id, const char *name) {
    own_call *c = call_of(now_no);
    if (!c || c->caller != t->id || what < 0 || what > YC_OWNCALL_ASK) return false;
    put(c->name, sizeof c->name, name);
    if (c->row_thread != t->id) return false;   /* (a sub-agent's row: the card belongs in the conversation) */
    c->what[what] = id;
    say(c);
    return true;
}

void yc_owncall_waits(void) { yc_owncall_ended(now_no, "waiting"); }

void yc_owncall_work(const char *did, int n, int more, int64_t item, const char *name, const char *items) {
    own_call *c = call_of(now_no);
    if (!c) return;
    put(c->did, sizeof c->did, did);
    c->count = did ? n : -1;
    c->more = more;
    c->item = item;
    put(c->name, sizeof c->name, name);
    yb_replace(&c->items, items);
}

void yc_owncall_turn_ended(yc_thread *t) {
    for (own_call *c = calls, *next; c; c = next) {
        next = c->next;
        if (c->caller != t->id || !c->ended) continue;
        ST.dropped++;
        let_go(c);
    }
}

void yc_owncall_forget(int64_t thread) {
    for (own_call *c = calls, *next; c; c = next) {
        next = c->next;
        if (c->caller == thread) let_go(c);
        else if (c->row_thread == thread) { c->row_thread = 0; c->row = 0; }
    }
}

yc_owncall_stats yc_owncall_counts(void) {
    ST.waiting = 0;
    for (own_call *c = calls; c; c = c->next) ST.waiting += c->row_thread == 0;
    return ST;
}

/* ---- RK_OWN_AT: which row a thing came from (OT11) ---- */

typedef struct { bool log; int64_t id, thread; int seq; } where;

static bool number_is(const char *own, const char *key, int64_t id) {   /* "key":id in a row's own words */
    char want[48];
    int n = yb_snprintf(want, sizeof want, "\"%s\":%lld", key, (long long)id);
    for (const char *p = strstr(own, want); p; p = strstr(p + n, want)) if (p[n] < '0' || p[n] > '9') return true;
    return false;
}

/* is it the row of the call that did that: not of one that waited for it, read it or stopped it (a server's), nor of one that only
 * wrote to the thread; a row from before "own" was: a thread's start by its answer */
static bool row_is(const where *w, const char *title, const char *output, const char *detail) {
    const char *own = detail ? strstr(detail, "\"own\":{\"t\":\"") : NULL, *tool = own ? own + 12 : NULL;
    if (tool && w->log) return !strncmp(tool, "ssh_", 4) && strncmp(tool, "ssh_wait\"", 9) && strncmp(tool, "ssh_output\"", 11) && strncmp(tool, "ssh_stop\"", 9) && number_is(tool, "log", w->id);
    if (tool) return !strncmp(tool, "start_thread\"", 13) && number_is(tool, "thread", w->id);
    static const char said[] = "Started thread ";
    const char *p = !w->log && title && strstr(title, "start_thread") && output ? strstr(output, said) : NULL;
    return p && p - output < 64 && strtoll(p + sizeof said - 1, NULL, 10) == w->id;
}

static bool where_of(yc_rkey key, where *w) {
    memset(w, 0, sizeof *w);
    const char *p = key.path ? key.path : "";
    w->log = !strncmp(p, "log=", 4);
    if (!w->log && strncmp(p, "thread=", 7)) return false;
    w->id = strtoll(p + (w->log ? 4 : 7), NULL, 10);
    return w->id > 0;
}

static char *said_where(const where *w, size_t *n) {
    char *s = yb_printf("%lld\t%d", (long long)w->thread, w->seq);
    *n = strlen(s);
    return s;
}

/* the last rows of the thread and of its sub-agents' that are in memory: one just made is not in the database yet */
char *yc_res_own_at_now(yc_rkey key, size_t *n, char **err) {
    where w;
    if (!yc_thread_get(key.id)) { *err = yb_strdup(YC_T("core-no-thread")); return NULL; }
    if (!where_of(key, &w)) return said_where(&w, n);   /* (none: what was asked is not one of these) */
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->loaded || (t->id != key.id && t->parent != key.id)) continue;
        for (int i = t->nitems - 1; i >= 0 && i >= t->nitems - OWN_LOOK; i--) {
            const yc_item *it = &t->items[i];
            if (it->kind != IT_TOOL || !row_is(&w, it->title, it->output, it->detail)) continue;
            w.thread = t->id;
            w.seq = it->seq;
            return said_where(&w, n);
        }
    }
    return NULL;   /* the database's */
}

static bool take_row(void *u, int64_t thread, int seq, const char *title, const char *output, const char *detail) {
    where *w = u;
    if (!row_is(w, title, output, detail)) return false;
    w->thread = thread;
    w->seq = seq;
    return true;
}

char *yc_res_own_at(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra; (void)err;
    where w;
    if (where_of(key, &w)) {
        char has[48];
        yb_snprintf(has, sizeof has, "\"%s\":%lld", w.log ? "log" : "thread", (long long)w.id);
        yc_store_find_row(key.id, has, w.log ? "\x01" : "start_thread", take_row, &w);   /* (a log's: by its number only) */
    }
    return said_where(&w, n);
}
