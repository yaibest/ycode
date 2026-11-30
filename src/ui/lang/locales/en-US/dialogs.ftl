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
