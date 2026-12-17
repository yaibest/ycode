#include "client/views.h"
#include "client/model.h"
#include "client/store.h"
#include "base/util.h"
#include "proto/envroute.h"
#include "proto/items.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static char link_status[200] = "";
static bool link_failed;
static char link_env[YCC_ENV_ID] = "";

void ycc_views_link(const char *status, bool failed, const char *env) {
    yc_snprintf(link_status, sizeof link_status, "%s", status ? status : "");
    link_failed = failed;
    yc_snprintf(link_env, sizeof link_env, "%s", env ? env : "");
}

typedef yyjson_mut_doc doc;
typedef yyjson_mut_val val;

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
    yc_buf b = { 0 };
    yc_buf_append(&b, s, at);
    while (at < n) {
        k = utf8_char((const unsigned char *)s + at, n - at);
        if (k) yc_buf_append(&b, s + at, k), at += k;
        else yc_buf_append(&b, "\xEF\xBF\xBD", 3), at++;
    }
    *out_n = b.len;
    return yc_buf_take(&b);
}

static void add_strn(doc *d, val *o, const char *k, const char *s, size_t n) {
    if (!s) { yyjson_mut_obj_add_null(d, o, k); return; }
    size_t fn = 0;
    char *fixed = utf8_fixed(s, n, &fn);
    if (fixed) { yyjson_mut_obj_add_strncpy(d, o, k, fixed, fn); free(fixed); }
    else yyjson_mut_obj_add_strncpy(d, o, k, s, n);
}

static void add_str(doc *d, val *o, const char *k, const char *s) { add_strn(d, o, k, s, s ? strlen(s) : 0); }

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
        if (yc_route_direct(e->route, host, sizeof host, &port, psk)) { kind = "direct"; yc_snprintf(addr, sizeof addr, "%s:%d", host, port); }   /* (never the key) */
        else if (yc_route_npf(e->route, pid, &number)) { kind = "platform"; yc_snprintf(addr, sizeof addr, "%llu", number); }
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
    const cm_project **ps = malloc((size_t)(n ? n : 1) * sizeof *ps);
    if (!ps) abort();
    for (int i = 0; i < n; i++) ps[i] = cmodel_project_at(i);
    yc_qsort(ps, (size_t)n, sizeof *ps, by_order);
    val *arr = yyjson_mut_obj_add_arr(d, o, "projects");
    for (int i = 0; i < n; i++) {
        const cm_project *p = ps[i];
        val *x = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, x, "id", p->id);
        add_str(d, x, "name", p->name);
        add_str(d, x, "path", p->path);
        add_str(d, x, "tile", p->tile);
        yyjson_mut_obj_add_int(d, x, "running", p->running);
        yyjson_mut_obj_add_int(d, x, "waiting", p->waiting);
        yyjson_mut_obj_add_int(d, x, "review", p->review);
        yyjson_mut_obj_add_int(d, x, "errors", p->errors);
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

static void thread_fields(doc *d, val *x, const cm_thread *t) {
    yyjson_mut_obj_add_int(d, x, "id", t->id);
    yyjson_mut_obj_add_int(d, x, "project", t->project);
    add_str(d, x, "title", t->title);
    add_str(d, x, "agent", t->agent);
    yyjson_mut_obj_add_str(d, x, "status", status_name(t->status));
    add_str(d, x, "error", t->error);
    add_str(d, x, "branch", t->branch);
    yyjson_mut_obj_add_bool(d, x, "worktree", t->worktree && *t->worktree);
    yyjson_mut_obj_add_int(d, x, "updated", t->saved);
    yyjson_mut_obj_add_int(d, x, "pending", t->pending);
    yyjson_mut_obj_add_int(d, x, "items", t->item_count);
    yyjson_mut_obj_add_int(d, x, "turns", t->turns);
    yyjson_mut_obj_add_uint(d, x, "started_ms", t->started_ms);
    yyjson_mut_obj_add_bool(d, x, "unseen", t->unseen);
    yyjson_mut_obj_add_bool(d, x, "auto_approve", t->auto_approve);
    yyjson_mut_obj_add_bool(d, x, "pinned", t->pinned);
    yyjson_mut_obj_add_bool(d, x, "archived", t->archived);
    yyjson_mut_obj_add_int(d, x, "snooze_until", t->snooze_until);
    if (t->ask_seq > 0) {
        val *a = yyjson_mut_obj_add_obj(d, x, "ask");
        yyjson_mut_obj_add_int(d, a, "seq", t->ask_seq);
        add_str(d, a, "title", t->ask_title);
        add_json(d, a, "options", t->ask_options);
        add_str(d, a, "detail", t->ask_detail);
    } else yyjson_mut_obj_add_null(d, x, "ask");
}

static int by_updated(const void *a, const void *b) {
    const cm_thread *x = *(const cm_thread *const *)a, *y = *(const cm_thread *const *)b;
    return x->saved != y->saved ? (x->saved > y->saved ? -1 : 1) : (x->id > y->id ? -1 : x->id < y->id);
}

static void view_threads(doc *d, val *o, long long project) {
    int n = cmodel_thread_count(), k = 0;
    const cm_thread **ts = malloc((size_t)(n ? n : 1) * sizeof *ts);
    if (!ts) abort();
    for (int i = 0; i < n; i++) {
        const cm_thread *t = cmodel_thread_at(i);
        if (t->project == project && !t->parent) ts[k++] = t;
    }
    yc_qsort(ts, (size_t)k, sizeof *ts, by_updated);
    yyjson_mut_obj_add_int(d, o, "project", project);
    val *arr = yyjson_mut_obj_add_arr(d, o, "threads");
    int shown = k < YCC_THREADS_LISTED ? k : YCC_THREADS_LISTED;
    for (int i = 0; i < shown; i++) thread_fields(d, yyjson_mut_arr_add_obj(d, arr), ts[i]);
    yyjson_mut_obj_add_int(d, o, "more", k - shown);
    free(ts);
}

static void view_thread(doc *d, val *o, long long id) {
    const cm_thread *t = cmodel_thread(id);
    if (!t) { yyjson_mut_obj_add_str(d, o, "error", "ycc-thread-unknown"); return; }
    thread_fields(d, o, t);
    yyjson_mut_obj_add_bool(d, o, "force_stop", t->force_stop);
    yyjson_mut_obj_add_bool(d, o, "indexed", t->indexed);
    yyjson_mut_obj_add_int(d, o, "count", t->indexed ? t->nitems : 0);
    yyjson_mut_obj_add_int(d, o, "page_items", YC_PAGE_ITEMS);
    yyjson_mut_obj_add_int(d, o, "last_seq", t->indexed && t->nitems ? t->items[t->nitems - 1].seq : 0);
    add_json(d, o, "configs", t->configs);
    add_json(d, o, "queue", t->queue);
    yyjson_mut_obj_add_bool(d, o, "queue_held", t->queue_held);
    val *u = yyjson_mut_obj_add_obj(d, o, "usage");
    yyjson_mut_obj_add_int(d, u, "tokens", t->used_tokens);
    yyjson_mut_obj_add_int(d, u, "context", t->context);
    add_str(d, u, "cost", t->cost);
}

static void view_page(doc *d, val *o, long long id, long long p) {
    const cm_thread *t = cmodel_thread(id);
    yyjson_mut_obj_add_int(d, o, "thread", id);
    yyjson_mut_obj_add_int(d, o, "page", p);
    val *arr = yyjson_mut_obj_add_arr(d, o, "entries");
    if (!t || !t->indexed || p < 0) return;
    for (long long i = p * YC_PAGE_ITEMS; i < (p + 1) * YC_PAGE_ITEMS && i < t->nitems; i++) {
        const cm_item *it = &t->items[i];
        val *x = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, x, "seq", it->seq);
        yyjson_mut_obj_add_int(d, x, "kind", it->kind);
        yyjson_mut_obj_add_int(d, x, "status", it->status);
        yyjson_mut_obj_add_int(d, x, "resolved", it->resolved);
    }
}

static void view_item(doc *d, val *o, long long id, long long seq) {
    const cm_thread *t = cmodel_thread(id);
    const cm_item *it = t ? cmodel_item(t, (int)seq) : NULL;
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
    if (!it->loaded) return;
    add_strn(d, o, "text", it->text.p ? it->text.p : "", it->text.len);
    add_str(d, o, "title", it->title);
    add_str(d, o, "input", it->input);
    add_str(d, o, "output", it->output);
    add_json(d, o, "detail", it->detail);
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

char *ycc_view_build(const char *key, size_t *n) {
    doc *d = yyjson_mut_doc_new(NULL);
    if (!d) abort();
    val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "v", YCC_VIEW_FORMAT);
    long long a = 0, b = 0;
    if (!strcmp(key, "app")) view_app(d, o);
    else if (!strcmp(key, "envs")) view_envs(d, o);
    else if (!strcmp(key, "projects")) view_projects(d, o);
    else if (!strcmp(key, "agents")) add_json(d, o, "agents", cmodel_app()->agents);
    else if (key_nums(key, "threads", 1, &a, &b)) view_threads(d, o, a);
    else if (key_nums(key, "thread", 1, &a, &b)) view_thread(d, o, a);
    else if (key_nums(key, "page", 2, &a, &b)) view_page(d, o, a, b);
    else if (key_nums(key, "item", 2, &a, &b)) view_item(d, o, a, b);
    else yyjson_mut_obj_add_str(d, o, "error", "ycc-view-unknown");
    size_t len = 0;
    char *json = yyjson_mut_write(d, 0, &len);
    yyjson_mut_doc_free(d);
    if (!json) abort();
    *n = len;
    return json;
}

void ycc_view_use(const char *key) {
    long long a = 0, b = 0;
    if (!strcmp(key, "agents")) cmodel_use_agents(YC_PRIO_VISIBLE);
    else if (key_nums(key, "thread", 1, &a, &b)) cmodel_use_thread(a, YC_PRIO_VISIBLE);
    else if (key_nums(key, "page", 2, &a, &b)) cmodel_use_page(a, (int)b, YC_PRIO_VISIBLE);
    else if (key_nums(key, "item", 2, &a, &b)) cmodel_use_item(a, (int)b, YC_PRIO_VISIBLE);
}
