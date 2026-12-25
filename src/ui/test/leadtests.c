/* The self tests of plan 30's list of work (docs/design/lead/; tests/run.sh runs each): what the person puts on it is done by a
 * conversation of its own in a worktree of its own, judged, merged and found there. One a variable YCODE_SELFTEST_<NAME>;
 * owntests.c's selftest_own calls them. By the commands and the resources alone, as any client has them. Mock agents only: the mock
 * Claude runs the commands an item's brief has ("ycode ops"). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* ---- the list as a client has it ---- */

typedef struct { yc_rkey key; yyjson_doc *doc; uint64_t ver; } kept;   /* a resource's JSON, read once a version */

static yyjson_val *now(kept *k, yc_rkey key) {   /* NULL: not here yet */
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    if (r->state != RS_READY || !r->blob) return NULL;
    if (!k->doc || k->ver != r->ver || k->key.id != key.id || k->key.n != key.n) {
        yyjson_doc_free(k->doc);
        k->doc = yyjson_read(r->blob, r->n, 0);
        k->ver = r->ver;
        k->key = key;
    }
    return yyjson_doc_get_root(k->doc);
}

static yyjson_val *list(int64_t project) { static kept k; return now(&k, (yc_rkey){ RK_LEAD, project, 0, NULL }); }
static yyjson_val *over(int64_t project) { static kept k; return now(&k, (yc_rkey){ RK_LEADDONE, project, 0, NULL }); }
static yyjson_val *happened(int64_t project) { static kept k; return now(&k, (yc_rkey){ RK_LEADLOG, project, 0, NULL }); }
static yyjson_val *whole(int64_t item) { static kept k; return item > 0 ? now(&k, (yc_rkey){ RK_WORK, item, 0, NULL }) : NULL; }

static int64_t num(yyjson_val *o, const char *key) { return yyjson_get_sint(yyjson_obj_get(o, key)); }
static const char *str(yyjson_val *o, const char *key) { const char *s = yyjson_get_str(yyjson_obj_get(o, key)); return s ? s : ""; }

static yyjson_val *titled(yyjson_val *listed, const char *title) {
    size_t i, n;
    yyjson_val *w;
    yyjson_arr_foreach(yyjson_obj_get(listed, "works"), i, n, w) if (!strcmp(str(w, "title"), title)) return w;
    return NULL;
}

static bool is(yyjson_val *w, int state, int whom, int why) {   /* (one of the list) */
    return w && num(w, "state") == state && num(w, "whom") == whom && num(w, "why") == why;
}

static bool was(int64_t project, int kind, int whose, const char *title) {   /* that is among what happened */
    size_t i, n;
    yyjson_val *r;
    yyjson_arr_foreach(yyjson_obj_get(happened(project), "rows"), i, n, r)
        if (num(r, "kind") == kind && num(r, "whose") == whose && !strcmp(str(r, "title"), title)) return true;
    return false;
}

static void work(int64_t project, int what, int64_t item, const char *s1) {   /* CMD_WORK, as the person */
    yc_msg *m = yc_msg_new(CMD_WORK);
    m->project = project;
    m->i1 = what;
    m->ver = (uint64_t)item;
    if (s1) m->s1 = yb_strdup(s1);
    yc_core_send(m);
}

static void set_work(int64_t project, char *json) { work(project, YC_WORKCMD_SET, 0, json); free(json); }   /* (taken) */

static void keep(int64_t project, int64_t thread) {   /* the main conversation, 0 none */
    yc_msg *m = yc_msg_new(CMD_LEAD);
    m->project = project;
    m->thread = thread;
    m->i1 = YC_LEADCMD_KEEPER;
    yc_core_send(m);
}

static int64_t titled_thread(const char *title) {   /* the newest conversation of that title */
    int64_t id = 0;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id > id && M.threads[i]->title && !strcmp(M.threads[i]->title, title)) id = M.threads[i]->id;
    return id;
}

static const ui_item *user_item(const ui_thread *t, int nth) {   /* what was said to it, from the first (0) on, or from the last (-1) back; its content here */
    const ui_item *it = NULL;
    for (int i = 0, k = 0; t && i < t->nitems; i++) if (t->items[i].kind == IT_USER && (nth < 0 || k++ == nth)) it = &t->items[i];
    return it && it->loaded ? it : NULL;
}

static bool says(const ui_item *it, const char *what) {
    const bool yes = it && it->text.len && strstr(it->text.p, what);
    if (!yes) fprintf(stderr, "selftest: worklist: not said: %s\n--- %.*s\n", what, it ? (int)yb_utf8_cut(it->text.p ? it->text.p : "", it->text.len, 1200) : 6, it && it->text.p ? it->text.p : "(none)");
    return yes;
}

static bool git(const char *folder, const char *a, const char *b, const char *c, const char *d) {
    char *argv[] = { "git", (char *)a, (char *)b, (char *)c, (char *)d, NULL };
    return yb_run(folder, argv, NULL, NULL, 0) == 0;
}

/* WORKLIST: two items by the person, the second after the first. The first is started: a conversation and a worktree of its own; back,
 * with the files it changed; returned with what is wrong, back again; passed; merged with git: found there, the second is free. A main
 * conversation from then on: the second's report comes to it. That one dropped: the list is empty. Shot worklist: an item's conversation */
#define HELLO "Say hello"
#define AFTER "Say it twice"
static bool list_test(ui_thread *t) {
    static int phase, added, started, back, files, order, returned, passed, merged, freed, told, dropped, log, counts;
    static int64_t project, a, b, th, second, lead;
    static char folder[700], tree[700], branch[200];
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL, *x = second > 0 ? model_thread(second) : NULL, *k = lead > 0 ? model_thread(lead) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *wa = titled(l, HELLO), *wb = titled(l, AFTER);
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        M.diff_open = false;
        set_work(project, yb_strdup("{\"add\":[{\"ref\":\"one\",\"title\":\"" HELLO "\",\"said\":\"I want it to say hello\",\"done\":\"hello.txt says hello\",\"who\":\"mock-claude\","
            "\"brief\":\"ycode ops: worklist-a.json [{\\\"run\\\":\\\"echo hello > hello.txt && echo more >> README.md && git add . && git commit -qm hello\\\"},{\\\"sleep\\\":0.5}]\"},"
            "{\"title\":\"" AFTER "\",\"after\":[\"one\"],\"who\":\"mock-claude\","
            "\"brief\":\"ycode ops: worklist-b.json [{\\\"run\\\":\\\"cat hello.txt >> hello.txt.new\\\"},{\\\"sleep\\\":0.5}]\"}]}"));
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!wa || !wb, at, 10)) return true;
        a = num(wa, "id"); b = num(wb, "id");
        added = is(wa, YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START) && is(wb, YC_WORK_QUEUED, YC_FOR_ITEM, YC_WAIT_AFTER) && num(wb, "item") == a && num(wa, "source") == YC_WORK_SAID;
        set_work(project, yb_printf("{\"start\":[%lld]}", (long long)a));
        at = yb_now(); phase = 2; break;
    case 2:
        th = num(wa, "thread");
        if (STILL_WAITING(!w || !w->worktree || num(wa, "state") != YC_WORK_DOING, at, 20)) return true;   /* (w: of the frame before's) */
        yb_snprintf(tree, sizeof tree, "%s", w && w->worktree ? w->worktree : "");
        yb_snprintf(branch, sizeof branch, "%s", w && w->branch ? w->branch : "");
        started = w && w->title && !strcmp(w->title, HELLO) && *branch && strcmp(tree, folder) && !num(wb, "thread");
        ui_select_thread(th);
        at = yb_now(); phase = 3; break;
    case 3: {
        yyjson_val *o = whole(a);
        const ui_item *first = user_item(w, 0);
        if (STILL_WAITING(!is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) || num(o, "state") != YC_WORK_BACK || !first, at, 30)) return true;
        back = !strcmp(str(o, "report"), "Ran them.") && !num(o, "backs") && !(num(o, "flags") & YC_WORKF_EMPTY) && is(wb, YC_WORK_QUEUED, YC_FOR_ITEM, YC_WAIT_AFTER);
        files = !strcmp(str(o, "files"), "README.md +1 -0\nhello.txt +1 -0") && !strcmp(str(o, "branch"), branch) && !strcmp(str(o, "tree"), tree);
        if (!files) fprintf(stderr, "selftest: worklist files \"%s\" branch %s tree %s\n", str(o, "files"), str(o, "branch"), str(o, "tree"));
        order = says(first, "> I want it to say hello") && says(first, "hello.txt says hello") && says(first, HELLO) && says(first, "commit it to this worktree's branch");
        selftest_shot("worklist");
        phase = 4; break;
    }
    case 4:
        if (selftest_shooting()) return true;
        set_work(project, yb_printf("{\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"It is to say hello to all. ycode ops: worklist-c.json "
                                    "[{\\\"run\\\":\\\"echo hello all > hello.txt && git commit -qam all\\\"},{\\\"sleep\\\":0.5}]\"}]}", (long long)a));
        at = yb_now(); phase = 5; break;
    case 5: {
        const ui_item *last = user_item(w, -1);
        if (STILL_WAITING(num(wa, "backs") != 1 || !is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) || !last || last == user_item(w, 0), at, 30)) return true;
        returned = says(last, "It is to say hello to all.") && num(wa, "thread") == th;
        set_work(project, yb_printf("{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)a));
        at = yb_now(); phase = 6; break;
    }
    case 6:
        if (STILL_WAITING(!is(wa, YC_WORK_DONE, YC_FOR_PERSON, YC_WAIT_MERGE), at, 10)) return true;
        passed = is(wb, YC_WORK_QUEUED, YC_FOR_ITEM, YC_WAIT_AFTER);
        if (!git(folder, "merge", "-q", "--no-edit", branch)) fprintf(stderr, "selftest: worklist: %s is not merged\n", branch);
        at = yb_now(); phase = 7; break;
    case 7:
        if (STILL_WAITING(wa || num(over(project), "total") != 1 || !is(wb, YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START), at, 75)) return true;
        fprintf(stderr, "selftest: worklist found after %.1f s\n", yb_now() - at);
        merged = !wa && num(yyjson_arr_get_first(yyjson_obj_get(over(project), "works")), "id") == a && num(yyjson_obj_get(l, "today"), "done") == 1;
        freed = is(wb, YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START);
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "worklist: you keep the list", 0, 0);
        at = yb_now(); phase = 8; break;
    case 8:
        lead = titled_thread("worklist: you keep the list");
        if (STILL_WAITING(!lead || !k || ui_thread_busy(k) || k->turns < 1, at, 20)) return true;
        keep(project, lead);
        set_work(project, yb_printf("{\"start\":[%lld]}", (long long)b));
        ui_select_thread(lead);
        at = yb_now(); phase = 9; break;
    case 9: {   /* its report, to the one that keeps the list */
        second = num(wb, "thread");
        const ui_item *last = user_item(k, -1);
        if (STILL_WAITING(!is(wb, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || !last || !last->title || strcmp(last->title, "report") || ui_thread_busy(k), at, 40)) return true;
        told = says(last, AFTER) && says(last, "hello.txt.new +1 -0") && says(last, "Ran them.") && x && x->driven == lead && x->origin == lead;
        set_work(project, yb_printf("{\"drop\":[{\"id\":%lld,\"why\":\"once is enough\"}]}", (long long)b));
        at = yb_now(); phase = 10; break;
    }
    case 10:
        if (STILL_WAITING(wb || num(over(project), "total") != 2 || !was(project, YC_WL_DROPPED, YC_BY_PERSON, AFTER), at, 10)) return true;
        dropped = l && !yyjson_arr_size(yyjson_obj_get(l, "works")) && num(l, "thread") == lead;
        log = was(project, YC_WL_ADDED, YC_BY_PERSON, HELLO) && was(project, YC_WL_STARTED, YC_BY_APP, HELLO) && was(project, YC_WL_BACK, YC_BY_WORKER, HELLO) &&
              was(project, YC_WL_RETURNED, YC_BY_PERSON, HELLO) && was(project, YC_WL_PASSED, YC_BY_PERSON, HELLO) && was(project, YC_WL_MERGED, YC_BY_APP, HELLO);
        ui_res_refresh((yc_rkey){ RK_STATS, 0, 0, NULL });
        at = yb_now(); phase = 11; break;
    case 11: {
        const ui_res *r = ui_res_use((yc_rkey){ RK_STATS, 0, 0, NULL }, YC_PRIO_VISIBLE);
        const char *s = r->blob ? strstr(r->blob, "\nlead\t") : NULL;
        unsigned long n[10] = { 0 };
        int lists = 0, works = -1;
        if (s) sscanf(s, "\nlead\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5], &n[6], &n[7], &n[8], &n[9], &lists, &works);
        counts = n[3] == 2 && n[4] == 3 && !n[5] && n[6] == 1 && !n[7] && !n[8] && !n[9] && lists == 1 && !works;   /* started, back, held up, merged, lost, not written, given up */
        if (STILL_WAITING(!counts, at, 5)) { if (r->state == RS_READY && !r->refreshing) ui_res_refresh((yc_rkey){ RK_STATS, 0, 0, NULL }); return true; }
        if (!counts) fprintf(stderr, "selftest: worklist counts %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %d %d\n", n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8], n[9], lists, works);
        fprintf(stderr, "selftest: worklist added=%d started=%d order=%d back=%d files=%d returned=%d passed=%d merged=%d freed=%d told=%d dropped=%d log=%d counts=%d\n",
                added, started, order, back, files, returned, passed, merged, freed, told, dropped, log, counts);
        keep(project, 0);
        const int64_t gone[] = { th, second, lead };
        for (int i = 0; i < 3; i++) if (gone[i] > 0) ui_cmd(CMD_DELETE_THREAD, 0, gone[i], NULL, NULL, 0, 0);
        phase = 12; break;
    }
    default: selftest_done("YCODE_SELFTEST_WORKLIST");
    }
    return true;
}

/* WORKLIST=left, then =after: the core goes in the middle of an item (its conversation at work). Started again it goes on by itself, comes
 * back, and passed it is over: it changed nothing */
#define LONG "One that takes long"
static bool left_test(ui_thread *t) {
    static int phase, on, back;
    static int64_t project, a, th;
    static double at;
    const bool after = !strcmp(getenv("YCODE_SELFTEST_WORKLIST"), "after");
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *wa = titled(l, LONG);
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        if (!after) set_work(project, yb_strdup("{\"add\":[{\"ref\":\"long\",\"title\":\"" LONG "\",\"who\":\"mock-claude\",\"brief\":\"ycode ops: worklist-d.json [{\\\"sleep\\\":60}]\"}],\"start\":[\"long\"]}"));
        at = yb_now(); phase = after ? 2 : 1; break;
    case 1:
        th = num(wa, "thread");
        if (STILL_WAITING(!w || !ui_thread_busy(w) || num(wa, "why") != YC_WAIT_WORK, at, 20)) return true;
        if (yb_now() - at < 2) return true;   /* (its agent has begun) */
        fprintf(stderr, "selftest: worklist left=%d\n", is(wa, YC_WORK_DOING, YC_FOR_WORKER, YC_WAIT_WORK));
        phase = 5; break;
    case 2: {
        th = num(wa, "thread");
        if (th && M.selected != th) ui_select_thread(th);
        const ui_item *last = user_item(w, -1);
        if (STILL_WAITING(!is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) || !last || ui_thread_busy(w), at, 40)) return true;
        a = num(wa, "id");
        on = user_item(w, 0) != last;
        back = (num(wa, "flags") & YC_WORKF_EMPTY) && !num(wa, "fails");
        set_work(project, yb_printf("{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)a));
        at = yb_now(); phase = 3; break;
    }
    case 3:
        if (STILL_WAITING(wa || num(over(project), "total") != 1 || !was(project, YC_WL_MERGED, YC_BY_APP, LONG), at, 10)) return true;
        fprintf(stderr, "selftest: worklist again on=%d back=%d over=%d\n", on, back, l && !wa && num(yyjson_arr_get_first(yyjson_obj_get(over(project), "works")), "id") == a);
        if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        phase = 5; break;
    default: selftest_done("YCODE_SELFTEST_WORKLIST");
    }
    return true;
}

bool selftest_lead(void) {
    ui_thread *t = model_thread(M.selected);
    const char *how = getenv("YCODE_SELFTEST_WORKLIST");
    if (how) return !strcmp(how, "left") || !strcmp(how, "after") ? left_test(t) : list_test(t);
    return false;
}
