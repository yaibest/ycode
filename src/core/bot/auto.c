/* A bot's automations (docs/design/bot/bot.md, "定时", step 2): a schedule (5 fields of cron, text/cron.c, in the
 * machine's time zone), a prompt, a grace. The loop looks every YC_AUTO_TICK seconds (YCODE_BOT_TICK) at which are due:
 * on time it runs; past due (the core was not running, the machine slept, triggers were paused) only the latest time is
 * caught up, once, within the grace (12 hours by default), else a "missed" run is recorded (yc_auto_decide). After a long
 * gap between looks (the machine woke) it waits 2 minutes first: timers come before the system says it woke.
 *
 * A run: its optional check (a shell command in the bot's folder, on the pool, 60 s; not 0 skips it, no tokens spent),
 * then a new thread in the bot's folder named after it, the prompt under a line saying what woke it. Each run is a row
 * of bot_runs (the latest 100 of an automation kept); one left running when the core went is "unknown" at the next
 * start and is not run again. At most YC_AUTO_PER_HOUR runs a bot an hour; past it "limited". The records are the
 * loop's; RK_BOT shows them (the store's JSON on the DB lane). */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include "core/store.h"
#include "base/util.h"
#include "os/env.h"
#include "os/proc.h"
#include "text/cron.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define YC_AUTO_TICK 60           /* seconds between looks */
#define YC_AUTO_WAKE_WAIT 120     /* after a gap: the wait before looking */
#define YC_AUTO_PER_HOUR 20       /* a bot's runs an hour; past it limited */
#define YC_AUTO_MAX 256           /* automations in all: past it refused */
#define YC_AUTO_PROMPT_MAX (16u << 10)
#define YC_AUTO_CHECK_SECONDS 60  /* the check's deadline */
#define YC_AUTO_ACTIVE 64         /* runs going at once: past it the next ones are limited */

typedef struct yc_auto {
    int64_t id, bot, next_at;
    char *name, *prompt, *schedule, *precheck;
    int grace_min;
    int runs_in;            /* 0 a new thread each time, 1 the bot's main conversation (docs/design/bot/page.md) */
    bool enabled, checking;
    yc_cron cron;
    struct yc_auto *next;
} yc_auto;

static yc_auto *autos;
static struct { int64_t run, thread, bot; } active[YC_AUTO_ACTIVE];   /* runs whose thread's turn goes on */
static int nactive;
static struct { int64_t bot; int64_t at[YC_AUTO_PER_HOUR]; int n; } hours[64];   /* each bot's latest run starts */

static void local(int64_t t, struct tm *out) { yc_localtime(t, out); }
static int64_t from_local(struct tm *tm) { return (int64_t)mktime(tm); }
static const yc_cron_clock CLOCK = { local, from_local };

int64_t yc_bot_now(void) {   /* YCODE_NOW_OFFSET (seconds): the self tests' clock moved on */
    static int64_t offset = -1;
    if (offset < 0) { const char *o = getenv("YCODE_NOW_OFFSET"); offset = o ? atoll(o) : 0; if (offset < 0) offset = 0; }
    return (int64_t)time(NULL) + offset;
}

static void changed(int64_t bot) {
    yc_res_invalidate((yc_rkey){ RK_BOT, bot, 0, NULL });
    yc_bot_activity_changed(bot);   /* (its runs are in the bot page's activity) */
    yc_bot_changed(bot);   /* its EV_BOT: the next time, whether one runs */
}

static void auto_free(yc_auto *a) { free(a->name); free(a->prompt); free(a->schedule); free(a->precheck); free(a); }

static void save(yc_auto *a) {
    yc_auto_row r = { a->id, a->bot, a->name, a->prompt, a->schedule, a->precheck, a->grace_min, a->enabled, a->next_at, a->runs_in };
    a->id = yc_store_auto_save(&r);
}

static void on_row(void *u, const yc_auto_row *r) {
    (void)u;
    yc_auto *a = calloc(1, sizeof *a);
    if (!a) abort();
    a->id = r->id; a->bot = r->bot; a->next_at = r->next_at;
    a->name = yc_strdup(r->name); a->prompt = yc_strdup(r->prompt); a->schedule = yc_strdup(r->schedule); a->precheck = yc_strdup(r->precheck);
    a->grace_min = r->grace_min; a->enabled = r->enabled; a->runs_in = r->runs_in;
    if (!a->schedule || !yc_cron_parse(a->schedule, strlen(a->schedule), &a->cron)) a->enabled = false;
    a->next = autos;
    autos = a;
}

void yc_autos_load(void) {
    int unknown = yc_store_runs_unknown();
    if (unknown) fprintf(stderr, "ycode core: %d automation run(s) left running last time: outcome unknown, not run again\n", unknown);
    yc_store_load_autos(on_row, NULL);
}

void yc_autos_free(void) { while (autos) { yc_auto *a = autos; autos = a->next; auto_free(a); } }

static yc_auto *auto_get(int64_t id) {
    for (yc_auto *a = autos; a; a = a->next) if (a->id == id) return a;
    return NULL;
}

static bool can_fire(const yc_auto *a) { return a->enabled && !yc_bot_paused(a->bot) && !yc_setting_bool("bots.paused", false); }

/* the core stays while one can fire (core.c's busy) */
bool yc_autos_resident(void) {
    for (yc_auto *a = autos; a; a = a->next) if (can_fire(a)) return true;
    return false;
}

int64_t yc_autos_next(int64_t bot) {   /* its soonest time, 0 none */
    int64_t best = 0;
    for (yc_auto *a = autos; a; a = a->next)
        if (a->bot == bot && can_fire(a) && a->next_at && (!best || a->next_at < best)) best = a->next_at;
    return best;
}

bool yc_autos_has(int64_t bot) {   /* an automation of it is on (paused or not): the tray stays for it */
    for (yc_auto *a = autos; a; a = a->next) if (a->bot == bot && a->enabled) return true;
    return false;
}

bool yc_autos_running(int64_t bot) {
    for (int i = 0; i < nactive; i++) if (active[i].bot == bot) return true;
    return false;
}

void yc_autos_forget_bot(int64_t bot) {
    for (yc_auto **pp = &autos; *pp;) {
        yc_auto *a = *pp;
        if (a->bot == bot) { *pp = a->next; auto_free(a); } else pp = &a->next;
    }
    for (int i = 0; i < nactive;) if (active[i].bot == bot) active[i] = active[--nactive]; else i++;
    yc_store_bot_forget(bot);
}

static bool limited(int64_t bot, int64_t now) {   /* a run of it now would be past its hour's: true; else counted */
    int k = -1;
    for (int i = 0; i < (int)(sizeof hours / sizeof hours[0]); i++) {
        if (hours[i].bot == bot) { k = i; break; }
        if (k < 0 && !hours[i].bot) k = i;
    }
    if (k < 0) return false;
    hours[k].bot = bot;
    int n = 0;
    for (int i = 0; i < hours[k].n; i++) if (now - hours[k].at[i] < 3600) hours[k].at[n++] = hours[k].at[i];
    hours[k].n = n;
    if (n >= YC_AUTO_PER_HOUR) return true;
    hours[k].at[hours[k].n++] = now;
    return false;
}

/* ---- a run ---- */
static void start(yc_auto *a, int64_t due) {
    int64_t now = yc_bot_now();
    int64_t project = yc_bot_project(a->bot);
    if (project <= 0) return;
    if (nactive >= YC_AUTO_ACTIVE || limited(a->bot, now)) { yc_store_run_add(a->id, a->bot, 0, due, YC_BOTRUN_LIMITED, NULL); changed(a->bot); return; }
    char when[64];
    struct tm tm;
    local(due, &tm);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M%z", &tm);
    char late[64] = "";
    if (now - due >= 120) snprintf(late, sizeof late, " · caught up, %lld min late", (long long)((now - due) / 60));
    char *text = yc_printf("[ycode event: schedule · %s · %s%s]\n\n%s", a->name, when, late, a->prompt);
    yc_thread *t = a->runs_in == 1 ? yc_bot_home_thread(a->bot) : NULL;
    if (t) yc_bot_send(t, text, YC_FROM_AUTO);   /* its main conversation: in it, queued while it works */
    else {
        t = yc_bot_new_thread(project, a->name, text);
        if (t && a->runs_in == 1) yc_bot_home_claim(t);   /* (none yet: this one is it) */
    }
    free(text);
    int64_t run = yc_store_run_add(a->id, a->bot, t ? t->id : 0, due, t ? YC_BOTRUN_RUNNING : YC_BOTRUN_FAILED, t ? NULL : "no thread");
    if (t) { active[nactive].run = run; active[nactive].thread = t->id; active[nactive].bot = a->bot; nactive++; }
    changed(a->bot);
}

typedef struct { int64_t id, due; char *dir, *cmd; int rc; char out[256]; } check_job;

static void check_work(void *u) {
    check_job *j = u;
    const char *sh = yc_env_get("SHELL");
    char *argv[] = { (char *)(sh && *sh ? sh : "/bin/sh"), "-c", j->cmd, NULL };
    char *out = NULL;
    j->rc = yc_run(j->dir, argv, NULL, &out, 4096);
    snprintf(j->out, sizeof j->out, "%s", out ? out : "");
    free(out);
}

static void check_after(void *u, bool ran) {
    check_job *j = u;
    yc_auto *a = auto_get(j->id);
    if (a) {
        a->checking = false;
        if (ran && j->rc == 0) start(a, j->due);
        else {
            char note[300];
            snprintf(note, sizeof note, "exit %d%s%.200s", ran ? j->rc : -1, j->out[0] ? ": " : "", j->out);
            yc_store_run_add(a->id, a->bot, 0, j->due, YC_BOTRUN_SKIPPED, note);
            changed(a->bot);
        }
    }
    free(j->dir); free(j->cmd);
    free(j);
}

static void fire(yc_auto *a, int64_t due) {
    if (a->checking) return;   /* (its check from the last time still going) */
    if (!a->precheck || !*a->precheck) { start(a, due); return; }
    check_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->id = a->id;
    j->due = due;
    j->dir = yc_bot_folder(a->bot);
    j->cmd = yc_strdup(a->precheck);
    a->checking = true;
    char *key = yc_printf("bot:%lld", (long long)a->bot);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YC_TASK_KEEP, .tag = key, .seconds = YC_AUTO_CHECK_SECONDS },
             check_work, check_after, j);
    free(key);
}

/* state.c: a thread's turn ended: the run it is, done or failed */
/* J52: a word on the run t is in now (its note; the end keeps it unless it says another) */
void yc_autos_note(yc_thread *t, const char *note) {
    for (int i = 0; i < nactive; i++)
        if (active[i].thread == t->id && t->turn_from == YC_FROM_AUTO) { yc_store_run_set(active[i].run, t->id, YC_BOTRUN_RUNNING, note); changed(active[i].bot); }
}

void yc_autos_turn_ended(yc_thread *t, const char *stop, const char *error) {
    if (CORE.quitting) return;   /* cut off by the core going: left "running", made "unknown" at the next start (not run again) */
    for (int i = 0; i < nactive; i++) {
        if (active[i].thread != t->id || t->turn_from != YC_FROM_AUTO) continue;   /* (a main conversation's: the owner's turns are not the run) */
        bool ok = !error && !(stop && !strcmp(stop, "cancelled"));
        yc_store_run_set(active[i].run, t->id, ok ? YC_BOTRUN_DONE : YC_BOTRUN_FAILED, error ? error : stop && !ok ? stop : NULL);
        int64_t bot = active[i].bot;
        active[i] = active[--nactive];
        changed(bot);
        return;
    }
}

/* each second (core.c): every YC_AUTO_TICK, what is due */
void yc_autos_tick(void) {
    static int64_t last, wait_until;
    static int tick = 0;
    if (!tick) { const char *s = getenv("YCODE_BOT_TICK"); tick = s && atoi(s) > 0 ? atoi(s) : YC_AUTO_TICK; }
    int64_t now = yc_bot_now();
    if (last && now - last < tick) return;
    if (last && now - last > 3 * tick + 60) { wait_until = now + YC_AUTO_WAKE_WAIT; fprintf(stderr, "ycode core: woke after %lld s: automations wait 2 min\n", (long long)(now - last)); }
    last = now;
    if (now < wait_until) return;
    yc_memory_tick();
    for (int i = 0; i < nactive;) {   /* a run whose thread was deleted meanwhile */
        if (!yc_thread_get(active[i].thread)) { yc_store_run_set(active[i].run, active[i].thread, YC_BOTRUN_FAILED, "deleted"); int64_t b = active[i].bot; active[i] = active[--nactive]; changed(b); }
        else i++;
    }
    for (yc_auto *a = autos; a; a = a->next) {
        if (!a->enabled) continue;
        if (!can_fire(a)) continue;   /* paused: its next_at stays, caught up (or missed) when it is not */
        int64_t due = 0, next = 0;
        int what = yc_auto_decide(&a->cron, &CLOCK, a->next_at, now, a->grace_min, &due, &next);
        if (what == YC_AUTO_WAIT) {
            if (next != a->next_at) { a->next_at = next; save(a); changed(a->bot); }
            continue;
        }
        a->next_at = next;
        save(a);
        if (what == YC_AUTO_RUN) fire(a, due);
        else { yc_store_run_add(a->id, a->bot, 0, due, YC_BOTRUN_MISSED, NULL); changed(a->bot); }
    }
}

/* ---- the window's commands ---- */
/* CMD_AUTOMATION_SET: id 0 a new one; json {bot, name, prompt, schedule, grace, enabled, precheck, runs_in (0 new threads, 1 the main conversation)} */
void yc_auto_set(int64_t id, const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *name = yc_jstr(o, "name"), *prompt = yc_jstr(o, "prompt"), *schedule = yc_jstr(o, "schedule"), *precheck = yc_jstr(o, "precheck");
    int64_t bot = yyjson_get_sint(yyjson_obj_get(o, "bot"));
    yyjson_val *g = yyjson_obj_get(o, "grace"), *en = yyjson_obj_get(o, "enabled"), *tn = yyjson_obj_get(o, "test_next_in"), *ri = yyjson_obj_get(o, "runs_in");
    yc_auto *a = id ? auto_get(id) : NULL;
    yc_cron c;
    int n = 0;
    for (yc_auto *x = autos; x; x = x->next) n++;
    const char *bad = (id && !a) ? "core-auto-gone" : (!id && n >= YC_AUTO_MAX) ? "core-auto-too-many"
                    : !name || !*name || strlen(name) > 80 || strchr(name, '\n') ? "core-auto-bad-name"
                    : !prompt || !*prompt || strlen(prompt) > YC_AUTO_PROMPT_MAX ? "core-auto-bad-prompt"
                    : !schedule || !yc_cron_parse(schedule, strlen(schedule), &c) ? "core-auto-bad-schedule"
                    : precheck && strlen(precheck) > 1024 ? "core-auto-bad-check"
                    : !id && yc_bot_project(bot) <= 0 ? "core-auto-gone" : NULL;
    if (bad) { char *why = yc_t(bad, NULL, NULL); yc_toast(why, 2); free(why); yyjson_doc_free(d); return; }
    bool fresh = !a;
    if (!a) {
        a = calloc(1, sizeof *a);
        if (!a) abort();
        a->bot = bot;
        a->enabled = true;
        a->grace_min = 720;
        a->next = autos;
        autos = a;
    }
    bool when_changed = fresh || !a->schedule || strcmp(a->schedule, schedule);
    yc_replace(&a->name, name);
    yc_replace(&a->prompt, prompt);
    yc_replace(&a->schedule, schedule);
    yc_replace(&a->precheck, precheck && *precheck ? precheck : NULL);
    a->cron = c;
    if (yyjson_is_int(g)) { int64_t v = yyjson_get_sint(g); a->grace_min = v < 0 ? 0 : v > 10080 ? 10080 : (int)v; }
    if (yyjson_is_int(ri)) a->runs_in = yyjson_get_sint(ri) == 1 ? 1 : 0;
    if (yyjson_is_bool(en)) { bool was = a->enabled; a->enabled = yyjson_get_bool(en); when_changed |= a->enabled && !was; }
    if (when_changed) a->next_at = yc_cron_next(&a->cron, yc_bot_now(), &CLOCK);   /* from now: what was due before is not caught up */
    if (tn && yyjson_is_int(tn) && getenv("YCODE_SELFTEST")) a->next_at = yc_bot_now() + yyjson_get_sint(tn);   /* self tests: due when they say */
    save(a);
    changed(a->bot);
    yyjson_doc_free(d);
}

void yc_auto_delete(int64_t id) {
    for (yc_auto **pp = &autos; *pp; pp = &(*pp)->next)
        if ((*pp)->id == id) {
            yc_auto *a = *pp;
            *pp = a->next;
            int64_t bot = a->bot;
            yc_store_auto_delete(a->id);
            auto_free(a);
            changed(bot);
            return;
        }
}

void yc_auto_run_now(int64_t id) {   /* CMD_AUTOMATION_RUN: now, whatever its schedule (its check and the hour's limit still) */
    yc_auto *a = auto_get(id);
    if (a) fire(a, yc_bot_now());
}

/* RK_BOT's provider (the DB lane) */
char *yc_res_bot(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    char *json = yc_store_bot_json(key.id, n);
    if (!json) { *err = yc_strdup(YC_T("core-load-failed")); return NULL; }
    return json;
}
