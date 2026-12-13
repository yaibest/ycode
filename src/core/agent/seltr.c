/* A selection translated (docs/design/agent/translation-select.md SL3): text chosen in the conversation, the editor or a
 * terminal, translated in a popover beside it. CMD_TRANSLATE_TEXT starts or stops one; RK_TEXT_TRANSLATION shows it.
 *
 * Nothing here is kept on disk, nor part of any conversation: an entry a (language, text) pair, keyed by the text's hash
 * (the client makes the same key: base/util.h yc_fnv1a64), in memory only. Done ones stay as a small cache (YC_SELTR_CACHE
 * entries, YC_SELTR_CACHE_BYTES of text together; past either the least recently used done one goes), so the same text
 * asked again is answered at once. At most YC_SELTR_RUNNING run at once; another asked then is refused (its entry failed,
 * "busy"). It runs as a text job (textjob.c) with the reply translation's agent, model and level, urgent (ahead of the
 * replies' translations waiting): someone waits for it. Pieces that come make one new version at most SL_FLUSH_MS apart.
 * Loop thread only. */
#include "core/core_internal.h"
#include "core/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define SL_FLUSH_MS 33   /* pieces that came, a new version at most this often (30 a second) */

enum { SL_NONE, SL_WAITING, SL_RUNNING, SL_DONE, SL_ERROR };
static const char *const STATE_NAMES[] = { "none", "waiting", "running", "done", "error" };

typedef struct {
    bool used, dirty, cut;
    char path[48];             /* the key's path: "<language>:<hash, 16 hex digits>" */
    char lang[24];
    int state;
    uint64_t job, gen;         /* gen: never used again (the job's callback finds its entry by it) */
    yc_buf text;
    char *error, *agent, *model;
    unsigned long used_at;     /* the LRU's tick */
} sl_entry;

static sl_entry E[YC_SELTR_CACHE];
static uint64_t gen_next;
static unsigned long tick;
static uv_timer_t flush_timer;
static bool flush_made, flush_due;
static yc_seltr_stats ST;

/* ---- the entries ---- */

static bool valid_lang(const char *s) {   /* "zh-CN", "en": letters, digits and '-' */
    if (!s || !*s || strlen(s) >= sizeof E[0].lang) return false;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
    return true;
}

static sl_entry *find(const char *path) {
    for (int i = 0; i < YC_SELTR_CACHE; i++) if (E[i].used && !strcmp(E[i].path, path)) return &E[i];
    return NULL;
}

static sl_entry *by_gen(uint64_t gen) {
    for (int i = 0; i < YC_SELTR_CACHE; i++) if (E[i].used && E[i].gen == gen) return &E[i];
    return NULL;
}

static bool busy(const sl_entry *e) { return e->state == SL_WAITING || e->state == SL_RUNNING; }

static void invalidate(const sl_entry *e) { yc_res_invalidate((yc_rkey){ RK_TEXT_TRANSLATION, 0, 0, e->path }); }

/* gone: its job ended (when one runs), its text freed, its key shown as none */
static void drop(sl_entry *e) {
    if (e->job) yc_textjob_cancel(e->job);
    char path[sizeof e->path];
    memcpy(path, e->path, sizeof path);
    yc_buf_free(&e->text);
    free(e->error); free(e->agent); free(e->model);
    memset(e, 0, sizeof *e);
    yc_res_invalidate((yc_rkey){ RK_TEXT_TRANSLATION, 0, 0, path });
}

/* the done ones' text together past the budget: the least recently used of them go */
static void trim(void) {
    for (;;) {
        size_t bytes = 0;
        sl_entry *old = NULL;
        for (int i = 0; i < YC_SELTR_CACHE; i++) {
            if (!E[i].used) continue;
            bytes += E[i].text.len;
            if (!busy(&E[i]) && (!old || E[i].used_at < old->used_at)) old = &E[i];
        }
        if (bytes <= YC_SELTR_CACHE_BYTES || !old) return;
        drop(old);
        ST.evicted++;
    }
}

/* a free entry: an unused one, else the least recently used that is not running; NULL when all of them run */
static sl_entry *take_entry(void) {
    sl_entry *old = NULL;
    for (int i = 0; i < YC_SELTR_CACHE; i++) {
        if (!E[i].used) return &E[i];
        if (!busy(&E[i]) && (!old || E[i].used_at < old->used_at)) old = &E[i];
    }
    if (old) { drop(old); ST.evicted++; }
    return old;
}

static int running(void) {
    int n = 0;
    for (int i = 0; i < YC_SELTR_CACHE; i++) n += E[i].used && busy(&E[i]);
    return n;
}

static void on_flush(uv_timer_t *t) {
    (void)t;
    flush_due = false;
    for (int i = 0; i < YC_SELTR_CACHE; i++)
        if (E[i].used && E[i].dirty) { E[i].dirty = false; invalidate(&E[i]); }
}

static void mark_dirty(sl_entry *e) {
    e->dirty = true;
    if (flush_due) return;
    if (!flush_made) { uv_timer_init(&CORE.loop, &flush_timer); flush_made = true; }
    flush_due = true;
    uv_timer_start(&flush_timer, on_flush, SL_FLUSH_MS, 0);
}

static void fail(sl_entry *e, const char *why) {
    e->state = SL_ERROR;
    e->job = 0;
    yc_replace(&e->error, why);
    e->dirty = false;
    ST.failed++;
    invalidate(e);
}

/* ---- the job ---- */

static void on_text(void *u, int what, const char *text, size_t n, bool cut) {
    sl_entry *e = by_gen((uint64_t)(uintptr_t)u);
    if (!e) return;
    if (what == YC_TEXTJOB_DELTA) {
        if (e->state == SL_WAITING) e->state = SL_RUNNING;
        yc_buf_append(&e->text, text, n);
        mark_dirty(e);
        return;
    }
    if (what == YC_TEXTJOB_FAILED) {
        char *why = yc_strndup(text, n);
        yc_buf_free(&e->text);
        fail(e, why);
        free(why);
        return;
    }
    e->state = SL_DONE;   /* the whole text (the same as the pieces, or the result's when none came) */
    e->job = 0;
    yc_buf_free(&e->text);
    yc_buf_append(&e->text, text, n);
    e->cut = e->cut || cut;
    e->dirty = false;
    ST.done++;
    invalidate(e);
    trim();
}

/* the system prompt: the reply translation's, and a word on what a selection may be */
static const char *system_prompt(void) {
    static char *s;
    if (!s) s = yc_printf("%s A selection may be only part of a sentence, a log line or a piece of code: translate it as it "
                          "is, never complete or explain it; when it is all code or commands, answer with it unchanged.",
                          yc_translate_system());
    return s;
}

static void start(const char *lang, const char *text, size_t n, bool was_cut) {
    char path[sizeof E[0].path];
    yc_seltr_path(path, sizeof path, lang, text, n);
    sl_entry *e = find(path);
    if (e && (busy(e) || e->state == SL_DONE)) {   /* asked again: the one there (done: the cache) */
        e->used_at = ++tick;
        if (e->state == SL_DONE) ST.reused++;
        invalidate(e);
        return;
    }
    if (e) drop(e);   /* (a failed one: again) */
    e = take_entry();
    if (!e) { ST.refused++; yc_toast(YC_T("core-translate-busy"), 2); return; }   /* (every entry runs: cannot be, YC_SELTR_RUNNING) */
    e->used = true;
    memcpy(e->path, path, sizeof path);
    yc_snprintf(e->lang, sizeof e->lang, "%s", lang);
    e->state = SL_WAITING;
    e->gen = ++gen_next;
    e->used_at = ++tick;
    if (running() > YC_SELTR_RUNNING) { ST.refused++; fail(e, YC_T("core-translate-busy")); return; }   /* (this one counted) */
    char *agent, *model, *effort;
    const char *why = yc_translate_pick(&agent, &model, &effort);
    if (why) { fail(e, why); return; }
    bool cut = false;
    char *prompt = yc_translate_prompt(lang, text, n, &cut);
    e->cut = cut || was_cut;
    yc_replace(&e->agent, agent);
    yc_replace(&e->model, model);
    yc_textjob_req r = { agent, model, effort, system_prompt(), prompt, "translation", YC_SELTR_OUT, .urgent = true };
    e->job = yc_textjob_start(&r, on_text, (void *)(uintptr_t)e->gen);
    free(prompt); free(agent); free(model); free(effort);
    if (!e->job) { fail(e, YC_T("core-translate-busy")); return; }
    ST.started++;
    invalidate(e);
}

static void stop(const char *lang, const char *path) {
    (void)lang;
    sl_entry *e = path ? find(path) : NULL;
    if (!e || !busy(e)) return;   /* (a done one stays: the cache) */
    ST.cancelled++;
    drop(e);
}

void yc_seltr_cmd(const yc_msg *m) {
    if (!valid_lang(m->s1)) return;
    if (m->i1 == YC_TRANSLATE_STOP) { stop(m->s1, m->s3); return; }
    if (!m->s2 || !*m->s2) return;
    size_t n = strlen(m->s2);
    bool cut = m->i2 != 0;   /* the client cut it at YC_SELTR_IN */
    if (n > YC_SELTR_IN) { n = yc_utf8_cut(m->s2, n, YC_SELTR_IN); cut = true; }   /* (yc_seltr_path cuts so too: the same key) */
    start(m->s1, m->s2, n, cut);
}

void yc_seltr_shutdown(void) {
    for (int i = 0; i < YC_SELTR_CACHE; i++)
        if (E[i].used) {
            yc_buf_free(&E[i].text);
            free(E[i].error); free(E[i].agent); free(E[i].model);
            memset(&E[i], 0, sizeof E[i]);
        }
    if (flush_made) { uv_timer_stop(&flush_timer); uv_close((uv_handle_t *)&flush_timer, NULL); flush_made = false; }
}

void yc_seltr_get_stats(yc_seltr_stats *out) {
    *out = ST;
    out->entries = 0;
    out->bytes = 0;
    for (int i = 0; i < YC_SELTR_CACHE; i++)
        if (E[i].used) { out->entries++; out->bytes += E[i].text.len; }
}

/* ---- the resource ---- */

char *yc_res_seltr_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    const sl_entry *e = key.path ? find(key.path) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, o, "state", STATE_NAMES[e ? e->state : SL_NONE]);
    if (e && e->text.len) yyjson_mut_obj_add_strn(d, o, "text", e->text.p, e->text.len);
    if (e && e->error) yyjson_mut_obj_add_str(d, o, "error", e->error);
    if (e && e->cut) yyjson_mut_obj_add_bool(d, o, "cut", true);
    if (e && e->agent) yyjson_mut_obj_add_str(d, o, "agent", e->agent);
    if (e && e->model) yyjson_mut_obj_add_str(d, o, "model", e->model);
    yyjson_mut_doc_set_root(d, o);
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return s;
}
