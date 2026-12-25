// The conversation page (v4; docs/mobile.md "会话页"): only the conversation. Tool calls are drawn by the window's rule
// (client/toolrow.h): a verb in its state's tense and its object, a sweep over the running one, two or more in a row
// folded to one row; a turn ends with how long it took and, for the last, what it changed. A request waiting takes the
// composer's place. The items are read a piece (16) and an item at a time, for the ones on screen only: a reversed
// LazyColumn (the newest at its start, the way chat apps lay out), so a long thread opens at its end at once.
package best.yai.ycode.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.Article
import androidx.compose.material.icons.filled.Archive
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.MarkEmailRead
import androidx.compose.material.icons.filled.MarkEmailUnread
import androidx.compose.material.icons.filled.PanTool
import androidx.compose.material.icons.filled.PushPin
import androidx.compose.material.icons.filled.Schedule
import androidx.compose.material.icons.filled.StopCircle
import androidx.compose.material.icons.outlined.AutoAwesome
import androidx.compose.material.icons.outlined.Build
import androidx.compose.material.icons.outlined.Check
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.ContentCopy
import androidx.compose.material.icons.outlined.Difference
import androidx.compose.material.icons.outlined.Edit
import androidx.compose.material.icons.outlined.ErrorOutline
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Groups
import androidx.compose.material.icons.outlined.Language
import androidx.compose.material.icons.outlined.MoreVert
import androidx.compose.material.icons.outlined.RadioButtonUnchecked
import androidx.compose.material.icons.outlined.Search
import androidx.compose.material.icons.outlined.Share
import androidx.compose.material.icons.outlined.Terminal
import androidx.compose.material.icons.outlined.TripOrigin
import androidx.compose.material.icons.outlined.Undo
import androidx.compose.material.icons.outlined.Visibility
import androidx.compose.material.icons.outlined.VerifiedUser
import androidx.compose.material.icons.outlined.WifiOff
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.currentStateAsState
import best.yai.ycode.BuildConfig
import best.yai.ycode.client.Client
import best.yai.ycode.client.Debug
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText

/** proto/msg.h's item kinds and tool states */
object IT { const val USER = 1; const val TEXT = 2; const val THOUGHT = 3; const val TOOL = 4; const val PLAN = 5; const val PERMISSION = 6; const val ERROR = 7; const val INFO = 8; const val COMPACT = 9; const val STEER = 10 }
object TS { const val PENDING = 0; const val RUNNING = 1; const val DONE = 2; const val FAILED = 3; const val SKIPPED = 4 }

/** the runs of tool calls opened (their first's seq) and the translations shown, for the whole conversation */
class ConvState {
    val runs = mutableStateMapOf<Int, Boolean>()
    val tr = mutableStateMapOf<Int, Boolean>()   // a reply's seq; -seq a message of yours sent translated
    fun toggleRun(seq: Int) { if (runs[seq] == true) runs.remove(seq) else runs[seq] = true }
    fun toggleTr(seq: Int) { if (tr[seq] == true) tr.remove(seq) else tr[seq] = true }
}
val LocalConv = compositionLocalOf<ConvState?> { null }

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ConversationScreen(thread: Long, embedded: Boolean = false) {
    val y = Y.c
    val t = Client.doc("thread:$thread").root
    val rowItems = maxOf(1, t["rows"].int)   // (the C library's pieces of the index, YCC_ROWS: built a piece at a time)
    val pieces = (t["count"].int + rowItems - 1) / rowItems
    val turn = t["turns"].int
    val busy = t["status"].s == "running" || t["status"].s == "starting"
    val changesKey = "changes:$thread:${maxOf(turn, 1)}"
    val changes = Client.doc(changesKey).root["files"].arr
    val sub = t["parent"].i64 > 0   // a sub-agent's own conversation: read only
    val outer = LocalActivityPresenter.current
    val own = remember { ActivityPresenter() }
    val presenter = if (embedded) outer ?: own else own
    val conv = remember { ConvState() }
    var switcher by remember { mutableStateOf(false) }
    val focus = LocalFocusManager.current
    Uses("thread:$thread", changesKey, "agents")
    Look(thread, t)

    CompositionLocalProvider(LocalConv provides conv, LocalActivityPresenter provides presenter) {
        Scaffold(
            topBar = {
                if (!embedded) TopAppBar(
                    navigationIcon = { BackButton() },
                    title = {
                        Column(Modifier.clickable { switcher = true }.testTag("conv-title")) {
                            Text(threadTitle(t), style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            Text(buildAnnotatedString {
                                append(convSubtitle(t))
                                if (busy) withStyle(SpanStyle(color = y.run)) { append("  " + L("mobile-status-running")) }
                                else if (!t["ask"].isNull) withStyle(SpanStyle(color = y.wait)) { append("  " + L("mobile-status-waiting")) }
                            }, style = MaterialTheme.typography.labelMedium, color = y.dim, maxLines = 1, overflow = TextOverflow.Ellipsis)
                        }
                    },
                    actions = {
                        if (!sub) {
                            IconButton(onClick = { Nav.open(Route.Draft(t["project"].i64)) }) { Icon(Icons.Filled.Edit, L("mobile-new-thread-here")) }
                            MoreMenu(thread, t, changes.size, busy)
                        }
                    })
            },
            containerColor = y.bg,
            // (the keyboard and the system bars as the content's padding: the composer sits on the keyboard; in the sheet, none)
            contentWindowInsets = if (embedded) WindowInsets(0) else WindowInsets.safeDrawing,
        ) { pad ->
            Column(Modifier.padding(pad).fillMaxSize()) {
                val list = rememberLazyListState()
                LaunchedEffect(list.isScrollInProgress) { if (list.isScrollInProgress) focus.clearFocus() }   // (scrolling: the keyboard away)
                LazyColumn(state = list, reverseLayout = true, modifier = Modifier.weight(1f).fillMaxWidth().testTag("conversation"),
                    contentPadding = PaddingValues(start = Space.side, end = Space.side, top = 20.dp, bottom = 12.dp),
                    verticalArrangement = Arrangement.spacedBy(Space.item, Alignment.Bottom)) {
                    if (!busy && changes.isNotEmpty()) item("changes") { ChangesCard(thread, t["root"].i64, turn, changes) }
                    if (busy) item("thinking") { ThinkingLine(t) }
                    if (t["queue"].arr.isNotEmpty()) item("queue") { QueueView(thread, t["queue"].arr, t["queue_held"].bool) }
                    for (p in pieces - 1 downTo 0) item("piece-$p") { PieceView(thread, p, busy, t["last_seq"].int) }
                    // nothing yet (the index on its way, nothing kept from before): placeholders at once, never a blank page
                    if (pieces == 0 && t["count"].isNull) item("opening") { OpeningSkeleton() }
                }
                if (!linked()) OfflineBar()
                if (!sub) WorktreeBanner(thread, t)
                if (!sub) ActivityBar(t, presenter)
                Box {
                    when {
                        sub -> SubFooter(t, embedded, presenter)
                        t["ask"]["questions"].arr.isNotEmpty() -> QuestionCard(thread, t["ask"])
                        !t["ask"].isNull -> AskCard(thread, t["ask"], agentName(t["agent"].s), maxOf(0, t["pending"].int - 1))
                        else -> {
                            // the agent's options: what its session reported (EV_CONFIG), else worked out for the thread
                            val optsKey = "topts:$thread:${t["agent"].s}"
                            Uses(optsKey)
                            Composer(thread = thread, project = t["project"].i64, agent = t["agent"].s,
                                configs = if (t["configs"].arr.isEmpty()) Client.doc(optsKey).root["options"] else t["configs"],
                                running = busy, threadDoc = t)
                        }
                    }
                }
            }
        }
        if (!embedded && own.shown) ActivitySheet(thread, own)
        if (switcher) SwitcherSheet(thread, t["project"].i64) { switcher = false }
    }
}

/** a sub-agent's conversation has no composer (its requests come in its parent's): a line saying so, back to the parent */
@Composable
private fun SubFooter(t: J, embedded: Boolean, presenter: ActivityPresenter) {
    val y = Y.c
    Column {
        ParentWaits(t["parent"].i64) { if (embedded) presenter.shown = false else Nav.open(Route.Thread(t["parent"].i64)) }
        Row(Modifier.fillMaxWidth().background(y.bubble).padding(horizontal = Space.side, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Outlined.Visibility, null, tint = y.dim, modifier = Modifier.size(16.dp))
            Spacer(Modifier.width(8.dp))
            Text(L("mobile-sub-readonly"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.weight(1f))
            if (!embedded) TextButton(onClick = { Nav.open(Route.Thread(t["parent"].i64)) }) { Text(L("mobile-sub-open-parent")) }
        }
    }
}

/** The window's rule (ui/view.c notifications): while the thread is on screen and the app in front, a turn's end is
 *  seen once it ends, and a turn waiting for review is accepted; the core keeps both (the window and the Dock know). */
@Composable
private fun Look(thread: Long, t: J) {
    val life = LocalLifecycleOwner.current.lifecycle.currentStateAsState().value
    val sent = remember { intArrayOf(0, 0) }   // the turn said seen, the turn said reviewed
    LaunchedEffect(t, life) {
        if (!life.isAtLeast(Lifecycle.State.RESUMED) || t["id"].i64 != thread || t["cached"].bool || t["parent"].i64 != 0L) return@LaunchedEffect
        if (BuildConfig.DEBUG && Debug.args["YCODE_NOLOOK"] != null) return@LaunchedEffect   // (measuring on real threads: change nothing)
        val busy = t["status"].s == "running" || t["status"].s == "starting"
        val turns = t["turns"].int
        if (!busy && turns > sent[0]) { sent[0] = turns; Client.cmd("op" to "seen", "thread" to thread, "turn" to turns) }
        val review = t["review"]["turn"].int
        if (review > 0 && review != sent[1]) { sent[1] = review; Client.cmd("op" to "reviewed", "thread" to thread, "turn" to review) }
    }
}

private fun convSubtitle(t: J): String {
    val parts = mutableListOf(projectName(t["project"].i64), agentName(t["agent"].s))
    t["worktree_name"].str?.let { parts.add(it) }
    if (t["bg_agents"].int > 0) parts.add(L("chat-agents-running", "n" to t["bg_agents"].int))
    else if (t["bg_tasks"].int > 0) parts.add(L("chat-background", "n" to t["bg_tasks"].int))
    return parts.filter { it.isNotEmpty() }.joinToString(" · ")
}

/** over the composer while the computer is not reached: which one it is connecting to, or why not. What is written stays;
 *  sending, stopping and answering wait for the link (the library would drop them). */
@Composable
fun OfflineBar() {
    val y = Y.c
    val link = Client.doc("app").root["link"]
    val envs = Client.doc("envs").root
    val name = envs["envs"].arr.firstOrNull { it["id"].s == envs["current"].s }?.get("name")?.s ?: ""
    val text = when {
        envs["current"].s.isEmpty() -> L("mobile-link-none")
        link["failed"].bool -> L("mobile-link-down", "name" to name, "why" to L(link["status"].s))
        else -> L("mobile-link-connecting", "name" to name)
    }
    Uses("envs", "app")
    Row(Modifier.fillMaxWidth().padding(horizontal = Space.side, vertical = 8.dp).testTag("offline-bar"), verticalAlignment = Alignment.CenterVertically) {
        if (link["failed"].bool || envs["current"].s.isEmpty()) Icon(Icons.Outlined.WifiOff, null, tint = y.wait, modifier = Modifier.size(16.dp))
        else CircularProgressIndicator(Modifier.size(14.dp), strokeWidth = 2.dp)
        Spacer(Modifier.width(8.dp))
        Text(text, style = MaterialTheme.typography.bodySmall, color = y.dim, maxLines = 2)
    }
}

/** The ⋮ menu: what to look at, the thread's own, its worktree's, and the rest. */
@Composable
private fun MoreMenu(thread: Long, t: J, nchanges: Int, busy: Boolean) {
    var open by remember { mutableStateOf(false) }
    var renaming by remember { mutableStateOf(false) }
    var deleting by remember { mutableStateOf(false) }
    val y = Y.c
    Box {
        IconButton(onClick = { open = true }, modifier = Modifier.testTag("more")) { Icon(Icons.Outlined.MoreVert, L("mobile-a11y-more")) }
        DropdownMenu(open, onDismissRequest = { open = false }) {
            fun go(r: Route) { open = false; Nav.open(r) }
            DropdownMenuItem(text = { Text(L("mobile-changes") + "  " + L("mobile-changes-n", "n" to nchanges)) }, leadingIcon = { Icon(Icons.Outlined.Difference, null) },
                onClick = { go(Route.Changes(thread, t["root"].i64, t["turns"].int)) }, modifier = Modifier.testTag("menu-changes"))
            DropdownMenuItem(text = { Text(L("mobile-files")) }, leadingIcon = { Icon(Icons.Outlined.Folder, null) },
                onClick = { go(Route.Files(t["root"].i64, "", thread)) }, modifier = Modifier.testTag("menu-files"))
            DropdownMenuItem(text = { Text(L("mobile-terminal")) }, leadingIcon = { Icon(Icons.Outlined.Terminal, null) },
                onClick = { go(Route.Terminal(t["root"].i64, t["worktree_name"].str ?: projectName(t["project"].i64))) }, modifier = Modifier.testTag("menu-terminal"))
            HorizontalDivider()
            DropdownMenuItem(text = { Text(L("mobile-rename")) }, leadingIcon = { Icon(Icons.Outlined.Edit, null) }, onClick = { open = false; renaming = true })
            if (canMarkUnread(t)) DropdownMenuItem(text = { Text(L(if (t["unseen"].bool) "mobile-mark-read" else "mobile-mark-unread")) },   // (stays so until left and opened again)
                leadingIcon = { Icon(if (t["unseen"].bool) Icons.Filled.MarkEmailRead else Icons.Filled.MarkEmailUnread, null) },
                onClick = { open = false; Client.cmd("op" to "mark", "thread" to thread, "what" to "unread", "value" to if (t["unseen"].bool) 0 else 1) })
            DropdownMenuItem(text = { Text(L(if (t["pinned"].bool) "mobile-unpin" else "mobile-pin")) }, leadingIcon = { Icon(Icons.Filled.PushPin, null) },
                onClick = { open = false; Client.cmd("op" to "mark", "thread" to thread, "what" to "pin", "value" to if (t["pinned"].bool) 0 else 1) })
            DropdownMenuItem(text = { Text(L("mobile-snooze")) }, leadingIcon = { Icon(Icons.Filled.Schedule, null) },
                onClick = { open = false; Client.cmd("op" to "mark", "thread" to thread, "what" to "snooze", "value" to (System.currentTimeMillis() / 1000 + 3 * 3600).toInt()) })
            WorktreeMenu(thread, t, busy) { open = false }
            HorizontalDivider()
            if (busy) DropdownMenuItem(text = { Text(L("mobile-stop"), color = y.err) }, leadingIcon = { Icon(Icons.Filled.StopCircle, null, tint = y.err) },
                onClick = { open = false; Client.cmd("op" to if (t["force_stop"].bool) "force_stop" else "stop", "thread" to thread) })
            DropdownMenuItem(text = { Text(L("mobile-archive")) }, leadingIcon = { Icon(Icons.Filled.Archive, null) },
                onClick = { open = false; Client.cmd("op" to "mark", "thread" to thread, "what" to "archive", "value" to 1) })
            DropdownMenuItem(text = { Text(L("mobile-delete-thread"), color = y.err) }, leadingIcon = { Icon(Icons.Filled.Delete, null, tint = y.err) },
                enabled = !busy && linked(), onClick = { open = false; deleting = true }, modifier = Modifier.testTag("menu-delete"))
        }
    }
    if (renaming) RenameDialog(t) { renaming = false }
    if (deleting) DeleteThreadSheet(thread, t) { deleting = false }
}

// ---- the messages queued after the turn ----

/** each a dashed bubble; long press to send it now, edit it or take it out. Held (the turn before stopped or failed): a
 *  line to go on. */
@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun QueueView(thread: Long, queue: List<J>, held: Boolean) {
    val y = Y.c
    var editing by remember { mutableStateOf<J?>(null) }
    Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.End, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        for (q in queue) {
            var menu by remember { mutableStateOf(false) }
            Box {
                Column(Modifier.widthIn(max = 320.dp).dashed(y.line, 20.dp).combinedClickable(onClick = {}, onLongClick = { menu = true })
                    .padding(horizontal = 16.dp, vertical = 10.dp), horizontalAlignment = Alignment.End) {
                    val cards = q["cards"].arr
                    if (cards.isEmpty()) Text(q["text"].s, style = MaterialTheme.typography.bodyMedium, color = y.dim, maxLines = 6, overflow = TextOverflow.Ellipsis)
                    else for (c in cards)   // (another conversation's report: what it is and from whom)
                        Text(L(c["how"].str ?: c["label"].s) + " · " + cardFrom(c), style = MaterialTheme.typography.bodySmall, color = y.dim, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Text(L("mobile-queued"), style = MaterialTheme.typography.labelSmall, color = y.faint)
                }
                DropdownMenu(menu, onDismissRequest = { menu = false }) {
                    DropdownMenuItem(text = { Text(L("mobile-queue-send-now")) }, onClick = { menu = false; act(thread, "send_now", q) })
                    DropdownMenuItem(text = { Text(L("mobile-queue-edit")) }, onClick = { menu = false; editing = q })
                    DropdownMenuItem(text = { Text(L("mobile-remove"), color = y.err) }, onClick = { menu = false; act(thread, "remove", q) })
                }
            }
        }
        if (held) Row(verticalAlignment = Alignment.CenterVertically) {
            Text(L("mobile-queue-held"), style = MaterialTheme.typography.bodySmall, color = y.dim)
            TextButton(onClick = { Client.cmd("op" to "queue", "thread" to thread, "action" to "resume") }) { Text(L("mobile-queue-resume")) }
        }
    }
    editing?.let { q ->
        var text by remember(q) { mutableStateOf(q["text"].s) }
        AlertDialog(onDismissRequest = { editing = null }, title = { Text(L("mobile-queue-edit")) },
            text = { OutlinedTextField(text, { text = it }, minLines = 2, maxLines = 8) },
            confirmButton = {
                TextButton(onClick = {
                    if (text.isNotBlank()) Client.cmd("op" to "queue", "thread" to thread, "action" to "edit", "id" to q["id"].int, "text" to text)
                    editing = null
                }) { Text(L("mobile-done")) }
            },
            dismissButton = { TextButton(onClick = { editing = null }) { Text(L("mobile-cancel")) } })
    }
}

private fun act(thread: Long, action: String, q: J) = Client.cmd("op" to "queue", "thread" to thread, "action" to action, "id" to q["id"].int)

/** a dashed rounded border */
fun Modifier.dashed(color: Color, radius: Dp): Modifier = this.drawBehind {
    drawRoundRect(color, style = Stroke(width = 1.dp.toPx(), pathEffect = PathEffect.dashPathEffect(floatArrayOf(4.dp.toPx(), 3.dp.toPx()))),
        cornerRadius = CornerRadius(radius.toPx()))
}

/** a thread opening with nothing yet: a message and an answer's worth of placeholders */
@Composable
private fun OpeningSkeleton() {
    Column(verticalArrangement = Arrangement.spacedBy(Space.item)) {
        SkeletonLines(48.dp, bubble = true); SkeletonLines(28.dp); SkeletonLines(120.dp); SkeletonLines(28.dp)
        SkeletonLines(48.dp, bubble = true); SkeletonLines(160.dp)
    }
}

// ---- pieces and items ----

/** The entries of one piece (16 items): which items, of what kind, the runs of tool calls and the turns' ends; each item's
 *  content is its own key. */
@Composable
private fun PieceView(thread: Long, piece: Int, busy: Boolean, lastSeq: Int) {
    val key = "rows:$thread:$piece"
    val entries = Client.doc(key).root["entries"].arr
    val conv = LocalConv.current
    Uses(key)
    // (the items a gap apart; an open run's members close under its row, hanging from one line)
    Column(Modifier.fillMaxWidth()) {
        if (entries.isEmpty()) SkeletonLines(120.dp)   // (a placeholder till the piece comes)
        var first = true
        for (e in entries) {
            val inRun = e["in_run"].int
            if (inRun != 0 && conv?.runs?.get(inRun) != true) continue   // (a closed run's members are no rows at all)
            val seq = e["seq"].int
            if (!first) Spacer(Modifier.height(if (inRun > 0) 2.dp else Space.item))
            first = false
            Column(verticalArrangement = Arrangement.spacedBy(Space.item)) {
                when {
                    inRun > 0 -> Member(thread, seq, e["kind"].int)
                    !e["run"].isNull -> {
                        val open = conv?.runs?.get(seq) == true
                        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                            RunRow(thread, e["run"], open) { conv?.toggleRun(seq) }
                            if (open) Member(thread, seq, e["kind"].int)
                        }
                    }
                    else -> ItemView(thread, seq, e["kind"].int, live = busy && seq == lastSeq, estimate = estimate(e))
                }
                if (!e["end"].isNull) TurnEnd(thread, seq, e["kind"].int, e["end"]["secs"].int)
            }
        }
    }
}

/** an item's height before its content comes, from the index (its bytes and lines): the window's estimate, so the list
 *  does not jump when it does */
private fun estimate(e: J): Dp {
    val len = e["len"].int
    val lines = e["lines"].int
    return when (e["kind"].int) {
        IT.USER, IT.STEER -> minOf(220f, 44f + maxOf(0, maxOf(lines, len / 34)) * 21f).dp
        IT.TEXT -> minOf(1400f, maxOf(lines + 1, len / 30 + 1) * 25f).dp
        IT.PLAN -> 70.dp
        else -> 28.dp
    }
}

/** a run's member, one level in, hanging from a line */
@Composable
private fun Member(thread: Long, seq: Int, kind: Int) {
    val y = Y.c
    Row(Modifier.height(IntrinsicSize.Min)) {
        Box(Modifier.padding(start = 7.dp).width(1.dp).fillMaxHeight().background(y.line))
        Spacer(Modifier.width(10.dp))
        ItemView(thread, seq, kind, live = false)
    }
}

/** "back to here": to just after the turn before a message, its text into the composer again */
private data class BackTo(val turn: Int, val fresh: Boolean, val text: String)

@OptIn(ExperimentalFoundationApi::class)
@Composable
fun ItemView(thread: Long, seq: Int, kind: Int, live: Boolean, estimate: Dp = 28.dp) {
    val y = Y.c
    val key = "item:$thread:$seq"
    val it = Client.doc(key).root
    val conv = LocalConv.current
    val ctx = LocalContext.current
    var open by remember { mutableStateOf(false) }
    var backTo by remember { mutableStateOf<BackTo?>(null) }
    Uses(key)
    AnimatedContent(it["loaded"].bool, transitionSpec = { fadeIn(tween(200)) togetherWith fadeOut(tween(90)) }, label = "item") { loaded ->
        if (!loaded) { SkeletonLines(estimate, bubble = kind == IT.USER || kind == IT.STEER); return@AnimatedContent }
        when (kind) {
            IT.USER, IT.STEER -> if (it["cards"].arr.isNotEmpty()) {   // (another conversation's words, not a person's: Own.kt)
                val presenter = LocalActivityPresenter.current
                MessageCards(thread, it["cards"].arr, it["text"].s) { id -> presenter?.shown = false; Nav.follow(id) }
            } else Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.End, verticalArrangement = Arrangement.spacedBy(6.dp)) {
                var menu by remember { mutableStateOf(false) }
                Box(Modifier.padding(start = 48.dp)) {
                    Text(it["text"].s, style = MaterialTheme.typography.bodyLarge.copy(lineHeight = 22.sp), color = y.ink,
                        modifier = Modifier.clip(RoundedCornerShape(20.dp)).background(y.bubble)
                            .combinedClickable(onClick = {}, onLongClick = { menu = true })
                            .padding(horizontal = 16.dp, vertical = 12.dp).testTag("user-$seq"))
                    DropdownMenu(menu, onDismissRequest = { menu = false }) {
                        DropdownMenuItem(text = { Text(L("mobile-copy")) }, leadingIcon = { Icon(Icons.Outlined.ContentCopy, null) },
                            onClick = { menu = false; copyText(ctx, it["text"].s) })
                        if (kind == IT.USER) backKind(thread, it["turn"].int - 1)?.let { fresh ->
                            DropdownMenuItem(text = { Text(L(if (fresh) "mobile-back-here-fresh" else "mobile-back-here")) }, leadingIcon = { Icon(Icons.Outlined.Undo, null) },
                                onClick = { menu = false; backTo = BackTo(it["turn"].int - 1, fresh, it["text"].s) }, modifier = Modifier.testTag("back-here"))
                        }
                    }
                }
                if (!it["detail"]["send"].isNull && conv != null) SentTranslation(thread, seq, it["detail"]["send"], conv)
            }
            IT.TEXT -> Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                val done = it["status"].int != TS.RUNNING && it["status"].int != TS.PENDING
                if (BuildConfig.DEBUG && Debug.args["YCODE_PLAIN"] != null) Text(it["text"].s) else StreamedText(it["text"].s, done)
                if (conv?.tr?.get(seq) == true) TranslationView(thread, seq)
            }
            IT.THOUGHT -> ThoughtRow(it["text"].s, live, open) { open = !open }
            IT.TOOL -> ToolLine(thread, it, open) { open = !open }
            IT.PERMISSION -> Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(if (it["resolved"].bool) Icons.Outlined.VerifiedUser else Icons.Filled.PanTool, null,
                    tint = if (it["resolved"].bool) y.dim else y.wait, modifier = Modifier.size(15.dp))
                Spacer(Modifier.width(6.dp))
                Text(L(if (it["resolved"].bool) "mobile-answered" else "mobile-waiting-answer"), style = MaterialTheme.typography.bodySmall,
                    color = if (it["resolved"].bool) y.dim else y.wait)
            }
            IT.ERROR -> Row(verticalAlignment = Alignment.Top) {
                Icon(Icons.Outlined.ErrorOutline, null, tint = y.err, modifier = Modifier.size(16.dp))
                Spacer(Modifier.width(6.dp))
                Text(coreText(it["text"].s), style = MaterialTheme.typography.bodySmall, color = y.err)
            }
            IT.PLAN -> PlanView(it["text"].s)
            else -> Text(coreText(it["text"].s), style = MaterialTheme.typography.bodySmall, color = y.dim)
        }
    }
    backTo?.let { b -> BackDialog(thread, b) { backTo = null } }
}

/** how the thread can go back to after `turn` (the window's ui_revert_kind): false the agent's own, true a fresh session;
 *  null not (running, a sub-agent's, no checkpoints, not linked) */
private fun backKind(thread: Long, turn: Int): Boolean? {
    val t = Client.doc("thread:$thread").root
    if (turn < 0 || t["parent"].i64 != 0L || t["status"].s == "running" || t["status"].s == "starting" || !linkedNow()) return null
    val rv = t["revert"]
    if (rv["native"].bool && (rv["handoff"].int == 0 || turn > rv["handoff"].int)) return false
    return if (rv["fresh"].bool) true else null
}

/** the window's confirmation: back (or only the conversation, keeping the files), cancel; another session running in
 *  the folder: only keeping the files, and why */
@Composable
private fun BackDialog(thread: Long, b: BackTo, done: () -> Unit) {
    val busyFolder = Client.doc("thread:$thread").root["revert"]["folder_busy"].bool
    val desc = if (b.fresh) (if (b.turn > 0) "mobile-revert-fresh-desc-turn" else "mobile-revert-fresh-desc-start")
               else (if (b.turn > 0) "mobile-revert-desc-turn" else "mobile-revert-desc-start")
    fun go(keep: Boolean) {
        Client.cmd("op" to "revert", "thread" to thread, "turn" to b.turn, "keep" to keep, "fresh" to b.fresh)
        Nav.refill = b.text
        done()
    }
    AlertDialog(onDismissRequest = done, title = { Text(L("mobile-revert-title")) },
        text = { Text(if (busyFolder) L("mobile-revert-other-runs") + "\n\n" + L(desc) else L(desc)) },
        confirmButton = {
            Row {
                TextButton(onClick = { go(true) }, modifier = Modifier.testTag("revert-keep")) { Text(L("mobile-revert-keep")) }
                if (!busyFolder) TextButton(onClick = { go(false) }, modifier = Modifier.testTag("revert-ok")) { Text(L("mobile-revert-ok"), color = Y.c.err) }
            }
        },
        dismissButton = { TextButton(onClick = done) { Text(L("mobile-cancel")) } })
}

// ---- tool rows (the window's rule: client/toolrow.h) ----

/** a tool kind's symbol */
fun toolIcon(tk: String): ImageVector = when (tk) {
    "read" -> Icons.AutoMirrored.Outlined.Article
    "edit" -> Icons.Outlined.Edit
    "search" -> Icons.Outlined.Search
    "execute" -> Icons.Outlined.Terminal
    "fetch" -> Icons.Outlined.Language
    "list" -> Icons.Outlined.Folder
    "agent" -> Icons.Outlined.Groups
    else -> Icons.Outlined.Build
}

/** a row's words: the verb in its state's tense (dim) and its object; the detail's own words instead when it has them */
fun rowWords(r: J): Pair<String, String> {
    if (!r["arg_name"].isNull) return ownWords(r)   // (one of YCode's own tools: Own.kt)
    r["about"].str?.let { return it to "" }
    val verb = r["verb"].str?.let { L(it) } ?: ""
    var arg = r["arg"].s
    if (r["steps"].int > 0) arg += " · " + L("chat-agent-steps", "n" to r["steps"].int)
    return verb to arg
}

/** what the detail adds at the right: how it ended, how long, an edit's counts, a read's lines, a search's finds */
fun rowMeta(r: J): String {
    if (!r["arg_name"].isNull) return ownMeta(r)
    val parts = mutableListOf<String>()
    if (r["interrupted"].bool) parts.add(L("chat-tool-interrupted"))
    else if (r["exit"].int != 0 && !r["exit"].isNull) parts.add(L("chat-tool-exit", "n" to r["exit"].int))
    if (r["ms"].int >= 1000) parts.add("%.1fs".format(r["ms"].int / 1000.0))
    when {
        r["files"].int > 0 && r["add"].int + r["del"].int > 0 -> parts.add("+${r["add"].int} −${r["del"].int}")
        r["from"].int > 0 -> parts.add(L("chat-read-lines", "from" to r["from"].int, "to" to r["to"].int))
        !r["found"].isNull -> parts.add(L("chat-search-found", "n" to r["found"].int))
        r["code"].int >= 400 -> parts.add("${r["code"].int}")
    }
    return parts.joinToString(" · ")
}

/** one line of a row: the kind's icon (red when it failed), the words (a sweep over them while it runs), the meta, a
 *  chevron when it opens */
@Composable
fun RowLine(icon: ImageVector, verb: String, arg: String, meta: String = "", mark: Int = 0, shimmer: Boolean = false,
            chevron: Boolean? = null, sentence: Boolean = false, modifier: Modifier = Modifier) {
    val y = Y.c
    Row(modifier.fillMaxWidth().heightIn(min = 28.dp), verticalAlignment = Alignment.CenterVertically) {
        Icon(icon, null, tint = if (mark == 3) y.err else y.dim, modifier = Modifier.size(15.dp))
        Spacer(Modifier.width(8.dp))
        Text(buildAnnotatedString {
            if (verb.isNotEmpty()) withStyle(SpanStyle(color = y.dim)) { append("$verb ") }
            withStyle(SpanStyle(color = if (shimmer) y.dim else y.ink)) { append(arg) }
        }, style = MaterialTheme.typography.bodySmall, maxLines = if (sentence) 2 else 1,
            overflow = if (sentence) TextOverflow.Ellipsis else TextOverflow.MiddleEllipsis, modifier = Modifier.weight(1f).shimmer(shimmer))
        if (meta.isNotEmpty()) Text(meta, style = MaterialTheme.typography.labelSmall, color = if (mark == 3) y.err else y.faint, maxLines = 1,
            modifier = Modifier.padding(start = 6.dp))
        if (chevron != null) {
            val angle by animateFloatAsState(if (chevron) 90f else 0f, tween(160), label = "chev")
            Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(16.dp).rotate(angle))
        }
    }
}

/** a tool call: its row; opened, the command whole, the edit's diffs, the output's last lines */
@Composable
private fun ToolLine(thread: Long, it: J, open: Boolean, toggle: () -> Unit) {
    val r = it["row"]
    val child = it["child"].i64
    val (verb, arg) = rowWords(r)
    val d = it["detail"]
    val presenter = LocalActivityPresenter.current
    val more = !d.isNull || !(it["input"].str ?: "").isEmpty() || !(it["output"].str ?: "").isEmpty()
    val own = it["own"]
    val to = if (own["now"].isNull || own["thread"].i64 == thread) 0L else own["thread"].i64   // (a conversation the row is about, still there: a tap goes to it)
    val follow = { id: Long -> presenter?.shown = false; Nav.follow(id) }   // (from a sub-agent's conversation in the sheet: over the page under it)
    Column(Modifier.animateContentSize(tween(160)), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (to > 0) OwnTap({ follow(to) }, if (more) toggle else null, if (own["card"].bool) "own-card" else "own-row") {
            if (own["card"].bool) SentCard(own, r) else RowLine(toolIcon(r["tk"].s), verb, arg, rowMeta(r), r["mark"].int, r["shimmer"].bool, chevron = false)
        } else RowLine(toolIcon(r["tk"].s), verb, arg, rowMeta(r), r["mark"].int, r["shimmer"].bool,
            chevron = if (child > 0) false else if (more) open else null,
            modifier = Modifier.clickable(enabled = child > 0 || more) {
                if (child > 0 && presenter != null) presenter.go(ActRoute.Sub(child)) else toggle()   // (its own conversation, in the sheet)
            }.then(if (child > 0) Modifier.testTag("agent-row") else Modifier))
        if (open) Column(Modifier.padding(start = 23.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            val files = d["files"].arr
            val line = d["cmd"]["line"].str
            val named = own["threads"].arr.isNotEmpty()
            if (named) OwnList(own, follow)   // (instead of the table the agent read)
            else if (line != null) Block("$ $line")
            else if (!it["input"].str.isNullOrEmpty() && files.isEmpty()) Block(it["input"].s, lines = 8)
            for (f in files.take(4)) f["diff"].str?.let { DiffBlock(if (files.size > 1) f["path"].str else null, it) }
            val o = it["output"].str
            if ((files.isEmpty() || r["mark"].int == 3) && (!named || own["more"].int > 0) && !o.isNullOrEmpty()) Block(o, lines = 12, tail = r["mark"].int == 1)
        }
    }
}

/** monospace text in a block, folded at a number of lines (the first ones, or the last while it still grows) */
@Composable
fun Block(text: String, lines: Int = 0, tail: Boolean = false) {
    val y = Y.c
    var all by remember { mutableStateOf(false) }
    val ls = text.split('\n')
    val cut = lines > 0 && ls.size > lines && !all
    val shown = if (cut) (if (tail) ls.takeLast(lines) else ls.take(lines)).joinToString("\n") else text
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).background(y.code).padding(9.dp)) {
        SelectionContainer { Text(shown, fontFamily = FontFamily.Monospace, fontSize = 11.5.sp, color = y.ink, lineHeight = 16.sp) }
        if (cut) TextButton(onClick = { all = true }, contentPadding = PaddingValues(0.dp)) { Text(L("mobile-show-all"), style = MaterialTheme.typography.labelMedium) }
    }
}

/** an edit's diff: added lines green, removed red, folded at 12 */
@Composable
fun DiffBlock(path: String?, diff: String) {
    val y = Y.c
    var all by remember { mutableStateOf(false) }
    val ls = diff.split('\n').filter { !it.startsWith("+++") && !it.startsWith("---") }
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).background(y.code).padding(9.dp)) {
        if (path != null) Text(path, fontFamily = FontFamily.Monospace, fontSize = 11.sp, color = y.dim, modifier = Modifier.padding(bottom = 3.dp))
        for (l in if (all) ls else ls.take(12)) {
            val c = when { l.startsWith("+") -> y.rev; l.startsWith("-") -> y.err; l.startsWith("@@") -> y.dim; else -> y.ink }
            Text(l, fontFamily = FontFamily.Monospace, fontSize = 11.sp, color = c, lineHeight = 15.sp,
                modifier = Modifier.fillMaxWidth().background(if (l.startsWith("+")) y.rev.copy(alpha = 0.08f) else if (l.startsWith("-")) y.err.copy(alpha = 0.08f) else Color.Transparent))
        }
        if (ls.size > 12 && !all) TextButton(onClick = { all = true }, contentPadding = PaddingValues(0.dp)) { Text(L("mobile-show-all"), style = MaterialTheme.typography.labelMedium) }
    }
}

/** two or more tool calls in a row: while one runs, that one's row; once all are done, what they did, counted by kind */
@Composable
private fun RunRow(thread: Long, run: J, open: Boolean, toggle: () -> Unit) {
    val running = run["running"].int
    Box(Modifier.clickable(onClick = toggle)) {
        if (running > 0) {
            val k = "item:$thread:$running"
            val r = Client.doc(k).root["row"]
            Uses(k)
            val (verb, arg) = rowWords(r)
            RowLine(toolIcon(r["tk"].s), verb, arg, mark = 1, shimmer = true, chevron = open)
        } else {
            val s = run["counts"].arr.joinToString(L("chat-tools-sep")) { L(it[0].s, "n" to it[1].int) }
            RowLine(toolIcon(run["tk"].s), "", s.replaceFirstChar { it.uppercase() }, mark = if (run["failed"].int > 0) 3 else 2, chevron = open, sentence = true)
        }
    }
}

/** a thought: "Thought" and a chevron; while it streams, "Thinking…" with the sweep */
@Composable
private fun ThoughtRow(text: String, live: Boolean, open: Boolean, toggle: () -> Unit) {
    val y = Y.c
    Column(Modifier.animateContentSize(tween(160)), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (live) RowLine(Icons.Outlined.AutoAwesome, "", L("chat-thinking"), mark = 1, shimmer = true)
        else {
            RowLine(Icons.Outlined.AutoAwesome, L("chat-thought"), "", mark = 2, chevron = if (text.isEmpty()) null else open,
                modifier = Modifier.clickable(enabled = text.isNotEmpty(), onClick = toggle))
            if (open) SelectionContainer { Text(text, style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(start = 23.dp)) }
        }
    }
}

/** the end of a running turn when nothing else moves: "Thinking…" with the sweep (the window's idle line) */
@Composable
private fun ThinkingLine(t: J) {
    val k = "item:${t["id"].i64}:${t["last_seq"].int}"
    val last = Client.doc(k).root
    Uses(k)
    // (a streamed answer or a running tool shows its own progress)
    if (!(last["kind"].int == IT.TEXT && last["status"].int == TS.RUNNING) && last["row"]["mark"].int != 1 && last["kind"].int != IT.THOUGHT)
        RowLine(Icons.Outlined.AutoAwesome, "", L("chat-thinking"), mark = 1, shimmer = true)
    else Spacer(Modifier.height(0.dp))
}

/** a turn's end: how long it took; under an answer, copy, share and translate */
@Composable
private fun TurnEnd(thread: Long, seq: Int, kind: Int, secs: Int) {
    val y = Y.c
    val ctx = LocalContext.current
    val conv = LocalConv.current
    var copied by remember { mutableStateOf(false) }
    LaunchedEffect(copied) { if (copied) { kotlinx.coroutines.delay(1500); copied = false } }
    // (the buttons' 48 dp targets, the icons where the answer's text starts, up against it)
    Row(Modifier.fillMaxWidth().offset(x = (-12).dp, y = (-12).dp), verticalAlignment = Alignment.CenterVertically) {
        if (kind == IT.TEXT) {
            val text = Client.doc("item:$thread:$seq").root["text"].s
            IconButton(onClick = { copyText(ctx, text); copied = true }) {
                Icon(if (copied) Icons.Outlined.Check else Icons.Outlined.ContentCopy, L("mobile-copy"), tint = y.dim, modifier = Modifier.size(18.dp))
            }
            IconButton(onClick = { shareText(ctx, text) }) { Icon(Icons.Outlined.Share, L("mobile-a11y-share"), tint = y.dim, modifier = Modifier.size(18.dp)) }
            if (conv != null) TranslateButton(thread, seq, conv)
        }
        Spacer(Modifier.weight(1f))
        if (secs > 0) Text(L("chat-turn-worked", "time" to durationText(secs)), style = MaterialTheme.typography.labelSmall, color = y.faint)
    }
}

/** the last turn's changes: the files, + and −; a file opens its diff */
@Composable
private fun ChangesCard(thread: Long, root: Long, turn: Int, files: List<J>) {
    val y = Y.c
    var all by remember { mutableStateOf(false) }
    val add = files.sumOf { it["added"].int }
    val del = files.sumOf { it["removed"].int }
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(y.bubble).border(1.dp, y.line.copy(alpha = 0.6f), RoundedCornerShape(14.dp))
        .animateContentSize()) {
        Row(Modifier.fillMaxWidth().clickable { Nav.open(Route.Changes(thread, root, turn)) }.padding(horizontal = 12.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Text(L("mobile-changed-files", "n" to files.size), style = MaterialTheme.typography.bodySmall, color = y.ink)
            Text("  +$add", style = MaterialTheme.typography.bodySmall, color = y.rev)
            Text(" −$del", style = MaterialTheme.typography.bodySmall, color = y.err)
            Spacer(Modifier.weight(1f))
            Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(16.dp))
        }
        for (f in if (all) files else files.take(3)) {
            HorizontalDivider(color = y.line)
            Row(Modifier.fillMaxWidth().clickable { Nav.open(Route.Diff("diff:$thread:${maxOf(turn, 1)}:${f["path"].s}", f["path"].s)) }
                .padding(horizontal = 12.dp, vertical = 9.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(f["path"].s, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.ink, maxLines = 1, overflow = TextOverflow.StartEllipsis, modifier = Modifier.weight(1f))
                Text(" +${f["added"].int}", fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.rev)
                Text(" −${f["removed"].int}", fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.err)
            }
        }
        if (files.size > 3 && !all) {
            HorizontalDivider(color = y.line)
            TextButton(onClick = { all = true }, modifier = Modifier.fillMaxWidth()) { Text(L("mobile-more-files", "n" to files.size - 3)) }
        }
    }
}

/** the agent's plan (its entries' content and status: JSON) as a checklist */
@Composable
private fun PlanView(text: String) {
    val y = Y.c
    val entries = J.parse(text).arr
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp)).background(y.bubble).padding(10.dp), verticalArrangement = Arrangement.spacedBy(5.dp)) {
        for (e in entries) {
            val st = e["status"].s
            Row(verticalAlignment = Alignment.Top) {
                Icon(when (st) { "completed" -> Icons.Filled.CheckCircle; "in_progress" -> Icons.Outlined.TripOrigin; else -> Icons.Outlined.RadioButtonUnchecked }, null,
                    tint = when (st) { "completed" -> y.rev; "in_progress" -> y.run; else -> y.dim }, modifier = Modifier.size(16.dp).padding(top = 1.dp))
                Spacer(Modifier.width(8.dp))
                Text(e["content"].s, style = MaterialTheme.typography.bodySmall, color = if (st == "completed") y.dim else y.ink,
                    textDecoration = if (st == "completed") TextDecoration.LineThrough else null)
            }
        }
    }
}

// ---- the request waiting ----

/** A request waiting, in the composer's place: what it asks, the command or the edit, the agent's options (the first the
 *  primary), a line to tell the agent what to do instead, and deny. */
@Composable
private fun AskCard(thread: Long, ask: J, agent: String, more: Int) {
    val y = Y.c
    val options = ask["options"].arr
    fun id(o: J) = o["optionId"].str ?: o["id"].str ?: ""
    fun isReject(o: J) = o["kind"].s.startsWith("reject") || id(o).startsWith("reject") || id(o) == "deny"
    val reject = options.firstOrNull { isReject(it) }
    val others = options.filter { !isReject(it) }
    var tell by remember { mutableStateOf("") }
    val on = linked()
    fun answer(option: String?) = Client.cmd("op" to "permission", "thread" to thread, "seq" to ask["seq"].int, "option" to option)
    fun deny() {
        val say = tell.trim()
        answer(reject?.let(::id))
        if (say.isNotEmpty()) Client.cmd("op" to "prompt", "thread" to thread, "text" to say, "files" to emptyList<String>())
        tell = ""
    }
    Column(Modifier.padding(horizontal = Space.card).padding(bottom = 6.dp).fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(y.bubble)
        .border(1.dp, y.line.copy(alpha = 0.6f), RoundedCornerShape(26.dp)).padding(18.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Text(L("mobile-ask-kind") + if (more > 0) " · " + L("mobile-ask-more", "n" to more) else "", style = MaterialTheme.typography.labelMedium, color = y.dim)
        Text(askTitle(ask), style = MaterialTheme.typography.titleSmall, color = y.ink, maxLines = 3, overflow = TextOverflow.Ellipsis)
        val own = ask["own"]
        if (!own.isNull) { if (own["rows"].arr.isNotEmpty() || own["cut"].bool) OwnAskRows(own, ask["detail"].s) }
        else ask["detail"].str?.takeIf { it.isNotEmpty() }?.let { d ->
            Box(Modifier.fillMaxWidth().heightIn(max = 96.dp).clip(RoundedCornerShape(10.dp)).background(y.code).verticalScroll(rememberScrollState()).padding(9.dp)) {
                SelectionContainer { Text(d, fontFamily = FontFamily.Monospace, fontSize = 11.5.sp, color = y.ink) }
            }
        }
        others.forEachIndexed { i, o ->
            if (i == 0) Button(onClick = { answer(id(o)) }, enabled = on, modifier = Modifier.fillMaxWidth().testTag("ask-" + id(o)),
                colors = ButtonDefaults.buttonColors(containerColor = y.ink, contentColor = y.bg)) { Text(coreText(o["name"].s), fontWeight = FontWeight.SemiBold) }
            else OutlinedButton(onClick = { answer(id(o)) }, enabled = on, modifier = Modifier.fillMaxWidth().testTag("ask-" + id(o)),
                border = BorderStroke(1.dp, y.line)) { Text(coreText(o["name"].s), color = y.ink) }
        }
        HorizontalDivider(color = y.line)
        Row(verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Outlined.Edit, null, tint = y.faint, modifier = Modifier.size(16.dp))
            TextField(tell, { tell = it }, placeholder = { Text(L("mobile-ask-tell", "agent" to agent), style = MaterialTheme.typography.bodySmall) },
                textStyle = MaterialTheme.typography.bodySmall, singleLine = true, modifier = Modifier.weight(1f),
                colors = TextFieldDefaults.colors(focusedContainerColor = Color.Transparent, unfocusedContainerColor = Color.Transparent,
                    focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent))
            if (reject != null) OutlinedButton(onClick = ::deny, enabled = on, border = BorderStroke(1.dp, y.line), modifier = Modifier.testTag("ask-" + id(reject))) {
                Text(L("mobile-deny"), color = y.ink, style = MaterialTheme.typography.labelLarge)
            }
        }
    }
}
