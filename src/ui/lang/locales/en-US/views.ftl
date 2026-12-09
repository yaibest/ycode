## The start page, tabs, the composer, code blocks, go to definition

start-add-project = Add a project folder
tabs-more = { $n } more
code-show-all = Show all { $n } lines
code-show-less = Show less
composer-search-models = Search models
composer-no-models = No matching models
composer-no-agent-found = No agent found on PATH
composer-working = The agent is working…
composer-placeholder = Ask the agent to do something. @ mentions a file.
composer-attach = Attach a file
composer-attach-full = A message takes at most 16 files.
nav-no-name = No name under the caret.
nav-usages-of = Usages of { $name }
nav-definitions-of = Definitions of { $name }
file-unreadable = The file could not be read.
cmd-own-model = Pick the model
cmd-own-effort = Pick the thinking level
cmd-own-fast = Switch the faster speed on or off
cmd-own-rename = Rename this thread
cmd-own-clear = Start a new thread
cmd-own-clear-bot = New main conversation (it keeps who it is and its memory)
cmd-group-ycode = ycode
cmd-group-builtin = Built in
cmd-group-project = Project
cmd-group-user = Personal
cmd-group-skill = Skill
cmd-group-plugin = Plugin
cmd-group-other = Other
composer-working-queue = The agent is working. What you send now waits for this turn to end ({ $platform ->
    [macos] ⌘↵
   *[other] Ctrl+Enter
} steers it in).
composer-working-steer = The agent is working. What you send now goes into this turn ({ $platform ->
    [macos] ⌘↵
   *[other] Ctrl+Enter
} queues it).
notes-full = Too many notes: send or clear some first.
notes-add-tip = Write a note on this change
notes-pick-tip = Pick a change to write a note on it
notes-add-title = A note on this change, for the agent
notes-placeholder = What should change here?
notes-save = Save note
notes-message-head = Please revise the code as these review notes say:
notes-removed = { " (removed lines)" }
notes-sent = { $n ->
    [one] Sent { $n } note to the agent
   *[other] Sent { $n } notes to the agent
}
notes-count = { $n ->
    [one] { $n } review note
   *[other] { $n } review notes
}
notes-clear = Clear
notes-send = Send to the agent
notes-no-thread = No thread on this folder to send them to
notes-remove = Remove the note
threads-pin = Pin
threads-unpin = Unpin
threads-snooze-hour = Remind me in an hour
threads-snooze-tomorrow = Remind me tomorrow morning
threads-unsnooze = Back in the list now
threads-archive = Archive
threads-unarchive = Unarchive
threads-pinned = Pinned
threads-snoozed = Later
threads-archived = Archived
threads-pinned-note = Pinned "{ $title }"
threads-unpinned-note = Unpinned "{ $title }"
threads-snoozed-note = "{ $title }" comes back later
threads-unsnoozed-note = "{ $title }" is back in the list
threads-archived-note = Archived "{ $title }"
threads-unarchived-note = "{ $title }" is back from the archive
threads-undo = Undo
threads-search = Search threads
threads-none-found = No thread matches
threads-delete-title = Delete this thread?
threads-delete-desc = The thread and its conversation are deleted.
threads-delete-wt = Delete its worktree too
threads-delete-wt-shared = Its worktree stays: another thread works in it, or ycode did not make it.
threads-delete-changed = { $n } uncommitted files: kept in a snapshot.
threads-delete-branch = Delete the branch { $branch } too: its { $n } commits are lost
threads-delete-ahead = { $n } commits of its own: the branch { $branch } stays.
threads-delete-ignored = { $n } ignored files ({ $size }) are not in the snapshot and go with it:
threads-delete-ok = Delete
threads-delete-background = { $n ->
    [one] Its background task stops with it.
   *[other] Its { $n } background tasks stop with it.
}
res-too-many = Too much is open at once; close some tabs or panels.
tabs-too-many = Too many tabs are open: close some to open another.
drafts-too-many = Too many new threads are open as drafts: send or close some.
threads-in-conversations = In the conversations
threads-bots = Bots
notes-sent-tag = sent
notes-resolved = Resolved
