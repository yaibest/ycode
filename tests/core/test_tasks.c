/* The background tasks agents start (core/agent/tasks.h, core/mcp/tasktool.h), with real commands: may they, how they end, what is told and to
 * whom, what a start of the app finds. Its own file of test_core.c's program. */
#include "core/agent/tasks.h"
#include "core/git/wttrees.h"
#include "core/lead/leads.h"
#include "core/mcp/mcp.h"
#include "core/mcp/tasktool.h"
#include "core/shrun.h"
#include "core/store.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int *nchecks, *nfailed;
#define CHECK(c) do { ++*nchecks; if (!(c)) { ++*nfailed; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static int64_t project;
static ya_driver quiet;              /* it only keeps what it is given */
static char *given;
static void keep_prompt(ya_conv *t, const char *text, const ya_files *files) { (void)t; (void)files; yb_replace(&given, text); }

static yc_thread *a_thread(const char *title, const char *mode) {
    yc_thread *t = yc_thread_alloc(yc_store_add_thread(project, title, "claude-code"), project);
    t->title = yb_strdup(title);
    t->agent = yb_strdup("claude-code");
    t->driver = &quiet;
    if (mode) t->config_json = yb_printf("[{\"id\":\"mode\",\"category\":\"mode\",\"currentValue\":\"%s\"}]", mode);
    t->loaded = true;
    t->next = CORE.threads;
    CORE.threads = t;
    return t;
}

static void turn(double secs) {      /* the loop, with the ticks the core's flush timer gives */
    static double ticked;
    const double end = yb_now() + secs;
    do {
        uv_run(&CORE.loop, UV_RUN_NOWAIT);
        if (yb_now() - ticked > 0.05) { ticked = yb_now(); yc_tasks_tick(); }
        uv_sleep(2);
    } while (yb_now() < end);
}

static char *said;
static bool error;
static yc_taskwait held;
static bool call(yc_thread *t, const char *tool, const char *args) {   /* true: answered at once */
    yyjson_doc *d = yyjson_read(args, strlen(args), 0);
    char *s = NULL;
    const bool now = yc_tasktool_call(t, tool, yyjson_doc_get_root(d), 0, &held, &s, &error);
    yb_replace(&said, s);
    free(s);
    yyjson_doc_free(d);
    return now;
}
static bool answered(yc_thread *t, double secs) {   /* the call held is answered in that time */
    for (const double end = yb_now() + secs; yb_now() < end; turn(0.02)) {
        char *s = NULL;
        if (!yc_tasktool_poll(t, 0, &held, &s, &error)) continue;
        yb_replace(&said, s);
        free(s);
        return true;
    }
    return false;
}
static bool says(const char *with) { const bool ok = said && strstr(said, with); if (!ok) printf("  said: %s\n", said ? said : "(nothing)"); return ok; }
static bool told(yc_thread *t, const char *with, double secs) {   /* a message came to it, and its turn began */
    for (const double end = yb_now() + secs; yb_now() < end && !given; turn(0.02)) {}
    const bool ok = given && strstr(given, with);
    if (!ok) printf("  told: %s\n", given ? given : "(nothing)");
    yb_replace(&given, NULL);
    if (t->status != TH_IDLE) yc_ev_turn_ended(t, "end_turn", NULL);
    t->ended_at = 0;
    return ok;
}
static yc_item *asks(yc_thread *t) { yc_item *it = t->nitems ? &t->items[t->nitems - 1] : NULL; return it && it->kind == IT_PERMISSION && !it->resolved ? it : NULL; }
static bool gone(const char *path, double secs) {   /* nobody writes to it any more */
    for (const double end = yb_now() + secs; yb_now() < end;) {
        size_t a = 0, b = 0;
        free(yb_fs_read(path, 1 << 20, &a));
        turn(0.4);
        free(yb_fs_read(path, 1 << 20, &b));
        if (a == b) return true;
    }
    return false;
}

static void may_it(yc_thread *full) {
    yc_thread *plan = a_thread("plan", "plan"), *ask = a_thread("asks", "acceptEdits");
    CHECK(call(plan, "start_task", "{\"command\":\"true\",\"title\":\"x\"}") && error && says("only reads") && !yc_tasks_on(plan));
    /* the person is asked, with all of the command; not while they have not answered */
    CHECK(!call(ask, "start_task", "{\"command\":\"echo yes\",\"title\":\"the tests\",\"minutes\":\"5\"}"));
    yc_item *it = asks(ask);
    CHECK(it && ask->pending == 1 && !strcmp(it->title, "ycode: start_task") && strstr(it->text.p, "\"command\":\"echo yes\"") && strstr(it->text.p, "\"minutes\":5"));
    CHECK(!answered(ask, 0.2));
    if (it) yc_permission_refuse(ask, it->seq, NULL);
    CHECK(answered(ask, 1) && error && says("The person refused it") && !ask->pending && !yc_tasks_on(ask));
    /* allowed for good: the same command is not asked about again, another one is */
    CHECK(!call(ask, "start_task", "{\"command\":\"echo yes\",\"title\":\"the tests\"}"));
    yc_task *k = yc_task_of(ask, held.task);
    it = asks(ask);
    if (it) { char *token = yb_strdup(it->token); yc_task_answer(ask, token, "always"); it->resolved = 1; ask->pending = 0; free(token); }
    CHECK(answered(ask, 5) && !error && says("ended well: exit 0") && says("<task-output>\nyes\n</task-output>") && k->state == YC_TASK_OVER);
    call(ask, "start_task", "{\"command\":\"echo yes\",\"title\":\"the tests\"}");
    CHECK(!asks(ask) && answered(ask, 5) && !error);
    CHECK(!call(ask, "start_task", "{\"command\":\"echo no\",\"title\":\"the tests\"}") && asks(ask));
    yc_tasks_turn_ended(ask);   /* the question lapses with the turn */
    CHECK(answered(ask, 1) && error && says("The turn ended"));
    CHECK(!given);              /* what a call was answered with is not told again */
    /* what is asked for is wrong */
    CHECK(call(full, "start_task", "{\"title\":\"x\"}") && error && says("A command is needed"));
    CHECK(call(full, "start_task", "{\"command\":\"true\"}") && error && says("A title is needed"));
    CHECK(call(full, "start_task", "{\"command\":\"true\",\"title\":\"x\",\"every_seconds\":\"soon\"}") && error);
    CHECK(call(full, "check_task", "{\"task\":999}") && error && says("No such task") && call(full, "check_task", "{\"stop\":true}") && error);
    CHECK(yc_tasktool_offered(full) && yc_tasktool_unasked(full, "start_task") && !yc_tasktool_unasked(full, "start_thread"));
    full->bot_low = true;
    CHECK(!yc_tasktool_offered(full) && call(full, "start_task", "{\"command\":\"true\",\"title\":\"x\"}") && error);
    full->bot_low = false;
}

static void once(yc_thread *t, const char *root) {
    char path[1200], args[1600];
    /* it goes on after the answer; its conversation is woken when it is over, by a card of its own */
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.2");
    CHECK(!call(t, "start_task", "{\"command\":\"printf 'a\\\\033[31mb'; sleep 1; echo; echo last; exit 3\",\"title\":\"build\"}"));
    CHECK(answered(t, 2) && !error && says("goes on in the background") && says("/tasks/") && yc_tasks_on(t) && yc_tasks_going() == 1);
    yb_buf b = { 0 };
    yc_tasks_lines(t, &b);
    char *lines = yb_buf_take(&b), id[32];
    snprintf(id, sizeof id, "yc:%lld", (long long)held.task);
    CHECK(lines && !strncmp(lines, id, strlen(id)) && strstr(lines, "\tshell\tbuild\ts\t/") && strstr(lines, "\t3600000\t"));
    free(lines);
    CHECK(!strncmp(yc_task_command(t->id, id), "printf", 6) && !yc_task_command(t->id + 1, id) && !yc_task_command(t->id, "bg1"));
    CHECK(told(t, "failed: exit 3, after 1 s.", 5) && !yc_tasks_on(t));
    const yc_item *m = NULL;
    for (int i = 0; i < t->nitems; i++) if (t->items[i].kind == IT_USER) m = &t->items[i];
    CHECK(m && m->input && strstr(m->input, "\"kind\":\"ended\"") && strstr(m->input, "\"title\":\"build\"") && strstr(m->input, "\"end\":\"error\"") && strstr(m->input, "\"cmd\":\"printf"));
    CHECK(m && strstr(m->text.p, "<task-output>\n```\nab\nlast\n```\n</task-output>"));
    CHECK(call(t, "check_task", "{}") && !error && says("build\tfailed\t1 s\tprintf"));
    /* over before the answer: only the answer says it */
    call(t, "start_task", "{\"command\":\"nonesuch-command-x\",\"title\":\"typo\"}");
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "3");
    CHECK(answered(t, 5) && error && says("exit 127"));
    turn(0.3);
    CHECK(!given && !t->nqueue);
    /* stopped by the person: told; by its agent: not. Its whole group goes */
    snprintf(path, sizeof path, "%s/beat", root);
    snprintf(args, sizeof args, "{\"command\":\"(while :; do echo x >> '%s'; sleep 0.05; done) & wait\",\"title\":\"beats\"}", path);
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.3");
    call(t, "start_task", args);
    CHECK(answered(t, 3) && !error);
    snprintf(id, sizeof id, "yc:%lld", (long long)held.task);
    CHECK(!yc_task_stop_id(t, "bg1") && yc_task_stop_id(t, id) && told(t, "was stopped by the person", 5) && gone(path, 5));
    call(t, "start_task", args);
    CHECK(answered(t, 3) && !error);
    snprintf(args, sizeof args, "{\"task\":%lld,\"stop\":true}", (long long)held.task);
    CHECK((call(t, "check_task", args) || answered(t, 5)) && !error && says("is stopped") && gone(path, 5) && !given);
    /* a call that nobody waits for any more: a message */
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "9");
    call(t, "start_task", "{\"command\":\"sleep 0.3; echo heard\",\"title\":\"left\"}");
    CHECK(told(t, "heard", 6));
    /* its deadline, and too much output; as many as there may be */
    call(t, "start_task", "{\"command\":\"echo begun; sleep 60\",\"title\":\"long\",\"minutes\":1}");
    yc_task *k = yc_task_of(t, held.task);
    turn(0.3);
    k->until = k->began;
    CHECK(answered(t, 5) && !error && says("did not end in its time") && says("begun"));
    call(t, "start_task", "{\"command\":\"yes 0123456789012345678901234567890123456789\",\"title\":\"noise\"}");
    CHECK(answered(t, 30) && says("more than 64 MB") && says("The end of what it printed.") && !yc_tasks_on(t));
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.05");
    for (int i = 0; i < YC_TASKS_EACH; i++) { call(t, "start_task", "{\"command\":\"sleep 30\",\"title\":\"one of many\"}"); answered(t, 2); }
    CHECK(call(t, "start_task", "{\"command\":\"true\",\"title\":\"x\"}") && error && says("as many as it may have") && says("one of many\truns\t"));
}

/* in the worktree its agent went into, and in its own folder again once it left; the one goes with the worktree, the other does not */
static void where(yc_thread *t, const char *root) {
    char tree[1200];
    snprintf(tree, sizeof tree, "%s-tree", root);
    CHECK(yb_fs_mkdirs(tree, YB_FS_SHARED, NULL));
    const int64_t w = yc_store_wt_add_found(project, tree, "ycode/one", "main", "0");
    CHECK(yc_tree_attach(t, w, YC_TREE_FOUND));
    yc_tree_set_at(t, w);
    CHECK(t->at_tree == w);
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.3");
    call(t, "start_task", "{\"command\":\"sleep 30\",\"title\":\"there\"}");
    CHECK(answered(t, 3) && !error && says("in the background, in ") && says(tree));
    yc_task *there = yc_task_of(t, held.task);
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "9");
    call(t, "start_task", "{\"command\":\"basename \\\"$PWD\\\"\",\"title\":\"where\"}");
    CHECK(answered(t, 5) && !error && says("\ntasks-root-tree\n") && says("\nIts folder: ") && says(tree));
    yc_tree_set_at(t, 0);
    call(t, "start_task", "{\"command\":\"basename \\\"$PWD\\\"\",\"title\":\"where\"}");
    CHECK(answered(t, 5) && !error && says("\ntasks-root\n"));
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.3");
    call(t, "start_task", "{\"command\":\"sleep 30\",\"title\":\"here\"}");
    CHECK(answered(t, 3) && !error);
    yc_task *here = yc_task_of(t, held.task);
    yc_tasks_dir_gone(tree);
    CHECK(told(t, "its folder is being deleted", 5) && there && there->state == YC_TASK_OVER && here && here->state == YC_TASK_ON);
    yc_tree_unmade(w);
    yc_tasks_thread_gone(t->id);
}

static bool takes;                   /* its agent takes what comes in the middle of a turn */
static char *into;
static bool keep_steer(ya_conv *t, const char *text, const ya_files *files) { (void)t; (void)files; if (takes) yb_replace(&into, text); return takes; }
static const yc_item *newest(const yc_thread *t, int kind) { for (int i = t->nitems - 1; i >= 0; i--) if (t->items[i].kind == kind) return &t->items[i]; return NULL; }
static bool over_soon(int64_t id, yc_thread *t) {
    const yc_task *k = yc_task_of(t, id);
    for (const double end = yb_now() + 5; k && k->state != YC_TASK_OVER && yb_now() < end; turn(0.02)) {}
    return k && k->state == YC_TASK_OVER;
}

/* it ends while a turn of its conversation runs: told in that turn, and no turn more for it; to an agent that does not take that, after the turn, unless it asks before */
static void at_work(yc_thread *t) {
    #define SLOW "{\"command\":\"echo made; sleep 0.8; echo it\",\"title\":\"slow\"}"
    static int here;
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.2");
    quiet.steer = keep_steer;
    t->drv = (void *)&here;
    takes = true;
    t->status = TH_RUNNING;
    call(t, "start_task", SLOW);
    CHECK(answered(t, 3) && !error && says("also in the middle of your turn"));
    CHECK(over_soon(held.task, t) && into && strstr(into, "(\"slow\") ended well: exit 0") && strstr(into, "made\nit\n") && !strstr(into, "your last turn"));
    const yc_item *s = newest(t, IT_STEER);
    CHECK(s && s->resolved == YC_STEER_REPORT && s->input && strstr(s->input, "\"kind\":\"ended\"") && yc_item_carded(s) && !t->nqueue && !yc_tasks_on(t));
    char *ran = yc_work_ran(t->items, t->nitems);
    CHECK(strstr(ran, "  ok: echo made; sleep 0.8; echo it\n"));   /* (what it ran, for who judges its work) */
    free(ran);
    yc_ev_turn_ended(t, "end_turn", NULL);
    t->ended_at = 0;
    turn(0.3);
    CHECK(!given && t->status == TH_IDLE);
    /* refused after all, its turn being over: it waits as a report does */
    t->status = TH_RUNNING;
    yc_ev_steer_failed(t, into);
    CHECK(t->nqueue == 1 && t->queue[0].reports == 1 && t->queue[0].cards && strstr(t->queue[0].cards, "\"task\":") && newest(t, IT_STEER)->status == TS_SKIPPED);
    yc_queue_untask(t, held.task);
    CHECK(!t->nqueue);
    yb_replace(&into, NULL);
    /* it does not take it, or is being stopped: after the turn, said that it is of then */
    for (int i = 0; i < 2; i++) {
        takes = i == 1;
        t->cancel_at = i == 1 ? yb_now() : 0;
        t->status = TH_RUNNING;
        call(t, "start_task", SLOW);
        CHECK(answered(t, 3) && over_soon(held.task, t) && !into && t->nqueue == 1 && t->queue[0].reports == 1 && strstr(t->queue[0].text, "It ended while you were at work on your last turn."));
        if (!i) {   /* it asks meanwhile: told then, and not once more */
            char args[80];
            snprintf(args, sizeof args, "{\"task\":%lld}", (long long)held.task);
            CHECK(call(t, "check_task", args) && !error && says("made\nit\n") && !t->nqueue);
        }
        t->cancel_at = 0;
        yc_ev_turn_ended(t, "end_turn", NULL);
        t->ended_at = 0;
        if (i) CHECK(told(t, "ended well: exit 0", 3));
        else { turn(0.3); CHECK(!given); }
    }
    /* over ACP a message put in ends the command that runs: never for a report */
    CHECK(YA_DRIVER_ACP.steer && yc_takes_reports(t));
    t->driver = &YA_DRIVER_ACP;
    CHECK(!yc_takes_reports(t));
    t->driver = &quiet;
    t->drv = NULL;
    quiet.steer = NULL;
    #undef SLOW
}

static void looks(yc_thread *t, const char *root) {
    char path[1200], args[1600];
    snprintf(path, sizeof path, "%s/over", root);
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "9");
    snprintf(args, sizeof args, "{\"command\":\"if [ -f '%s' ]; then echo success; else echo in progress; exit 1; fi\",\"title\":\"CI\",\"every_seconds\":1}", path);
    call(t, "start_task", args);
    CHECK(answered(t, 5) && !error && says("Its first look: exit 1, so it is not over yet; it is looked at again every 15 s") && says("in progress"));
    yc_task *k = yc_task_of(t, held.task);
    k->next = 1;   /* (now) */
    turn(0.4);
    CHECK(k->looks == 2 && k->state == YC_TASK_ON && !given);
    CHECK(yb_fs_write_file(path, "", 0, 0600, NULL));
    k->next = 1;
    CHECK(told(t, "is over: its command exited with 0", 5) && k->state == YC_TASK_OVER && !strcmp(k->out, "success"));
    /* one that can never be over; its time is up */
    call(t, "start_task", "{\"command\":\"nonesuch-command-x\",\"title\":\"typo\",\"every_seconds\":60}");
    CHECK(answered(t, 5) && error && says("its command cannot be run (exit 127)"));
    call(t, "start_task", "{\"command\":\"echo still; exit 1\",\"title\":\"never\",\"every_seconds\":60}");
    CHECK(answered(t, 5) && !error);
    k = yc_task_of(t, held.task);
    k->until = k->began;
    CHECK(told(t, "it was still not over (the last: exit 1)", 5));
}

static bool in_table(int64_t id);
static int64_t looked_for;
static bool found;
static void on_row(void *u, const yc_task *k) { (void)u; found |= k->id == looked_for; }
static bool in_table(int64_t id) { looked_for = id; found = false; yc_store_load_tasks(on_row, NULL); return found; }

/* the app was ended while they went on: what is looked at goes on, what ran is told to be gone. Its conversation deleted: nothing is left */
static void again(yc_thread *t) {
    uv_os_setenv("YCODE_TASK_HOLD_SECS", "0.1");
    call(t, "start_task", "{\"command\":\"echo half; sleep 30\",\"title\":\"cut\"}");
    CHECK(answered(t, 3) && in_table(held.task));
    const int64_t cut = held.task;
    turn(0.3);
    call(t, "start_task", "{\"command\":\"echo wait; exit 1\",\"title\":\"looked at\",\"every_seconds\":60}");
    CHECK(answered(t, 5));
    const int64_t look = held.task;
    /* as if the process went: they are forgotten here, their rows are not */
    yc_task *k[8];
    const int n = yc_tasks_each(t, k, 8);
    for (int i = 0; i < n; i++) if (k[i]->state == YC_TASK_ON) { if (k[i]->run) yc_shrun_end(k[i]->run); k[i]->run = NULL; k[i]->thread = -1; k[i]->state = YC_TASK_OVER; k[i]->told = true; k[i]->id += 1000000; }
    turn(0.2);
    yc_tasks_load();
    yc_tasks_go();
    CHECK(told(t, "YCode itself was ended while it ran", 5) && !in_table(cut) && in_table(look));
    yc_task *l = yc_task_of(t, look);
    CHECK(l && l->state == YC_TASK_ON);
    for (const double end = yb_now() + 5; l && !l->out && yb_now() < end; turn(0.05)) {}
    CHECK(l && l->looks == 1 && l->out && !strcmp(l->out, "wait"));
    /* its folder goes */
    yc_tasks_dir_gone("/nowhere");
    CHECK(yc_tasks_on(t));
    yc_tasks_dir_gone(yc_thread_cwd(t));
    CHECK(told(t, "its folder is being deleted", 5) && !yc_tasks_on(t));
    call(t, "start_task", "{\"command\":\"sleep 30\",\"title\":\"with it\"}");
    CHECK(answered(t, 3) && in_table(held.task));
    yc_tasks_thread_gone(t->id);
    CHECK(!yc_tasks_on(t) && !in_table(held.task) && !yc_tasks_going());
    for (const double end = yb_now() + 5; yc_shrun_running() && yb_now() < end; turn(0.05)) {}
    CHECK(!yc_shrun_running());
}

void test_tasks(const char *dir, int *checks, int *failed) {
    char path[1100], root[1100];
    nchecks = checks;
    nfailed = failed;
    snprintf(path, sizeof path, "%s/tasks.db", dir);
    snprintf(root, sizeof root, "%s/tasks-root", dir);
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    uv_os_setenv("YCODE_REPORT_THROTTLE_SECS", "0");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    project = p->id;
    yc_queues_init(&CORE.loop);
    quiet = YA_DRIVER_CLAUDE;
    quiet.prompt = keep_prompt;
    yc_tasks_go();
    yc_thread *t = a_thread("full", "bypassPermissions");
    may_it(t);
    once(t, root);
    yc_tasks_thread_gone(t->id);   /* (those of the last check) */
    where(t, root);
    at_work(t);
    yc_tasks_thread_gone(t->id);
    looks(t, root);
    again(t);
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    uv_os_unsetenv("YCODE_TASK_HOLD_SECS");
    uv_os_unsetenv("YCODE_REPORT_THROTTLE_SECS");
    free(said);
    said = NULL;
}
