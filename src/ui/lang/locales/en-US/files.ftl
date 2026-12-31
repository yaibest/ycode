## The branch card (views/branches.c) and the files (views/files.c)

branch-local = Local
branch-remote = Remote
branch-tags = Tags
branch-search = Search or make a branch
branch-make = Make the branch { $name }
branch-pull = Pull
branch-push = Push
branch-fetch = Fetch
branch-new = New branch…
branch-new-worktree = New worktree
files-new-name = New name
files-new-file = New File…
files-new-folder = New Folder…
files-reveal = { $platform ->
    [macos] Reveal in Finder
    [windows] Show in Explorer
   *[other] Open Containing Folder
}
files-copy-path = Copy Path
files-copy-relative = Copy Relative Path
files-rename = Rename…
files-drag-items = { $n } items
files-copy-paths = Copy { $n } Paths
files-trash-items = Move { $n } Items to { $platform ->
    [windows] Recycle Bin
   *[other] Trash
}
files-name-hint = Name; a / makes folders
files-agent-changed = Changed by the agent this turn ({ $thread })
files-symlink = Symbolic link
files-symlink-broken = Symbolic link, its target is not there
files-this-thread = this thread
files-image-failed = This image could not be decoded
files-none-open = No file open
files-none-open-desc = Pick a file in the tree to look at it.
files-open-system = Open with the system
files-open-fetching = Getting the file from the remote computer…
files-open-failed = The file could not be opened on this computer.
files-binary = Binary file
files-binary-desc = Open it with the system to see it.
files-binary-size = Not a text file · { $size }
files-binary-first = Not a text file · { $size } · its first { $first } are shown
files-outline = Outline
files-no-symbols = No symbols in this file
files-open-for-symbols = Open a file to see its symbols
files-select-thread = Select a thread to see its folder.
files-more-not-listed = { $n } more not listed
files-csv-too-large = This file is too large to show as a table. Its source shows it whole.
files-csv-empty = The file has no rows.
files-csv-first = The first { $n } rows are shown.
files-save-here = Copy to this computer’s downloads
