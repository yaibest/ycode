/* A message of the person's translated before it is sent (docs/design/agent/translation-send.md): the agent gets the
 * translation, the conversation keeps both.
 *
 * The message's item is made at once (its text as written); its detail says how its translation goes ({"send": {...}},
 * proto/msg.h YC_SEND_*): waiting, running (the text so far), done (the text sent), failed (why: retried or sent as
 * written, CMD_TRANSLATE's YC_TRANSLATE_SEND_*), original (sent as written after all). Done, a user message's turn goes on
 * (core.c yc_prompt_send), a steered one goes into the running turn (yc_steer_item). It runs as a text job (textjob.c)
 * with the reply translation's agent, model and level. Only what runs is here, a slot each (YC_SENDTR_MAX): what failed
 * is in its item, so a retry works after a restart as well. Pieces that come make one push of the item at most
 * YC_SENDTR_FLUSH_MS apart. Loop thread only. */
#include "core/core_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool used, dirty;
    int64_t thread;
    int seq, state;            /* YC_SEND_WAITING, _RUNNING */
    uint64_t job, gen;         /* gen: never used again (the job's callback finds its slot by it) */
    char lang[24];
    char *agent, *model;
    yc_buf text;
} st_entry;

static st_entry S[YC_SENDTR_MAX];
static uint64_t gen_next;
static uv_timer_t flush_timer;
static bool flush_made, flush_due;
unsigned long yc_sendtr_started, yc_sendtr_done, yc_sendtr_failed;   /* (the self tests) */

static st_entry *by_gen(uint64_t gen) {
    for (int i = 0; i < YC_SENDTR_MAX; i++) if (S[i].used && S[i].gen == gen) return &S[i];
    return NULL;
}

static st_entry *find(int64_t thread, int seq) {
    for (int i = 0; i < YC_SENDTR_MAX; i++) if (S[i].used && S[i].thread == thread && S[i].seq == seq) return &S[i];
    return NULL;
}

static void entry_free(st_entry *e) {
    free(e->agent); free(e->model);
    yc_buf_free(&e->text);
    memset(e, 0, sizeof *e);
}

static bool valid_lang(const char *s) {   /* "en", "zh-CN": letters, digits and '-' */
    if (!s || !*s || strlen(s) >= sizeof S[0].lang) return false;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
    return true;
}

static void send_lang(char *out, size_t cap) {
    char set[32] = "";
    yc_setting_str("translation.sendLanguage", set, sizeof set);
    yc_snprintf(out, cap, "%s", valid_lang(set) ? set : "en");
}

/* the item's detail now as state says (and pushed, and written) */
static void put_detail(yc_thread *t, yc_item *it, int state, const char *lang, const char *text, size_t n, const char *agent,
                       const char *model, const char *error) {
    free(it->detail);
    it->detail = yc_send_detail(state, lang, text, n, agent, model, error);
    yc_item_emit(t, it);
    yc_item_save(t, it);
}

static void entry_detail(yc_thread *t, yc_item *it, const st_entry *e) {
    put_detail(t, it, e->state, e->lang, e->text.p, e->text.len, e->agent, e->model, NULL);
}

/* the item's: failed (why); a user message's turn did not start (the thread idle: the message waits for a retry or to
 * go as written) */
static void item_failed(yc_thread *t, yc_item *it, const char *lang, const char *agent, const char *model, const char *why) {
    yc_sendtr_failed++;
    put_detail(t, it, YC_SEND_FAILED, lang, NULL, 0, agent, model, why);
    if (it->kind == IT_USER && (t->status == TH_STARTING || t->status == TH_RUNNING)) yc_set_status(t, TH_IDLE);
}

static void entry_failed(st_entry *e, const char *why) {
    yc_thread *t = yc_thread_get(e->thread);
    yc_item *it = t ? yc_item_get(t, e->seq) : NULL;
    char lang[sizeof e->lang];
    memcpy(lang, e->lang, sizeof lang);
    char *agent = e->agent, *model = e->model;
    e->agent = e->model = NULL;
    entry_free(e);
    if (it) item_failed(t, it, lang, agent, model, why);
    free(agent); free(model);
}

static void on_flush(uv_timer_t *timer) {
    (void)timer;
    flush_due = false;
    for (int i = 0; i < YC_SENDTR_MAX; i++) {
        st_entry *e = &S[i];
        if (!e->used || !e->dirty) continue;
        e->dirty = false;
        yc_thread *t = yc_thread_get(e->thread);
        yc_item *it = t ? yc_item_get(t, e->seq) : NULL;
        if (it) entry_detail(t, it, e);
    }
}

static void mark_dirty(st_entry *e) {
    e->dirty = true;
    if (flush_due) return;
    if (!flush_made) { uv_timer_init(&CORE.loop, &flush_timer); flush_made = true; }
    flush_due = true;
    uv_timer_start(&flush_timer, on_flush, YC_SENDTR_FLUSH_MS, 0);
}

static void on_text(void *u, int what, const char *text, size_t n, bool cut) {
    st_entry *e = by_gen((uint64_t)(uintptr_t)u);
    if (!e) return;
    if (what == YC_TEXTJOB_DELTA) {
        e->state = YC_SEND_RUNNING;
        yc_buf_append(&e->text, text, n);
        mark_dirty(e);
        return;
    }
    if (what == YC_TEXTJOB_FAILED) {
        char *why = yc_strndup(text, n);
        entry_failed(e, why && *why ? why : YC_T("core-send-tr-failed"));
        free(why);
        return;
    }
    if (cut || !n) { entry_failed(e, cut ? YC_T("core-send-tr-too-long") : YC_T("core-send-tr-failed")); return; }   /* never half of it */
    yc_thread *t = yc_thread_get(e->thread);
    yc_item *it = t ? yc_item_get(t, e->seq) : NULL;
    int seq = e->seq;
    char lang[sizeof e->lang];
    memcpy(lang, e->lang, sizeof lang);
    char *agent = e->agent, *model = e->model, *whole = yc_strndup(text, n);
    e->agent = e->model = NULL;
    entry_free(e);
    if (it) {
        yc_sendtr_done++;
        put_detail(t, it, YC_SEND_DONE, lang, whole, n, agent, model, NULL);
        if (it->kind == IT_STEER) yc_steer_item(t, seq, whole);
        else { yc_queue_release(t); yc_prompt_send(t, seq, whole); }
    }
    free(agent); free(model); free(whole);
}

bool yc_sendtr_wanted(const yc_thread *t, const char *text, char *lang, size_t cap) {
    if (!t || t->parent || !text || !*text || text[0] == '/' || !yc_setting_bool("translation.send", false)) return false;
    send_lang(lang, cap);
    return yc_send_needs_translation(lang, text, strlen(text));
}

void yc_sendtr_start(yc_thread *t, int seq, const char *lang) {
    yc_item *it = yc_item_get(t, seq);
    if (!it || find(t->id, seq)) return;
    st_entry *e = NULL;
    for (int i = 0; i < YC_SENDTR_MAX && !e; i++) if (!S[i].used) e = &S[i];
    if (!e) { item_failed(t, it, lang, NULL, NULL, YC_T("core-translate-busy")); return; }
    char *agent, *model, *effort;
    const char *why = yc_translate_pick(&agent, &model, &effort);
    if (why) { item_failed(t, it, lang, NULL, NULL, why); return; }
    bool cut = false;
    char *prompt = yc_translate_prompt(lang, it->text.p ? it->text.p : "", it->text.len, &cut);
    if (cut) {   /* past YC_TRANSLATE_INPUT: half of it is never sent */
        item_failed(t, it, lang, agent, model, YC_T("core-send-tr-too-long"));
        free(prompt); free(agent); free(model); free(effort);
        return;
    }
    e->used = true;
    e->thread = t->id;
    e->seq = seq;
    e->state = YC_SEND_WAITING;
    e->gen = ++gen_next;
    yc_snprintf(e->lang, sizeof e->lang, "%s", lang);
    e->agent = agent;
    e->model = model;
    yc_sendtr_started++;
    entry_detail(t, it, e);
    uint64_t gen = e->gen;
    yc_textjob_req r = { agent, model, effort, yc_send_system(), prompt, "translation", 0 };
    uint64_t job = yc_textjob_start(&r, on_text, (void *)(uintptr_t)gen);
    free(prompt); free(effort);
    e = by_gen(gen);   /* (a job that failed to start may have told so already) */
    if (!e) return;
    if (!job) { entry_failed(e, YC_T("core-translate-busy")); return; }
    e->job = job;
}

/* the person's last message in t (an IT_USER item), NULL none */
static yc_item *last_user(yc_thread *t) {
    for (int i = t->nitems - 1; i >= 0; i--) if (t->items[i].kind == IT_USER) return &t->items[i];
    return NULL;
}

bool yc_sendtr_blocked(yc_thread *t) {
    for (int i = 0; i < YC_SENDTR_MAX; i++)
        if (S[i].used && S[i].thread == t->id) {
            yc_item *it = yc_item_get(t, S[i].seq);
            if (it && it->kind == IT_USER) return true;
        }
    if (!t->loaded) return false;
    yc_item *u = last_user(t);
    if (!u || !u->detail) return false;
    int st = yc_send_state(u->detail, strlen(u->detail), NULL);
    return st == YC_SEND_WAITING || st == YC_SEND_RUNNING || st == YC_SEND_FAILED;
}

bool yc_sendtr_cancel(yc_thread *t) {
    bool any = false;
    for (int i = 0; i < YC_SENDTR_MAX; i++) {
        st_entry *e = &S[i];
        if (!e->used || e->thread != t->id) continue;
        if (e->job) yc_textjob_cancel(e->job);
        entry_failed(e, YC_T("core-send-tr-stopped"));
        any = true;
    }
    return any;
}

bool yc_sendtr_live(int64_t thread, int seq) { return find(thread, seq) != NULL; }

void yc_sendtr_cmd(yc_thread *t, int seq, int op) {
    if (!t || find(t->id, seq)) return;
    yc_item *it = yc_item_get(t, seq);
    if (!it || (it->kind != IT_USER && it->kind != IT_STEER) || !it->detail) return;
    int st = yc_send_state(it->detail, strlen(it->detail), NULL);
    if (st != YC_SEND_FAILED && st != YC_SEND_WAITING && st != YC_SEND_RUNNING) return;   /* (waiting, running: left by a crash) */
    if (it->kind == IT_USER) {   /* the person's last message, its turn not started */
        if (last_user(t) != it || t->status == TH_RUNNING || t->status == TH_STARTING) return;
    }
    char lang[24];
    send_lang(lang, sizeof lang);
    if (op == YC_TRANSLATE_SEND_RETRY) {
        if (it->kind == IT_USER) yc_set_status(t, TH_STARTING);
        yc_sendtr_start(t, seq, lang);
        return;
    }
    if (op != YC_TRANSLATE_SEND_ORIGINAL) return;
    char *text = yc_strndup(it->text.p ? it->text.p : "", it->text.len);
    put_detail(t, it, YC_SEND_ORIGINAL, lang, NULL, 0, NULL, NULL, NULL);
    if (it->kind == IT_STEER) yc_steer_item(t, seq, text);
    else {
        yc_set_status(t, TH_STARTING);
        yc_queue_release(t);
        yc_prompt_send(t, seq, text);
    }
    free(text);
}

void yc_sendtr_items_gone(int64_t thread, int seq) {
    for (int i = 0; i < YC_SENDTR_MAX; i++) {
        st_entry *e = &S[i];
        if (!e->used || e->thread != thread || e->seq < seq) continue;
        if (e->job) yc_textjob_cancel(e->job);
        entry_free(e);
    }
}

void yc_sendtr_shutdown(void) {
    for (int i = 0; i < YC_SENDTR_MAX; i++) if (S[i].used) entry_free(&S[i]);   /* (their items read back as failed: state.c) */
    if (flush_made) { uv_timer_stop(&flush_timer); uv_close((uv_handle_t *)&flush_timer, NULL); flush_made = false; }
}
