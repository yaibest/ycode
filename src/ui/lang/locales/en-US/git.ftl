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
# a diff's folded row (CUI's cui_strings): one hidden line; more, "%d" the count (kept as written: CUI puts the number there)
git-unchanged-line = 1 unchanged line
git-unchanged-lines = %d unchanged lines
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
history-stash-drop-sure = Drop it?
history-stash-title = Stash { $id }
history-show = Show
history-back = Back to the list
