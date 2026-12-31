// A thread's worktree (docs/search-git-terminal.md "工作树"; plan 17 D6): what the window's worktree block, review bar and
// delete dialog do. Over the composer while it is made or when it could not be (retry, run in the project's folder
// instead, made again, its setup again or skipped); in the ⋮ menu, its work applied into the project's folder (with its
// uncommitted changes or not), updated to its base, a merge left with conflicts handed to the agent or taken back;
// deleting the thread asks what goes with it (RK_WTSUMMARY).
package best.yai.ycode.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Warning
import androidx.compose.material.icons.outlined.AutoFixHigh
import androidx.compose.material.icons.outlined.Download
import androidx.compose.material.icons.outlined.DownloadForOffline
import androidx.compose.material.icons.outlined.MergeType
import androidx.compose.material.icons.outlined.Undo
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText

/** the line over the composer while its worktree is not ready */
@Composable
fun WorktreeBanner(thread: Long, t: J) {
    val y = Y.c
    val state = t["wt"]["state"].s
    if (state !in listOf("preparing", "failed", "missing", "setup_failed")) return
    val on = linked()
    fun act(what: String) = Client.cmd("op" to "worktree", "thread" to thread, "do" to what)
    Column(Modifier.padding(horizontal = Space.card).padding(bottom = 6.dp).fillMaxWidth().clip(RoundedCornerShape(18.dp)).background(y.bubble).padding(14.dp)
        .testTag("wt-banner"), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            if (state == "preparing") CircularProgressIndicator(Modifier.size(16.dp), strokeWidth = 2.dp) else Icon(Icons.Filled.Warning, null, tint = y.wait, modifier = Modifier.size(18.dp))
            Spacer(Modifier.width(8.dp))
            Text(when (state) {
                "preparing" -> L("chat-worktree-making", "branch" to (t["branch"].str ?: t["worktree_name"].s))
                "failed" -> L("chat-worktree-failed")
                "missing" -> L("chat-worktree-missing")
                else -> L("chat-worktree-setup-failed")
            }, style = MaterialTheme.typography.bodySmall, color = y.ink)
        }
        t["wt"]["error"].str?.takeIf { it.isNotEmpty() && state != "preparing" }?.let {
            Text(it, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.dim, maxLines = 4, overflow = TextOverflow.Ellipsis)
        }
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            @Composable fun b(id: String, primary: Boolean = false, f: () -> Unit) {
                if (primary) Button(onClick = f, enabled = on, modifier = Modifier.testTag("wt-$id"), colors = ButtonDefaults.buttonColors(containerColor = y.ink, contentColor = y.bg)) { Text(L(id)) }
                else FilledTonalButton(onClick = f, enabled = on, modifier = Modifier.testTag("wt-$id")) { Text(L(id)) }
            }
            when (state) {
                "preparing" -> b("chat-worktree-cancel") { Client.cmd("op" to "stop", "thread" to thread) }
                "failed" -> { b("chat-worktree-retry", true) { act("retry") }; b("chat-worktree-in-project") { act("in_project") } }
                "missing" -> b("chat-worktree-recreate", true) { act("recreate") }
                else -> { b("chat-worktree-setup-again", true) { act("setup_again") }; b("chat-worktree-setup-skip") { act("setup_skip") } }
            }
        }
    }
}

/** the ⋮ menu's worktree part (a thread in one, ready) */
@Composable
fun WorktreeMenu(thread: Long, t: J, busy: Boolean, close: () -> Unit) {
    val y = Y.c
    if (!(t["wt"]["state"].s == "ready" || (!t["wt"].isNull && t["wt"]["state"].s == "none"))) return
    val on = !busy && linked()
    fun act(what: String, all: Boolean = false) { close(); Client.cmd("op" to "worktree", "thread" to thread, "do" to what, "all" to all) }
    HorizontalDivider()
    Text(t["worktree_name"].str ?: L("mobile-worktree"), style = MaterialTheme.typography.labelMedium, color = y.dim, modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp))
    if (t["wt"]["merging"].bool) {
        DropdownMenuItem(text = { Text(L("composer-wt-resolve")) }, leadingIcon = { Icon(Icons.Outlined.AutoFixHigh, null) }, enabled = on,
            onClick = { close(); Client.cmd("op" to "prompt", "thread" to thread, "text" to L("composer-wt-resolve-prompt"), "files" to emptyList<String>()) })
        DropdownMenuItem(text = { Text(L("composer-wt-abort")) }, leadingIcon = { Icon(Icons.Outlined.Undo, null) }, enabled = on, onClick = { act("merge_abort") })
    } else {
        DropdownMenuItem(text = { Text(L("composer-wt-apply")) }, leadingIcon = { Icon(Icons.Outlined.Download, null) }, enabled = on, onClick = { act("apply") })
        DropdownMenuItem(text = { Text(L("composer-wt-apply-all")) }, leadingIcon = { Icon(Icons.Outlined.DownloadForOffline, null) }, enabled = on, onClick = { act("apply", true) })
        DropdownMenuItem(text = { Text(L("composer-wt-update")) }, leadingIcon = { Icon(Icons.Outlined.MergeType, null) }, enabled = on, onClick = { act("update") })
    }
}

/** deleting a thread: what goes with it, its worktree's part from the core (wtsum:), the window's words */
@Composable
fun DeleteThreadSheet(thread: Long, t: J, done: () -> Unit) {
    val y = Y.c
    val ctx = LocalContext.current
    val hasTree = !t["wt"].isNull
    val key = "wtsum:$thread"
    val s = Client.doc(key).root
    val known = !s["deletable"].isNull   // (being looked at, or it could not be: that is not "it cannot go")
    val deletable = s["deletable"].bool
    val branch = t["branch"].str ?: t["worktree_name"].s
    var withTree by remember { mutableStateOf(true) }
    var withBranch by remember { mutableStateOf(false) }
    if (hasTree) Uses(key)
    @Composable fun note(text: String) = Text(text, style = MaterialTheme.typography.bodySmall, color = y.dim)
    AlertDialog(onDismissRequest = done, title = { Text(L("threads-delete-title")) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(L("threads-delete-desc"))
                if (hasTree) {
                    if (!known && s["state"].s == "error") Text(coreText(s["error"].s), style = MaterialTheme.typography.bodySmall, color = y.err)
                    else if (!known) SkeletonLines(18.dp)
                    else if (deletable) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text(L("threads-delete-wt"), modifier = Modifier.weight(1f))
                            Switch(withTree, { withTree = it }, modifier = Modifier.testTag("delete-wt"))
                        }
                        if (withTree) {
                            if (s["changed"].int > 0) note(L("threads-delete-changed", "n" to s["changed"].int))
                            if (s["ahead"].int > 0) {
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    Text(L("threads-delete-branch", "branch" to branch, "n" to s["ahead"].int), modifier = Modifier.weight(1f))
                                    Switch(withBranch, { withBranch = it })
                                }
                                if (!withBranch) note(L("threads-delete-ahead", "n" to s["ahead"].int, "branch" to branch))
                            }
                            if (s["ignored"].int > 0) {
                                note(L("threads-delete-ignored", "n" to s["ignored"].int, "size" to bytesText(ctx, s["ignored_bytes"].i64)))
                                for (p in s["paths"].arr) Text(p.s, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.dim, maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
                            }
                        }
                    } else note(L("threads-delete-wt-shared"))
                }
                val bg = t["background"].arr.size
                if (bg > 0) note(L("threads-delete-background", "n" to bg))
            }
        },
        confirmButton = {
            TextButton(onClick = {
                val wt = if (hasTree && deletable && withTree) (if (withBranch) 2 else 1) else 0
                Client.cmd("op" to "delete_thread", "thread" to thread, "worktree" to wt)
                done()
                Nav.back()
            }, enabled = linked(), modifier = Modifier.testTag("delete-ok")) { Text(L("threads-delete-ok"), color = y.err) }
        },
        dismissButton = { TextButton(onClick = done) { Text(L("mobile-cancel")) } })
}
