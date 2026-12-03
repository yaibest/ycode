## Dialogs (actions.c)

dialog-add-project = Add a project folder
dialog-trust-title = Trust this folder?
dialog-trust-desc = Agents you run here can read and change its files and run commands. They may also start hooks and MCP servers configured inside the folder without asking. Add it only if you trust its contents.
dialog-trust-ok = Trust and add
dialog-remove-project-title = Remove project?
dialog-remove-project-desc = Its threads are deleted from ycode. Files in the folder are not touched.
dialog-trash-title = Move this file to the { $platform ->
    [windows] Recycle Bin
   *[other] Trash
}?
dialog-trash-desc = It is not in git: the { $platform ->
    [windows] Recycle Bin
   *[other] Trash
} is the only place it will be.
dialog-discard-title = Discard the changes?
dialog-discard-desc = The file goes back to its last commit, in the staging area too. This cannot be undone.
dialog-rename-thread = Rename thread
dialog-revert-title = Revert to here?
dialog-revert-desc-turn = The files go back to how they were after that turn, and the agent forgets the conversation after that point. Later messages are removed. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
dialog-revert-desc-start = The files go back to how they were before the first message, and the agent forgets the conversation after that point. Later messages are removed. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
dialog-revert-ok = Revert
dialog-revert-keep = Keep the files
import-title = Import sessions
import-desc = Sessions Claude Code and Codex kept on this computer. One imported shows here with its conversation, and your next message goes on with it.
import-search = Search by title or folder
import-one = Import
import-open = Open
import-none = No sessions found
import-none-desc = Claude Code keeps them in ~/.claude/projects, Codex in ~/.codex/sessions.
import-no-match = Nothing matches.
dialog-quit-all-title = Quit completely?
dialog-quit-all-desc = { $n ->
    [one] 1 thread is still working. Quitting completely ends its agent and every terminal.
   *[other] { $n } threads are still working. Quitting completely ends their agents and every terminal.
} Closing the window instead lets them go on in the background.
dialog-quit-all-ok = Quit completely
dialog-revert-fresh-desc-turn = The files go back to how they were after that turn and later messages are removed. The agent cannot rewind itself this far, so its next message starts a new session that is given the conversation up to here; what it had in mind beyond that is lost. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
dialog-revert-fresh-desc-start = The files go back to how they were before the first message and every message is removed. The agent starts a new session with the next message. The message comes back to the composer, to edit and send again. "Keep the files" leaves the files as they are now.
dialog-stop-title = Stop this thread?
dialog-stop-desc = Threads its agent started are still working:
dialog-stop-children = Stop them too
dialog-stop-ok = Stop
dialog-revert-since = { $n ->
    [one] A file in this folder was changed after this thread's last turn (by you or another thread). Putting the files back would undo that too.
   *[other] { $n } files in this folder were changed after this thread's last turn (by you or another thread). Putting the files back would undo that too.
}
dialog-revert-other-runs = Another thread is working in this folder: only the conversation goes back; the files stay as they are.
bot-new-title = New bot
bot-new-desc = A bot with a home of its own: a folder, a memory, automations. You ask it in its home's threads; it remembers in its MEMORY.md.
bot-name = Name
bot-name-hint = Daily report
bot-agent = Agent
bot-no-agents = No agent is installed.
bot-soul = Who it is
bot-soul-hint = A few sentences: what it does, how it answers. They go to the agent as its system prompt.
bot-create = Create
bot-autos-title = { $name }: automations
bot-autos-desc = Each one asks the bot something on a schedule, in a new thread in its folder. One that falls due while ycode is closed or the computer sleeps runs once when it can, within its grace; after that it is missed.
bot-paused = Paused (no automation runs)
bot-no-autos = No automations yet.
bot-auto-add = Add an automation
bot-auto-line = { $schedule } · next { $next }
bot-off = off
bot-run-now = Run now
bot-auto-edit = Edit
bot-runs = Recent runs
bot-run-open = Open
bot-run-running = Running
bot-run-done = Done
bot-run-failed = Failed
bot-run-missed = Missed
bot-run-skipped = Skipped
bot-run-unknown = Outcome unknown
bot-run-limited = Over the hour's limit
bot-auto-name = Name
bot-auto-name-hint = Morning summary
bot-auto-prompt = What to ask
bot-auto-prompt-hint = Summarize what changed in my projects yesterday.
bot-auto-when = When
bot-every-hour = Every hour
bot-every-day = Every day at
bot-weekdays = Weekdays at
bot-every-week = Every week on
bot-custom = Custom (cron)
bot-cron-help = Five fields: minute hour day-of-month month day-of-week, in this computer's time zone. For example 30 8 * * 1-5 is 8:30 on weekdays.
bot-sun = Sunday
bot-mon = Monday
bot-tue = Tuesday
bot-wed = Wednesday
bot-thu = Thursday
bot-fri = Friday
bot-sat = Saturday
bot-auto-grace = Catch up a missed one within (hours)
bot-auto-check = Check first (optional)
bot-auto-check-hint = A shell command in the bot's folder; not 0 skips the run
bot-auto-save = Save
dialog-setup-title = Run this project's setup in the new worktree?
dialog-setup-desc = Its .ycode/run.json asks for this command to run in each new worktree before the agent starts. It comes from the repository: run it only if you trust it. Your answer is kept until the command changes.
dialog-setup-run = Run it
dialog-setup-skip = Create without it
bot-edit-role = Edit the bot…
role-home-memory = Memory…
role-home-memory-n = Memory… ({ $n } to confirm)
botmem-title = { $name }: memory
botmem-desc = Its MEMORY.md as ycode keeps it: lines taken out are put back after each turn; rules, preferences and decisions are yours; what others told it is marked, and the rules they asked for wait for you.
botmem-pending-n = { $n } waiting for you
botmem-take = Take
botmem-drop = Drop
botmem-facts-n = Lines ({ $n })
botmem-none = Nothing remembered yet.
botmem-more = MEMORY.md has more lines than are kept: the ones past 2000 (or 256 KB) are not looked after.
botmem-history = Changes
botmem-undo = Undo
botmem-undone = undone
botmem-edit = Edit
botmem-forget = Forget
botmem-save = Save
botmem-close = Close
botmem-by-owner = You
botmem-by-bot = It, when you asked
botmem-by-auto = An automation
botmem-by-agent = Another thread
botmem-by-undo = Undo
botmem-by-tidy = Tidying up
botmem-by-channel = A channel
botmem-by-cut = A turn cut off
botmem-kind-rule = Rule
botmem-kind-prefers = Prefers
botmem-kind-decided = Decided
botmem-kind-lesson = Lesson
botmem-kind-fact = Fact
botmem-kind-none = Note
botmem-from = from { $from }
botmem-tidy-nightly = Tidy it up each night (at 4): repeated and outdated lines out, yours kept
botmem-tidy-now = Tidy up now
botmem-tidying = Tidying up…
