#include "client/model.h"
#include "client/owntool.h"
#define YCC_CMDS_MAX (256u << 10)   /* a session's "/" commands kept at most (JSON, not cut): past it none, its agent's last list shown */
#define YCC_BG_MAX (64u << 10)   /* a summary's background lines kept at most (the core sends far less): past it cut */
#include "client/res.h"
#include "proto/items.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static cm_project *projects[YCC_PROJECTS];
static int nprojects;
static cm_thread *threads[YCC_THREADS];
static int nthreads;
static cm_app app;
static cm_stats st;
static unsigned long tick = 1;   /* cmodel_trim's: items used since the last trim keep their content */

/* per item, beside cm_item: the tick it was last used in (the public struct stays what views read) */
typedef struct { unsigned long used; } item_use;
typedef struct { cm_thread *t; item_use *use; int stale_page; uint64_t stale_ver; } thread_x;
static thread_x xs[YCC_THREADS];   /* parallel to threads[] */

static char dirty[YCC_DIRTY][YCC_KEY];
static int ndirty;
static bool all_dirty;

void cmodel_dirty(const char *key) {
    if (all_dirty) return;
    for (int i = 0; i < ndirty; i++) if (!strcmp(dirty[i], key)) return;
    if (ndirty == YCC_DIRTY) { all_dirty = true; st.dirty_overflows++; return; }
    yb_snprintf(dirty[ndirty++], YCC_KEY, "%s", key);
}

static void dirtyf(const char *fmt, long long a, long long b) {
    char k[YCC_KEY];
    yb_snprintf(k, sizeof k, fmt, a, b);
    cmodel_dirty(k);
}

void cmodel_dirty_term(int64_t root, int idx) { dirtyf("term:%lld:%lld", (long long)root, idx); }

/* exact, or an entry "prefix*" */
bool cmodel_is_dirty(const char *key) {
    if (all_dirty) return true;
    if (!strncmp(key, "rows:", 5)) {   /* (rows:<id>:<n>, the app's smaller pieces of the index: dirty with any of its pages) */
        char pre[48];
        size_t idn = strcspn(key + 5, ":");
        yb_snprintf(pre, sizeof pre, "page:%.*s:", (int)(idn < 30 ? idn : 30), key + 5);
        size_t pn = strlen(pre);
        for (int i = 0; i < ndirty; i++) if (!strncmp(dirty[i], pre, pn)) return true;
    }
    for (int i = 0; i < ndirty; i++) {
        size_t n = strlen(dirty[i]);
        if (n && dirty[i][n - 1] == '*' ? !strncmp(dirty[i], key, n - 1) : !strcmp(dirty[i], key)) return true;
    }
    return false;
}

void cmodel_dirty_clear(void) { ndirty = 0; all_dirty = false; }

static void item_unload(cm_item *it) {
    yb_buf_free(&it->text);
    free(it->title); free(it->input); free(it->output); free(it->detail);
    it->title = it->input = it->output = it->detail = NULL;
    it->loaded = false;
}

/* what a tool's row is, worked out once as its content comes (plan 25): its entry says it, and what it is about is watched */
static void item_own(cm_thread *t, cm_item *it) {
    bool was = it->handed;
    it->own = it->kind == IT_TOOL ? (unsigned char)yc_own_tool_of(it->title, it->detail) : 0;
    it->handed = it->kind == IT_TOOL && yc_own_hands_out(it->text.p, it->text.len, it->own, it->detail);
    it->about = 0;
    if (it->own) {
        static yc_own o;
        if (yc_own_read(it->title, it->input, it->output, it->detail, &o)) it->about = o.thread;
    }
    if (was != it->handed) dirtyf("page:%lld:*", (long long)t->id, 0);   /* (a run may begin on another page) */
}

static void items_free(cm_thread *t, thread_x *x) {
    for (int i = 0; i < t->nitems; i++) item_unload(&t->items[i]);
    free(t->items);
    free(x->use);
    t->items = NULL;
    x->use = NULL;
    t->nitems = 0;
    t->indexed = false;
}

static void thread_free(int i) {
    cm_thread *t = threads[i];
    items_free(t, &xs[i]);
    free(t->title); free(t->agent); free(t->branch); free(t->worktree); free(t->error);
    free(t->ask_title); free(t->ask_options); free(t->ask_detail); free(t->configs); free(t->cost); free(t->queue); free(t->bg); free(t->cmds); free(t->wt_error); free(t->agent_next); free(t->agent_next_model);
    free(t);
}

static cm_bot bots[YCC_BOTS];
static int nbots;

static void members_free(cm_project *p) {
    for (int i = 0; i < p->nmembers; i++) free(p->members[i].name);
    free(p->members);
    p->members = NULL;
    p->nmembers = 0;
}
static void project_free(cm_project *p) { members_free(p); free(p->name); free(p->path); free(p->tile); free(p); }

void cmodel_reset(void) {
    for (int i = 0; i < nprojects; i++) project_free(projects[i]);
    for (int i = 0; i < nthreads; i++) thread_free(i);
    for (int i = 0; i < nbots; i++) free(bots[i].name);
    nprojects = nthreads = nbots = 0;
    memset(xs, 0, sizeof xs);
    free(app.hello);
    free(app.agents);
    free(app.settings);
    for (int i = 0; i < app.ntoasts; i++) free(app.toasts[i].text);
    for (int i = 0; i < app.nattached; i++) { free(app.attached[i].path); free(app.attached[i].why); }
    for (int i = 0; i < app.nsaved; i++) { free(app.saved[i].path); free(app.saved[i].why); }
    int link = app.link;
    memset(&app, 0, sizeof app);
    app.link = link;
    all_dirty = true;
}

int cmodel_project_count(void) { return nprojects; }
const cm_project *cmodel_project_at(int i) { return i >= 0 && i < nprojects ? projects[i] : NULL; }
int cmodel_bot_count(void) { return nbots; }
const cm_bot *cmodel_bot_at(int i) { return i >= 0 && i < nbots ? &bots[i] : NULL; }
int cmodel_thread_count(void) { return nthreads; }
const cm_thread *cmodel_thread_at(int i) { return i >= 0 && i < nthreads ? threads[i] : NULL; }
cm_app *cmodel_app(void) { return &app; }

static int project_index(int64_t id) {
    for (int i = 0; i < nprojects; i++) if (projects[i]->id == id) return i;
    return -1;
}

static int thread_index(int64_t id) {
    for (int i = 0; i < nthreads; i++) if (threads[i]->id == id) return i;
    return -1;
}

const cm_thread *cmodel_thread(int64_t id) { int i = thread_index(id); return i < 0 ? NULL : threads[i]; }

static cm_thread *thread_get(int64_t id, bool make) {
    int i = thread_index(id);
    if (i >= 0) return threads[i];
    if (!make || id <= 0) return NULL;
    if (nthreads == YCC_THREADS) { st.threads_dropped++; return NULL; }
    cm_thread *t = calloc(1, sizeof *t);
    if (!t) abort();
    t->id = id;
    xs[nthreads] = (thread_x){ t, NULL, -1, 0 };
    threads[nthreads++] = t;
    return t;
}

static thread_x *xof(const cm_thread *t) {
    for (int i = 0; i < nthreads; i++) if (threads[i] == t) return &xs[i];
    return NULL;
}

int cmodel_item_index(const cm_thread *t, int seq) {
    if (!t || !t->indexed) return -1;
    int lo = 0, hi = t->nitems - 1;   /* seq order */
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (t->items[mid].seq == seq) return mid;
        if (t->items[mid].seq < seq) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

const cm_item *cmodel_item(const cm_thread *t, int seq) { int i = cmodel_item_index(t, seq); return i < 0 ? NULL : &t->items[i]; }

static void dirty_thread(const cm_thread *t) {
    dirtyf("thread:%lld", (long long)t->id, 0);
    dirtyf("threads:%lld", (long long)t->project, 0);
    cmodel_dirty("inbox");
    cmodel_dirty("marked:*");
    cmodel_dirty("find:*");
}

static void loaded_count(void) {
    unsigned long n = 0;
    for (int i = 0; i < nthreads; i++) for (int k = 0; k < threads[i]->nitems; k++) n += threads[i]->items[k].loaded;
    if (n > st.items_loaded_peak) st.items_loaded_peak = n;
}

/* an item by seq in a thread's index; make: one past the end added (a new item). NULL: not indexed, or not there */
static cm_item *item_at(cm_thread *t, int seq, bool make, int *index) {
    int i = cmodel_item_index(t, seq);
    if (i >= 0 || !make || !t->indexed) { if (index) *index = i; return i < 0 ? NULL : &t->items[i]; }
    thread_x *x = xof(t);
    int at = t->nitems;
    while (at > 0 && t->items[at - 1].seq > seq) at--;
    cm_item *items = realloc(t->items, (size_t)(t->nitems + 1) * sizeof *items);
    item_use *use = realloc(x->use, (size_t)(t->nitems + 1) * sizeof *use);
    if (!items || !use) abort();
    memmove(&items[at + 1], &items[at], (size_t)(t->nitems - at) * sizeof *items);
    memmove(&use[at + 1], &use[at], (size_t)(t->nitems - at) * sizeof *use);
    memset(&items[at], 0, sizeof *items);
    use[at].used = tick;
    items[at].seq = seq;
    t->items = items;
    x->use = use;
    t->nitems++;
    if (index) *index = at;
    dirtyf("page:%lld:*", (long long)t->id, 0);   /* the entries after it moved */
    return &items[at];
}

/* ---- the resources ---- */

/* RK_ITEMS: the index. Items still there keep their content unless the entry is newer */
static void items_changed(const ui_res *r) {
    int ti = thread_index(r->key.id);
    if (ti < 0) return;
    cm_thread *t = threads[ti];
    thread_x *x = &xs[ti];
    int n = yc_index_count(r->n);
    cm_item *items = calloc((size_t)(n ? n : 1), sizeof *items);
    item_use *use = calloc((size_t)(n ? n : 1), sizeof *use);
    if (!items || !use) abort();
    int j = 0;
    for (int i = 0; i < n; i++) {
        yc_index_entry e;
        yc_index_get(r->blob, r->n, i, &e);
        cm_item *it = &items[i];
        while (j < t->nitems && t->items[j].seq < e.seq) item_unload(&t->items[j++]);
        if (j < t->nitems && t->items[j].seq == e.seq) {
            cm_item *old = &t->items[j];
            use[i] = x->use[j];
            j++;
            if (old->loaded && old->ver >= e.ver) { *it = *old; continue; }
            item_unload(old);
            it->handed = old->handed; it->own = old->own; it->about = old->about;   /* (till its content comes again) */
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
    while (j < t->nitems) item_unload(&t->items[j++]);
    free(t->items);
    free(x->use);
    t->items = items;
    x->use = use;
    t->nitems = n;
    t->indexed = true;
    dirtyf("thread:%lld", (long long)t->id, 0);
    dirtyf("page:%lld:*", (long long)t->id, 0);
    dirtyf("item:%lld:*", (long long)t->id, 0);
}

static void items_dropped(const ui_res *r) {
    int ti = thread_index(r->key.id);
    if (ti < 0) return;
    items_free(threads[ti], &xs[ti]);
    dirtyf("thread:%lld", (long long)r->key.id, 0);
}

typedef struct { yc_page_item *it; int n; } page;

static void *page_decode(const ui_res *r) {
    page *pg = calloc(1, sizeof *pg);
    if (!pg) abort();
    pg->it = calloc(YC_PAGE_ITEMS, sizeof *pg->it);
    if (!pg->it) abort();
    size_t at = 0;
    while (pg->n < YC_PAGE_ITEMS && yc_page_next(r->blob, r->n, &at, &pg->it[pg->n])) pg->n++;
    return pg;
}

static void page_free(void *data) {
    page *pg = data;
    free(pg->it);
    free(pg);
}

/* a page's items into the thread's where theirs is not newer; true: one is older than what is known, or not on it: the page
 * is of when the thread had fewer (ask again) */
static bool page_fill(cm_thread *t, int p, const page *pg) {
    bool stale = false;
    for (int k = 0; k < pg->n; k++) {
        int i = p * YC_PAGE_ITEMS + k;
        if (i >= t->nitems) break;
        cm_item *it = &t->items[i];
        const yc_page_item *q = &pg->it[k];
        if (it->seq != q->e.seq) { stale = true; continue; }
        if (it->loaded && it->ver >= q->e.ver) continue;
        if (q->e.ver < it->ver) { stale = true; continue; }
        item_unload(it);
        yb_buf_append(&it->text, q->text ? q->text : "", q->text ? q->text_n : 0);
        it->title = yb_strdup(q->title);
        it->input = yb_strdup(q->input);
        it->output = yb_strdup(q->output);
        it->detail = yb_strdup(q->detail);
        it->kind = q->e.kind;
        it->status = q->e.status;
        it->resolved = q->e.resolved;
        it->ver = q->e.ver;
        it->text_len = (uint32_t)it->text.len;
        it->lines = q->e.lines;
        it->out_full = q->e.out_full;
        it->loaded = true;
        item_own(t, it);
        if (it->seq == t->ask_seq || it->own) dirtyf("thread:%lld", (long long)t->id, 0);   /* (a request's arguments may be there only) */
        dirtyf("item:%lld:%lld", (long long)t->id, it->seq);
        dirtyf("page:%lld:%lld", (long long)t->id, (long long)p);   /* (its runs count the kinds the content says) */
    }
    for (int i = p * YC_PAGE_ITEMS + pg->n; i < (p + 1) * YC_PAGE_ITEMS && i < t->nitems && !stale; i++) stale = !t->items[i].loaded;
    return stale;
}

static void page_changed(const ui_res *r) {
    int ti = thread_index(r->key.id);
    if (ti >= 0 && r->data && threads[ti]->indexed) page_fill(threads[ti], r->key.n, r->data);
    loaded_count();
}

static void agents_changed(const ui_res *r) {
    free(app.agents);
    app.agents = r->blob ? yb_strndup(r->blob, r->n) : NULL;
    cmodel_dirty("agents");
}

void cmodel_res_kinds(void) {
    ui_res_kind_set(RK_ITEMS, &(ui_res_kind){ .changed = items_changed, .dropped = items_dropped });
    ui_res_kind_set(RK_PAGE, &(ui_res_kind){ .decode = page_decode, .free_data = page_free, .changed = page_changed });
    ui_res_kind_set(RK_AGENTS, &(ui_res_kind){ .changed = agents_changed });
}

/* a thread opened: its index, and its last page with it (it opens at its end) at the prefetch priority, so the index
 * goes first: the count is the summary's, so the page is asked with the index, not one round trip after it (a slow
 * link's second). (Both last pages at the index's priority made the index itself late: a page of long outputs is far
 * bigger than an index; measured, docs/mobile.md) */
void cmodel_use_thread(int64_t id, int prio) {
    int ti = thread_index(id);
    if (ti < 0) return;
    ui_res_use(ui_rkey(RK_ITEMS, id), prio);
    const cm_thread *t = threads[ti];
    int n = t->indexed ? t->nitems : t->item_count;
    if (n <= 0) return;
    (void)prio;
    ui_res_use((yc_rkey){ RK_PAGE, id, (n - 1) / YC_PAGE_ITEMS, NULL }, YC_PRIO_PREFETCH);
}

void cmodel_use_agents(int prio) {
    const ui_res *r = ui_res_use(ui_rkey(RK_AGENTS, 0), prio);
    if (r->state == RS_READY && !app.agents && r->blob) agents_changed(r);
}

void cmodel_use_page(int64_t id, int p, int prio) {
    int ti = thread_index(id);
    if (ti < 0) return;
    cm_thread *t = threads[ti];
    thread_x *x = &xs[ti];
    ui_res_use(ui_rkey(RK_ITEMS, id), prio);
    if (!t->indexed || p < 0 || p * YC_PAGE_ITEMS >= t->nitems) return;
    bool missing = false;
    for (int i = p * YC_PAGE_ITEMS; i < (p + 1) * YC_PAGE_ITEMS && i < t->nitems; i++) {
        x->use[i].used = tick;
        missing |= !t->items[i].loaded;
    }
    const ui_res *r = ui_res_use((yc_rkey){ RK_PAGE, id, p, NULL }, prio);
    /* the pages on either side, before they are scrolled to (the window asks a screen more): there when they show */
    int npages = (t->nitems + YC_PAGE_ITEMS - 1) / YC_PAGE_ITEMS;
    if (p > 0) ui_res_use((yc_rkey){ RK_PAGE, id, p - 1, NULL }, YC_PRIO_PREFETCH);
    if (p + 1 < npages) ui_res_use((yc_rkey){ RK_PAGE, id, p + 1, NULL }, YC_PRIO_PREFETCH);
    if (!missing || !r->data || !page_fill(t, p, r->data) || r->refreshing) return;
    /* older than the index: asked again once; the same version back means the index does not fit: it comes again */
    if (x->stale_page == p && x->stale_ver == r->ver && x->stale_ver) {
        x->stale_page = -1;
        x->stale_ver = 0;
        ui_res_resync(ui_rkey(RK_ITEMS, id));
        return;
    }
    x->stale_page = p;
    x->stale_ver = r->ver;
    ui_res_refresh(r->key);
}

void cmodel_use_item(int64_t id, int seq, int prio) {
    const cm_thread *t = cmodel_thread(id);
    if (!t) return;
    int i = cmodel_item_index(t, seq);
    if (i < 0) { ui_res_use(ui_rkey(RK_ITEMS, id), prio); return; }   /* (the index first) */
    cmodel_use_page(id, i / YC_PAGE_ITEMS, prio);
}

/* the content of items not used since the last trim goes (its page's copy stays in res' cache, within its budget) */
void cmodel_trim(void) {
    for (int ti = 0; ti < nthreads; ti++) {
        cm_thread *t = threads[ti];
        for (int i = 0; i < t->nitems; i++)
            if (t->items[i].loaded && xs[ti].use[i].used < tick) { item_unload(&t->items[i]); }
    }
    tick++;
}

/* ---- the events ---- */

static void toast(const char *text, int tone) {
    if (app.ntoasts == YCC_TOASTS) { free(app.toasts[0].text); memmove(&app.toasts[0], &app.toasts[1], (YCC_TOASTS - 1) * sizeof app.toasts[0]); app.ntoasts--; }
    cm_toast *x = &app.toasts[app.ntoasts++];
    x->id = ++app.toast_next;
    x->tone = tone;
    x->text = yb_strdup(text ? text : "");
    cmodel_dirty("app");
}

void cmodel_apply(const yc_msg *m) {
    st.events++;
    switch (m->kind) {
    case EV_PROJECT: {
        int i = project_index(m->project);
        cm_project *p;
        if (i >= 0) p = projects[i];
        else {
            if (nprojects == YCC_PROJECTS || m->project <= 0) { st.projects_dropped++; break; }
            p = calloc(1, sizeof *p);
            if (!p) abort();
            p->id = m->project;
            projects[nprojects++] = p;
        }
        yb_replace(&p->name, m->s1);
        yb_replace(&p->path, m->s2);
        yb_replace(&p->tile, m->s3);
        p->root = m->i1;
        p->order = m->i3;
        p->group = m->seq == 1;
        cmodel_dirty("projects");
        cmodel_dirty("inbox");   /* (its threads show its name) */
        break;
    }
    case EV_GROUP: {   /* a line each: "id \t name" */
        int i = project_index(m->project);
        if (i < 0) break;
        cm_project *p = projects[i];
        members_free(p);
        p->members = calloc(YC_GROUP_MEMBERS, sizeof *p->members);
        if (!p->members) abort();
        for (const char *s = m->blob, *end = s ? s + m->nblob : NULL; s && s < end && p->nmembers < YC_GROUP_MEMBERS;) {
            const char *nl = memchr(s, '\n', (size_t)(end - s)), *stop = nl ? nl : end, *tab = memchr(s, '\t', (size_t)(stop - s));
            int64_t id = 0;
            for (const char *c = s; tab && c < tab && *c >= '0' && *c <= '9' && id < INT64_MAX / 10 - 9; c++) id = id * 10 + (*c - '0');
            if (tab && id > 0) p->members[p->nmembers++] = (cm_member){ id, yb_strndup(tab + 1, (size_t)(stop - tab - 1)) };
            s = stop + 1;
        }
        cmodel_dirty("projects");
        break;
    }
    case EV_PROJECT_GONE: {
        int i = project_index(m->project);
        if (i < 0) break;
        project_free(projects[i]);
        memmove(&projects[i], &projects[i + 1], (size_t)(nprojects - i - 1) * sizeof projects[0]);
        nprojects--;
        cmodel_dirty("projects");
        cmodel_dirty("inbox");
        dirtyf("threads:%lld", (long long)m->project, 0);
        break;
    }
    case EV_BOT: {
        int i = 0;
        while (i < nbots && bots[i].id != (int64_t)m->ver) i++;
        if (i == nbots) {
            if (nbots == YCC_BOTS || (int64_t)m->ver <= 0) { st.bots_dropped++; break; }
            bots[nbots++] = (cm_bot){ .id = (int64_t)m->ver };
        }
        cm_bot *b = &bots[i];
        cm_bot was = *b;
        bool renamed = strcmp(b->name ? b->name : "", m->s1 ? m->s1 : "") != 0;
        b->project = m->project;
        b->shown = (m->i3 & 4) != 0;
        b->memory = m->i3 >> 8 & 255;
        b->asks = m->seq >> 8 & 255;   /* (an older core: 0, and nothing of it shows) */
        b->stopped = m->seq >> 16 & 255;
        if (renamed) yb_replace(&b->name, m->s1);
        /* (it comes with each summary of its threads: written out only for what shows) */
        if (renamed || was.shown != b->shown || was.memory != b->memory || was.asks != b->asks || was.stopped != b->stopped) cmodel_dirty("bots");
        break;
    }
    case EV_BOT_GONE:
        for (int i = 0; i < nbots; i++) if (bots[i].id == (int64_t)m->ver) {
            free(bots[i].name);
            memmove(&bots[i], &bots[i + 1], (size_t)(nbots - i - 1) * sizeof bots[0]);
            nbots--;
            cmodel_dirty("bots");
            break;
        }
        break;
    case EV_PROJECT_SUMMARY: {
        int i = project_index(m->project);
        if (i < 0) break;
        cm_project *p = projects[i];
        p->running = m->i1;
        p->waiting = m->i2;
        p->review = m->i3;
        p->errors = m->seq;
        cmodel_dirty("projects");
        cmodel_dirty("inbox");   /* (its projects' groups show the counts) */
        break;
    }
    case EV_THREAD: {
        cm_thread *t = thread_get(m->thread, true);
        if (!t) break;
        if (t->project && t->project != m->project) dirtyf("threads:%lld", (long long)t->project, 0);
        t->project = m->project;
        yb_replace(&t->title, m->s1);
        yb_replace(&t->agent, m->s2);
        yb_replace(&t->branch, m->s3);
        yb_replace(&t->worktree, m->s4);
        t->status = m->i1;
        t->saved = (uint32_t)m->i2;
        t->root = m->i3;
        t->parent = (int64_t)m->ver;
        t->parent_seq = m->seq;
        t->by = (int64_t)m->base;
        if (t->parent) {   /* a sub-agent's conversation: its parent's view (its activity) and its row point to it */
            dirtyf("thread:%lld", t->parent, 0);
            dirtyf("item:%lld:%lld", t->parent, t->parent_seq);
        }
        dirty_thread(t);
        break;
    }
    case EV_THREAD_GONE: {
        int i = thread_index(m->thread);
        if (i < 0) break;
        dirty_thread(threads[i]);
        dirtyf("page:%lld:*", (long long)m->thread, 0);
        dirtyf("item:%lld:*", (long long)m->thread, 0);
        thread_free(i);
        memmove(&threads[i], &threads[i + 1], (size_t)(nthreads - i - 1) * sizeof threads[0]);
        memmove(&xs[i], &xs[i + 1], (size_t)(nthreads - i - 1) * sizeof xs[0]);
        nthreads--;
        memset(&xs[nthreads], 0, sizeof xs[0]);
        break;
    }
    case EV_STATUS: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        bool was = t->status == TH_RUNNING || t->status == TH_STARTING;
        t->status = m->i1;
        yb_replace(&t->error, m->s1);
        t->force_stop = m->i2 != 0;
        dirty_thread(t);
        if (was != (t->status == TH_RUNNING || t->status == TH_STARTING) && t->nitems)   /* the last page's turn end comes or goes */
            dirtyf("page:%lld:%lld", (long long)t->id, (long long)((t->nitems - 1) / YC_PAGE_ITEMS));
        break;
    }
    case EV_SUMMARY: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        t->pending = m->i1;
        t->item_count = m->i2;
        t->turns = m->i3;
        t->started_ms = m->ver;
        t->unseen = (m->base & YC_SUMMARY_UNSEEN) != 0;
        t->auto_approve = (m->base & YC_SUMMARY_AUTO) != 0;
        t->ask_seq = m->seq;
        yb_replace(&t->ask_title, m->s1);
        yb_replace(&t->ask_options, m->s2);
        yb_replace(&t->ask_detail, m->s3);
        yc_review_get(m->s4, &t->review);
        free(t->bg);   /* (at most YC_BG_TASKS + YC_BG_ENDED + YC_SUBAGENTS lines: the core's bounds) */
        t->bg = m->blob && m->nblob ? yb_strndup(m->blob, m->nblob < YCC_BG_MAX ? m->nblob : YCC_BG_MAX) : NULL;
        dirty_thread(t);
        break;
    }
    case EV_AGENT_NEXT: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        yb_replace(&t->agent_next, m->s1 && *m->s1 ? m->s1 : NULL);
        yb_replace(&t->agent_next_model, m->s1 && *m->s1 && m->s2 && *m->s2 ? m->s2 : NULL);
        dirty_thread(t);
        break;
    }
    case EV_WORKTREE: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        t->wt_state = m->i1;
        t->wt_merging = m->i2 == 1;
        yb_replace(&t->wt_error, m->s1);
        dirty_thread(t);
        break;
    }
    case EV_CHECKPOINTS: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        t->can_revert = (m->i2 & YC_REVERT_NATIVE) != 0;
        t->can_restart = (m->i2 & YC_REVERT_FRESH) != 0;
        t->handoff_turn = m->i3;
        dirtyf("thread:%lld", (long long)t->id, 0);
        break;
    }
    case EV_COMMANDS: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        free(t->cmds);
        t->cmds = m->s1 && strlen(m->s1) <= YCC_CMDS_MAX ? yb_strdup(m->s1) : NULL;
        dirtyf("slash:%lld:*", (long long)t->id, 0);
        break;
    }
    case EV_MARKS: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        t->pinned = m->i1 != 0;
        t->archived = m->i2 != 0;
        t->snooze_until = (int64_t)m->ver;
        dirty_thread(t);
        break;
    }
    case EV_CONFIG: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        yb_replace(&t->configs, m->s1);
        dirtyf("thread:%lld", (long long)t->id, 0);
        break;
    }
    case EV_USAGE: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        t->used_tokens = m->i1;
        t->context = m->i2;
        yb_replace(&t->cost, m->s1);
        dirtyf("thread:%lld", (long long)t->id, 0);
        break;
    }
    case EV_QUEUE: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t) break;
        yb_replace(&t->queue, m->s1);
        t->queue_held = m->i1 != 0;
        dirtyf("thread:%lld", (long long)t->id, 0);
        break;
    }
    case EV_ITEM: {
        cm_thread *t = thread_get(m->thread, false);
        int at = -1;
        cm_item *it = t ? item_at(t, m->seq, true, &at) : NULL;
        if (!it) break;
        bool entry = it->kind != m->i1 || it->status != m->i2 || it->resolved != m->i3 || !it->ver;
        item_unload(it);
        it->kind = m->i1;
        it->status = m->i2;
        it->resolved = m->i3;
        yb_buf_puts(&it->text, m->s1 ? m->s1 : "");
        it->title = yb_strdup(m->s2);
        it->input = yb_strdup(m->s3);
        it->output = yb_strdup(m->s4);
        it->detail = m->blob && m->nblob ? yb_strndup(m->blob, m->nblob) : NULL;
        it->out_full = (uint32_t)m->base;
        it->ver = m->ver;
        it->text_len = (uint32_t)it->text.len;
        it->lines = yc_count_lines(it->text.p, it->text.len);
        it->loaded = true;
        item_own(t, it);
        xof(t)->use[at].used = tick;
        ui_res_note_ver(ui_rkey(RK_ITEMS, t->id), m->ver);
        dirtyf("item:%lld:%lld", (long long)t->id, m->seq);
        if (entry) dirtyf("page:%lld:%lld", (long long)t->id, at / YC_PAGE_ITEMS);
        dirtyf("thread:%lld", (long long)t->id, 0);
        loaded_count();
        break;
    }
    case EV_APPEND: {
        cm_thread *t = thread_get(m->thread, false);
        cm_item *it = t ? item_at(t, m->seq, false, NULL) : NULL;
        if (it && m->s1) {
            size_t n = strlen(m->s1);
            if (it->loaded) yb_buf_append(&it->text, m->s1, n);
            it->text_len += (uint32_t)n;
            it->lines += yc_count_lines(m->s1, n);
            it->ver = m->ver;
            dirtyf("item:%lld:%lld", (long long)t->id, m->seq);
        }
        if (t) ui_res_note_ver(ui_rkey(RK_ITEMS, t->id), m->ver);
        break;
    }
    case EV_TRUNCATE: {
        cm_thread *t = thread_get(m->thread, false);
        if (!t || !t->indexed) break;
        int keep = 0;
        while (keep < t->nitems && t->items[keep].seq < m->seq) keep++;
        for (int i = keep; i < t->nitems; i++) item_unload(&t->items[i]);
        t->nitems = keep;
        ui_res_note_ver(ui_rkey(RK_ITEMS, t->id), m->ver);
        dirtyf("thread:%lld", (long long)t->id, 0);
        dirtyf("page:%lld:*", (long long)t->id, 0);
        dirtyf("item:%lld:*", (long long)t->id, 0);
        break;
    }
    case EV_TOAST: toast(m->s1, m->i1); break;
    case EV_SETTINGS:
        yb_replace(&app.settings, m->s1);
        cmodel_dirty("settings");
        break;
    case EV_HELLO:
        if (m->i1) {
            yb_replace(&app.hello, m->s1);
            /* a new core counts its items' versions from 1 again: what is held keeps its content but not its version, or the
             * new core's (an approval it found expired, a tool it found cut off) would lose to it. The pages kept go: they say
             * the old versions, and one put in while the new page is on its way would win over that (ui/model.c does the same) */
            if (app.epoch && m->ver != app.epoch) {
                for (int i = 0; i < nthreads; i++) {
                    for (int k = 0; k < threads[i]->nitems; k++) threads[i]->items[k].ver = 0;
                    xs[i].stale_ver = 0;
                }
                ui_res_drop_copies(RK_PAGE);
            }
            app.epoch = m->ver;
            cmodel_dirty("app");
        }
        break;
    case EV_LINK:
        app.link = m->i1;
        if (m->i2) ui_res_reconnected(false);
        cmodel_dirty("app");
        break;
    case EV_NOTIFIER: app.notifier = m->i1 != 0; cmodel_dirty("app"); break;
    case EV_FILE_SAVED: {
        if (app.nsaved == 8) { free(app.saved[0].path); free(app.saved[0].why); memmove(&app.saved[0], &app.saved[1], 7 * sizeof app.saved[0]); app.nsaved--; }
        app.saved[app.nsaved].root = m->thread;
        app.saved[app.nsaved].path = yb_strdup(m->s1);
        app.saved[app.nsaved].why = m->i1 ? NULL : yb_strdup(m->s2);
        app.saved[app.nsaved].ok = m->i1 != 0;
        app.saved[app.nsaved].n = ++app.saves;
        app.nsaved++;
        toast(m->i1 ? "ycc-file-saved" : m->s2 && *m->s2 ? m->s2 : "ycc-file-not-saved", m->i1 ? 0 : 2);   /* (to who saved it only) */
        cmodel_dirty("app");
        break;
    }
    case EV_ATTACHED: {
        if (app.nattached == 8) { free(app.attached[0].path); free(app.attached[0].why); memmove(&app.attached[0], &app.attached[1], 7 * sizeof app.attached[0]); app.nattached--; }
        app.attached[app.nattached].seq = m->seq;
        app.attached[app.nattached].path = yb_strdup(m->s1);
        app.attached[app.nattached].why = yb_strdup(m->s2);
        app.nattached++;
        cmodel_dirty("app");
        break;
    }
    default: break;
    }
}

void cmodel_get_stats(cm_stats *out) { *out = st; }
