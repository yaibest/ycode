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

/* git worktree add -b branch path HEAD. Returns an error text or NULL. */
char *yc_git_worktree_add(const char *repo, const char *branch, const char *path);

/* git commit -m message: what is staged, or (nothing staged) every change, as git add -A would.
 * Returns an error text or NULL; *summary gets the new commit line. */
char *yc_git_commit(const char *repo, const char *message, const char *paths, bool amend, char **summary);   /* paths: one a line, NULL every change */
char *yc_git_discard(const char *repo, const char *path);   /* a file back to HEAD */
char *yc_git_branches(const char *repo);   /* "l|r|t \t name \t *?" a line each; NULL not a repository */
char *yc_git_switch(const char *repo, const char *name, int how);
char *yc_git_pull(const char *repo);       /* --ff-only */
char *yc_git_fetch(const char *repo);      /* --all --prune */
/* gitrepos.c: the repositories inside a folder besides its own ("R \t rel \t branch \t changes", then a
 * "F \t letter \t path" line for each of its first 50 changed files), and a repository's worktrees
 * ("W \t path \t name \t branch \t current \t ahead (-1 unknown) \t changes \t locked"), a line each */
char *yc_git_repos(const char *folder);
char *yc_git_worktrees(const char *repo);   /* NULL: not a repository */
/* The staging area's version of a file becomes text (NULL: the file leaves the staging area, as
 * git rm --cached); the blob goes through a file in tmp_dir. Returns an error text or NULL. */
char *yc_git_stage_text(const char *repo, const char *path, const char *text, const char *tmp_dir);
/* git push (sets the upstream to origin on first push). Returns an error text or NULL. */
char *yc_git_push(const char *repo);

/* Snapshot of every file (untracked included, ignored ones not) as a commit in
 * `ref`, built with a temporary index so neither the branch nor the user's
 * staging area change. Returns an error text or NULL. */
char *yc_git_checkpoint(const char *repo, const char *ref, const char *index_path);
/* One file's old, new and staged texts (NULL: that side has no such file; the staged text only when
 * it is not the old one), working tree against HEAD with a and b NULL, else ref a against ref b. */
void yc_git_file(const char *repo, const char *a, const char *b, const char *path, char **old_text, char **new_text, char **index_text);
/* Files that differ between two commits. */
char *yc_git_changes_between(const char *repo, const char *a, const char *b, yc_git_file_cb cb, void *u);
/* Puts the working tree back to the files of `ref`, removing files it does not have. */
char *yc_git_restore(const char *repo, const char *ref);
bool yc_git_ref_exists(const char *repo, const char *ref);

/* ---- parsing git's -z output ----
 * Bounded by n: an entry whose final NUL is missing (output cut short) is
 * dropped, so every path returned is a NUL terminated string inside out. */
typedef struct { char status; const char *path; char change; } yc_git_entry;
/* git status --porcelain=v1 -z. status: A (also untracked), M (also renamed), D, ...
 * change: the file tree's letter (Winc's Change): the more prominent of the
 * staged and unstaged side, D < U(ntracked) < A < R < M < ! (conflict) */
int yc_git_parse_status(const char *out, size_t n, yc_git_entry *e, int max);
/* git diff --name-status -z --no-renames */
int yc_git_parse_name_status(const char *out, size_t n, yc_git_entry *e, int max);

#endif
