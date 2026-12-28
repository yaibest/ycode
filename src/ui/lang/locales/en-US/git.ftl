## The Git view and the diff tab (views/gitview.c)

git-message-placeholder = Commit message ({ $keys } to commit)
git-amend = Amend the last commit
git-amend-button = Amend
git-commit-files = Commit { $n ->
    [one] { $n } file
   *[other] { $n } files
}
git-commit-push = Commit and Push
git-push = Push
git-tick-all = Tick every file
git-untick-all = Untick every file
git-what-to-show = What to show
git-working-tree = Working tree
git-since-start = All since it began
git-changed-in-turn = Changed in turn { $n }
git-review-summary = Turn { $turn } changed { $files ->
    [one] { $files } file
   *[other] { $files } files
}
git-review-undo = Undo this turn
git-review-apply-tip = Its changes, uncommitted, into the project's own folder
git-review-undo-tip = Files and conversation back to before this turn
git-review-continue = Continue
git-review-continue-tip = Back to the thread, to tell the agent what next
git-current = Current
git-clean-repos = Repositories without changes
git-worktrees = Worktrees
git-main-worktree = Main worktree
git-ahead = { $n } ahead
git-select-thread = Select a thread to see its changes.
git-turn-no-files = This turn changed no files.
git-nothing = Nothing to commit.
git-untracked = Untracked files
git-unstage = Unstage
git-stage = Stage
git-clean-title-turn = This turn changed no files
git-clean-title = Working tree is clean
git-clean-desc = Files the agent changes show up in the Git view.
git-staged = Staged
git-not-staged = Not staged
git-staged-n = Staged { $n }
git-not-staged-n = Not staged { $n }
git-all-staged = All staged
git-index = Staging area
git-stage-all = Stage All
git-unstage-all = Unstage All
git-stage-all-tip = Stage every change in this file. Point at a change in the diff to stage only that one.
git-unstage-all-tip = Take every change in this file out of the staging area. Point at a change in the diff to unstage only that one.
git-open-file = Open the file
git-prev-change = Previous change
git-next-change = Next change
git-prev-file = Previous file
git-next-file = Next file
git-side-by-side = Side by side
git-inline = Inline
git-new-file = (new file)
git-deleted = (deleted)
git-before-turn = Before the turn
git-after-turn = After the turn
# a changed file that is not text (and not a picture that can be shown)
git-binary = Not a text file
git-binary-desc = It changed, but what is in it cannot be compared here.
# a diff's folded row (CUI's cui_strings): one hidden line; more, "%d" the count (kept as written: CUI puts the number there)
git-write-message = Write it with AI
git-open-pr = Open a pull request…
git-fix-with-agent = Ask the agent to fix it
git-fix-prompt = The commit failed with the output below. Fix what made it fail, but do not commit and do not bypass the hooks.
git-dismiss = Dismiss
git-cancel = Cancel
git-merged = merged
git-worktree-external = external
git-worktree-open = Open
git-worktree-open-thread = Open its thread
git-worktree-new-thread = New thread in this worktree
git-worktree-delete = Delete with its thread…
git-worktrees-more = { $n } more worktrees
git-review-problems = { $n ->
    [one] 1 new problem
   *[other] { $n } new problems
}
git-review-fix = Let the agent fix
git-review-fix-tip = Put the problems this turn brought in the composer, to send to the agent
git-review-fix-head = The last turn left these problems in the files it changed. Fix them:
conflict-title = Conflicts in { $file }
conflict-desc = Each place where both sides changed the file. Keep one side or both; once none is left, the file is staged as resolved.
conflict-none-left = No conflicts are left: the file is staged as resolved.
conflict-at-line = At line { $line }
conflict-ours = Yours (current)
conflict-theirs = Theirs (incoming)
conflict-empty-side = (nothing)
conflict-take-ours = Keep yours
conflict-take-theirs = Keep theirs
conflict-take-both = Keep both
conflict-to-agent = Let the agent resolve them
conflict-agent-message = Resolve the merge conflicts in { $file }: keep what both sides meant, remove the conflict markers, and make sure it still builds.
conflict-close = Close
branch-history = History…
history-title = Recent commits
history-commit-title = Commit { $id }
history-none = No commits yet.
history-stashes = Stashes
history-stash-push = Stash changes
history-stash-none = No stashes.
history-stash-apply = Apply
history-stash-pop = Pop
history-stash-drop = Drop
history-stash-drop-title = Drop “{ $name }”?
history-stash-drop-desc = The changes in it are deleted.
history-stash-title = Stash { $id }
history-show = Show
history-back = Back to the list

## A worktree the agent made (ui/trees.c, views/treecard.c)

tree-changes = Changes
tree-terminal = Terminal
tree-thread = New thread
tree-by-agent = made by the agent
tree-found = made by the agent, not YCode's
tree-at = the agent works here
tree-no-changes = no changes
tree-making = being made: git checks it out, then its setup runs
tree-ahead = { $n ->
    [one] 1 commit ahead
   *[other] { $n } commits ahead
}
tree-behind = { $n } behind
tree-deleted = The worktree { $name } was deleted. Its branch: { $branch }
tree-missing = Its folder is not there.
tree-merging = Merging its base left conflicts in it.
tree-adopt = Let YCode manage it
tree-adopt-note = it can clean it up
tree-delete = Delete the worktree…
tree-delete-title = Delete the worktree { $name }?
tree-delete-desc = Its folder is deleted. For 30 days it can be restored in Settings, under Storage.
tree-delete-ok = Delete
tree-all-changes = All changes in { $name }
tree-now = Now
tree-before = Where it began
tree-main-folder = { $name } (this thread's folder)
tree-in = in { $name }
tree-where = Folders of this thread
tree-by-thread = by “{ $title }”
tree-list = Worktrees its agent made: { $names }
tree-not-ours = not YCode's
tree-reverted-how = In the worktree { $names }, only files this thread changed go back.

## What a turn changed in several folders (plan 26 step 3b)
turn-own-folder = The thread's own folder
turn-missed = { $names }: no snapshot was there in time when this turn began, so what it changed is not known and cannot be taken back.
turn-review-summary = Turn { $turn } changed { $files ->
    [one] { $files } file
   *[other] { $files } files
} in { $folders ->
    [one] { $folders } folder
   *[other] { $folders } folders
}
turn-back-files = { $name }: { $n ->
    [one] { $n } file goes back
   *[other] { $n } files go back
}
turn-back-left = { $n } changed again since: left as { $n ->
    [one] it is
   *[other] they are
}
turn-back-which = Show which
turn-back-hide = Hide
turn-back-commits = { $n ->
    [one] { $n } commit was made since. It stays; only files go back
   *[other] { $n } commits were made since. They stay; only files go back
}
turn-back-busy = { $name }: another thread is working in it, so nothing goes back there
turn-back-unknown = { $name }: no snapshot was there in time for a turn, so what that turn changed stays
turn-back-cannot = { $name }: nothing was put back. { $why }
turn-back-many = More than 2,000 files: use git for them.
turn-note-commits = { $name }: { $n ->
    [one] { $n } commit made since stays.
   *[other] { $n } commits made since stay.
}
turn-note-left = { $n ->
    [one] { $n } file was changed again since and is left as it is.
   *[other] { $n } files were changed again since and are left as they are.
}
turn-undo = Undo going back
