/* treetool.h */
#include "core/mcp/treetool.h"
#include "core/group/group.h"
#include "core/store.h"
#include <stdlib.h>
#include <string.h>

#define BASE_MAX 250          /* base's bytes: a ref's name is no longer; past it refused */
#define SETUP_SAID 1500       /* the end of a failed setup's output an answer has */

static const char TOOL[] =
    ",{\"name\":\"create_worktree\",\"description\":\"Make another git worktree of this project for yourself: a second copy of the code on a "
    "new branch, for work that must stay apart from this folder. Use it instead of `git worktree add`: the person sees it in ycode with "
    "what changed in it, the ignored files a checkout lacks are copied (.worktreeinclude), and the project's setup runs. It returns when "
    "the worktree is ready, with its folder, its branch and how to work there. This conversation keeps its own folder.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"name\":{\"type\":\"string\",\"description\":\"A few English words for its branch: markdown preview.\"},"
    "\"base\":{\"type\":\"string\",\"description\":\"The branch or commit it starts from; default: the HEAD of the folder you work in.\"},"
    "\"carry\":{\"type\":\"boolean\",\"description\":\"Take that folder's uncommitted changes along; they stay in the folder too (default false).\"}}}}";

const char *yc_treetool_list(void) { return TOOL; }

static bool bots_own(const yc_thread *t) { return !t->worktree && (yc_bot_of_project(t->project) || yc_group_is(t->project)); }   /* (a project group's: its code is in its members) */

bool yc_treetool_offered(const yc_thread *t) { return t && !t->bot_low && !bots_own(t); }

/* its conversations made so, still there: "\nid \t branch \t folder" a line in *list */
static int made(const yc_thread *t, yb_buf *list) {
    yc_tree *w[YC_TREES_MAX];
    int n = 0;
    for (int i = 0, k = yc_trees_of(t, w, YC_TREES_MAX); i < k; i++) {
        if (yc_tree_how(w[i], t->id) != YC_TREE_TOOL || w[i]->state == YC_WT_DELETED || w[i]->state == YC_WT_DELETING) continue;
        char *line = yb_printf("\n%s (branch %s)", w[i]->path, w[i]->branch ? w[i]->branch : "");
        yb_buf_puts(list, line);
        free(line);
        n++;
    }
    return n;
}

int64_t yc_treetool_start(yc_thread *t, yyjson_val *args, char **no) {
    const char *name = yyjson_get_str(yyjson_obj_get(args, "name")), *base = yyjson_get_str(yyjson_obj_get(args, "base"));
    *no = NULL;
    if (t->bot_low) { *no = yb_strdup("Others speak in this conversation, so it may not make worktrees."); return 0; }
    if (bots_own(t)) { *no = yb_strdup("This folder is a bot's or a project group's own, not a project's: send the work out with start_thread, it runs in a worktree there."); return 0; }
    if (yc_thread_mode_rank(t) == 0) {
        *no = yb_strdup("This conversation only reads now (its permission mode): a worktree can be made once the person lets you change files.");
        return 0;
    }
    if (base && strlen(base) > BASE_MAX) { *no = yb_strdup("base is too long to be a branch or a commit."); return 0; }
    yb_buf list = { 0 };
    if (made(t, &list) >= YC_TREES_MADE_MAX) {
        yb_buf_append(&list, "", 1);
        *no = yb_printf("This conversation has %d worktrees made this way already, as many as it may. Go on in one of them, or ask the person to delete one "
                        "in ycode:%s", YC_TREES_MADE_MAX, list.p);
        yb_buf_free(&list);
        return 0;
    }
    yb_buf_free(&list);
    const char *title = t->title && t->title[0] != '\x01' ? t->title : NULL;   /* (not named yet) */
    int64_t id = yc_tree_make(t, name && *name ? name : title, base, yyjson_is_true(yyjson_obj_get(args, "carry")));
    if (!id) *no = yb_strdup("This conversation has as many worktrees as ycode keeps for one: ask the person to delete some in ycode.");
    return id;
}

/* ---- the core's messages, for an agent ---- */

char *yc_treetool_said(const char *err) {
    static const struct { const char *id, *text; } words[] = {
        { "core-not-git", "this project is not a git repository." },
        { "core-worktree-no-commit", "the repository has no commit yet, and a worktree starts from one." },
        { "core-worktree-no-branch", "there is no branch or commit named %a here." },
        { "core-worktree-no-remote", "the remote's default branch could not be found." },
        { "core-worktree-cancelled", "it was cancelled, or took too long. Nothing of it was left." },
        { "core-worktree-carry-failed", "the uncommitted changes could not be brought into it: %a" },
        { "core-git-op-failed", "git %a failed: %b" },
        { "core-git-step-failed", "git %a failed." },
        { "core-git-failed", "git could not be run, or failed (%a)." },
        { "core-git-timeout", "git took too long." },
        { "core-git-too-large", "the uncommitted changes are too large to be taken along." },
        { "core-worktree-interrupted", "ycode ended while the worktree was being made. Nothing of it was left." },
        { "core-work-no-project", "its project is not in ycode any more." },   /* (plan 30: why an item of a list is held up) */
        { "core-work-no-agent", "the agent or role that was to do it is not there any more: give it to another (change with who), or leave who out." },
        { "core-work-lost", "the conversation that did it was deleted." },
        { "core-work-no-folder", "its worktree's folder is gone." },
        { "core-land-branch", "the project's folder is at the branch %a now, and it was begun from %b." },   /* (land.c: why it is not merged) */
        { "core-land-detached", "the project's folder is at no branch." },
        { "core-land-half", "a merge, a rebase or the like is under way in the project's folder." },
        { "core-land-half-tree", "a merge, a rebase or the like is under way in its worktree." },
        { "core-land-dirty", "the person has files in the project's folder that are not committed, and it changes them too (%a): %b" },
        { "core-land-no-tree", "its worktree's folder is gone, and the main branch has moved since." },
        { "core-land-moving", "the main branch moves on each time before it is merged." },
        { "core-land-failed", "git said: %a" },
        { "core-land-sub", "its submodule %a is at the commit %b, and that is not to be had: it is not in its worktree, not in the project's folder, and the submodule's address does not give it. Nothing was merged. Have the submodule checked out at that commit in its worktree, or pushed to its address; then it can be merged." },
        { "core-land-sub-unnamed", "%a is a git repository of its own that .gitmodules does not name, so it cannot be set up in the project's folder. Nothing was merged. In its worktree it is to be added with git submodule add, or taken out of the commit." },
        { "core-land-anew", "it passed and is to be merged, but the main branch has moved since and the conversation that did it is gone. Merge the main branch into this one, settle what conflicts, and see that it still holds." },
        { "core-work-stopped", "you stopped it." },
        { "core-work-cut", "ycode ended while it was being done, and it did not go on by itself." },
        { "core-work-failed", "it ended with an error and did not say which." },
    };
    if (!err || !*err) return yb_strdup("no reason was given.");
    while (*err && *err != '\x01' && strchr(err, '\x01') && (unsigned char)*err < 0x20) err++;   /* (YC_ERR_TRANSIENT's mark) */
    if (*err != '\x01') return yb_strdup(err);
    const char *id = err + 1, *a = strchr(id, '\x1f'), *b = a ? strchr(a + 1, '\x1f') : NULL;
    size_t nid = a ? (size_t)(a - id) : strlen(id), na = a ? (b ? (size_t)(b - a - 1) : strlen(a + 1)) : 0;
    yb_buf out = { 0 };
    for (size_t i = 0; i < sizeof words / sizeof words[0] && !out.len; i++) {
        if (strlen(words[i].id) != nid || memcmp(words[i].id, id, nid)) continue;
        for (const char *p = words[i].text; *p; p++) {
            if (*p == '%' && p[1] == 'a') { if (a) yb_buf_append(&out, a + 1, na); p++; }
            else if (*p == '%' && p[1] == 'b') { if (b) yb_buf_puts(&out, b + 1); p++; }
            else yb_buf_append(&out, p, 1);
        }
    }
    if (!out.len) {   /* one with no words here: its name says something, its variables more */
        yb_buf_append(&out, id, nid);
        if (a) { yb_buf_puts(&out, ": "); yb_buf_append(&out, a + 1, na); }
        if (b) { yb_buf_puts(&out, ", "); yb_buf_puts(&out, b + 1); }
    }
    yb_buf_append(&out, "", 1);
    return yb_buf_take(&out);
}

/* ---- made ---- */

static void put(yb_buf *b, char *line) { yb_buf_puts(b, line); free(line); }

/* how this agent works there from now on */
static void go_on(yb_buf *b, const yc_thread *t, const char *path) {
    if (t->driver == &YA_DRIVER_CLAUDE) {
        const yc_tree *in = yc_tree_get(t->at_tree);
        if (in) put(b, yb_printf("\n\nTo work in it: you are in another worktree now, so call ExitWorktree first (action keep), then EnterWorktree with path %s.", path));
        else put(b, yb_printf("\n\nTo work in it: call EnterWorktree with path %s.", path));
    } else {
        put(b, yb_printf("\n\nTo work in it: read and write its files by their full paths under %s, and start each command with cd to it.", path));
        if (t->driver == &YA_DRIVER_CODEX && t->worktree) yb_buf_puts(b, " Your sandbox may not let you write there: when a write is refused, ask for permission to write in that folder.");
    }
    yb_buf_puts(b, "\nCommit your work to its branch. Do not remove it (no git worktree remove): when it is not needed any more, tell the person, who deletes it in ycode.");
}

char *yc_treetool_answer(const yc_thread *t, const yc_tree_made *m) {
    if (!t) return yb_strdup("The thread is gone.");
    if (m->err) {
        char *why = yc_treetool_said(m->err), *text = yb_printf("The worktree could not be made: %s", why);
        free(why);
        return text;
    }
    yb_buf b = { 0 };
    put(&b, yb_printf("The worktree is ready: %s\nIts branch: %s, new, started from %s%s%.12s%s.", m->path, m->branch, m->base_ref ? m->base_ref : "",
                      m->base_ref ? " (" : "", m->base_oid ? m->base_oid : "", m->base_ref ? ")" : ""));
    if (m->carried) put(&b, yb_printf("\nThe uncommitted changes of %s are in it too, uncommitted.", m->from));
    if (m->copied) put(&b, yb_printf("\nIgnored files copied into it: %d.", m->copied));
    if (m->left) put(&b, yb_printf("\nIgnored files that were to be copied and were not (too large, too many, or unreadable): %d.", m->left));
    if (m->env_left) yb_buf_puts(&b, "\nThis project has ignored .env files; they are not in it (only what a .worktreeinclude names is copied).");
    if (m->setup && !m->setup_failed) put(&b, yb_printf("\nThe project's setup ran in it: %s", m->setup));
    if (m->setup && m->setup_failed) {
        const char *out = m->setup_out ? m->setup_out : "";
        size_t n = strlen(out), from = n > SETUP_SAID ? yb_utf8_ceil(out, n, n - SETUP_SAID) : 0;
        put(&b, yb_printf("\nThe project's setup failed in it (%s); you may want to look at that first. Its output's end:\n%s", m->setup, out + from));
    }
    if (m->setup_left) yb_buf_puts(&b, "\nThe project has a setup command for new worktrees (.ycode/run.json); it did not run, because the person has not agreed to it yet.");
    go_on(&b, t, m->path);
    yb_buf_append(&b, "", 1);
    return yb_buf_take(&b);
}

/* ---- those there ---- */

char *yc_treetool_of(const yc_thread *t) {
    yc_tree *w[YC_TREES_MAX];
    yb_buf b = { 0 };
    for (int i = 0, n = yc_trees_of(t, w, YC_TREES_MAX); i < n; i++) {
        if (w[i]->state != YC_WT_READY) continue;
        if (!b.len) yb_buf_puts(&b, "\nThis conversation's other worktrees (folder, branch):\n");
        int how = yc_tree_how(w[i], t->id);
        put(&b, yb_printf("%s\t%s\t%s%s\n", w[i]->path, w[i]->branch ? w[i]->branch : "",
                          how == YC_TREE_TOOL ? "made with create_worktree" : how == YC_TREE_ENTERED ? "gone into" : "made with git", t->at_tree == w[i]->id ? ", you are in it" : ""));
    }
    if (!b.len) return NULL;
    yb_buf_append(&b, "", 1);
    return yb_buf_take(&b);
}

char *yc_treetool_existing(const yc_thread *t, int64_t project, const char *path, char **no) {
    size_t n = strlen(path);
    while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) n--;
    char *at = yb_strndup(path, n), *got = NULL;
    *no = NULL;
    if (t->worktree && t->project == project && !strcmp(t->worktree, at)) got = yb_strdup(t->worktree);
    const yc_tree *w = got ? NULL : yc_tree_at_path(at);
    if (w && w->project == project && w->state == YC_WT_READY && yc_tree_how(w, t->id)) got = yb_strdup(w->path);
    free(at);
    if (!got) {
        char *mine = yc_treetool_of(t);
        *no = yb_printf("worktree is true, false, or the folder of a worktree this conversation has (create_worktree makes one).%s", mine ? mine : "");
        free(mine);
    }
    return got;
}
