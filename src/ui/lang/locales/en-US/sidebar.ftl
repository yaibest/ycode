## The sidebar (views/sidebar.c)

sidebar-running = { $n } running
sidebar-add-project = Add project…
sidebar-remove-project = Remove project
sidebar-no-project = No project
sidebar-new-worktree = New thread in a worktree
sidebar-new-file = New file
sidebar-new-folder = New folder
sidebar-collapse = Collapse folders
sidebar-locate = Show the open file in the tree
sidebar-delete-thread = Delete thread
sidebar-no-projects = Add a project folder to start a thread with an agent.
sidebar-no-threads = No threads yet. Start one with { $keys }.
sidebar-ago-now = now
sidebar-ago-minutes = { $n }m
sidebar-ago-hours = { $n }h
sidebar-ago-days = { $n }d
sidebar-ago-weeks = { $n }w

## The thread list (views/threadlist.c) and the threads panel (views/sidebar.c)

threads-title = Threads
threads-waiting = Waiting for you
threads-chip-approval = Approval
threads-chip-review = Review
threads-show-more = { $n } more…
threads-more-search = Search { $project }
threads-sent-by = Sent by “{ $name }” ({ $n })
threads-more-options = More options
threads-open = Open the thread
draft-title = New thread
draft-discard = Discard the draft

## The thread page's panel (views/threadpage.c)

panel-find = Go to a file ({ $keys }), or type > for a command
panel-open-label = Open
panel-new-tab = New tab
panel-close = Close the panel
panel-drawer = Files, search and Git
panel-toggle = Panel beside the conversation
sidebar-new-bot = New bot…
sidebar-bot-automations = Automations…
dock-card-working = Working
dock-card-waiting = Waiting for you
dock-card-failed = Failed
dock-card-done = Done
dock-card-ago = { $when } ago
dock-nothing = Nothing going on
dock-picture-choose = Choose a picture…
dock-picture-kinds = Pictures
dock-picture-initials = Show its initials
dock-picture-folder = Find a picture in its folder
dock-label-set = Name the tile…
dock-label-title = Name the tile
dock-label-desc = Shown on the project's tile in place of its letters, up to 10 characters; a longer name wraps onto more lines.
dock-label-clear = Use its letters

# the remote desktop (plan 19, docs/design/remote/desktop.md): the sidebar's section, its rows
desk-title = Remote desktop
desk-open = Open the remote desktop
desk-opening = Asking that computer…
desk-off = That computer does not allow its remote desktop (its own settings: Devices & remote)
desk-os = That computer's system cannot be viewed (macOS and Windows only)
desk-starting = That computer's remote desktop is starting
desk-failed = That computer's remote desktop could not start
desk-ssh = Connect to this computer directly or through a platform to view its desktop (not over SSH)
desk-view-only = This device may only look: the remote desktop is shown, not controlled
desk-no-way = No way to reach that computer's desktop from here
desk-back = Back to the conversation
desk-viewed = { $n ->
    [one] This desktop is being viewed
   *[other] This desktop is being viewed by { $n }
}
desk-viewed-title = Viewing this computer now
desk-viewer-see = looking
desk-viewer-control = in control
desk-drop-all = Disconnect them all
