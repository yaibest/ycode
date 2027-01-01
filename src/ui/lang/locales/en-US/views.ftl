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
cmd-group-ycode = YCode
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
threads-mark-unread = Mark as unread (to review)
threads-mark-read = Mark as read
threads-unread-note = Marked as unread: "{ $title }"
threads-read-note = Marked as read: "{ $title }"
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
threads-delete-wt-shared = Its worktree stays: another thread works in it, or YCode did not make it.
threads-delete-changed = { $n } uncommitted files: kept in a snapshot.
threads-delete-branch = Delete the branch { $branch } too: its { $n } commits are lost
threads-delete-ahead = { $n } commits of its own: the branch { $branch } stays.
threads-delete-ignored = { $n } ignored files ({ $size }) are not in the snapshot and go with it:
threads-delete-tree = Delete the worktree { $name } too
threads-delete-trees-shared = Other threads use these worktrees too; they stay: { $names }
threads-delete-trees-found = These worktrees were not handed to YCode; they stay: { $names }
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
threads-groups = Project groups
notes-sent-tag = sent
notes-resolved = Resolved

# batch 9: environments (views/envview.c; docs/design/remote/remote.md)
env-list-title = Environments
env-list-desc = This computer, and the machines it reaches. Agents in the one you leave keep working.
env-local = Local
env-route-ssh = SSH
env-route-direct = Direct
env-route-platform = Platform
env-this-computer = This computer
env-current = Current
env-switch = Switch
env-remove = Remove
env-done = Done
env-try-now = Try connecting now
env-connect-new = Connect to remote…
env-connect-title = Connect to a remote machine
env-connect-desc = By SSH, with your own ssh settings and keys. YCode runs on that machine; its agents use its own logins.
env-connect-server = Server
env-connect-by-hand = Not in the list: type its address
env-connect-target = SSH target
env-server-gone = its server was deleted
env-repick = Choose server…
env-repick-title = Another server for { $name }
env-repick-desc = The server this environment was on is not in the list any more. The first connection to the new one learns again which machine it is.
env-connect-name = Name
env-connect-name-hint = A name for it
env-connect-go = Connect
env-connecting = Connecting to { $name }: { $step }
env-step-waiting = waiting for the host…
env-step-identity = this machine says it is another one than before. Not connected: check it is the machine you meant.
env-step-incompatible = the YCode there speaks another protocol: update it.
env-step-revoked = that machine no longer lets this device in (it was revoked there). What was shown of it is cleared.
env-step-no-bridge = YCode did not start there (no bridge answered).
env-step-no-answer = the machine stopped answering.
env-step-hostbuild = getting YCode for the host…
env-step-uploading = sending YCode to the host…
env-step-installing = starting YCode on the host…
env-step-hostbuild-failed = YCode could not be put on the host: { $why }
env-install-title = Installing YCode on { $name } ({ $machine })
env-install-download = Download here
env-install-local = Found here
env-install-upload = Upload to the host
env-install-start = Start on the host
env-install-checking = Checking the release's signed list…
env-install-bytes = { $done } of { $total } MB
env-install-bytes-xz = { $done } of { $total } MB, compressed (the host unpacks it to { $raw } MB)
env-install-bytes-unknown = { $done } MB
env-install-starting = The host checks the file and starts it…
env-failed-title = Cannot reach { $name }
env-failed-stay = Stay here
env-failed-again = Try again
env-failed-home = Back to this computer
env-remote-status = { $name }
env-browse-title = Add a project folder on { $name }
env-browse-add = Add this folder
# the file picker (views/filepick.c: YCode's own; a remote environment's)
pick-hidden = Hidden files
pick-failed = This folder cannot be read
pick-more = { $n } more not listed
pick-open = Open
pick-save = Save
pick-choose = Choose
pick-name = Name
pick-replace-title = Replace “{ $name }”?
pick-replace-desc = A file of that name is already in this folder. Replacing it overwrites what it holds.
pick-replace = Replace
env-ask-title = { $name } asks
env-ask-answer = Answer
env-too-large = Files over 64 MB cannot be opened on a remote machine yet.
env-localhost = That address is on the remote machine, not this computer.
env-how-ssh = SSH
env-how-direct = Direct
env-direct-desc = Straight to a YCode on your network, with no platform: on that machine run "ycode remote enable", then "ycode remote key" for the key.
env-pair-desc = Through a platform, from any network: on that machine run "ycode remote pair", and paste the link it gives here.
env-direct-host = Address
env-direct-port = Port
env-direct-key = Key
env-how-platform = Platform
env-platform-pair = Pairing link, or the host's number
env-platform-password = The host's pairing password
env-platform-link = The platform: its address or its link (ycode remote platform show on a host)
env-cached = showing what was last seen

## the status bar's remote environment: its path and round trip (views/chrome.c), the hover card
env-q-ssh = SSH
env-q-udp = UDP
env-q-ws = WS
env-q-direct = Direct
env-q-ssh-long = Over SSH
env-q-udp-long = Through the platform's relay, over UDP
env-q-ws-long = Through the platform's relay, over WebSocket
env-q-p2p-long = Direct (peer to peer)
env-q-direct-long = Direct, without the platform
env-q-net = Network
env-q-app = Response
env-q-change = Changed
env-q-unknown = measuring
env-q-stuck = not answering
env-q-switched = { $at }: { $from } to { $to }
env-q-ssh-about = The window reaches the host through SSH: its connection is SSH's, set up by your SSH configuration.
env-q-udp-about = The data goes through the platform's relay server, end-to-end encrypted: the relay cannot read it. UDP has the lowest delay; when UDP is lost on the way (a proxy, a firewall), YCode moves to WebSocket by itself.
env-q-ws-about = UDP did not get through or lost data here, so the relay is reached over WebSocket (TCP), which passes most proxies and firewalls. A little slower than UDP; UDP is tried again later.
env-q-p2p-about = The two computers reach each other directly (the platform only helped them find each other): no relay, the lowest delay.
env-q-direct-about = This computer connects to the host directly, on its network or by its address, without the platform.
env-q-numbers = Network: the connection's own round trip. Response: from the window asking to the host's YCode answering, its work included.
env-q-click = Click to switch environments.
env-q-why = Why not UDP
env-q-why-sep = ; 
env-q-why-no-rtt = no round trip after connecting
env-q-why-peer = the other side went quiet with data on the way
env-q-why-peer-long = and stayed quiet 10 s
env-q-why-silent = the relay went quiet while in use
env-q-why-loss = many packets sent again
env-q-udp-row = UDP
env-q-udp-again = given up at { $at }, tried again in { $min } min

## the settings page "Devices & remote" › "Connections" (views/envview.c)
env-kind-ssh = SSH
env-kind-direct = Direct
env-kind-platform = Platform
env-host-number = host { $number }
env-manage-title = Environments this computer reaches
env-manage-note = Kept on this computer. Removing one forgets it here (its saved window layout and display cache too); the machine itself and its folders are not touched.
env-manage-here-desc = The machine this window runs on
env-manage-none = No remote environment yet
env-manage-desc = { $kind } · { $addr } · last connected { $when }
env-manage-desc-never = { $kind } · { $addr } · never connected
env-manage-rename = Rename
env-manage-save = Save
env-manage-name-hint = Its name
env-manage-add = Add an environment
env-manage-add-desc = Over SSH, directly, or a host on a platform
env-remove-title = Remove “{ $name }”?
env-remove-desc = This computer forgets it: its saved window layout and display cache go too. The machine itself is not touched; add it again to reach it.
env-remove-desc-current = It is the current environment: the window goes back to this computer first. This computer forgets it, its saved window layout and display cache too; the machine itself is not touched.
env-platforms-title = Platforms
env-platforms-note = The platforms this computer keeps to reach hosts on them. One no environment is on can be forgotten.
env-platforms-none = No platform kept
env-platform-desc = Fingerprint { $fp } · { $n ->
    [0] no environment on it
    [one] 1 environment on it
   *[other] { $n } environments on it
}
env-platform-in-use = In use
env-platform-forget = Forget

## the files and the ports of a remote environment (docs/remote.md, src/ui/desk/rtools.c)
rtools-title = Files and ports
rtools-files = Files
rtools-ports = Ports
rtools-row-going = { $title } · { $pct }%
rtools-row-begun = { $title } · moving
rtools-row-asks = { $title } · your answer
rtools-close = Put away, back to the conversation
rtools-wait = Not connected to that computer yet
rtools-no-scope = This device may only look: it cannot use that computer’s files and ports
rtools-no-scope-more = To use them, set this device to “Full” on that computer: Settings, Devices & remote.
rtools-no-old = YCode on that computer is too old for its files and ports
rtools-no-old-more = Update YCode there, then connect again.
rtools-no-now = that computer refused
rtools-link-no = That address is on the other computer and cannot be opened from here: { $why }
rtools-link-full = { $n } ports lead to that computer already. Take one away under Ports first.
rtools-link-title = Open port { $port } of { $name } here?
rtools-link-desc = This address is on { $name }. With its port mapped, { $here } on this computer leads there. Only this computer can use it.
rtools-link-other = Port { $port } is in use on this computer, so { $local } is used here.
rtools-link-low = Port { $port } is the system’s on this computer, so { $local } is used here.
rtools-link-go = Map and open
rtools-link-failed = Port { $port } could not be opened on this computer.
rtools-link-nobody = Nothing listens on port { $port } of { $name }. Start the program there, then click again.
rtools-link-ours = Port { $port } there is YCode’s own and is not mapped.
rtools-and-more = { $name } and { $n } in all
rtools-putting = Copying to { $name }: { $what }
rtools-getting = Copying to this computer’s downloads: { $what }
rtools-too-many = Too much is being copied already. Try again when some of it is done: { $what }
rtools-there-already = { $n -> 
    [one] A file is there already. What should happen to it?
   *[other] { $n } files are there already. What should happen to them?
}
rtools-not-all = Not everything was copied: { $what }
rtools-put-done = { $n -> 
    [one] Copied to { $name }
   *[other] { $n } files copied to { $name }
}
rtools-get-done = { $n -> 
    [one] Copied to this computer’s downloads
   *[other] { $n } files copied to this computer’s downloads
}
rtools-look = Show
