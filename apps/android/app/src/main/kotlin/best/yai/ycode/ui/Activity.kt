// Sub-agents and background tasks (docs/subagents.md; on the phone one bottom sheet, moving inside it): a bar over the
// composer says what works in the background; it opens the sheet's list -- the sub-agents of the turn, the background
// tasks, those just ended. A sub-agent opens its own conversation in the sheet (read only), a task its command and the
// end of its output (asked again each second) with a stop that asks twice. A sub-agent's row in the conversation opens
// the same sheet at its conversation.
package best.yai.ycode.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PanTool
import androidx.compose.material.icons.outlined.CheckCircle
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.ErrorOutline
import androidx.compose.material.icons.outlined.ExpandLess
import androidx.compose.material.icons.outlined.Groups
import androidx.compose.material.icons.outlined.Terminal
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText
import kotlinx.coroutines.delay

/** where the sheet is: its list, a sub-agent's conversation, a task's output */
sealed interface ActRoute {
    data class Sub(val id: Long) : ActRoute
    data class Task(val id: String) : ActRoute
}

/** the sheet over a conversation: shown or not, and where in it */
class ActivityPresenter {
    var shown by mutableStateOf(false)
    val path = mutableStateListOf<ActRoute>()
    /** open the sheet at a place (null: its list); when it is open already, the place is pushed in it */
    fun go(r: ActRoute?) {
        if (shown) { if (r != null) path.add(r) } else { path.clear(); if (r != null) path.add(r); shown = true }
    }
}
val LocalActivityPresenter = compositionLocalOf<ActivityPresenter?> { null }

/** what of a thread works in the background now */
private class Activity(t: J) {
    val agents = t["subagents"].arr
    val running = agents.filter { it["ended_ms"].int == 0 }
    val tasks = t["background"].arr
    val ended = t["background_ended"].arr
    val any get() = agents.isNotEmpty() || tasks.isNotEmpty() || ended.isNotEmpty()
    /** "2 sub-agents running · 1 background task" (the window's) */
    val summary: String get() {
        val parts = mutableListOf<String>()
        if (running.isNotEmpty()) parts.add(L("chat-agents-running", "n" to running.size)) else if (agents.isNotEmpty()) parts.add(L("chat-agents-done", "n" to agents.size))
        if (tasks.isNotEmpty()) parts.add(L("chat-background", "n" to tasks.size))
        if (ended.isNotEmpty()) parts.add(L("chat-background-ended", "n" to ended.size))
        return parts.joinToString(" · ")
    }
}

/** the bar over the composer: what works in the background, a sweep while something runs; opens the sheet */
@Composable
fun ActivityBar(t: J, presenter: ActivityPresenter) {
    val y = Y.c
    val a = Activity(t)
    if (!a.any) return
    Row(Modifier.padding(horizontal = Space.card).padding(bottom = 6.dp).fillMaxWidth().clip(CircleShape).background(y.bubble)
        .border(1.dp, y.line.copy(alpha = 0.6f), CircleShape).clickable { presenter.go(null) }.padding(horizontal = 14.dp, vertical = 10.dp)
        .testTag("activity-bar"), verticalAlignment = Alignment.CenterVertically) {
        if (a.running.isNotEmpty() || a.tasks.isNotEmpty()) CircularProgressIndicator(Modifier.size(14.dp), strokeWidth = 2.dp)
        else Icon(Icons.Outlined.CheckCircle, null, tint = y.dim, modifier = Modifier.size(16.dp))
        Spacer(Modifier.width(8.dp))
        Text(a.summary, style = MaterialTheme.typography.bodySmall, color = y.ink, maxLines = 1, modifier = Modifier.weight(1f).shimmer(a.running.isNotEmpty()))
        Icon(Icons.Outlined.ExpandLess, null, tint = y.faint, modifier = Modifier.size(18.dp))
    }
}

/** the sheet: its own stack, the list at its root; system back goes one place back in it, then closes it */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ActivitySheet(thread: Long, presenter: ActivityPresenter) {
    ModalBottomSheet(onDismissRequest = { presenter.shown = false }, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        BackHandler(presenter.path.isNotEmpty()) { presenter.path.removeAt(presenter.path.lastIndex) }
        Box(Modifier.fillMaxWidth().fillMaxHeight(0.92f)) {
            when (val r = presenter.path.lastOrNull()) {
                null -> ActivityList(thread, presenter)
                is ActRoute.Sub -> Column {
                    SheetHead(threadTitle(Client.doc("thread:${r.id}").root)) { presenter.path.removeAt(presenter.path.lastIndex) }
                    ConversationScreen(r.id, embedded = true)
                }
                is ActRoute.Task -> Column {
                    val k = Client.doc("thread:$thread").root["background"].arr.firstOrNull { it["id"].s == r.id }
                    SheetHead(k?.get("what")?.s ?: r.id) { presenter.path.removeAt(presenter.path.lastIndex) }
                    TaskOutput(thread, r.id)
                }
            }
        }
    }
}

@Composable
private fun SheetHead(title: String, back: () -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(horizontal = 4.dp)) {
        BackIconButton(back)
        Text(title, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** the list: the sub-agents (what, the step now, steps · time · tokens), the background tasks, those just ended */
@Composable
private fun ActivityList(thread: Long, presenter: ActivityPresenter) {
    val y = Y.c
    val t = Client.doc("thread:$thread").root
    val a = Activity(t)
    Uses("thread:$thread")
    LazyColumn(Modifier.fillMaxSize()) {
        item("title") { Text(L("mobile-activity"), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) }
        if (!t["ask"].isNull) item("waits") { ParentWaits(thread) { presenter.shown = false } }
        if (!a.any) item("none") { Text(L("mobile-activity-none"), color = y.dim, modifier = Modifier.padding(16.dp)) }
        if (a.agents.isNotEmpty()) {
            item("h-agents") { Head(L("mobile-activity-agents")) }
            items(a.agents, key = { "s" + it["seq"].int }) { s ->
                val child = s["thread"].i64
                AgentLine(s, child > 0, Modifier.clickable(enabled = child > 0) { presenter.path.add(ActRoute.Sub(child)) })
            }
        }
        if (a.tasks.isNotEmpty()) {
            item("h-tasks") { Head(L("mobile-activity-tasks")) }
            items(a.tasks, key = { "t" + it["id"].s }) { k -> TaskLine(k, Modifier.clickable { presenter.path.add(ActRoute.Task(k["id"].s)) }.testTag("task-row")) }
        }
        if (a.ended.isNotEmpty()) {
            item("h-ended") { Head(L("mobile-activity-ended")) }
            items(a.ended, key = { "e" + it["id"].s }) { k -> EndedLine(k) }
        }
        item("end") { Spacer(Modifier.height(24.dp)) }
    }
}

@Composable
private fun Head(s: String) = Text(s, style = MaterialTheme.typography.labelLarge, color = Y.c.dim, modifier = Modifier.padding(start = 16.dp, top = 16.dp, bottom = 4.dp))

/** a sub-agent: what it was given, its step now (swept while it runs), steps · time · tokens */
@Composable
private fun AgentLine(s: J, opens: Boolean, modifier: Modifier) {
    val y = Y.c
    val running = s["ended_ms"].int == 0
    Row(modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 10.dp)) {
        Icon(Icons.Outlined.Groups, null, tint = if (running) y.run else y.dim, modifier = Modifier.size(18.dp).padding(top = 2.dp))
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
            Text(s["what"].s, style = MaterialTheme.typography.bodyMedium, color = y.ink, maxLines = 2, overflow = TextOverflow.Ellipsis)
            s["step"].str?.takeIf { it.isNotEmpty() }?.let {
                Text(it, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.dim, maxLines = 1, overflow = TextOverflow.MiddleEllipsis, modifier = Modifier.shimmer(running))
            }
            val parts = mutableListOf(L(if (running) "chat-sub-running" else "chat-sub-idle"), L("mobile-sub-steps", "n" to s["steps"].int))
            val start = s["started_ms"].i64
            val end = if (s["ended_ms"].i64 > 0) s["ended_ms"].i64 else System.currentTimeMillis()
            if (start > 0 && end > start) parts.add(durationText(((end - start) / 1000).toInt()))
            if (s["tokens"].int > 0) parts.add(L("mobile-sub-tokens", "n" to countText(s["tokens"].int)))
            Text(parts.joinToString(" · "), style = MaterialTheme.typography.labelSmall, color = y.faint)
        }
        if (opens) Icon(Icons.Outlined.ChevronRight, null, tint = y.faint)
    }
}

/** how long a task has run, of its limit when known ("12 min / 1 h"): the window's, warned past nine tenths */
private fun taskRan(k: J): Pair<String, Boolean> {
    val since = k["since_ms"].i64
    val ran = if (since > 0) maxOf(0L, System.currentTimeMillis() / 1000 - since / 1000).toInt() else 0
    val limit = (k["limit_ms"].i64 / 1000).toInt()
    if (limit > 0) {
        val lim = when {
            limit >= 3600 -> L("chat-background-limit-hours", "n" to limit / 3600)
            limit >= 60 -> L("chat-background-limit-minutes", "n" to limit / 60)
            else -> L("chat-background-limit-seconds", "n" to limit)
        }
        return L("mobile-task-ran-limit", "t" to durationText(ran), "limit" to lim) to (ran * 10 >= limit * 9)
    }
    return (if (since > 0) L("mobile-task-ran", "t" to durationText(ran)) else "") to false
}

/** a clock ticking each second while shown */
@Composable
private fun ticking(): Long {
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) { while (true) { delay(1000); now = System.currentTimeMillis() } }
    return now
}

@Composable
private fun TaskLine(k: J, modifier: Modifier) {
    val y = Y.c
    ticking()
    val (ran, warn) = taskRan(k)
    Row(modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 10.dp)) {
        Icon(if ("agent" in k["kind"].s) Icons.Outlined.Groups else Icons.Outlined.Terminal, null, tint = y.run, modifier = Modifier.size(18.dp).padding(top = 2.dp))
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            Text(k["what"].s, fontFamily = FontFamily.Monospace, fontSize = 14.sp, color = y.ink, maxLines = 2, overflow = TextOverflow.MiddleEllipsis)
            if (ran.isNotEmpty()) Text(ran, style = MaterialTheme.typography.labelSmall, color = if (warn) y.wait else y.faint)
        }
        Icon(Icons.Outlined.ChevronRight, null, tint = y.faint)
    }
}

/** how a background task ended (YC_BG_END_*: the window's words) */
private fun endedText(k: J): String {
    val since = k["since_ms"].i64
    val ended = k["ended_ms"].i64
    val t = if (since > 0 && ended > since) durationText(((ended - since) / 1000).toInt()) else ""
    return when (k["how"].int) {
        1 -> L("chat-background-done", "t" to t)
        2 -> L("chat-background-failed", "t" to t)
        3 -> L("chat-background-timeout", "t" to durationText((k["limit_ms"].i64 / 1000).toInt()))
        4 -> L("chat-background-stopped")
        5 -> L("chat-background-agent-stopped")
        6 -> L("chat-background-killed", "t" to t)
        7 -> L("chat-background-gone")
        else -> L("chat-background-left", "t" to t)
    }
}

@Composable
private fun EndedLine(k: J) {
    val y = Y.c
    val bad = k["how"].int in listOf(2, 3, 6, 7)
    Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 10.dp)) {
        Icon(if (bad) Icons.Outlined.ErrorOutline else Icons.Outlined.CheckCircle, null, tint = if (bad) y.err else y.rev, modifier = Modifier.size(18.dp).padding(top = 2.dp))
        Spacer(Modifier.width(12.dp))
        Column {
            Text(k["what"].s, fontFamily = FontFamily.Monospace, fontSize = 14.sp, color = y.dim, maxLines = 2, overflow = TextOverflow.MiddleEllipsis)
            Text(endedText(k), style = MaterialTheme.typography.labelSmall, color = if (bad) y.err else y.faint)
        }
    }
}

/** a background task: its command whole, the end of its output (asked again each second, kept at its end), and a stop
 *  that asks twice (3 s to tap again: the window's rule, a stray tap stopped one once) */
@Composable
private fun TaskOutput(thread: Long, task: String) {
    val y = Y.c
    val t = Client.doc("thread:$thread").root
    val k = t["background"].arr.firstOrNull { it["id"].s == task }
    val cmdKey = "bgcmd:$thread:$task"
    val outKey = "bgout:$thread:$task"
    val cmd = Client.doc(cmdKey).root
    val out = Client.doc(outKey).root
    var sure by remember { mutableStateOf(false) }
    LaunchedEffect(sure) { if (sure) { delay(3000); sure = false } }
    val scroll = rememberScrollState()
    LaunchedEffect(out["text"].s.length) { scroll.animateScrollTo(scroll.maxValue) }
    Uses("thread:$thread", cmdKey, outKey)
    ticking()
    Column(Modifier.fillMaxSize()) {
        Column(Modifier.weight(1f).verticalScroll(scroll).padding(horizontal = Space.side, vertical = 12.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Text(if (k != null) taskRan(k).first else L("mobile-task-gone"), style = MaterialTheme.typography.labelMedium, color = y.dim)
            Tag(L("mobile-task-command"))
            Block(cmd["text"].str?.takeIf { it.isNotEmpty() } ?: (k?.get("what")?.s ?: ""), lines = 8)
            Tag(L("mobile-task-output"))
            when {
                out["state"].s == "loading" -> SkeletonLines(120.dp)
                out["text"].s.isEmpty() -> Text(L("chat-background-no-output"), style = MaterialTheme.typography.bodySmall, color = y.dim)
                else -> SelectionContainer {
                    Text(out["text"].s, fontFamily = FontFamily.Monospace, fontSize = 11.5.sp, color = y.ink,
                        modifier = Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp)).background(y.code).padding(10.dp))
                }
            }
        }
        if (k != null && k["stoppable"].bool) Button(
            onClick = { if (sure) { Client.cmd("op" to "bg_stop", "thread" to thread, "id" to task); sure = false } else sure = true },
            colors = ButtonDefaults.buttonColors(containerColor = if (sure) y.err else y.bubble, contentColor = if (sure) Color.White else y.err),
            modifier = Modifier.fillMaxWidth().padding(horizontal = Space.card, vertical = 8.dp).testTag("task-stop")) {
            Text(L(if (sure) "mobile-task-stop-sure" else "chat-background-stop"), fontWeight = FontWeight.SemiBold)
        }
    }
}

/** the main conversation waits for an answer (a sub-agent's request comes in its parent's session): said in the
 *  sheet's list and in a sub-agent's conversation, with what it asks; a tap goes back to the main conversation's card */
@Composable
fun ParentWaits(parent: Long, go: () -> Unit) {
    val y = Y.c
    val t = Client.doc("thread:$parent").root
    Uses("thread:$parent")
    if (t["ask"].isNull) return
    Row(Modifier.padding(horizontal = Space.card, vertical = 6.dp).fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(y.wait.copy(alpha = 0.12f))
        .clickable(onClick = go).padding(horizontal = 14.dp, vertical = 10.dp).testTag("parent-waits"), verticalAlignment = Alignment.CenterVertically) {
        Icon(Icons.Filled.PanTool, null, tint = y.wait, modifier = Modifier.size(15.dp))
        Spacer(Modifier.width(10.dp))
        Column(Modifier.weight(1f)) {
            Text(L("mobile-sub-waiting"), style = MaterialTheme.typography.labelLarge, color = y.ink)
            t["ask"]["title"].str?.let { Text(askTitle(t["ask"]), style = MaterialTheme.typography.bodySmall, color = y.dim, maxLines = 2) }
        }
        Text(L("mobile-sub-waiting-go"), style = MaterialTheme.typography.labelLarge, color = y.accent)
    }
}
