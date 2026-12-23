## The editor (editor/editor.c)

editor-restored = Unsaved edits from the last session were restored.
editor-find = Find
editor-not-regex = Not a regular expression
editor-only-matches = Show only the lines with a match
editor-previous = Previous  { $keys }
editor-next = Next  { $keys }
editor-close = Close  Esc
editor-replace-regex = Replace  ($1 for the first group)
editor-read-only = This file is read-only.
editor-bot-generated = YCode writes this file again each turn. Change who the bot is in its settings.
editor-ask-no-thread = Start a thread in this project first ({ $keys }).
editor-ask-too-long = The selection is too long to send.
editor-conflict = The file changed on disk, and the change overlaps your unsaved edits.
editor-conflict-restored = Unsaved edits from last time were restored, but the file has changed on disk since.
editor-use-disk = Use the disk version
editor-keep-mine = Keep mine
editor-add-bookmark = Add bookmark
editor-remove-bookmark = Remove bookmark
editor-bookmarks = Bookmarks…
editor-fix = Fix problems
editor-ask = Ask the agent about this
editor-plain-text = Plain Text
editor-format-failed = The file could not be formatted.
editor-format-stale = The file changed while it was formatted; format it again.
editor-formatted-already = Already formatted.
editor-problem-bracket = “{ $b }” does not pair with another bracket
editor-problem-unclosed = A string or comment starts here and is never closed
editor-problem-conflict = A merge conflict is left in the file
editor-problem-level-error = Error
editor-problem-level-warning = Warning
editor-problem-level-hint = Hint
editor-problem-head = { $level } · { $source }
# the completion list: what a row is, at its right
editor-suggest-word = word
# a followed link (Cmd+click, F12, the preview) whose file is not among the folder's files
# the caret line's blame: "author, when · summary"
editor-blame-line = { $author }, { $when } · { $summary }
editor-blame-now = just now
editor-blame-minutes = { $n ->
    [one] a minute ago
   *[other] { $n } minutes ago
}
editor-blame-hours = { $n ->
    [one] an hour ago
   *[other] { $n } hours ago
}
editor-blame-days = { $n ->
    [one] yesterday
   *[other] { $n } days ago
}
editor-blame-months = { $n ->
    [one] a month ago
   *[other] { $n } months ago
}
editor-blame-years = { $n ->
    [one] a year ago
   *[other] { $n } years ago
}
editor-link-missing = { $path } is not among this folder's files
editor-link-folder = { $path } is a folder
editor-suggest-keyword = keyword
editor-suggest-builtin = built-in
editor-suggest-function = function
editor-suggest-method = method
editor-suggest-type = type
editor-suggest-module = module
editor-suggest-variable = name
editor-suggest-more = { $n } more: type more to narrow it
editor-suggest-looking = Looking through the folder's files…
editor-problem-json = JSON does not parse here: { $msg }
editor-problem-tool = { $tool }: { $msg }
editor-problem-dup-key = “{ $key }” is here already: the later one wins.
editor-problem-dup-table = The table [{ $table }] is defined twice.
editor-problem-yaml-tab = A tab in the indentation: YAML indents with spaces only.
editor-problem-dup-def = “{ $name }” is defined twice here.
editor-problem-unreachable = Never runs: it comes after { $kw }.
editor-problem-unused = “{ $name }” is never used.
editor-problem-missing-file = Nothing at { $path }.
editor-problem-missing-anchor = No heading for { $anchor }.
editor-fix-head = Fix these problems in { $path }:
editor-fix-more = { $n ->
    [one] (and one more)
   *[other] (and { $n } more)
}
md-live-too-large = This file is too long to edit in the preview; use Source
md-net-images-off = pictures from the network are off in the settings
# a <details> in a Markdown file with no <summary>: the line that opens it
# the editable Markdown preview: its menu, its "/" list, the bar over a selection
md-bold = Bold
md-italic = Italic
md-code = Inline code
md-strike = Strikethrough
md-link = Link
md-image = Image
md-plain = Plain text
md-h1 = Heading 1
md-h2 = Heading 2
md-h3 = Heading 3
md-h4 = Heading 4
md-h5 = Heading 5
md-h6 = Heading 6
md-quote = Quote
md-bullet = Bulleted list
md-ordered = Numbered list
md-task = Task list
md-code-block = Code block
md-table = Table
md-rule = Divider
md-row-above = Insert a row above
md-row-below = Insert a row below
md-col-left = Insert a column left
md-col-right = Insert a column right
md-del-row = Delete the row
md-del-col = Delete the column
md-del-table = Delete the table
md-align-none = Default alignment
md-align-left = Align left
md-align-center = Align center
md-align-right = Align right
md-add-row = Add a row
md-add-col = Add a column
md-row-actions = Row actions
md-col-actions = Column actions
md-lang-none = Set language
md-lang-plain = Plain text
md-lang-tip = Change the language
md-lang-search = Search languages
md-lang-no-match = No such language
md-lang-as-typed = Use “{ $word }”
md-copy-plain = Copy as plain text
md-note = Note
md-tip = Tip
md-important = Important
md-warning = Warning
md-caution = Caution
md-details = Folded section
md-flow = Flowchart
md-sequence = Sequence diagram
md-gantt = Gantt chart
md-date = Today's date
md-picture-saved = The picture is saved as { $path }
