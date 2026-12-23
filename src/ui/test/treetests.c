/* The self tests of plan 25's worktrees (docs/design/worktree/agent-made.md; tests/run.sh runs each): the worktrees agents
 * make, found and said whose; where an agent works; one the person hands to ycode. One a variable YCODE_SELFTEST_<NAME>;
 * owntests.c's selftest_own calls them. Mock agents only: the mock Claude runs the git commands it is told ("ycode ops"). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "ui/term/term.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ui/trees.c, views/treecard.c, views/gitview.c */
void ui_tree_test_cards(int *cards, int *gone);
const char *ui_tree_test_last(void);
void ui_tree_test_click(int64_t id, int what);
void ui_tree_test_answer(int what);
bool ui_tree_test_asked(void);
void ui_tree_test_menu(bool open);
void ui_git_test_tree_adopt(int row);
bool ui_git_test_tree_is(int row, bool *ours, int64_t *id, int64_t *thread);

static const ui_tree *named(const ui_thread *t, const char *name) {
    for (int i = 0; t && i < t->ntrees; i++) if (!strcmp(yb_basename(t->trees[i].path), name)) return &t->trees[i];
    return NULL;
}

static bool anywhere(const char *name) {
    for (int i = 0; i < M.nthreads; i++) if (named(M.threads[i], name)) return true;
    return false;
}

static const ui_item *found_note(const ui_thread *t) {
    for (int i = t ? t->nitems - 1 : -1; i >= 0; i--)
        if (t->items[i].kind == IT_INFO && t->items[i].loaded && t->items[i].input && !strncmp(t->items[i].input, "{\"wt\":", 6)) return &t->items[i];
    return NULL;
}

static int64_t newest_titled(const char *part) {   /* a conversation by the start of its first message */
    int64_t id = 0;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id > id && M.threads[i]->title && strstr(M.threads[i]->title, part)) id = M.threads[i]->id;
    return id;
}

static bool git(const char *folder, const char *a, const char *b, const char *c, const char *d, const char *e, const char *f) {
    char *argv[] = { "git", (char *)a, (char *)b, (char *)c, (char *)d, (char *)e, (char *)f, NULL };
    return yb_run(folder, argv, NULL, NULL, 0) == 0;
}

static void start(int64_t project, const char *text) { ui_cmd(CMD_NEW_THREAD, project, 0, "mock-claude", text, 0, 0); }

static void type(int64_t root, int slot, const char *keys) {
    yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
    m->thread = root;
    m->i3 = slot;
    m->s1 = yb_strdup(keys);
    m->i1 = (int)strlen(keys);
    yc_core_send(m);
}

static void drop(int64_t *th, int n) { for (int i = 0; i < n; i++) if (th[i] > 0) ui_cmd(CMD_DELETE_THREAD, 0, th[i], NULL, NULL, 0, 0); }

/* WTFOUND (AW4): two conversations at work make a worktree each with git: each is its own, registered as not ycode's
 * (managed 0); one checked out detached and one in the system's temporary folder are nobody's; one made by hand while
 * nobody works is nobody's, a turn that begins after it does not get it. Its card: changes in the diff tab, a terminal in
 * it; made ycode's, then deleted from the card's menu; a folder gone by git's own command: its card dim */
static bool found_test(ui_thread *t) {
    static int phase, mine, his, quiet, unowned, card, changes, term, adopted, deleted, gone, kept;
    static int64_t th[3], project, id_a;
    static char folder[700], path_a[700];
    static double at;
    static bool panel, side;
    static unsigned long looks;
    ui_thread *a = th[0] > 0 ? model_thread(th[0]) : NULL, *b = th[1] > 0 ? model_thread(th[1]) : NULL;
    const ui_tree *wa = named(a, "found-a"), *wb = named(b, "found-b");
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        panel = M.diff_open; side = M.sidebar_shown;
        M.diff_open = false;
        start(project, "ycode ops: wtfound-a.json [{\"run\":\"echo one\"},{\"sleep\":1},{\"run\":\"git worktree add -q .worktrees/found-a -b found-a\"},"
                       "{\"run\":\"git worktree add -q --detach .worktrees/look-back\"},{\"run\":\"D=$(mktemp -d /var/tmp/ycwt.XXXXXX) && git worktree add -q $D/tmpwt -b tmpwt && echo $D\"},"
                       "{\"run\":\"cd .worktrees/found-a && echo more >> README.md && git commit -qam more && echo new > new.txt\"},{\"sleep\":2}]");
        start(project, "ycode ops: wtfound-b.json [{\"sleep\":1.6},{\"run\":\"git worktree add -q .claude/worktrees/found-b -b found-b\"},{\"sleep\":1.5}]");
        at = yb_now(); phase = 1; break;
    case 1:
        th[0] = newest_titled("wtfound-a"); th[1] = newest_titled("wtfound-b");
        if (STILL_WAITING(!th[0] || !th[1], at, 15)) return true;
        if (th[0]) ui_select_thread(th[0]);
        at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!wa || !wb || ui_thread_busy(a) || ui_thread_busy(b), at, 40)) return true;
        mine = wa && wa->how == YC_TREE_FOUND && !wa->managed && !wa->at && wa->state == YC_WT_READY && !strcmp(wa->branch, "found-a") && !named(b, "found-a");
        his = wb && !wb->managed && !named(a, "found-b");
        quiet = !anywhere("look-back") && !anywhere("tmpwt");
        if (!mine || !his || !quiet) fprintf(stderr, "selftest: wtfound a=%d b=%d how=%d\n", a ? a->ntrees : -1, b ? b->ntrees : -1, wa ? wa->how : -1);
        id_a = wa ? wa->id : 0;
        yb_snprintf(path_a, sizeof path_a, "%s", wa ? wa->path : "");
        at = yb_now(); phase = 3; break;
    case 3: {   /* the card, its numbers come */
        const ui_item *n = found_note(a);
        int c, g;
        if (n) ui_chat_reveal(a, n->seq);
        ui_tree_now now = { 0 };
        if (id_a) ui_tree_read(id_a, YC_PRIO_VISIBLE, &now);
        if (STILL_WAITING(!n || !now.known || now.files != 2 || yb_now() - at < 0.8, at, 10)) return true;
        ui_tree_test_cards(&c, &g);
        card = c > 0 && now.files == 2 && now.dirty == 1 && now.ahead == 1 && strstr(ui_tree_test_last(), "found-a \xe2\x86\x90 ") != NULL;
        if (!card) fprintf(stderr, "selftest: wtfound card %d \"%s\" files=%d dirty=%d ahead=%d\n", c, ui_tree_test_last(), now.files, now.dirty, now.ahead);
        selftest_shot("wtfound-card");
        phase = 20; break;
    }
    case 20:
        if (selftest_shooting()) return true;
        ui_tree_test_menu(true);
        at = yb_now(); phase = 21; break;
    case 21:
        if (yb_now() - at < 0.4) return true;
        selftest_shot("wtfound-menu");
        phase = 4; break;
    case 4:
        if (selftest_shooting()) return true;
        ui_tree_test_menu(false);
        ui_tree_test_click(id_a, 1);
        at = yb_now(); phase = 5; break;
    case 5: {   /* all it changed since it began, a file's text on both sides */
        const ui_diff_text *x = M.diff_turn == YC_TURN_TREE && M.ndiff == 2 && M.diff_selected >= 0 ? model_diff_text(&M.diff_files[M.diff_selected], YC_PRIO_VISIBLE) : NULL;
        if (STILL_WAITING(!x || yb_now() - at < 1.0, at, 10)) return true;
        ui_tab *d = ui_tab_active();
        changes = x && M.diff_tree == id_a && d && d->kind == TAB_DIFF && d->thread == th[0] && x->new_text && M.sidebar_view == VIEW_GIT;
        if (!changes) fprintf(stderr, "selftest: wtfound changes turn=%d n=%d tree=%lld err=%s\n", M.diff_turn, M.ndiff, (long long)M.diff_tree, M.diff_error ? M.diff_error : "-");
        selftest_shot("wtfound-changes");
        phase = 6; break;
    }
    case 6:
        if (selftest_shooting()) return true;
        ui_select_thread(th[0]);
        if (a && wa) ui_tree_terminal(a, wa);
        at = yb_now(); phase = 7; break;
    case 7: {   /* a terminal in it: what it says of its folder */
        static bool typed;
        int slot = a ? ui_term_active_slot(a->root) : -1;
        if (a && !typed && yb_now() - at > 1.5) { typed = true; type(a->root, slot, "echo at=$(git branch --show-current)\r"); }
        const char *text = a ? term_test_tail(a->root, slot) : NULL;
        bool is = text && strstr(text, "at=found-a") != NULL;
        if (STILL_WAITING(!is, at, 12)) return true;
        term = is;
        ui_term_show(false);
        if (wa) ui_tree_cmd(a, wa->id, YC_WT_ADOPT, false);
        at = yb_now(); phase = 8; break;
    }
    case 8:
        if (STILL_WAITING(!wa || !wa->managed, at, 8)) return true;
        adopted = wa && wa->managed;
        if (wa) ui_tree_ask_delete(wa->id, "found-a", wa->branch);
        ui_tree_test_answer(1);
        at = yb_now(); phase = 9; break;
    case 9:
        if (yb_now() - at < 0.3) return true;
        if (STILL_WAITING(ui_tree_test_asked() || !wa || wa->state != YC_WT_DELETED, at, 15)) return true;
        deleted = wa && wa->state == YC_WT_DELETED && !yb_fs_exists(path_a);
        kept = git(folder, "rev-parse", "-q", "--verify", "found-a", NULL, NULL);   /* (its own commit: its branch stays) */
        /* one by hand, and git's own command takes b's away, while nobody works */
        unowned = git(folder, "worktree", "add", "-q", ".worktrees/by-hand", "-b", "by-hand") && git(folder, "worktree", "remove", "--force", ".claude/worktrees/found-b", NULL, NULL);
        start(project, "ycode ops: wtfound-c.json [{\"run\":\"echo nothing\"},{\"sleep\":1}]");
        at = yb_now(); phase = 10; break;
    case 10: {
        th[2] = newest_titled("wtfound-c");
        ui_thread *c = th[2] ? model_thread(th[2]) : NULL;
        if (STILL_WAITING(!c || c->turns < 1 || ui_thread_busy(c) || !wb || wb->state != YC_WT_DELETED, at, 20)) return true;
        unowned = unowned && c && !c->ntrees && !anywhere("by-hand");
        gone = wb && wb->state == YC_WT_DELETED;
        if (b) ui_select_thread(b->id);
        at = yb_now(); phase = 11; break;
    }
    case 11: {
        static bool asked;
        const char *line;
        int c, g;
        if (yb_now() - at < 1.0) return true;
        const ui_res *r = ui_res_use((yc_rkey){ RK_STATS, 0, 0, NULL }, YC_PRIO_VISIBLE);
        if (!asked) { asked = true; ui_res_refresh((yc_rkey){ RK_STATS, 0, 0, NULL }); }
        line = r->blob ? strstr(r->blob, "wtfound\t") : NULL;
        if (STILL_WAITING(!line, at, 8)) return true;
        ui_tree_test_cards(&c, &g);
        gone = gone && g > 0;
        unsigned long again, found, nobodys;
        double longest = 0;
        if (line && sscanf(line, "wtfound\t%lu\t%lu\t%lu\t%lu\t%*u\t%*u\t%lf", &looks, &again, &found, &nobodys, &longest) == 5)
            fprintf(stderr, "selftest: wtfound looks=%lu again=%lu found=%lu nobodys=%lu longest=%.0f ms\n", looks, again, found, nobodys, longest);
        selftest_shot("wtfound-gone");
        phase = 12; break;
    }
    default:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: wtfound mine=%d his=%d quiet=%d card=%d changes=%d term=%d adopted=%d deleted=%d kept=%d unowned=%d gone=%d\n", mine, his, quiet, card, changes,
                term, adopted, deleted, kept, unowned, gone);
        drop(th, 3);
        git(folder, "worktree", "remove", "--force", ".worktrees/look-back", NULL, NULL);
        git(folder, "worktree", "remove", "--force", ".worktrees/by-hand", NULL, NULL);
        {   /* the one in the system's temporary folder, and that folder */
            char *argv[] = { "sh", "-c", "git worktree list --porcelain | sed -n 's/^worktree \\(.*ycwt\\.[A-Za-z0-9]*\\)\\/tmpwt$/\\1/p' | while read -r d; do git worktree remove --force \"$d/tmpwt\"; rmdir \"$d\"; done", NULL };
            yb_run(folder, argv, NULL, NULL, 0);
        }
        M.diff_open = panel;
        M.sidebar_shown = side;
        selftest_done("YCODE_SELFTEST_WTFOUND");
    }
    return true;
}

/* WTENTER (AW3): an agent says it went into a worktree (Claude Code's EnterWorktree): the composer says where; it leaves:
 * nothing there. "again" (the core started anew): the one it was left in is still said before a turn, and after one */
static bool enter_test(ui_thread *t) {
    static int phase, in, left, back, stays, chip;
    static int64_t th, project;
    static double at;
    bool again = !strcmp(getenv("YCODE_SELFTEST_WTENTER"), "again");
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    const ui_tree *is = w ? model_tree_at(w) : NULL;
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        if (again) {
            th = newest_titled("wtenter.json");
            if (th) ui_select_thread(th);
            at = yb_now(); phase = 5; break;
        }
        start(project, "ycode ops: wtenter.json [{\"run\":\"git worktree add -q .worktrees/entered -b entered\"},{\"enter\":\".worktrees/entered\"},{\"sleep\":2},{\"exit\":true},{\"sleep\":2.5},"
                       "{\"enter\":\".worktrees/entered\"}]");
        at = yb_now(); phase = 1; break;
    case 1:
        th = newest_titled("wtenter.json");
        if (STILL_WAITING(!th, at, 10)) return true;
        ui_select_thread(th);
        at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!is, at, 10)) return true;
        in = is && !strcmp(yb_basename(is->path), "entered") && ui_thread_busy(w);
        at = yb_now(); phase = 3; break;
    case 3:
        if (STILL_WAITING(is, at, 10)) return true;
        left = !is && w && ui_thread_busy(w);
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(!w || ui_thread_busy(w) || !is || !strstr(ui_composer_test_at(), "entered"), at, 12)) return true;
        back = is != NULL;
        chip = is && strstr(ui_composer_test_at(), "entered") != NULL;
        fprintf(stderr, "selftest: wtenter in=%d left=%d back=%d chip=%d trees=%d\n", in, left, back, chip, w ? w->ntrees : -1);
        ui_composer_test_where();
        at = yb_now(); phase = 9; break;
    case 9:
        if (yb_now() - at < 0.5) return true;
        selftest_shot("wtenter");
        phase = 8; break;
    case 5:   /* the core new: said from the database */
        if (STILL_WAITING(!is || yb_now() - at < 0.5, at, 8)) return true;
        stays = is && !strcmp(yb_basename(is->path), "entered");
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: wtenter2.json [{\"run\":\"git branch --show-current\"}]", NULL, 0, 0);
        at = yb_now(); phase = 6; break;
    case 6:
        if (STILL_WAITING(!w || w->turns < 2 || ui_thread_busy(w), at, 15)) return true;
        back = model_tree_at(w) != NULL;   /* (the session resumed says it is there) */
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: wtenter3.json [{\"exit\":true}]", NULL, 0, 0);
        at = yb_now(); phase = 7; break;
    case 7:
        if (STILL_WAITING(!w || w->turns < 3 || ui_thread_busy(w) || is, at, 15)) return true;
        left = !is;
        fprintf(stderr, "selftest: wtenter again stays=%d resumed=%d left=%d\n", stays, back, left);
        drop(&th, 1);
        git(model_project(project)->path, "worktree", "remove", "--force", ".worktrees/entered", NULL, NULL);
        phase = 8; break;
    default:
        if (selftest_shooting()) return true;
        selftest_done("YCODE_SELFTEST_WTENTER");
    }
    return true;
}

/* WTOWNER (AW5): one under .worktrees/ nobody registered is "external" in the Git view, whatever its place; handed to ycode
 * it can be deleted (its changes in a snapshot) and restored from the Storage page */
static bool owner_test(ui_thread *t) {
    static int phase, outside, taken, asked, gone, back;
    static int64_t project, root, id;
    static char folder[700], path[760];
    static double at;
    bool ours = false;
    int64_t row_id = 0, row_thread = 0;
    if (phase) ui_git_test_tree_is(ui_git_test_tree_row(path), &ours, &row_id, &row_thread);
    int state = 0;
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        root = model_project(project)->root;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        yb_snprintf(path, sizeof path, "/.worktrees/loose");   /* (git says its real path: the folder may be reached by a link) */
        git(folder, "worktree", "add", "-q", ".worktrees/loose", "-b", "loose");
        M.sidebar_shown = true;
        M.sidebar_view = VIEW_GIT;
        ui_load_root_changes(root);
        at = yb_now(); phase = 1; break;
    case 1:
        ui_res_refresh(ui_rkey(RK_REPOS, root));
        phase = 2; break;
    case 2:
        if (STILL_WAITING(ui_git_test_tree_row(path) < 0, at, 10)) return true;
        outside = !ours && !row_id;
        const char *real = ui_git_test_tree_path(ui_git_test_tree_row(path));
        if (real) yb_snprintf(path, sizeof path, "%s", real);
        ui_git_test_tree_hover(ui_git_test_tree_row(path));
        selftest_shot("wtowner-external");
        phase = 3; break;
    case 3:
        if (selftest_shooting()) return true;
        ui_git_test_tree_hover(-1);
        ui_git_test_tree_adopt(ui_git_test_tree_row(path));
        at = yb_now(); phase = 4; break;
    case 4: {
        if (STILL_WAITING(!ours || !row_id, at, 10)) return true;
        taken = ours && row_id > 0;
        id = row_id;
        char note[800];
        yb_snprintf(note, sizeof note, "%s/kept.txt", path);
        yb_fs_write_atomic(note, "kept\n", 5, YB_FS_FILE_SHARED, NULL);
        ui_tree_ask_delete(id, "loose", "loose");
        at = yb_now(); phase = 5; break;
    }
    case 5:
        if (yb_now() - at < 1.0) return true;
        asked = ui_tree_test_asked();
        selftest_shot("wtowner-delete");
        phase = 6; break;
    case 6:
        if (selftest_shooting()) return true;
        ui_tree_test_answer(1);
        at = yb_now(); phase = 7; break;
    case 7:
        if (STILL_WAITING(yb_fs_exists(path), at, 15)) return true;
        gone = !yb_fs_exists(path);
        ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL });
        at = yb_now(); phase = 8; break;
    case 8: {
        int64_t sid = ui_storage_test_id_state(path, &state);
        if (STILL_WAITING(sid != id || state != YC_WT_DELETED, at, 10)) { if (yb_now() - at > 2) ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL }); return true; }
        yc_msg *m = yc_msg_new(CMD_STORAGE);
        m->i1 = YC_STORE_RESTORE;
        m->ver = (uint64_t)id;
        yc_core_send(m);
        at = yb_now(); phase = 9; break;
    }
    case 9: {
        char note[800];
        yb_snprintf(note, sizeof note, "%s/kept.txt", path);
        if (STILL_WAITING(!yb_fs_exists(note), at, 15)) return true;
        back = yb_fs_exists(note);
        fprintf(stderr, "selftest: wtowner outside=%d taken=%d asked=%d gone=%d back=%d\n", outside, taken, asked, gone, back);
        git(folder, "worktree", "remove", "--force", ".worktrees/loose", NULL, NULL);
        phase = 10; break;
    }
    default: selftest_done("YCODE_SELFTEST_WTOWNER");
    }
    return true;
}

bool selftest_trees(void) {
    ui_thread *t = model_thread(M.selected);
    if (getenv("YCODE_SELFTEST_WTFOUND")) return found_test(t);
    if (getenv("YCODE_SELFTEST_WTENTER")) return enter_test(t);
    if (getenv("YCODE_SELFTEST_WTOWNER")) return owner_test(t);
    return false;
}
