## The conversation (views/chat.c)

chat-plan = Plan
chat-plan-count = { $done } of { $n }
chat-tool = Tool
chat-thinking = Thinking…
chat-thought = Thought
chat-not-allowed = Not allowed
chat-allowed = Allowed
chat-allow-to = Allow the agent to
# the request card's heading: what kind of thing the agent asks to do
chat-ask-read = Read files
chat-ask-edit = Edit files
chat-ask-search = Search
chat-ask-execute = Terminal
chat-ask-fetch = Network
chat-ask-other = Tool
chat-ask-list = List files
chat-waiting-answer = Waiting for your answer
chat-tools-read = read { $n ->
    [one] { $n } file
   *[other] { $n } files
}
chat-tools-edit = edited { $n ->
    [one] { $n } file
   *[other] { $n } files
}
chat-tools-search = searched { $n ->
    [one] once
   *[other] { $n } times
}
chat-tools-execute = ran { $n ->
    [one] { $n } command
   *[other] { $n } commands
}
chat-tools-fetch = fetched { $n ->
    [one] { $n } page
   *[other] { $n } pages
}
chat-tools-other = used { $n ->
    [one] { $n } tool
   *[other] { $n } tools
}
chat-tools-list = listed { $n ->
    [one] { $n } folder
   *[other] { $n } folders
}
chat-tools-sep = { ", " }
# a tool's row: its verb while it runs and once done, then what it works on
chat-tool-read-now = Reading
chat-tool-read-done = Read
chat-tool-edit-now = Editing
chat-tool-edit-done = Edited
chat-tool-search-now = Searching
chat-tool-search-done = Searched
chat-tool-execute-now = Running
chat-tool-execute-failed = Failed
chat-tool-fetch-now = Fetching
chat-tool-fetch-done = Fetched
chat-tool-list-now = Listing
chat-tool-list-done = Listed
chat-background = { $n ->
    [one] { $n } background task
   *[other] { $n } background tasks
}
chat-background-title = Still running
chat-background-agent = { "Sub-agent: " }
chat-background-ended = { $n ->
    [one] { $n } background task just ended
   *[other] { $n } background tasks just ended
}
chat-background-limit-hours = { $n }h
chat-background-limit-minutes = { $n }m
chat-background-limit-seconds = { $n }s
chat-background-done = Done · { $t }
chat-background-failed = Failed · { $t }
chat-background-timeout = Hit its time limit ({ $t })
chat-background-stopped = You stopped it
chat-background-agent-stopped = The agent stopped it
chat-background-killed = Stopped · { $t }
chat-background-gone = Ended with the agent
chat-background-left = Ended · { $t }
chat-background-stop-confirm = Stop
chat-background-stop-title = Stop this background task?
chat-tool-agent-now = Delegating
chat-tool-agent-done = Delegated
chat-ask-agent = Sub-agent
chat-agent-steps = { $n ->
    [one] { $n } tool
   *[other] { $n } tools
}
chat-tools-agent = delegated { $n ->
    [one] { $n } task
   *[other] { $n } tasks
}
chat-tool-other-now = Calling
chat-tool-other-done = Called
chat-file-added = new file
chat-file-deleted = deleted
chat-file-moved = moved
chat-files-more = { $n } more files
chat-read-show = Show what was read
chat-read-lines = lines { $from }–{ $to }
chat-search-found = { $n } found
chat-diff-cut = Only the start is shown ({ $kb } KB in all): open the turn's changes for the rest.
chat-tool-exit = exit { $n }
chat-tool-interrupted = interrupted
# the empty thread's line; the project's name is marked in it
chat-idle-ask = What should we build in { $project }?
chat-asks-more = { $n } more waiting
chat-question = Question
chat-question-step = { $n } of { $all }
chat-question-other = Other: type your own answer
chat-question-secret = Type your answer (hidden)
chat-question-many = Choose any
chat-question-back = Back
chat-question-next = Next
chat-question-submit = Answer
chat-question-skip = Skip
chat-question-answered = Answered
chat-question-skipped = Not answered
chat-turn = Turn { $n }
chat-turn-changes-tip = What the agent changed in this turn
chat-back = ↺ Back to here
chat-back-tip = Go back to before this message: files and conversation
chat-terminal = Terminal
chat-files-beside = Files beside the conversation
chat-add-project = Add a project
chat-add-project-desc = Pick a folder. Threads run an agent in it.
chat-add-project-action = Add project
chat-start = Start a thread
chat-start-desc = Choose a project to start a new thread with an agent.
chat-starting = Starting the agent…
chat-first-message = Send a message to start the agent in this project.
chat-error = Error
chat-status-idle = Idle
chat-status-starting = Starting
chat-status-translating = Translating
chat-status-running = Running
chat-status-waiting = Waiting for you
chat-status-error = Error
chat-context-tip = Context: { $used } / { $size } tokens ({ $pct }%)
chat-context-cost = Cost of this session: { $cost }
chat-turn-worked = worked { $time }
chat-agents-running = { $n ->
    [one] { $n } sub-agent running
   *[other] { $n } sub-agents running
}
chat-agents-done = { $n ->
    [one] { $n } sub-agent done
   *[other] { $n } sub-agents done
}
chat-agents-count = { $n ->
    [one] { $n } sub-agent
   *[other] { $n } sub-agents
}
chat-agent-tokens = { $n } tokens
chat-agent-earlier = { $n ->
    [one] { $n } earlier step
   *[other] { $n } earlier steps
}
chat-agent-report = Report
chat-agent-finished = Done
chat-agent-failed = Failed
chat-agent-jump = Go to its card in the conversation
chat-agent-open = Open its conversation
chat-agent-nothing = Nothing yet
chat-agent-close = Close the sub-agent's conversation
chat-compacting = Compacting the context…
chat-compacted = Context compacted
chat-compact-failed = Compacting the context failed
chat-compact-manual = asked for
chat-compact-auto = automatic
chat-compact-tokens = { $before } → { $after } tokens
chat-status-compacting = Compacting
chat-compact-now = Compact the context
chat-queued = Queued
chat-queued-report = Goes to the agent when this turn ends
chat-queue-edit = Edit
chat-queue-remove = Remove
chat-queue-send-now = Send now
chat-queue-held = The queue is paused until you say so.
chat-queue-resume = Go on
chat-steered = Steered in
chat-steer-queued = Came too late for that turn: queued
chat-unresponsive = The agent did not stop when asked.
chat-force-stop = Stop it by force
chat-limit-continue = Goes on by itself at { $time }, when the usage limit resets.
chat-net-continue = The connection was lost. Goes on by itself at { $time }.
chat-limit-cancel = Don't
chat-quote = Quote in the message
composer-stashed = { $n ->
    [one] 1 stashed
   *[other] { $n } stashed
}
composer-stash-tip = Drafts put aside with { $platform ->
    [macos] ⌘S
   *[other] Ctrl+S
}: pick one to bring it back
composer-stashed-toast = Draft stashed
chat-idle-import = Import sessions from Claude Code or Codex
composer-switch-to = Switch this thread to
composer-switch-tip = Another agent can take this thread over: your next message brings it the conversation so far
composer-bot-agent-title = Runs on
composer-bot-agent-follow = The bot's agent ({ $agent })
composer-bot-agent-own = This conversation runs on { $agent }: it stays on it when the bot's agent changes
composer-translate-tip = Your messages are translated into this language before they are sent (Settings › Agents › Translation)
chat-worktree-making = Making a worktree on { $branch }; the message goes once it is ready.
chat-worktree-cancel = Cancel
chat-worktree-failed = The worktree could not be made.
chat-worktree-retry = Try again
chat-worktree-in-project = Run in the project folder
chat-worktree-missing = The worktree's folder is gone.
chat-worktree-recreate = Make it again
composer-switch-next = { $agent } takes over with your next message.
composer-direct-named = This agent cannot hand work on: YCode gives this to { $name } directly, as its own thread.
composer-switch-undo = Undo
composer-auto = Allowed by YCode
composer-auto-hint = YCode picks "allow once"
composer-auto-mark = { $mode } · YCode
composer-auto-on = Allowed by YCode
composer-auto-off = YCode asks you
composer-auto-count = YCode allowed { $n } requests in this thread
composer-auto-from-now = Let YCode allow from now on
composer-switch-keep = stays
chat-handoff-show = Show what was sent
chat-handoff-hide = Hide what was sent
chat-sub-running = running
chat-sub-idle = done
chat-sub-stop = Stop it
chat-sub-list = Sub-agents
chat-sub-list-running = { $n } · { $r } running
chat-sub-remove = Remove from the list
chat-sub-clear = Clear finished
chat-sub-clear-tip = Remove the finished sub-agents from the list (their conversations are kept)
chat-driven-count = { $n } handed out
chat-driven-running = { $n } handed out, { $r } running
chat-named-show = What the agent was told
chat-named-hide = Hide what the agent was told
chat-handoff-whole = The whole conversation went with it.
chat-handoff-omitted = { $n ->
    [one] One earlier item was left out; the agent can read it with read_thread.
   *[other] { $n } earlier items were left out; the agent can read them with read_thread.
}
chat-back-fresh = ↺ Back to here (new session)
chat-back-fresh-tip = Go back to before this message in a new session: the agent cannot rewind this far itself, so it starts again with the conversation up to here and loses what it had in mind
chat-report-from = From YCode: a report of a thread this one started
chat-find = Find in this conversation
chat-find-prev = Previous
chat-find-next = Next
chat-find-close = Close
chat-background-output = Show the whole command and its output
chat-background-stop = Stop it
chat-background-no-output = No output yet.
chat-worktree-setup-failed = The worktree is made, but its setup command failed. The message waits.
chat-worktree-setup-again = Run the setup again
chat-worktree-setup-skip = Go on without it
chat-answered-by = { $name } answers
chat-its-agent = Its agent
chat-driven-by = Driven by “{ $name }”: say it there.
chat-driven-open = Open it
chat-take-over = Take over
chat-sent-out = { $n } sent out
chat-sent-running = { $n } running
chat-send-direct = Send it to them directly
chat-sent-card = Sent out
chat-sent-waiting = waiting for you
chat-sent-turns = { $n ->
    [one] 1 turn
   *[other] { $n } turns
}
# a quote at the top of a sent message (composer.c's quotes): go to the reply it came from, all of it, less
chat-quote-jump = Go to the reply it quotes
chat-quote-more = Show all
chat-quote-less = Show less
# the round button over a conversation scrolled up: back to its end
chat-to-end = To the latest
# J60: a message from another thread drawn as a card: who sent it and what kind it is
chat-card-report = Report
chat-card-task = Task
chat-card-more = More work
chat-card-taken = Taken over
chat-card-from = From “{ $name }”
chat-card-end-done = Done
chat-card-end-error = Ended with an error
chat-card-end-stopped = Stopped
chat-card-end-waiting = Waiting for you
chat-card-context = context { $used } of { $size }
chat-card-files = { $n ->
    [one] { $n } file changed
   *[other] { $n } files changed
}
chat-card-branch = branch { $name }
chat-card-more-text = Show all
chat-card-less-text = Show less
chat-card-cut = Cut here ({ $size } in all): its conversation has the rest
chat-card-raw = What the agent was sent
chat-card-open-from = Open “{ $name }”
chat-card-continue = Go on after a restart
chat-card-interrupted = Cut off when YCode quit
# J50: under the note of a turn cut off when ycode quit
chat-continue = Continue
chat-account-go-on = Go on with this account
# J54: what the agents spent (the title bar's context, a report's card)
chat-context-spent = This thread in all: { $n } tokens{ $cost }
chat-context-kids = The threads it handed out, in all: { $n } tokens{ $cost }
chat-card-spent = { $n } tokens
chat-card-spent-usd = { $n } tokens · { $cost }
chat-card-in-all = { $n } in all
# J53: the person may talk to a thread another drives; one taken over may be given back
chat-driven-by-talk = Driven by “{ $name }”: what you say here, it hears too.
chat-taken-from = You took this over from “{ $name }”.
chat-give-back = Give it back
chat-card-said = The person said
chat-card-back = Given back
chat-card-progress = Progress
chat-card-ask = Asks you
chat-card-look = What those it sent found
chat-card-left = Still to be decided on the list
chat-card-merged = In the main branch
chat-card-ended = Background task
chat-card-end-late = Ran out of time
chat-card-end-failed = Failed
chat-card-no-output = It printed nothing.
chat-card-item = See it on the list
chat-card-dirty = { $n ->
    [one] { $n } file not committed
   *[other] { $n } files not committed
}
chat-card-ahead = { $n ->
    [one] { $n } commit on its branch
   *[other] { $n } commits on its branch
}
chat-card-git-late = changes not counted in time
# a reply's translation (docs/design/agent/translation.md)
chat-translate = Translate
chat-translate-stop = Stop translating
chat-translate-show = Show the translation
chat-translate-hide = Hide the translation
chat-translate-retry-tip = The translation failed: try again
chat-translation-head = Translation · { $lang }
chat-translate-failed = The translation failed
chat-translate-retry = Try again
chat-translate-cut = The reply is long: only its beginning was translated.
# a selection translated in a popover (translation-select.md)
seltr-cut = The selection is long: only its first 8 KB were translated.
seltr-sent = Sent to { $name }
seltr-sent-host = Sent to { $name } ({ $host })
seltr-confirm = The selected text will be sent to { $name } ({ $host }) to be translated. Text in the editor or a terminal may hold keys or code you keep to yourself.
seltr-confirm-yes = Translate
# a message of yours translated before it was sent (docs/design/agent/translation-send.md)
chat-sent-translating = Translating into { $lang }…
chat-sent-translated = Sent in { $lang }
chat-sent-head = Sent to the agent · { $lang }
chat-sent-failed = The translation failed: the message has not been sent
chat-sent-retry = Try again
chat-sent-original = Send as written
chat-sent-as-written = Not translated: sent as written
composer-role = Role
composer-roles = Roles
composer-bot = Bot
composer-bots = Bots
composer-bot-goes = A new conversation with it

# plan 25: ycode's own tools' rows (views/ownrow.c)
chat-own-read-now = Reading the conversation
chat-own-read-done = Read the conversation
chat-own-read-fail = Could not read the conversation:
chat-own-start-now = Sending out
chat-own-start-done = Sent out
chat-own-start-fail = Could not send it out:
chat-own-send-now = Writing to “{ $name }”:
chat-own-send-done = Wrote to “{ $name }”:
chat-own-send-fail = Could not write to “{ $name }”:
chat-own-wait-now = Waiting for
chat-own-wait-done = Waited for
chat-own-wait-fail = Could not wait for it:
chat-own-stop-now = Stopping
chat-own-stop-done = Stopped
chat-own-stop-fail = Could not stop it:
chat-own-tell-now = Telling “{ $name }”:
chat-own-tell-done = Told “{ $name }”:
chat-own-tell-fail = Could not tell the one it works for:
chat-own-threads-now = Listing the conversations
chat-own-threads-done = { $n ->
    [one] Listed { $n } conversation
   *[other] Listed { $n } conversations
}
chat-own-threads-fail = Could not list the conversations:
chat-own-roles-now = Looking at who takes work
chat-own-roles-done = Looked at who takes work ({ $n })
chat-own-roles-fail = Could not look at who takes work:
chat-own-projects-now = Listing the projects
chat-own-projects-done = { $n ->
    [one] Listed { $n } project
   *[other] Listed { $n } projects
}
chat-own-projects-fail = Could not list the projects:
chat-own-search-now = Searching the conversations:
chat-own-search-done = Searched the conversations:
chat-own-search-fail = Could not search the conversations:
chat-own-search-found = { $n ->
    [0] nothing found
    [one] { $n } place
   *[other] { $n } places
}
chat-own-worktree-now = Making a worktree
chat-own-worktree-done = Made a worktree
chat-own-worktree-fail = Could not make the worktree:
chat-own-look-now = { $n ->
    [one] Sent one to find out:
   *[other] Sent { $n } to find out
}
chat-own-look-done = { $n ->
    [one] Sent one to find out:
   *[other] Sent { $n } to find out
}
chat-own-look-fail = Could not send anyone to find out:
chat-own-look-back = { $n } back
chat-own-look-not = { $n } without an answer
chat-own-look-not-one = no answer
chat-own-look-waits = waiting its turn
chat-own-look-web = on the web
# the list of work: what was done of it most of all; the one's title follows when it is one
# the turns a project's list of work woke its main conversation for, one after another, as a row
chat-woke-now = { $n ->
    [0] Looking at the list
    [one] Looking at { $n } item
   *[other] Looking at { $n } items
}
chat-woke-now-one = Looking at “{ $title }”
chat-woke-before = { $n } looked at
# what: what became of them, chat-woke-passed and those after it
chat-woke-n = { $n ->
    [one] Looked at { $n } item: { $what }
   *[other] Looked at { $n } items: { $what }
}
chat-woke-one = Looked at “{ $title }”: { $what }
chat-woke-left = Reminded: something on the list is still undecided
chat-woke-passed = { $how ->
    [one] passed
    [all] all passed
   *[some] { $n } passed
}
chat-woke-back = { $how ->
    [one] returned
    [all] all returned
   *[some] { $n } returned
}
chat-woke-off = { $how ->
    [one] dropped
    [all] all dropped
   *[some] { $n } dropped
}
chat-woke-undecided = { $how ->
    [one] not decided
    [all] none decided
   *[some] { $n } not decided
}
chat-own-worklist-now = Looking at the list
chat-own-worklist-done = Looked at the list
chat-own-worklist-one = Looked on the list at
chat-own-worklist-fail = Could not look at the list:
chat-own-steps-now = Saying how far it is
chat-own-steps-done = All steps done
chat-own-steps-at = Now at
chat-own-steps-fail = The steps were not taken:
chat-own-task-now = Starting in the background:
chat-own-task-done = Put in the background:
chat-own-task-ran = Ran in the background:
chat-own-task-broke = Failed in the background:
chat-own-task-fail = Could not run it in the background:
chat-own-tasks-now = Looking at its background tasks
chat-own-tasks-done = Looked at its background tasks
chat-own-tasks-one = Looked at the background task:
chat-own-tasks-on = still running
chat-own-tasks-fail = Could not look at the background task:
chat-own-work-now = Changing the list
chat-own-work-done = Changed the list
chat-own-work-fail = The list was not changed:
chat-own-work-add = { $n ->
    [one] Added to the list:
   *[other] Added { $n } to the list
}
chat-own-work-return = { $n ->
    [one] Returned:
   *[other] Returned { $n }
}
chat-own-work-pass = { $n ->
    [one] Passed:
   *[other] Passed { $n }
}
chat-own-work-merge = { $n ->
    [one] To be merged:
   *[other] { $n } to be merged
}
chat-own-work-again = { $n ->
    [one] Started again:
   *[other] Started { $n } again
}
chat-own-work-start = { $n ->
    [one] Put first:
   *[other] Put { $n } first
}
chat-own-work-change = { $n ->
    [one] Changed on the list:
   *[other] Changed { $n } on the list
}
chat-own-work-drop = { $n ->
    [one] Dropped:
   *[other] Dropped { $n }
}
chat-own-work-decide = { $n ->
    [one] Decided for you:
   *[other] Decided { $n } things for you
}
chat-own-work-stop = Stopped the list
chat-own-work-go = Let the list go on
chat-own-work-hand = Set the list to go by hand
chat-own-work-auto = Set the list to go by itself
chat-own-work-more = { $n ->
    [one] { $n } other change
   *[other] { $n } other changes
}
chat-own-ssh-hosts-now = Listing the servers
chat-own-ssh-hosts-done = { $n ->
    [one] Listed { $n } server
   *[other] Listed { $n } servers
}
chat-own-ssh-hosts-fail = Could not list the servers:
chat-own-ssh-input-now = Typing into “{ $name }”:
chat-own-ssh-input-done = Typed into “{ $name }”:
chat-own-ssh-input-fail = Could not type into “{ $name }”:
chat-own-ssh-output-now = Reading the output of
chat-own-ssh-output-done = Read the output of
chat-own-ssh-output-fail = Could not read its output:
chat-own-ssh-list-now = Listing
chat-own-ssh-list-done = Listed
chat-own-ssh-list-fail = Could not list { $name }:
chat-own-ssh-get-now = Fetching from { $name }
chat-own-ssh-get-done = Fetched from { $name }
chat-own-ssh-get-fail = Could not fetch from { $name }:
chat-own-ssh-put-now = Sending to { $name }
chat-own-ssh-put-done = Sent to { $name }
chat-own-ssh-put-fail = Could not send to { $name }:
chat-own-ssh-entries = { $n ->
    [one] { $n } entry
   *[other] { $n } entries
}
chat-own-ssh-on = Went on in the background
chat-own-ssh-gone = A server since deleted
chat-own-ssh-file = Open the file
chat-own-ssh-folder = Open that folder on the server
chat-own-ssh-log = Activity
chat-own-to-origin = Go to “{ $name }”, which sent it out
chat-own-autos-now = Looking at its automations
chat-own-autos-done = Looked at its automations
chat-own-autos-fail = Couldn't look at its automations:
chat-own-auto-new-now = Making an automation
chat-own-auto-new-done = Made an automation
chat-own-auto-new-fail = Couldn't make an automation:
chat-own-auto-new-ask = Asked to make an automation
chat-own-auto-change-now = Changing an automation
chat-own-auto-change-done = Changed an automation
chat-own-auto-change-fail = Couldn't change an automation:
chat-own-auto-change-ask = Asked to change an automation
chat-own-auto-delete-now = Deleting an automation
chat-own-auto-delete-done = Deleted an automation
chat-own-auto-delete-fail = Couldn't delete an automation:
chat-own-auto-delete-ask = Asked to delete an automation
chat-own-ask-now = Asking you
chat-own-ask-done = Asked you
chat-own-ask-fail = Couldn't ask you:
chat-own-purpose-now = Writing who it is
chat-own-purpose-done = Wrote who it is
chat-own-purpose-fail = Couldn't write who it is:
chat-own-purpose-ask = Asked to change who it is
chat-own-remember-now = Remembering
chat-own-remember-done = Remembered
chat-own-remember-fail = Couldn't remember it:
chat-own-remember-ask = Asked to remember
chat-own-forget-now = Forgetting
chat-own-forget-done = Forgot
chat-own-forget-fail = Couldn't forget it:
chat-own-intro-now = Noting what a project is
chat-own-intro-done = Noted what a project is
chat-own-intro-fail = Couldn't note what the project is:
chat-own-reply-now = Replying on { $name }
chat-own-reply-done = Replied on { $name }
chat-own-reply-fail = Couldn't reply:
chat-own-reply-there = the channel
chat-own-to-memory = Its memory
chat-own-to-autos = Its automations
chat-own-to-bot = Its settings
chat-own-nth = conversation { $n }
chat-own-gone = That conversation was deleted
chat-own-close = Close the conversation beside
chat-own-more = { $n ->
    [one] { $n } more in the raw output
   *[other] { $n } more in the raw output
}
chat-own-raw = Raw output
chat-own-end-late = Still at work
chat-own-open-main = Open in the main column
chat-own-sent-many = Sent out { $n } conversations
chat-own-making = making its worktree
chat-own-changes = Changes
chat-own-stop = Stop

# a call of ycode's own tools asked about: what it is, then its arguments
chat-own-ask-about = { $what }: { $name }
chat-own-ask-read = Read another conversation
chat-own-ask-start = Send work to a new conversation
chat-own-ask-send = Write to another conversation
chat-own-ask-wait = Wait for another conversation
chat-own-ask-stop = Stop another conversation
chat-own-ask-tell = Tell the conversation it works for
chat-own-ask-threads = List the conversations
chat-own-ask-roles = Look at who takes work
chat-own-ask-projects = List the projects
chat-own-ask-search = Search the conversations
chat-own-ask-worktree = Make a worktree
chat-own-ask-look = Send agents to find something out
chat-own-ask-look-code = In the code
chat-own-ask-look-web = On the web
chat-own-ask-worklist = Look at the list of work
chat-own-ask-work = Change the list of work
chat-own-ask-steps = Say how far it is
chat-own-ask-run = Run a command in the background
chat-own-ask-tasks = Look at its background tasks
chat-own-ask-what = What
chat-own-ask-command = Command
chat-own-ask-every = Run again every
chat-own-ask-seconds = { $n } s, until it exits with 0
chat-own-ask-limit = At most
chat-own-ask-minutes = { $n } min
chat-own-ask-other = Use YCode’s { $name }
chat-own-ask-who = Who
chat-own-ask-mode = Permissions
chat-own-ask-mode-same = the same as this conversation’s
chat-own-ask-where = Where
chat-own-ask-where-new = a new worktree of its own
chat-own-ask-where-folder = the project’s folder
chat-own-ask-where-role = as the role is set
chat-own-ask-thread = Conversation
chat-own-ask-task = Task
chat-own-ask-message = Message
chat-own-ask-project = Project
chat-own-ask-notify = Reports back
chat-own-ask-steer = Into the running turn
chat-own-ask-reply-to = Answers question
chat-own-ask-branch = Branch
chat-own-ask-base = Starts from
chat-own-ask-base-now = { $branch }, as it is now
chat-own-ask-base-head = the last commit of its folder
chat-own-ask-carry = Uncommitted changes
chat-own-ask-carry-yes = copied into it
chat-own-ask-carry-no = not taken along
chat-own-ask-setup = Setup
chat-own-ask-setup-runs = runs there: { $command }
chat-own-ask-setup-not = does not run, you have not agreed to it: { $command }
chat-own-ask-then = The agent goes into this folder once it is made, without asking again.
chat-own-ask-yes = yes
chat-own-ask-no = no
chat-own-ask-all = Arguments
chat-own-ask-cut = Only the beginning is shown here; the whole request is too long.
