## The search view (views/searchview.c)

search-hide-replace = Hide the replacement
search-replace = Replace
search-placeholder = Search
search-case = Match case
search-word = Whole words
search-regex = Regular expression
search-filters = Files to include and exclude
search-replace-all = Replace all
search-replace-all-regex = Replace all  ($1 for the first group)
search-include = Include
search-include-example = e.g. src, *.rs
search-exclude = Exclude
search-exclude-example = e.g. *.min.js, docs
search-ignored = Also the files git ignores
search-again = Search again
search-clear = Clear the results
search-expand-all = Expand all
search-collapse-all = Collapse all
search-select-thread = Select a thread to search its folder.
search-summary = { $results ->
    [one] { $shown } result
   *[other] { $shown } results
} in { $files ->
    [one] { $files } file
   *[other] { $files } files
}{ $more }
search-running = Searching…
search-none = No results
search-replaced = Replaced { $n ->
    [one] { $n } match
   *[other] { $n } matches
} in { $files ->
    [one] { $files } file
   *[other] { $files } files
}.
