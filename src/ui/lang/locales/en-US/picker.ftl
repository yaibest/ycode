## Quick open, the command palette, go to line, definitions and usages (views/picker.c)

picker-placeholder = Go to a file;  : a line,  @ a symbol,  # a project,  > a command
picker-recent = Recently opened
picker-files = { $n ->
    [one] { $n } file
   *[other] { $n } files
}
picker-files-of = { $shown } of { $n ->
    [one] { $n } file
   *[other] { $n } files
}
picker-commands = { $n ->
    [one] { $n } command
   *[other] { $n } commands
}
picker-projects = { $n ->
    [one] { $n } project
   *[other] { $n } projects
}
picker-no-project = No matching project
picker-symbols = { $n ->
    [one] { $n } symbol
   *[other] { $n } symbols
}
picker-bookmarks = { $n ->
    [one] { $n } bookmark
   *[other] { $n } bookmarks
}
picker-problems = { $n ->
    [one] { $n } problem
   *[other] { $n } problems
}
picker-no-problems = No problems in this file
picker-go-to-line = Go to line { $line }
picker-line = Line { $line }
picker-nav-line = line { $line }
picker-nav-here = here, line { $line }
picker-looking = Looking…
picker-nothing = Nothing found
picker-no-symbol = No matching symbol
picker-no-symbols = No symbols in the open file
picker-no-bookmark = No matching bookmark
picker-no-bookmarks = No bookmarks in this file ({ $keys } adds one)
picker-no-command = No matching command
picker-no-file = No matching file
picker-empty-line = (empty line)
