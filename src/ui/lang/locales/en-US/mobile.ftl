## The phone apps' own text (plan 17; tools/gen-mobile-strings.py, not the window's: tools/gen-i18n.py leaves this file out).
## The phone apps also use core.ftl (the core's ids) and the "ycc-" ids of their C library, below.

## Tabs and lists
mobile-tab-home = Overview
mobile-tab-threads = Threads
mobile-tab-projects = Projects
mobile-tab-settings = Settings
mobile-group-waiting = Waiting for you
mobile-group-error = Failed
mobile-group-running = Running
mobile-group-review = To review
mobile-bots-waiting = Your bots ask
mobile-bots-less = Show fewer
mobile-stat-projects = Projects
mobile-stat-threads = Threads
mobile-stat-running = Running
mobile-stat-agents = Agents
mobile-project-all = All { $n } threads
mobile-home-unlinked-title = Not connected to a computer
mobile-home-unlinked = Once connected, its threads show here.
mobile-home-empty-title = No threads yet
mobile-computer-add = Add a computer
mobile-close = Close
mobile-search-threads = Search threads
mobile-search-projects = Search projects
mobile-search-files = Search files
mobile-empty-threads = No threads yet. Start one with the compose button.
mobile-empty-projects = No projects on this computer yet.
mobile-not-connected = Not connected
mobile-connect-first = Connect to a computer in Settings first.
mobile-more = { $n } more

## Status
mobile-status-waiting = Waiting
mobile-status-running = Running
mobile-status-error = Error
mobile-status-review = To review
mobile-running-for = Running { $t }
mobile-ago-now = Just now
mobile-ago-min = { $n } min ago
mobile-ago-hour = { $n } h ago
mobile-ago-day = { $n } d ago

## Swipe and menus
mobile-allow = Allow
mobile-deny = Deny
mobile-allow-once = Allow once
mobile-allow-always = Always allow
mobile-mark-unread = Mark as unread
mobile-mark-read = Mark as read
mobile-pin = Pin
mobile-unpin = Unpin
mobile-snooze = Remind me later
mobile-archive = Archive
mobile-unarchive = Unarchive
mobile-unsnooze = Back to the list
mobile-group-archived = Archived
mobile-group-later = Later
mobile-group-empty = No threads here
mobile-a11y-hide-keyboard = Hide the keyboard
mobile-a11y-show-keyboard = Show the keyboard
mobile-quota = Plan usage
mobile-link-direct = Direct
mobile-link-udp = Relay (UDP)
mobile-link-ws = Relay (WebSocket)
mobile-a11y-share = Share
mobile-a11y-send = Send
mobile-a11y-context = Context { $pct }% used
mobile-a11y-remove-attachment = Remove the picture
mobile-a11y-attach = Attach
mobile-a11y-permission = Permissions
mobile-a11y-more = More
mobile-a11y-back = Back
mobile-a11y-file-change = { $path }, { $add } lines added, { $del } removed
mobile-split-empty = No thread open
mobile-split-empty-desc = Pick one on the left, or start one.
mobile-usage = Usage
mobile-usage-day = Today
mobile-usage-week = This week
mobile-usage-month = This month
mobile-usage-tokens = Tokens
mobile-usage-requests = Requests
mobile-usage-cost = Cost
mobile-usage-was = before { $v }
mobile-usage-by-model = By model
mobile-usage-unknown = Not named
mobile-usage-note = Summed on the computer from the agents' own logs.
mobile-agent-default-model = Its default model
mobile-agent-models-unknown = Its models are known once it has run here.
mobile-agent-model-note = Its models are on the Model tab once picked.
mobile-delete-thread = Delete thread
mobile-large-head = { $size } in all: its start shown here.
mobile-search-none = No thread matches.
mobile-search-more = { $n } more match: type more to narrow it
mobile-edit = Edit
mobile-save = Save
mobile-edit-cannot = Not editable here
mobile-edit-too-big = Only text files up to 512 KB can be edited on the phone.
mobile-edit-conflict-title = Changed on the computer
mobile-edit-conflict-desc = This file changed on the computer after you began editing it.
mobile-edit-overwrite = Save mine over it
mobile-edit-reload = Drop mine, load theirs
mobile-edit-discard-title = Drop the changes not saved?
mobile-edit-discard = Drop them
mobile-edit-keep = Keep editing
ycc-file-saved = Saved.
ycc-file-not-saved = Not saved.
mobile-back-here = Back to here
mobile-back-here-fresh = Back to here (new session)
mobile-revert-title = Revert to here?
mobile-revert-desc-turn = The files go back to how they were after that turn, and the agent forgets the conversation after that point. Later messages are removed. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
mobile-revert-desc-start = The files go back to how they were before the first message, and the agent forgets the conversation after that point. Later messages are removed. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
mobile-revert-fresh-desc-turn = The files go back to how they were after that turn and later messages are removed. The agent cannot rewind itself this far, so its next message starts a new session that is given the conversation up to here; what it had in mind beyond that is lost. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
mobile-revert-fresh-desc-start = The files go back to how they were before the first message and every message is removed. The agent starts a new session with the next message. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
mobile-revert-ok = Revert
mobile-revert-keep = Keep the files
mobile-revert-other-runs = Another thread is working in this folder: only the conversation goes back; the files stay as they are.
mobile-project-add = Add project
mobile-browse-up = Up a folder
mobile-browse-here = Add this folder
mobile-browse-hidden = Show hidden folders
mobile-browse-search = Filter folders
mobile-browse-empty = No folders in here.
mobile-browse-more = { $n } more not listed
mobile-trust-title = Trust this folder?
mobile-trust-desc = Agents run here can read and change its files, run commands, and may start the hooks and MCP servers it configures without asking. Add it only if you trust what is in it.
mobile-trust-ok = Trust and add
mobile-sub-waiting = The main conversation waits for you
mobile-sub-waiting-go = Answer
mobile-cmd-model = Pick a model
mobile-cmd-effort = Pick the thinking level
mobile-cmd-rename = Rename this thread
mobile-cmd-clear = New thread
mobile-rename = Rename
mobile-stop = Stop
mobile-new-in-project = New thread in { $p }
mobile-changes = Changes
mobile-changes-n = { $n ->
    [one] 1 file
   *[other] { $n } files
}
mobile-files = Files
mobile-terminal = Terminal
mobile-terminals-running = { $n } running
mobile-switcher = Switch
mobile-switch-all-waiting = Waiting and running · all projects
mobile-switch-project-threads = Threads of { $p }

## The conversation
mobile-reply = Reply…
mobile-new-thread = New thread
mobile-new-thread-in = New thread · { $p }
mobile-draft-note = A new thread in { $p }. It is made when the first message goes.
mobile-worktree = Worktree
mobile-worktree-off = Worktree off
mobile-needs-approval = Needs your approval · { $tool }
mobile-agent = Agent
mobile-model = Model
mobile-thinking = Thinking
mobile-permission = Permission
mobile-switch-agent-note = Switching agents goes on with this thread
mobile-tool-running = Running
mobile-attach-photo = Photo
mobile-attach-camera = Camera
mobile-attach-file = File (@)

## Changes, files, terminal
mobile-this-turn = This turn
mobile-working-tree = Working tree
mobile-no-changes = No changes.
mobile-quote-in-chat = Quote in the conversation
mobile-preview = Preview
mobile-copy-path = Copy path
mobile-truncated = Shown in part: the file is longer.
mobile-binary = This file is not text.
mobile-large = This file is too large to preview.
mobile-term-new = New
mobile-term-new-in = New terminal in
mobile-term-close = Close this terminal
# between two names of a list (a project group's members, below)
mobile-list-comma = { ", " }
mobile-project-group = Project group · { $names }
mobile-term-ended = The shell ended ({ $n }).
mobile-loading-failed = Could not load: { $why }

## Settings and environments
mobile-computers = Computers
mobile-connected = Connected
mobile-connecting = Connecting…
mobile-disconnected = Not connected
mobile-pair = Pair a computer
mobile-pair-scan = Scan the QR code
mobile-pair-paste = Paste a pairing link
mobile-pair-hint = On the computer: Settings › Devices and remote › Share code
mobile-add-direct = Add by address
mobile-host = Host
mobile-port = Port
mobile-key = Direct key
mobile-name = Name
mobile-add = Add
mobile-cancel = Cancel
mobile-done = Done
mobile-remove = Remove
mobile-platform-import = Import a platform
mobile-appearance = Appearance
mobile-theme-system = Follow the system
mobile-theme-dark = Dark
mobile-theme-light = Light
mobile-language = Language
mobile-about = About
mobile-licenses = Open source licenses
mobile-scan-no-camera = The camera cannot be used here. Paste the pairing link instead.
mobile-scan-hint = Point the camera at the QR code on your computer.
mobile-version = Version { $v }
mobile-link-connecting = Connecting to { $name }…
mobile-link-down = Not connected to { $name } · { $why }
mobile-link-none = Not connected to a computer

## The system's permission prompts (Info.plist, as InfoPlist.strings)
mobile-plist-local-network = YCode connects to your computer on this network.
mobile-plist-camera = YCode scans the pairing QR code your computer shows.
mobile-plist-photos = YCode attaches the pictures you pick to a message.

## The library's own ids (client/*.c)
ycc-cmd-bad = The command could not be read.
ycc-cmd-field = The command is missing something.
ycc-cmd-unknown = Unknown command.
ycc-cmd-too-long = The command is too long.
ycc-not-connected = Not connected to a computer.
ycc-env-unknown = That computer is not in the list.
ycc-env-route-bad = That address cannot be used.
ycc-env-platform-unknown = Import that computer's platform first.
ycc-env-too-many = Too many computers.
ycc-env-name-empty = A name is needed.
ycc-env-identity-changed = This computer is not the one paired before. Disconnected.
ycc-platform-bad = That is not a platform's config.
ycc-platform-too-many = Too many platforms.
ycc-platform-in-use = A computer still uses this platform.
ycc-platform-unknown = That platform is not in the list.
ycc-pair-link-bad = That is not a pairing link.
ycc-pair-platform-mismatch = The platform at that address is not the one this link is for.
ycc-pair-platform-unknown = Import the platform this link is for first.
ycc-store-unwritable = Could not save the list of computers.
ycc-link-start = Could not start the connection.
ycc-term-too-many = Too many terminals open.
ycc-thread-unknown = That thread is gone.
ycc-view-unknown = Nothing to show.
ycc-view-unwritable = Nothing to show.
res-too-many = Too much open at once.

## The conversation page (v4: research/ycode-手机端会话页v4.html)
mobile-ask-kind = Permission requested
mobile-ask-more = { $n } more waiting
mobile-ask-tell = Tell { $agent } what to do
mobile-waiting-answer = Waiting for you
mobile-answered = Answered
mobile-reply-queued = After this turn…
mobile-reply-steer = Into this turn…
mobile-steer = Steer
mobile-queue = Queue
mobile-queued = Queued
mobile-other-agents = Switch to another agent
mobile-switch-note = From your next message, with the conversation so far
mobile-busy-locked = Change this after the turn ends
mobile-auto-title = Let YCode approve
mobile-auto-desc = It picks “allow once”; questions for you, and what you said to still ask about, still come to you.
mobile-auto-section = YCode answers for you
mobile-perm-note = { $agent }'s own modes; a change applies from its next step.
mobile-context = Context
mobile-context-used = Used
mobile-context-tokens = Tokens this thread
mobile-context-cost = Cost
mobile-compact = Compact the conversation
mobile-compact-desc = The agent sums up what came before, to free context
mobile-changed-files = Changed { $n ->
    [one] 1 file
   *[other] { $n } files
}
mobile-more-files = { $n } more
mobile-copy = Copy
mobile-copied = Copied
mobile-output = Output
mobile-show-all = Show all
mobile-new-thread-here = New thread
mobile-draft-ask = What should the agent do?
mobile-draft-placeholder = Ask { $agent }…
mobile-search-models = Search models
mobile-model-none = This agent reported no models.
mobile-queue-send-now = Send now
mobile-queue-edit = Edit
mobile-queue-held = The queue is on hold
mobile-queue-resume = Go on

## Sub-agents and background tasks (one sheet, moving inside it)
mobile-activity = Background
mobile-activity-agents = Sub-agents
mobile-activity-tasks = Background tasks
mobile-activity-ended = Just ended
mobile-activity-none = Nothing runs in the background.
mobile-sub-readonly = A sub-agent's conversation: read only.
mobile-sub-open-parent = Back to the main thread
mobile-sub-steps = { $n ->
    [one] 1 step
   *[other] { $n } steps
}
mobile-sub-tokens = { $n } tokens
mobile-task-command = Command
mobile-task-output = Output
mobile-task-ran = Ran { $t }
mobile-task-ran-limit = Ran { $t } of { $limit }
mobile-task-stop-sure = Tap again to stop it
mobile-task-gone = It is no longer running.

## Translation (the window's: docs/design/agent/translation.md, translation-send.md)
mobile-translation = Translation
mobile-translate-send = Translate my messages before sending
mobile-translate-send-desc = What you send goes to the agent in English; the thread keeps both. The computer's setting: the window has it too.
mobile-translate-into = Replies translated into { $lang }

## Android: threads selected by a long press (the contextual bar)
mobile-selected = { $n } selected
mobile-select = Select
mobile-clear = Clear
# plan 25: a row of ycode's own tools that goes to a conversation: its arguments and answer, from its long press
mobile-own-details = What went in and what came out
