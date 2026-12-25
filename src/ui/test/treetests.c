/* The self tests of plan 25's worktrees (docs/design/worktree/agent-made.md; tests/run.sh runs each): the worktrees agents
 * make, found and said whose; where an agent works; one the person hands to ycode. One a variable YCODE_SELFTEST_<NAME>;
 * owntests.c's selftest_own calls them. Mock agents only: the mock Claude runs the git commands it is told ("ycode ops"). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "ui/term/term.h"
#include "client/owntool.h"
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
 * nobody works is nobody's, a turn that begins after it does not get it, nor are more than one look takes (FOUND_MAX) looked
 * at for ever. Its card: changes in the diff tab, a terminal in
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
        {
            char *argv[] = { "sh", "-c", "for i in $(seq 1 34); do git worktree add -q .worktrees/many-$i -b many-$i || exit 1; done", NULL };
            unowned = yb_run(folder, argv, NULL, NULL, 0) == 0 && unowned;
        }
        start(project, "ycode ops: wtfound-c.json [{\"run\":\"echo nothing\"},{\"sleep\":1}]");
        at = yb_now(); phase = 10; break;
    case 10: {
        th[2] = newest_titled("wtfound-c");
        ui_thread *c = th[2] ? model_thread(th[2]) : NULL;
        if (STILL_WAITING(!c || c->turns < 1 || ui_thread_busy(c) || !wb || wb->state != YC_WT_DELETED, at, 20)) return true;
        unowned = unowned && c && !c->ntrees && !anywhere("by-hand") && !anywhere("many-34");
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
        unowned = unowned && looks < 60;   /* (a look a turn's start, its end, and a command: tens, not one after another) */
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
            char *argv[] = { "sh", "-c", "for i in $(seq 1 34); do git worktree remove --force .worktrees/many-$i; git branch -qD many-$i; done; git worktree list --porcelain | sed -n 's/^worktree \\(.*ycwt\\.[A-Za-z0-9]*\\)\\/tmpwt$/\\1/p' | while read -r d; do git worktree remove --force \"$d/tmpwt\"; rmdir \"$d\"; done", NULL };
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

/* ---- the ones made with ycode's tool (AW1, AW6) ---- */

static const char *answer(const ui_thread *t, int tool, int nth) {   /* what its nth call of the tool (YC_OWN_*) was told */
    for (int i = 0; t && i < t->nitems; i++)
        if (t->items[i].kind == IT_TOOL && t->items[i].own == tool && t->items[i].loaded && !nth--) return t->items[i].output ? t->items[i].output : "";
    return "";
}

static int allow(ui_thread *w, int *answered) {   /* the question it asks, agreed to once; the questions so far */
    if (!w || !w->ask_seq || !w->ask_options || w->ask_seq == answered[0]) return answered[1];
    yc_msg *m = yc_msg_new(CMD_PERMISSION);
    m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options);
    yc_core_send(m);
    answered[0] = w->ask_seq;
    return ++answered[1];
}

static bool in_file(const char *folder, const char *name, const char *text) {   /* (by git: a window opens no file of a project) */
    char *argv[] = { "git", "grep", "-q", "--no-index", "-F", "-e", (char *)text, "--", (char *)name, NULL };
    return yb_run(folder, argv, NULL, NULL, 0) == 0;
}

static void write_in(const char *folder, const char *name, const char *text) {
    char *p = yb_printf("%s/%s", folder, name);
    yb_fs_write_atomic(p, text, strlen(text), YB_FS_FILE_SHARED, NULL);
    free(p);
}

static int branches(const char *folder, const char *like) {   /* how many there are */
    char *argv[] = { "git", "for-each-ref", "--format=x", (char *)like, NULL }, *out = NULL;
    int n = 0;
    yb_run(folder, argv, NULL, &out, 1u << 16);
    for (const char *p = out; p && *p; p++) n += *p == 'x';
    free(out);
    return n;
}

static const ui_tree *tool_made(const ui_thread *t, int nth) {
    for (int i = 0; t && i < t->ntrees; i++) if (t->trees[i].how == YC_TREE_TOOL && !nth--) return &t->trees[i];
    return NULL;
}

/* WTTOOL (AW1; YCODE_WT_SLOW: its card seen while it is made): the agent asks for one, the changes not committed taken along;
 * agreed to, the answer comes when it is there: attached, ycode's, on a branch of its name; the conversation's own folder is
 * what it was. Going into it asks nothing: ycode answers, and says so. Another conversation sent to work in it; a folder that
 * is none of its own refused. The same name again: another branch. The project's setup: not run before the person agreed to it
 * in a new conversation's dialog, run after: in the ones made so, and in a conversation's that start_thread makes */
#define TOOL_OPS "ycode ops: wttool.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"Markdown preview!\",\"carry\":true},\"ask\":true}," \
    "{\"enter\":\"$tree\",\"ask\":true},{\"run\":\"echo more >> notes.txt && git add -A && git commit -qm 'notes there'\"},{\"exit\":true}," \
    "{\"tool\":\"list_threads\",\"args\":{}},{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: wttool kid\",\"agent\":\"mock-claude\",\"worktree\":\"$tree\",\"notify\":false}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nowhere\",\"agent\":\"mock-claude\",\"worktree\":\"/nowhere\",\"notify\":false}}," \
    "{\"tool\":\"create_worktree\",\"args\":{\"name\":\"markdown preview\"}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: wttool bare\",\"agent\":\"mock-claude\",\"notify\":false}}]"
static bool tool_test(ui_thread *t) {
    static int phase, asks[2], making, made, card, carried, own, entered, listed, sent, refused, again, waits, ran;
    static int64_t th, kid, agreed, project, alone[2];
    static char folder[700];
    static double at;
    static bool panel;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    const ui_tree *one = tool_made(w, 0), *two = tool_made(w, 1);
    int c = 0, g = 0;
    allow(w, asks);
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        panel = M.diff_open; M.diff_open = false;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        { char *dir = yb_printf("%s/.ycode", folder); yb_fs_mkdirs(dir, YB_FS_SHARED, NULL); free(dir); }
        write_in(folder, ".ycode/run.json", "{\"worktree\":{\"setup\":\"echo set > set-up.txt\"}}");
        write_in(folder, "README.md", "# demo\ncarried along\n");
        start(project, TOOL_OPS);
        at = yb_now(); phase = 1; break;
    case 1:
        th = newest_titled("wttool.json");
        if (STILL_WAITING(!th, at, 10)) return true;
        ui_select_thread(th);
        at = yb_now(); phase = 2; break;
    case 2:   /* being made: its card says so */
        ui_tree_test_cards(&c, &g);
        if (STILL_WAITING(!one || one->state != YC_WT_PREPARING || !c, at, 15)) return true;
        making = one && one->state == YC_WT_PREPARING && one->managed && c > 0 && !*answer(w, YC_OWN_WORKTREE, 0);
        selftest_shot("wttool-making");
        phase = 3; break;
    case 3:
        if (selftest_shooting() || STILL_WAITING(!one || one->state != YC_WT_READY || !*answer(w, YC_OWN_WORKTREE, 0), at, 40)) return true;
        char branch[80], tail[64];
        yb_snprintf(branch, sizeof branch, "ycode/markdown-preview-%lld", (long long)th);
        yb_snprintf(tail, sizeof tail, "t%lld-%lld", (long long)th, one ? (long long)one->id : 0);
        const char *said = answer(w, YC_OWN_WORKTREE, 0);
        made = one && one->managed && !strcmp(one->branch, branch) && !strcmp(yb_basename(one->path), tail) && strstr(said, one->path) && strstr(said, "EnterWorktree") &&
               strstr(said, "has not agreed to it yet");
        carried = one && in_file(one->path, "README.md", "carried along") && in_file(folder, "README.md", "carried along") && strstr(said, "uncommitted changes") != NULL;
        own = w && !w->worktree && w->root == model_project(project)->root;
        if (!made || !carried) fprintf(stderr, "selftest: wttool said \"%s\" branch=%s path=%s\n", said, one ? one->branch : "-", one ? one->path : "-");
        at = yb_now(); phase = 4; break;
    case 4: {
        if (STILL_WAITING(!w || ui_thread_busy(w) || !two || two->state != YC_WT_READY, at, 60)) return true;
        const ui_item *q = NULL;
        for (int i = 0; w && i < w->nitems; i++) if (w->items[i].kind == IT_PERMISSION && w->items[i].loaded && w->items[i].output && strstr(w->items[i].output, "core-tree-enter-approved")) q = &w->items[i];
        entered = q && asks[1] == 1 && one && in_file(one->path, "notes.txt", "more") && !in_file(folder, "notes.txt", "more");
        listed = one && strstr(answer(w, YC_OWN_THREADS, 0), one->path) != NULL && strstr(answer(w, YC_OWN_THREADS, 0), "made with create_worktree") != NULL;
        kid = newest_titled("child: wttool kid");
        ui_thread *k = kid ? model_thread(kid) : NULL;
        sent = k && one && k->worktree && !strcmp(k->worktree, one->path) && k->root == one->root;
        refused = strstr(answer(w, YC_OWN_START, 1), "the folder of a worktree this conversation has") && !newest_titled("child: nowhere");
        yb_snprintf(branch, sizeof branch, "ycode/markdown-preview-%lld-2", (long long)th);
        again = two && !strcmp(two->branch, branch) && !in_file(two->path, "README.md", "carried along");
        alone[0] = newest_titled("child: wttool bare");
        ui_thread *bare = alone[0] ? model_thread(alone[0]) : NULL;
        waits = two && strstr(answer(w, YC_OWN_WORKTREE, 1), "has not agreed to it yet") && !in_file(two->path, "set-up.txt", "set") &&
                bare && bare->worktree && !in_file(bare->worktree, "set-up.txt", "set") && strstr(answer(w, YC_OWN_START, 2), "has not agreed to it yet");
        if (!entered || !again) fprintf(stderr, "selftest: wttool q=%d asks=%d second=%s\n", q != NULL, asks[1], two ? two->branch : "-");
        for (int i = 0; w && i < w->nitems; i++) if (w->items[i].kind == IT_TOOL && w->items[i].own == YC_OWN_WORKTREE) { ui_chat_reveal(w, w->items[i].seq); break; }
        at = yb_now(); phase = 5; break;
    }
    case 5:
        ui_tree_test_cards(&c, &g);
        if (STILL_WAITING(!c || yb_now() - at < 1.2, at, 8)) return true;
        card = c > 0;
        selftest_shot("wttool");
        phase = 6; break;
    case 6: {   /* the person agrees to the setup, in a new conversation's dialog: what the core keeps of it */
        if (selftest_shooting()) return true;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = project; m->i1 = 1;
        m->s1 = yb_strdup("mock-claude"); m->s2 = yb_strdup("child: wttool agreed");
        m->blob = yb_strdup("{\"base\":\"head\",\"setup\":\"echo set > set-up.txt\",\"wait\":true}");
        m->nblob = strlen(m->blob);
        yc_core_send(m);
        at = yb_now(); phase = 7; break;
    }
    case 7:
        agreed = newest_titled("child: wttool agreed");
        ui_thread *x = agreed ? model_thread(agreed) : NULL;
        if (STILL_WAITING(!x || x->turns < 1 || ui_thread_busy(x), at, 30)) return true;
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: wttool2.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"with setup\"}},"
               "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: wttool set up\",\"agent\":\"mock-claude\",\"notify\":false}}]", NULL, 0, 0);
        at = yb_now(); phase = 8; break;
    case 8: {
        const ui_tree *three = tool_made(w, 2);
        if (STILL_WAITING(!w || w->turns < 2 || ui_thread_busy(w) || !three || three->state != YC_WT_READY || !*answer(w, YC_OWN_WORKTREE, 2), at, 40)) return true;
        alone[1] = newest_titled("child: wttool set up");
        ui_thread *set = alone[1] ? model_thread(alone[1]) : NULL;
        ran = three && in_file(three->path, "set-up.txt", "set") && strstr(answer(w, YC_OWN_WORKTREE, 2), "setup ran in it") != NULL &&
              set && set->worktree && in_file(set->worktree, "set-up.txt", "set") && !strstr(answer(w, YC_OWN_START, 3), "setup");
        if (!ran) fprintf(stderr, "selftest: wttool setup \"%s\" start \"%s\"\n", answer(w, YC_OWN_WORKTREE, 2), answer(w, YC_OWN_START, 3));
        phase = 9; break;
    }
    default:
        fprintf(stderr, "selftest: wttool making=%d made=%d card=%d carried=%d own=%d entered=%d listed=%d sent=%d refused=%d again=%d waits=%d ran=%d\n", making, made, card, carried, own,
                entered, listed, sent, refused, again, waits, ran);
        ui_cmd(CMD_DELETE_THREAD, 0, kid, NULL, NULL, 0, 0);
        for (int i = 0; i < 2; i++) ui_cmd(CMD_DELETE_THREAD, 0, alone[i], NULL, NULL, 2, 0);
        ui_cmd(CMD_DELETE_THREAD, 0, agreed, NULL, NULL, 2, 0);
        ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        git(folder, "checkout", "-q", "--", "README.md", NULL, NULL);
        { char *p = yb_printf("%s/.ycode/run.json", folder); yb_fs_remove(p, NULL); free(p); }
        M.diff_open = panel;
        selftest_done("YCODE_SELFTEST_WTTOOL");
    }
    return true;
}

/* WTTOOL=cancel (YCODE_WT_SLOW long): not made after all, by its card's link, then by the turn stopped: no folder, no branch,
 * no card left, the agent told in the first. "gone": the core started anew while it made one (tests/run.sh kills it): rolled back */
static bool tool_cancel_test(ui_thread *t) {
    static int phase, asks[2], linked, stopped;
    static int64_t th, project;
    static char folder[700];
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    const ui_tree *one = tool_made(w, 0);
    char like[80];
    yb_snprintf(like, sizeof like, "refs/heads/ycode/never-%lld*", (long long)th);
    allow(w, asks);
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        start(project, "ycode ops: wtnever.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"never\"}},{\"sleep\":1}]");
        at = yb_now(); phase = 1; break;
    case 1:
        th = newest_titled("wtnever.json");
        if (STILL_WAITING(!th, at, 10)) return true;
        ui_select_thread(th);
        at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!one || one->state != YC_WT_PREPARING || yb_now() - at < 1.0, at, 15)) return true;
        if (one) ui_tree_test_click(one->id, 5);
        at = yb_now(); phase = 3; break;
    case 3:
        if (STILL_WAITING(!w || ui_thread_busy(w) || w->turns < 1 || one, at, 15)) return true;
        linked = !one && strstr(answer(w, YC_OWN_WORKTREE, 0), "it was cancelled") && !branches(folder, like);
        if (!linked) fprintf(stderr, "selftest: wtnever said \"%s\" one=%d branches=%d\n", answer(w, YC_OWN_WORKTREE, 0), one != NULL, branches(folder, like));
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: wtnever2.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"never\"}},{\"sleep\":1}]", NULL, 0, 0);
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(!one || one->state != YC_WT_PREPARING || yb_now() - at < 1.0, at, 15)) return true;
        ui_cmd(CMD_CANCEL, 0, th, NULL, NULL, 0, 0);
        at = yb_now(); phase = 5; break;
    case 5:
        if (STILL_WAITING(!w || ui_thread_busy(w) || one || branches(folder, like), at, 15)) return true;
        stopped = !one && !branches(folder, like);
        fprintf(stderr, "selftest: wtnever linked=%d stopped=%d\n", linked, stopped);
        phase = 6; break;
    default:
        drop(&th, 1);
        selftest_done("YCODE_SELFTEST_WTTOOL");
    }
    return true;
}

/* WTTOOL=left (YCODE_WT_SLOW long): the window goes while one is made, its core with it; =after: the next core rolled it back */
static bool tool_left_test(ui_thread *t) {
    static int phase, asks[2];
    static int64_t th;
    static double at;
    bool after = !strcmp(getenv("YCODE_SELFTEST_WTTOOL"), "after");
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    const ui_tree *one = tool_made(w, 0);
    allow(w, asks);
    if (phase == 0) {
        if (!t) return true;
        if (!after) start(t->project, "ycode ops: wtleft.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"left\"}},{\"sleep\":1}]");
        at = yb_now(); phase = 1;
    } else if (phase == 1) {
        th = newest_titled("wtleft.json");
        if (STILL_WAITING(!th, at, 10)) return true;
        ui_select_thread(th);
        at = yb_now(); phase = 2;
    } else if (phase == 2) {
        if (after ? yb_now() - at < 1.5 : STILL_WAITING(!one || one->state != YC_WT_PREPARING || yb_now() - at < 1.5, at, 15)) return true;
        const char *folder = model_project(w->project)->path;
        char like[80];
        yb_snprintf(like, sizeof like, "refs/heads/ycode/left-%lld*", (long long)th);
        if (after) { fprintf(stderr, "selftest: wtleft rolled=%d\n", !one && !branches(folder, like) && !ui_thread_busy(w)); drop(&th, 1); }
        else fprintf(stderr, "selftest: wtleft making=%d\n", one && one->state == YC_WT_PREPARING);
        phase = 3;
    } else selftest_done("YCODE_SELFTEST_WTTOOL");
    return true;
}

/* WTTOOLFAIL: what cannot be made says why, and leaves nothing: no such start, a folder that is no repository, a mode that
 * only reads, the ninth of one conversation (the eight listed) */
static bool tool_fail_test(ui_thread *t) {
    static int phase, start_no, bare, reads, many, left;
    static int64_t th[4], project, plain;
    static char folder[700], other[760];
    static double at;
    int n = 0;
    ui_thread *w[4];
    for (int i = 0; i < 4; i++) w[i] = th[i] > 0 ? model_thread(th[i]) : NULL;
    switch (phase) {
    case 0: {
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        yb_snprintf(other, sizeof other, "%s/../no-repo", folder);
        yb_fs_mkdirs(other, YB_FS_SHARED, NULL);
        yc_msg *m = yc_msg_new(CMD_ADD_PROJECT); m->s1 = yb_strdup(other); yc_core_send(m);
        start(project, "ycode ops: wtfail-a.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"no start\",\"base\":\"no-such-branch\"}}]");
        yc_msg *p = yc_msg_new(CMD_NEW_THREAD);
        p->project = project; p->s1 = yb_strdup("mock-claude"); p->s4 = yb_strdup("{\"mode\":\"plan\"}");
        p->s2 = yb_strdup("ycode ops: wtfail-b.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"only reads\"}}]");
        yc_core_send(p);
        char *text = yb_strdup("ycode ops: wtfail-c.json [");
        for (int i = 0; i < 9; i++) { char *more = yb_printf("%s%s{\"tool\":\"create_worktree\",\"args\":{\"name\":\"many\"}}", text, i ? "," : ""); free(text); text = more; }
        char *all = yb_printf("%s]", text);
        start(project, all);
        free(text); free(all);
        at = yb_now(); phase = 1; break;
    }
    case 1:
        for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && !strcmp(yb_basename(M.projects[i].path), "no-repo")) plain = M.projects[i].id;
        if (STILL_WAITING(!plain, at, 10)) return true;
        start(plain, "ycode ops: wtfail-d.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"no repository\"}}]");
        at = yb_now(); phase = 2; break;
    case 2: {
        static const char *const names[] = { "wtfail-a", "wtfail-b", "wtfail-c", "wtfail-d" };
        for (int i = 0; i < 4; i++) if (!th[i]) th[i] = newest_titled(names[i]);
        if (STILL_WAITING(!th[0] || !th[1] || !th[2] || !th[3], at, 15)) return true;
        at = yb_now(); phase = 3; break;
    }
    case 3: case 4: case 5: case 6: {   /* each shown in turn: its answers come with its items */
        int i = phase - 3;
        if (M.selected != th[i]) ui_select_thread(th[i]);
        const char *last = answer(w[i], YC_OWN_WORKTREE, i == 2 ? 8 : 0);
        if (STILL_WAITING(!w[i] || (i != 1 && ((i != 3 && w[i]->turns < 1) || ui_thread_busy(w[i]))) || !*last, at, 30)) return true;   /* (the mock's plan mode asks for its plan after; turns are counted by their checkpoints, none without git) */
        for (const char *p = last; (p = strstr(p, "(branch ycode/many-")) != NULL; p++) n++;
        if (i == 0)   /* (its row says the reason once) */
            for (int k = 0; k < w[i]->nitems; k++) {
                const ui_item *it = &w[i]->items[k];
                if (it->kind == IT_TOOL && it->own == YC_OWN_WORKTREE)
                    start_no = strstr(last, "no branch or commit named no-such-branch") && !w[i]->ntrees && !strncmp(ui_chat_test_phrase(it), "Could not make the worktree: there is no", 40);
            }
        if (i == 1) reads = strstr(last, "only reads now") && !w[i]->ntrees;
        if (i == 2) many = n == 8 && w[i]->ntrees == 8;
        if (i == 3) bare = strstr(last, "not a git repository") && !w[i]->ntrees;
        if (yb_now() - at > 20 || !(i == 0 ? start_no : i == 1 ? reads : i == 2 ? many : bare)) fprintf(stderr, "selftest: wtfail %d n=%d trees=%d turns=%d busy=%d \"%s\"\n", i, n, w[i] ? w[i]->ntrees : -1, w[i] ? w[i]->turns : -1, w[i] ? ui_thread_busy(w[i]) : -1, last);
        at = yb_now();
        if (i == 0) selftest_shot("wttool-fail");
        phase = 10 + i; break;
    }
    case 10: case 11: case 12: case 13: if (!selftest_shooting()) phase -= 6; break;
    default: {
        left = !branches(folder, "refs/heads/ycode/no-start*") && !branches(folder, "refs/heads/ycode/only-reads*") && branches(folder, "refs/heads/ycode/many-*") == 8;
        fprintf(stderr, "selftest: wtfail start=%d bare=%d reads=%d many=%d left=%d\n", start_no, bare, reads, many, left);
        yb_buf ids = { 0 };
        for (int i = 0; w[2] && i < w[2]->ntrees; i++) { char one[32]; yb_snprintf(one, sizeof one, "%s%lld!", i ? " " : "", (long long)w[2]->trees[i].id); yb_buf_puts(&ids, one); }
        yb_buf_append(&ids, "", 1);
        ui_cmd(CMD_DELETE_THREAD, 0, th[2], ids.p, NULL, 0, 0);
        yb_buf_free(&ids);
        th[2] = 0;
        drop(th, 4);
        selftest_done("YCODE_SELFTEST_WTTOOLFAIL");
    }
    }
    return true;
}

/* WTKIDS (AW6): a conversation deleted: the dialog names the worktrees its agent made, each with what it takes; one another
 * conversation works in and one only found are said to stay. Agreed: the first gone, its changes in a snapshot; the others there */
static bool kids_test(ui_thread *t) {
    static int phase, asked, gone, shared, found;
    static int64_t th, kid, project;
    static char folder[700], path[3][700];
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    const ui_tree *one = tool_made(w, 0), *two = tool_made(w, 1), *by_git = named(w, "kept-found");
    switch (phase) {
    case 0:
        if (!t) return true;
        project = t->project;
        yb_snprintf(folder, sizeof folder, "%s", model_project(project)->path);
        start(project, "ycode ops: wtkids.json [{\"tool\":\"create_worktree\",\"args\":{\"name\":\"goes too\"}},{\"run\":\"cd $tree && echo x > left-there.txt && echo y >> README.md && git commit -qam 'its own'\"},"
                       "{\"tool\":\"create_worktree\",\"args\":{\"name\":\"shared with a child\"}},{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: wtkids kid\",\"agent\":\"mock-claude\",\"worktree\":\"$tree\",\"notify\":false}},"
                       "{\"run\":\"git worktree add -q .worktrees/kept-found -b kept-found\"},{\"sleep\":1}]");
        at = yb_now(); phase = 1; break;
    case 1:
        th = newest_titled("wtkids.json");
        if (STILL_WAITING(!th, at, 10)) return true;
        ui_select_thread(th);
        at = yb_now(); phase = 2; break;
    case 2:
        kid = newest_titled("child: wtkids kid");
        if (STILL_WAITING(!w || ui_thread_busy(w) || w->turns < 1 || !one || !two || !by_git || !kid || ui_thread_busy(model_thread(kid)), at, 40)) return true;
        yb_snprintf(path[0], sizeof path[0], "%s", one ? one->path : "");
        yb_snprintf(path[1], sizeof path[1], "%s", two ? two->path : "");
        yb_snprintf(path[2], sizeof path[2], "%s", by_git ? by_git->path : "");
        if (w) ui_delete_thread(w);
        at = yb_now(); phase = 3; break;
    case 3:
        if (yb_now() - at < 1.5) return true;
        asked = ui_delete_test_open();
        selftest_shot("wtkids");
        phase = 4; break;
    case 4:
        if (selftest_shooting()) return true;
        ui_delete_test_answer(true);
        at = yb_now(); phase = 5; break;
    case 5:
        if (STILL_WAITING(w || yb_fs_exists(path[0]), at, 20)) return true;
        gone = !w && *path[0] && !yb_fs_exists(path[0]) && branches(folder, "refs/heads/ycode/goes-too*") == 1;   /* (its own commit: the branch stays) */
        shared = *path[1] && yb_fs_exists(path[1]);
        found = *path[2] && yb_fs_exists(path[2]);
        ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL });
        at = yb_now(); phase = 6; break;
    case 6: {
        int state = 0;
        int64_t sid = ui_storage_test_id_state(path[0], &state);
        if (STILL_WAITING(!sid || state != YC_WT_DELETED, at, 10)) { if (yb_now() - at > 2) ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL }); return true; }
        fprintf(stderr, "selftest: wtkids asked=%d gone=%d kept=%d shared=%d found=%d\n", asked, gone, state == YC_WT_DELETED, shared, found);
        drop(&kid, 1);
        git(folder, "worktree", "remove", "--force", ".worktrees/kept-found", NULL, NULL);
        git(folder, "branch", "-D", "kept-found", NULL, NULL, NULL);
        phase = 7; break;
    }
    default: selftest_done("YCODE_SELFTEST_WTKIDS");
    }
    return true;
}

/* WTREAL (by hand: a turn of a real agent, YCODE_AGENT, at its cheapest): asked for a worktree in the person's words, does it
 * take ycode's tool, work there and commit; what its row, its card and the composer say. =named: told which tool */
static bool tree_real_test(ui_thread *t) {
    static int phase, asks[2];
    static int64_t th, before;
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    allow(w, asks);
    switch (phase) {
    case 0: {
        if (!t) return true;
        M.diff_open = false;
        for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id > before) before = M.threads[i]->id;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = t->project;
        m->s1 = yb_strdup(getenv("YCODE_AGENT"));
        m->s2 = yb_printf("Work in a separate git worktree, not in this folder: make one named \"hello file\"%s, add a file hello.txt with the word hello in it, and commit it there. Then reply only: done.",
                          !strcmp(getenv("YCODE_SELFTEST_WTREAL"), "named") ? " with the create_worktree tool of the MCP server ycode and work in it the way its answer says" : "");
        m->s4 = selftest_real_options();
        yc_core_send(m);
        at = yb_now(); phase = 1; break;
    }
    case 1:
        for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id > before) th = M.threads[i]->id;
        if (STILL_WAITING(!th, at, 15)) return true;
        ui_select_thread(th);
        at = yb_now(); phase = 2; break;
    case 2: {
        if (STILL_WAITING(!w || ui_thread_busy(w) || w->turns < 1, at, 180)) return true;
        const ui_tree *one = tool_made(w, 0);
        for (int i = 0; w && i < w->nitems; i++)
            if (w->items[i].kind == IT_TOOL || w->items[i].kind == IT_PERMISSION)
                fprintf(stderr, "selftest: wtreal row kind=%d [%.110s] own=%d says [%.110s] out=[%.90s]\n", w->items[i].kind, w->items[i].title ? w->items[i].title : "", w->items[i].own,
                        w->items[i].kind == IT_TOOL ? ui_chat_test_phrase(&w->items[i]) : "", w->items[i].output ? w->items[i].output : "");
        fprintf(stderr, "selftest: wtreal tool=%d trees=%d committed=%d asks=%d at=%s\n", one != NULL, w ? w->ntrees : -1, one && in_file(one->path, "hello.txt", "hello") &&
                git(one->path, "ls-files", "--error-unmatch", "hello.txt", NULL, NULL, NULL), asks[1], ui_composer_test_at());
        at = yb_now(); phase = 3; break;
    }
    case 3:
        if (yb_now() - at < 1.2) return true;
        selftest_shot("wtreal");
        phase = 4; break;
    default: {
        if (selftest_shooting()) return true;
        yb_buf ids = { 0 };
        for (int i = 0; w && i < w->ntrees; i++) { char one[32]; yb_snprintf(one, sizeof one, "%s%lld!", i ? " " : "", (long long)w->trees[i].id); yb_buf_puts(&ids, one); }
        yb_buf_append(&ids, "", 1);
        ui_cmd(CMD_DELETE_THREAD, 0, th, ids.p, NULL, 0, 0);
        yb_buf_free(&ids);
        selftest_done("YCODE_SELFTEST_WTREAL");
    }
    }
    return true;
}

bool selftest_trees(void) {
    ui_thread *t = model_thread(M.selected);
    const char *tool = getenv("YCODE_SELFTEST_WTTOOL");
    if (tool) return !strcmp(tool, "cancel") ? tool_cancel_test(t) : !strcmp(tool, "left") || !strcmp(tool, "after") ? tool_left_test(t) : tool_test(t);
    if (getenv("YCODE_SELFTEST_WTTOOLFAIL")) return tool_fail_test(t);
    if (getenv("YCODE_SELFTEST_WTKIDS")) return kids_test(t);
    if (getenv("YCODE_SELFTEST_WTREAL")) return tree_real_test(t);
    if (getenv("YCODE_SELFTEST_WTFOUND")) return found_test(t);
    if (getenv("YCODE_SELFTEST_WTENTER")) return enter_test(t);
    if (getenv("YCODE_SELFTEST_WTOWNER")) return owner_test(t);
    return false;
}
