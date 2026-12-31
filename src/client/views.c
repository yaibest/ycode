#include "client/views.h"
#include "proto/sshtext.h"
#include "client/desk.h"
#include "client/model.h"
#include "client/msgcard.h"
#include "client/ownask.h"
#include "client/ownsay.h"
#include "client/res.h"
#include "client/store.h"
#include "client/term.h"
#include "present/toolrow.h"
#include "client/viewcache.h"
#include "syntax/syntax.h"
#include "text/fuzzy.h"
#include "text/linediff.h"
#include "proto/cronsay.h"
#include "base/util.h"
#include "proto/envroute.h"
#include "proto/items.h"
#include "proto/link.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static bool ready = true;   /* the view being built had its data (ycc_view_ready) */
bool ycc_view_ready(void) { return ready; }

static char link_status[200] = "";
static bool link_failed;
static char link_env[YCC_ENV_ID] = "";

void ycc_views_link(const char *status, bool failed, const char *env) {
    yb_snprintf(link_status, sizeof link_status, "%s", status ? status : "");
    link_failed = failed;
    yb_snprintf(link_env, sizeof link_env, "%s", env ? env : "");
}

typedef yyjson_mut_doc doc;
typedef yyjson_mut_val val;

static bool runs_now(const cm_item *it) { return it->status == YA_TASK_RUNNING || it->status == YA_TASK_PENDING; }

/* the length of the well formed UTF-8 character at s (n bytes left), 0 when it is not one (a stray continuation, an
 * overlong form, a surrogate, past U+10FFFF, cut short) */
static size_t utf8_char(const unsigned char *s, size_t n) {
    unsigned c = s[0];
    if (c < 0x80) return 1;
    size_t len = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (!len || len > n) return 0;
    for (size_t i = 1; i < len; i++) if ((s[i] & 0xc0) != 0x80) return 0;
    if (c == 0xe0 && s[1] < 0xa0) return 0;   /* overlong */
    if (c == 0xed && s[1] > 0x9f) return 0;   /* a surrogate */
    if (c == 0xf0 && s[1] < 0x90) return 0;   /* overlong */
    if (c == 0xf4 && s[1] > 0x8f) return 0;   /* past U+10FFFF */
    return len;
}

/* What a core sends is a program's output as it came, which need not be UTF-8; a document must be (the apps' JSON
 * readers refuse it otherwise). A string with bytes that are not: a copy with each such byte as U+FFFD, else NULL */
static char *utf8_fixed(const char *s, size_t n, size_t *out_n) {
    size_t at = 0, k;
    while (at < n && (k = utf8_char((const unsigned char *)s + at, n - at))) at += k;
    if (at == n) return NULL;
    yb_buf b = { 0 };
    yb_buf_append(&b, s, at);
    while (at < n) {
        k = utf8_char((const unsigned char *)s + at, n - at);
        if (k) yb_buf_append(&b, s + at, k), at += k;
        else yb_buf_append(&b, "\xEF\xBF\xBD", 3), at++;
    }
    *out_n = b.len;
    return yb_buf_take(&b);
}

static void add_strn(doc *d, val *o, const char *k, const char *s, size_t n) {
    if (!s) { yyjson_mut_obj_add_null(d, o, k); return; }
    size_t fn = 0;
    char *fixed = utf8_fixed(s, n, &fn);
    if (fixed) { yyjson_mut_obj_add_strncpy(d, o, k, fixed, fn); free(fixed); }
    else yyjson_mut_obj_add_strncpy(d, o, k, s, n);
}

static void add_str(doc *d, val *o, const char *k, const char *s) { add_strn(d, o, k, s, s ? strlen(s) : 0); }

/* a string value (for an array), made UTF-8 as add_strn does */
static val *str_val(doc *d, const char *s, size_t n) {
    size_t fn = 0;
    char *fixed = utf8_fixed(s, n, &fn);
    val *v = fixed ? yyjson_mut_strncpy(d, fixed, fn) : yyjson_mut_strncpy(d, s, n);
    free(fixed);
    return v;
}

/* a JSON text the core sent, as a value (null when it is none or not JSON) */
static void add_json(doc *d, val *o, const char *k, const char *json) {
    yyjson_doc *in = json ? yyjson_read(json, strlen(json), 0) : NULL;
    val *v = in ? yyjson_val_mut_copy(d, yyjson_doc_get_root(in)) : NULL;
    yyjson_doc_free(in);
    yyjson_mut_obj_add_val(d, o, k, v ? v : yyjson_mut_null(d));
}

static const char *link_name(int s) {
    switch (s) {
    case YC_LINK_UP: return "up";
    case YC_LINK_CONNECTING: return "connecting";
    case YC_LINK_STUCK: return "stuck";
    case YC_LINK_DOWN: return "down";
    default: return "none";
    }
}

static struct { int path, net_ms, app_ms; bool platform; } Q = { 0, -1, -1, false };
void ycc_views_quality(int path, bool platform, int net_ms, int app_ms) { Q.path = path; Q.platform = platform; Q.net_ms = net_ms; Q.app_ms = app_ms; }

/* link: how the connection does, for a diagnostic line and the tests -- the path, the round trips, how long data asked
 * for took to come (res' histograms: first, with nothing shown meanwhile; refresh, the old copy shown), the caches */
static void view_link(doc *d, val *o) {
    yyjson_mut_obj_add_int(d, o, "path", Q.path);
    yyjson_mut_obj_add_bool(d, o, "platform", Q.platform);
    yyjson_mut_obj_add_int(d, o, "rtt_ms", Q.net_ms);
    yyjson_mut_obj_add_int(d, o, "ping_ms", Q.app_ms);
    ui_res_stats rs;
    ui_res_get_stats(&rs);
    const yb_hist *hs[2] = { &rs.first, &rs.refresh };
    static const char *const names[2] = { "first", "refresh" };
    for (int i = 0; i < 2; i++) {
        val *h = yyjson_mut_obj_add_obj(d, o, names[i]);
        yyjson_mut_obj_add_int(d, h, "n", hs[i]->count);
        yyjson_mut_obj_add_int(d, h, "p50_ms", (int64_t)yb_hist_ms(hs[i], 0.5));
        yyjson_mut_obj_add_int(d, h, "p90_ms", (int64_t)yb_hist_ms(hs[i], 0.9));
        yyjson_mut_obj_add_int(d, h, "max_ms", (int64_t)(hs[i]->max * 1000));
    }
    val *r = yyjson_mut_obj_add_obj(d, o, "res");
    yyjson_mut_obj_add_int(d, r, "keys", rs.keys);
    yyjson_mut_obj_add_int(d, r, "subscribed", rs.subscribed);
    yyjson_mut_obj_add_int(d, r, "cached_bytes", (int64_t)rs.cached_bytes);
    yyjson_mut_obj_add_int(d, r, "sames", (int64_t)rs.sames);
    ycc_vcache_stats vs;
    ycc_vcache_get_stats(&vs);
    val *v = yyjson_mut_obj_add_obj(d, o, "viewcache");
    yyjson_mut_obj_add_int(d, v, "files", (int64_t)vs.files);
    yyjson_mut_obj_add_int(d, v, "bytes", (int64_t)vs.bytes);
    yyjson_mut_obj_add_int(d, v, "hits", (int64_t)vs.hits);
    yyjson_mut_obj_add_int(d, v, "writes", (int64_t)vs.writes);
}

/* settings: what the core keeps changed from the defaults (its environment's: the translation's switch, its languages,
 * its agent and model), as it sent them */
static void view_settings(doc *d, val *o) {
    add_json(d, o, "settings", cmodel_app()->settings);
}

static void view_app(doc *d, val *o) {
    cm_app *a = cmodel_app();
    val *l = yyjson_mut_obj_add_obj(d, o, "link");
    yyjson_mut_obj_add_str(d, l, "state", link_env[0] ? link_name(a->link) : "none");
    add_str(d, l, "status", link_status);
    yyjson_mut_obj_add_bool(d, l, "failed", link_failed);
    add_str(d, l, "env", link_env);
    add_json(d, o, "host", a->hello);
    yyjson_mut_obj_add_bool(d, o, "notifier", a->notifier);
    val *ts = yyjson_mut_obj_add_arr(d, o, "toasts");
    for (int i = 0; i < a->ntoasts; i++) {
        val *t = yyjson_mut_arr_add_obj(d, ts);
        yyjson_mut_obj_add_int(d, t, "id", a->toasts[i].id);
        yyjson_mut_obj_add_int(d, t, "tone", a->toasts[i].tone);
        add_str(d, t, "text", a->toasts[i].text);
    }
    val *sv = yyjson_mut_obj_add_arr(d, o, "saved");   /* the files saved lately: {root, path, ok, why, n} */
    for (int i = 0; i < a->nsaved; i++) {
        val *t = yyjson_mut_arr_add_obj(d, sv);
        yyjson_mut_obj_add_int(d, t, "root", a->saved[i].root);
        add_str(d, t, "path", a->saved[i].path);
        yyjson_mut_obj_add_bool(d, t, "ok", a->saved[i].ok);
        add_str(d, t, "why", a->saved[i].why);
        yyjson_mut_obj_add_uint(d, t, "n", a->saved[i].n);
    }
    val *at = yyjson_mut_obj_add_arr(d, o, "attached");
    for (int i = 0; i < a->nattached; i++) {
        val *t = yyjson_mut_arr_add_obj(d, at);
        yyjson_mut_obj_add_int(d, t, "seq", a->attached[i].seq);
        add_str(d, t, "path", a->attached[i].path);
        add_str(d, t, "why", a->attached[i].why);
    }
}

static void view_envs(doc *d, val *o) {
    val *arr = yyjson_mut_obj_add_arr(d, o, "envs");
    for (int i = 0; i < ycc_store_count(); i++) {
        const ycc_env *e = ycc_store_at(i);
        val *x = yyjson_mut_arr_add_obj(d, arr);
        add_str(d, x, "id", e->id);
        add_str(d, x, "name", e->name);
        char host[256], pid[17], addr[300] = "";
        int port;
        uint8_t psk[32];
        unsigned long long number;
        const char *kind = "unknown";
        if (yc_route_direct(e->route, host, sizeof host, &port, psk)) { kind = "direct"; yb_snprintf(addr, sizeof addr, "%s:%d", host, port); }   /* (never the key) */
        else if (yc_route_npf(e->route, pid, &number)) { kind = "platform"; yb_snprintf(addr, sizeof addr, "%llu", number); }
        memset(psk, 0, sizeof psk);
        yyjson_mut_obj_add_str(d, x, "kind", kind);
        add_str(d, x, "addr", addr);
        add_str(d, x, "platform", e->platform);
        yyjson_mut_obj_add_bool(d, x, "known", *e->machine != 0);
        yyjson_mut_obj_add_int(d, x, "last_at", e->last_at);
    }
    val *ps = yyjson_mut_obj_add_arr(d, o, "platforms");
    for (int i = 0; i < ycc_store_platform_count(); i++) {
        const ycc_platform_entry *p = ycc_store_platform_at(i);
        val *x = yyjson_mut_arr_add_obj(d, ps);
        add_str(d, x, "id", p->id);
        add_str(d, x, "name", p->name);
    }
    add_str(d, o, "current", ycc_store_current());
}

static int by_order(const void *a, const void *b) {
    const cm_project *x = *(const cm_project *const *)a, *y = *(const cm_project *const *)b;
    return x->order != y->order ? (x->order < y->order ? -1 : 1) : (x->id < y->id ? -1 : x->id > y->id);
}

static void view_projects(doc *d, val *o) {
    int n = cmodel_project_count();
    ready = n > 0;
    const cm_project **ps = malloc((size_t)(n ? n : 1) * sizeof *ps);
    if (!ps) abort();
    for (int i = 0; i < n; i++) ps[i] = cmodel_project_at(i);
    yb_qsort(ps, (size_t)n, sizeof *ps, by_order);
    val *arr = yyjson_mut_obj_add_arr(d, o, "projects");
    for (int i = 0; i < n; i++) {
        const cm_project *p = ps[i];
        val *x = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, x, "id", p->id);
        yyjson_mut_obj_add_int(d, x, "root", p->root);   /* (its folder's: a draft's "@" files) */
        add_str(d, x, "name", p->name);
        add_str(d, x, "path", p->path);
        add_str(d, x, "tile", p->tile);
        yyjson_mut_obj_add_int(d, x, "running", p->running);
        yyjson_mut_obj_add_int(d, x, "waiting", p->waiting);
        yyjson_mut_obj_add_int(d, x, "review", p->review);
        yyjson_mut_obj_add_int(d, x, "errors", p->errors);
        yyjson_mut_obj_add_bool(d, x, "group", p->group);
        if (!p->group) continue;
        val *ms = yyjson_mut_obj_add_arr(d, x, "members");   /* a project group's, in its order; root 0: off the list */
        for (int k = 0; k < p->nmembers; k++) {
            const cm_project *of = NULL;
            for (int j = 0; j < n && !of; j++) if (ps[j]->id == p->members[k].id) of = ps[j];
            val *m = yyjson_mut_arr_add_obj(d, ms);
            yyjson_mut_obj_add_int(d, m, "id", p->members[k].id);
            yyjson_mut_obj_add_int(d, m, "root", of ? of->root : 0);
            add_str(d, m, "name", of ? of->name : p->members[k].name);
        }
    }
    free(ps);
}

static const char *status_name(int s) {
    switch (s) {
    case TH_STARTING: return "starting";
    case TH_RUNNING: return "running";
    case TH_ERROR: return "error";
    default: return "idle";
    }
}

/* field k (0 based) of a tab-separated line of n bytes; NULL past its fields (*len its bytes) */
static const char *tab_field(const char *l, size_t n, int k, size_t *len) {
    size_t at = 0;
    for (int i = 0; i < k; i++) {
        const char *tab = memchr(l + at, '\t', n - at);
        if (!tab) return NULL;
        at = (size_t)(tab - l) + 1;
    }
    const char *tab = memchr(l + at, '\t', n - at);
    *len = tab ? (size_t)(tab - l) - at : n - at;
    return l + at;
}

static long long tab_num(const char *l, size_t n, int k) {
    size_t len = 0;
    const char *f = tab_field(l, n, k, &len);
    char buf[24];
    if (!f || !len || len >= sizeof buf) return 0;
    memcpy(buf, f, len);
    buf[len] = 0;
    return strtoll(buf, NULL, 10);
}

/* what of a thread works in the background now (its summary's blob): background tasks running, sub-agents running */
static void bg_counts(const cm_thread *t, int *tasks, int *subs) {
    *tasks = *subs = 0;
    const char *s = t->bg;
    size_t total = s ? strlen(s) : 0;
    for (size_t at = 0; at < total;) {
        const char *l = s + at, *nl = memchr(l, '\n', total - at);
        size_t n = nl ? (size_t)(nl - l) : total - at;
        at += n + 1;
        if (!n || l[0] == '!') continue;
        if (l[0] == '@') *subs += tab_num(l, n, 3) == 0;   /* (ended 0: running) */
        else (*tasks)++;
    }
}

/* ---- ycode's own tools (plan 25 OT12): a request to call one ---- */

/* what an agent or a mode is called: from the JSON lists as the core sent them; out: room for the name. NULL: not in it */
static const char *agent_known(void *u, const char *id) {
    static char out[160];
    (void)u;
    const char *json = cmodel_app()->agents, *name = NULL;
    yyjson_doc *in = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(in), *arr = yyjson_is_arr(root) ? root : yyjson_obj_get(root, "agents"), *a;
    size_t i, n;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, a) if (yyjson_equals_str(yyjson_obj_get(a, "id"), id)) { name = yyjson_get_str(yyjson_obj_get(a, "name")); break; }
    if (name) yb_snprintf(out, sizeof out, "%s", name);
    yyjson_doc_free(in);
    return name ? out : NULL;
}
static const char *mode_known(void *u, const char *id) {
    static char out[160];
    const cm_thread *t = u;
    const char *name = NULL;
    yyjson_doc *in = t->configs ? yyjson_read(t->configs, strlen(t->configs), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(in), *c, *o;
    size_t i, n, k, m;
    if (yyjson_is_arr(root)) yyjson_arr_foreach(root, i, n, c) {
        yyjson_val *opts = yyjson_equals_str(yyjson_obj_get(c, "category"), "mode") ? yyjson_obj_get(c, "options") : NULL;
        if (yyjson_is_arr(opts)) yyjson_arr_foreach(opts, k, m, o) if (yyjson_equals_str(yyjson_obj_get(o, "value"), id)) name = yyjson_get_str(yyjson_obj_get(o, "name"));
    }
    if (name) yb_snprintf(out, sizeof out, "%s", name);
    yyjson_doc_free(in);
    return name ? out : NULL;
}
static const char *project_known(void *u, int64_t id) {
    (void)u;
    for (int i = 0; i < cmodel_project_count(); i++) if (cmodel_project_at(i)->id == id) return cmodel_project_at(i)->name;
    return NULL;
}
static const char *title_known(void *u, int64_t id) {
    (void)u;
    const cm_thread *x = cmodel_thread(id);
    return x && x->title && *x->title ? x->title : NULL;
}

/* "own": what is asked in short (kind, tool: a text id and its $name; about: a conversation's title or what it is to do), and
 * a row for every argument (label, else key: the agent's own name for it; text: the value is that text with value as its
 * $<var>). cut: the arguments are not here whole, "detail" is their start. Not one of ycode's tools: null */
static void add_own_ask(doc *d, val *a, const cm_thread *t) {
    yyjson_doc *in = NULL;
    const char *text = t->ask_detail ? t->ask_detail : "";
    yc_own_asked q = yc_own_ask_read(t->ask_title, text, strlen(text), &in);
    if (!q.tool) { yyjson_mut_obj_add_null(d, a, "own"); return; }
    for (int i = t->nitems - 1; i >= 0 && !q.args; i--) {   /* the request's item has it whole; an agent that says no arguments: its call's row */
        const cm_item *it = &t->items[i];
        if (!it->loaded) continue;
        bool whole = q.cut && it->seq == t->ask_seq && it->text.p, call = !q.cut && it->own == q.tool && it->input && runs_now(it);
        if (!whole && !call) continue;
        yyjson_doc_free(in);
        q = whole ? yc_own_ask_read(t->ask_title, it->text.p, it->text.len, &in) : yc_own_ask_read(t->ask_title, it->input, strlen(it->input), &in);
        break;
    }
    yc_own_ask_short s;
    yc_own_ask_short_of(&q, &s);
    val *x = yyjson_mut_obj_add_obj(d, a, "own");
    add_str(d, x, "kind", s.kind);
    add_str(d, x, "tool", s.tool);
    yyjson_mut_obj_add_int(d, x, "thread", s.thread);
    const char *title = s.thread ? title_known(NULL, s.thread) : NULL;
    add_str(d, x, "about", title ? title : s.what);
    yyjson_mut_obj_add_bool(d, x, "cut", q.cut);
    static yc_own_ask_rows b;
    yc_own_ask_know k = { (void *)t, title_known, NULL, agent_known, mode_known, t->agent, NULL, t->branch && *t->branch ? t->branch : NULL, NULL, false, project_known };
    yc_own_ask_rows_of(&q, &k, &b);
    val *arr = yyjson_mut_obj_add_arr(d, x, "rows");
    for (int i = 0; i < b.n; i++) {
        const yc_own_ask_row *r = &b.r[i];
        val *y = yyjson_mut_arr_add_obj(d, arr);
        if (r->label) add_str(d, y, "label", r->label);
        else add_str(d, y, "key", r->key);
        if (r->text) add_str(d, y, "text", r->text);
        if (r->var) add_str(d, y, "var", r->var);
        add_str(d, y, "value", b.pool.p + r->at);
        if (r->block) yyjson_mut_obj_add_bool(d, y, "block", true);
        if (r->thread) yyjson_mut_obj_add_int(d, y, "thread", r->thread);
    }
    yyjson_doc_free(in);
}

static void thread_fields(doc *d, val *x, const cm_thread *t) {
    yyjson_mut_obj_add_int(d, x, "id", t->id);
    yyjson_mut_obj_add_int(d, x, "project", t->project);
    yyjson_mut_obj_add_int(d, x, "by", t->by);   /* (the thread whose agent started it, 0 the person: a draft's own thread is told from these) */
    add_str(d, x, "title", t->title);
    add_str(d, x, "agent", t->agent);
    yyjson_mut_obj_add_str(d, x, "status", status_name(t->status));
    add_str(d, x, "error", t->error);
    add_str(d, x, "branch", t->branch);
    yyjson_mut_obj_add_bool(d, x, "worktree", t->worktree && *t->worktree);
    yyjson_mut_obj_add_int(d, x, "root", t->root);
    add_str(d, x, "worktree_name", t->worktree && *t->worktree ? yb_basename(t->worktree) : NULL);
    yyjson_mut_obj_add_int(d, x, "updated", t->saved);
    yyjson_mut_obj_add_int(d, x, "pending", t->pending);
    yyjson_mut_obj_add_int(d, x, "items", t->item_count);
    yyjson_mut_obj_add_int(d, x, "turns", t->turns);
    yyjson_mut_obj_add_uint(d, x, "started_ms", t->started_ms);
    yyjson_mut_obj_add_bool(d, x, "unseen", t->unseen);
    if (t->review.turn > 0) {   /* the turn waiting for review: looked at, it is accepted (the window's rule) */
        val *r = yyjson_mut_obj_add_obj(d, x, "review");
        yyjson_mut_obj_add_int(d, r, "turn", t->review.turn);
        yyjson_mut_obj_add_int(d, r, "files", t->review.files);
        yyjson_mut_obj_add_int(d, r, "add", t->review.added);
        yyjson_mut_obj_add_int(d, r, "del", t->review.removed);
    } else yyjson_mut_obj_add_null(d, x, "review");
    yyjson_mut_obj_add_bool(d, x, "auto_approve", t->auto_approve);
    yyjson_mut_obj_add_bool(d, x, "pinned", t->pinned);
    int bgt = 0, bgs = 0;
    bg_counts(t, &bgt, &bgs);
    yyjson_mut_obj_add_int(d, x, "bg_tasks", bgt);   /* running in the background (the window counts them as running) */
    yyjson_mut_obj_add_int(d, x, "bg_agents", bgs);
    yyjson_mut_obj_add_bool(d, x, "archived", t->archived);
    yyjson_mut_obj_add_int(d, x, "snooze_until", t->snooze_until);
    if (t->ask_seq > 0) {
        val *a = yyjson_mut_obj_add_obj(d, x, "ask");
        yyjson_mut_obj_add_int(d, a, "seq", t->ask_seq);
        add_str(d, a, "title", t->ask_title);
        add_json(d, a, "options", t->ask_options);
        char *srv = yc_srvask_text(t->ask_detail);   /* plan 22: a server's command, in words */
        add_str(d, a, "detail", srv ? srv : t->ask_detail);
        free(srv);
        add_own_ask(d, a, t);
        /* a request that asks questions (proto/msg.h YC_QUESTIONS_KEY): the form, parsed, for the app's question card */
        yyjson_doc *qd = t->ask_detail && !strncmp(t->ask_detail, "{\"" YC_QUESTIONS_KEY "\"", strlen(YC_QUESTIONS_KEY) + 3)
                       ? yyjson_read(t->ask_detail, strlen(t->ask_detail), 0) : NULL;
        yyjson_val *qs = yyjson_obj_get(yyjson_doc_get_root(qd), YC_QUESTIONS_KEY);
        if (yyjson_is_arr(qs)) yyjson_mut_obj_add_val(d, a, "questions", yyjson_val_mut_copy(d, qs));
        yyjson_doc_free(qd);
    } else yyjson_mut_obj_add_null(d, x, "ask");
}

static int by_updated(const void *a, const void *b) {
    const cm_thread *x = *(const cm_thread *const *)a, *y = *(const cm_thread *const *)b;
    return x->saved != y->saved ? (x->saved > y->saved ? -1 : 1) : (x->id > y->id ? -1 : x->id < y->id);
}

static void view_threads(doc *d, val *o, long long project) {
    ready = cmodel_project_count() > 0;
    int n = cmodel_thread_count(), k = 0;
    const cm_thread **ts = malloc((size_t)(n ? n : 1) * sizeof *ts);
    if (!ts) abort();
    for (int i = 0; i < n; i++) {
        const cm_thread *t = cmodel_thread_at(i);
        if (t->project == project && !t->parent) ts[k++] = t;
    }
    yb_qsort(ts, (size_t)k, sizeof *ts, by_updated);
    yyjson_mut_obj_add_int(d, o, "project", project);
    val *arr = yyjson_mut_obj_add_arr(d, o, "threads");
    int shown = k < YCC_THREADS_LISTED ? k : YCC_THREADS_LISTED;
    for (int i = 0; i < shown; i++) thread_fields(d, yyjson_mut_arr_add_obj(d, arr), ts[i]);
    yyjson_mut_obj_add_int(d, o, "more", k - shown);
    free(ts);
}

static const char *project_name(int64_t id) {
    for (int i = 0; i < cmodel_project_count(); i++) if (cmodel_project_at(i)->id == id) return cmodel_project_at(i)->name;
    return NULL;
}

/* a case-blind "holds it" over UTF-8 (ASCII folded; the rest as it is) */
static bool holds(const char *s, const char *q, size_t qn) {
    if (!s || !qn) return !qn;
    for (size_t n = strlen(s), i = 0; i + qn <= n; i++) {
        size_t k = 0;
        while (k < qn && tolower((unsigned char)s[i + k]) == tolower((unsigned char)q[k])) k++;
        if (k == qn) return true;
    }
    return false;
}

/* find:<query>: every project's threads (the archived and put off too, as the window's list search) whose title or project
 * name holds the words, each word somewhere; the newest first, at most YCC_FOUND_LISTED. Sub-agents' own not */
static void view_find(doc *d, val *o, const char *query) {
    ready = cmodel_project_count() > 0;
    add_str(d, o, "query", query);
    char q[256];
    yb_snprintf(q, sizeof q, "%s", query ? query : "");
    const char *words[16];
    size_t lens[16];
    int nw = 0;
    for (char *p = q; *p && nw < 16;) {
        while (*p == ' ') p++;
        if (!*p) break;
        words[nw] = p;
        while (*p && *p != ' ') p++;
        lens[nw] = (size_t)(p - words[nw]);
        nw++;
    }
    int n = cmodel_thread_count(), k = 0;
    const cm_thread **ts = malloc((size_t)(n ? n : 1) * sizeof *ts);
    if (!ts) abort();
    for (int i = 0; i < n && nw; i++) {
        const cm_thread *t = cmodel_thread_at(i);
        if (t->parent) continue;
        const char *pn = project_name(t->project);
        bool all = true;
        for (int w = 0; w < nw && all; w++) all = holds(t->title, words[w], lens[w]) || holds(pn, words[w], lens[w]);
        if (all) ts[k++] = t;
    }
    yb_qsort(ts, (size_t)k, sizeof *ts, by_updated);
    val *arr = yyjson_mut_obj_add_arr(d, o, "threads");
    int shown = k < YCC_FOUND_LISTED ? k : YCC_FOUND_LISTED;
    for (int i = 0; i < shown; i++) {
        val *x = yyjson_mut_arr_add_obj(d, arr);
        thread_fields(d, x, ts[i]);
        add_str(d, x, "project_name", project_name(ts[i]->project));
    }
    yyjson_mut_obj_add_int(d, o, "more", k - shown);
    free(ts);
}

/* archived, or put off till later (the core clears snooze_until when the time comes): out of the projects' groups */
static bool put_away(const cm_thread *t) { return t->archived || t->snooze_until > 0; }

/* marked:archived / marked:later, the window's two groups at the list's bottom: every project's, newest first, at most
 * YCC_THREADS_LISTED ("more": how many past that) */
static void view_marked(doc *d, val *o, bool archived) {
    ready = cmodel_project_count() > 0;
    int n = cmodel_thread_count(), k = 0;
    const cm_thread **ts = malloc((size_t)(n ? n : 1) * sizeof *ts);
    if (!ts) abort();
    for (int i = 0; i < n; i++) {
        const cm_thread *t = cmodel_thread_at(i);
        if (!t->parent && (archived ? t->archived : !t->archived && t->snooze_until > 0)) ts[k++] = t;
    }
    yb_qsort(ts, (size_t)k, sizeof *ts, by_updated);
    val *arr = yyjson_mut_obj_add_arr(d, o, "threads");
    int shown = k < YCC_THREADS_LISTED ? k : YCC_THREADS_LISTED;
    for (int i = 0; i < shown; i++) {
        val *x = yyjson_mut_arr_add_obj(d, arr);
        thread_fields(d, x, ts[i]);
        add_str(d, x, "project_name", project_name(ts[i]->project));
    }
    yyjson_mut_obj_add_int(d, o, "more", k - shown);
    free(ts);
}

/* the "/" commands as the window lists them (composer.c slash_collect): [{name, description, hint, group}] by group
 * ("builtin", "project", "user", "skill", "plugin", "other"), the session's own list when it has one, else its agent's
 * last; ycode's own (model, rename ...) are the app's, not in it. "live": the session's */
static void view_slash(doc *d, val *o, const char *key, const char *agent, const ui_res *r) {
    long long id = strtoll(key + 6, NULL, 10);
    const cm_thread *t = id > 0 ? cmodel_thread(id) : NULL;
    bool live = t && t->cmds;
    yyjson_mut_obj_add_int(d, o, "thread", id);
    add_str(d, o, "agent", agent);
    yyjson_mut_obj_add_bool(d, o, "live", live);
    if (live) ready = true;
    add_json(d, o, "commands", live ? t->cmds : r ? r->blob : NULL);
}

static bool waits(const cm_thread *t) { return t->pending > 0 || t->ask_seq > 0; }
static bool runs(const cm_thread *t) {   /* (the window's row_running: its turn, or its background tasks and sub-agents) */
    if (t->status == TH_RUNNING || t->status == TH_STARTING) return true;
    int a = 0, b = 0;
    bg_counts(t, &a, &b);
    return a + b > 0;
}

/* inbox, the home page: the four groups a person acts on, as the Dock's -- waiting for them (a request), stopped on an
 * error, running, done and not looked at yet (to review) -- each counted whole and listed YCC_INBOX_GROUP at most, newest
 * first; then every project that has threads, in the projects' order, with how many it has and its YCC_INBOX_RECENT
 * newest (pinned first; the archived not), the rest opened from there (threads:<project>). Sub-agents' own are not in it */
typedef struct { const cm_project *p; int count, shown; val *recent; } inbox_project;

static int by_project_id(const void *a, const void *b) {
    const inbox_project *x = a, *y = b;
    return x->p->id < y->p->id ? -1 : x->p->id > y->p->id;
}

static int by_pinned_updated(const void *a, const void *b) {
    const cm_thread *x = *(const cm_thread *const *)a, *y = *(const cm_thread *const *)b;
    if (x->pinned != y->pinned) return x->pinned ? -1 : 1;
    return by_updated(a, b);
}

static void view_inbox(doc *d, val *o) {
    ready = cmodel_project_count() > 0;
    int n = cmodel_thread_count(), k = 0, np = cmodel_project_count();
    const cm_thread **ts = malloc((size_t)(n ? n : 1) * sizeof *ts);
    inbox_project *ps = malloc((size_t)(np ? np : 1) * sizeof *ps);
    if (!ts || !ps) abort();
    for (int i = 0; i < n; i++) {
        const cm_thread *t = cmodel_thread_at(i);
        if (!t->parent) ts[k++] = t;
    }
    for (int i = 0; i < np; i++) ps[i] = (inbox_project){ cmodel_project_at(i), 0, 0, NULL };
    yb_qsort(ps, (size_t)np, sizeof *ps, by_project_id);
    static const char *const names[4] = { "waiting", "error", "running", "review" };
    val *g[4];
    int count[4] = { 0 }, listed[4] = { 0 };
    yb_qsort(ts, (size_t)k, sizeof *ts, by_updated);
    for (int j = 0; j < 4; j++) g[j] = yyjson_mut_obj_add_arr(d, o, names[j]);
    for (int i = 0; i < k; i++) {
        const cm_thread *t = ts[i];
        int w = waits(t) ? 0 : t->status == TH_ERROR ? 1 : runs(t) ? 2 : t->unseen && !put_away(t) ? 3 : -1;
        if (w < 0) continue;
        count[w]++;
        if (listed[w] == YCC_INBOX_GROUP) continue;
        listed[w]++;
        val *x = yyjson_mut_arr_add_obj(d, g[w]);
        thread_fields(d, x, t);
        add_str(d, x, "project_name", project_name(t->project));
    }
    static const char *const counts[4] = { "count_waiting", "count_error", "count_running", "count_review" };
    for (int j = 0; j < 4; j++) yyjson_mut_obj_add_int(d, o, counts[j], count[j]);
    /* the projects' groups: the newest of each (pinned first) */
    yb_qsort(ts, (size_t)k, sizeof *ts, by_pinned_updated);
    int threads = 0, archived = 0, later = 0;
    for (int i = 0; i < k; i++) {
        const cm_thread *t = ts[i];
        if (t->archived) archived++;
        else if (t->snooze_until > 0) later++;
        if (put_away(t)) continue;
        cm_project key = { .id = t->project };
        inbox_project probe = { &key, 0, 0, NULL };
        inbox_project *ip = np ? bsearch(&probe, ps, (size_t)np, sizeof *ps, by_project_id) : NULL;
        if (!ip) continue;
        threads++;
        ip->count++;
        if (ip->shown == YCC_INBOX_RECENT) continue;
        if (!ip->recent) ip->recent = yyjson_mut_arr(d);
        ip->shown++;
        thread_fields(d, yyjson_mut_arr_add_obj(d, ip->recent), t);
    }
    const cm_project **order = malloc((size_t)(np ? np : 1) * sizeof *order);
    if (!order) abort();
    for (int i = 0; i < np; i++) order[i] = ps[i].p;
    yb_qsort(order, (size_t)np, sizeof *order, by_order);
    val *arr = yyjson_mut_obj_add_arr(d, o, "projects");
    for (int i = 0; i < np; i++) {
        inbox_project probe = { order[i], 0, 0, NULL };
        inbox_project *ip = bsearch(&probe, ps, (size_t)np, sizeof *ps, by_project_id);
        if (!ip || !ip->count) continue;
        val *x = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, x, "id", ip->p->id);
        add_str(d, x, "name", ip->p->name);
        add_str(d, x, "path", ip->p->path);
        yyjson_mut_obj_add_int(d, x, "count", ip->count);
        yyjson_mut_obj_add_int(d, x, "running", ip->p->running);
        yyjson_mut_obj_add_int(d, x, "waiting", ip->p->waiting);
        yyjson_mut_obj_add_int(d, x, "review", ip->p->review);
        yyjson_mut_obj_add_int(d, x, "errors", ip->p->errors);
        yyjson_mut_obj_add_val(d, x, "threads", ip->recent ? ip->recent : yyjson_mut_arr(d));
    }
    yyjson_mut_obj_add_int(d, o, "count_projects", np);
    yyjson_mut_obj_add_int(d, o, "count_threads", threads);
    yyjson_mut_obj_add_int(d, o, "count_archived", archived);   /* (their lists: marked:archived, marked:later) */
    yyjson_mut_obj_add_int(d, o, "count_later", later);
    free(order);
    free(ps);
    free(ts);
}

/* bots: what the bots' owner is waited for beside their conversations' requests (those are in the inbox's "waiting"): the
 * questions and proposals first, then the automations stopped by failures, then skills it wants to keep, then lines for their memory; each with what an app needs to
 * show and answer it (commands bot_answer, automation_on, bot_memory). RK_BOT_HOME of the bots EV_BOT says have some */
#define BOT_CARDS 60   /* listed at most, "count" the whole */

static bool bot_waits(const cm_bot *b) { return b->shown && b->asks + b->stopped + b->memory > 0; }

static uint64_t use_bots(void) {
    uint64_t sig = 1;
    for (int i = 0; i < cmodel_bot_count(); i++) {
        const cm_bot *b = cmodel_bot_at(i);
        if (!bot_waits(b)) continue;
        const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_HOME, b->id, 0, NULL }, YC_PRIO_VISIBLE);
        sig = (sig ^ (uint64_t)b->id) * 1099511628211ull;
        sig = (sig ^ (r->ver << 2 | (uint64_t)r->state)) * 1099511628211ull;
    }
    return sig;
}

/* a field of the resource's JSON (the core's, but over a network): NULL not a string */
static void copy_str(doc *d, val *x, const char *as, yyjson_val *from, const char *key) {
    yyjson_val *v = yyjson_obj_get(from, key);
    if (yyjson_is_str(v) && yyjson_get_len(v)) add_strn(d, x, as, yyjson_get_str(v), yyjson_get_len(v));
}

static void add_when(doc *d, val *x, yyjson_val *a) {   /* its time: {watch: true} a command kept running, {hook: true} a request to its address, {at} once, {day, h, m}, {day, every, h, h2}, or its cron as it is */
    int64_t at = yyjson_get_sint(yyjson_obj_get(a, "at"));
    if (yyjson_get_len(yyjson_obj_get(a, "watch"))) { yyjson_mut_obj_add_bool(d, yyjson_mut_obj_add_obj(d, x, "when"), "watch", true); return; }
    if (yyjson_get_bool(yyjson_obj_get(a, "hook"))) { yyjson_mut_obj_add_bool(d, yyjson_mut_obj_add_obj(d, x, "when"), "hook", true); return; }
    const char *cron = yyjson_get_str(yyjson_obj_get(a, "schedule"));
    if (!at && !(cron && *cron)) return;
    val *w = yyjson_mut_obj_add_obj(d, x, "when");
    if (at) { yyjson_mut_obj_add_sint(d, w, "at", at); return; }
    yc_cron_say s = yc_cron_words(cron);
    if (s.how == YC_SAY_RAW || s.day == YC_SAY_DAYS) {   /* (several days: the apps have no words for them yet) */ add_str(d, w, "cron", cron); return; }
    yyjson_mut_obj_add_int(d, w, "day", s.day);
    if (s.h >= 0) yyjson_mut_obj_add_int(d, w, "h", s.h);
    if (s.how == YC_SAY_AT) yyjson_mut_obj_add_int(d, w, "m", s.m);
    else {
        yyjson_mut_obj_add_int(d, w, "every", s.every);
        if (s.h >= 0) yyjson_mut_obj_add_int(d, w, "h2", s.h2);
    }
}

static val *bot_card(doc *d, val *arr, const cm_bot *b, const char *kind, yyjson_val *of) {
    val *x = yyjson_mut_arr_add_obj(d, arr);
    yyjson_mut_obj_add_sint(d, x, "bot", b->id);
    add_str(d, x, "name", b->name);
    yyjson_mut_obj_add_str(d, x, "kind", kind);
    yyjson_mut_obj_add_sint(d, x, "id", yyjson_get_sint(yyjson_obj_get(of, "id")));
    return x;
}

static void view_bots(doc *d, val *o) {
    val *arr = yyjson_mut_obj_add_arr(d, o, "waiting");
    int count = 0, listed = 0;
    yyjson_doc *docs[YCC_BOTS] = { 0 };
    for (int i = 0; i < cmodel_bot_count(); i++) {
        const cm_bot *b = cmodel_bot_at(i);
        if (!bot_waits(b)) continue;
        count += b->asks + b->stopped + b->memory;
        const ui_res *r = ui_res_peek((yc_rkey){ RK_BOT_HOME, b->id, 0, NULL });
        if (r && r->blob) docs[i] = yyjson_read(r->blob, r->n, 0);
        else if (!r || r->state != RS_ERROR) ready = false;
    }
    static const char *const lists[4] = { "asks", "automations", "skills", "memory" };
    for (int pass = 0; pass < 4; pass++) for (int i = 0; i < cmodel_bot_count(); i++) {
        const cm_bot *b = cmodel_bot_at(i);
        yyjson_val *l = yyjson_obj_get(yyjson_doc_get_root(docs[i]), lists[pass]), *q;
        size_t k, n;
        if (yyjson_is_arr(l)) yyjson_arr_foreach(l, k, n, q) {
            if (listed == BOT_CARDS) break;
            if (pass == 0) {
                if (yyjson_get_int(yyjson_obj_get(q, "state")) != YC_ASKED_OPEN) continue;
                bool question = yyjson_get_int(yyjson_obj_get(q, "kind")) == YC_ASK_QUESTION;
                yyjson_val *p = yyjson_obj_get(q, "payload"), *f = yyjson_obj_get(p, "fields");
                const char *op = yyjson_get_str(yyjson_obj_get(p, "op"));
                val *x = bot_card(d, arr, b, question ? "question" : yyjson_get_int(yyjson_obj_get(q, "kind")) == YC_ASK_PURPOSE ? "purpose" : op && !strcmp(op, "delete") ? "delete" : op && !strcmp(op, "update") ? "change" : "new", q);
                copy_str(d, x, "title", q, "question");
                yyjson_mut_obj_add_sint(d, x, "thread", yyjson_get_sint(yyjson_obj_get(q, "thread")));
                yyjson_mut_obj_add_sint(d, x, "at", yyjson_get_sint(yyjson_obj_get(q, "created")));
                if (question) {
                    copy_str(d, x, "detail", q, "detail");
                    val *opts = yyjson_mut_obj_add_arr(d, x, "options");
                    yyjson_val *ol = yyjson_obj_get(q, "options"), *one;
                    size_t oi, on;
                    if (yyjson_is_arr(ol)) yyjson_arr_foreach(ol, oi, on, one)
                        yyjson_mut_arr_add_val(opts, str_val(d, yyjson_is_str(one) ? yyjson_get_str(one) : "", yyjson_is_str(one) ? yyjson_get_len(one) : 0));
                } else {
                    copy_str(d, x, "detail", f ? f : q, f ? "prompt" : "detail");
                    copy_str(d, x, "check", f, yyjson_get_len(yyjson_obj_get(f, "watch")) ? "watch" : "precheck");
                    if (yyjson_get_int(yyjson_obj_get(f, "check_when")) == 1) yyjson_mut_obj_add_bool(d, x, "changed", true);
                    if (yyjson_is_bool(yyjson_obj_get(f, "enabled"))) yyjson_mut_obj_add_bool(d, x, "on", yyjson_get_bool(yyjson_obj_get(f, "enabled")));
                    add_when(d, x, f);
                }
            } else if (pass == 1) {
                if (yyjson_get_bool(yyjson_obj_get(q, "enabled")) || yyjson_get_int(yyjson_obj_get(q, "fails")) < YC_AUTO_FAILS) continue;
                val *x = bot_card(d, arr, b, "stopped", q);
                copy_str(d, x, "title", q, "name");
                copy_str(d, x, "detail", q, "last_note");
                if (yyjson_get_len(yyjson_obj_get(q, "watch"))) yyjson_mut_obj_add_bool(d, x, "watch", true);
                yyjson_mut_obj_add_sint(d, x, "at", yyjson_get_sint(yyjson_obj_get(q, "last_at")));
            } else if (pass == 2) {   /* a skill it wrote in a turn not its owner's: refused here (bot_skill_refuse); read whole, and agreed to, at the computer */
                int64_t at = yyjson_get_sint(yyjson_obj_get(q, "at"));
                val *x = bot_card(d, arr, b, "skill", q);
                yyjson_mut_obj_put(x, yyjson_mut_str(d, "id"), yyjson_mut_sint(d, (at & 0xffffffffffll) * 64 + (int64_t)(k & 63)));   /* (it has none: a name) */
                copy_str(d, x, "title", q, "name");
                copy_str(d, x, "detail", q, "desc");
                copy_str(d, x, "from", q, "from");
                yyjson_mut_obj_add_bool(d, x, "changed", yyjson_get_bool(yyjson_obj_get(q, "change")));
                yyjson_mut_obj_add_sint(d, x, "at", at);
            } else {
                val *x = bot_card(d, arr, b, "memory", q);
                bool text = yyjson_get_len(yyjson_obj_get(q, "text")) > 0;
                copy_str(d, x, "title", q, text ? "text" : "line");
                copy_str(d, x, "from", q, "label");
                yyjson_mut_obj_add_sint(d, x, "at", yyjson_get_sint(yyjson_obj_get(q, "at")));
            }
            listed++;
        }
    }
    for (int i = 0; i < cmodel_bot_count(); i++) yyjson_doc_free(docs[i]);
    yyjson_mut_obj_add_int(d, o, "count", count);
}

static void add_field(doc *d, val *x, const char *name, const char *l, size_t n, int k) {
    size_t len = 0;
    const char *f = tab_field(l, n, k, &len);
    add_strn(d, x, name, f ? f : "", f ? len : 0);
}

/* the summary's blob (msg.h EV_SUMMARY) as lists: the background tasks running, those just ended, the sub-agents of the
 * current turn (with their own conversation's thread when the core made one), the errands still out among them */
static void add_activity(doc *d, val *o, const cm_thread *t) {
    val *bg = yyjson_mut_obj_add_arr(d, o, "background"), *ended = yyjson_mut_obj_add_arr(d, o, "background_ended"),
        *subs = yyjson_mut_obj_add_arr(d, o, "subagents");
    const char *s = t->bg;
    size_t total = s ? strlen(s) : 0;
    for (size_t at = 0; at < total;) {
        const char *l = s + at, *nl = memchr(l, '\n', total - at);
        size_t n = nl ? (size_t)(nl - l) : total - at;
        at += n + 1;
        if (!n) continue;
        if (l[0] == '@') {   /* "@seq \t status \t started \t ended \t steps \t tokens \t what \t step" */
            val *x = yyjson_mut_arr_add_obj(d, subs);
            int seq = (int)tab_num(l + 1, n - 1, 0);
            yyjson_mut_obj_add_int(d, x, "seq", seq);
            yyjson_mut_obj_add_int(d, x, "status", tab_num(l, n, 1));
            yyjson_mut_obj_add_int(d, x, "started_ms", tab_num(l, n, 2));
            yyjson_mut_obj_add_int(d, x, "ended_ms", tab_num(l, n, 3));
            yyjson_mut_obj_add_int(d, x, "steps", tab_num(l, n, 4));
            yyjson_mut_obj_add_int(d, x, "tokens", tab_num(l, n, 5));
            add_field(d, x, "what", l, n, 6);
            add_field(d, x, "step", l, n, 7);
            int64_t child = tab_num(l, n, 8);   /* (an errand's: it has no row, seq 0) */
            for (int i = 0; i < cmodel_thread_count() && !child; i++) {
                const cm_thread *c = cmodel_thread_at(i);
                if (c->parent == t->id && c->parent_seq == seq) { child = c->id; break; }
            }
            yyjson_mut_obj_add_int(d, x, "thread", child);
        } else if (l[0] == '!') {   /* "!id \t kind \t what \t how \t since \t ended \t limit" */
            val *x = yyjson_mut_arr_add_obj(d, ended);
            add_field(d, x, "id", l + 1, n - 1, 0);
            add_field(d, x, "kind", l, n, 1);
            add_field(d, x, "what", l, n, 2);
            yyjson_mut_obj_add_int(d, x, "how", tab_num(l, n, 3));
            yyjson_mut_obj_add_int(d, x, "since_ms", tab_num(l, n, 4));
            yyjson_mut_obj_add_int(d, x, "ended_ms", tab_num(l, n, 5));
            yyjson_mut_obj_add_int(d, x, "limit_ms", tab_num(l, n, 6));
        } else {   /* "id \t kind \t what \t flags \t output file \t limit \t since" */
            val *x = yyjson_mut_arr_add_obj(d, bg);
            add_field(d, x, "id", l, n, 0);
            add_field(d, x, "kind", l, n, 1);
            add_field(d, x, "what", l, n, 2);
            size_t fl = 0, ol = 0;
            const char *flags = tab_field(l, n, 3, &fl), *out = tab_field(l, n, 4, &ol);
            yyjson_mut_obj_add_bool(d, x, "stoppable", flags && memchr(flags, 's', fl));
            yyjson_mut_obj_add_bool(d, x, "output", out && ol > 0);
            yyjson_mut_obj_add_int(d, x, "limit_ms", tab_num(l, n, 5));
            yyjson_mut_obj_add_int(d, x, "since_ms", tab_num(l, n, 6));
        }
    }
}

/* how a conversation does now, for the card of work sent to it; null: gone */
static void add_now(doc *d, val *o, int64_t id) {
    const cm_thread *x = cmodel_thread(id);
    if (!x) { yyjson_mut_obj_add_null(d, o, "now"); return; }
    val *n = yyjson_mut_obj_add_obj(d, o, "now");
    add_str(d, n, "title", x->title);
    add_str(d, n, "agent", x->agent);
    yyjson_mut_obj_add_str(d, n, "status", status_name(x->status));
    yyjson_mut_obj_add_bool(d, n, "waiting", waits(x));
    yyjson_mut_obj_add_bool(d, n, "running", runs(x));
    add_str(d, n, "branch", x->branch);
    yyjson_mut_obj_add_int(d, n, "files", x->review.turn > 0 ? x->review.files : 0);
    yyjson_mut_obj_add_int(d, n, "add", x->review.turn > 0 ? x->review.added : 0);
    yyjson_mut_obj_add_int(d, n, "del", x->review.turn > 0 ? x->review.removed : 0);
}
/* ... and what of it a card shows, as a number: another one, its item's view is written again (ycc_view_use) */
static uint64_t now_sig(int64_t id) {
    const cm_thread *x = cmodel_thread(id);
    if (!x) return 1;
    uint64_t h = 1469598103934665603ull;
    const char *ss[3] = { x->title, x->agent, x->branch };
    for (int i = 0; i < 3; i++) for (const char *s = ss[i] ? ss[i] : ""; ; s++) { h = (h ^ (unsigned char)*s) * 1099511628211ull; if (!*s) break; }
    int ns[6] = { x->status, waits(x), runs(x), x->review.turn > 0 ? x->review.files + 1 : 0, x->review.added, x->review.removed };
    for (int i = 0; i < 6; i++) h = (h ^ (uint64_t)(uint32_t)ns[i]) * 1099511628211ull;
    return h | 2;
}

/* one of ycode's own tools (plan 25 OT12): its row's words in parts (client/ownsay.h) and "own": the conversation it is about,
 * how that does now, the ones a list named. false: not one */
static bool add_own(doc *d, val *o, const cm_item *it) {
    static yc_own w;
    if (!it->own || !yc_own_read(it->title, it->input, it->output, it->detail, &w) || !yc_own_says(w.tool)) return false;
    const cm_thread *x = w.thread ? cmodel_thread(w.thread) : NULL;
    yc_own_say s;
    yc_own_say_of(&w, &(yc_own_row){ it->status, it->title, it->output, x != NULL, x ? x->title : NULL, -1 }, &s);
    val *r = yyjson_mut_obj_add_obj(d, o, "row");
    yyjson_mut_obj_add_str(d, r, "tk", ya_tool_kind_name(s.tk));
    add_str(d, r, "verb", s.verb);
    add_str(d, r, "name", s.name);
    if (s.name_id) { add_str(d, r, "name_id", s.name_id); yyjson_mut_obj_add_int(d, r, "name_n", s.name_n); }
    yyjson_mut_obj_add_int(d, r, "n", s.n);
    add_str(d, r, "arg", s.arg);
    yyjson_mut_obj_add_bool(d, r, "arg_name", s.arg_name);
    yyjson_mut_obj_add_bool(d, r, "shimmer", it->status == YA_TASK_RUNNING);
    yyjson_mut_obj_add_int(d, r, "mark", s.mark);
    if (s.how) { add_str(d, r, "how", s.how); yyjson_mut_obj_add_int(d, r, "how_n", s.how_n); }
    if (s.ms >= 0) yyjson_mut_obj_add_int(d, r, "ms", s.ms);
    if (s.took_first) yyjson_mut_obj_add_bool(d, r, "took_first", true);
    val *own = yyjson_mut_obj_add_obj(d, o, "own");
    yyjson_mut_obj_add_str(d, own, "tool", yc_own_name(w.tool));
    yyjson_mut_obj_add_int(d, own, "thread", w.thread);
    yyjson_mut_obj_add_bool(d, own, "card", w.tool == YC_OWN_START && x);
    if (w.thread) add_now(d, own, w.thread);
    add_str(d, own, "line", w.line);
    if (w.nthreads) {
        val *arr = yyjson_mut_obj_add_arr(d, own, "threads");
        for (int i = 0; i < w.nthreads; i++) {
            const cm_thread *l = cmodel_thread(w.threads[i]);
            val *y = yyjson_mut_arr_add_obj(d, arr);
            yyjson_mut_obj_add_int(d, y, "id", w.threads[i]);
            add_str(d, y, "title", l ? l->title : NULL);
            yyjson_mut_obj_add_bool(d, y, "gone", !l);
        }
        yyjson_mut_obj_add_int(d, own, "more", w.more);
    }
    return true;
}

/* the cards of a message another conversation sent (client/msgcard.h), from its item's input: what each says, its words
 * ("text": a part of the item's). None: nothing added */
static void add_cards(doc *d, val *o, const char *input, const char *text, size_t text_len) {
    static yc_card_view c[YC_CARDS_MAX];
    int n = input ? yc_cards_read(input, strlen(input), text_len, c, YC_CARDS_MAX) : 0;
    if (n <= 0) return;
    val *arr = yyjson_mut_obj_add_arr(d, o, "cards");
    for (int i = 0; i < n; i++) {
        val *x = yyjson_mut_arr_add_obj(d, arr);
        const cm_thread *from = c[i].thread ? cmodel_thread(c[i].thread) : NULL;
        add_str(d, x, "kind", c[i].kind);
        static const char *const kinds[][2] = { { "task", "chat-card-task" }, { "more", "chat-card-more" }, { "taken", "chat-card-taken" }, { "continue", "chat-card-continue" },
            { "interrupted", "chat-card-interrupted" }, { "said", "chat-card-said" }, { "back", "chat-card-back" }, { "progress", "chat-card-progress" }, { "ask", "chat-card-ask" }, { "look", "chat-card-look" }, { "left", "chat-card-left" }, { "ended", "chat-card-ended" } },
            *const ends[][2] = { { "done", "chat-card-end-done" }, { "error", "chat-card-end-error" }, { "stopped", "chat-card-end-stopped" }, { "waiting", "chat-card-end-waiting" }, { "late", "chat-card-end-late" } };
        const char *label = "chat-card-report", *how = NULL;
        for (size_t j = 0; j < sizeof kinds / sizeof kinds[0]; j++) if (!strcmp(kinds[j][0], c[i].kind)) label = kinds[j][1];
        for (size_t j = 0; j < sizeof ends / sizeof ends[0]; j++) if (!strcmp(ends[j][0], c[i].end)) how = ends[j][1];
        add_str(d, x, "label", label);   /* (text ids) */
        add_str(d, x, "how", how);
        yyjson_mut_obj_add_int(d, x, "thread", c[i].thread);
        yyjson_mut_obj_add_bool(d, x, "gone", !from);
        add_str(d, x, "title", from && from->title && *from->title ? from->title : c[i].title);
        add_str(d, x, "role", c[i].role);
        add_str(d, x, "agent", c[i].agent);
        add_str(d, x, "end", c[i].end);
        add_str(d, x, "branch", c[i].branch);
        yyjson_mut_obj_add_int(d, x, "secs", c[i].secs);
        yyjson_mut_obj_add_int(d, x, "files", c[i].files);
        yyjson_mut_obj_add_int(d, x, "dirty", c[i].dirty);
        yyjson_mut_obj_add_int(d, x, "ahead", c[i].ahead);
        yyjson_mut_obj_add_sint(d, x, "tokens", c[i].turn_tokens);
        yyjson_mut_obj_add_uint(d, x, "cut", c[i].cut);
        bool in = c[i].body_at <= text_len && c[i].body_len <= text_len - c[i].body_at;   /* (the numbers come with the message) */
        add_strn(d, x, "text", in ? text + c[i].body_at : "", in ? c[i].body_len : 0);
    }
}

/* the messages queued, as the core lists them; one from another conversation with its cards read */
static void add_queue(doc *d, val *o, const char *json) {
    yyjson_doc *in = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(in), *q;
    size_t i, n;
    if (!yyjson_is_arr(root)) { yyjson_doc_free(in); add_json(d, o, "queue", json); return; }
    val *arr = yyjson_mut_obj_add_arr(d, o, "queue");
    yyjson_arr_foreach(root, i, n, q) {
        const char *cards = yyjson_get_str(yyjson_obj_get(q, "cards")), *text = yyjson_get_str(yyjson_obj_get(q, "text"));
        val *x = yyjson_val_mut_copy(d, q);
        yyjson_mut_arr_append(arr, x);
        if (!cards || !yyjson_mut_is_obj(x)) continue;
        yyjson_mut_obj_remove_key(x, "cards");
        add_cards(d, x, cards, text ? text : "", text ? strlen(text) : 0);
    }
    yyjson_doc_free(in);
}

static void view_thread(doc *d, val *o, long long id) {
    const cm_thread *t = cmodel_thread(id);
    ready = t && t->indexed;
    if (!t) { yyjson_mut_obj_add_str(d, o, "error", "ycc-thread-unknown"); return; }
    thread_fields(d, o, t);
    yyjson_mut_obj_add_bool(d, o, "force_stop", t->force_stop);
    yyjson_mut_obj_add_bool(d, o, "indexed", t->indexed);
    yyjson_mut_obj_add_int(d, o, "count", t->indexed ? t->nitems : 0);
    yyjson_mut_obj_add_int(d, o, "page_items", YC_PAGE_ITEMS);
    yyjson_mut_obj_add_int(d, o, "rows", YCC_ROWS);
    yyjson_mut_obj_add_int(d, o, "last_seq", t->indexed && t->nitems ? t->items[t->nitems - 1].seq : 0);
    add_json(d, o, "configs", t->configs);
    add_queue(d, o, t->queue);
    yyjson_mut_obj_add_bool(d, o, "queue_held", t->queue_held);
    val *u = yyjson_mut_obj_add_obj(d, o, "usage");
    yyjson_mut_obj_add_int(d, u, "tokens", t->used_tokens);
    yyjson_mut_obj_add_int(d, u, "context", t->context);
    add_str(d, u, "cost", t->cost);
    if (t->agent_next) {   /* who takes it over with the next message (EV_AGENT_NEXT), its model when one was chosen */
        val *an = yyjson_mut_obj_add_obj(d, o, "agent_next");
        add_str(d, an, "agent", t->agent_next);
        add_str(d, an, "model", t->agent_next_model);
    } else yyjson_mut_obj_add_null(d, o, "agent_next");
    /* its worktree (EV_WORKTREE): its state's name, git's words when it failed, a merge left with conflicts */
    if (t->worktree && *t->worktree) {
        static const char *const wt[] = { "none", "preparing", "ready", "failed", "missing", "deleting", "deleted", "setup_failed" };
        val *w = yyjson_mut_obj_add_obj(d, o, "wt");
        yyjson_mut_obj_add_str(d, w, "state", t->wt_state >= 0 && t->wt_state <= YC_WT_SETUP_FAILED ? wt[t->wt_state] : "none");
        add_str(d, w, "error", t->wt_error);
        yyjson_mut_obj_add_bool(d, w, "merging", t->wt_merging);
        add_str(d, w, "path", t->worktree);
    } else yyjson_mut_obj_add_null(d, o, "wt");
    /* going back (the window's ui_revert_kind: native after the handoff's turn, else a new session when it can); while
     * another thread works in the same folder only the conversation goes back (the files stay) */
    val *rv = yyjson_mut_obj_add_obj(d, o, "revert");
    yyjson_mut_obj_add_bool(d, rv, "native", t->can_revert);
    yyjson_mut_obj_add_bool(d, rv, "fresh", t->can_restart);
    yyjson_mut_obj_add_int(d, rv, "handoff", t->handoff_turn);
    bool others = false;
    for (int i = 0; i < cmodel_thread_count() && !others; i++) {
        const cm_thread *c = cmodel_thread_at(i);
        others = c != t && c->root == t->root && (c->status == TH_RUNNING || c->status == TH_STARTING);
    }
    yyjson_mut_obj_add_bool(d, rv, "folder_busy", others);
    yyjson_mut_obj_add_int(d, o, "parent", t->parent);   /* a sub-agent's own conversation: read only */
    yyjson_mut_obj_add_int(d, o, "parent_seq", t->parent_seq);
    add_activity(d, o, t);
}

/* a tool item's row (client/toolrow.h): what the app draws on its line */
static void add_row(doc *d, val *o, const cm_item *it) {
    if (add_own(d, o, it)) return;
    ya_tool_row r;
    ya_tool_row_of(it->text.p, it->text.len, it->title, it->status, it->detail, &r);
    val *x = yyjson_mut_obj_add_obj(d, o, "row");
    yyjson_mut_obj_add_str(d, x, "tk", ya_tool_kind_name(r.kind));
    if (r.verb) yyjson_mut_obj_add_str(d, x, "verb", r.verb); else yyjson_mut_obj_add_null(d, x, "verb");
    add_str(d, x, "arg", r.arg);
    if (r.about[0]) add_str(d, x, "about", r.about);
    yyjson_mut_obj_add_bool(d, x, "shimmer", r.shimmer);
    yyjson_mut_obj_add_int(d, x, "mark", r.mark);
    if (r.steps) yyjson_mut_obj_add_int(d, x, "steps", r.steps);
    if (r.exit >= 0) yyjson_mut_obj_add_int(d, x, "exit", r.exit);
    if (r.interrupted) yyjson_mut_obj_add_bool(d, x, "interrupted", true);
    if (r.ms >= 0) yyjson_mut_obj_add_int(d, x, "ms", r.ms);
    if (r.files) { yyjson_mut_obj_add_int(d, x, "files", r.files); yyjson_mut_obj_add_int(d, x, "add", r.added); yyjson_mut_obj_add_int(d, x, "del", r.removed); }
    if (r.read_from > 0) { yyjson_mut_obj_add_int(d, x, "from", r.read_from); yyjson_mut_obj_add_int(d, x, "to", r.read_to); }
    if (r.found >= 0) yyjson_mut_obj_add_int(d, x, "found", r.found);
    if (r.code) yyjson_mut_obj_add_int(d, x, "code", r.code);
}

static bool folds(const cm_item *it) { return it->kind == IT_TOOL && !it->handed; }

/* Entries of the index, from..to (a page's 64, or the app's rows of YCC_ROWS). Two or more tool calls in a row are a
 * run (the window's rule; work handed to someone else is not one of them, it stays in sight), found over the whole index,
 * so a run across two pieces is one: its first entry carries
 * "run" -- how many, each kind's count, the one running now (its seq; 0 none), how many failed -- and the others
 * "in_run" (its first's seq), drawn only when it is opened. A user's message carries "secs", how long the turn it
 * began took (the core keeps it in its status; 0 not yet). A turn's last entry (the next is a user's message, or it is
 * the thread's last and the thread is not running) carries "end": the turn (1 the first) and its seconds */
static void view_span(doc *d, val *arr, const cm_thread *t, long long from, long long to) {
    if (to > t->nitems) to = t->nitems;
    int turn = 0, secs = 0;
    for (long long i = 0; i < from && i < t->nitems; i++)   /* the turns before (the index is here) */
        if (t->items[i].kind == IT_USER) { turn++; secs = t->items[i].status; }
    bool busy = t->status == TH_RUNNING || t->status == TH_STARTING;
    for (long long i = from; i < to; i++) {
        const cm_item *it = &t->items[i];
        val *x = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, x, "seq", it->seq);
        yyjson_mut_obj_add_int(d, x, "kind", it->kind);
        yyjson_mut_obj_add_int(d, x, "status", it->status);
        yyjson_mut_obj_add_int(d, x, "resolved", it->resolved);
        yyjson_mut_obj_add_int(d, x, "len", it->text_len);   /* (the app's height before its content comes) */
        yyjson_mut_obj_add_int(d, x, "lines", it->lines);
        if ((it->kind == IT_USER || it->kind == IT_STEER) && it->status > 0) yyjson_mut_obj_add_int(d, x, "secs", it->status);
        if (it->kind == IT_USER) { turn++; secs = it->status; }
        bool last = i + 1 == t->nitems;
        if (turn && it->kind != IT_USER && ((last && !busy) || (!last && t->items[i + 1].kind == IT_USER))) {
            val *e = yyjson_mut_obj_add_obj(d, x, "end");
            yyjson_mut_obj_add_int(d, e, "turn", turn);
            yyjson_mut_obj_add_int(d, e, "secs", secs);
        }
        if (it->kind != IT_TOOL) continue;
        if (it->loaded) yyjson_mut_obj_add_str(d, x, "tk", ya_tool_kind_name(ya_tool_kind(it->text.p, it->text.len)));
        if (it->handed) { yyjson_mut_obj_add_bool(d, x, "handed", true); continue; }
        long long s0 = i, e0 = i + 1;
        while (s0 > 0 && folds(&t->items[s0 - 1])) s0--;
        while (e0 < t->nitems && folds(&t->items[e0])) e0++;
        if (e0 - s0 < 2) continue;   /* one alone: its own row */
        if (s0 != i) { yyjson_mut_obj_add_int(d, x, "in_run", t->items[s0].seq); continue; }
        int counts[YA_TK_COUNT] = { 0 }, failed = 0, running = 0;
        for (long long k = s0; k < e0; k++) {
            const cm_item *m = &t->items[k];
            counts[m->loaded ? ya_tool_kind(m->text.p, m->text.len) : YA_TK_OTHER]++;
            if (runs_now(m)) running = m->seq;
            failed += m->status == YA_TASK_FAILED;
        }
        val *r = yyjson_mut_obj_add_obj(d, x, "run");
        yyjson_mut_obj_add_int(d, r, "n", (int)(e0 - s0));
        yyjson_mut_obj_add_int(d, r, "running", running);
        yyjson_mut_obj_add_int(d, r, "failed", failed);
        val *c = yyjson_mut_obj_add_arr(d, r, "counts");   /* [kind, n] in the sentence's order */
        int most = -1;
        for (int q = 0; q < YA_TK_COUNT; q++) {
            int k = ya_tools_order[q];
            if (!counts[k]) continue;
            if (most < 0 || counts[k] > counts[most]) most = k;
            val *pair = yyjson_mut_arr_add_arr(d, c);
            yyjson_mut_arr_add_str(d, pair, ya_tools_phrase(k));
            yyjson_mut_arr_add_int(d, pair, counts[k]);
        }
        yyjson_mut_obj_add_str(d, r, "tk", ya_tool_kind_name(most < 0 ? YA_TK_OTHER : most));
    }
}

static void view_page(doc *d, val *o, long long id, long long p) {
    const cm_thread *t = cmodel_thread(id);
    ready = t && t->indexed;
    yyjson_mut_obj_add_int(d, o, "thread", id);
    yyjson_mut_obj_add_int(d, o, "page", p);
    val *arr = yyjson_mut_obj_add_arr(d, o, "entries");
    if (!t || !t->indexed || p < 0) return;
    view_span(d, arr, t, p * YC_PAGE_ITEMS, (p + 1) * YC_PAGE_ITEMS);
}

static void view_rows(doc *d, val *o, long long id, long long n) {
    const cm_thread *t = cmodel_thread(id);
    ready = t && t->indexed;
    yyjson_mut_obj_add_int(d, o, "thread", id);
    yyjson_mut_obj_add_int(d, o, "rows", n);
    val *arr = yyjson_mut_obj_add_arr(d, o, "entries");
    if (!t || !t->indexed || n < 0) return;
    view_span(d, arr, t, n * YCC_ROWS, (n + 1) * YCC_ROWS);
}

static void view_item(doc *d, val *o, long long id, long long seq) {
    const cm_thread *t = cmodel_thread(id);
    const cm_item *it = t ? cmodel_item(t, (int)seq) : NULL;
    ready = it && it->loaded;
    yyjson_mut_obj_add_int(d, o, "thread", id);
    yyjson_mut_obj_add_int(d, o, "seq", seq);
    if (!it) { yyjson_mut_obj_add_bool(d, o, "loaded", false); return; }
    yyjson_mut_obj_add_int(d, o, "kind", it->kind);
    yyjson_mut_obj_add_int(d, o, "status", it->status);
    yyjson_mut_obj_add_int(d, o, "resolved", it->resolved);
    yyjson_mut_obj_add_uint(d, o, "ver", it->ver);
    yyjson_mut_obj_add_int(d, o, "text_len", it->text_len);
    yyjson_mut_obj_add_int(d, o, "out_full", it->out_full);
    yyjson_mut_obj_add_bool(d, o, "loaded", it->loaded);
    if (it->kind == IT_USER && t->indexed) {   /* the turn it starts (1 the first): "back to here" goes to after the one before */
        int turn = 0;
        for (int i = 0; i < t->nitems && t->items[i].seq <= (int)seq; i++) turn += t->items[i].kind == IT_USER;
        yyjson_mut_obj_add_int(d, o, "turn", turn);
    }
    if (!it->loaded) return;
    add_strn(d, o, "text", it->text.p ? it->text.p : "", it->text.len);
    add_str(d, o, "title", it->title);
    add_str(d, o, "input", it->input);
    add_str(d, o, "output", it->output);
    add_json(d, o, "detail", it->detail);
    if (it->kind == IT_TOOL || it->kind == IT_PERMISSION) add_row(d, o, it);
    if (it->kind == IT_USER || it->kind == IT_STEER) add_cards(d, o, it->input, it->text.p ? it->text.p : "", it->text.len);
    if (it->kind == IT_TOOL)   /* a sub-agent's row: its own conversation, when the core made one */
        for (int i = 0; i < cmodel_thread_count(); i++) {
            const cm_thread *c = cmodel_thread_at(i);
            if (c->parent == id && c->parent_seq == (int)seq) { yyjson_mut_obj_add_int(d, o, "child", c->id); break; }
        }
    if ((it->kind == IT_USER || it->kind == IT_STEER) && it->status > 0) yyjson_mut_obj_add_int(d, o, "secs", it->status);
}

/* "name:<a>" or "name:<a>:<b>": the numbers after the name (false: not that name, or not numbers) */
static bool key_nums(const char *key, const char *name, int want, long long *a, long long *b) {
    size_t n = strlen(name);
    if (strncmp(key, name, n) || key[n] != ':') return false;
    char *end;
    *a = strtoll(key + n + 1, &end, 10);
    if (end == key + n + 1) return false;
    if (want == 1) return *end == 0;
    if (*end != ':') return false;
    const char *s = end + 1;
    *b = strtoll(s, &end, 10);
    return end != s && *end == 0;
}

/* ---- views of resources: the key is the resource's, its document what the resource says, laid out ---- */

/* "name:<num>:<rest>" (rest may be empty, may hold ':'): false when not */
static bool key_id_rest(const char *key, const char *name, long long *id, const char **rest) {
    size_t n = strlen(name);
    if (strncmp(key, name, n) || key[n] != ':') return false;
    char *end;
    *id = strtoll(key + n + 1, &end, 10);
    if (end == key + n + 1 || *end != ':') return false;
    *rest = end + 1;
    return true;
}

/* "name:<num>:<num>:<rest>" */
static bool key_two_rest(const char *key, const char *name, long long *a, long long *b, const char **rest) {
    const char *r;
    if (!key_id_rest(key, name, a, &r)) return false;
    char *end;
    *b = strtoll(r, &end, 10);
    if (end == r || *end != ':') return false;
    *rest = end + 1;
    return true;
}

/* the resource a view key is a view of; false: not one */
static bool res_key(const char *key, yc_rkey *k) {
    long long a = 0, b = 0;
    const char *rest = NULL;
    memset(k, 0, sizeof *k);
    if (key_id_rest(key, "dir", &a, &rest)) { k->kind = RK_DIR; k->id = a; k->path = rest; return true; }
    if (key_id_rest(key, "file", &a, &rest) && *rest) { k->kind = RK_FILE; k->id = a; k->path = rest; return true; }
    if (!strncmp(key, "quota:", 6) && key[6]) { k->kind = RK_QUOTA; k->path = key + 6; return true; }   /* (a profile's id) */
    if (!strncmp(key, "usage:", 6) && key[6]) { k->kind = RK_USAGE; k->path = key + 6; return true; }   /* (its path as RK_USAGE's) */
    if (key_nums(key, "wtsum", 1, &a, &b)) { k->kind = RK_WTSUMMARY; k->id = a; return true; }
    if (key_nums(key, "terms", 1, &a, &b)) { k->kind = RK_TERMS; k->id = a; return true; }
    if (key_two_rest(key, "head", &a, &b, &rest) && *rest && b > 0 && b <= YC_FILEHEAD_MAX) { k->kind = RK_FILEHEAD; k->id = a; k->n = (int)b; k->path = rest; return true; }
    if (key_two_rest(key, "image", &a, &b, &rest) && *rest && b > 0 && b <= YCC_IMAGE_SIDE) { k->kind = RK_IMAGE; k->id = a; k->n = (int)b; k->path = rest; return true; }
    if (key_id_rest(key, "edit", &a, &rest) && *rest) { k->kind = RK_FILE; k->id = a; k->path = rest; return true; }   /* (the same file, its text whole) */
    if (key_nums(key, "changes", 2, &a, &b) && b > 0) { k->kind = RK_CHANGES; k->id = a; k->n = (int)b; return true; }
    if (key_nums(key, "wchanges", 1, &a, &b)) { k->kind = RK_CHANGES; k->id = a; k->n = 0; return true; }
    if (key_two_rest(key, "diff", &a, &b, &rest) && b > 0 && *rest) { k->kind = RK_DIFFFILE; k->id = a; k->n = (int)b; k->path = rest; return true; }
    if (key_id_rest(key, "wdiff", &a, &rest) && *rest) { k->kind = RK_DIFFFILE; k->id = a; k->n = 0; k->path = rest; return true; }
    if (key_id_rest(key, "files", &a, &rest)) { k->kind = RK_FILEINDEX; k->id = a; return true; }
    if (!strncmp(key, "agentopts:", 10) && key[10]) { k->kind = RK_AGENTOPTS; k->path = key + 10; return true; }
    if (!strcmp(key, "pick")) { k->kind = RK_AGENTOPTS; k->path = "pick:"; return true; }
    /* slash:<thread>:cmds:<agent>: "/" commands, the session's (EV_COMMANDS) else its agent's last list (a draft: thread 0) */
    if (key_id_rest(key, "slash", &a, &rest) && !strncmp(rest, "cmds:", 5) && rest[5]) { k->kind = RK_AGENTOPTS; k->path = rest; return true; }
    if (key_id_rest(key, "topts", &a, &rest) && *rest) { k->kind = RK_AGENTOPTS; k->id = a; k->path = rest; return true; }   /* a thread's (its agent not running) */
    if (!strcmp(key, "desk")) { k->kind = RK_DESK; return true; }
    if (!strncmp(key, "browse:", 7)) { k->kind = RK_BROWSE; k->path = key + 7; return true; }
    if (key_two_rest(key, "tr", &a, &b, &rest) && b > 0 && *rest) { k->kind = RK_TRANSLATION; k->id = a; k->n = (int)b; k->path = rest; return true; }   /* a reply's translation */
    if (key_id_rest(key, "bgout", &a, &rest) && *rest) { k->kind = RK_BGOUT; k->id = a; k->path = rest; return true; }   /* a background task's output */
    if (key_id_rest(key, "bgcmd", &a, &rest) && *rest) { k->kind = RK_BGCMD; k->id = a; k->path = rest; return true; }   /* ... its command whole */
    return false;
}

/* the state of a resource view: "loading" (nothing yet), "ready", "error" (with why; what was there stays) */
static const ui_res *res_state(doc *d, val *o, const yc_rkey *k) {
    const ui_res *r = ui_res_peek(*k);
    const char *st = !r || (!r->blob && r->state != RS_ERROR) ? "loading" : r->state == RS_ERROR ? "error" : "ready";
    yyjson_mut_obj_add_str(d, o, "state", st);
    yyjson_mut_obj_add_bool(d, o, "refreshing", r && (r->refreshing || r->retrying));
    if (r && r->state == RS_ERROR) add_str(d, o, "error", r->error);
    return r && r->blob ? r : NULL;
}

/* the lines of n bytes at s, one call each (without the newline); stops when fn says false */
static void each_line(const char *s, size_t n, bool (*fn)(const char *l, size_t len, void *u), void *u) {
    for (size_t at = 0; at < n;) {
        const char *e = memchr(s + at, '\n', n - at);
        size_t len = e ? (size_t)(e - (s + at)) : n - at;
        if (!fn(s + at, len, u)) return;
        at += len + 1;
    }
}

typedef struct { doc *d; val *arr; int n, more; const char *folder; } lines_ctx;   /* folder: before each path (a turn's changes elsewhere) */

static bool dir_line(const char *l, size_t len, void *u) {
    lines_ctx *c = u;
    if (len < 3 || l[1] != '\t') return true;
    if (c->n == YCC_DIR_ENTRIES) { c->more++; return true; }
    char t = l[0];
    bool ignored = t >= 'A' && t <= 'Z';
    if (ignored) t = (char)(t - 'A' + 'a');
    const char *kind = t == 'd' ? "dir" : t == 'f' ? "file" : t == 'l' ? "link_dir" : t == 'k' ? "link_file" : t == 'b' ? "broken" : NULL;
    if (!kind) return true;
    val *x = yyjson_mut_arr_add_obj(c->d, c->arr);
    add_strn(c->d, x, "name", l + 2, len - 2);
    yyjson_mut_obj_add_str(c->d, x, "kind", kind);
    yyjson_mut_obj_add_bool(c->d, x, "ignored", ignored);
    c->n++;
    return true;
}

static void view_dir(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    add_str(d, o, "path", k->path);
    const ui_res *r = res_state(d, o, k);
    lines_ctx c = { d, yyjson_mut_obj_add_arr(d, o, "entries"), 0, 0 };
    if (r) each_line(r->blob, r->n, dir_line, &c);
    yyjson_mut_obj_add_int(d, o, "more", c.more);
}

static const char *TOK_NAMES[YB_TOK_COUNT] = { "text", "keyword", "builtin", "type", "string", "escape", "number", "comment", "function",
                                               "decorator", "property", "variable", "tag", "attribute", "heading", "emphasis", "strong",
                                               "link", "inserted", "deleted", "warning" };

/* a line's colors as UTF-16 offsets (what both apps' strings index by): [start, end, kind, ...] */
typedef struct { doc *d; val *lines; const yb_language *lang; yb_line_state st; int n; size_t bytes; bool cut; uint32_t *cp; yb_token *tok;
                 int max_lines; size_t max_bytes; } pv_ctx;
#define PV_TOKENS 512

static bool preview_line(const char *l, size_t len, void *u) {
    pv_ctx *c = u;
    if (c->n == c->max_lines || c->bytes + len > c->max_bytes) { c->cut = true; return false; }
    c->n++;
    c->bytes += len + 1;
    if (len && l[len - 1] == '\r') len--;
    val *x = yyjson_mut_arr_add_obj(c->d, c->lines);
    add_strn(c->d, x, "t", l, len);
    size_t ncp = yb_syn_decode(l, len, c->cp, NULL, YB_SYN_MAX_LINE_CHARS);
    size_t ntok = 0;
    c->st = yb_syn_line(c->lang, c->cp, ncp, c->st, c->tok, PV_TOKENS, &ntok);
    val *k = yyjson_mut_obj_add_arr(c->d, x, "k");
    uint32_t cpos = 0, u16 = 0;   /* walking code points to UTF-16 units */
    for (size_t i = 0; i < ntok; i++) {
        if (c->tok[i].kind == YB_TOK_TEXT) continue;
        while (cpos < c->tok[i].start && cpos < ncp) u16 += c->cp[cpos++] >= 0x10000 ? 2 : 1;
        uint32_t s16 = u16;
        while (cpos < c->tok[i].end && cpos < ncp) u16 += c->cp[cpos++] >= 0x10000 ? 2 : 1;
        yyjson_mut_arr_add_uint(c->d, k, s16);
        yyjson_mut_arr_add_uint(c->d, k, u16);
        yyjson_mut_arr_add_uint(c->d, k, c->tok[i].kind);
    }
    return true;
}

/* "kinds" and "lines" of a text colored by lang, at most max_lines and max_bytes; true when it was cut */
static bool colored_lines(doc *d, val *o, const yb_language *lang, const char *text, size_t n, int max_lines, size_t max_bytes) {
    val *kinds = yyjson_mut_obj_add_arr(d, o, "kinds");
    for (int i = 0; i < YB_TOK_COUNT; i++) yyjson_mut_arr_add_str(d, kinds, TOK_NAMES[i]);
    pv_ctx c = { d, yyjson_mut_obj_add_arr(d, o, "lines"), lang, { 0 }, 0, 0, false, malloc(sizeof(uint32_t) * YB_SYN_MAX_LINE_CHARS), malloc(sizeof(yb_token) * PV_TOKENS),
                 max_lines, max_bytes };
    if (!c.cp || !c.tok) abort();
    each_line(text, n, preview_line, &c);
    free(c.cp);
    free(c.tok);
    return c.cut;
}

static void view_file(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    add_str(d, o, "path", k->path);
    const ui_res *r = res_state(d, o, k);
    if (!r) return;
    const char *nl = memchr(r->blob, '\n', r->n);
    if (!nl) return;
    int kind = atoi(r->blob);
    const char *tab = memchr(r->blob, '\t', (size_t)(nl - r->blob));
    long long size = tab ? strtoll(tab + 1, NULL, 10) : 0;
    yyjson_mut_obj_add_str(d, o, "kind", kind == FILE_TEXT ? "text" : kind == FILE_IMAGE ? "image" : kind == FILE_LARGE ? "large" : "binary");
    yyjson_mut_obj_add_int(d, o, "size", size);
    if (kind != FILE_TEXT) return;
    const char *text = nl + 1;
    size_t n = r->n - (size_t)(text - r->blob);
    const char *first = memchr(text, '\n', n);
    char first_line[256];
    yb_snprintf(first_line, sizeof first_line, "%.*s", (int)((first ? (size_t)(first - text) : n) < 255 ? (first ? (size_t)(first - text) : n) : 255), text);
    const yb_language *lang = yb_syn_detect_first_line(yb_basename(k->path), first_line);
    add_str(d, o, "language", lang && lang->name ? lang->name : NULL);
    yyjson_mut_obj_add_bool(d, o, "truncated", colored_lines(d, o, lang, text, n, YCC_PREVIEW_LINES, YCC_PREVIEW_BYTES));
}

/* edit:<root>:<path> (RK_FILE, as file:): the text whole for the simple editor, with the version it is of (a save over a
 * newer one is asked about); past YCC_EDIT_BYTES not offered ("too_big") */
static void *side_bytes;   /* ycc_view_take_bytes: the last build's */
static size_t side_n;

void *ycc_view_take_bytes(size_t *n) {
    void *b = side_bytes;
    *n = side_n;
    side_bytes = NULL;
    side_n = 0;
    return b;
}

/* image:<root>:<side>:<path> (RK_IMAGE: the core reads and decodes it): {w, h (as sent), width, height (the file's)} and
 * its pixels beside the document (ycc_bytes) */
static void view_image(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    add_str(d, o, "path", k->path);
    const ui_res *r = res_state(d, o, k);
    if (!r) return;
    const char *nl = memchr(r->blob, '\n', r->n);
    if (!nl) return;
    long w = 0, h = 0, fw = 0, fh = 0;
    if (sscanf(r->blob, "%ld\t%ld\t%ld\t%ld", &w, &h, &fw, &fh) != 4 || w <= 0 || h <= 0 || w > YCC_IMAGE_SIDE || h > YCC_IMAGE_SIDE) return;
    size_t want = (size_t)w * (size_t)h * 4, at = (size_t)(nl + 1 - r->blob);
    if (r->n < at + want) return;   /* (short: not shown) */
    yyjson_mut_obj_add_int(d, o, "w", w);
    yyjson_mut_obj_add_int(d, o, "h", h);
    yyjson_mut_obj_add_int(d, o, "width", fw);
    yyjson_mut_obj_add_int(d, o, "height", fh);
    yyjson_mut_obj_add_uint(d, o, "ver", r->ver);
    free(side_bytes);
    side_bytes = malloc(want);
    if (!side_bytes) { side_n = 0; yyjson_mut_obj_add_bool(d, o, "too_big", true); return; }   /* (a large one: said, not shown) */
    memcpy(side_bytes, r->blob + at, want);
    side_n = want;
}

/* head:<root>:<bytes>:<path> (RK_FILEHEAD): a text file over 1 MB, its start colored as file:'s, "cut" when more follows */
static void view_head(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    add_str(d, o, "path", k->path);
    const ui_res *r = res_state(d, o, k);
    if (!r) return;
    const char *nl = memchr(r->blob, '\n', r->n);
    if (!nl) return;
    long long size = strtoll(r->blob, NULL, 10);
    const char *tab = memchr(r->blob, '\t', (size_t)(nl - r->blob));
    yyjson_mut_obj_add_int(d, o, "size", size);
    yyjson_mut_obj_add_bool(d, o, "cut", tab && tab[1] == '1');
    const char *text = nl + 1;
    size_t n = r->n - (size_t)(text - r->blob);
    const char *first = memchr(text, '\n', n);
    size_t fl = first ? (size_t)(first - text) : n;
    char first_line[256];
    yb_snprintf(first_line, sizeof first_line, "%.*s", (int)(fl < 255 ? fl : 255), text);
    const yb_language *lang = yb_syn_detect_first_line(yb_basename(k->path), first_line);
    add_str(d, o, "language", lang && lang->name ? lang->name : NULL);
    yyjson_mut_obj_add_bool(d, o, "truncated", colored_lines(d, o, lang, text, n, YCC_PREVIEW_LINES, YCC_PREVIEW_BYTES));
}

/* wtsum:<thread> (RK_WTSUMMARY): what deleting its worktree would take -- deletable, uncommitted files (snapshotted), its own
 * commits (the branch stays), ignored files and their bytes (gone with it), a few of their paths */
typedef struct { doc *d; val *o, *paths; } wtsum_ctx;

static bool wtsum_line(const char *l, size_t len, void *u) {
    wtsum_ctx *c = u;
    const char *tab = memchr(l, '\t', len);
    size_t kn = tab ? (size_t)(tab - l) : len;
    long long v = tab ? strtoll(tab + 1, NULL, 10) : 0;
    if (tab && kn == 9 && !memcmp(l, "deletable", 9)) yyjson_mut_obj_add_bool(c->d, c->o, "deletable", v != 0);
    else if (tab && kn == 7 && !memcmp(l, "changed", 7)) yyjson_mut_obj_add_int(c->d, c->o, "changed", v);
    else if (tab && kn == 5 && !memcmp(l, "ahead", 5)) yyjson_mut_obj_add_int(c->d, c->o, "ahead", v);
    else if (tab && kn == 7 && !memcmp(l, "ignored", 7)) {
        yyjson_mut_obj_add_int(c->d, c->o, "ignored", v);
        const char *t2 = memchr(tab + 1, '\t', len - kn - 1);
        yyjson_mut_obj_add_int(c->d, c->o, "ignored_bytes", t2 ? strtoll(t2 + 1, NULL, 10) : 0);
    } else if (len && yyjson_mut_arr_size(c->paths) < 16) yyjson_mut_arr_append(c->paths, str_val(c->d, l, len));   /* (the core sends 5) */
    return true;
}

static void view_wtsum(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "thread", k->id);
    const ui_res *r = res_state(d, o, k);
    wtsum_ctx c = { d, o, yyjson_mut_obj_add_arr(d, o, "paths") };
    if (r) each_line(r->blob, r->n, wtsum_line, &c);
}

static void view_edit(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    add_str(d, o, "path", k->path);
    const ui_res *r = res_state(d, o, k);
    if (!r) return;
    yyjson_mut_obj_add_uint(d, o, "ver", r->ver);
    const char *nl = memchr(r->blob, '\n', r->n);
    if (!nl) return;
    int kind = atoi(r->blob);
    yyjson_mut_obj_add_str(d, o, "kind", kind == FILE_TEXT ? "text" : kind == FILE_IMAGE ? "image" : kind == FILE_LARGE ? "large" : "binary");
    if (kind != FILE_TEXT) return;
    const char *text = nl + 1;
    size_t n = r->n - (size_t)(text - r->blob);
    if (n > YCC_EDIT_BYTES) { yyjson_mut_obj_add_bool(d, o, "too_big", true); return; }
    add_strn(d, o, "text", text, n);
    const char *first = memchr(text, '\n', n);
    size_t fl = first ? (size_t)(first - text) : n;
    char first_line[256];
    yb_snprintf(first_line, sizeof first_line, "%.*s", (int)(fl < 255 ? fl : 255), text);
    const yb_language *lang = yb_syn_detect_first_line(yb_basename(k->path), first_line);
    add_str(d, o, "language", lang && lang->name ? lang->name : NULL);
}

static bool change_line(const char *l, size_t len, void *u) {
    lines_ctx *c = u;
    const char *f[5];
    size_t fl[5];
    int nf = 0;
    for (size_t at = 0, st = 0; at <= len && nf < 5; at++)
        if (at == len || (l[at] == '\t' && nf < 4)) { f[nf] = l + st; fl[nf] = at - st; nf++; st = at + 1; }
    if (nf < 5) return true;
    val *x = yyjson_mut_arr_add_obj(c->d, c->arr);
    add_strn(c->d, x, "status", f[0], fl[0]);
    yyjson_mut_obj_add_int(c->d, x, "added", atoi(f[1]));
    yyjson_mut_obj_add_int(c->d, x, "removed", atoi(f[2]));
    yyjson_mut_obj_add_bool(c->d, x, "staged", fl[3] && f[3][0] == '1');
    if (c->folder) {
        char *path = yb_printf("%s/%.*s", c->folder, (int)fl[4], f[4]);
        add_str(c->d, x, "path", path);
        free(path);
    } else add_strn(c->d, x, "path", f[4], fl[4]);
    c->n++;
    return true;
}

/* what a turn changed in the other folders its conversation works in (a project group's members, its worktrees; plan 26
 * step 3b): listed with its own folder's, as "<the folder's name>/<path>" */
#define TURN_FOLDERS (YC_GROUP_MEMBERS + 16)   /* as many as a turn's looked at (core/git/turnfolders.h); past them not listed */
typedef struct { int64_t row; char name[96]; } turn_folder;

/* those of turn n of a thread with files changed, at most cap (the core has no more: YC_GROUP_MEMBERS and the worktrees) */
static int turn_folders(int64_t thread, int turn, turn_folder *out, int cap) {
    const ui_res *r = turn > 0 ? ui_res_peek(ui_rkey(RK_TURNFOLDERS, thread)) : NULL;
    int n = 0;
    for (const char *p = r ? r->blob : NULL; p && *p && n < cap;) {
        size_t len = strcspn(p, "\n");
        long long row = 0, project = 0, tree = 0;
        int at = 0, of = 0, files = 0, added = 0, removed = 0, missed = 0;
        char line[320];
        yb_snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line - 1 ? len : sizeof line - 1), p);
        if (sscanf(line, "%lld\t%d\t%lld\t%lld\t%d\t%d\t%d\t%d\t%n", &row, &of, &project, &tree, &files, &added, &removed, &missed, &at) == 8 && at
            && of == turn && files > 0 && row > 0) {
            const char *name = NULL;
            for (int i = 0; i < cmodel_project_count() && !tree && !name; i++) if (cmodel_project_at(i)->id == project) name = cmodel_project_at(i)->name;
            const char *end = p + len, *b = end;
            while (b > p && b[-1] != '/' && b[-1] != '\\' && b[-1] != '\t') b--;
            if (name && *name) yb_snprintf(out[n].name, sizeof out[n].name, "%s", name);
            else yb_snprintf(out[n].name, sizeof out[n].name, "%.*s", (int)(end - b), b);
            for (char *s = out[n].name; *s; s++) if (*s == '/') *s = '-';   /* (it is one step of a path here) */
            out[n++].row = row;
        }
        p += len + (p[len] == '\n');
    }
    return n;
}

static bool lists(const ui_res *r, const char *path) {   /* a list of changes has that file */
    size_t want = strlen(path);
    for (const char *p = r ? r->blob : NULL; p && *p;) {
        size_t len = strcspn(p, "\n");
        if (len > want && p[len - want - 1] == '\t' && !memcmp(p + len - want, path, want)) return true;
        p += len + (p[len] == '\n');
    }
    return false;
}

/* a turn's diff asked for by a path as listed above: the folder's own then. rest: what of the path stays */
static bool turn_diff(const yc_rkey *k, yc_rkey *real) {
    turn_folder f[TURN_FOLDERS];
    if (k->kind != RK_DIFFFILE || k->n <= 0 || lists(ui_res_peek((yc_rkey){ RK_CHANGES, k->id, k->n, NULL }), k->path)) return false;
    int n = turn_folders(k->id, k->n, f, TURN_FOLDERS), hit = -1;
    for (int i = 0; i < n; i++) {
        size_t len = strlen(f[i].name);
        if (strncmp(k->path, f[i].name, len) || k->path[len] != '/' || !k->path[len + 1]) continue;
        if (hit < 0 || lists(ui_res_peek((yc_rkey){ RK_CHANGES, f[i].row, YC_TURN_FOLDER, NULL }), k->path + len + 1)) hit = i;   /* (two of one name: the one that has it) */
    }
    if (hit < 0) return false;
    *real = (yc_rkey){ RK_DIFFFILE, f[hit].row, YC_TURN_FOLDER, k->path + strlen(f[hit].name) + 1 };
    return true;
}

static void view_changes(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, k->n ? "thread" : "root", k->id);
    yyjson_mut_obj_add_int(d, o, "turn", k->n);
    const ui_res *r = res_state(d, o, k);
    lines_ctx c = { d, yyjson_mut_obj_add_arr(d, o, "files"), 0, 0 };
    if (r) each_line(r->blob, r->n, change_line, &c);
    turn_folder f[TURN_FOLDERS];
    int n = turn_folders(k->id, k->n, f, TURN_FOLDERS);
    for (int i = 0; i < n; i++) {
        const ui_res *x = ui_res_peek((yc_rkey){ RK_CHANGES, f[i].row, YC_TURN_FOLDER, NULL });
        c.folder = f[i].name;
        if (x && x->blob) each_line(x->blob, x->n, change_line, &c);
    }
}

/* line starts of a text (n bytes): *count lines, their offsets (malloc'd, one more for the end) */
static size_t *line_starts(const char *s, size_t n, int *count) {
    int lines = 1;
    for (size_t i = 0; i < n; i++) lines += s[i] == '\n';
    if (n && s[n - 1] == '\n') lines--;
    size_t *at = malloc(sizeof *at * (size_t)(lines + 1));
    if (!at) return NULL;
    int k = 0;
    at[k++] = 0;
    for (size_t i = 0; i < n && k < lines; i++) if (s[i] == '\n') at[k++] = i + 1;
    at[lines] = n;
    *count = n ? lines : 0;
    return at;
}

static void diff_line(doc *d, val *arr, char t, const char *s, const size_t *at, int i, int *budget) {
    size_t a = at[i], b = at[i + 1];
    if (b > a && s[b - 1] == '\n') b--;
    if (b > a && s[b - 1] == '\r') b--;
    val *x = yyjson_mut_arr_add_obj(d, arr);
    char tt[2] = { t, 0 };
    yyjson_mut_obj_add_strcpy(d, x, "t", tt);
    add_strn(d, x, "s", s + a, b - a);
    (*budget)--;
}

static void view_diff(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, k->n ? "thread" : "root", k->id);
    yyjson_mut_obj_add_int(d, o, "turn", k->n);
    add_str(d, o, "path", k->path);
    yc_rkey there;
    const ui_res *r = res_state(d, o, turn_diff(k, &there) ? &there : k);
    if (!r) return;
    const char *nl = memchr(r->blob, '\n', r->n);
    if (!nl) return;
    long long lo = -1, ln = -1;
    sscanf(r->blob, "%lld\t%lld", &lo, &ln);
    size_t at = (size_t)(nl + 1 - r->blob), avail = r->n - at;
    size_t on = lo > 0 ? (size_t)lo : 0, nn = ln > 0 ? (size_t)ln : 0;
    if (on + 1 + nn + 1 > avail) return;   /* (lengths that do not fit what came: nothing, not a read past it) */
    const char *old = r->blob + at, *new_ = old + on + 1;
    yyjson_mut_obj_add_bool(d, o, "added", lo < 0);
    yyjson_mut_obj_add_bool(d, o, "deleted", ln < 0);
    int nh = yb_line_diff(old, on, new_, nn, true, NULL, 0);
    yb_hunk *hs = nh > 0 ? malloc(sizeof *hs * (size_t)nh) : NULL;
    int no = 0, nw = 0;
    size_t *oa = line_starts(old, on, &no), *na = line_starts(new_, nn, &nw);
    val *arr = yyjson_mut_obj_add_arr(d, o, "hunks");
    int budget = YCC_DIFF_LINES;
    bool cut = false;
    if (nh > 0 && hs && oa && na && yb_line_diff(old, on, new_, nn, true, hs, nh) == nh) {
        /* changes whose context would meet are one hunk: its context once, between them the unchanged lines */
        for (int h = 0; h < nh && !cut;) {
            int last = h;
            while (last + 1 < nh && hs[last + 1].old_start - (hs[last].old_start + hs[last].old_count) <= 2 * YCC_DIFF_CONTEXT) last++;
            int c0 = hs[h].old_start - YCC_DIFF_CONTEXT < 0 ? 0 : hs[h].old_start - YCC_DIFF_CONTEXT;
            int pre = hs[h].old_start - c0;
            int end = hs[last].old_start + hs[last].old_count + YCC_DIFF_CONTEXT;
            if (end > no) end = no;
            val *hv = yyjson_mut_arr_add_obj(d, arr);
            yyjson_mut_obj_add_int(d, hv, "old_start", c0 + 1);
            yyjson_mut_obj_add_int(d, hv, "new_start", hs[h].new_start - pre + 1);
            val *ls = yyjson_mut_obj_add_arr(d, hv, "lines");
            int i = c0;
            for (int j = h; j <= last && budget > 0; j++) {
                const yb_hunk *x = &hs[j];
                for (; i < x->old_start && i < no && budget > 0; i++) diff_line(d, ls, ' ', old, oa, i, &budget);
                for (int q = x->old_start; q < x->old_start + x->old_count && q < no && budget > 0; q++) diff_line(d, ls, '-', old, oa, q, &budget);
                for (int q = x->new_start; q < x->new_start + x->new_count && q < nw && budget > 0; q++) diff_line(d, ls, '+', new_, na, q, &budget);
                i = x->old_start + x->old_count;
            }
            for (; i < end && budget > 0; i++) diff_line(d, ls, ' ', old, oa, i, &budget);
            if (budget <= 0) cut = true;
            h = last + 1;
        }
    }
    yyjson_mut_obj_add_bool(d, o, "truncated", cut);
    free(hs);
    free(oa);
    free(na);
}

/* files: two passes over the index: the best YCC_FILES_FOUND by score (their line numbers), then those lines written out
 * in the order of their scores. Memory follows the matches kept, not the index */
typedef struct { const char *q; size_t nq; long best[YCC_FILES_FOUND]; int items[YCC_FILES_FOUND], n, scanned; bool cut;
                 const char *found[YCC_FILES_FOUND]; size_t flen[YCC_FILES_FOUND]; } find_ctx;

static bool find_line(const char *l, size_t len, void *u) {
    find_ctx *c = u;
    if (c->scanned == YCC_INDEX_SCAN) { c->cut = true; return false; }
    if (len && len < 1024) {
        char path[1024];
        memcpy(path, l, len);
        path[len] = 0;
        long sc = c->nq ? yb_fuzzy_score(c->q, c->nq, path, NULL) : (long)(YCC_INDEX_SCAN - c->scanned);   /* (no query: the first ones) */
        if (sc >= 0) yb_topk_add(c->best, c->items, &c->n, YCC_FILES_FOUND, sc, c->scanned);
    }
    c->scanned++;
    return true;
}

static bool pick_line(const char *l, size_t len, void *u) {
    find_ctx *c = u;
    for (int i = 0; i < c->n; i++) if (c->items[i] == c->scanned) { c->found[i] = l; c->flen[i] = len; }
    return ++c->scanned < YCC_INDEX_SCAN;
}

static void view_files(doc *d, val *o, const yc_rkey *k, const char *query) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    add_str(d, o, "query", query);
    const ui_res *r = res_state(d, o, k);
    val *arr = yyjson_mut_obj_add_arr(d, o, "files");
    if (!r) return;
    char q[256];
    find_ctx c;
    memset(&c, 0, sizeof c);
    c.nq = yb_fuzzy_normalize(query ? query : "", q, sizeof q);
    c.q = q;
    each_line(r->blob, r->n, find_line, &c);
    bool cut = c.cut;
    c.scanned = 0;
    if (c.n) each_line(r->blob, r->n, pick_line, &c);
    for (int i = 0; i < c.n; i++) if (c.found[i]) add_strn(d, yyjson_mut_arr_add_obj(d, arr), "path", c.found[i], c.flen[i]);
    yyjson_mut_obj_add_bool(d, o, "truncated", cut);
}

typedef struct { doc *d; val *folders, *hidden; int line, more; bool in_hidden; char dir[1024]; } browse_ctx;

static bool browse_line(const char *l, size_t len, void *u) {
    browse_ctx *c = u;
    if (c->line++ == 0) { yb_snprintf(c->dir, sizeof c->dir, "%.*s", (int)(len < 1023 ? len : 1023), l); return true; }
    if (len == 1 && l[0] == '.') { c->in_hidden = true; return true; }
    if (len > 2 && l[0] == 'm' && l[1] == '\t') { c->more = atoi(l + 2); return true; }
    if (!len) return true;
    val *s = str_val(c->d, l, len);
    yyjson_mut_arr_append(c->in_hidden ? c->hidden : c->folders, s);
    return true;
}

static void view_browse(doc *d, val *o, const yc_rkey *k) {
    add_str(d, o, "asked", k->path);
    const ui_res *r = res_state(d, o, k);
    browse_ctx c = { d, yyjson_mut_obj_add_arr(d, o, "folders"), yyjson_mut_obj_add_arr(d, o, "hidden"), 0, 0, false, "" };
    if (r) each_line(r->blob, r->n, browse_line, &c);
    add_str(d, o, "dir", c.dir);
    yyjson_mut_obj_add_int(d, o, "more", c.more);
}

/* terms:<root> (RK_TERMS): the shells running in the folder, the windows' too: "idx \t num[@at] \t run" a line */
static bool terms_line(const char *l, size_t len, void *u) {
    lines_ctx *c = u;
    const char *t1 = memchr(l, '\t', len), *t2 = t1 ? memchr(t1 + 1, '\t', len - (size_t)(t1 + 1 - l)) : NULL;
    if (!t2 || c->n >= YC_TERMS) return true;
    char *end;
    long long idx = strtoll(l, NULL, 10), num = strtoll(t1 + 1, &end, 10), at = *end == '@' ? strtoll(end + 1, NULL, 10) : 0;
    if (idx < 0 || idx >= YC_TERMS) return true;
    val *e = yyjson_mut_arr_add_obj(c->d, c->arr);
    yyjson_mut_obj_add_int(c->d, e, "idx", idx);
    yyjson_mut_obj_add_int(c->d, e, "num", num);
    yyjson_mut_obj_add_int(c->d, e, "at", at);
    yyjson_mut_obj_add_val(c->d, e, "run", str_val(c->d, t2 + 1, len - (size_t)(t2 + 1 - l)));
    c->n++;
    return true;
}

static void view_terms(doc *d, val *o, const yc_rkey *k) {
    yyjson_mut_obj_add_int(d, o, "root", k->id);
    const ui_res *r = res_state(d, o, k);
    lines_ctx c = { d, yyjson_mut_obj_add_arr(d, o, "terms"), 0, 0 };
    if (r) each_line(r->blob, r->n, terms_line, &c);
}

static void view_term(doc *d, val *o, long long root, long long idx) {
    ycc_term_info ti;
    ycc_term_info_of(root, (int)idx, &ti);
    yyjson_mut_obj_add_int(d, o, "root", root);
    yyjson_mut_obj_add_int(d, o, "idx", idx);
    yyjson_mut_obj_add_bool(d, o, "open", ti.open);
    yyjson_mut_obj_add_bool(d, o, "exited", ti.exited);
    yyjson_mut_obj_add_bool(d, o, "closed", ti.closed);   /* by a window (its tab goes), not ended by itself */
    yyjson_mut_obj_add_int(d, o, "status", ti.status);
    add_str(d, o, "why", ti.why[0] ? ti.why : NULL);
    yyjson_mut_obj_add_uint(d, o, "received", ti.received);
    yyjson_mut_obj_add_uint(d, o, "waiting", ti.buffered);
    yyjson_mut_obj_add_uint(d, o, "dropped", ti.dropped);
}

bool ycc_view_keep(const char *key) {
    long long a = 0, b = 0;
    bool page = key_nums(key, "page", 2, &a, &b), rows = !page && key_nums(key, "rows", 2, &a, &b),
         item = !page && !rows && key_nums(key, "item", 2, &a, &b);
    if (!page && !rows && !item) return true;
    const cm_thread *t = cmodel_thread(a);
    if (!t || !t->indexed || !t->nitems) return false;
    int last = (t->nitems - 1) / YC_PAGE_ITEMS, from = last - (YCC_KEEP_PAGES - 1);
    if (page) return b >= from;
    if (rows) return b * YCC_ROWS / YC_PAGE_ITEMS >= from;
    int at = cmodel_item_index(t, (int)b);
    return at >= 0 && at / YC_PAGE_ITEMS >= from;
}

char *ycc_view_build(const char *key, size_t *n) {
    doc *d = yyjson_mut_doc_new(NULL);
    if (!d) abort();
    val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "v", YCC_VIEW_FORMAT);
    ready = true;
    long long a = 0, b = 0;
    const char *rest = NULL;
    yc_rkey k;
    if (!strcmp(key, "app")) view_app(d, o);
    else if (!strcmp(key, "envs")) view_envs(d, o);
    else if (!strcmp(key, "link")) view_link(d, o);
    else if (!strcmp(key, "settings")) view_settings(d, o);
    else if (!strcmp(key, "projects")) view_projects(d, o);
    else if (!strcmp(key, "agents")) { ready = cmodel_app()->agents != NULL; add_json(d, o, "agents", cmodel_app()->agents); }
    else if (!strcmp(key, "inbox")) view_inbox(d, o);
    else if (!strcmp(key, "bots")) view_bots(d, o);
    else if (key_nums(key, "threads", 1, &a, &b)) view_threads(d, o, a);
    else if (!strcmp(key, "marked:archived") || !strcmp(key, "marked:later")) view_marked(d, o, key[7] == 'a');
    else if (!strncmp(key, "find:", 5)) view_find(d, o, key + 5);
    else if (key_nums(key, "thread", 1, &a, &b)) view_thread(d, o, a);
    else if (key_nums(key, "page", 2, &a, &b)) view_page(d, o, a, b);
    else if (key_nums(key, "rows", 2, &a, &b)) view_rows(d, o, a, b);
    else if (key_nums(key, "item", 2, &a, &b)) view_item(d, o, a, b);
    else if (key_nums(key, "term", 2, &a, &b)) view_term(d, o, a, b);
    else if (res_key(key, &k)) {
        switch (k.kind) {
        case RK_DIR: view_dir(d, o, &k); break;
        case RK_FILE: if (!strncmp(key, "edit:", 5)) view_edit(d, o, &k); else view_file(d, o, &k); break;
        case RK_IMAGE: view_image(d, o, &k); break;
        case RK_FILEHEAD: view_head(d, o, &k); break;
        case RK_WTSUMMARY: view_wtsum(d, o, &k); break;
        case RK_TERMS: view_terms(d, o, &k); break;
        case RK_DESK: ycc_desk_view(d, o); break;
        case RK_QUOTA: {   /* a profile's plan: its windows, its balance (core/usage/quota.c's JSON as it is) */
            const ui_res *r = res_state(d, o, &k);
            add_str(d, o, "agent", k.path);
            add_json(d, o, "quota", r ? r->blob : NULL);
            break;
        }
        case RK_USAGE: {   /* the agents' usage summed on the computer (core/usage/uquery.c's JSON as it is) */
            const ui_res *r = res_state(d, o, &k);
            add_str(d, o, "path", k.path);
            add_json(d, o, "usage", r ? r->blob : NULL);
            break;
        }
        case RK_CHANGES: view_changes(d, o, &k); break;
        case RK_DIFFFILE: view_diff(d, o, &k); break;
        case RK_FILEINDEX: key_id_rest(key, "files", &a, &rest); view_files(d, o, &k, rest); break;
        case RK_AGENTOPTS: {
            const ui_res *r = res_state(d, o, &k);
            if (!strcmp(key, "pick")) add_strn(d, o, "agent", r ? r->blob : NULL, r ? r->n : 0);
            else if (!strncmp(key, "slash:", 6)) view_slash(d, o, key, k.path + 5, r);
            else if (k.id) { yyjson_mut_obj_add_int(d, o, "thread", k.id); add_str(d, o, "agent", k.path); add_json(d, o, "options", r ? r->blob : NULL); }
            else { add_str(d, o, "agent", k.path); add_json(d, o, "options", r ? r->blob : NULL); }
            break;
        }
        case RK_BROWSE: view_browse(d, o, &k); break;
        case RK_TRANSLATION: {   /* {state (none, waiting, running, done, failed), text, error, cut, agent, model} as the core keeps it */
            const ui_res *r = res_state(d, o, &k);
            yyjson_mut_obj_add_int(d, o, "thread", k.id);
            yyjson_mut_obj_add_int(d, o, "seq", k.n);
            add_str(d, o, "lang", k.path);
            add_json(d, o, "tr", r ? r->blob : NULL);
            break;
        }
        case RK_BGOUT:   /* the end of a background task's output (YC_BGOUT_TAIL bytes, from a whole line), asked again each second */
        case RK_BGCMD: {   /* its command whole as its agent started it */
            const ui_res *r = res_state(d, o, &k);
            yyjson_mut_obj_add_int(d, o, "thread", k.id);
            add_str(d, o, "task", k.path);
            add_strn(d, o, "text", r ? r->blob : NULL, r ? r->n : 0);
            break;
        }
        default: break;
        }
    } else yyjson_mut_obj_add_str(d, o, "error", "ycc-view-unknown");
    size_t len = 0;
    yyjson_write_err werr;
    char *json = yyjson_mut_write_opts(d, 0, NULL, &len, &werr);
    yyjson_mut_doc_free(d);
    if (!json) {   /* (every string is made UTF-8 on its way in; should one not be, a document still comes, saying so) */
        json = yb_printf("{\"v\":%d,\"error\":\"ycc-view-unwritable\",\"detail\":%d}", YCC_VIEW_FORMAT, (int)werr.code);
        len = strlen(json);
    }
    *n = len;
    return json;
}

uint64_t ycc_view_use(const char *key) {
    long long a = 0, b = 0;
    yc_rkey k;
    if (!strcmp(key, "agents")) cmodel_use_agents(YC_PRIO_VISIBLE);
    else if (!strcmp(key, "bots")) return use_bots();
    else if (key_nums(key, "thread", 1, &a, &b)) cmodel_use_thread(a, YC_PRIO_VISIBLE);
    else if (key_nums(key, "page", 2, &a, &b)) cmodel_use_page(a, (int)b, YC_PRIO_VISIBLE);
    else if (key_nums(key, "rows", 2, &a, &b)) {   /* the pages its entries are on (and so the ones round them) */
        cmodel_use_page(a, (int)(b * YCC_ROWS / YC_PAGE_ITEMS), YC_PRIO_VISIBLE);
        cmodel_use_page(a, (int)(((b + 1) * YCC_ROWS - 1) / YC_PAGE_ITEMS), YC_PRIO_VISIBLE);
    }
    else if (key_nums(key, "item", 2, &a, &b)) {
        cmodel_use_item(a, (int)b, YC_PRIO_VISIBLE);
        const cm_thread *t = cmodel_thread(a);
        const cm_item *it = t ? cmodel_item(t, (int)b) : NULL;
        if (it && it->about) return now_sig(it->about);   /* (the conversation it is about: its card says how that does) */
    }
    else if (res_key(key, &k)) {
        uint64_t more = 0;
        if ((k.kind == RK_CHANGES || k.kind == RK_DIFFFILE) && k.n > 0) {   /* a turn's: in its other folders too */
            const ui_res *all = ui_res_use(ui_rkey(RK_TURNFOLDERS, k.id), YC_PRIO_VISIBLE);
            more = all->ver;
            turn_folder f[TURN_FOLDERS];
            int n = k.kind == RK_CHANGES ? turn_folders(k.id, k.n, f, TURN_FOLDERS) : 0;
            for (int i = 0; i < n; i++) more = more * 31 + ui_res_use((yc_rkey){ RK_CHANGES, f[i].row, YC_TURN_FOLDER, NULL }, YC_PRIO_VISIBLE)->ver;
            yc_rkey there;
            if (turn_diff(&k, &there)) k = there;
        }
        const ui_res *r = ui_res_use(k, YC_PRIO_VISIBLE);
        /* a background task's output grows: asked again each second while it shows (the window's rule; api.c builds a
         * frame each second while one is used) */
        if (k.kind == RK_BGOUT && r->state == RS_READY && !r->refreshing) {
            static double last;
            double now = yb_now();
            if (now - last >= 1.0) { last = now; ui_res_refresh(r->key); }
        }
        /* the signature: the version, the state and refreshing (an error or a refresh is a change to show too) */
        return (more << 20) ^ (r->ver << 8) ^ ((uint64_t)r->state << 2) ^ ((uint64_t)(r->refreshing || r->retrying) << 1) ^ 1u;
    }
    return 0;
}

char *ycc_highlight_json(const char *lang, const char *code, size_t n, size_t *len) {
    doc *d = yyjson_mut_doc_new(NULL);
    if (!d) abort();
    val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "v", YCC_VIEW_FORMAT);
    const yb_language *l = lang && *lang ? yb_syn_find(lang) : NULL;
    if (!l && lang && *lang) {   /* a fence's word as a file's extension ("py", "ts", "sh") */
        char name[80];
        yb_snprintf(name, sizeof name, "x.%s", lang);
        l = yb_syn_detect(name);
    }
    if (!l) l = yb_syn_plain();
    add_str(d, o, "language", l->name);
    yyjson_mut_obj_add_bool(d, o, "truncated", colored_lines(d, o, l, code ? code : "", code ? n : 0, YCC_SNIPPET_LINES, YCC_SNIPPET_BYTES));
    size_t out = 0;
    char *json = yyjson_mut_write(d, 0, &out);
    yyjson_mut_doc_free(d);
    if (!json) { json = yb_printf("{\"v\":%d,\"error\":\"ycc-view-unwritable\"}", YCC_VIEW_FORMAT); out = strlen(json); }
    *len = out;
    return json;
}
