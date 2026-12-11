/* A reply translated (docs/design/agent/translation.md TR4, TR5): CMD_TRANSLATE starts or stops one; RK_TRANSLATION shows it,
 * from memory while it runs (and for a while after), else from the translations table; RK_TRANSLATIONS lists the kept ones.
 *
 * A translation is never part of the conversation: not an item, never sent to the thread's agent. It runs as a text job
 * (textjob.c) with the settings' agent, model and level (translation.agent, .model, .effort; "" each: Claude's cheapest, the
 * lowest level). Pieces that come in one loop turn make one new version, at most TR_FLUSH_MS apart. Done, it goes into the
 * table with its reply's hash, so a reply that changed is not shown another's translation. Loop thread only. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include "core/store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define TR_OUTPUT (128u << 10)  /* a translation's bytes; past it cut (textjob.c) */
#define TR_JOBS 64              /* translations kept in memory (waiting, running, failed, just done); past it the oldest not running goes */
#define TR_FLUSH_MS 33          /* pieces that came, a new version at most this often (30 a second) */

enum { TR_NONE, TR_WAITING, TR_RUNNING, TR_DONE, TR_ERROR };
static const char *const STATE_NAMES[] = { "none", "waiting", "running", "done", "error" };

typedef struct {
    bool used;
    int64_t thread;
    int seq;
    char lang[24];
    int state;
    uint64_t job, hash, gen;   /* gen: never used again, so a pool read of an entry since replaced is told apart */
    yc_buf text;
    char *error, *agent, *model;
    bool cut, dirty;
    double at;
} tr_entry;

static tr_entry E[TR_JOBS];
static uint64_t gen_next;
static uv_timer_t flush_timer;
static bool flush_made, flush_due;
unsigned long yc_translate_kept, yc_translate_reused;   /* (for the self tests and the metrics) */

/* ---- the entries ---- */

static bool valid_lang(const char *s) {   /* "zh-CN", "en": letters, digits and '-' */
    if (!s || !*s || strlen(s) >= sizeof E[0].lang) return false;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
    return true;
}

static tr_entry *find(int64_t thread, int seq, const char *lang) {
    for (int i = 0; i < TR_JOBS; i++)
        if (E[i].used && E[i].thread == thread && E[i].seq == seq && !strcmp(E[i].lang, lang)) return &E[i];
    return NULL;
}

static tr_entry *by_gen(uint64_t gen) {
    for (int i = 0; i < TR_JOBS; i++) if (E[i].used && E[i].gen == gen) return &E[i];
    return NULL;
}

static void entry_clear(tr_entry *e) {
    yc_buf_free(&e->text);
    free(e->error); free(e->agent); free(e->model);
    memset(e, 0, sizeof *e);
}

static void invalidate(const tr_entry *e, bool list) {
    yc_res_invalidate((yc_rkey){ RK_TRANSLATION, e->thread, e->seq, e->lang });
    if (list) yc_res_invalidate((yc_rkey){ RK_TRANSLATIONS, e->thread, 0, e->lang });
}

/* a free entry: an unused one, else the oldest that is not waiting or running; NULL when all of them are */
static tr_entry *take_entry(void) {
    tr_entry *old = NULL;
    for (int i = 0; i < TR_JOBS; i++) {
        if (!E[i].used) return &E[i];
        if (E[i].state != TR_RUNNING && E[i].state != TR_WAITING && (!old || E[i].at < old->at)) old = &E[i];
    }
    if (old) {   /* (a done one is in the table: its key reads it from there) */
        tr_entry gone = *old;
        memset(old, 0, sizeof *old);
        yc_res_invalidate((yc_rkey){ RK_TRANSLATION, gone.thread, gone.seq, gone.lang });
        yc_buf_free(&gone.text);
        free(gone.error); free(gone.agent); free(gone.model);
    }
    return old;
}

static void on_flush(uv_timer_t *t) {
    (void)t;
    flush_due = false;
    for (int i = 0; i < TR_JOBS; i++)
        if (E[i].used && E[i].dirty) { E[i].dirty = false; invalidate(&E[i], false); }
}

static void mark_dirty(tr_entry *e) {
    e->dirty = true;
    if (flush_due) return;
    if (!flush_made) { uv_timer_init(&CORE.loop, &flush_timer); flush_made = true; }
    flush_due = true;
    uv_timer_start(&flush_timer, on_flush, TR_FLUSH_MS, 0);
}

static void fail(tr_entry *e, const char *why) {
    e->state = TR_ERROR;
    e->job = 0;
    yc_replace(&e->error, why);
    e->at = yc_now();
    e->dirty = false;
    invalidate(e, false);
}

/* ---- the job ---- */

static void on_text(void *u, int what, const char *text, size_t n, bool cut) {
    tr_entry *e = by_gen((uint64_t)(uintptr_t)u);
    if (!e) return;
    if (what == YC_TEXTJOB_DELTA) {
        if (e->state == TR_WAITING) e->state = TR_RUNNING;
        yc_buf_append(&e->text, text, n);
        mark_dirty(e);
        return;
    }
    if (what == YC_TEXTJOB_FAILED) {
        char *why = yc_strndup(text, n);
        fail(e, why);
        free(why);
        return;
    }
    e->state = TR_DONE;   /* the whole text: what came (the same as the pieces, or the result's when none came) */
    e->job = 0;
    yc_buf_free(&e->text);
    yc_buf_append(&e->text, text, n);
    e->cut = e->cut || cut;
    e->at = yc_now();
    e->dirty = false;
    yc_store_put_translation(e->thread, e->seq, e->lang, e->hash, e->text.p ? e->text.p : "", e->cut, e->agent, e->model);
    yc_translate_kept++;
    invalidate(e, true);
}

const char *yc_translate_pick(char **agent, char **model, char **effort) {
    *agent = *model = *effort = NULL;
    char want[128] = "", model_set[256] = "", effort_set[64] = "";
    yc_setting_str("translation.agent", want, sizeof want);
    const yc_agent *a = yc_textjob_agent(want);
    if (!a) return want[0] ? YC_T("core-translate-agent-gone") : YC_T("core-translate-no-agent");
    yc_setting_str("translation.model", model_set, sizeof model_set);
    yc_setting_str("translation.effort", effort_set, sizeof effort_set);
    bool direct = !strncmp(want, "api:", 4);   /* api-client.md AP8: an endpoint asked directly */
    bool chosen = want[0] && (direct || !strcmp(want, a->id));   /* (the model and level go with the agent they were chosen for) */
    *agent = yc_strdup(direct ? want : a->id);
    *model = chosen && model_set[0] ? yc_strdup(model_set) : direct ? yc_textjob_direct_model(a) : yc_textjob_default_model(a);
    *effort = direct ? NULL : chosen && effort_set[0] ? yc_strdup(effort_set) : yc_textjob_default_effort(a, *model);
    return NULL;
}

static void start_job(tr_entry *e, const char *reply, size_t n) {
    char *agent, *model, *effort;
    const char *why = yc_translate_pick(&agent, &model, &effort);
    if (why) { fail(e, why); return; }
    bool cut = false;
    char *prompt = yc_translate_prompt(e->lang, reply, n, &cut);
    e->cut = cut;
    yc_replace(&e->agent, agent);
    yc_replace(&e->model, model);
    yc_textjob_req r = { agent, model, effort, yc_translate_system(), prompt, "translation", TR_OUTPUT };
    e->job = yc_textjob_start(&r, on_text, (void *)(uintptr_t)e->gen);
    free(prompt); free(agent); free(model); free(effort);
    if (!e->job) fail(e, YC_T("core-translate-busy"));
}

/* the reply and any kept translation of it, read on the pool (DB lane): the thread need not be in memory */
typedef struct {
    uint64_t gen;
    int64_t thread;
    int seq;
    char lang[24];
    char *reply;      /* NULL: given (the thread in memory), else read */
    size_t nreply;
    int kind;
    uint64_t hash;
    int kept;         /* yc_store_read_translation's */
    char *text, *agent, *model;
    bool cut;
} read_job;

static void read_work(void *u) {
    read_job *j = u;
    if (!j->reply) {
        j->reply = yc_store_read_item_text(j->thread, j->seq, &j->kind);
        j->nreply = j->reply ? strlen(j->reply) : 0;
    }
    if (!j->reply) return;
    j->hash = yc_translate_hash(j->reply, j->nreply);
    j->kept = yc_store_read_translation(j->thread, j->seq, j->lang, j->hash, &j->text, &j->cut, &j->agent, &j->model);
}

static void read_after(void *u, bool ran) {
    read_job *j = u;
    tr_entry *e = by_gen(j->gen);
    if (e && e->state == TR_WAITING && !e->job) {   /* (stopped meanwhile: gone, or another gen) */
        if (!ran) fail(e, YC_T("core-translate-busy"));
        else if (!j->reply || j->kind != IT_TEXT) fail(e, YC_T("core-translate-not-reply"));
        else if (j->kept == 1) {   /* translated before, the same text: that one */
            e->state = TR_DONE;
            e->hash = j->hash;
            yc_buf_append(&e->text, j->text, strlen(j->text));
            e->cut = j->cut;
            yc_replace(&e->agent, j->agent);
            yc_replace(&e->model, j->model);
            e->at = yc_now();
            yc_translate_reused++;
            invalidate(e, true);
        } else {
            e->hash = j->hash;
            start_job(e, j->reply, j->nreply);
        }
    }
    free(j->reply); free(j->text); free(j->agent); free(j->model);
    free(j);
}

static void start(int64_t thread, int seq, const char *lang) {
    tr_entry *e = find(thread, seq, lang);
    if (e && (e->state == TR_WAITING || e->state == TR_RUNNING || e->state == TR_DONE)) return;   /* (one at a time a key) */
    if (!e) e = take_entry();
    else entry_clear(e);
    if (!e) { yc_toast(YC_T("core-translate-busy"), 2); return; }
    e->used = true;
    e->thread = thread;
    e->seq = seq;
    yc_snprintf(e->lang, sizeof e->lang, "%s", lang);
    e->state = TR_WAITING;
    e->gen = ++gen_next;
    e->at = yc_now();
    invalidate(e, false);
    read_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->gen = e->gen;
    j->thread = thread;
    j->seq = seq;
    yc_snprintf(j->lang, sizeof j->lang, "%s", lang);
    yc_thread *t = yc_thread_get(thread);   /* in memory: its text as it is now (the table may be a second behind) */
    for (int i = 0; t && t->loaded && i < t->nitems; i++)
        if (t->items[i].seq == seq) {
            j->kind = t->items[i].kind;
            j->reply = yc_strndup(t->items[i].text.p ? t->items[i].text.p : "", t->items[i].text.len);
            j->nreply = t->items[i].text.len;
            break;
        }
    char key[96];
    yc_snprintf(key, sizeof key, "translate:%lld:%d:%s", (long long)thread, seq, lang);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_DB, .prio = YC_PRIO_VISIBLE, .key = key }, read_work, read_after, j);
}

static void stop(int64_t thread, int seq, const char *lang) {
    tr_entry *e = find(thread, seq, lang);
    if (!e || e->state == TR_DONE) return;
    if (e->job) yc_textjob_cancel(e->job);
    tr_entry gone = *e;
    memset(e, 0, sizeof *e);
    invalidate(&gone, false);
    yc_buf_free(&gone.text);
    free(gone.error); free(gone.agent); free(gone.model);
}

void yc_translate_cmd(const yc_msg *m) {
    if (!m->thread || m->seq <= 0 || !valid_lang(m->s1) || !yc_thread_get(m->thread)) return;
    if (m->i1 == YC_TRANSLATE_STOP) stop(m->thread, m->seq, m->s1);
    else start(m->thread, m->seq, m->s1);
}

static void drop_where(int64_t thread, int from_seq) {
    for (int i = 0; i < TR_JOBS; i++) {
        tr_entry *e = &E[i];
        if (!e->used || e->thread != thread || e->seq < from_seq) continue;
        if (e->job) yc_textjob_cancel(e->job);
        tr_entry gone = *e;
        memset(e, 0, sizeof *e);
        invalidate(&gone, true);
        yc_buf_free(&gone.text);
        free(gone.error); free(gone.agent); free(gone.model);
    }
}

void yc_translate_thread_gone(int64_t thread) { drop_where(thread, 0); yc_sendtr_items_gone(thread, 0); }

void yc_translate_items_gone(int64_t thread, int seq) {
    yc_store_delete_translations_from(thread, seq);
    drop_where(thread, seq);
    yc_sendtr_items_gone(thread, seq);
    yc_res_invalidate_kind(RK_TRANSLATIONS);
}

void yc_translate_shutdown(void) {
    yc_sendtr_shutdown();
    for (int i = 0; i < TR_JOBS; i++) if (E[i].used) entry_clear(&E[i]);
    if (flush_made) { uv_timer_stop(&flush_timer); uv_close((uv_handle_t *)&flush_timer, NULL); flush_made = false; }
}

/* ---- the resources ---- */

static char *entry_json(const tr_entry *e, size_t *n) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, o, "state", STATE_NAMES[e->state]);
    if (e->text.len) yyjson_mut_obj_add_strn(d, o, "text", e->text.p, e->text.len);
    if (e->error) yyjson_mut_obj_add_str(d, o, "error", e->error);
    if (e->cut) yyjson_mut_obj_add_bool(d, o, "cut", true);
    if (e->agent) yyjson_mut_obj_add_str(d, o, "agent", e->agent);
    if (e->model) yyjson_mut_obj_add_str(d, o, "model", e->model);
    yyjson_mut_doc_set_root(d, o);
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return s;
}

char *yc_res_translation_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    if (!key.path) return NULL;
    const tr_entry *e = find(key.id, key.n, key.path);
    return e ? entry_json(e, n) : NULL;   /* NULL: the table's (yc_res_translation, on the pool) */
}

YC_RES_COMPUTE(yc_res_translation) {
    (void)root; (void)extra;
    if (!key.path) { *err = yc_strdup(YC_T("core-translate-failed")); return NULL; }
    int kind = 0;
    char *reply = yc_store_read_item_text(key.id, key.n, &kind);
    char *text = NULL, *agent = NULL, *model = NULL;
    bool cut = false;
    int kept = reply ? yc_store_read_translation(key.id, key.n, key.path, yc_translate_hash(reply, strlen(reply)), &text, &cut, &agent, &model) : 0;
    free(reply);
    if (kept < 0) { *err = yc_strdup(YC_T("core-translate-failed")); return NULL; }
    tr_entry e = { 0 };
    e.state = kept == 1 ? TR_DONE : TR_NONE;
    if (text) yc_buf_append(&e.text, text, strlen(text));
    e.cut = cut;
    e.agent = agent;
    e.model = model;
    char *out = entry_json(&e, n);
    yc_buf_free(&e.text);
    free(text); free(agent); free(model);
    return out;
}

YC_RES_COMPUTE(yc_res_translations) {
    (void)root; (void)extra;
    yc_buf b = { 0 };
    if (!key.path || !yc_store_list_translations(key.id, key.path, YC_TRANSLATED_SEQS, &b)) {
        yc_buf_free(&b);
        *err = yc_strdup(YC_T("core-translate-failed"));
        return NULL;
    }
    *n = b.len;
    char *out = yc_buf_take(&b);
    return out;
}
