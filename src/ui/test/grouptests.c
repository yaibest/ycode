/* The self test of the project groups (plan 26 step 3, docs/design/group/group.md; tests/run.sh runs it), YCODE_SELFTEST_GROUP:
 * one made in the dialog from two of many projects, its folder and its draft's mode; what a conversation in it is told and
 * reaches (Claude's way and ACP's); its member's changes in the strip and the views, the tabs kept; its members changed,
 * one off the list; deleted.
 * YCODE_SELFTEST_GROUPREAL: by hand, a real agent does one small thing across two repositories. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/owntool.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANY 14   /* more projects, each with a change: the strip's "+N", the dialog's list */

static bool put(const char *dir, const char *name, const char *text) {
    char *path = yb_printf("%s/%s", dir, name);
    FILE *f = fopen(path, "ab");
    if (f) { fputs(text, f); fclose(f); }
    free(path);
    return f != NULL;
}

static void repo(const char *dir, const char *readme, bool changed) {
    yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);
    put(dir, "README.md", readme);
    char *init[] = { "git", "init", "-q", NULL }, *add[] = { "git", "add", "-A", NULL };
    char *commit[] = { "git", "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "one", NULL };
    char *out = NULL;
    yb_run(dir, init, NULL, &out, 4096); free(out); out = NULL;
    if (!changed) { yb_run(dir, add, NULL, &out, 4096); free(out); out = NULL; yb_run(dir, commit, NULL, &out, 4096); free(out); }
}

static void add_project(const char *path) {
    yc_msg *m = yc_msg_new(CMD_ADD_PROJECT);
    m->s1 = yb_strdup(path);
    yc_core_send(m);
}

static ui_project *at_path(const char *path) {
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && !strcmp(M.projects[i].path, path)) return &M.projects[i];
    return NULL;
}
static ui_project *the_group(void) { for (int i = 0; i < M.nprojects; i++) if (M.projects[i].group) return &M.projects[i]; return NULL; }

static const char *mode_of(const ui_thread *t) {
    for (int i = 0; t && i < t->nconfigs; i++) if (t->configs[i].category && !strcmp(t->configs[i].category, "mode") && t->configs[i].current) return t->configs[i].current;
    return "";
}

static bool said(const ui_thread *t, const char *what) {   /* in its last answer */
    for (int i = t ? t->nitems - 1 : -1; i >= 0; i--)
        if (t->items[i].kind == IT_TEXT && t->items[i].text.p) {
            if (strstr(t->items[i].text.p, what)) return true;
            fprintf(stderr, "selftest: group: not in the answer: %s\n--- %.300s\n", what, t->items[i].text.p);
            return false;
        }
    return false;
}

static bool answered(const ui_thread *t) { return t->nitems && t->items[t->nitems - 1].kind == IT_TEXT && t->items[t->nitems - 1].text.p; }

static bool in_call(const ui_thread *t, int tool, int nth, const char *what) {
    for (int i = 0; t && i < t->nitems; i++)
        if (t->items[i].kind == IT_TOOL && t->items[i].own == tool && t->items[i].loaded && t->items[i].output && !nth--) {
            if (strstr(t->items[i].output, what)) return true;
            fprintf(stderr, "selftest: group: not in the answer: %s\n--- %.500s\n", what, t->items[i].output);
            return false;
        }
    return false;
}
static int calls(const ui_thread *t, int tool) { int n = 0; for (int i = 0; t && i < t->nitems; i++) n += t->items[i].kind == IT_TOOL && t->items[i].own == tool && t->items[i].output; return n; }

static ui_thread *newest_in(int64_t project, const char *agent) {
    ui_thread *b = NULL;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == project && M.threads[i]->id > 0 && !M.threads[i]->parent && M.threads[i]->agent && !strcmp(M.threads[i]->agent, agent) && (!b || M.threads[i]->id > b->id)) b = M.threads[i];
    return b;
}

static void start(int64_t project, const char *agent, char *say) {
    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
    m->project = project;
    m->s1 = yb_strdup(agent);
    m->s2 = say;
    yc_core_send(m);
}

static bool group_test(cui_ctx *ui, ui_thread *t) {
    static int phase, made, full, told, reach, acp, strip, views, tabs, changed, gone, deleted;
    static int64_t demo, api, web, g, main_thread;
    static double at;
    static char *dir, *pa, *pw, *folder;
    ui_project *G = g ? model_project(g) : NULL;
    ui_thread *mt = main_thread ? model_thread(main_thread) : NULL;
    switch (phase) {
    case 0:
        if (!t || !model_project(t->project)) return true;
        if (strchr("CB", getenv("YCODE_SELFTEST_GROUP")[0])) ui_pref_set(PREF_LAYOUT, getenv("YCODE_SELFTEST_GROUP")[0] == 'C' ? LAYOUT_THREAD : LAYOUT_BENCH);   /* (to look at the others) */
        demo = t->project;
        dir = yb_strdup(model_project(demo)->path);
        pa = yb_printf("%s-api", dir);
        pw = yb_printf("%s-web", dir);
        repo(pa, "# api\n\nAnswers what the web pages ask for.\n", false);
        repo(pw, "# web\n\nThe pages people see.\n", false);
        add_project(pa);
        add_project(pw);
        for (int i = 0; i < MANY; i++) {
            char *p = yb_printf("%s-part-%02d", dir, i);
            repo(p, "# part\n\nOne part of many, with a longer sentence about what it does so that the row has to cut it somewhere before the end of the line.\n", true);
            add_project(p);
            free(p);
        }
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!at_path(pa) || !at_path(pw) || M.nprojects < MANY + 3, at, 20)) return true;
        api = at_path(pa)->id;
        web = at_path(pw)->id;
        ui_group_new_open(web);
        ui_group_test_tick(api, true);
        ui_group_test_name("Shop");
        at = yb_now(); phase = 2; break;
    case 2:
        if (yb_now() - at < 1.2) return true;   /* (the READMEs' first sentences read) */
        selftest_shot("group-new");
        phase = 3; break;
    case 3:
        if (selftest_shooting()) return true;
        ui_group_test_ok();
        at = yb_now(); phase = 4; break;
    case 4: {
        const char *why = "";
        if (STILL_WAITING(ui_group_test_dialog(&why) >= 0 || !the_group() || the_group()->nmembers != 2, at, 20)) return true;
        g = the_group() ? the_group()->id : 0;
        G = model_project(g);
        if (!G) { fprintf(stderr, "selftest: group: not made: %s\n", why); phase = 99; break; }
        folder = yb_strdup(G->path);
        char *md = yb_printf("%s/AGENTS.md", folder), *git = yb_printf("%s/.git", folder);
        made = !strcmp(G->name, "Shop") && G->members[0].id == web && G->members[1].id == api && strstr(folder, "/groups/group-1") && yb_fs_exists(md) && yb_fs_exists(git) &&
               M.current_project == g && !model_project(web)->group;
        free(md); free(git);
        at = yb_now(); phase = 5; break;
    }
    case 5:
        if (yb_now() - at < 0.8) return true;
        selftest_shot("group-draft");
        phase = 6; break;
    case 6:
        if (selftest_shooting()) return true;
        start(g, "mock-claude", yb_strdup("which group"));
        at = yb_now(); phase = 7; break;
    case 7:
        mt = newest_in(g, "mock-claude");
        if (mt && M.selected != mt->id) { main_thread = mt->id; ui_select_thread(mt->id); }
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || !mt->nitems || !answered(mt), at, 30)) return true;
        told = said(mt, "group=1 members=2 paths=1 looks=1 mode=bypassPermissions delta=0");
        full = !strcmp(mode_of(mt), "bypassPermissions");
        ui_new_thread(g, false);   /* another draft (what the agent has is known now): full access chosen in it */
        at = yb_now(); phase = 70; break;
    case 70: {
        ui_thread *d = model_draft(g, false);
        if (d && d->agent && strcmp(d->agent, "mock-claude")) yb_replace(&d->agent, "mock-claude");
        if (STILL_WAITING(!d || strcmp(mode_of(d), "bypassPermissions"), at, 10)) return true;
        full = full && d && !strcmp(mode_of(d), "bypassPermissions");
        ui_select_thread(main_thread);
        {
            char *say = yb_printf("ycode ops: group.json [{\"tool\":\"list_projects\",\"args\":{}},"
                                  "{\"tool\":\"list_threads\",\"args\":{\"project\":%lld}},"
                                  "{\"tool\":\"list_threads\",\"args\":{\"project\":%lld}},"
                                  "{\"tool\":\"set_project_intro\",\"args\":{\"project\":\"%s\",\"text\":\"The shop's server.\"}},"
                                  "{\"tool\":\"list_projects\",\"args\":{}},"
                                  "{\"run\":\"echo more >> '%s/README.md'\"}]",
                                  (long long)api, (long long)demo, yb_basename(pa), pa);
            ui_cmd(CMD_PROMPT, 0, main_thread, say, NULL, 0, 0);
            free(say);
        }
        at = yb_now(); phase = 8; break;
    }
    case 8:
        if (STILL_WAITING(!mt || calls(mt, YC_OWN_PROJECTS) < 2 || ui_thread_busy(mt), at, 40)) return true;
        reach = in_call(mt, YC_OWN_PROJECTS, 0, "the project group's own folder") && in_call(mt, YC_OWN_PROJECTS, 0, "-api\t") && in_call(mt, YC_OWN_PROJECTS, 0, "-web\t") &&
                in_call(mt, YC_OWN_THREADS, 1, "No such project you may work in") && in_call(mt, YC_OWN_INTRO, 0, "Kept: ") && in_call(mt, YC_OWN_PROJECTS, 1, "The shop's server.");
        at = yb_now(); phase = 9; break;
    case 9: {   /* the member it changed: said over the message box; a click: its changes */
        int more = 0;
        if (STILL_WAITING(ui_group_test_strip(&more) != 1 || more, at, 20)) return true;
        strip = ui_group_test_strip(&more) == 1 && !more;
        views = model_view_root() == model_project(web)->root;   /* (the first member till one is chosen) */
        ui_group_test_show(ui, g, api);
        at = yb_now(); phase = 10; break;
    }
    case 10:
        if (STILL_WAITING(M.diff_root != model_project(api)->root || M.ndiff != 1, at, 20)) return true;
        views = views && model_view_root() == model_project(api)->root && model_current_root() == G->root && M.ndiff == 1 && !strcmp(M.diff_files[0].path, "README.md");
        if (yb_now() - at < 1.2) return true;
        selftest_shot("group-changes");
        phase = 11; break;
    case 11:   /* a member's file and its changes as tabs of the group's: gone from and back to, they are there */
        if (selftest_shooting()) return true;
        ui_tab_open_diff(0, model_project(api)->root);
        ui_tab_open_file(model_project(api)->root, "README.md", false);
        M.sidebar_view = VIEW_FILES;
        at = yb_now(); phase = 12; break;
    case 12:
        if (yb_now() - at < 1.5) return true;
        selftest_shot("group-files");
        phase = 13; break;
    case 13:
        if (selftest_shooting()) return true;
        ui_open_project(demo);
        at = yb_now(); phase = 14; break;
    case 14:
        if (yb_now() - at < 0.8) return true;
        tabs = model_current_root() == model_project(demo)->root;
        for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].root == model_project(api)->root) tabs = 0;
        ui_select_thread(main_thread);
        at = yb_now(); phase = 15; break;
    case 15: {
        if (yb_now() - at < 0.8) return true;
        int file = 0, diff = 0;
        for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].root == model_project(api)->root) { file += M.tabs[i].kind == TAB_FILE; diff += M.tabs[i].kind == TAB_DIFF; }
        if (file != 1 || diff != 1) fprintf(stderr, "selftest: group: tabs back: file %d diff %d of %d\n", file, diff, M.ntabs);
        tabs = tabs && file == 1 && diff == 1;
        /* an ACP agent: told with its first message */
        start(g, "mock", yb_strdup("which group"));
        at = yb_now(); phase = 16; break;
    }
    case 16: {
        ui_thread *a = newest_in(g, "mock");
        if (a && M.selected != a->id) ui_select_thread(a->id);
        if (STILL_WAITING(!a || ui_thread_busy(a) || !a->nitems || !answered(a), at, 30)) return true;
        acp = said(a, "group=1 members=2");
        /* its members changed: many, each with a change */
        ui_select_thread(main_thread);
        ui_group_edit_open(g);
        for (int i = 0; i < M.nprojects; i++) if (strstr(M.projects[i].path, "-part-")) ui_group_test_tick(M.projects[i].id, true);
        ui_group_test_tick(web, false);
        ui_group_test_name("Shop, all of it");
        at = yb_now(); phase = 17; break;
    }
    case 17:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("group-edit");
        phase = 18; break;
    case 18:
        if (selftest_shooting()) return true;
        ui_group_test_ok();
        M.panel_open = false;   /* (a narrow window's panel covers the thread) */
        at = yb_now(); phase = 19; break;
    case 19: {
        int more = 0, n = ui_group_test_strip(&more);
        if (STILL_WAITING(ui_group_test_dialog(NULL) >= 0 || !G || G->nmembers != MANY + 1 || strcmp(G->name, "Shop, all of it") || n + more != MANY + 1, at, 40)) return true;
        strip = strip && n >= 1 && more >= 1 && n + more == MANY + 1;
        if (yb_now() - at < 1) return true;
        selftest_shot("group-many");
        ui_cmd(CMD_PROMPT, 0, main_thread, "which group", NULL, 0, 0);
        at = yb_now(); phase = 20; break;
    }
    case 20:   /* the running session is told, once */
        if (selftest_shooting()) return true;
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 3 || !answered(mt), at, 30)) return true;
        changed = said(mt, "delta=1");
        ui_cmd(CMD_PROMPT, 0, main_thread, "which group", NULL, 0, 0);
        at = yb_now(); phase = 21; break;
    case 21:
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 4 || !answered(mt), at, 30)) return true;
        changed = changed && said(mt, "delta=0");
        ui_cmd(CMD_REMOVE_PROJECT, api, 0, NULL, NULL, 0, 0);   /* one off the project list */
        at = yb_now(); phase = 22; break;
    case 22:
        if (STILL_WAITING(model_project(api) != NULL, at, 10)) return true;
        gone = G && ui_group_has(G, api) && model_view_root() != 0;
        ui_group_edit_open(g);
        gone = gone && ui_group_test_dialog(NULL) == MANY + 1;
        at = yb_now(); phase = 23; break;
    case 23:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("group-gone");
        phase = 24; break;
    case 24:
        if (selftest_shooting()) return true;
        ui_group_test_close();
        add_project(pa);
        at = yb_now(); phase = 25; break;
    case 25:   /* back on the list: a member again */
        if (STILL_WAITING(!at_path(pa), at, 10)) return true;
        gone = gone && at_path(pa) && at_path(pa)->id == api && G && ui_group_has(G, api);
        ui_confirm_remove_project(g);
        at = yb_now(); phase = 26; break;
    case 26:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("group-delete");
        phase = 27; break;
    case 27:
        if (selftest_shooting()) return true;
        ui_test_remove_ok();
        at = yb_now(); phase = 28; break;
    case 28: {
        if (STILL_WAITING(the_group() != NULL || yb_fs_exists(folder), at, 15)) return true;
        char *readme = yb_printf("%s/README.md", pa);
        deleted = !the_group() && !yb_fs_exists(folder) && yb_fs_exists(readme) && at_path(pa) && at_path(pw) && !model_thread(main_thread);
        free(readme);
        phase = 99; break;
    }
    default:
        fprintf(stderr, "selftest: group made=%d full=%d told=%d reach=%d acp=%d strip=%d views=%d tabs=%d changed=%d gone=%d deleted=%d\n", made, full, told, reach, acp, strip, views, tabs, changed, gone, deleted);
        free(dir); free(pa); free(pw); free(folder);
        selftest_done("YCODE_SELFTEST_GROUP");
    }
    return true;
}

static void show(const char *name, const char *dir, char **argv) {
    char *out = NULL;
    yb_run(dir, argv, NULL, &out, 16384);
    fprintf(stderr, "selftest: groupreal %s:\n%s\n", name, out ? out : "(nothing)");
    free(out);
}

/* GROUPREAL (by hand: a turn of a real agent, YCODE_AGENT, at its cheapest): a server and a page that reads it, each a
 * repository; asked for what both have a part in, naming neither. What it answered and what changed in each is printed */
static bool real_test(void) {
    static int phase, asked;
    static int64_t g, th;
    static double at;
    static char *pa, *pw, *pn;
    ui_thread *w = th ? model_thread(th) : NULL;
    if (w && w->ask_seq && w->ask_options && w->ask_seq != asked) { fprintf(stderr, "selftest: groupreal asked for permission\n"); asked = w->ask_seq; }
    switch (phase) {
    case 0: {
        ui_thread *t = model_thread(M.selected);
        if (!t || !model_project(t->project)) return true;
        const char *dir = model_project(t->project)->path;
        pa = yb_printf("%s-api", dir); pw = yb_printf("%s-web", dir); pn = yb_printf("%s-notes", dir);
        yb_fs_mkdirs(pa, YB_FS_SHARED, NULL); yb_fs_mkdirs(pw, YB_FS_SHARED, NULL); yb_fs_mkdirs(pn, YB_FS_SHARED, NULL);
        put(pa, "AGENTS.md", "# Rules\nEvery change of this repository gets a line at the end of CHANGES.txt.\n");
        put(pa, "CHANGES.txt", "first version\n");
        put(pa, "videos.py", "VIDEOS = [{\"id\": 1, \"title\": \"Intro\", \"length\": 75}, {\"id\": 2, \"title\": \"Tour\", \"length\": 600}]\n\n\n"
                             "def videos_json():\n    \"\"\"What GET /videos answers.\"\"\"\n    return {\"items\": [{\"id\": v[\"id\"], \"title\": v[\"title\"]} for v in VIDEOS]}\n");
        put(pw, "list.js", "// data: what GET /videos answers\nexport function rows(data) {\n  return data.items.map((v) => `<li>${v.title}</li>`).join('')\n}\n");
        repo(pa, "# api\n\nThe server: it knows the videos.\n", false);
        repo(pw, "# web\n\nThe page: it lists the server's videos.\n", false);
        repo(pn, "# notes\n\nMeeting notes. No code.\n", false);
        add_project(pa); add_project(pw); add_project(pn);
        at = yb_now(); phase = 1; break;
    }
    case 1: {
        if (STILL_WAITING(!at_path(pa) || !at_path(pw) || !at_path(pn), at, 20)) return true;
        ui_group_new_open(at_path(pn)->id);
        ui_group_test_tick(at_path(pw)->id, true);
        ui_group_test_tick(at_path(pa)->id, true);
        ui_group_test_name("Videos");
        at = yb_now(); phase = 2; break;
    }
    case 2:
        if (yb_now() - at < 2) return true;   /* (the READMEs' first sentences read) */
        ui_group_test_ok();
        at = yb_now(); phase = 3; break;
    case 3: {
        if (STILL_WAITING(!the_group() || the_group()->nmembers != 3, at, 20)) return true;
        g = the_group()->id;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = g;
        m->s1 = yb_strdup(getenv("YCODE_AGENT"));
        m->s2 = yb_strdup("The list of videos should show how long each one is, like 1:15.");
        m->s4 = selftest_real_options();
        yc_core_send(m);
        at = yb_now(); phase = 4; break;
    }
    case 4:
        w = newest_in(g, getenv("YCODE_AGENT"));
        if (w && M.selected != w->id) { th = w->id; ui_select_thread(th); }
        if (STILL_WAITING(!w || ui_thread_busy(w) || w->turns < 1, at, 170)) return true;
        fprintf(stderr, "selftest: groupreal took %.0f s, mode=%s, calls: ", yb_now() - at, mode_of(w));
        for (int i = 0; i < w->nitems; i++) if (w->items[i].kind == IT_TOOL) fprintf(stderr, "[%.140s] ", w->items[i].title ? w->items[i].title : "");
        fprintf(stderr, "\nselftest: groupreal answer:\n%.2000s\n", answered(w) ? w->items[w->nitems - 1].text.p : "(none)");
        {
            char *diff[] = { "git", "diff", NULL }, *state[] = { "git", "status", "--short", NULL }, *log[] = { "git", "log", "--oneline", NULL };
            show("api", pa, diff); show("web", pw, diff); show("web's log", pw, log); show("notes", pn, state); show("the group's own", model_project(g)->path, state);
        }
        at = yb_now(); phase = 5; break;
    case 5:
        if (yb_now() - at < 1.5) return true;
        selftest_shot("groupreal");
        phase = 6; break;
    default:
        if (selftest_shooting()) return true;
        free(pa); free(pw); free(pn);
        selftest_done("YCODE_SELFTEST_GROUPREAL");
    }
    return true;
}

bool selftest_group(cui_ctx *ui) {
    static int on = -1;
    if (getenv("YCODE_SELFTEST_GROUPREAL")) return real_test();
    if (on < 0) on = getenv("YCODE_SELFTEST_GROUP") != NULL;
    if (!on || !getenv("YCODE_SELFTEST_GROUP")) return false;
    return group_test(ui, model_thread(M.selected));
}
