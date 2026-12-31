## The list of work: what a project has to do, kept by its main conversation (ui/leads.c, views/leadpanel.c and those it names)

lead-title = List of work
lead-open = Open the list of work
lead-close = Put it away
lead-tab-log = Record
lead-back = Back to the list
lead-settings = List settings
lead-stop = Stop
lead-go-on = Go on
lead-auto-item = Goes on by itself
lead-stopped-by-you = You stopped it. What is being done is finished; nothing new is started.
lead-by-hand-says = What you start is done, nothing else
lead-first-message = Goes on by itself once you have sent the first message
lead-waits-n = { $n } for you
# where a list is only named: the main conversation's row, a notification
lead-waits-in = { $n } on its list for you
lead-row-doing = { $n } running
lead-row-stopped = Stopped
lead-row-error = Error
lead-note-more = { $n } for you in all
lead-note-rests = { $project }: the list has come to its end
lead-note-over = Everything on it is done.
lead-note-left = The { $n } left go on once you decide about them.

## Without a main conversation

lead-no-keeper-title = No main conversation yet
lead-no-keeper-says = Tell it what you want done: it puts it here, orders it, has it done one after another and looks at what comes back.
lead-make-keeper = Start a main conversation
lead-draft = New main conversation
lead-draft-says = Tell it what you want done: it puts it on the list, orders it, and has it done one after another.
lead-keeper-cannot = { $agent } cannot be the main conversation: it takes no tools of YCode's. Choose another agent.
lead-tools-off = “Let agents use other threads” is off in the settings: the main conversation needs it for the list. Turn it on first.

## Its parts

lead-yours = For you
lead-merge = Merge
lead-merge-all = Merge all
lead-merge-now = Merge it now
lead-merge-anyway = Merge it anyway
lead-ready = Done
lead-doing = Being done
lead-next = Next
lead-ideas = Not decided
lead-later = Not for now
lead-over = Over
lead-not-over = Not over
lead-more = { $n } more
lead-left-out = { $n } more are on it, too many to show at once
lead-older = { $n } earlier ones
lead-older-find = { $n } earlier ones: use the field above
lead-idle-stopped = The list is stopped.
lead-idle-yours = All wait for what is above.
lead-idle-none = Nothing is being done now.
lead-find = Find in the list
lead-find-none = Nothing has “{ $q }” in it.
lead-none = Nothing here yet
lead-none-says = Tell the main conversation what you want done: it puts it here, and has it done one after another.
lead-none-hand = Add one below. It is done once you press Start.
lead-add = Add one…
lead-add-in = Which project it is for

## What one waits for

lead-w-after = After “{ $title }”
lead-w-clash = After “{ $title }”, which may change the same files
lead-w-pile = { $n } that are done wait to be looked at first
lead-w-room = As soon as there is room
lead-w-crowd = As many agents are at work in all projects as may ({ $n }): it starts when a place is free
lead-w-start = Waits for you to start it
lead-w-later = Not for now
lead-w-pause = The list is stopped
lead-w-now = About to start
lead-w-tree = Its worktree is being made
lead-w-limit = At the usage limit; it goes on by itself after that
lead-w-net = The connection was lost; it goes on by itself in a while
lead-w-work = Being done
lead-w-fixing = What was wrong is being put right
lead-w-judge-lead = Done; the main conversation looks at it
lead-w-judge = Done, for you to look at
lead-w-stuck-lead = Stuck; the main conversation looks at it
lead-w-stuck = Stuck
lead-w-gone = What it waited for was dropped
lead-w-yes = Waits for your yes
lead-w-look = Done; for you to look at
lead-w-merge = Done; not in the main branch yet
lead-w-land = Being merged into the main branch
lead-w-busy = To be merged once nothing is at work in the project’s folder
lead-w-lands = After “{ $title }” is merged
lead-w-catch = The main branch has moved; it is checking that its work still holds
lead-w-unmerged = Not merged
lead-w-held = Waits for your word
lead-w-taken = You took it over
lead-w-permit = Waits for you to allow something
lead-w-stopped = You stopped it
lead-w-command = Waits for you to allow a command
lead-s-merged = In the main branch
lead-s-dropped = Dropped
lead-s-undone = Taken back
lead-found = Found by an agent

## A card

lead-stuck = It is stuck
lead-stuck-lead = The main conversation has no way out of it either.
lead-again = Try again
lead-swap = Someone else…
lead-drop = Drop it
lead-gone = Still to be done?
lead-gone-says = “{ $title }”, which it waited for, was dropped.
lead-gone-one = What it waited for was dropped.
lead-anyway = Do it all the same
lead-give-back = Give it back
lead-open-thread = Open its conversation
lead-done-look = Done, for you to look at
lead-fine = Fine
lead-see-changes = See the changes
lead-loose = It has not committed anything, so there is nothing to merge. Tell it below what to do.
lead-silent = The main conversation was asked twice and said nothing of it.
lead-command = Before it begins, this command sets its worktree up
lead-allow = Allow
lead-halted = You stopped it
lead-resume = Let it go on
lead-resume-words = Go on with it.
lead-held = It waits for your word
lead-held-says = Before you handed it over, you told it to wait.
lead-start = Start
lead-put-off = Leave it
lead-idea-holds = An agent’s idea; “{ $title }” waits for it
lead-yes = Do it
lead-no = Do not
lead-holds = “{ $title }” waits for it to be in the main branch
lead-looked-holds = “{ $title }” waits for you to look at it
lead-merged = It is there already
lead-unmerged-goes = It is merged by itself once that is over.
lead-broken = Three in a row got stuck
lead-broken-says = So nothing new is started. See what it is, then go on.
lead-send = Send

## A row's buttons and menu

lead-now = Do it now
lead-now-tip = Do it now: before the others
lead-up = One up
lead-down = One down
lead-not-now = Not for now
lead-put-back = Put it back

## In its conversations (views/workhead.c)

lead-main = main conversation
lead-to-main = Back to the main conversation
lead-about = Goal and progress
lead-elsewhere = Another conversation does this now.
lead-say-main = Tell the main conversation what you want, or ask it
lead-say-to = Say something about “{ $title }”…

## One of them

lead-said = What you said
lead-said-tip = To that message
lead-from = Where it comes from
lead-from-agent = An agent found it on the way.
lead-from-agreed = An agent found it on the way; you said yes.
lead-from-handed = A conversation of yours, handed over.
lead-done-when = Done when
lead-brief = To know for it
lead-report = What it said at the end
lead-watch = To keep in mind
lead-decided = Decided for you
lead-undo-how = To change it back: { $how }
lead-change = Change it…
lead-files = { $n ->
    [one] { $n } file changed
   *[other] { $n } files changed
}
lead-files-more = { $n } more
lead-waits-for = After
lead-behind = Waiting for it
lead-steps = Steps
lead-went = How it went
lead-doer = Who does it
lead-doer-tokens = { $n } tokens
lead-take-over = Take it over
lead-halt = Stop
lead-want-again = Wanted again
lead-gone-item = There is no such item any more.
lead-whole = Show all of it

## Changing what was decided, who does it

lead-change-title = Change what was decided
lead-change-want = What you want
lead-change-hint = Empty: not so, change it back
lead-change-note = It becomes the first item of the list.
lead-change-ok = Add it first
lead-change-back = Not so: “{ $what }”. Change it back.
lead-change-to = Not “{ $what }” but: { $want }
lead-swap-title = Someone else does it
lead-swap-says = “{ $title }”. What was tried, and what was wrong with it, is handed on with it.
lead-who-choose = Choose one
lead-swap-agents = Agents
lead-swap-roles = Roles
lead-swap-ok = Hand it on

## The record

lead-week = This week
lead-week-of = The week of { $day }
lead-week-before = The week before
lead-week-after = The week after
lead-n-done = done
lead-n-said = times you spoke, for each
lead-n-waited = you were waited for (median)
lead-n-minutes = { $n } min
lead-n-hours = { $n } h
lead-n-returned = sent back
lead-n-tokens = tokens
lead-n-lead = of them the main conversation’s
lead-log-all = All
lead-log-decided = Decided for you { $n }
lead-log-none = Nothing yet.
lead-log-more = { $n } earlier ones
# what happened, then with which one, or what there is to say of it
lead-l-says = { $what }: { $more }
lead-l-added = Added
lead-l-found = An agent found it
lead-l-handed = Handed over
lead-l-yes = You said yes to it
lead-l-later = Put off
lead-l-ready = Not put off any more
lead-l-go = To be done now
lead-l-started = Begun
lead-l-back = Back
lead-l-stuck = Stuck
lead-l-stopped = You stopped it
lead-l-again = From the start again, by another
lead-l-passed = Fine
lead-l-passed-you = You said it is fine
lead-l-returned = Sent back
lead-l-returned-you = You said what is wrong
lead-l-looked = You looked at it
lead-l-merged = In the main branch
lead-l-brought = What is new in the main branch was brought in first
lead-l-brought-n = { $n ->
    [one] { $n } commit
   *[other] { $n } commits
}
lead-l-brought-conflicts = { $n } commits, { $files } files in conflict
lead-l-holds = It still holds, and is merged
lead-l-dropped = Dropped
lead-l-undone = Taken back
lead-l-decided = Decided for you
lead-l-changed = Changed
lead-l-taken = You took it over
lead-l-given = You gave it back
lead-l-spoke = You said to it
lead-l-agreed = You allowed
lead-l-keeper = Another main conversation
lead-l-keeper-none = No main conversation any more
lead-l-by-hand = By hand from here on
lead-l-automatic = Automatic from here on
lead-l-urged = It had committed nothing; it was told to
lead-l-nudged = The main conversation was asked once more
lead-l-silent = The main conversation said nothing of it: yours to look at
lead-l-more = More was said after it was finished
lead-l-held = It waits, as you had told it to
lead-l-pause = You stopped the list
lead-l-goes = The list goes on
lead-l-broken = Three in a row got stuck: the list stopped

## Its settings

lead-s-how = How it is done
lead-s-together = At the same time
lead-s-together-says = Those that may change the same files are still done one after another
lead-s-together-less = One fewer
lead-s-together-more = One more
lead-s-together-bad = A whole number from 1 to { $most }
lead-s-together-most = { $most } at most: that is what it is now
lead-s-together-raised = “Threads agents start, working at once”, for all projects together, is { $n } now too
lead-s-together-short = Not { $want } yet: “Threads agents start, working at once”, for all projects together, is { $n }
lead-s-together-raise = Raise it to { $want }
lead-s-lands = Merge by itself
lead-s-lands-says = What the main conversation passes goes straight into the local main branch; what you are to look at waits for you. Nothing is pushed
lead-s-who = Who does it
lead-s-who-says = The main conversation may say otherwise for one of them
lead-s-who-same = As you start your own ({ $agent })
lead-s-access = Permissions
lead-s-access-same = As you start your own
lead-s-access-own = As you start your own ({ $mode })
lead-s-access-full = It does not stop to ask you
lead-s-access-asks = It stops to ask you, and goes no further until you answer
lead-s-keeper = Main conversation
lead-s-keeper-says = It grew long, or you want another agent: the list stays as it is
lead-s-keeper-swap = Another conversation takes over
lead-s-keeper-none = None yet
lead-s-keeper-none-says = With one, the list goes on by itself
lead-s-keeper-make = Start one

## Handing a conversation over

lead-keep-item = Make it the main conversation
lead-hand-item = Hand over to the main conversation
lead-hand-item-in = Hand over to the main conversation of “{ $name }”
lead-hand-title = Hand over “{ $title }”
lead-hand-dirty = It changed files in the project’s folder that are not committed. They would be left behind: commit them first.
lead-hand-maybe = These files in the project’s folder changed while it was at work, and are not committed. If they are its doing they would be left behind.
lead-hand-files-more = { $n } more files
lead-hand-anyway = Not its doing: hand it over
lead-hand-held = The last you told it was to wait:
lead-hand-held-says = Does it begin now, or wait for your word?
lead-hand-close = All right
lead-hand-now = Begin now
lead-hand-wait = Not yet
lead-hand-ok = Handed over: “{ $title }”

## What was asked could not be done

lead-no-now = It is past that already
lead-no-gone = That is not there any more
lead-no-full = The list is full: finish or drop some first
lead-no-who = There is no such agent or role any more
lead-no-keeper = That conversation cannot be the main one, nor an item of the list
lead-no-bad = That could not be understood
lead-no-word = That did not get there. Send it again once it is connected
