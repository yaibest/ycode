## Spaces: the projects in groups (ui/spaces.c, views/spacedlg.c, views/dockpanel.c)

space-waiting = { $n } waiting
space-errors = { $n } failed
space-running = { $n } running
space-review = { $n } to review
space-new-name = New space
space-name-taken = There is a space of that name
space-name-bad = A name of 1 to 40 characters
space-full = No more than 64 spaces
space-gone = That space is gone
space-made = Space “{ $name }” made
space-disbanded = Space “{ $name }” disbanded; its projects are all still here
space-undo = Undo
space-none = Not grouped
space-all = All spaces
space-new = New space…
space-rename = Rename…
space-choose = Choose projects…
space-disband = Disband
space-move-to = Move to space
space-take-out = Take out of its space
space-drop-here = Drag projects in here
space-drop-new = Let go here for a new space
space-more-projects = { $n } more…
space-new-title = New space
space-new-desc = A name for a few projects together. Nothing on the disk changes.
space-name-hint = Name
space-choose-title = Projects in “{ $name }”
space-filter = Filter projects
space-no-match = No project matches
space-now-in = Now in { $name }
space-chosen = { $n } chosen
space-make = Create
space-save = Save
space-rename-title = Rename space
space-tidy = Group by folder…
space-tidy-title = Group by folder
space-tidy-desc = Projects in the same parent folder together. Projects already in a space stay there.
space-projects = { $n ->
    [one] { $n } project
   *[other] { $n } projects
}
space-tidy-rest = { $n } stay as they are:
space-tidy-ok = Create { $n }
space-tidy-hint = Many projects: group them by folder?
space-tidy-look = Take a look
space-tidy-no = No thanks
space-put-in = Put in space
space-put-none = None
space-empty = No projects yet
space-add-tip = Add a project, make a space
space-locate = Find it in the thread list

## The activity: every space's threads waiting, stopped on an error, running, to review (views/activity.c)

activity-title = Activity
activity-none = All idle
activity-more = { $project }: { $n } more
activity-sent-waits = A thread it started is waiting for you

# Project groups (docs/design/group/group.md PG2, PG5, PG6)
group-new = New project group…
group-new-title = New project group
group-edit-title = Members of the project group
group-desc = Several repositories that make one product: a thread here can work in each of them, with full access by default. Their folders are not changed by this.
group-name-hint = The product's name
group-members-menu = Members…
group-member-gone = Removed from the project list
group-delete = Delete project group
group-delete-title = Delete the project group?
group-delete-desc = Its threads are deleted and its own folder goes to the trash. Its member projects, their files and their threads stay as they are.
group-own-folder = The group's own folder
group-changed = Uncommitted changes
group-root-changed = { $n ->
    [one] { $n } file changed
   *[other] { $n } files changed
}
group-changed-tip = { $name }: { $n } files. Click to see them
group-reverted-how = In the members, only files this thread changed go back. Members that are not git repositories cannot go back.
group-no-git = Not a git repository: changes cannot be taken back
group-full = No more than { $n } project groups
group-many = No more than { $n } members in a group
group-none = Choose at least one project
group-gone = That project group is gone
group-failed = Not made: { $why }
group-commit = Commit…
group-commit-tip = Commit the changes in several members at once
group-commit-title = Commit in several repositories
group-commit-desc = One commit in each repository, nothing is pushed. Files this thread changed are ticked.
group-commit-desc-new = One commit in each repository, nothing is pushed. Tick the files to commit.
group-commit-busy = This thread is still working: a commit now may leave out what it has not finished.
group-commit-mixed = has other changes too
group-commit-others = not changed by this thread
group-commit-message = Commit message
group-commit-same = Commit message (empty: the one of { $name })
group-commit-write-all = Write all with AI
group-commit-count = { $repos ->
    [one] { $repos } repository
   *[other] { $repos } repositories
}, { $files ->
    [one] { $files } file
   *[other] { $files } files
}
group-commit-need = Write a commit message
group-commit-none = No files ticked
group-commit-nothing = Nothing to commit in the members
group-commit-go = Commit
group-commit-done = Committed in { $n ->
    [one] { $n } repository
   *[other] { $n } repositories
}
group-commit-partly = Committed in { $ok }, failed in { $bad }. Open Commit… to see why

# choosing projects (views/projpick.c)
projpick-search = Search by name, folder or space
projpick-all = All
projpick-only = Chosen { $n }
projpick-none = None chosen yet
projpick-clear = Clear
projpick-full = { $n } at most
projpick-here = { $n } of them here
projpick-no-match = No project called “{ $q }”
projpick-other = Other folders
projpick-projects = Projects
projpick-gone = Members not on the list
projpick-recent = Recent
projpick-go-search = Switch to a project
projpick-one = Choose a project…
projpick-done = Done
