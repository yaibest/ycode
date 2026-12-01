## The settings window (ui/views/settingsview.c). Names after Winc's (crates/winc-i18n, Apache-2.0).

settings-title = Settings
settings-open = Settings…
settings-search-placeholder = Search Settings
settings-search-results = Search Results
settings-search-empty = No matching settings
settings-reset = Reset
settings-close = Close

## Pages

settings-page-general = General
settings-page-appearance = Appearance
settings-page-editor = Editor
settings-page-files = Files
settings-page-agents = Agents
settings-page-accounts = Accounts
settings-page-terminal = Terminal
settings-page-git = Git
settings-page-keys = Shortcuts
settings-page-about = About

## Groups

settings-group-language = Language
settings-group-theme = Theme
settings-group-interface = Interface
settings-group-layout = Layout
settings-group-font = Font
settings-group-display = Display
settings-group-opening = Opening
settings-group-agents = Agents
settings-group-diff = Diff
settings-group-keys = Keyboard Shortcuts
settings-group-built-with = Built With

## Settings

settings-language = Interface Language
settings-language-auto = System Default
settings-theme = Mode
settings-theme-light = Light
settings-theme-dark = Dark
settings-theme-system = System
settings-layout = Window Layout
settings-layout-desc = IDE: files, search and Git in the sidebar, threads in tabs. Thread page: the threads at the left, the conversation in the middle, files and changes in a panel opened beside it
settings-layout-ide = IDE
settings-layout-thread = Thread page
settings-animations = Animations
settings-animations-desc = Panels, lists and cards slide and fade as they open and close
settings-editor-size = Font Size
settings-editor-font = Font Family
settings-editor-font-desc = The editor's, the diff's and the code blocks' font, from the fonts installed on this computer
settings-terminal-font = Font Family
settings-terminal-font-desc = From the fonts installed on this computer; by default the editor's
settings-font-default = Default ({ $name })
settings-font-default-plain = Default
settings-font-follow-editor = Same as the editor
settings-font-search = Search fonts
settings-font-mono = Monospaced
settings-font-other = Other fonts
settings-font-none = No fonts match
settings-font-missing = { $name } (not installed)
settings-font-later = { $name } (after a restart)
settings-font-finding = { $name } (looking for it…)
settings-sticky-scroll = Sticky Scroll
settings-sticky-scroll-desc = Pin the enclosing blocks' first lines at the top while scrolling
settings-smooth-caret = Smooth Caret Movement
settings-smooth-caret-off = Off
settings-smooth-caret-snappy = Snappy
settings-smooth-caret-gliding = Gliding
settings-selection-spaces = Whitespace in Selection
settings-selection-spaces-desc = Draw spaces inside a selection as dots
settings-preview-tabs = Preview Tabs
settings-preview-tabs-desc = One click on a file opens it in a tab that the next file replaces; a double click keeps it
settings-terminal-size = Font Size
settings-term-place = Terminal in the Thread Page
settings-term-place-desc = A tab of the panel beside the conversation, or a drawer that slides up from the bottom
settings-term-place-panel = Panel tab
settings-term-place-bottom = Bottom
settings-diff-inline = Inline View
settings-diff-inline-desc = Show a file's changes in one column instead of side by side
settings-group-worktrees = Worktrees
settings-wt-start = A new worktree starts from
settings-wt-start-desc = Where a new worktree begins when the project has no choice of its own yet (the draft remembers the last one).
settings-wt-start-head = The current commit
settings-wt-start-remote = The remote default branch

## Agents

settings-agent-add-title = Add an ACP Agent
settings-agent-add-desc = Any CLI that speaks the Agent Client Protocol on stdin and stdout (ycode runs it in the project folder).
settings-agent-edit-builtin = What ycode adds when it starts it: arguments after its own, variables in its environment.
settings-agent-edit-custom = An ACP agent you added: the command that starts it, its arguments and variables.
settings-agent-command = Command
settings-agent-args = Arguments
settings-agent-args-more = More arguments
settings-agent-env = Environment variables
settings-agent-env-desc = One NAME=value a line. ${"{"}NAME{"}"} takes it from your shell; a key is kept in agents.json, only you can read it.
settings-agent-reset = Reset to Defaults
settings-agent-settings = Settings
settings-agent-delete = Remove
settings-agent-off = Off
settings-agent-add = Add ACP Agent…
settings-group-custom-agents = Added by You
settings-agents-native-note = Claude Code and Codex run through their own protocols (sessions, rewind, models); their accounts and APIs are on the Accounts page.
settings-agent-available = Available
settings-agent-missing = Not found
settings-agents-scan = Scan Again
settings-agents-none = No agents in the catalog
settings-agent-needs = Needs { $name }
settings-agent-profile = { $base } · { $home }
settings-agent-remove = Remove from the catalog (its folder stays)
settings-agent-copy-login = Copy the login command
settings-agents-add = Add Account…
settings-agents-providers = Another provider's API (DeepSeek, Kimi, GLM…) is a profile in agents.json with its endpoint and key variables; write keys as ${"{"}NAME{"}"} to take them from your shell: { $path }
settings-account-title = Add an account
settings-account-desc = Another login of Claude Code or Codex, in a folder of its own. A thread switched between its accounts keeps its session.
settings-account-name = Name
settings-account-folder = Config folder
settings-account-login = Then log in once, in a terminal:
settings-account-login-claude = Then log in once, in a terminal, and type /login there:
settings-account-how = How it logs in
settings-account-how-claudeai = Subscription
settings-account-how-console = Console
settings-account-how-sso = SSO
settings-account-how-chatgpt = ChatGPT
settings-account-how-device = With a code
settings-account-how-apikey = API key
settings-account-after = Once it is added, its sign-in page opens in your browser: finish there, and it shows here as logged in.
settings-account-after-key = Codex keeps the key in the account's folder; ycode does not.
settings-account-add = Add

## About

settings-version = Version { $version }
settings-version-copied = Version copied
settings-about-tagline = A desktop console for coding agents
settings-group-chat = Conversation
settings-followup = Sending while the agent works
settings-followup-desc = Queue the message for after the running turn, or steer it into the turn. Cmd+Enter does the other.
settings-followup-queue = Queue
settings-followup-steer = Steer
settings-notify = Notify when a turn finishes
settings-notify-desc = A system notification when an agent finishes its turn, while you are looking elsewhere
settings-density = Tool calls in the conversation
settings-density-desc = All of them; only the ones that failed (and what is running); or none but what is running, thoughts left out too. Sub-agents always show.
settings-density-all = All
settings-density-failed = Failed
settings-density-none = None
settings-group-agent-tools = Working together
settings-agent-tools = Let agents use other threads
settings-agent-tools-desc = The agents ycode runs get tools to list and read this project's threads, start a thread on a task (in a worktree of its own) and wait for it to finish. Each call asks for your permission as the agents' other tools do. Takes effect when an agent starts.
settings-started-at-once = Threads agents start, working at once
settings-started-at-once-desc = At most this many agents work at a time when an agent started the thread; the others wait their turn. Your own messages never wait.

## Providers (views/providerview.c)

settings-group-providers = Providers
settings-group-accounts = Accounts
settings-providers-none = None yet. A provider runs Claude Code or Codex on another API: DeepSeek, Kimi, GLM, Qwen, OpenRouter, a relay of your own.
settings-providers-add = Add Provider…
settings-provider-edit = Edit
settings-provider-remove = Remove
settings-provider-models = { $n ->
    [one] { $n } model
   *[other] { $n } models
}
provider-title-add = Add a provider
provider-title-edit = Edit provider
provider-desc = An API that Claude Code or Codex talks to in place of its own: a provider's, or a relay's. Its key is kept in ycode's agents.json, readable only by you.
provider-cli = Runs in
provider-preset = Preset
provider-preset-custom = Custom / relay
provider-name = Name
provider-url = Base URL
provider-url-claude = Its Anthropic-compatible (Messages) endpoint
provider-url-codex = Its OpenAI-compatible endpoint
provider-key = API key
provider-key-keep = Empty keeps the key it has ({ $hint })
provider-wire = API
provider-wire-responses = Responses
provider-wire-chat = Chat Completions
provider-models = Models
provider-fetch = Fetch Models
provider-fetching = Fetching…
provider-fetched = { $n ->
    [one] { $n } listed
   *[other] { $n } listed
}
provider-models-none = Fetch the list from the API, or add a model by its id with +.
provider-picked = { $n } picked
provider-model-id = A model's id
provider-model-add = Add
provider-search = Search models
provider-all = All
provider-none = None
provider-picked-only = Picked only
provider-filter-all = All { $n }
provider-filter-picked = Picked { $n }
provider-no-match = No model matches.
provider-tab-connection = Connection
provider-tab-models = Models ({ $n })
provider-add-title = Add a model
provider-add-desc = One the API does not list, by its id. It is added picked.
provider-model-name = Name (optional)
provider-model-name-hint = As the menus show it; the id when empty
provider-save = Save
accounts-claude = Claude Code subscription
accounts-codex = Codex subscription
accounts-default = Default login
accounts-default-desc = The CLI's own folder
accounts-add-here = Add to this provider
accounts-add-account-here = Add an account
accounts-intro = A card for each provider: the subscriptions the CLIs log in to themselves, and the APIs they talk to with a key.
accounts-checking = Checking…
accounts-not-signed-in = Not signed in
accounts-waiting = Waiting for the sign-in…
accounts-failed = Not signed in: { $why }
accounts-login = Log In
accounts-logout = Log Out
accounts-login-claudeai = Claude subscription
accounts-login-console = Anthropic Console (API billing)
accounts-login-sso = Single sign-on (SSO)
accounts-login-chatgpt = ChatGPT
accounts-login-device = ChatGPT, with a code
accounts-login-apikey = OpenAI API key…
accounts-browser-claude = Sign in in the browser that opened. If none did, open the page from here.
accounts-browser-codex = Open the sign-in page, or copy its address into a browser, and sign in there.
accounts-device = Open the page and enter this code:
accounts-open-page = Open the Page
accounts-copy-link = Copy the Link
accounts-code = The code from the page
accounts-code-hint = If the page cannot get back to ycode by itself, it shows a code: paste it here.
accounts-callback-hint = If the browser ends on a page that does not load (localhost:1455…), copy its address and paste it here.
accounts-callback = The address the browser ended on
accounts-submit = Submit
accounts-apikey = An OpenAI API key
accounts-api-key-method = API key
settings-group-problems = Problems
settings-problems = Show problems
settings-problems-desc = Brackets that do not pair, strings left open, merge conflicts and JSON errors, under the text and on the status bar (F8 goes to the next).
settings-problem-tools = Use the installed checkers
settings-problem-tools-desc = For a saved file, ask the checkers installed on this computer too (ruff or python3, node, shellcheck or bash, gofmt). They only read the file; none of the project's code runs.
settings-group-startup = Startup
settings-login = Start at login
settings-login-desc = Puts ycode in the menu bar when you log in, so bots' schedules run with no window open. It is in System Settings > Login Items too.
settings-key-change = Change
settings-key-press = Press the keys…
settings-key-none = None
settings-key-conflict = Also bound to { $other }
settings-notify-failed = Notify when a turn fails
settings-notify-failed-desc = A system notification when an agent's turn ends with an error, while you are looking elsewhere
settings-notify-waiting = Notify when an agent waits for you
settings-notify-waiting-desc = A system notification when an agent asks for a permission or an answer, while you are looking elsewhere
settings-look-light = Light theme
settings-look-light-desc = The colors used when the mode is light
settings-look-dark = Dark theme
settings-look-dark-desc = The colors used when the mode is dark
settings-look-files = Your themes
settings-look-files-desc = JSON files in the data folder's themes folder; a change to one shows as it is saved
settings-look-builtin-dark = Night (built in)
settings-look-builtin-light = Day (built in)
settings-look-gone = The theme "{ $id }" is not there (its file is gone or does not load): the built-in one is used meanwhile.
settings-look-open = Open the folder
settings-look-new = New theme
settings-look-more = { $n } more files were not loaded (at most 30).
themes-too-large = the file is larger than 64 KB
themes-full = there are too many themes
settings-net-images = Pictures from the network
settings-net-images-desc = Markdown previews fetch https pictures. Off: they show their text, and opening a document sends no request
