/* The bots' self tests of batch 21 (docs/design/bot/assistant.md BT14; tests/run.sh runs each): one a variable
 * YCODE_SELFTEST_<NAME>, as selftest.c's own, which calls selftest_bots each frame. Mock agents only. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const ui_config *ui_test_config(const ui_thread *t, const char *category);   /* selftest.c */

static const ui_bot *bot_named(const char *name) {
    for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, name)) return &M.bots[i];
    return NULL;
}

static ui_thread *titled(int64_t project, const char *part) {   /* the latest of a project whose title has part */
    ui_thread *got = NULL;
    for (int i = 0; i < M.nthreads; i++) {
        ui_thread *t = M.threads[i];
        if (t->project == project && t->title && strstr(t->title, part) && (!got || t->id > got->id)) got = t;
    }
    return got;
}

static ui_thread *driven_by(int64_t root) {
    for (int i = 0; root && i < M.nthreads; i++) if (M.threads[i]->driven == root) return M.threads[i];
    return NULL;
}

static bool says(const ui_thread *t, int kind, const char *s) {   /* an item of that kind (0 any) has s in its text */
    for (int i = 0; t && i < t->nitems; i++)
        if ((!kind || t->items[i].kind == kind) && t->items[i].loaded && t->items[i].text.p && strstr(t->items[i].text.p, s)) return true;
    return false;
}

static bool asked_anything(const ui_thread *t) {
    for (int i = 0; t && i < t->nitems; i++) if (t->items[i].kind == IT_PERMISSION) return true;
    return false;
}

static bool mode_is(ui_thread *t, const char *mode) {
    const ui_config *c = t ? ui_test_config(t, "mode") : NULL;
    return c && c->current && !strcmp(c->current, mode);
}

static void look_at(const ui_thread *t) { if (t && M.selected != t->id) ui_select_thread(t->id); }

static void ask_home(int64_t project, const char *agent, const char *text, bool home) {
    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
    m->project = project;
    m->s1 = yb_strdup(agent);
    m->s2 = yb_strdup(text);
    m->s4 = home ? yb_strdup("{\"bot_home\":true}") : yb_printf("{\"bot_agent\":\"%s\"}", agent);   /* (a home's thread is on its bot's agent unless told) */
    yc_core_send(m);
}

static void bot_cmd(int kind, int64_t bot, char *json) {   /* json taken */
    yc_msg *m = yc_msg_new(kind);
    m->ver = (uint64_t)bot;
    m->s1 = json;
    yc_core_send(m);
}

static void new_auto(int64_t bot, const char *fields) {   /* fields: JSON without its braces */
    bot_cmd(CMD_AUTOMATION_SET, 0, yb_printf("{\"bot\":%lld,%s}", (long long)bot, fields));
}

/* BOTFULL (BT3): a new bot runs with full access, each agent's own (mock Claude, mock Codex; the ACP one with a start
 * argument, started with it; the one with none its widest mode and YCode answering), nothing asked; what it sends out as
 * wide. An automation a tier lower: its mode, only its own folder, none of the bot's other conversations */
static bool full_test(void) {
    static int phase, claude, child, codex, widest, arg, low, limits;
    static int64_t bid, bp, home, cx, wd, ar;
    static double at;
    const ui_bot *bot = bot_named("Fully");
    switch (phase) {
    case 0:
        ui_bot_test_create("Fully", "mock-claude", "You do things yourself.");
        phase = 1; break;
    case 1:
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) return true;
        bid = bot ? bot->id : 0; bp = bot ? bot->project : 0;
        ask_home(bp, "mock-claude", "start slow child", true);
        phase = 2; break;
    case 2: {   /* its main conversation, and what that started (as the bot, on its agent): it writes, nobody asked */
        if (bot && bot->home_thread) home = bot->home_thread;
        ui_thread *t = model_thread(home), *kid = driven_by(home);
        look_at(kid ? kid : t);
        if (STILL_WAITING(!kid || !says(kid, IT_TEXT, "wrote it"), at, 40)) return true;
        child = kid && !asked_anything(kid) && mode_is(kid, "bypassPermissions");
        look_at(t);
        phase = 3; break;
    }
    case 3:
        if (STILL_WAITING(!mode_is(model_thread(home), "bypassPermissions"), at, 15)) return true;
        claude = mode_is(model_thread(home), "bypassPermissions") && !asked_anything(model_thread(home));
        ask_home(bp, "mock-codex", "quick codex", false);
        ask_home(bp, "mock", "write widest", false);
        ask_home(bp, "mock-full", "write argument", false);
        phase = 4; break;
    case 4: {
        ui_thread *a = titled(bp, "quick codex"), *b = titled(bp, "write widest"), *c = titled(bp, "write argument");
        if (STILL_WAITING(!a || !b || !c, at, 20)) return true;
        cx = a ? a->id : 0; wd = b ? b->id : 0; ar = c ? c->id : 0;
        look_at(a);
        phase = 5; break;
    }
    case 5:
        if (STILL_WAITING(!mode_is(model_thread(cx), "danger-full-access"), at, 20)) return true;
        codex = mode_is(model_thread(cx), "danger-full-access");
        look_at(model_thread(wd));
        phase = 6; break;
    case 6: {
        ui_thread *t = model_thread(wd);
        if (STILL_WAITING(!says(t, IT_TEXT, "I wrote") || ui_thread_busy(t), at, 25)) return true;
        widest = mode_is(t, "auto") && t->auto_approve && !asked_anything(t);
        look_at(model_thread(ar));
        phase = 7; break;
    }
    case 7: {
        ui_thread *t = model_thread(ar);
        if (STILL_WAITING(!says(t, IT_TEXT, "I wrote") || ui_thread_busy(t), at, 25)) return true;
        arg = says(t, IT_TEXT, "started for full access") && mode_is(t, "full-access") && !asked_anything(t);
        /* a tier lower: an automation that says so */
        const ui_project *other = NULL;
        for (int i = 0; i < M.nprojects; i++) if (!M.projects[i].bot) other = &M.projects[i];
        char *f = yb_printf("\"name\":\"lower\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":1,\"permission\":\"low\",\"prompt\":\"lower tier %lld %s\"",
                            (long long)home, other && other->name ? other->name : "?");
        new_auto(bid, f);
        free(f);
        phase = 8; break;
    }
    case 8: {
        ui_thread *t = titled(bp, "lower");
        look_at(t);
        if (STILL_WAITING(!says(t, IT_TEXT, "low: "), at, 30)) return true;
        limits = says(t, IT_TEXT, "low: unseen=1 unread=1 stays=1 own=1");
        low = mode_is(t, "acceptEdits") && !t->auto_approve;
        phase = 9; break;
    }
    default:
        fprintf(stderr, "selftest: botfull claude=%d child=%d codex=%d widest=%d arg=%d low=%d limits=%d\n", claude, child, codex, widest, arg, low, limits);
        if (bid && claude && child && codex && widest && arg && low && limits) bot_cmd(CMD_BOT_DELETE, bid, NULL);   /* (else kept, to look into) */
        selftest_done("YCODE_SELFTEST_BOTFULL");
        return true;
    }
    at = yb_now();
    return true;
}

static char noted[512];
static void note_sink(const char *id, const char *title, const char *body, bool ask) { (void)ask; if (!strncmp(id, "bot-", 4)) yb_snprintf(noted, sizeof noted, "%s|%s", title, body); }

/* BOTCAP (BT4; YCODE_RUN_SECS=5, YCODE_STOP_GRACE=1, YCODE_BOT_TICK=1): a run past its time stops, its own turn and what it
 * sent out, though neither takes the stop; a check that fails three times turns its automation off, its owner told */
static bool cap_test(void) {
    static int phase, own, child, said, off, told, again;
    static int64_t bid, bp;
    static double at;
    const ui_bot *bot = bot_named("Capper");
    switch (phase) {
    case 0:
        ui_notify_test(note_sink);
        ui_bot_test_create("Capper", "mock-claude", "You run on a schedule.");
        phase = 1; break;
    case 1:
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) return true;
        bid = bot ? bot->id : 0; bp = bot ? bot->project : 0;
        new_auto(bid, "\"name\":\"itself\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":1,\"agent\":\"mock\",\"prompt\":\"hang\"");
        new_auto(bid, "\"name\":\"sends\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":1,\"prompt\":\"start hang child\"");
        new_auto(bid, "\"name\":\"broken\",\"schedule\":\"0 0 29 2 *\",\"check_when\":1,\"precheck\":\"echo no such thing; exit 3\",\"prompt\":\"quick\"");
        ui_bot_automations(bid);
        phase = 2; break;
    case 2: {   /* both going */
        ui_thread *a = titled(bp, "itself"), *b = titled(bp, "sends"), *kid = b ? driven_by(b->id) : NULL;
        if (STILL_WAITING(!a || !ui_thread_busy(a) || !kid || !ui_thread_busy(kid), at, 20)) return true;
        phase = 3; break;
    }
    case 3: {
        ui_thread *a = titled(bp, "itself"), *b = titled(bp, "sends"), *kid = b ? driven_by(b->id) : NULL;
        int na, nr, last;
        ui_bot_test_automations(bid, &na, &nr, &last);
        bool done = a && !ui_thread_busy(a) && kid && !ui_thread_busy(kid) && ui_bot_test_runs("itself", YC_BOTRUN_CAPPED) == 1 && ui_bot_test_runs("sends", YC_BOTRUN_CAPPED) == 1;
        if (STILL_WAITING(!done, at, 30)) return true;
        own = a && !ui_thread_busy(a);
        child = kid && !ui_thread_busy(kid);
        look_at(a);
        phase = 4; break;
    }
    case 4:
        if (STILL_WAITING(!says(titled(bp, "itself"), IT_INFO, "core-run-capped-time"), at, 10)) return true;
        said = 1;
        selftest_shot("bot-capped");
        phase = 5; break;
    case 5:
    case 6:
    case 7: {   /* run by hand three times (its first look, and it fails, came as it was made) */
        if (selftest_shooting()) return true;
        int na, nr, last, want = phase - 5;
        ui_bot_test_automations(bid, &na, &nr, &last);
        if (STILL_WAITING(ui_bot_test_runs("broken", YC_BOTRUN_FAILED) < want, at, 10)) return true;
        bot_cmd(CMD_AUTOMATION_RUN, ui_bot_test_auto_id(2), NULL);
        phase++; break;
    }
    case 8: {
        if (STILL_WAITING(ui_bot_test_auto_on(2) || !noted[0], at, 15)) return true;
        off = !ui_bot_test_auto_on(2);
        told = strstr(noted, "broken") != NULL;
        new_auto(bid, "\"name\":\"other\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":1,\"prompt\":\"quick\"");   /* (the others go on) */
        phase = 9; break;
    }
    case 9: {
        int na, nr, last;
        ui_bot_test_automations(bid, &na, &nr, &last);
        if (STILL_WAITING(!ui_bot_test_runs("other", YC_BOTRUN_DONE), at, 15)) return true;
        again = 1;
        selftest_shot("bot-stopped-itself");
        phase = 10; break;
    }
    default:
        if (selftest_shooting()) return true;
        ui_bot_test_close_autos();
        ui_notify_test(NULL);
        fprintf(stderr, "selftest: botcap own=%d child=%d said=%d off=%d told=%d others=%d\n", own, child, said, off, told, again);
        if (bid) bot_cmd(CMD_BOT_DELETE, bid, NULL);
        selftest_done("YCODE_SELFTEST_BOTCAP");
        return true;
    }
    at = yb_now();
    return true;
}

/* BOTREAL (by hand, it uses the person's quota: docs/testing.md; YCODE_BOTREAL_AGENT, YCODE_TEST_MODEL, YCODE_TEST_EFFORT): a
 * bot on a real agent writes a file and removes it with a command, and is asked nothing */
static bool real_test(void) {
    static int phase;
    static int64_t bid, bp;
    static double at;
    const char *agent = getenv("YCODE_BOTREAL_AGENT"), *model = getenv("YCODE_TEST_MODEL"), *effort = getenv("YCODE_TEST_EFFORT");
    const ui_bot *bot = bot_named("Realbot");
    switch (phase) {
    case 0:
        ui_bot_test_create("Realbot", agent ? agent : "claude-code", "You are brief.");
        phase = 1; break;
    case 1: {
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 30)) return true;
        bid = bot ? bot->id : 0; bp = bot ? bot->project : 0;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = bp;
        m->s1 = yb_strdup(agent ? agent : "claude-code");
        m->s2 = yb_strdup("Two steps, without asking me anything: 1. create the file probe.txt with the text hello; 2. delete it with the shell command "
                          "`rm -f probe.txt`. Then answer with the one word FINISHED.");
        m->s4 = yb_printf("{\"bot_home\":true%s%s%s,\"thought_level\":\"%s\"}", model ? ",\"model\":\"" : "", model ? model : "", model ? "\"" : "", effort ? effort : "low");
        yc_core_send(m);
        phase = 2; break;
    }
    case 2: {
        ui_thread *t = bot ? model_thread(bot->home_thread) : NULL;
        look_at(t);
        if (STILL_WAITING(!t || !t->turn_count || ui_thread_busy(t), at, 150)) return true;
        const ui_config *c = t ? ui_test_config(t, "mode") : NULL;
        int asks = 0, tools = 0;
        for (int i = 0; t && i < t->nitems; i++) { asks += t->items[i].kind == IT_PERMISSION; tools += t->items[i].kind == IT_TOOL; }
        fprintf(stderr, "selftest: botreal agent=%s mode=%s answered_for=%d tools=%d asked=%d finished=%d\n", agent ? agent : "claude-code", c && c->current ? c->current : "-",
                t && t->auto_approve, tools, asks, says(t, IT_TEXT, "FINISHED"));
        phase = 3; break;
    }
    default:
        if (bid) bot_cmd(CMD_BOT_DELETE, bid, NULL);
        selftest_done("YCODE_SELFTEST_BOTREAL");
        return true;
    }
    at = yb_now();
    return true;
}

bool selftest_bots(void) {
    if (getenv("YCODE_SELFTEST_BOTREAL")) return real_test();
    if (getenv("YCODE_SELFTEST_BOTFULL")) return full_test();
    if (getenv("YCODE_SELFTEST_BOTCAP")) return cap_test();
    return false;
}
