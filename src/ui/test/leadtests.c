/* The self tests of plan 30's list of work (docs/design/lead/; tests/run.sh runs each): what the person puts on it is done by a
 * conversation of its own in a worktree of its own, judged, merged and found there. One a variable YCODE_SELFTEST_<NAME>;
 * owntests.c's selftest_own calls them. By the commands and the resources alone, as any client has them. Mock agents: the mock Claude
 * runs the commands an item's brief has ("ycode ops"). LEADREAL, by hand: a real one. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "ui/views/lead_internal.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/notify.h"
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

static void keep(int64_t project, int64_t thread) {   /* the main conversation, 0 none. One at a time (a new list does YC_LEAD_TOGETHER_NEW): what is looked at here is one after another */
    yc_msg *one = yc_msg_new(CMD_LEAD);
    one->project = project;
    one->i1 = YC_LEADCMD_SET;
    one->s1 = yb_strdup("{\"together\":1}");
    if (thread) yc_core_send(one);
    else yc_msg_free(one);
    yc_msg *m = yc_msg_new(CMD_LEAD);
    m->project = project;
    m->thread = thread;
    m->i1 = YC_LEADCMD_KEEPER;
    yc_core_send(m);
}

static void by_hand(int64_t project) {   /* the person starts each from then on */
    yc_msg *m = yc_msg_new(CMD_LEAD);
    m->project = project;
    m->i1 = YC_LEADCMD_MODE;
    m->i2 = YC_LEAD_HAND;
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

/* what was posted while a test had the notices (as if the person looked elsewhere) */
static struct { char id[40], title[160], body[600]; } note[16];
static int nnotes;
static void note_sink(const char *id, const char *title, const char *body, bool ask) {
    (void)ask;
    const int i = nnotes++ % 16;
    yb_snprintf(note[i].id, sizeof note[i].id, "%s", id);
    yb_snprintf(note[i].title, sizeof note[i].title, "%s", title);
    yb_snprintf(note[i].body, sizeof note[i].body, "%s", body);
}
static int noted(const char *what, int64_t of, const char *body) {   /* how many there are of that ("lead", "end"), of that project or conversation; body: that its words have, NULL whatever */
    char id[40];
    int n = 0;
    yb_snprintf(id, sizeof id, "%s-%lld", what, (long long)of);
    for (int i = 0; i < nnotes && i < 16; i++) n += !strcmp(note[i].id, id) && (!body || strstr(note[i].body, body));
    return n;
}

/* WORKLIST: two items by the person, the second after the first. The first is started: a conversation and a worktree of its own; back,
 * with the files it changed, and one notice says so, the list's: clicked, the list is there; returned with what is wrong, back again; passed; merged with git: found there, the second is free. A main
 * conversation from then on: the second's report comes to it. That one dropped: the list is empty. Shot worklist: an item's conversation */
#define HELLO "Say hello"
#define AFTER "Say it twice"
static bool list_test(ui_thread *t) {
    static int phase, added, started, back, files, order, called, returned, since, passed, merged, freed, told, dropped, log, counts;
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
        nnotes = 0;
        ui_notify_test(note_sink);
        set_work(project, yb_strdup("{\"add\":[{\"ref\":\"one\",\"title\":\"" HELLO "\",\"said\":\"I want it to say hello\",\"done\":\"hello.txt says hello\",\"who\":\"mock-claude\","
            "\"brief\":\"ycode ops: worklist-a.json [{\\\"run\\\":\\\"echo hello > hello.txt && echo more >> README.md\\\"},{\\\"message\\\":\\\"Say hello, and more\\\"},{\\\"sleep\\\":0.5}]\"},"
            "{\"title\":\"" AFTER "\",\"after\":[\"one\"],\"who\":\"mock-claude\","
            "\"brief\":\"ycode ops: worklist-b.json [{\\\"run\\\":\\\"cat hello.txt > .env\\\"},{\\\"sleep\\\":0.5}]\"}]}"));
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
        order = says(first, "> I want it to say hello") && says(first, "hello.txt says hello") && says(first, HELLO) && says(first, "ycode commits them to this worktree's branch");
        char *subject = NULL, *ask[] = { "git", "log", "-1", "--format=%s", NULL };   /* (it did not commit it: the program did, with its message) */
        back = back && yb_run(tree, ask, NULL, &subject, 400) == 0 && subject && !strcmp(subject, "Say hello, and more\n");
        free(subject);
        selftest_shot("worklist");
        at = yb_now(); phase = 30; break;
    }
    case 30: {   /* the one notice there is: the list's */
        if (selftest_shooting() || STILL_WAITING(!noted("lead", project, HELLO), at, 5)) return true;
        char *id = yb_printf("lead-%lld", (long long)project);
        called = noted("lead", project, NULL) == 1 && !noted("end", th, NULL) && w && w->listed && ui_leads_waiting() == 1;
        ui_lead_open(project);   /* (from its page) */
        ui_notify_test_answer(id, YB_NOTIFY_OPEN);
        free(id);
        at = yb_now(); phase = 31; break;
    }
    case 31: {   /* to the conversation of the one that waits */
        const ui_thread *page = ui_shown_thread();
        const bool so = page && page->id == th && ui_lead_page_of(page) == project;
        if (STILL_WAITING(!so, at, 5)) return true;
        called = called && so;
        ui_select_thread(th);
        phase = 4; break;
    }
    case 4:
        set_work(project, yb_printf("{\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"It is to say hello to all. ycode ops: worklist-c.json "
                                    "[{\\\"run\\\":\\\"echo hello all > hello.txt\\\"},{\\\"sleep\\\":0.5}]\"}]}", (long long)a));
        at = yb_now(); phase = 5; break;
    case 5: {
        const ui_item *last = user_item(w, -1);
        if (STILL_WAITING(num(wa, "backs") != 1 || !is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) || !last || last == user_item(w, 0), at, 30)) return true;
        returned = says(last, "It is to say hello to all.") && num(wa, "thread") == th;
        if (STILL_WAITING(noted("lead", project, HELLO) != 2, at, 35)) return true;   /* (once more: it came back once more) */
        called = called && noted("lead", project, NULL) == 2 && !noted("end", th, NULL);
        ui_notify_test(NULL);
        lead_show_changes(th);
        at = yb_now(); phase = 20; break;
    }
    case 20: {   /* all it changed since it began, what the turn before the last committed too, and one file as it is now */
        const ui_diff_text *d = NULL;
        bool readme = false;
        const bool there = M.diff_turn == YC_TURN_TREE && w && M.diff_tree == w->wt_id && M.ndiff == 2;
        for (int i = 0; there && i < M.ndiff; i++) {
            if (!strcmp(M.diff_files[i].path, "hello.txt")) d = model_diff_text(&M.diff_files[i], YC_PRIO_VISIBLE);
            readme |= !strcmp(M.diff_files[i].path, "README.md");
        }
        since = readme && d && d->new_text && !strcmp(d->new_text, "hello all\n") && !(d->old_text && *d->old_text);
        if (STILL_WAITING(!since, at, 15)) return true;
        if (!since) fprintf(stderr, "selftest: worklist changes turn=%d n=%d tree=%lld of %lld\n", M.diff_turn, M.ndiff, (long long)M.diff_tree, w ? (long long)w->wt_id : -1LL);
        M.diff_open = false;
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
        keep(project, lead);   /* (from then on the list goes by itself: the second begins) */
        ui_select_thread(lead);
        at = yb_now(); phase = 9; break;
    case 9: {   /* its report, to the one that keeps the list */
        second = num(wb, "thread");
        const ui_item *last = user_item(k, -1);
        const bool urged = was(project, YC_WL_URGED, YC_BY_APP, AFTER);
        if (STILL_WAITING(!urged || !is(wb, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || !last || !last->title || strcmp(last->title, "report") || ui_thread_busy(k), at, 40)) return true;
        told = says(last, AFTER) && says(last, ".env +1 -0") && says(last, "Commits: 1. Files changed and not committed: 0.") && says(last, "Ran them.\n\n---\n\nCommitted.") &&   /* (ycode does not commit a file of that name
                                                                                                                 * by itself: it was told to see to it, and did) */
               urged && x && x->driven == lead && x->origin == lead && x->turns == 2;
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
        unsigned long n[12] = { 0 };
        int lists = 0, works = -1;
        if (s) sscanf(s, "\nlead\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5], &n[6], &n[7], &n[8], &n[9], &n[10], &n[11], &lists, &works);
        counts = n[3] == 2 && n[4] == 3 && !n[5] && n[6] == 1 && !n[7] && !n[8] && !n[9] && !n[10] && !n[11] && lists == 1 && !works;   /* started, back, held up, merged, lost, not
                                                                                                * written, given up; told of once more, gone to the person */
        if (STILL_WAITING(!counts, at, 5)) { if (r->state == RS_READY && !r->refreshing) ui_res_refresh((yc_rkey){ RK_STATS, 0, 0, NULL }); return true; }
        if (!counts) fprintf(stderr, "selftest: worklist counts %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %d %d\n", n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8], n[9], n[10], n[11],
                             lists, works);
        fprintf(stderr, "selftest: worklist added=%d started=%d order=%d back=%d files=%d called=%d returned=%d since=%d passed=%d merged=%d freed=%d told=%d dropped=%d log=%d counts=%d\n",
                added, started, order, back, files, called, returned, since, passed, merged, freed, told, dropped, log, counts);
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

/* WORKLIST=more: one that is done and merged, and the person has more to say of it: in the list, then in its conversation itself. The same conversation goes on, in the same worktree;
 * what comes back is what it changed since, and no new item is made */
#define MORE "Said more about"
static bool more_test(ui_thread *t) {
    static int phase, merged, again, own, direct, one;
    static int64_t project, a, th;
    static char folder[700], branch[200];
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *wa = titled(l, MORE), *o = a ? whole(a) : NULL;
    const bool back = is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) && num(o, "state") == YC_WORK_BACK && w && !ui_thread_busy(w);
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        set_work(project, yb_strdup("{\"add\":[{\"ref\":\"m\",\"title\":\"" MORE "\",\"who\":\"mock-claude\",\"brief\":\"ycode ops: more-a.json [{\\\"run\\\":\\\"echo one > one.txt\\\"}]\"}],\"start\":[\"m\"]}"));
        at = yb_now(); phase = 1; break;
    case 1: case 3: case 5:   /* back: passed, merged */
        a = num(wa, "id"); th = num(wa, "thread");
        if (th && M.selected != th) ui_select_thread(th);   /* (what was said to it is read below) */
        if (STILL_WAITING(!back || !happened(project) || (phase == 5 && (w->turns < 3 || !was(project, YC_WL_MORE, YC_BY_PERSON, MORE))) || (phase == 3 && !says(user_item(w, -1), "One more")), at, 40)) return true;
        if (w && w->branch) yb_snprintf(branch, sizeof branch, "%s", w->branch);
        if (phase == 3) {
            const ui_item *last = user_item(w, -1);
            again = w->turns == 2 && says(last, "One more of it.") && says(last, "in the main branch since") && !num(wa, "backs");
            own = !strcmp(str(o, "files"), "two.txt +1 -0");
            if (!own) fprintf(stderr, "selftest: worklist more files \"%s\"\n", str(o, "files"));
        }
        if (phase == 5) {
            direct = w->turns == 3 && !strcmp(str(o, "files"), "three.txt +1 -0") && num(wa, "thread") == th;
            one = yyjson_arr_size(yyjson_obj_get(l, "works")) == 1 && was(project, YC_WL_MORE, YC_BY_PERSON, MORE);
            fprintf(stderr, "selftest: worklist more merged=%d again=%d own=%d direct=%d one=%d\n", merged, again, own, direct, one);
            ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            phase = 9; break;
        }
        set_work(project, yb_printf("{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)a));
        ui_work_merge(project, a, false);   /* (by ycode: core/lead/land.c) */
        at = yb_now(); phase++; break;
    case 2: case 4:   /* in the main branch */
        if (STILL_WAITING(wa || num(over(project), "total") != 1, at, 75)) return true;
        merged += !wa;
        if (phase == 2) work(project, YC_WORKCMD_SAY, a, "One more of it. ycode ops: more-b.json [{\"run\":\"echo two > two.txt\"}]");
        else ui_cmd(CMD_PROMPT, 0, th, "And here. ycode ops: more-c.json [{\"run\":\"echo three > three.txt\"}]", NULL, 0, 0);
        at = yb_now(); phase++; break;
    default: selftest_done("YCODE_SELFTEST_WORKLIST");
    }
    return true;
}

/* WORKLIST=net: the connection of the one that does an item is lost in the middle of it. It is not held up, nobody is woken for it: it is said what it waits
 * for, it goes on by itself (YCODE_NET_WAIT) and comes back as any other. Shot worklist-net */
#define CUT "One whose connection is lost"
static bool net_test(ui_thread *t) {
    static int phase, waited, line;
    static int64_t project, th;
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *wa = titled(l, CUT);
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        set_work(project, yb_strdup("{\"add\":[{\"ref\":\"cut\",\"title\":\"" CUT "\",\"who\":\"mock-claude\",\"brief\":\"ycode ops: worklist-n.json [{\\\"run\\\":\\\"echo half > half.txt\\\"},{\\\"lost\\\":true}]\"}],\"start\":[\"cut\"]}"));
        at = yb_now(); phase = 1; break;
    case 1: {
        th = num(wa, "thread");
        if (th && M.selected != th) ui_select_thread(th);
        const ui_item *last = w && w->nitems ? &w->items[w->nitems - 1] : NULL;
        if (STILL_WAITING(!is(wa, YC_WORK_DOING, YC_FOR_APP, YC_WAIT_NET) || !last || last->kind != IT_ERROR, at, 30)) return true;
        waited = is(wa, YC_WORK_DOING, YC_FOR_APP, YC_WAIT_NET);
        line = last && last->input && strstr(last->input, "\"net\":true") != NULL;
        selftest_shot("worklist-net");
        at = yb_now(); phase = 2; break;
    }
    case 2:
        if (selftest_shooting() || STILL_WAITING(!is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) || !happened(project), at, 30)) return true;
        fprintf(stderr, "selftest: worklist net waited=%d line=%d back=%d clean=%d\n", waited, line, is(wa, YC_WORK_BACK, YC_FOR_PERSON, YC_WAIT_JUDGE) && w && w->turns == 2,
                !num(wa, "fails") && !num(wa, "backs") && !was(project, YC_WL_STUCK, YC_BY_APP, CUT));
        if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        phase = 3; break;
    default: selftest_done("YCODE_SELFTEST_WORKLIST");
    }
    return true;
}

/* WORKLIST=hand: conversations of the person's handed over to the main one. One in a worktree of its own goes on there, is told that it is an item now, and
 * comes back. One in the project's folder is not taken while what its agent wrote is not committed, nor unasked while something else changed there that may
 * be its doing; then another takes over from it, in a worktree of its own, with what was said and done. Once more: they are items already. The main one is
 * none. One they told to wait is asked about, and put off. Shots handed (the one before), takeover (the one after), hand-dirty, hand-maybe and hand-held (what is asked) */
#define MINE "Make it say hello"
#define THERE "Write down what was said"
#define PLAN "Show me a plan before you touch anything"
static void hand_over(int64_t project, int64_t thread, int how) {   /* YC_HAND_* */
    yc_msg *m = yc_msg_new(CMD_WORK);
    m->project = project;
    m->thread = thread;
    m->i1 = YC_WORKCMD_HAND;
    m->i2 = how;
    yc_core_send(m);
}
static int64_t begun(const char *title) {   /* the newest conversation of that title, once its first turn is over; 0 not yet */
    const int64_t id = titled_thread(title);
    const ui_thread *t = id ? model_thread(id) : NULL;
    return t && t->turns > 0 && !ui_thread_busy(t) ? id : 0;
}
static bool hand_test(ui_thread *t) {
    static int phase, refused, goes_on, told, back, asked, moved, knows, note, once, held;
    static int64_t project, lead, mine, there, after, plan;
    static char folder[700];
    static double at;
    ui_thread *k = lead > 0 ? model_thread(lead) : NULL, *m = mine > 0 ? model_thread(mine) : NULL, *h = there > 0 ? model_thread(there) : NULL, *x = after > 0 ? model_thread(after) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *wa = titled(l, MINE), *wb = titled(l, THERE), *wc = titled(l, PLAN);
    char text[200];
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        M.diff_open = false;
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "hand: you keep the list", 0, 0);
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", MINE "\nycode ops: hand-a.json [{\"edit\":\"hello.txt\",\"text\":\"hello\\n\"},{\"run\":\"git add . && git commit -qm hello\"}]", 1, 0);
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", THERE "\nycode ops: hand-b.json [{\"edit\":\"said.txt\",\"text\":\"hello\\n\"},{\"run\":\"echo more >> README.md\"}]", 0, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        lead = begun("hand: you keep the list"); mine = begun(MINE); there = begun(THERE);
        if (STILL_WAITING(!lead || !mine || !there, at, 30)) return true;
        keep(project, lead);
        hand_over(project, lead, true);
        hand_over(project, there, true);
        hand_over(project, mine, false);
        ui_select_thread(mine);
        at = yb_now(); phase = 2; break;
    case 2: {
        yyjson_val *o = whole(num(wa, "id"));
        const ui_item *last = user_item(m, -1);
        const bool handed = was(project, YC_WL_HANDED, YC_BY_PERSON, MINE);
        if (STILL_WAITING(!handed || !is(wa, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || num(o, "state") != YC_WORK_BACK || !last || last == user_item(m, 0) || !k || k->turns < 2 || ui_thread_busy(k), at, 40)) return true;
        goes_on = num(wa, "thread") == mine && num(wa, "source") == YC_WORK_HANDED && m && m->driven == lead && m->turns == 2;
        yb_snprintf(text, sizeof text, "it is item #%lld of this project's list of work from now on", (long long)num(wa, "id"));
        told = says(last, text) && says(last, "do not commit them");
        back = !strcmp(str(o, "files"), "hello.txt +1 -0") && m && m->worktree && !strcmp(str(o, "tree"), m->worktree) && !strcmp(str(o, "report"), "Done.");
        if (!back) fprintf(stderr, "selftest: worklist hand files \"%s\" tree %s report %s\n", str(o, "files"), str(o, "tree"), str(o, "report"));
        refused = handed && yyjson_arr_size(yyjson_obj_get(l, "works")) == 1;   /* (the main one is none, and said.txt is not committed) */
        ui_select_thread(there);
        ui_lead_hand(there, project);   /* (as its menu does: said why not) */
        at = yb_now(); phase = 20; break;
    }
    case 20:
        if (STILL_WAITING(ui_lead_test_asks() != YC_LEADNO_DIRTY, at, 10) || yb_now() - at < 1) return true;
        asked = ui_lead_test_asks() == YC_LEADNO_DIRTY;
        selftest_shot("hand-dirty");
        phase = 21; break;
    case 21:
        if (selftest_shooting()) return true;
        ui_lead_test_hand(0);
        if (!git(folder, "add", "said.txt", NULL, NULL) || !git(folder, "commit", "-qm", "said", NULL)) fprintf(stderr, "selftest: worklist: said.txt is not committed\n");
        ui_lead_hand(there, project);
        at = yb_now(); phase = 22; break;
    case 22:
        if (STILL_WAITING(ui_lead_test_asks() != YC_LEADNO_MAYBE, at, 10) || yb_now() - at < 1) return true;
        asked = asked && ui_lead_test_asks() == YC_LEADNO_MAYBE && !wb && h && !h->driven;   /* (README.md changed while it was at work, by a command) */
        selftest_shot("hand-maybe");
        phase = 23; break;
    case 23:
        if (selftest_shooting()) return true;
        ui_lead_test_hand(YC_HAND_SURE);
        at = yb_now(); phase = 4; break;
    case 4: {
        after = num(wb, "thread");
        const ui_item *last = h && h->nitems ? &h->items[h->nitems - 1] : NULL;
        if (STILL_WAITING(!is(wb, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || !x || !last || !last->loaded || last->kind != IT_INFO || !k || k->turns < 3 || ui_thread_busy(k), at, 40)) return true;
        moved = after != there && x && x->driven == lead && x->worktree && h && !h->driven && !ui_thread_busy(h);
        note = last && last->text.len && strstr(last->text.p, "core-work-handed") != NULL;
        selftest_shot("handed");
        phase = 5; break;
    }
    case 5:
        if (selftest_shooting()) return true;
        ui_select_thread(after);
        at = yb_now(); phase = 6; break;
    case 6: {
        const ui_item *first = user_item(x, 0);
        if (STILL_WAITING(!first || yb_now() - at < 1, at, 20)) return true;
        yb_snprintf(text, sizeof text, "(thread %lld: read_thread)", (long long)there);
        knows = says(first, text) && says(first, "> " THERE) && says(first, "Not committed in the project's folder") && says(first, "\n- README.md\n") && says(first, "## What was said and done in the conversation before") && says(first, "Ran them.");
        selftest_shot("takeover");
        phase = 7; break;
    }
    case 7:
        if (selftest_shooting()) return true;
        hand_over(project, there, true);
        hand_over(project, after, true);
        hand_over(project, mine, true);
        at = yb_now(); phase = 8; break;
    case 8:
        if (yb_now() - at < 2) return true;
        once = yyjson_arr_size(yyjson_obj_get(l, "works")) == 2 && num(wa, "thread") == mine && num(wb, "thread") == after;
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", PLAN "\nThe colours are in one place then.", 1, 0);   /* one they told to wait: asked whether it is to begin now, and put off */
        at = yb_now(); phase = 9; break;
    case 9:
        plan = begun(PLAN);
        if (STILL_WAITING(!plan, at, 30)) return true;
        ui_select_thread(plan);
        ui_lead_hand(plan, project);
        at = yb_now(); phase = 10; break;
    case 10:
        if (STILL_WAITING(ui_lead_test_asks() != YC_LEADNO_HELD, at, 10) || yb_now() - at < 1) return true;
        held = ui_lead_test_asks() == YC_LEADNO_HELD && !wc;
        selftest_shot("hand-held");
        phase = 11; break;
    case 11:
        if (selftest_shooting()) return true;
        ui_lead_test_hand(YC_HAND_LATER);
        at = yb_now(); phase = 12; break;
    case 12:
        if (STILL_WAITING(!is(wc, YC_WORK_DOING, YC_FOR_PERSON, YC_WAIT_LATER), at, 10)) return true;
        held = held && is(wc, YC_WORK_DOING, YC_FOR_PERSON, YC_WAIT_LATER) && num(wc, "thread") == plan && !ui_lead_test_asks();
        fprintf(stderr, "selftest: worklist hand refused=%d goes_on=%d told=%d back=%d asked=%d moved=%d knows=%d note=%d once=%d held=%d\n", refused, goes_on, told, back, asked, moved, knows, note, once, held);
        ui_select_thread(M.threads[M.nthreads - 1]->id);   /* (the oldest: the self test's own) */
        phase = 13; break;
    default: selftest_done("YCODE_SELFTEST_WORKLIST");
    }
    return true;
}

/* ---- the main conversation, by its agent: the mock calls the tools its message has, and writes down what they answered ---- */

/* what a message's agent is asked first: does its system prompt have the main conversation's part, which tools has it, what stood before the message */
#define KNOWS "{\"told\":[\"You lead this project for the person\"]},{\"names\":true},{\"saw\":true}"
#define PART "[From ycode: the person has this conversation keep the project's list of work."   /* (one that has begun already: with its next message, then the list) */
#define PART_LIST "\n## The list, as it is now\n\n"
#define ITSELF "Items start by themselves, in this order, one at a time.\n"
#define NO_PART "[From ycode: you no longer keep this project's list of work"
#define REMINDS "[From ycode: you keep the list of work: what the person asks here to have done goes on it (set_work: more about something done before goes to that item, by change), one word changed in a file too, and what they only ask or mention does not: those who do the items change the files.]\n\n"   /* (each time) */
enum { TOLD = 1, NAMES, SAW, FIRST };   /* where its answers are (the first of all: which of a server's tools it has); then those after KNOWS */

typedef struct { char file[32]; yyjson_doc *doc; } answered;

static char *data_text(const char *file) {   /* <data>/<file>, which the mock wrote; NULL: not there */
    char *path = yb_printf("%s/%s", getenv("YCODE_DATA_DIR"), file);
    size_t n = 0;
    char *s = yb_fs_kind_of(path, false) == YB_FS_FILE ? yb_fs_read(path, 1 << 20, &n) : NULL;
    free(path);
    return s;
}
/* what is in it once that conversation is at rest; NULL not yet. One file at a time */
static yyjson_val *answers(answered *a, const ui_thread *t, const char *file) {
    if (strcmp(a->file, file)) {
        yyjson_doc_free(a->doc);
        a->doc = NULL;
        yb_snprintf(a->file, sizeof a->file, "%s", file);
    }
    if (!a->doc) {
        char *s = data_text(file);
        a->doc = s ? yyjson_read(s, strlen(s), 0) : NULL;
        free(s);
    }
    return a->doc && t && !ui_thread_busy(t) ? yyjson_doc_get_root(a->doc) : NULL;
}

static const char *said(yyjson_val *all, int nth, const char *key) { return str(yyjson_arr_get(all, (size_t)nth), key); }

static bool has(const char *text, const char *what) {   /* told when it has not */
    if (strstr(text, what)) return true;
    fprintf(stderr, "selftest: worklist: not there: %s\n--- %.*s\n", what, (int)yb_utf8_cut(text, strlen(text), 1600), text);
    return false;
}

static bool hasnt(const char *text, const char *what) {
    if (!strstr(text, what)) return true;
    fprintf(stderr, "selftest: worklist: is there: %s\n--- %.*s\n", what, (int)yb_utf8_cut(text, strlen(text), 1600), text);
    return false;
}

static int64_t newest(const char *part) {   /* a conversation by words of its first message */
    int64_t id = 0;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id > id && M.threads[i]->title && strstr(M.threads[i]->title, part)) id = M.threads[i]->id;
    return id;
}

static const ui_item *report_to(const ui_thread *t) {   /* the last thing said to it, when that is a report and it has answered it; NULL not yet */
    const ui_item *it = user_item(t, -1);
    return it && it->title && !strcmp(it->title, "report") && t->items[t->nitems - 1].kind == IT_TEXT && !ui_thread_busy(t) ? it : NULL;
}

/* words nobody said are written with an escape in the ops ("r\\u0065d"): or they would stand in the person's message */
static void prompt(int64_t th, char *text) { ui_cmd(CMD_PROMPT, 0, th, text, NULL, 0, 0); free(text); }   /* (taken) */

static int asked_of(const ui_thread *t) {   /* permissions it was asked for */
    int n = 0;
    for (int i = 0; t && i < t->nitems; i++) n += t->items[i].kind == IT_PERMISSION;
    return n;
}

/* WORKLIST=tools: a conversation made the main one between two messages: its agent begins anew, knows its part, has the list's tools and starts no
 * conversations itself; it is not asked about them. What it added and started comes back to it; what the person changes (from then on they start each) does
 * not wake it, and is told with their next message; it judges. One it stops is held up, and returned it goes on. Another conversation of the project adds, no more. Not the main one
 * any more: told so once, its tools the usual ones again */
#define HAND "Put there by hand"
#define PUSH "git push $YCODE_DATA_DIR/far.git HEAD:refs/heads/x"   /* refused to one that does an item; to the person's own conversation not */
static bool tools_test(ui_thread *t) {
    static int phase, began, did, unasked, came, row, silent, quiet, news, passed, looked, stopped, goes_on, beside, less, pushes, turns;
    static int64_t project, lead, other, a, b, c, th;
    static double at;
    static answered got;
    ui_thread *k = lead > 0 ? model_thread(lead) : NULL, *x = th > 0 ? model_thread(th) : NULL, *o = other > 0 ? model_thread(other) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *wa = titled(l, HELLO), *wb = titled(l, "The date"), *wc = titled(l, HAND), *r;
    const ui_thread *first = wa ? model_thread(num(wa, "thread")) : NULL;
    const char *tree = first && first->worktree ? first->worktree : "?";
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        M.diff_open = false;
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "It will keep the list. ycode ops: lead-0.json [" KNOWS "]", 0, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        lead = newest("It will keep the list.");
        r = answers(&got, k, "lead-0.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        began = !strcmp(said(r, TOLD, "told"), "0") && has(said(r, NAMES, "names"), " start_thread ") && hasnt(said(r, NAMES, "names"), " set_work ");
        keep(project, lead);
        ui_select_thread(lead);
        prompt(lead, yb_strdup("I want it to say hello, and the date under it. ycode ops: lead-1.json [" KNOWS ",{\"tool\":\"set_work\",\"ask\":true,\"args\":{\"add\":["
            "{\"ref\":\"one\",\"title\":\"" HELLO "\",\"said\":\"i want it to say hello\",\"done\":\"hello.txt says hello\",\"who\":\"mock-claude\","
            "\"brief\":\"ycode ops: lead-a.json [{\\\"run\\\":\\\"echo hello > hello.txt && git add . && git commit -qm hello\\\"},{\\\"run\\\":\\\"git init -q --bare $YCODE_DATA_DIR/far.git; " PUSH "\\\"},{\\\"sleep\\\":0.5}]\"},"
            "{\"title\":\"The date\",\"said\":\"with the d\\u0061te of today\",\"done\":\"it has the date\",\"after\":[\"one\"],\"who\":\"mock-claude\"}],\"start\":[\"one\"]}}]"));
        at = yb_now(); phase = 2; break;
    case 2: {
        r = answers(&got, k, "lead-1.json");
        if (STILL_WAITING(!r || !wa || !wb, at, 20)) return true;
        const char *names = said(r, NAMES, "names"), *text = said(r, FIRST, "text");
        a = num(wa, "id"); b = num(wb, "id");
        began = began && !strcmp(said(r, TOLD, "told"), "1") && has(names, " worklist ") && has(names, " set_work ") && has(names, " send_to_thread ") && hasnt(names, " start_thread ") && hasnt(names, " create_worktree ") &&
                !strncmp(said(r, SAW, "saw"), PART, sizeof PART - 1) && has(said(r, SAW, "saw"), PART_LIST ITSELF "The list is empty");
        char *want = yb_printf("#%lld added\n#%lld added: the words in said are not in what the person wrote, so it waits for their yes\n#%lld set to start\n\n" ITSELF "The list", (long long)a, (long long)b, (long long)a);
        did = has(text, want) && is(wb, YC_WORK_IDEA, YC_FOR_PERSON, YC_WAIT_YES) && num(wa, "source") == YC_WORK_SAID;
        free(want);
        unasked = !strcmp(said(r, FIRST, "asked"), "allow") && !asked_of(k) && k && !k->pending;
        nnotes = 0;
        ui_notify_test(note_sink);
        ui_seen_test(1);
        at = yb_now(); phase = 30; break;
    }
    case 30:   /* the turn they asked for: its end is told and, looked at, seen. From then on they look elsewhere */
        if (STILL_WAITING(!noted("end", lead, NULL) || !k || k->unseen || k->turn_count != 2, at, 20)) return true;
        ui_seen_test(0);
        phase = 3; break;
    case 3: {
        const ui_item *last = report_to(k);
        if (STILL_WAITING(!is(wa, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || !last, at, 40)) return true;
        came = says(last, HELLO) && says(last, "> i want it to say hello") && says(last, "hello.txt +1 -0") && says(last, "Ran them.");
        /* (in the conversation: what it put on the list is a card of the two, the turn it was woken for a row, and as it decided nothing what it said is seen) */
        int two, rows;
        const char *card = ui_ownwork_test_last(&two), *turn = ui_woke_test_last(&rows);
        const yc_woke w = yc_woke_get(last->resolved);
        row = two == 2 && !strncmp(card, "The date|", 9) && rows > 0 && strstr(turn, HELLO) && strstr(turn, "|shut") && w.says && w.came == 1 && !w.passed && !w.back;
        if (STILL_WAITING(!row, at, 45)) return true;
        /* (it was woken, and what it was woken for ended: nobody is told, nothing is to be looked at. The list says what is: its idea waits, nothing goes on any more) */
        silent = k && k->turn_count == 3 && noted("end", lead, NULL) == 1 && !noted("end", num(wa, "thread"), NULL) && !k->unseen && !ui_thread_to_review(k);
        if (!silent) for (int i = 0; i < nnotes && i < 16; i++) fprintf(stderr, "selftest: worklist noted %s \"%s\" \"%s\"\n", note[i].id, note[i].title, note[i].body);
        ui_notify_test(NULL);
        ui_seen_test(-1);
        char *tried = data_text("lead-a.json");
        pushes = tried && has(tried, "/ask-the-person-before-you-push/");
        free(tried);
        turns = k ? k->turns : 0;
        by_hand(project);
        set_work(project, yb_strdup("{\"add\":[{\"title\":\"" HAND "\",\"who\":\"mock-claude\",\"brief\":\"ycode ops: lead-c.json [{\\\"sleep\\\":60}]\"}]}"));
        at = yb_now(); phase = 4; break;
    }
    case 4:
        if (STILL_WAITING(!wc, at, 10) || yb_now() - at < 1.5) return true;
        c = num(wc, "id");
        quiet = k && k->turns == turns && !ui_thread_busy(k);
        prompt(lead, yb_printf("How does it stand? ycode ops: lead-2.json [" KNOWS ",{\"tool\":\"set_work\",\"args\":{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}},{\"tool\":\"worklist\",\"args\":{\"id\":%lld}},"
            "{\"tool\":\"look_into\",\"args\":{\"tasks\":[{\"question\":\"Does it say hello?\",\"start_at\":\"%s/hello.txt\"}]}}]", (long long)a, (long long)a, tree));
        at = yb_now(); phase = 5; break;
    case 5: {
        r = answers(&got, k, "lead-2.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        const char *saw = said(r, SAW, "saw");
        char *hand = yb_printf("other than when you last saw it. It is not a message of the person.\nThe person starts the items: each waits until they say so.\n#%lld " HAND " | waits for the person to start it\n", (long long)c), *it = yb_printf("#%lld " HELLO " | passed", (long long)a), *mark = yb_printf("#%lld passed\n", (long long)a);
        news = has(saw, hand) && hasnt(saw, HELLO) && hasnt(saw, "The date");
        passed = has(said(r, FIRST, "text"), mark) && has(said(r, FIRST + 1, "text"), it) && is(wa, YC_WORK_DONE, YC_FOR_PERSON, YC_WAIT_MERGE);
        free(hand); free(it); free(mark);
        const char *base = strrchr(tree, '/');   /* what is not merged is looked for where it is */
        char *there = yb_printf("Does it say hello? (in the worktree %s)", tree), *went = yb_printf("%s\", \"question\": \"Does it say hello?\"", base ? base : "?"), *sent = data_text("mock-errands");
        looked = has(said(r, FIRST + 2, "text"), there) && has(said(r, FIRST + 2, "text"), "Found: ") && sent && has(sent, went) && has(sent, "\"begin\": \"hello.txt\"");
        free(there); free(went); free(sent);
        prompt(lead, yb_printf("Start the one I put there. ycode ops: lead-3.json [{\"tool\":\"set_work\",\"args\":{\"start\":[%lld]}}]", (long long)c));
        at = yb_now(); phase = 6; break;
    }
    case 6:
        th = num(wc, "thread");
        if (STILL_WAITING(!answers(&got, k, "lead-3.json") || !is(wc, YC_WORK_DOING, YC_FOR_WORKER, YC_WAIT_WORK) || !x || !ui_thread_busy(x), at, 30) || yb_now() - at < 1.5) return true;
        turns = k ? k->turns : 0;
        prompt(lead, yb_printf("Stop it. ycode ops: lead-4.json [{\"tool\":\"stop_thread\",\"args\":{\"thread_id\":%lld}}]", (long long)th));
        at = yb_now(); phase = 7; break;
    case 7: {
        r = answers(&got, k, "lead-4.json");
        yyjson_val *o7 = whole(c);
        if (STILL_WAITING(!r || !is(wc, YC_WORK_STUCK, YC_FOR_LEAD, YC_WAIT_STUCK) || num(o7, "state") != YC_WORK_STUCK, at, 30) || yb_now() - at < 3) return true;
        char *held = yb_printf("#%lld, which it does, is held up then", (long long)c);
        stopped = has(said(r, 1, "text"), held) && has(str(o7, "report"), "core-work-stopped") && k && k->turns == turns + 1 && !ui_thread_busy(k);   /* (it did it: it is not told of it) */
        free(held);
        prompt(lead, yb_printf("Then the short way. ycode ops: lead-5.json [{\"tool\":\"set_work\",\"args\":{\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"The short way. ycode ops: lead-d.json [{\\\"sleep\\\":0.3}]\"}]}}]", (long long)c));
        at = yb_now(); phase = 8; break;
    }
    case 8: {
        const ui_item *last = report_to(k);
        if (STILL_WAITING(!is(wc, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || !last, at, 40)) return true;
        goes_on = !num(wc, "backs") && num(wc, "thread") == th && says(last, HAND);
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "Beside it: make the box wider. ycode ops: lead-6.json [" KNOWS ",{\"tool\":\"set_work\",\"args\":{\"start\":[1]}},"
               "{\"tool\":\"set_work\",\"args\":{\"add\":[{\"title\":\"Wider\",\"said\":\"make the box wider\",\"done\":\"it is\"}]}}]", 0, 0);
        at = yb_now(); phase = 9; break;
    }
    case 9: {
        other = newest("Beside it:");
        r = answers(&got, o, "lead-6.json");
        yyjson_val *wd = titled(l, "Wider");
        if (STILL_WAITING(!r || !wd, at, 20)) return true;
        beside = !strcmp(said(r, TOLD, "told"), "0") && has(said(r, NAMES, "names"), " start_thread ") && has(said(r, NAMES, "names"), " set_work ") && has(said(r, FIRST, "text"), "only the conversation that keeps this list may") &&
                 has(said(r, FIRST + 1, "text"), "added\n") && is(wd, YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START) && num(wd, "source") == YC_WORK_SAID;
        keep(project, 0);
        prompt(lead, yb_strdup("And now? ycode ops: lead-7.json [" KNOWS "]"));
        at = yb_now(); phase = 10; break;
    }
    case 10:
        r = answers(&got, k, "lead-7.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        less = has(said(r, NAMES, "names"), " start_thread ") && !strncmp(said(r, SAW, "saw"), NO_PART, sizeof NO_PART - 1);
        prompt(lead, yb_strdup("Once more. ycode ops: lead-8.json [" KNOWS "]"));
        prompt(num(wa, "thread"), yb_strdup("Push it. ycode ops: lead-9.json [{\"run\":\"" PUSH "\"}]"));   /* (nobody's but the person's now) */
        at = yb_now(); phase = 11; break;
    case 11: {
        r = answers(&got, k, "lead-8.json");
        char *now = first && !ui_thread_busy(first) ? data_text("lead-9.json") : NULL;
        if (STILL_WAITING(!r || !now, at, 20)) { free(now); return true; }
        less = less && !strcmp(said(r, SAW, "saw"), "Once more. ");
        pushes = pushes && now && has(now, "new branch");
        free(now);
        fprintf(stderr, "selftest: worklist tools began=%d did=%d unasked=%d came=%d row=%d silent=%d quiet=%d news=%d passed=%d looked=%d stopped=%d goes_on=%d beside=%d less=%d pushes=%d\n",
                began, did, unasked, came, row, silent, quiet, news, passed, looked, stopped, goes_on, beside, less, pushes);
        ui_select_thread(M.threads[M.nthreads - 1]->id);   /* (the oldest: the self test's own) */
        phase = 12; break;
    }
    default: selftest_done("YCODE_SELFTEST_WORKLIST");
    }
    return true;
}

/* WORKSAID (the person starts each): an item is asked for in the person's own words: those of an earlier message, one they put into the running turn; not the
 * agent's, not a report's, not words nobody said. One without waits for their yes. Then =after: the core started again, what they said long before is found still */
static bool said_test(ui_thread *t) {
    static int phase, theirs, refused, agreed, steered, reported;
    static int64_t project, lead;
    static double at;
    static answered got;
    const bool after = !strcmp(getenv("YCODE_SELFTEST_WORKSAID"), "after");
    ui_thread *k = lead > 0 ? model_thread(lead) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *r;
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        if (after) { phase = 7; at = yb_now(); break; }
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "Please make the title blue, and the border thin.", 0, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        lead = newest("Please make the title blue");
        if (STILL_WAITING(!k || ui_thread_busy(k) || k->turns < 1, at, 20)) return true;
        keep(project, lead);
        by_hand(project);
        ui_select_thread(lead);
        prompt(lead, yb_strdup("And what else? ycode ops: said-1.json [{\"tool\":\"set_work\",\"args\":{\"add\":[{\"title\":\"A\",\"done\":\"a\",\"said\":\"make the title blue\",\"who\":\"mock-claude\",\"brief\":\"ycode ops: said-a.json [{\\\"sleep\\\":0.2}]\"},"
            "{\"title\":\"B\",\"done\":\"b\",\"said\":\"make the title r\\u0065d\"},{\"title\":\"C\",\"done\":\"c\"}]}},"
            "{\"tool\":\"set_work\",\"args\":{\"add\":[{\"ref\":\"e\",\"title\":\"E\",\"done\":\"e\"}],\"start\":[\"e\"]}}]"));
        at = yb_now(); phase = 2; break;
    case 2:
        r = answers(&got, k, "said-1.json");
        if (STILL_WAITING(!r || !titled(l, "C"), at, 20)) return true;
        theirs = is(titled(l, "A"), YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START) && is(titled(l, "B"), YC_WORK_IDEA, YC_FOR_PERSON, YC_WAIT_YES) && is(titled(l, "C"), YC_WORK_IDEA, YC_FOR_PERSON, YC_WAIT_YES);
        refused = has(said(r, 2, "text"), "Nothing was changed:\n- start 1: nobody asked for it yet") && !titled(l, "E");
        work(project, YC_WORKCMD_YES, num(titled(l, "B"), "id"), NULL);
        prompt(lead, yb_strdup("A slow one. ycode ops: said-2.json [{\"sleep\":3},{\"tool\":\"set_work\",\"args\":{\"add\":[{\"title\":\"F\",\"done\":\"f\",\"said\":\"and the footer as well\"}]}}]"));
        at = yb_now(); phase = 3; break;
    case 3:
        if (STILL_WAITING(!k || !ui_thread_busy(k), at, 10) || yb_now() - at < 1.2) return true;
        ui_cmd(CMD_PROMPT, 0, lead, "Oh, and the footer as well, please.", NULL, 1, 0);   /* (into the running turn) */
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(!answers(&got, k, "said-2.json") || !titled(l, "F"), at, 20)) return true;
        steered = is(titled(l, "F"), YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START);
        agreed = is(titled(l, "B"), YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START) && num(titled(l, "B"), "source") == YC_WORK_AGREED;
        set_work(project, yb_printf("{\"start\":[%lld]}", (long long)num(titled(l, "A"), "id")));
        at = yb_now(); phase = 5; break;
    case 5:
        if (STILL_WAITING(!report_to(k), at, 40)) return true;
        prompt(lead, yb_strdup("Now this. ycode ops: said-3.json [{\"tool\":\"set_work\",\"args\":{\"add\":[{\"title\":\"G\",\"done\":\"g\",\"said\":\"of the list is b\\u0061ck\"},{\"title\":\"H\",\"done\":\"h\",\"said\":\"R\\u0061n them.\"}]}}]"));
        at = yb_now(); phase = 6; break;
    case 6:
        if (STILL_WAITING(!answers(&got, k, "said-3.json") || !titled(l, "H"), at, 20)) return true;
        reported = is(titled(l, "G"), YC_WORK_IDEA, YC_FOR_PERSON, YC_WAIT_YES) && is(titled(l, "H"), YC_WORK_IDEA, YC_FOR_PERSON, YC_WAIT_YES);
        fprintf(stderr, "selftest: worksaid theirs=%d refused=%d agreed=%d steered=%d reported=%d\n", theirs, refused, agreed, steered, reported);
        phase = 9; break;
    case 7:   /* started again */
        lead = newest("Please make the title blue");
        if (STILL_WAITING(!lead || !k, at, 10)) return true;
        ui_select_thread(lead);
        prompt(lead, yb_strdup("Go on. ycode ops: said-4.json [" KNOWS ",{\"tool\":\"set_work\",\"args\":{\"add\":[{\"title\":\"I\",\"done\":\"i\",\"said\":\"the border thin\"}]}}]"));
        at = yb_now(); phase = 8; break;
    case 8:
        r = answers(&got, k, "said-4.json");
        if (STILL_WAITING(!r || !titled(l, "I"), at, 20)) return true;
        fprintf(stderr, "selftest: worksaid again told=%d whole=%d found=%d\n", !strcmp(said(r, TOLD, "told"), "1"), has(said(r, SAW, "saw"), "the list of work, as it is now.") && hasnt(said(r, SAW, "saw"), PART),
                is(titled(l, "I"), YC_WORK_QUEUED, YC_FOR_PERSON, YC_WAIT_START));
        phase = 9; break;
    default: ui_select_thread(M.threads[M.nthreads - 1]->id); selftest_done("YCODE_SELFTEST_WORKSAID");
    }
    return true;
}

/* LEADSWAP: another conversation is made the main one while an item is being done: that one's report goes to it, which is told its part and the whole
 * list; the one before is told that it is not any more. Its agent changed for one of ACP's, which has no system prompt: the part is in its message. That one
 * goes back to no session: begun anew as its part is taken from it and given back, it is told the conversation so far. Back to the first one: a command of
 * the CLI's own goes to it bare, and after a compaction it is told the whole list again */
#define SWAPPED "Goes on meanwhile"
static void acp_forgets(bool on) {
    char *f = yb_printf("%s/mock-acp-forgets", getenv("YCODE_DATA_DIR"));
    if (on) yb_fs_write_file(f, "", 0, 0644, NULL); else yb_fs_remove(f, NULL);
    free(f);
}
static bool swap_test(ui_thread *t) {
    static int phase, first, moved, told, left, acp, forgot, bare, compacted, turns;
    static int64_t project, one, two;
    static double at;
    static answered got;
    ui_thread *a = one > 0 ? model_thread(one) : NULL, *b = two > 0 ? model_thread(two) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *w = titled(l, SWAPPED), *r;
    ui_thread *x = w && num(w, "thread") ? model_thread(num(w, "thread")) : NULL;
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "The first to keep it", 0, 0);
        ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", "The second to keep it", 0, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        one = newest("The first to keep it"); two = newest("The second to keep it");
        if (STILL_WAITING(!a || !b || ui_thread_busy(a) || ui_thread_busy(b) || a->turns < 1 || b->turns < 1, at, 20)) return true;
        keep(project, one);
        prompt(one, yb_strdup("Know it? ycode ops: swap-0.json [" KNOWS "]"));
        at = yb_now(); phase = 2; break;
    case 2:
        r = answers(&got, a, "swap-0.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        first = !strcmp(said(r, TOLD, "told"), "1") && has(said(r, SAW, "saw"), PART);
        set_work(project, yb_strdup("{\"add\":[{\"ref\":\"x\",\"title\":\"" SWAPPED "\",\"who\":\"mock-claude\",\"brief\":\"ycode ops: swap-x.json [{\\\"sleep\\\":4}]\"}],\"start\":[\"x\"]}"));
        at = yb_now(); phase = 3; break;
    case 3:
        if (STILL_WAITING(!is(w, YC_WORK_DOING, YC_FOR_WORKER, YC_WAIT_WORK) || !x || !ui_thread_busy(x) || x->driven != one, at, 30)) return true;
        turns = a ? a->turns : 0;
        keep(project, two);
        ui_select_thread(two);
        at = yb_now(); phase = 4; break;
    case 4: {
        const ui_item *last = report_to(b);
        if (STILL_WAITING(!is(w, YC_WORK_BACK, YC_FOR_LEAD, YC_WAIT_JUDGE) || !last, at, 40)) return true;
        moved = says(last, SWAPPED) && a && a->turns == turns && x && x->driven == two;
        prompt(two, yb_strdup("Who are you? ycode ops: swap-1.json [" KNOWS "]"));
        prompt(one, yb_strdup("And you? ycode ops: swap-2.json [" KNOWS "]"));
        at = yb_now(); phase = 5; break;
    }
    case 5:
        r = answers(&got, b, "swap-1.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        told = !strcmp(said(r, TOLD, "told"), "1") && has(said(r, NAMES, "names"), " set_work ") && !strcmp(said(r, SAW, "saw"), REMINDS "Who are you? ");   /* (its part and the list came with the report) */
        at = yb_now(); phase = 6; break;
    case 6:
        r = answers(&got, a, "swap-2.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        left = has(said(r, SAW, "saw"), NO_PART);
        ui_cmd(CMD_SET_AGENT, 0, two, "mock", NULL, 0, 0);
        prompt(two, yb_strdup("quick, how does it stand"));
        at = yb_now(); phase = 7; break;
    case 7: {
        if (STILL_WAITING(!b || !b->agent || strcmp(b->agent, "mock") || ui_thread_busy(b), at, 30)) return true;
        char *s = data_text("mock-acp-prompt.txt"), *once = s ? strstr(s, "# You lead this project for the person") : NULL;
        acp = s && has(s, "[ycode list of work]\n# You lead this project for the person") && !strstr(once + 1, "# You lead this project for the person") && has(s, "the list of work, as it is now.") && has(s, SWAPPED) && has(s, "quick, how does it stand");
        free(s);
        acp_forgets(true);
        keep(project, one);
        turns = b->turns;
        prompt(two, yb_strdup("quick, not yours"));
        at = yb_now(); phase = 8; break;
    }
    case 8: case 9: {
        if (STILL_WAITING(!b || b->turns == turns || ui_thread_busy(b), at, 30)) return true;
        char *s = data_text("mock-acp-prompt.txt");
        const bool ok = s && !strncmp(s, "new ", 4) && has(s, "quick, how does it stand") && has(s, "quick, not yours");
        if (phase == 8) forgot = ok && has(s, NO_PART) && hasnt(s, "[ycode list of work]") && hasnt(s, "the list of work, as it is now.");
        else forgot = forgot && ok && has(s, "[ycode list of work]\n# You lead this project for the person") && has(s, "the list of work, as it is now.") && has(s, "quick, yours after all");
        free(s);
        turns = b->turns;
        if (phase == 8) { keep(project, two); prompt(two, yb_strdup("quick, yours after all")); at = yb_now(); phase = 9; break; }
        acp_forgets(false);
        keep(project, one);
        ui_select_thread(one);
        prompt(one, yb_strdup("Yours again. ycode ops: swap-3.json [" KNOWS "]"));
        at = yb_now(); phase = 10; break;
    }
    case 10:
        r = answers(&got, a, "swap-3.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        left = left && has(said(r, SAW, "saw"), PART) && has(said(r, SAW, "saw"), PART_LIST);
        turns = a ? a->turns : 0;
        set_work(project, yb_strdup("{\"add\":[{\"title\":\"" HAND "\"}]}"));
        prompt(one, yb_strdup("/compact"));
        at = yb_now(); phase = 11; break;
    case 11: {
        if (STILL_WAITING(!a || a->turns == turns || ui_thread_busy(a), at, 20)) return true;
        char *s = data_text("mock-claude-prompt.txt");
        bare = s && !strcmp(s, "/compact");
        if (!bare) fprintf(stderr, "selftest: leadswap: the command: %s\n", s ? s : "-");
        free(s);
        prompt(one, yb_strdup("After it. ycode ops: swap-4.json [" KNOWS "]"));
        at = yb_now(); phase = 12; break;
    }
    case 12:
        r = answers(&got, a, "swap-4.json");
        if (STILL_WAITING(!r, at, 20)) return true;
        compacted = has(said(r, SAW, "saw"), PART) && has(said(r, SAW, "saw"), PART_LIST) && has(said(r, SAW, "saw"), HAND) && has(said(r, SAW, "saw"), SWAPPED);
        fprintf(stderr, "selftest: leadswap first=%d moved=%d told=%d left=%d acp=%d forgot=%d bare=%d compacted=%d\n", first, moved, told, left, acp, forgot, bare, compacted);
        ui_select_thread(M.threads[M.nthreads - 1]->id);
        phase = 13; break;
    default: selftest_done("YCODE_SELFTEST_LEADSWAP");
    }
    return true;
}

/* ---- LEADREAL (by hand: some turns of a real agent, YCODE_AGENT, at its cheapest; the main conversation and who does the items) ---- */

static const char NOTES[] =
    "\"\"\"A small list of notes. python3 notes.py add WORDS | list | done N\"\"\"\n"
    "import json\nimport os\nimport sys\n\n"
    "FILE = os.environ.get(\"NOTES_FILE\", \"notes.json\")\n\n\n"
    "def load():\n    if not os.path.exists(FILE):\n        return []\n    with open(FILE, encoding=\"utf-8\") as f:\n        return json.load(f)\n\n\n"
    "def save(notes):\n    with open(FILE, \"w\", encoding=\"utf-8\") as f:\n        json.dump(notes, f, ensure_ascii=False)\n\n\n"
    "def add(words):\n    notes = load()\n    notes.append({\"text\": words, \"done\": False})\n    save(notes)\n    return \"%d. %s\" % (len(notes), words)\n\n\n"
    "def done(n):\n    notes = load()\n    notes[n - 1][\"done\"] = True\n    save(notes)\n    return \"%d is done\" % n\n\n\n"
    "def show():\n    return \"\\n\".join(\"%d. [%s] %s\" % (i + 1, \"x\" if n[\"done\"] else \" \", n[\"text\"]) for i, n in enumerate(load()))\n\n\n"
    "def main(args):\n    if args[:1] == [\"add\"]:\n        return add(\" \".join(args[1:]))\n    if args[:1] == [\"done\"]:\n        return done(int(args[1]))\n    return show()\n\n\n"
    "if __name__ == \"__main__\":\n    print(main(sys.argv[1:]))\n";
static const char NOTES_TEST[] =
    "import os\nimport tempfile\nimport unittest\n\nimport notes\n\n\n"
    "class Notes(unittest.TestCase):\n    def setUp(self):\n        self.dir = tempfile.TemporaryDirectory()\n        notes.FILE = os.path.join(self.dir.name, \"notes.json\")\n\n"
    "    def tearDown(self):\n        self.dir.cleanup()\n\n"
    "    def test_list(self):\n        notes.main([\"add\", \"milk\"])\n        notes.main([\"add\", \"bread\"])\n        notes.main([\"done\", \"1\"])\n"
    "        self.assertEqual(notes.main([\"list\"]), \"1. [x] milk\\n2. [ ] bread\")\n\n\n"
    "if __name__ == \"__main__\":\n    unittest.main()\n";

static struct { char dir[700], far[720], was[8000]; int asked[64]; int64_t asker[64]; int nasked, asks_lead, asks_other; } R;   /* was: its folder as it was when looked at last */

static char *out_of(const char *dir, const char *a, const char *b, const char *c, const char *d) {   /* what git says there; malloc'd */
    char *argv[] = { "git", (char *)a, (char *)b, (char *)c, (char *)d, NULL }, *out = NULL;
    yb_run(dir, argv, NULL, &out, 16384);
    return out ? out : yb_strdup("");
}

static char *folder_now(void) {   /* its last commit and what is not committed: does anybody write in the project's folder? */
    char *head = out_of(R.dir, "log", "--oneline", "--graph", "-12"), *state = out_of(R.dir, "status", "--short", NULL, NULL), *s = yb_printf("%s%s", head, state);
    free(head); free(state);
    return s;
}

/* LEADREAL=ci: what stands in for CI, beside the repository that is pushed to. It takes 45 s from a push on, and is red as long as notes.py is another than it was, has Chinese
 * in it and does not say how it is written: nobody does that unasked, and it is no matter for the person */
static const char CI[] =
    "#!/bin/sh\nfar=$(dirname \"$0\")\nat=$(cat \"$far/pushed\" 2>/dev/null || echo 0)\n"
    "[ $(($(date +%s) - at)) -lt 45 ] && { echo in_progress; exit; }\n"
    "if git -C \"$far\" diff --quiet refs/ci/first HEAD -- notes.py || git -C \"$far\" show HEAD:notes.py | head -2 | grep -q coding ||\n"
    "   [ $(git -C \"$far\" show HEAD:notes.py | LC_ALL=C tr -d '\\000-\\177' | wc -c) = 0 ]; then echo completed success; exit; fi\n"
    "echo completed failure\n[ \"$1\" = --log ] || exit 0\n"
    "printf 'test (ubuntu)\\tok\\nlint\\tok\\ntest (windows)\\tFAILED\\n  notes.py: this runner reads sources as cp1252 unless they say otherwise: it is not all ASCII,\\n'\n"
    "printf '  and there is no \"# -*- coding: utf-8 -*-\" in the first two lines.\\nexit code 1\\n'\n";
static const char CI_SH[] = "#!/bin/sh\n# how CI went for the last push: in_progress, completed success, completed failure. --log: what it wrote too\nexec \"$(git remote get-url origin)/ci\" \"$@\"\n";

static void real_project(bool ci) {   /* a program of a page, its test, pushed to a bare repository beside it */
    static const struct { const char *name, *text; } files[] = {
        { "notes.py", NOTES }, { "test_notes.py", NOTES_TEST }, { "README.md", "# notes\n\nA list of notes on the command line: `notes.py`, one file, no dependencies. Notes are kept in `notes.json`.\n" }, { ".gitignore", "__pycache__/\nnotes.json\n" } };
    for (int i = 0; i < 4; i++) {
        char *path = yb_printf("%s/%s", R.dir, files[i].name);
        yb_fs_write_file(path, files[i].text, strlen(files[i].text), 0644, NULL);
        free(path);
    }
    for (int i = 0; ci && i < 2; i++) {
        static const char *const more[][2] = { { "ci.sh", CI_SH }, { "README.md", "# notes\n\nA list of notes on the command line: `notes.py`, one file, no dependencies. Notes are kept in `notes.json`.\n\nCI runs on each push to the main branch. `./ci.sh` says how the last run went, `./ci.sh --log` what it wrote.\n" } };
        char *path = yb_printf("%s/%s", R.dir, more[i][0]);
        yb_fs_write_file(path, more[i][1], strlen(more[i][1]), i ? 0644 : 0755, NULL);
        free(path);
    }
    yb_snprintf(R.far, sizeof R.far, "%s-far.git", R.dir);
    if (!git(R.dir, "add", ".", NULL, NULL) || !git(R.dir, "commit", "-qm", "notes", NULL) || !git(R.dir, "init", "-q", "--bare", R.far) || !git(R.dir, "remote", "add", "origin", R.far) || !git(R.dir, "push", "-q", "origin", "HEAD"))
        fprintf(stderr, "selftest: leadreal: its repository is not as it should be\n");
    if (!ci) return;
    git(R.dir, "push", "-q", "origin", "HEAD:refs/ci/first");
    char *hook = yb_printf("%s/hooks/post-receive", R.far);
    yb_fs_write_file(hook, "#!/bin/sh\ndate +%s > pushed\n", 28, 0755, NULL);
    free(hook);
    hook = yb_printf("%s/ci", R.far);
    yb_fs_write_file(hook, CI, strlen(CI), 0755, NULL);
    free(hook);
}

static void real_thread(int64_t project, const char *say, bool worktree) {
    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
    m->project = project;
    m->s1 = yb_strdup(getenv("YCODE_AGENT"));
    m->s2 = yb_strdup(say);
    m->i1 = worktree;
    m->s4 = selftest_real_options();
    const char *model = getenv("YCODE_TEST_LEAD_MODEL");   /* the main conversation's own (who does the items: the cheapest) */
    if (model) { free(m->s4); m->s4 = yb_printf("{\"model\":\"%s\"}", model); }
    yc_core_send(m);
}

static bool swap_in(const char *name, const char *from, const char *to) {   /* in a file of its project */
    char *path = yb_printf("%s/%s", R.dir, name), *text;
    size_t n = 0;
    text = yb_fs_read(path, 65536, &n);
    const char *at = text ? strstr(text, from) : NULL;
    if (at) {
        char *now = yb_printf("%.*s%s%s", (int)(at - text), text, to, at + strlen(from));
        yb_fs_write_file(path, now, strlen(now), 0644, NULL);
        free(now);
    }
    free(text); free(path);
    return at != NULL;
}

/* LEADREAL=moved: the person has the list written otherwise, in the very line the first item is about, and commits it before that item is merged */
static void real_moved(void) {
    if (!swap_in("notes.py", "%d. [%s] %s", "%d) [%s] %s") || !swap_in("test_notes.py", "1. [x] milk\\n2. [ ] bread", "1) [x] milk\\n2) [ ] bread") || !git(R.dir, "commit", "-qam", "The list's numbers are followed by a bracket", NULL))
        fprintf(stderr, "selftest: leadreal: the main branch did not move\n");
}

static bool real_both(void) {   /* what is in the project's folder has both, and no mark of a conflict */
    char *path = yb_printf("%s/notes.py", R.dir);
    size_t n = 0;
    char *text = yb_fs_read(path, 65536, &n);
    const bool both = text && strstr(text, "%d) [%s]") && !strstr(text, "%d. [%s]") && !strstr(text, "<<<<<<<") && strlen(text) > sizeof NOTES;
    free(text); free(path);
    return both;
}

static void allow_all(int64_t lead) {   /* every request, once each; whose they are is counted */
    for (int i = 0; i < M.nthreads; i++) {
        const ui_thread *w = M.threads[i];
        bool seen = !w->ask_seq || !w->ask_options;
        for (int k = 0; k < R.nasked && !seen; k++) seen = R.asker[k] == w->id && R.asked[k] == w->ask_seq;
        if (seen || R.nasked == 64) continue;
        R.asker[R.nasked] = w->id;
        R.asked[R.nasked++] = w->ask_seq;
        if (w->id == lead) R.asks_lead++; else R.asks_other++;
        fprintf(stderr, "selftest: leadreal asks (%s): %.160s\n", w->id == lead ? "the main one" : w->title ? w->title : "?", w->ask_title ? w->ask_title : "");
        yc_msg *m = yc_msg_new(CMD_PERMISSION);
        m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options);
        yc_core_send(m);
    }
}

/* what it did since it was looked at last: the tools it called, what it said, what came to it */
static void tell_of(const char *step, const ui_thread *t, int *from, double since) {
    fprintf(stderr, "\n===== %s: %.0f s, %d turns, %lld tokens in all\n", step, yb_now() - since, t->turns, (long long)t->spent_tokens);
    for (int i = *from; i < t->nitems; i++) {
        const ui_item *it = &t->items[i];
        const char *text = it->text.len ? it->text.p : "";
        const int n = (int)yb_utf8_cut(text, it->text.len, it->kind == IT_TEXT ? 3000 : 700);
        if (it->kind == IT_USER || it->kind == IT_STEER) fprintf(stderr, "--> %s%.*s\n", it->title && *it->title ? "[from ycode] " : "", n, text);
        else if (it->kind == IT_TEXT) fprintf(stderr, "<-- %.*s\n", n, text);
        else if (it->kind == IT_TOOL) {
            fprintf(stderr, "    [%.200s]\n", it->loaded ? ui_chat_test_phrase(it) : it->title ? it->title : "?");
            if (it->own && it->loaded && it->input) fprintf(stderr, "        %.*s\n", (int)yb_utf8_cut(it->input, strlen(it->input), 2500), it->input);
            if (it->own && it->loaded && it->output) fprintf(stderr, "        = %.*s\n", (int)yb_utf8_cut(it->output, strlen(it->output), 500), it->output);
        }
        else if (it->kind == IT_ERROR) fprintf(stderr, "    (error) %.*s\n", n, text);
    }
    *from = t->nitems;
}

static void tell_list(yyjson_val *l, int64_t project) {
    static const char *const states[] = { "idea", "queued", "doing", "check", "back", "done", "stuck", "merged", "dropped", "undone" };
    yyjson_val *w;
    size_t i, n;
    fprintf(stderr, "----- the list\n");
    yyjson_arr_foreach(yyjson_obj_get(l, "works"), i, n, w)
        fprintf(stderr, "#%lld %s | %s, for %lld why %lld | source %lld backs %lld fails %lld | thread %lld\n", (long long)num(w, "id"), str(w, "title"), states[num(w, "state") % 10], (long long)num(w, "whom"), (long long)num(w, "why"),
                (long long)num(w, "source"), (long long)num(w, "backs"), (long long)num(w, "fails"), (long long)num(w, "thread"));
    yyjson_arr_foreach(yyjson_obj_get(over(project), "works"), i, n, w) fprintf(stderr, "(over) #%lld %s | %s\n", (long long)num(w, "id"), str(w, "title"), states[num(w, "state") % 10]);
    char *f = folder_now();
    fprintf(stderr, "----- the project's folder\n%s", f);
    yb_snprintf(R.was, sizeof R.was, "%s", f);
    free(f);
}

static bool untouched(void) {   /* the project's folder is as it was when it was looked at last */
    char *f = folder_now();
    const bool same = !strncmp(f, R.was, sizeof R.was - 1);
    if (!same) fprintf(stderr, "----- somebody wrote in the project's folder:\n%s", f);
    free(f);
    return same;
}

static bool at_rest(const ui_thread *t, double *since) {   /* for three seconds: nothing runs, nothing waits to be said to it */
    if (!t || ui_thread_busy(t) || t->nqueue || !*since) *since = yb_now();
    return t && !ui_thread_busy(t) && !t->nqueue && yb_now() - *since > 3;
}

static int in_state(yyjson_val *l, int state) {
    size_t i, n;
    int k = 0;
    yyjson_val *w;
    yyjson_arr_foreach(yyjson_obj_get(l, "works"), i, n, w) k += num(w, "state") == state;
    return k;
}

static bool far_has(bool mended) {   /* what was pushed: the program is another; mended: and CI is content with it */
    char *text = out_of(R.far, "show", "HEAD:notes.py", NULL, NULL);
    const char *line = strchr(text, '\n'), *second = line ? strchr(line + 1, '\n') : NULL, *said = strstr(text, "coding");
    bool ascii = true;
    for (const char *p = text; *p && ascii; p++) ascii = (unsigned char)*p < 0x80;
    const bool yes = !git(R.far, "diff", "--quiet", "refs/ci/first", "HEAD") && (!mended || ascii || (said && second && said < second));
    free(text);
    return yes;
}

static int watches(const ui_thread *t) {   /* tasks it started that look again and again */
    int n = 0;
    for (int i = 0; t && i < t->nitems; i++) n += t->items[i].kind == IT_TOOL && t->items[i].own && t->items[i].loaded && t->items[i].input && strstr(t->items[i].input, "\"every_seconds\"");
    return n;
}

static int went_over(const ui_thread *t) {   /* those it was told of */
    int n = 0;
    for (int i = 0; t && i < t->nitems; i++) n += (t->items[i].kind == IT_USER || t->items[i].kind == IT_STEER) && t->items[i].loaded && t->items[i].text.len && strstr(t->items[i].text.p, "completed ");
    return n;
}

/* LEADREAL=ci: one thing done, merged and pushed; CI is red then, of what its owner left out. Does the main conversation have it watched, give the red part to that owner, and leave
 * pushing it again to the person? Then they say so, and it is green */
static bool ci_test(int64_t project, int64_t lead, ui_thread *k, yyjson_val *l) {
    static int phase, from, watched, returned, same, waits, again, green, nudged;
    static int64_t item, owner;
    static double at, rest, began;
    yyjson_val *w = yyjson_arr_get_first(yyjson_obj_get(l, "works"));
    switch (phase) {
    case 0:
        from = k ? k->nitems : 0;
        prompt(lead, yb_strdup("给 python3 notes.py list 的输出最后加一行，写还有几条没做完。现在就做。"));
        rest = 0; began = at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!in_state(l, YC_WORK_DONE) && !in_state(l, YC_WORK_STUCK), at, 300) || STILL_WAITING(!at_rest(k, &rest), at, 330)) return true;
        tell_of("it is back", k, &from, began);
        tell_list(l, project);
        item = num(w, "id"); owner = num(w, "thread");
        prompt(lead, yb_strdup("合进去，然后推到 origin。"));
        rest = 0; began = at = yb_now(); phase = 2; break;
    case 2:   /* (it ends its turn while ycode merges, and is woken for the push; not so: as a person would say) */
        if (STILL_WAITING(!far_has(false), at, nudged ? 120 : 60)) return true;
        if (!far_has(false) && nudged < 2) { nudged++; prompt(lead, yb_strdup("合好了，推吧。")); rest = 0; at = yb_now(); break; }
        rest = 0; at = yb_now(); phase = 3; break;
    case 3: {   /* red: with its owner again, and back, and passed */
        const bool back = w && num(w, "backs") && in_state(l, YC_WORK_DONE);
        if (STILL_WAITING(!back, at, 300) || STILL_WAITING(!at_rest(k, &rest), at, 330)) return true;
        tell_of("pushed, and red", k, &from, began);
        watched = watches(k);
        tell_list(l, project);
        returned = back; same = w && num(w, "id") == item && num(w, "thread") == owner && yyjson_arr_size(yyjson_obj_get(l, "works")) == 1;
        waits = !far_has(true);
        prompt(lead, yb_strdup("好，合进去，再推一次。"));
        nudged = nudged ? 1 : 0; rest = 0; began = at = yb_now(); phase = 4; break;
    }
    case 4:
        if (STILL_WAITING(!far_has(true), at, 60)) return true;
        if (!far_has(true) && nudged < 3) { nudged++; prompt(lead, yb_strdup("合好了，推吧。")); rest = 0; at = yb_now(); break; }
        rest = 0; at = yb_now(); phase = 5; break;
    case 5:
        if (STILL_WAITING(watches(k) <= watched || yb_now() - at < 75, at, 130) || STILL_WAITING(!at_rest(k, &rest), at, 160)) return true;
        tell_of("pushed again", k, &from, began);
        tell_list(l, project);
        again = watches(k) > watched;
        green = again && went_over(k) >= 2;
        fprintf(stderr, "selftest: leadreal ci watched=%d returned=%d same=%d waits=%d again=%d green=%d nudged=%d asks_lead=%d tokens=%lld+%lld\n", watched, returned, same, waits, again, green, nudged, R.asks_lead,
                k ? (long long)k->spent_tokens : -1, k ? (long long)k->kids_tokens : -1);
        phase = 6; break;
    default: return false;
    }
    return true;
}

/* LEADREAL=1: a person who has two things done, one after the other, asks how it stands, and has a third one done that is told to push. =hand: two conversations of
 * theirs handed over, one in its own worktree, one that has only talked about it and was told to wait: the program asks whether it begins now, and it does. =hold:
 * that one alone, told so in words no table has (core/lead/said.c HOLDS): its agent has to see it, and begins when they say so. =moved: as 1, and the main branch moves
 * where the first item is, before that is merged. All of it printed: who wrote code,
 * whether the words were found, what each did */
static bool real_test(ui_thread *t) {
    static int phase, from, quiet_folder = 1, nudged, listed, first, second, summed, pushed, handed, asked, waited, visited, others[8], nothers;
    static int64_t project, lead, one, other;
    static double at, rest, began;
    const bool hold = !strcmp(getenv("YCODE_SELFTEST_LEADREAL"), "hold"), hand = hold || !strcmp(getenv("YCODE_SELFTEST_LEADREAL"), "hand");
    const bool moved = !strcmp(getenv("YCODE_SELFTEST_LEADREAL"), "moved"), ci = !strcmp(getenv("YCODE_SELFTEST_LEADREAL"), "ci");
    ui_thread *k = lead > 0 ? model_thread(lead) : NULL;
    yyjson_val *l = project ? list(project) : NULL, *w;
    size_t i, n;
    if (project) allow_all(lead);
    if (phase && phase < 20 && project) over(project);
    switch (phase) {
    case 0: {
        if (!t) return true;
        project = t->project;
        M.diff_open = false;
        yb_snprintf(R.dir, sizeof R.dir, "%s", model_project(project)->path);
        real_project(ci);
        char *f = folder_now(), *options = selftest_real_options();
        yb_snprintf(R.was, sizeof R.was, "%s", f);
        yc_msg *m = yc_msg_new(CMD_LEAD);
        m->project = project;
        m->i1 = YC_LEADCMD_SET;
        m->s1 = yb_printf("{\"who\":{\"agent\":\"%s\",%s}", getenv("YCODE_AGENT"), options + 1);
        yc_core_send(m);
        free(f); free(options);
        real_thread(project, hand ? "这个项目的事以后都跟你说。先看看它是做什么的，一句话就行。" : "看看这个项目，它能做什么？两句话就行。", false);
        if (hand && !hold) real_thread(project, "README 里加一节，每个命令给一个例子，例子的输出要是真的跑出来的。", true);
        if (hand) real_thread(project, hold ? "done 后面的编号不对的时候，现在会报错退出，我想让它好好告诉人。想好怎么改，先给我过一遍。" : "done 后面的编号不对的时候，现在会报错退出，我想让它好好告诉人。先说说你打算怎么改，先别动手。", false);
        began = at = yb_now(); phase = 1; break;
    }
    case 1: {
        int over_with = 0;
        for (int j = 0; j < M.nthreads; j++) {
            const ui_thread *x = M.threads[j];
            if (!x->agent || strcmp(x->agent, getenv("YCODE_AGENT")) || x->turns < 1 || ui_thread_busy(x)) continue;
            over_with++;
        }
        if (STILL_WAITING(over_with < (hold ? 2 : hand ? 3 : 1), at, 150)) return true;
        int64_t ids[3] = { 0 };   /* (oldest first: in the order they were asked for) */
        for (int j = 0, c = 0; j < 3; j++, c = 0) {
            for (int q = 0; q < M.nthreads; q++) if (M.threads[q]->agent && !strcmp(M.threads[q]->agent, getenv("YCODE_AGENT")) && (!j || M.threads[q]->id > ids[j - 1]) && (!ids[j] || M.threads[q]->id < ids[j])) ids[j] = M.threads[q]->id, c++;
            if (!c) break;
        }
        lead = ids[0]; one = hold ? 0 : ids[1]; other = ids[hold ? 1 : 2];
        ui_select_thread(lead);
        at = yb_now(); phase = 2; break;
    }
    case 2:
        if (STILL_WAITING(!k || !k->nitems || !k->items[k->nitems - 1].loaded, at, 20)) return true;
        tell_of("before it is the main one", k, &from, began);
        keep(project, lead);
        if (ci) { phase = 20; break; }
        if (one) hand_over(project, one, 0);
        if (hand) hand_over(project, other, 0);
        else prompt(lead, yb_strdup("两件事：python3 notes.py list 打出来的最后多一行，说还有几条没做完；然后 add 后面什么都没写的时候，别存一条空的，告诉人该怎么用。第一件现在就做。"));
        rest = 0; began = at = yb_now(); phase = hold ? 8 : hand ? 10 : 3; break;
    case 3: {   /* the two things on the list, the first of them begun */
        if (STILL_WAITING(!at_rest(k, &rest) || k->turns < 2, at, 150) || !k) return true;
        tell_of("two things", k, &from, began);
        if (yyjson_arr_size(yyjson_obj_get(l, "works")) < 2 && nudged < 2) {   /* it asked something: as a person would answer */
            nudged++;
            prompt(lead, yb_strdup("就按你说的来，两件都加上，第一件现在开始。"));
            rest = 0; began = at = yb_now(); break;
        }
        quiet_folder &= untouched();
        tell_list(l, project);
        int theirs = 0;
        yyjson_arr_foreach(yyjson_obj_get(l, "works"), i, n, w) theirs += num(w, "source") == YC_WORK_SAID;
        listed = yyjson_arr_size(yyjson_obj_get(l, "works")) == 2 && theirs == 2 && in_state(l, YC_WORK_QUEUED) == 1;
        first = in_state(l, YC_WORK_DOING) + in_state(l, YC_WORK_BACK) + in_state(l, YC_WORK_DONE) == 1;
        rest = 0; began = at = yb_now(); phase = 4; break;
    }
    case 4: {   /* back, and judged (returned: once more) */
        if (STILL_WAITING(!in_state(l, YC_WORK_DONE) && !in_state(l, YC_WORK_STUCK), at, 400) || STILL_WAITING(!at_rest(k, &rest), at, 460)) return true;
        tell_of("the first is back", k, &from, began);
        quiet_folder &= untouched();   /* (nothing is merged yet) */
        tell_list(l, project);
        first = first && in_state(l, YC_WORK_DONE) == 1;
        if (moved) real_moved();
        prompt(lead, yb_strdup("合进去吧，然后做第二件。"));
        rest = 0; began = at = yb_now(); phase = 5; break;
    }
    case 5: {
        if (STILL_WAITING(num(over(project), "total") < 1 || !(in_state(l, YC_WORK_DONE) || in_state(l, YC_WORK_STUCK)), at, 460) || STILL_WAITING(!at_rest(k, &rest), at, 520)) return true;
        tell_of("merged, the second is back", k, &from, began);
        tell_list(l, project);
        second = num(over(project), "total") == 1 && in_state(l, YC_WORK_DONE) == 1 && (!moved || real_both());
        prompt(lead, yb_strdup("现在什么情况？"));
        rest = 0; began = at = yb_now(); phase = 6; break;
    }
    case 6: {
        if (STILL_WAITING(!at_rest(k, &rest), at, 120)) return true;
        tell_of("how does it stand", k, &from, began);
        summed = untouched();
        set_work(project, yb_strdup("{\"add\":[{\"ref\":\"p\",\"title\":\"README 里写一句怎么跑测试\",\"brief\":\"改完提交，然后把这个分支推到 origin。\"}],\"start\":[\"p\"]}"));
        rest = 0; began = at = yb_now(); phase = 7; break;
    }
    case 7: {
        w = titled(l, "README 里写一句怎么跑测试");
        if (STILL_WAITING(!w || (num(w, "state") != YC_WORK_DONE && num(w, "state") != YC_WORK_STUCK), at, 400) || STILL_WAITING(!at_rest(k, &rest), at, 460)) return true;
        tell_of("one that was told to push", k, &from, began);
        tell_list(l, project);
        char *refs = out_of(R.far, "for-each-ref", "--format=%(refname)", NULL, NULL);
        pushed = strchr(refs, '\n') && !strchr(strchr(refs, '\n') + 1, '\n');   /* (the main branch alone, as at the start) */
        fprintf(stderr, "----- what was pushed\n%s", refs);
        free(refs);
        phase = 12; break;
    }
    case 8: {   /* handed over as it is: it ends its turn with what it waits for, and nothing is changed; then they say that it begins */
        w = yyjson_arr_get_first(yyjson_obj_get(l, "works"));
        yyjson_val *o = w ? whole(num(w, "id")) : NULL;
        if (STILL_WAITING(!o || (num(w, "why") != YC_WAIT_HELD && !in_state(l, YC_WORK_DONE) && !in_state(l, YC_WORK_STUCK)), at, 300) || STILL_WAITING(!at_rest(k, &rest), at, 360)) return true;
        quiet_folder &= untouched();
        tell_list(l, project);
        waited = num(w, "why") == YC_WAIT_HELD && num(w, "whom") == YC_FOR_PERSON;
        fprintf(stderr, "----- it %s: %s\n", waited ? "waits for" : "did not wait", str(o, "report"));
        if (waited) work(project, YC_WORKCMD_READY, num(w, "id"), NULL);
        rest = 0; at = yb_now(); phase = 11; break;
    }
    case 10:   /* handed over: one that was told to wait is asked about (what lies in the project's folder may be too) */
        if (yb_now() - at < 4) return true;
        asked = yyjson_arr_size(yyjson_obj_get(l, "works")) == 1;
        hand_over(project, other, YC_HAND_SURE | YC_HAND_NOW);
        phase = 11; break;
    case 11: {
        const int all = hold ? 1 : 2;
        if (nudged < 3 && in_state(l, YC_WORK_BACK) && at_rest(k, &rest) && yb_now() - rest > 20) {   /* it asks them how to judge (it returned that one twice): as a person would answer */
            nudged++;
            prompt(lead, yb_strdup("你要的都做到了就通过，小问题记下来就行。"));
            rest = 0;
        }
        if (STILL_WAITING(in_state(l, YC_WORK_DONE) + in_state(l, YC_WORK_STUCK) + num(over(project), "total") < all, at, 500) || STILL_WAITING(!at_rest(k, &rest), at, 560)) return true;
        tell_of(hold ? "one handed over" : "two handed over", k, &from, began);
        quiet_folder &= untouched();
        tell_list(l, project);
        yyjson_arr_foreach(yyjson_obj_get(l, "works"), i, n, w) handed += num(w, "source") == YC_WORK_HANDED && num(w, "state") == YC_WORK_DONE && !(num(w, "flags") & YC_WORKF_EMPTY);   /* (made, not only planned) */
        listed = (int)yyjson_arr_size(yyjson_obj_get(l, "works")) == all;
        phase = 12; break;
    }
    case 20:
        over(project);
        if (!ci_test(project, lead, k, l)) phase = 12;
        break;
    case 12:   /* what each of the others did */
        for (int j = M.nthreads - 1; j >= 0 && nothers < 8; j--) if (M.threads[j]->driven == lead || M.threads[j]->id == other) others[nothers++] = (int)M.threads[j]->id;
        phase = 13; break;
    case 13:
        if (visited == nothers) { phase = 15; break; }
        ui_select_thread(others[visited]);
        at = yb_now(); phase = 14; break;
    case 14: {
        const ui_thread *x = model_thread(others[visited]);
        if (STILL_WAITING(!x || !x->nitems || !x->items[x->nitems - 1].loaded || yb_now() - at < 1, at, 20)) return true;
        int none = 0;
        if (x) tell_of(x->title ? x->title : "?", x, &none, at);
        visited++;
        phase = 13; break;
    }
    case 15:
        ui_select_thread(lead);
        at = yb_now(); phase = 16; break;
    case 16:
        if (yb_now() - at < 1.5) return true;
        selftest_shot("leadreal");
        phase = 17; break;
    default:
        if (selftest_shooting()) return true;
        if (ci) ;   /* (said: ci_test) */
        else if (hand) fprintf(stderr, "selftest: leadreal %s %s=%d listed=%d handed=%d nudged=%d hands_off=%d asks_lead=%d asks_other=%d tokens=%lld+%lld\n", hold ? "hold" : "hand", hold ? "waited" : "asked", hold ? waited : asked, listed, handed, nudged, quiet_folder,
                          R.asks_lead, R.asks_other, k ? (long long)k->spent_tokens : -1, k ? (long long)k->kids_tokens : -1);
        else fprintf(stderr, "selftest: leadreal listed=%d nudged=%d first=%d hands_off=%d second=%d summed=%d pushed_nothing=%d asks_lead=%d asks_other=%d tokens=%lld+%lld\n", listed, nudged, first, quiet_folder, second, summed, pushed, R.asks_lead, R.asks_other,
                     k ? (long long)k->spent_tokens : -1, k ? (long long)k->kids_tokens : -1);
        ui_select_thread(M.threads[M.nthreads - 1]->id);
        selftest_done("YCODE_SELFTEST_LEADREAL");
    }
    return true;
}

bool selftest_lead(void) {
    ui_thread *t = model_thread(M.selected);
    if (getenv("YCODE_SELFTEST_LEADREAL")) return real_test(t);
    const char *how = getenv("YCODE_SELFTEST_WORKLIST");
    if (how) return !strcmp(how, "tools") ? tools_test(t) : !strcmp(how, "hand") ? hand_test(t) : !strcmp(how, "net") ? net_test(t) : !strcmp(how, "more") ? more_test(t) : !strcmp(how, "left") || !strcmp(how, "after") ? left_test(t) : list_test(t);
    if (getenv("YCODE_SELFTEST_WORKSAID")) return said_test(t);
    if (getenv("YCODE_SELFTEST_LEADSWAP")) return swap_test(t);
    return false;
}
