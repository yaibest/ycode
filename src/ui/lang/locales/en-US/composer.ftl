composer-where-tip = Where the agent works
composer-where-folder = Project folder
composer-where-new = New worktree
composer-where-existing = Worktrees there already
composer-where-carry = { $n ->
    [one] Bring the uncommitted change
   *[other] Bring the { $n } uncommitted changes
}
composer-base-from = From { $what }
composer-base-head = the current commit
composer-base-remote = the remote's default branch (fetched)
composer-base-branches = Branches
composer-wt-conflicts = { $n ->
    [one] a file would conflict
   *[other] { $n } files would conflict
}
composer-wt-clean-merge = merges cleanly
composer-wt-apply = Apply to the project's folder
composer-wt-apply-all = Apply, with its uncommitted changes
composer-wt-update = Update to its base
composer-wt-resolve = Hand the conflicts to the agent
composer-wt-abort = Take the merge back
composer-wt-resolve-prompt = Merging the base branch into this worktree left conflicts. Resolve them (git diff --name-only --diff-filter=U lists the files), check that it still builds, then commit the merge.
composer-paste-failed = The picture on the clipboard could not be pasted.
composer-upload-failed = The file could not be sent to the remote computer.
composer-upload-too-large = The file is larger than 20 MB: the remote computer is not sent it.
# a picture's placeholder in the message: one piece, the same name goes with the picture to the agent
composer-image-token = [Image { $n }]
# a quoted passage, sent before the message: its header line, then the passage as "> " lines
composer-quote-header = Quoting turn { $n }:
# a quote's chip over the message: where it is from, then its first words
composer-quote-chip = Turn { $n }: { $text }
composer-quotes-full = A message takes at most 8 quotes.
