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
#include "core/lanes.h"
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
    int auto_mode;          /* J51: -1 its bot's auto mode, 0 off, 1 on */
    char *agent, *model, *effort;   /* P5b: its own (a new thread each time only; the main conversation keeps its own), NULL the bot's */
    bool enabled, checking;
    yb_cron cron;
    struct yc_auto *next;
} yc_auto;

static yc_auto *autos;
static struct { int64_t run, thread, bot; } active[YC_AUTO_ACTIVE];   /* runs whose thread's turn goes on */
static int nactive;

/* J51: a run's chain: its thread and the threads it drives, from the run's start until all are quiet. Auto mode answers
 * their requests (within the cap, not those on the "still ask" list); the caps (turns, minutes, tokens) stop it. At most
 * YC_CHAINS; past it a run has none (nothing answered for it, no caps: as before) */
#define YC_CHAINS 64
typedef struct { int64_t thread, bot, run; bool auto_on, capped; double started; int turns; int64_t tokens0; int approved; } run_chain;   /* turns: begun in it */
static run_chain chains[YC_CHAINS];
static int nchains;
static void changed(int64_t bot);

static int chain_index(const yc_thread *t, bool *root) {
    int64_t r = t->driven > 0 ? t->driven : t->id;
    for (int i = 0; i < nchains; i++) if (chains[i].thread == r) { if (root) *root = r == t->id; return i; }
    return -1;
}

/* the bot of the chain t is in (its own thread's turns the person started are not), 0 none; *auto_on its auto mode */
int64_t yc_autos_chain_bot(const yc_thread *t, bool *auto_on) {
    bool root = false;
    int i = chain_index(t, &root);
    if (i < 0 || (root && t->turn_from == YC_FROM_OWNER)) return 0;
    if (auto_on) *auto_on = chains[i].auto_on && !chains[i].capped;
    return chains[i].bot;
}

bool yc_autos_chain_capped(const yc_thread *t) { int i = chain_index(t, NULL); return i >= 0 && chains[i].capped; }
static void chain_check(int i, bool waking);
/* J51: a report may wake t (a chain's thread) for another turn: its caps looked at first (a turn past them never starts) */
bool yc_autos_wake_ok(yc_thread *t) {
    bool root = false;
    int i = chain_index(t, &root);
    if (i < 0 || !root) return true;
    chain_check(i, true);
    return !chains[i].capped;
}
void yc_autos_approved(const yc_thread *t) { int i = chain_index(t, NULL); if (i >= 0) chains[i].approved++; }

static void chain_add(yc_thread *t, int64_t bot, int64_t run, bool auto_on, int turns) {
    if (nchains == YC_CHAINS) return;
    for (int i = 0; i < nchains; i++) if (chains[i].thread == t->id) { chains[i] = chains[--nchains]; break; }   /* (its last one: this goes on) */
    chains[nchains++] = (run_chain){ t->id, bot, run, auto_on, false, yb_now(), turns, yc_spent_with_kids(t), 0 };
}

/* J51: t began a turn (core.c, as it counts it): one more for its chain */
void yc_autos_turn_began(const yc_thread *t) {
    for (int i = 0; i < nchains; i++) if (chains[i].thread == t->id) { chains[i].turns++; return; }
}

static void chain_end(int i) {
    if (chains[i].approved > 0) {
        char n[16];
        yb_snprintf(n, sizeof n, "%d", chains[i].approved);
        char *note = yc_t("core-run-approved", n, NULL);
        yc_store_run_note(chains[i].run, note);
        free(note);
    }
    int64_t bot = chains[i].bot;
    chains[i] = chains[--nchains];
    changed(bot);
}

/* its caps now: past one, it stops (not woken again, no more work sent out); the tick, and before a report wakes it */
/* waking: a report would wake it for another turn. The turns' cap counts there (N turns: the Nth runs as any, the next never
 * starts), not in a turn going (12-05: capped in its last turn by the tick, its work refused or not by a second's chance) */
static void chain_check(int i, bool waking) {
    yc_thread *t = yc_thread_get(chains[i].thread);
    if (!t || chains[i].capped) return;
    {
        int turns, minutes, tokens_k;
        yc_bot_caps(chains[i].bot, &turns, &minutes, &tokens_k);
        if (!turns) turns = yc_setting_int("agents.runTurns", 40);
        if (!minutes) minutes = yc_setting_int("agents.runMinutes", 120);
        if (!tokens_k) tokens_k = yc_setting_int("agents.runTokensK", 0);
        const char *secs_env = getenv("YCODE_RUN_SECS");   /* (self tests: a cap in seconds) */
        double limit_secs = secs_env && atof(secs_env) > 0 ? atof(secs_env) : minutes * 60.0;
        int used_turns = chains[i].turns;
        int64_t used_tokens = yc_spent_with_kids(t) - chains[i].tokens0;
        const char *what = waking && turns > 0 && used_turns >= turns ? "turns" : yb_now() - chains[i].started >= limit_secs ? "time"
                         : tokens_k > 0 && used_tokens >= (int64_t)tokens_k * 1000 ? "tokens" : NULL;
        if (what) {
            chains[i].capped = true;
            yc_queue_hold(t);   /* its reports wait: it is not woken again */
            char *note = yc_t(!strcmp(what, "turns") ? "core-run-capped-turns" : !strcmp(what, "time") ? "core-run-capped-time" : "core-run-capped-tokens", NULL, NULL);
            yc_add_note(t, IT_INFO, note);
            yc_store_run_note(chains[i].run, note);
            free(note);
            changed(chains[i].bot);
        }
    }
}

/* each tick: a chain whose threads are all quiet ends; one past a cap stops (not woken again, no more work sent out) */
static void chains_tick(void) {
    for (int i = 0; i < nchains;) {
        yc_thread *t = yc_thread_get(chains[i].thread);
        if (!t) { chain_end(i); continue; }
        /* a report waiting for its git facts (mcp.c, J58: up to YC_FACTS_WAIT) is on its way to the root's queue: the chain
         * goes on (a slow git, as on Windows, ended it in between and its later turns went uncounted) */
        bool busy = t->status == TH_RUNNING || t->status == TH_STARTING || (t->nqueue && !t->queue_held) || t->facts_waiting;
        for (yc_thread *x = CORE.threads; x && !busy; x = x->next)
            if (x->driven == t->id && (x->status == TH_RUNNING || x->status == TH_STARTING || (x->nqueue && !x->queue_held) || x->facts_waiting))
                busy = true;
        if (!busy) { chain_end(i); continue; }
        chain_check(i, false);
        i++;
    }
}
static struct { int64_t bot; int64_t at[YC_AUTO_PER_HOUR]; int n; } hours[64];   /* each bot's latest run starts */

static void local(int64_t t, struct tm *out) { yb_localtime(t, out); }
static int64_t from_local(struct tm *tm) { return (int64_t)mktime(tm); }
static const yb_cron_clock CLOCK = { local, from_local };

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

/* P5b: its own agent, model and effort as a draft's choices (cmd_new_thread: the bot on that agent), NULL none */
static char *own_choices(const yc_auto *a) {
    char *mode = a->agent ? NULL : yc_bot_unattended_mode(a->bot);   /* 12-13: on the bot's agent, its unattended mode (an agent's own value) */
    if (!a->agent && !a->model && !a->effort && !mode) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (a->agent) yyjson_mut_obj_add_strcpy(d, o, "bot_agent", a->agent);
    if (a->model) yyjson_mut_obj_add_strcpy(d, o, "model", a->model);
    if (a->effort) yyjson_mut_obj_add_strcpy(d, o, "thought_level", a->effort);
    if (mode) yyjson_mut_obj_add_strcpy(d, o, "mode", mode);
    free(mode);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static void auto_free(yc_auto *a) { free(a->name); free(a->prompt); free(a->schedule); free(a->precheck); free(a->agent); free(a->model); free(a->effort); free(a); }

static void save(yc_auto *a) {
    yc_auto_row r = { a->id, a->bot, a->name, a->prompt, a->schedule, a->precheck, a->grace_min, a->enabled, a->next_at, a->runs_in, a->auto_mode,
                      a->agent, a->model, a->effort };
    a->id = yc_store_auto_save(&r);
}

static void on_row(void *u, const yc_auto_row *r) {
    (void)u;
    yc_auto *a = calloc(1, sizeof *a);
    if (!a) abort();
    a->id = r->id; a->bot = r->bot; a->next_at = r->next_at;
    a->name = yb_strdup(r->name); a->prompt = yb_strdup(r->prompt); a->schedule = yb_strdup(r->schedule); a->precheck = yb_strdup(r->precheck);
    a->grace_min = r->grace_min; a->enabled = r->enabled; a->runs_in = r->runs_in; a->auto_mode = r->auto_mode < 0 ? -1 : r->auto_mode ? 1 : 0;
    a->agent = yb_strdup(r->agent); a->model = yb_strdup(r->model); a->effort = yb_strdup(r->effort);
    if (!a->schedule || !yb_cron_parse(a->schedule, strlen(a->schedule), &a->cron)) a->enabled = false;
    a->next = autos;
    autos = a;
}

void yc_autos_load(void) {
    /* J50: the runs left going when the app went. Their bot's "go on after a restart": they go on (their thread continued
     * once its cut-off turn is found, core.c restart_chain); else said cut off, not gone on with. One whose thread is gone,
     * or that had no open turn: unknown, as before */
    yc_run_ref going[YC_AUTO_ACTIVE];
    int ng = yc_store_runs_going(going, YC_AUTO_ACTIVE);
    for (int i = 0; i < ng; i++) {
        yc_thread *t = going[i].thread ? yc_thread_get(going[i].thread) : NULL;
        if (!t || !t->turn_open) continue;
        if (yc_bot_resume(going[i].bot) && nactive < YC_AUTO_ACTIVE) {
            t->resume_auto = true;
            active[nactive].run = going[i].run; active[nactive].thread = t->id; active[nactive].bot = going[i].bot; nactive++;
            chain_add(t, going[i].bot, going[i].run, yc_bot_auto(going[i].bot), 0);
            char *note = yc_t("core-run-resumed", NULL, NULL);
            yc_store_run_note(going[i].run, note);
            free(note);
        } else {
            char *note = yc_t("core-run-interrupted", NULL, NULL);
            yc_store_run_set(going[i].run, t->id, YC_BOTRUN_INTERRUPTED, note);
            free(note);
        }
    }
    int unknown = yc_store_runs_unknown();
    if (unknown) fprintf(stderr, "ycode core: %d automation run(s) left running last time: outcome unknown, not run again\n", unknown);
    yc_store_load_autos(on_row, NULL);
}

void yc_autos_free(void) { while (autos) { yc_auto *a = autos; autos = a->next; auto_free(a); } }

static yc_auto *auto_get(int64_t id) {
    for (yc_auto *a = autos; a; a = a->next) if (a->id == id) return a;
    return NULL;
}

static bool can_fire(const yc_auto *a) {   /* (12-10: and only a bot shown: bots off, or a plain role, keep their home but run nothing) */
    return a->enabled && !yc_bot_paused(a->bot) && yc_bot_shown(a->bot) && !yc_setting_bool("bots.paused", false);
}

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
    if (now - due >= 120) yb_snprintf(late, sizeof late, " · caught up, %lld min late", (long long)((now - due) / 60));
    char *text = yb_printf("[ycode event: schedule · %s · %s%s]\n\n%s", a->name, when, late, a->prompt);
    yc_thread *t = a->runs_in == 1 ? yc_bot_home_thread(a->bot) : NULL;
    int turn_before = t ? t->turn : 0;   /* J51: the run's message begins a turn now (or later, queued: counted when it does) */
    if (t) yc_bot_send(t, text, YC_FROM_AUTO);   /* its main conversation: in it, queued while it works */
    else {
        char *choices = own_choices(a);
        t = yc_bot_new_thread(project, a->name, text, choices);
        free(choices);
        if (t && a->runs_in == 1) yc_bot_home_claim(t);   /* (none yet: this one is it) */
    }
    free(text);
    int64_t run = yc_store_run_add(a->id, a->bot, t ? t->id : 0, due, t ? YC_BOTRUN_RUNNING : YC_BOTRUN_FAILED, t ? NULL : "no thread");
    if (t) {
        active[nactive].run = run; active[nactive].thread = t->id; active[nactive].bot = a->bot; nactive++;
        chain_add(t, a->bot, run, a->auto_mode < 0 ? yc_bot_auto(a->bot) : a->auto_mode == 1, t->turn - turn_before);   /* J51 */
    }
    changed(a->bot);
}

typedef struct { int64_t id, due; char *dir, *cmd; int rc; char out[256]; } check_job;


static void check_work(void *u) {
    check_job *j = u;
    const char *sh = yb_env_get("SHELL");
    char *argv[] = { (char *)(sh && *sh ? sh : "/bin/sh"), "-c", j->cmd, NULL };
    char *out = NULL;
    j->rc = yb_run(j->dir, argv, NULL, &out, 4096);
    yb_snprintf(j->out, sizeof j->out, "%s", out ? out : "");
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
            yb_snprintf(note, sizeof note, "exit %d%s%.200s", ran ? j->rc : -1, j->out[0] ? ": " : "", j->out);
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
    j->cmd = yb_strdup(a->precheck);
    a->checking = true;
    char *key = yb_printf("bot:%lld", (long long)a->bot);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_RUN, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .tag = key, .seconds = YC_AUTO_CHECK_SECONDS },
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
    chains_tick();   /* J51 */
    if (!tick) { const char *s = getenv("YCODE_BOT_TICK"); tick = s && atoi(s) > 0 ? atoi(s) : YC_AUTO_TICK; }
    int64_t now = yc_bot_now();
    if (last && now - last < tick) return;
    if (last && now - last > 3 * tick + 60) { wait_until = now + YC_AUTO_WAKE_WAIT; fprintf(stderr, "ycode core: woke after %lld s: automations wait 2 min\n", (long long)(now - last)); }
    last = now;
    if (now < wait_until) return;
    yc_memory_tick();
    yc_botchan_tick();   /* bot step 3: the answers waiting to go */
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
    const char *name = ya_jstr(o, "name"), *prompt = ya_jstr(o, "prompt"), *schedule = ya_jstr(o, "schedule"), *precheck = ya_jstr(o, "precheck");
    int64_t bot = yyjson_get_sint(yyjson_obj_get(o, "bot"));
    yyjson_val *g = yyjson_obj_get(o, "grace"), *en = yyjson_obj_get(o, "enabled"), *tn = yyjson_obj_get(o, "test_next_in"), *ri = yyjson_obj_get(o, "runs_in");
    yc_auto *a = id ? auto_get(id) : NULL;
    yb_cron c;
    int n = 0;
    for (yc_auto *x = autos; x; x = x->next) n++;
    const char *bad = (id && !a) ? "core-auto-gone" : (!id && n >= YC_AUTO_MAX) ? "core-auto-too-many"
                    : !name || !*name || strlen(name) > 80 || strchr(name, '\n') ? "core-auto-bad-name"
                    : !prompt || !*prompt || strlen(prompt) > YC_AUTO_PROMPT_MAX ? "core-auto-bad-prompt"
                    : !schedule || !yb_cron_parse(schedule, strlen(schedule), &c) ? "core-auto-bad-schedule"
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
    yb_replace(&a->name, name);
    yb_replace(&a->prompt, prompt);
    yb_replace(&a->schedule, schedule);
    yb_replace(&a->precheck, precheck && *precheck ? precheck : NULL);
    a->cron = c;
    if (yyjson_is_int(g)) { int64_t v = yyjson_get_sint(g); a->grace_min = v < 0 ? 0 : v > 10080 ? 10080 : (int)v; }
    if (yyjson_is_int(ri)) a->runs_in = yyjson_get_sint(ri) == 1 ? 1 : 0;
    if (fresh) a->auto_mode = -1;
    yyjson_val *am = yyjson_obj_get(o, "auto");   /* J51: -1 its bot's, 0 off, 1 on */
    if (yyjson_is_int(am)) { int64_t v = yyjson_get_sint(am); a->auto_mode = v < 0 ? -1 : v ? 1 : 0; }
    if (yyjson_is_bool(en)) { bool was = a->enabled; a->enabled = yyjson_get_bool(en); when_changed |= a->enabled && !was; }
    /* P5b: its own agent, model, effort ("" the bot's; an agent not known: the bot's) */
    struct { const char *key; char **to; size_t most; } own[] = { { "agent", &a->agent, 128 }, { "model", &a->model, 200 }, { "effort", &a->effort, 64 } };
    for (size_t k = 0; k < sizeof own / sizeof own[0]; k++) {
        yyjson_val *v = yyjson_obj_get(o, own[k].key);
        if (!yyjson_is_str(v)) continue;
        const char *s = yyjson_get_str(v);
        bool ok = *s && strlen(s) <= own[k].most && !strchr(s, '\n') && (k || yc_agent_find(s));
        yb_replace(own[k].to, ok ? s : NULL);
    }
    if (!a->agent) { yb_replace(&a->model, NULL); yb_replace(&a->effort, NULL); }   /* (a model is an agent's: with none, the bot's) */
    if (when_changed) a->next_at = yb_cron_next(&a->cron, yc_bot_now(), &CLOCK);   /* from now: what was due before is not caught up */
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
    if (!json) { *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    return json;
}
