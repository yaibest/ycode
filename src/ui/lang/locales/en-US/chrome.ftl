## The window's frame and status bar (views/chrome.c)

view-files = Files
view-search = Search
view-git = Git
md-source = Source
md-split = Source and preview side by side
md-preview = Preview
status-running = { $n ->
    [one] { $n } agent running
   *[other] { $n } agents running
}
status-position-selected = { $line }:{ $col } ({ $n } selected)
status-tab-size = Tab Size: { $n }
status-spaces = Spaces: { $n }
status-context = { $n }% context
status-elapsed = { $m }m { $s }s
status-read-only = Read only: click to allow edits
status-make-read-only = Make it read only
