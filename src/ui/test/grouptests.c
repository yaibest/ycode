/* The self test of the project groups (plan 26 step 3, docs/design/group/group.md; tests/run.sh runs it), YCODE_SELFTEST_GROUP:
 * one made in the dialog from two of many projects, its folder and its draft's mode; what a conversation in it is told and
 * reaches (Claude's way and ACP's); its member's changes in the strip and the views, the tabs kept; its members changed,
 * one off the list; deleted.
 * YCODE_SELFTEST_GROUPBACK (step 3b, turn-folders.md): two turns change two members, a person one file between them; each folder's
 * changes of a turn; back to the start and undone; a member too slow to be looked at; an attached worktree the same way.
 * YCODE_SELFTEST_GROUPCOMMIT (step 3d): what the thread changed in three members is ticked, what was there before is not; one
 * commit in each, a message of its own, an agent's, the first one's; one held up by its hook, then made.
 * YCODE_SELFTEST_GROUPREAL: by hand, a real agent does one small thing across two repositories. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/owntool.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include "ui/term/term.h"
#include "proto/link.h"
#include "ui/views/dock_internal.h"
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
    yb_run(dir, add, NULL, &out, 4096); free(out); out = NULL;
    yb_run(dir, commit, NULL, &out, 4096); free(out);
    if (changed) put(dir, "later.md", "To do.\n");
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

/* plan 27: in the sidebar's own section, not in the Dock, its members marked there */
static bool in_dock(int64_t id) {
    static const ui_project *ps[UI_DOCK_PROJECTS];
    for (int i = 0, n = dock_strip(ps, UI_DOCK_PROJECTS); i < n; i++) if (ps[i]->id == id) return true;
    return false;
}
static void press(cui_ctx *ui, cui_rect r, int step) {   /* 0 there, 1 down, 2 up: a frame each */
    if (!step) cui_input_mouse_move(ui, r.x + 60, r.y + r.h / 2);
    else cui_input_mouse_button(ui, CUI_MOUSE_LEFT, step == 1);
}

static bool group_test(cui_ctx *ui, ui_thread *t) {
    static int phase, made, full, told, reach, acp, strip, views, tabs, at_file, term, placed, placed_slot, fit, member, changed, gone, deleted, listed, dock, roots, idle, step;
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
        ui_groups_test_rows();
        at = yb_now(); phase = 50; break;
    case 50:
        if (yb_now() - at < 0.3) return true;
        listed = ui_groups_test_rows() > 0 && ui_groups_count() == 1;
        dock = !in_dock(g) && in_dock(web) && in_dock(api) && dock_current(model_project(web)) && dock_current(model_project(api)) && !dock_current(model_project(demo));
        idle = ui_group_test_idle(NULL) == 2;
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
        step = 0;
        at = yb_now(); phase = 120; break;
    case 120: {   /* its members' rows: web pressed, web again (folded away), api (opened again) */
        bool shut = false;
        int n = ui_group_test_roots(NULL, &shut);
        if (yb_now() - at < (step % 3 ? 0.05 : 0.6)) return true;   /* (between two: past a double click's time) */
        if (step == 3) roots = n == 3 && G->view_member == web && !shut;
        if (step == 6) roots = roots && G->view_member == web && shut;
        if (step == 9) {
            roots = roots && G->view_member == api && !shut;
            if (!roots) fprintf(stderr, "selftest: group: roots %d member %lld shut %d\n", n, (long long)G->view_member, shut);
            phase = 13; break;
        }
        press(ui, ui_group_test_root(step < 6 ? 0 : 1), step % 3);
        step++;
        at = yb_now(); break;
    }
    case 13:
        if (selftest_shooting()) return true;
        ui_open_project(demo);
        at = yb_now(); phase = 14; break;
    case 14:
        if (yb_now() - at < 0.8) return true;
        tabs = model_current_root() == model_project(demo)->root;
        for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].root == model_project(api)->root) tabs = 0;
        G->view_member = 0;
        ui_groups_test_open(g);   /* its row in the sidebar: back at the thread it was left at */
        at = yb_now(); phase = 15; break;
    case 15: {
        if (yb_now() - at < 0.8) return true;
        int file = 0, diff = 0;
        listed = listed && M.selected == main_thread;
        for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].root == model_project(api)->root) { file += M.tabs[i].kind == TAB_FILE; diff += M.tabs[i].kind == TAB_DIFF; }
        if (file != 1 || diff != 1) fprintf(stderr, "selftest: group: tabs back: file %d diff %d of %d\n", file, diff, M.ntabs);
        tabs = tabs && file == 1 && diff == 1;
        /* step 3c: the member the views are on is kept with the folder's state, as over a restart (forgotten meanwhile, above) */
        member = G->view_member == api && model_view_root() == model_project(api)->root;
        if (!member) fprintf(stderr, "selftest: group: member back: %lld\n", (long long)G->view_member);
        /* a member's file by "@": listed under its name */
        yb_snprintf(ui_draft(mt), UI_DRAFT_CAP, "ycode ops: groupat.json @%s/REA", yb_basename(pa));
        if (ui_lay()->thread_page) M.panel_open = false;   /* (in a narrow window it is over the page) */
        at = yb_now(); phase = 150; break;
    }
    case 150: {
        char first[300] = "", want[300];
        yb_snprintf(want, sizeof want, "%s/README.md", yb_basename(pa));
        if (STILL_WAITING(!ui_composer_test_mention_first(first, sizeof first) || strcmp(first, want), at, 20)) return true;
        at_file = !strcmp(first, want);
        if (!at_file) fprintf(stderr, "selftest: group: @ lists: %s\n", first);
        if (yb_now() - at < 0.8) return true;
        selftest_shot("group-mention");
        phase = 151; break;
    }
    case 151: {   /* taken; sent, the agent has its folder */
        if (selftest_shooting()) return true;
        ui_composer_test_mention_accept(mt);
        char want[300];
        yb_snprintf(want, sizeof want, "@%s/README.md ", yb_basename(pa));
        at_file = at_file && strstr(ui_draft(mt), want);
        ui_draft(mt)[0] = 0;
        char *say = yb_printf("which group: say it back: @%s/README.md", yb_basename(pa));
        ui_cmd(CMD_PROMPT, 0, main_thread, say, NULL, 0, 0);
        free(say);
        at = yb_now(); phase = 152; break;
    }
    case 152: {
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 3 || !answered(mt), at, 30)) return true;
        char *want = yb_printf("back=@%s/README.md", pa);
        at_file = at_file && said(mt, want);
        free(want);
        ui_term_test_add(G->root);   /* a terminal: in the member the views are on */
        ui_term_show(true);
        at = yb_now(); phase = 153; break;
    }
    case 153: {
        char *was = yb_printf("%s/where.txt", pa);
        int slot = ui_term_active_slot(G->root);
        static double typed;
        if (term_is_running(G->root, slot) && yb_now() - at > 1.5 && yb_now() - typed > 3) {
            yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
            m->thread = G->root; m->i3 = slot; m->s1 = yb_strdup("pwd > where.txt\r"); m->i1 = (int)strlen(m->s1);
            yc_core_send(m);
            typed = yb_now();
        }
        bool there = yb_fs_exists(was);
        if (STILL_WAITING(!there, at, 20)) { free(was); return true; }
        term = there;
        yb_fs_remove(was, NULL);
        free(was);
        selftest_shot("group-terminal");
        phase = 155; break;
    }
    case 155:   /* the other member picked in the menu beside "+": the views stay where they are */
        if (selftest_shooting()) return true;
        ui_term_test_menu(true);
        step = 0;
        at = yb_now(); phase = 156; break;
    case 156:
        if (yb_now() - at < (step ? 0.05 : 0.8)) return true;
        if (!step) { step = 1; selftest_shot("group-terminal-menu"); break; }
        if (selftest_shooting()) return true;
        press(ui, ui_term_test_menu_item(G->members[0].id == web ? 0 : 1), step - 1);
        at = yb_now();
        if (++step == 4) phase = 157;
        break;
    case 157: {   /* a shell there, its tab saying so with the shell's name; then as another window has it: the same, and one split from it */
        char name[256] = "";
        int slot = ui_term_active_slot(G->root);
        if (STILL_WAITING(!term_is_running(G->root, slot) || ui_term_test_place(G->root, slot, name, sizeof name) != model_project(web)->root, at, 20)) return true;
        char *want = yb_printf("%s \xc2\xb7 ", model_project(web)->name);
        placed = !strncmp(name, want, strlen(want)) && strlen(name) > strlen(want) && model_view_root() == model_project(api)->root;
        free(want);
        if (!placed) fprintf(stderr, "selftest: group: the tab picked is named %s\n", name);
        placed_slot = slot;
        ui_term_test_anew(G->root);
        at = yb_now(); phase = 158; break;
    }
    case 158: {
        char name[256] = "";
        if (STILL_WAITING(ui_term_test_place(G->root, placed_slot, name, sizeof name) != model_project(web)->root, at, 20)) return true;
        placed = placed && !strncmp(name, model_project(web)->name, strlen(model_project(web)->name));
        ui_term_test_activate(G->root, placed_slot);
        placed = placed && ui_term_test_split(G->root) == 2;
        at = yb_now(); phase = 159; break;
    }
    case 159: {
        char *was = yb_printf("%s/where.txt", pw);
        int slot = ui_term_active_slot(G->root);
        static double typed;
        if (slot != placed_slot && term_is_running(G->root, slot) && yb_now() - at > 1.5 && yb_now() - typed > 3) {
            yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
            m->thread = G->root; m->i3 = slot; m->s1 = yb_strdup("pwd > where.txt\r"); m->i1 = (int)strlen(m->s1);
            yc_core_send(m);
            typed = yb_now();
        }
        bool there = yb_fs_exists(was);
        if (STILL_WAITING(!there, at, 20)) { free(was); return true; }
        placed = placed && there;
        yb_fs_remove(was, NULL);
        free(was);
        while (ui_term_test_tabs(G->root) < YC_TERMS - 1) ui_term_test_add(G->root);   /* as many as there may be: they share the row */
        at = yb_now(); phase = 1590; break;
    }
    case 1590:
        if (yb_now() - at < 1.5) return true;
        fit = ui_term_test_fits(ui);
        selftest_shot("group-terminal-many");
        phase = 154; break;
    case 154: {
        if (selftest_shooting()) return true;
        ui_term_show(false);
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
        phase = 190; break;
    }
    case 190:   /* its blank page: what they have, scrolled */
        if (selftest_shooting()) return true;
        ui_new_thread(g, false);
        ui_group_test_idle(NULL);
        at = yb_now(); phase = 191; break;
    case 191: {
        const ui_project *last = G ? model_project(G->members[G->nmembers - 1].id) : NULL;
        if (yb_now() - at < 1) return true;
        if (STILL_WAITING(!last || !model_root_branch(last->root), at, 15)) return true;
        idle = idle && ui_group_test_idle(NULL) == MANY + 1;
        selftest_shot("group-blank");
        phase = 192; break;
    }
    case 192:
        if (selftest_shooting()) return true;
        ui_select_thread(main_thread);
        ui_cmd(CMD_PROMPT, 0, main_thread, "which group", NULL, 0, 0);
        at = yb_now(); phase = 20; break;
    case 20:   /* the running session is told, once */
        if (selftest_shooting()) return true;
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 4 || !answered(mt), at, 30)) return true;
        changed = said(mt, "delta=1");
        ui_cmd(CMD_PROMPT, 0, main_thread, "which group", NULL, 0, 0);
        at = yb_now(); phase = 21; break;
    case 21:
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 5 || !answered(mt), at, 30)) return true;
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
        fprintf(stderr, "selftest: group made=%d full=%d told=%d reach=%d acp=%d strip=%d views=%d tabs=%d at_file=%d term=%d placed=%d fit=%d member=%d changed=%d gone=%d deleted=%d listed=%d dock=%d roots=%d idle=%d\n", made, full, told, reach, acp, strip, views, tabs, at_file, term, placed, fit, member, changed, gone, deleted, listed, dock, roots, idle);
        free(dir); free(pa); free(pw); free(folder);
        selftest_done("YCODE_SELFTEST_GROUP");
    }
    return true;
}

static bool same_status(const char *dir, const char *want) {   /* nothing of ours in its index or its branches */
    char *argv[] = { "git", "status", "--short", NULL }, *out = NULL;
    yb_run(dir, argv, NULL, &out, 4096);
    bool ok = out && !strcmp(out, want);
    if (!ok) fprintf(stderr, "selftest: groupback: status of %s: %s\n", dir, out ? out : "(none)");
    free(out);
    return ok;
}

static const char *note_of(const ui_thread *t, const char *title) {   /* the last note of that kind: its lines */
    for (int i = t ? t->nitems - 1 : -1; i >= 0; i--) if (t->items[i].kind == IT_INFO && t->items[i].title && !strcmp(t->items[i].title, title)) return t->items[i].input ? t->items[i].input : "";
    return NULL;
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
    case 6:   /* step 3b: gone back over: each as it was at the start */
        if (selftest_shooting()) return true;
        if (!ui_revert_kind(w, 0)) { fprintf(stderr, "selftest: groupreal cannot go back\n"); phase = 9; break; }
        ui_revert(w, 0, false);
        at = yb_now(); phase = 7; break;
    case 7: {
        if (STILL_WAITING(!note_of(w, "turns-back"), at, 60)) return true;
        const char *note = note_of(w, "turns-back");
        fprintf(stderr, "selftest: groupreal back clean=%d note=[%s]\n", same_status(pa, "") && same_status(pw, "") && same_status(pn, ""), note ? note : "(none)");
        selftest_shot("groupreal-back");
        phase = 9; break;
    }
    default:
        if (selftest_shooting()) return true;
        free(pa); free(pw); free(pn);
        selftest_done("YCODE_SELFTEST_GROUPREAL");
    }
    return true;
}

/* ---- GROUPBACK ---- */

static bool holds(const char *dir, const char *name, const char *what) {   /* the file has exactly this; NULL: it is not there */
    char *path = yb_printf("%s/%s", dir, name), buf[256];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    buf[n] = 0;
    if (f) fclose(f);
    bool ok = what ? f && !strcmp(buf, what) : !f;
    if (!ok) fprintf(stderr, "selftest: groupback: %s is: %s\n", path, f ? buf : "(not there)");
    free(path);
    return ok;
}

static void git(const char *dir, const char *a, const char *b, const char *c) {
    char *argv[] = { "git", (char *)a, (char *)b, (char *)c, NULL }, *out = NULL;
    yb_run(dir, argv, NULL, &out, 4096);
    free(out);
}

static void say_ops(int64_t thread, char *ops) { ui_cmd(CMD_PROMPT, 0, thread, ops, NULL, 0, 0); free(ops); }

static bool back_test(void) {
    static int phase, where, dialog, back, note, undone, slow, tree, tree_undone, clean;
    static int64_t api, web, g, th, tw;
    static double at, sent;
    static char *pa, *pw, *pn, *wt;
    ui_thread *mt = th ? model_thread(th) : NULL, *w = tw ? model_thread(tw) : NULL;
    switch (phase) {
    case 0: {
        ui_thread *t = model_thread(M.selected);
        if (!t || !model_project(t->project)) return true;
        const char *how = getenv("YCODE_SELFTEST_GROUPBACK");
        if (strchr("CB", how[0])) ui_pref_set(PREF_LAYOUT, how[0] == 'C' ? LAYOUT_THREAD : LAYOUT_BENCH);   /* (to look at the others) */
        const char *dir = model_project(t->project)->path;
        pa = yb_printf("%s-api", dir); pw = yb_printf("%s-web", dir); pn = yb_printf("%s-notes", dir);
        yb_fs_mkdirs(pa, YB_FS_SHARED, NULL); yb_fs_mkdirs(pw, YB_FS_SHARED, NULL); yb_fs_mkdirs(pn, YB_FS_SHARED, NULL);
        put(pa, "keep.txt", "k0\n");
        put(pw, "a.txt", "a0\n");
        put(pw, "person.txt", "p0\n");
        put(pn, "README.md", "# notes\n\nNo repository here.\n");
        repo(pa, "# api\n\nAnswers what the web pages ask for.\n", false);
        repo(pw, "# web\n\nThe pages people see.\n", false);
        add_project(pa); add_project(pw); add_project(pn);
        at = yb_now(); phase = 1; break;
    }
    case 1:
        if (STILL_WAITING(!at_path(pa) || !at_path(pw) || !at_path(pn), at, 20)) return true;
        api = at_path(pa)->id;
        web = at_path(pw)->id;
        ui_group_new_open(web);
        ui_group_test_tick(api, true);
        ui_group_test_tick(at_path(pn)->id, true);
        ui_group_test_name("Shop");
        at = yb_now(); phase = 2; break;
    case 2:
        if (yb_now() - at < 1.2) return true;
        selftest_shot("groupback-dialog");   /* (a member with no repository: said) */
        phase = 3; break;
    case 3:
        if (selftest_shooting()) return true;
        ui_group_test_ok();
        at = yb_now(); phase = 4; break;
    case 4: {
        if (STILL_WAITING(!the_group() || the_group()->nmembers != 3, at, 20)) return true;
        g = the_group()->id;
        char *say = yb_printf("ycode ops: b1.json [{\"run\":\"cd '%s' && echo a1 > a.txt && cd '%s' && echo k1 > keep.txt && mkdir -p new && echo b1 > new/b.txt && echo o1 > only-one.txt\"}]", pw, pa);
        start(g, "mock-claude", say);
        at = yb_now(); phase = 5; break;
    }
    case 5: {
        ui_thread *n = newest_in(g, "mock-claude");
        if (n && !th) { th = n->id; ui_select_thread(th); }
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 1 || mt->review.turn != 1, at, 40)) return true;
        put(pa, "keep.txt", "person's\n");   /* between the turns, a person: a file the first turn changed, and one no turn does */
        put(pw, "person.txt", "person's\n");
        say_ops(th, yb_printf("ycode ops: b2.json [{\"run\":\"cd '%s' && echo a2 > a.txt && cd '%s' && echo b2 > new/b.txt && echo c2 > c.txt && rm only-one.txt && git add c.txt\"}]", pw, pa));
        at = yb_now(); phase = 6; break;
    }
    case 6: {
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 2 || mt->review.turn != 2, at, 40)) return true;
        ui_show_changes(mt, 1);
        M.panel_open = true;   /* (where the views are in it) */
        at = yb_now(); phase = 7; break;
    }
    case 7: {   /* the first turn's: shown in the first folder it changed something in, the other a pick away */
        int missed = 0, n = ui_turn_test_where(&missed), files = 0;
        if (STILL_WAITING(n != 2 || !M.diff_folder || M.ndiff < 1 || M.diff_loading, at, 15)) return true;
        if (yb_now() - at < 1) return true;
        where = n == 2 && !missed && ui_turn_elsewhere(mt, 1, &files) == 2 && files == 4 && ui_turn_shown_root(mt) == model_project(web)->root;
        if (!where) fprintf(stderr, "selftest: groupback: where %d missed %d files %d\n", n, missed, files);
        const ui_turn_folder *f = model_turn_folders(th, YC_PRIO_VISIBLE, &n, NULL);
        for (int i = 0; i < n; i++) if (f[i].turn == 1 && f[i].project == api) { ui_load_turn_folder(mt, 1, f[i].row); break; }
        at = yb_now(); phase = 8; break;
    }
    case 8:
        if (STILL_WAITING(ui_turn_shown_root(mt) != model_project(api)->root || M.ndiff != 3, at, 15)) return true;
        if (yb_now() - at < 1) return true;
        where = where && M.ndiff == 3;
        selftest_shot("groupback-turn");
        phase = 9; break;
    case 9:
        if (selftest_shooting()) return true;
        ui_confirm_revert(mt, 0);
        at = yb_now(); phase = 10; break;
    case 10: {   /* web: a.txt; api: new/b.txt, c.txt, (only-one.txt is as it was: not there); keep.txt is the person's now */
        int n = 0, left = 0, busy = 0;
        ui_turn_test_back(&n, &left, &busy);
        if (STILL_WAITING(n < 1, at, 15)) return true;
        dialog = n == 3 && left == 1 && !busy;
        if (!dialog) fprintf(stderr, "selftest: groupback: dialog back %d left %d busy %d\n", n, left, busy);
        if (yb_now() - at < 0.8) return true;
        selftest_shot("groupback-revert");
        phase = 11; break;
    }
    case 11:
        if (selftest_shooting()) return true;
        ui_revert_test_close();
        ui_revert(mt, 0, false);
        at = yb_now(); phase = 12; break;
    case 12: {
        const char *n = note_of(mt, "turns-back");
        static bool left_turn;
        left_turn |= !M.diff_turn;   /* the view of a turn that is gone: the working tree's */
        if (left_turn) M.panel_open = false;   /* (a narrow window's covers the thread) */
        bool undo = ui_turn_test_undo(th);
        if (STILL_WAITING(!n || !undo, at, 20)) return true;
        note = n && undo && left_turn && strstr(n, "\tkeep.txt") && !strstr(n, "a.txt") && !strstr(n, "E\t");
        if (!note) fprintf(stderr, "selftest: groupback: note (undo %d): %s\n", undo, n ? n : "(none)");
        back = holds(pw, "a.txt", "a0\n") && holds(pw, "person.txt", "p0\nperson's\n") && holds(pa, "keep.txt", "k1\nperson's\n") && holds(pa, "new/b.txt", NULL) &&
               holds(pa, "new", NULL) && holds(pa, "c.txt", NULL) && holds(pa, "only-one.txt", NULL);
        if (yb_now() - at < 1) return true;
        selftest_shot("groupback-note");
        phase = 13; break;
    }
    case 13:
        if (selftest_shooting()) return true;
        ui_turn_undo(mt);
        at = yb_now(); phase = 14; break;
    case 14:
        if (STILL_WAITING(!note_of(mt, "turns-undone"), at, 20)) return true;
        undone = note_of(mt, "turns-undone") && holds(pw, "a.txt", "a2\n") && holds(pw, "person.txt", "p0\nperson's\n") && holds(pa, "keep.txt", "k1\nperson's\n") &&
                 holds(pa, "new/b.txt", "b2\n") && holds(pa, "c.txt", "c2\n") && holds(pa, "only-one.txt", NULL);
        clean = same_status(pa, "A  c.txt\n M keep.txt\n?? new/\n") && same_status(pw, " M a.txt\n M person.txt\n");   /* (what the agent added to the index is as it was) */
        if (yb_now() - at < 1) return true;
        selftest_shot("groupback-undone");
        phase = 15; break;
    case 15:   /* a member that takes too long: the message goes, that folder's changes of this turn are not known */
        if (selftest_shooting()) return true;
        git(pw, "config", "filter.slow.clean", "sleep 7; cat");
        put(pw, ".gitattributes", "*.slow filter=slow\n");
        put(pw, "big.slow", "one\n");
        say_ops(th, yb_printf("ycode ops: b3.json [{\"run\":\"echo d3 > '%s/d.txt' && echo a3 > '%s/a.txt'\"}]", pa, pw));
        sent = at = yb_now(); phase = 16; break;
    case 16: {
        char *d = yb_printf("%s/d.txt", pa);
        bool there = yb_fs_exists(d);
        free(d);
        if (STILL_WAITING(!there, at, 20)) return true;
        double took = yb_now() - sent;
        slow = took >= 2.5 && took < 6.5;
        if (!slow) fprintf(stderr, "selftest: groupback: the message went after %.1f s\n", took);
        at = yb_now(); phase = 17; break;
    }
    case 17: {
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->review.turn != 1, at, 60)) return true;   /* (gone back to the start: its first again) */
        ui_show_changes(mt, 1);
        M.panel_open = true;   /* (where the views are in it) */
        at = yb_now(); phase = 18; break;
    }
    case 18: {
        int missed = 0, n = ui_turn_test_where(&missed);
        if (STILL_WAITING(n != 1 || missed != 1 || !M.diff_folder || M.ndiff != 1, at, 40)) return true;
        if (n != 1 || missed != 1 || ui_turn_shown_root(mt) != model_project(api)->root) fprintf(stderr, "selftest: groupback: slow: folders %d missed %d\n", n, missed);
        slow = slow && n == 1 && missed == 1 && ui_turn_shown_root(mt) == model_project(api)->root && M.ndiff == 1;
        if (yb_now() - at < 1) return true;
        ui_confirm_revert(mt, 0);
        at = yb_now(); phase = 180; break;
    }
    case 180: {
        int n = 0, left = 0, busy = 0;
        ui_turn_test_back(&n, &left, &busy);
        if (STILL_WAITING(n < 1, at, 15)) return true;
        if (n != 1 || left || busy) fprintf(stderr, "selftest: groupback: slow: back %d left %d busy %d\n", n, left, busy);
        slow = slow && n == 1 && !left && !busy;
        if (yb_now() - at < 0.8) return true;
        selftest_shot("groupback-missed");
        phase = 19; break;
    }
    case 19:   /* a worktree attached to an ordinary conversation, and that one's own folder */
        if (selftest_shooting()) return true;
        ui_revert_test_close();
        start(api, "mock-claude", yb_strdup("ycode ops: b4.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"beside\"}},"
                                            "{\"run\":\"echo t1 > '$tree/tree.txt' && echo r1 >> '$tree/README.md' && echo own1 > own.txt\"}]"));
        at = yb_now(); phase = 20; break;
    case 20: {
        ui_thread *n = newest_in(api, "mock-claude");
        if (n && !tw) { tw = n->id; ui_select_thread(tw); }
        if (STILL_WAITING(!w || ui_thread_busy(w) || w->turns < 1 || w->review.turn != 1 || w->ntrees != 1, at, 60)) return true;
        if (!w || w->ntrees != 1) { phase = 99; break; }
        wt = yb_strdup(w->trees[0].path);
        put(wt, "mine.txt", "the person's\n");
        ui_show_changes(w, 1);
        M.panel_open = true;   /* (where the views are in it) */
        at = yb_now(); phase = 21; break;
    }
    case 21: {
        int missed = 0, n = ui_turn_test_where(&missed);
        if (STILL_WAITING(n != 1, at, 15)) return true;
        tree = n == 1 && !missed;
        if (yb_now() - at < 1) return true;
        selftest_shot("groupback-tree");
        phase = 22; break;
    }
    case 22:
        if (selftest_shooting()) return true;
        ui_revert(w, 0, false);
        M.panel_open = false;
        at = yb_now(); phase = 23; break;
    case 23:
        if (STILL_WAITING(!note_of(w, "turns-back") || !ui_turn_test_undo(tw), at, 20)) return true;
        tree = tree && note_of(w, "turns-back") && holds(wt, "tree.txt", NULL) && holds(wt, "mine.txt", "the person's\n") && holds(wt, "README.md", "# api\n\nAnswers what the web pages ask for.\n") &&
               holds(pa, "own.txt", NULL) && holds(pa, "d.txt", "d3\n");
        ui_turn_undo(w);
        at = yb_now(); phase = 24; break;
    case 24:
        if (STILL_WAITING(!note_of(w, "turns-undone"), at, 20)) return true;
        tree_undone = note_of(w, "turns-undone") && holds(wt, "tree.txt", "t1\n") && holds(wt, "mine.txt", "the person's\n") && holds(pa, "own.txt", "own1\n") && holds(pa, "d.txt", "d3\n");
        phase = 99; break;
    default:
        fprintf(stderr, "selftest: groupback where=%d dialog=%d back=%d note=%d undone=%d clean=%d slow=%d tree=%d tree_undone=%d\n", where, dialog, back, note, undone, clean, slow, tree, tree_undone);
        free(pa); free(pw); free(pn); free(wt);
        selftest_done("YCODE_SELFTEST_GROUPBACK");
    }
    return true;
}


/* ---- GROUPCOMMIT ---- */

static bool last_commit(const char *dir, const char *want) {   /* its subject and files */
    char *argv[] = { "git", "show", "--name-only", "--format=%s", "HEAD", NULL }, *out = NULL;
    yb_run(dir, argv, NULL, &out, 4096);
    bool ok = out && !strcmp(out, want);
    if (!ok) fprintf(stderr, "selftest: groupcommit: %s last: %s\n", dir, out ? out : "(none)");
    free(out);
    return ok;
}

static bool counts(int64_t project, int on, int all) {
    int o = 0, a = 0, state = ui_group_commit_test(project, &o, &a, NULL);
    if (state != -2 && (o != on || a != all)) fprintf(stderr, "selftest: groupcommit: project %lld: %d of %d ticked, wanted %d of %d\n", (long long)project, o, a, on, all);
    return state != -2 && o == on && a == all;
}

static bool commit_test(void) {
    static int phase, ticked, wrote, made, held, again, clean;
    static int64_t ids[4], g, th;
    static double at;
    static char *dir[4];
    static const char *const names[4] = { "web", "api", "lib", "other" };
    ui_thread *mt = th ? model_thread(th) : NULL;
    int on = 0, all = 0;
    switch (phase) {
    case 0: {
        ui_thread *t = model_thread(M.selected);
        if (!t || !model_project(t->project)) return true;
        const char *how = getenv("YCODE_SELFTEST_GROUPCOMMIT");
        if (strchr("CB", how[0])) ui_pref_set(PREF_LAYOUT, how[0] == 'C' ? LAYOUT_THREAD : LAYOUT_BENCH);
        for (int i = 0; i < 4; i++) {
            dir[i] = yb_printf("%s-%s", model_project(t->project)->path, names[i]);
            yb_fs_mkdirs(dir[i], YB_FS_SHARED, NULL);
            put(dir[i], "a.txt", "0\n");
            put(dir[i], "mixed.txt", "0\n");
            repo(dir[i], "# part\n\nOne part of it.\n", false);
            git(dir[i], "config", "user.name", "t");
            git(dir[i], "config", "user.email", "t@t");
            add_project(dir[i]);
        }
        /* the person's, before the thread */
        put(dir[0], "mixed.txt", "person\n");
        put(dir[1], "person.txt", "person\n");
        put(dir[3], "a.txt", "person\n");
        for (int i = 0; i < 40; i++) { char n[40]; yb_snprintf(n, sizeof n, "notes/page-%02d.md", i); if (!i) { char *d = yb_printf("%s/notes", dir[3]); yb_fs_mkdirs(d, YB_FS_SHARED, NULL); free(d); } put(dir[3], n, "p\n"); }
        char *hook = yb_printf("%s/.git/hooks", dir[2]);
        yb_fs_mkdirs(hook, YB_FS_SHARED, NULL);
        put(hook, "pre-commit", "#!/bin/sh\necho 'lint: c.txt:1 no tests' >&2\nexit 1\n");
        free(hook);
        git(dir[2], "config", "core.hooksPath", ".git/hooks");
        char *argv[] = { "chmod", "+x", ".git/hooks/pre-commit", NULL };
        yb_run(dir[2], argv, NULL, NULL, 0);
        at = yb_now(); phase = 1; break;
    }
    case 1:
        for (int i = 0; i < 4; i++) if (STILL_WAITING(!at_path(dir[i]), at, 20)) return true;
        for (int i = 0; i < 4; i++) ids[i] = at_path(dir[i])->id;
        ui_group_new_open(ids[0]);
        for (int i = 1; i < 4; i++) ui_group_test_tick(ids[i], true);
        ui_group_test_name("Shop");
        ui_group_test_ok();
        at = yb_now(); phase = 2; break;
    case 2: {
        if (STILL_WAITING(!the_group() || the_group()->nmembers != 4, at, 20)) return true;
        g = the_group()->id;
        start(g, "mock-claude", yb_printf("ycode ops: c1.json [{\"run\":\"echo 1 > '%s/a.txt' && echo 1 >> '%s/mixed.txt' && echo 1 > '%s/a.txt' && echo 1 > '%s/[id].ts' && echo 1 > '%s/c.txt'\"}]",
                                          dir[0], dir[0], dir[1], dir[1], dir[2]));
        at = yb_now(); phase = 3; break;
    }
    case 3: {
        ui_thread *n = newest_in(g, "mock-claude");
        if (n && !th) { th = n->id; ui_select_thread(th); }
        if (STILL_WAITING(!mt || ui_thread_busy(mt) || mt->turns < 1 || mt->review.turn != 1, at, 40)) return true;
        ui_group_commit_open(g, th);
        at = yb_now(); phase = 4; break;
    }
    case 4: {
        for (int i = 0; i < 4; i++) if (STILL_WAITING(ui_group_commit_test(ids[i], &on, &all, NULL) == -2 || !all, at, 20)) return true;
        ticked = counts(ids[0], 1, 2) && counts(ids[1], 2, 3) && counts(ids[2], 1, 1) && counts(ids[3], 0, 41);
        ui_group_commit_test_say(ids[0], "The list shows prices");
        ui_group_commit_test_write(ids[1]);
        at = yb_now(); phase = 5; break;
    }
    case 5:
        if (STILL_WAITING(!*ui_group_commit_test_message(ids[1]), at, 20)) return true;
        wrote = !strcmp(ui_group_commit_test_message(ids[1]), "Written for it");
        if (yb_now() - at < 1) return true;
        selftest_shot("groupcommit");
        phase = 6; break;
    case 6:
        if (selftest_shooting()) return true;
        ui_group_commit_test_go();
        at = yb_now(); phase = 7; break;
    case 7: {
        const char *said = "";
        for (int i = 0; i < 3; i++) if (STILL_WAITING(ui_group_commit_test(ids[i], &on, &all, NULL) < 2, at, 20)) return true;
        made = ui_group_commit_test(ids[0], &on, &all, NULL) == 2 && ui_group_commit_test(ids[1], &on, &all, NULL) == 2 &&
               last_commit(dir[0], "The list shows prices\n\na.txt\n") && last_commit(dir[1], "Written for it\n\n[id].ts\na.txt\n");
        held = ui_group_commit_test(ids[2], &on, &all, &said) == 3 && strstr(said, "no tests") && ui_group_commit_test_open() && last_commit(dir[2], "one\n\nREADME.md\na.txt\nmixed.txt\n");
        if (yb_now() - at < 1) return true;
        for (int i = 0; !made && i < 2; i++) { const int s = ui_group_commit_test(ids[i], &on, &all, &said); fprintf(stderr, "selftest: groupcommit: %s is at %d: %s\n", names[i], s, said); }
        selftest_shot("groupcommit-failed");
        phase = 8; break;
    }
    case 8: {   /* closed and opened again: what failed is still there; the hook content, it is made */
        if (selftest_shooting()) return true;
        ui_group_commit_test_close();
        char *hook = yb_printf("%s/.git/hooks/pre-commit", dir[2]);
        yb_fs_remove(hook, NULL);
        free(hook);
        ui_group_commit_open(g, th);
        const char *said = "";
        again = ui_group_commit_test(ids[2], &on, &all, &said) == 3 && strstr(said, "no tests");
        ui_group_commit_test_say(ids[2], "The library knows prices");
        at = yb_now(); phase = 9; break;
    }
    case 9:
        if (STILL_WAITING(!counts(ids[2], 1, 1) || !counts(ids[0], 0, 1), at, 20)) return true;
        if (yb_now() - at < 0.8) return true;
        ui_group_commit_test_go();
        at = yb_now(); phase = 10; break;
    case 10:
        if (STILL_WAITING(ui_group_commit_test_open(), at, 20)) return true;
        again = again && !ui_group_commit_test_open() && last_commit(dir[2], "The library knows prices\n\nc.txt\n");
        clean = same_status(dir[0], " M mixed.txt\n") && same_status(dir[1], "?? person.txt\n") && same_status(dir[2], "") && same_status(dir[3], " M a.txt\n?? notes/\n");
        if (yb_now() - at < 1) return true;
        selftest_shot("groupcommit-done");
        phase = 99; break;
    default:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: groupcommit ticked=%d wrote=%d made=%d held=%d again=%d clean=%d\n", ticked, wrote, made, held, again, clean);
        for (int i = 0; i < 4; i++) free(dir[i]);
        selftest_done("YCODE_SELFTEST_GROUPCOMMIT");
    }
    return true;
}

bool selftest_group(cui_ctx *ui) {
    if (getenv("YCODE_SELFTEST_GROUPCOMMIT")) return commit_test();
    if (getenv("YCODE_SELFTEST_GROUPBACK")) return back_test();
    static int on = -1;
    if (getenv("YCODE_SELFTEST_GROUPREAL")) return real_test();
    if (on < 0) on = getenv("YCODE_SELFTEST_GROUP") != NULL;
    if (!on || !getenv("YCODE_SELFTEST_GROUP")) return false;
    return group_test(ui, model_thread(M.selected));
}
