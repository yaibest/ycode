/* Git through the git CLI. Blocking; call from the core thread pool or the
 * core thread (short commands only). */
#ifndef YC_GITOPS_H
#define YC_GITOPS_H

#include "proto/msg.h"   /* YC_SWITCH_* */
#include <stdbool.h>
#include <stddef.h>


bool yc_git_is_repo(const char *path);
char *yc_git_branch(const char *path);   /* current branch name, or NULL */

/* index_text: what the staging area has for the file when it is not what HEAD has (a hunk staged),
 * else NULL; always NULL between commits */
typedef void (*yc_git_file_cb)(void *u, const char *path, char status, const char *old_text, const char *new_text, const char *index_text);
/* Working tree against HEAD, untracked files included. Returns an error text or NULL. */
char *yc_git_changes(const char *repo, yc_git_file_cb cb, void *u);

/* A4: a failure is an error, not "nothing". A reason starting with YC_ERR_TRANSIENT may go away by itself (a timeout,
 * a stop, a lock taken): resources try those again (core/res.c); the marker is not shown */
#define YC_ERR_TRANSIENT "\x02"
/* why git failed with rc in repo (malloc'd); NULL when repo is not a repository (nothing to show, not an error) */
char *yc_git_failure(const char *repo, int rc);

/* A new worktree at path on a new branch from oid (docs/design/worktree/model-create.md):
 * git -c checkout.workers=0 worktree add --no-track -b branch path oid. NULL done, else git's own words (malloc'd) */
char *yc_git_worktree_add(const char *repo, const char *branch, const char *path, const char *oid);
/* HEAD's commit (40 hex, malloc'd) and its branch's short name (or "HEAD" when detached); NULL: none (no commit yet, not a repository) */
char *yc_git_head_oid(const char *repo, char **ref);
/* Undoes a worktree add, whatever got done of it: the worktree removed (forced), its folder if it is left empty,
 * git's records pruned, and the branch deleted while it still points at oid (made for it, never moved since) */
void yc_git_worktree_rollback(const char *repo, const char *path, const char *branch, const char *oid);

/* git commit -m message: what is staged, or (nothing staged) every change, as git add -A would.
 * Returns an error text or NULL; *summary gets the new commit line. */
char *yc_git_commit(const char *repo, const char *message, const char *paths, bool amend, char **summary);   /* paths: one a line, NULL every change */
char *yc_git_discard(const char *repo, const char *path);   /* a file back to HEAD */
/* "l|r|t \t name \t *?" a line each; NULL: not a repository (*err NULL), or git failed (*err why, yc_git_failure's) */
char *yc_git_branches(const char *repo, char **err);
char *yc_git_switch(const char *repo, const char *name, int how);
char *yc_git_pull(const char *repo);       /* --ff-only */
char *yc_git_fetch(const char *repo);      /* --all --prune */
/* gitrepos.c: the repositories inside a folder besides its own ("R \t rel \t branch \t changes", then a
 * "F \t letter \t path" line for each of its first 50 changed files), and a repository's worktrees
 * ("W \t path \t name \t branch \t current \t ahead (-1 unknown) \t changes \t locked \t ycode's (registered, its to clean
 * up) \t its row, 0 not registered \t the thread it is of, 0 none"), a line each */
char *yc_git_repos(const char *folder);
char *yc_git_worktrees(const char *repo, const char *known);   /* NULL: not a repository. known: the registered
                                                              * worktrees and the threads' folders as ycode has them, core/store.h
                                                              * yc_store_wt_known's lines (NULL none): a row
                                                              * that is one of them (git prints it resolved: macOS's /var,
                                                              * a symlink, "//") is printed as the thread has it */
/* The staging area's version of a file becomes text (NULL: the file leaves the staging area, as
 * git rm --cached); the blob goes through a file in tmp_dir. Returns an error text or NULL. */
char *yc_git_stage_text(const char *repo, const char *path, const char *text, const char *tmp_dir);
/* git push (sets the upstream to origin on first push). Returns an error text or NULL. */
char *yc_git_push(const char *repo);

/* Snapshot of every file (untracked included, ignored ones not) as a commit in
 * `ref`, built with an index of its own so neither the branch nor the user's
 * staging area change. Returns an error text or NULL. keep: index_path is the folder's
 * long-lived one (K2): brought to HEAD with read-tree -m, which keeps the files' stat data, so
 * `add -A` hashes only what changed; made from .git/index the first time, again when unreadable.
 * Not kept: a temporary one, removed after. */
char *yc_git_checkpoint(const char *repo, const char *ref, const char *index_path, bool keep);
#define YC_GIT_OID 72   /* an object's name and its NUL (SHA-256's 64) */
/* its two halves: the files as they are, a tree (nothing written but the objects and the index); a tree as a commit in a hidden ref */
char *yc_git_tree_now(const char *repo, const char *index_path, bool keep, char *tree, size_t cap);
char *yc_git_ref_tree(const char *repo, const char *ref, const char *tree, const char *parent);   /* parent: NULL none */
unsigned long yc_git_checkpoint_rebuilds(void);   /* kept indexes made again from nothing, so far (tests) */
/* One file's old, new and staged texts (NULL: that side has no such file; the staged text only when
 * it is not the old one), working tree against HEAD with a and b NULL, against ref a with only b NULL, else ref a
 * against ref b. */
void yc_git_file(const char *repo, const char *a, const char *b, const char *path, char **old_text, char **new_text, char **index_text);
/* A file's bytes (malloc'd) at a commit, or with rev NULL the working tree's; NULL and *why YC_BYTES_*: there is none, it is over
 * `max`, or git could not say. */
enum { YC_BYTES_OK, YC_BYTES_NONE, YC_BYTES_LARGE, YC_BYTES_FAILED };
uint8_t *yc_git_bytes(const char *repo, const char *rev, const char *path, size_t max, size_t *n, int *why);
/* Files that differ between two commits. */
char *yc_git_changes_between(const char *repo, const char *a, const char *b, yc_git_file_cb cb, void *u);
/* Files that differ between a commit and the working tree as it is, untracked ones included ('?'): an attached worktree
 * against where it began (plan 25). An error text or NULL */
char *yc_git_changes_since(const char *repo, const char *base, yc_git_file_cb cb, void *u);
/* how many those are, and how many files are not committed; base NULL: only those. An error text or NULL */
char *yc_git_count_since(const char *repo, const char *base, int *files, int *uncommitted);
/* Puts the working tree back to the files of `ref`, removing files it does not have. */
char *yc_git_restore(const char *repo, const char *ref);
bool yc_git_ref_exists(const char *repo, const char *ref);

/* ---- a worktree's start (docs/design/worktree/model-create.md, step 3) ---- */
#define YC_GIT_FETCH_SECONDS 60.0         /* the remote's default branch fetched: at most this */
#define YC_GIT_IGNORED_MAX (4u << 20)     /* the ignored files listed: their names, at most this; past it the rest left out (said) */
char *yc_git_resolve_commit(const char *repo, const char *spec);   /* spec's commit, its oid; NULL none */
/* the remote's default branch, fetched (ls-remote --symref, fetch --no-tags): *oid the remote's, or the local branch's
 * when that is ahead; not fetched: the remote ref as it was and *note says how old. An error text, or NULL */
char *yc_git_remote_start(const char *repo, char **oid, char **branch, char **note);
char *yc_git_carry(const char *wt, const char *snapshot);   /* a checkpoint's changes into a worktree, unstaged; error or NULL */
char *yc_git_ignored(const char *dir, size_t *n, bool *cut);   /* the untracked ignored files, NUL after each */

/* ---- parsing git's -z output ----
 * Bounded by n: an entry whose final NUL is missing (output cut short) is
 * dropped, so every path returned is a NUL terminated string inside out. */
typedef struct { char status; const char *path; char change; char index; } yc_git_entry;   /* index: status's X (the staging area against HEAD; ' ' the same), 0 when not from status */
/* git status --porcelain=v1 -z. status: A (also untracked), M (also renamed), D, ...
 * change: the file tree's letter (Winc's Change): the more prominent of the
 * staged and unstaged side, D < U(ntracked) < A < R < M < ! (conflict) */
int yc_git_parse_status(const char *out, size_t n, yc_git_entry *e, int max);
/* git diff --name-status -z --no-renames */
int yc_git_parse_name_status(const char *out, size_t n, yc_git_entry *e, int max);
/* git blame --porcelain, into b as RK_BLAME's text (proto/msg.h): its commits, then its runs of lines. Bounded by n: cut
 * short or malformed, read as far as it goes. YC_BLAME_COMMITS commits, YC_BLAME_LINES lines at most (past them: not
 * listed, those lines with no blame). Returns the lines listed */
#define YC_BLAME_COMMITS 4096
#define YC_BLAME_LINES 200000
#include "base/util.h"
int yc_git_parse_blame(const char *out, size_t n, yb_buf *b);

#endif
