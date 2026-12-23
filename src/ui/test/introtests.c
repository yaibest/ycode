/* The self test of the projects' intros (plan 26 step 2, docs/design/group/intro.md; tests/run.sh runs it), YCODE_SELFTEST_INTRO:
 * a project's written from its files, a line of the person's kept over what is written later, out of date once its files
 * change, one that could not be written; a second project by its README, then written because work is sent to it; what a
 * bot is told of them and what it may say of them; gone from the list and back. YCODE_INTRO_LOOK_SECS=1.
 * YCODE_SELFTEST_INTROREAL: by hand, a real agent writes those of the folders in YCODE_INTRO_DIRS (a comma between), printed. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/owntool.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool put(const char *dir, const char *name, const char *text) {
    char *path = yb_printf("%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
    free(path);
    return f != NULL;
}
static const char *line_of(int k) { const char *s = ""; ui_intro_test(k, &s, NULL, NULL, NULL, NULL); return s; }
static int state(void) { return ui_intro_test(0, NULL, NULL, NULL, NULL, NULL); }
static bool is_stale(void) { bool s = false; ui_intro_test(0, NULL, NULL, NULL, &s, NULL); return s; }
static const char *fresh_of(int k) { const char *s = ""; ui_intro_test(k, NULL, NULL, &s, NULL, NULL); return s; }
static bool mine_of(int k) { bool m = false; ui_intro_test(k, NULL, &m, NULL, NULL, NULL); return m; }
static const char *why(void) { const char *s = ""; ui_intro_test(0, NULL, NULL, NULL, NULL, &s); return s; }

static const ui_project *at_path(const char *path) {
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && !strcmp(M.projects[i].path, path)) return &M.projects[i];
    return NULL;
}
static const ui_item *own_of(const ui_thread *t, int tool, int nth) {
    for (int i = 0; t && i < t->nitems; i++) if (t->items[i].kind == IT_TOOL && t->items[i].own == tool && t->items[i].loaded && t->items[i].output && !nth--) return &t->items[i];
    return NULL;
}
static bool says(const ui_item *it, const char *what) {
    bool yes = it && it->output && strstr(it->output, what);
    if (!yes) fprintf(stderr, "selftest: intro: not in the answer: %s\n--- %.900s\n", what, it && it->output ? it->output : "(none)");
    return yes;
}

static bool intro_test(ui_thread *t) {
    static int phase, empty, wrote, kept, stale, again, back, failed, listed, noted, sent, returned;
    static int64_t p1, p2, bp, home;
    static double at;
    static char *dir, *two;
    ui_thread *h = home > 0 ? model_thread(home) : NULL;
    switch (phase) {
    case 0:
        if (!t || !model_project(t->project)) return true;
        p1 = t->project;
        dir = yb_strdup(model_project(p1)->path);
        two = yb_printf("%s-two", dir);
        put(dir, "README.md", "# demo\n\n[![build](x.svg)](y)\n\nA demo that does **one thing** well. And more.\n");
        ui_intro_open(p1);
        at = yb_now(); phase = 1; break;
    case 1:   /* nothing yet: its README's first sentence stands in */
        if (STILL_WAITING(state() != 2, at, 10)) return true;
        if (yb_now() - at < 1.2) return true;
        empty = !line_of(0)[0] && !mine_of(0);
        selftest_shot("intro-empty");
        phase = 2; break;
    case 2:
        if (selftest_shooting()) return true;
        ui_intro_test_do(YC_INTRO_WRITE, 0);
        at = yb_now(); phase = 3; break;
    case 3:   /* the line whose files are not there is left out; none is said of what it said nothing of */
        if (STILL_WAITING(state() != 2 || !line_of(YC_INTRO_WHAT)[0], at, 20)) return true;
        wrote = !strcmp(line_of(YC_INTRO_WHAT), "Mock: A demo that does **one thing** well. And more.") && strstr(line_of(YC_INTRO_PARTS), "src/main.c") && !line_of(YC_INTRO_OFFERS)[0] &&
                !line_of(YC_INTRO_NEEDS)[0] && line_of(YC_INTRO_NOT)[0] && !is_stale() && !why()[0];
        if (!wrote) fprintf(stderr, "selftest: intro wrote \"%s\" | \"%s\" | \"%s\" | \"%s\" why=%s\n", line_of(0), line_of(1), line_of(2), line_of(3), why());
        if (yb_now() - at < 1) return true;
        selftest_shot("intro-written");
        phase = 4; break;
    case 4:
        if (selftest_shooting()) return true;
        ui_intro_test_type(YC_INTRO_WHAT, "The demo we show to customers.");
        at = yb_now(); phase = 5; break;
    case 5:
        if (STILL_WAITING(!mine_of(YC_INTRO_WHAT), at, 6)) return true;
        put(dir, "README.md", "# demo\n\nA demo that does two things now.\n");
        ui_intro_test_close();
        at = yb_now(); phase = 6; break;
    case 6:   /* its README is another: out of date (written already today: not by itself again) */
        if (yb_now() - at < 1.5) return true;
        ui_intro_open(p1);
        at = yb_now(); phase = 7; break;
    case 7:
        if (STILL_WAITING(state() != 2 || !is_stale(), at, 10)) return true;
        stale = is_stale() && !strcmp(line_of(0), "The demo we show to customers.");
        ui_intro_test_do(YC_INTRO_WRITE, 0);
        at = yb_now(); phase = 8; break;
    case 8:   /* the person's words stay, the new ones under them; then taken */
        if (STILL_WAITING(state() != 2 || is_stale(), at, 20)) return true;
        kept = mine_of(0) && !strcmp(line_of(0), "The demo we show to customers.");
        again = !strcmp(fresh_of(0), "Mock: A demo that does two things now.");
        if (yb_now() - at < 1) return true;
        selftest_shot("intro-fresh");
        phase = 9; break;
    case 9:
        if (selftest_shooting()) return true;
        ui_intro_test_do(YC_INTRO_GIVE_BACK, YC_INTRO_WHAT);
        at = yb_now(); phase = 10; break;
    case 10:
        if (STILL_WAITING(mine_of(0) || strcmp(line_of(0), "Mock: A demo that does two things now."), at, 6)) return true;
        back = !mine_of(0) && !strcmp(line_of(0), "Mock: A demo that does two things now.");
        put(dir, "README.md", "# demo\n\nMOCK-FAIL it cannot be written.\n");
        ui_intro_test_do(YC_INTRO_WRITE, 0);
        at = yb_now(); phase = 11; break;
    case 11:   /* it failed: why, and what was there stays */
        if (STILL_WAITING(state() != 2 || !why()[0], at, 20)) return true;
        failed = strstr(why(), "mock failure") && !strcmp(line_of(0), "Mock: A demo that does two things now.");
        if (yb_now() - at < 1) return true;
        selftest_shot("intro-failed");
        phase = 12; break;
    case 12: {   /* another project, and a bot that sees both */
        if (selftest_shooting()) return true;
        ui_intro_test_close();
        yb_fs_mkdirs(two, YB_FS_SHARED, NULL);
        put(two, "README.md", "# two\n\nMOCK-ODD The other half of the demo.\n");
        put(two, "go.mod", "module two\n");
        yc_msg *m = yc_msg_new(CMD_ADD_PROJECT);
        m->s1 = yb_strdup(two);
        yc_core_send(m);
        ui_bot_test_create("Teller", "mock-claude", "You know the projects.");
        at = yb_now(); phase = 13; break;
    }
    case 13: {
        const ui_bot *b = NULL;
        for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, "Teller")) b = &M.bots[i];
        if (STILL_WAITING(!b || b->project <= 0 || !model_project(b->project) || !at_path(two), at, 20)) return true;
        bp = b ? b->project : 0;
        p2 = at_path(two) ? at_path(two)->id : 0;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = bp;
        m->s1 = yb_strdup("mock-claude");
        m->s2 = yb_printf("ycode ops: intro.json [{\"tool\":\"list_projects\",\"args\":{}},"
                          "{\"tool\":\"set_project_intro\",\"args\":{\"project\":%lld,\"text\":\"The demo of the Berlin team.\"}},"
                          "{\"tool\":\"set_project_intro\",\"args\":{\"project\":%lld,\"text\":\"x\",\"line\":\"color\"}},"
                          "{\"tool\":\"set_project_intro\",\"args\":{\"project\":%lld,\"text\":\"me\"}},"
                          "{\"tool\":\"list_projects\",\"args\":{}},"
                          "{\"tool\":\"start_thread\",\"args\":{\"project\":%lld,\"task\":\"quick one\",\"agent\":\"mock\",\"worktree\":false}}]",
                          (long long)p1, (long long)p1, (long long)bp, (long long)p2);
        m->s4 = yb_strdup("{\"bot_home\":true}");
        yc_core_send(m);
        at = yb_now(); phase = 14; break;
    }
    case 14: {
        for (int i = 0; i < M.nbots; i++) if (M.bots[i].project == bp && M.bots[i].home_thread) home = M.bots[i].home_thread;
        if (h && M.selected != home) ui_select_thread(home);
        if (STILL_WAITING(!h || !own_of(h, YC_OWN_START, 0) || ui_thread_busy(h), at, 40)) return true;
        const ui_item *a = own_of(h, YC_OWN_PROJECTS, 0), *b = own_of(h, YC_OWN_PROJECTS, 1);
        listed = says(a, "\n  Mock: A demo that does two things now.\n") && says(a, "\n  MOCK-ODD The other half of the demo.\n");
        noted = says(own_of(h, YC_OWN_INTRO, 0), "Kept: ") && says(own_of(h, YC_OWN_INTRO, 1), "line is one of") && says(own_of(h, YC_OWN_INTRO, 2), "your own folder") &&
                says(b, "\n  The demo of the Berlin team.\n");
        ui_chat_test_scroll(0);
        at = yb_now(); phase = 15; break;
    }
    case 15:
        if (yb_now() - at < 1) return true;
        selftest_shot("intro-bot");
        phase = 16; break;
    case 16:   /* work went to the second: written by itself (its first answer no intro: asked once more) */
        if (selftest_shooting()) return true;
        ui_intro_open(p2);
        at = yb_now(); phase = 17; break;
    case 17:
        if (STILL_WAITING(state() != 2 || !line_of(0)[0], at, 20)) return true;
        sent = !strcmp(line_of(0), "Mock: MOCK-ODD The other half of the demo.") && !mine_of(0);
        ui_intro_test_close();
        ui_cmd(CMD_REMOVE_PROJECT, p2, 0, NULL, NULL, 0, 0);
        at = yb_now(); phase = 18; break;
    case 18: {
        if (STILL_WAITING(at_path(two) != NULL, at, 10)) return true;
        yc_msg *m = yc_msg_new(CMD_ADD_PROJECT);
        m->s1 = yb_strdup(two);
        yc_core_send(m);
        at = yb_now(); phase = 19; break;
    }
    case 19:   /* taken from the list and put back: what it is with it */
        if (STILL_WAITING(!at_path(two), at, 10)) return true;
        ui_intro_open(at_path(two) ? at_path(two)->id : 0);
        at = yb_now(); phase = 20; break;
    case 20:
        if (STILL_WAITING(state() != 2, at, 10)) return true;
        returned = !strcmp(line_of(0), "Mock: MOCK-ODD The other half of the demo.");
        ui_intro_test_close();
        phase = 21; break;
    default:
        fprintf(stderr, "selftest: intro empty=%d wrote=%d stale=%d kept=%d again=%d back=%d failed=%d listed=%d noted=%d sent=%d returned=%d\n", empty, wrote, stale, kept, again, back, failed,
                listed, noted, sent, returned);
        free(dir); free(two);
        selftest_done("YCODE_SELFTEST_INTRO");
    }
    return true;
}

/* INTROREAL (by hand: one question a folder to YCODE_AGENT's cheapest model): the folders are only read */
#define REAL_MAX 24
static bool real_test(void) {
    static int phase, n, k;
    static char *dirs[REAL_MAX];
    static double at;
    const ui_project *p = k < n ? at_path(dirs[k]) : NULL;
    switch (phase) {
    case 0: {
        if (!M.nprojects) return true;
        const char *s = getenv("YCODE_INTRO_DIRS");
        for (; s && *s && n < REAL_MAX; s += strspn(s, ",")) { size_t len = strcspn(s, ","); dirs[n++] = yb_strndup(s, len); s += len; }
        ui_pref_set_text(PREF_TEXT_TR_AGENT, getenv("YCODE_AGENT"));
        phase = 1; break;
    }
    case 1: {
        if (k == n) { phase = 9; break; }
        yc_msg *m = yc_msg_new(CMD_ADD_PROJECT);
        m->s1 = yb_strdup(dirs[k]);
        yc_core_send(m);
        at = yb_now(); phase = 2; break;
    }
    case 2:
        if (STILL_WAITING(!p, at, 10)) return true;
        ui_intro_open(p ? p->id : 0);
        at = yb_now(); phase = 3; break;
    case 3:
        if (STILL_WAITING(state() != 2, at, 30)) return true;
        ui_intro_test_do(YC_INTRO_WRITE, 0);
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(state() != 1, at, 5)) return true;
        phase = 5; break;
    case 5: {
        if (STILL_WAITING(state() != 2, at, 130)) return true;
        static const char *const KEYS[] = { "WHAT", "PARTS", "OFFERS", "NEEDS", "RUN", "NOT" };
        fprintf(stderr, "introreal: == %s (%.1f s) %s\n", dirs[k], yb_now() - at, why());
        for (int i = 0; i < YC_INTRO_LINES; i++) fprintf(stderr, "introreal: %s: %s\n", KEYS[i], line_of(i));
        char name[40];
        yb_snprintf(name, sizeof name, "introreal-%02d", k);
        selftest_shot(name);
        phase = 6; break;
    }
    case 6:
        if (selftest_shooting()) return true;
        ui_intro_test_close();
        free(dirs[k++]);
        phase = 1; break;
    default:
        fprintf(stderr, "selftest: introreal n=%d\n", n);
        selftest_done("YCODE_SELFTEST_INTROREAL");
    }
    return true;
}

bool selftest_intro(void) {
    if (getenv("YCODE_SELFTEST_INTROREAL")) return real_test();
    return getenv("YCODE_SELFTEST_INTRO") ? intro_test(model_thread(M.selected)) : false;
}
