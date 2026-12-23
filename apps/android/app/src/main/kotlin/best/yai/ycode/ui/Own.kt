// YCode's own tools in a conversation (plan 25, docs/design/agent/own-tools.md OT12): what a row says, in this app's
// language (the C library gives the parts: client/ownsay.h); a row about a conversation goes to it; one sent out is a card
// that says how it does now; a message another conversation sent is its cards; a request to call one lists every argument.
package best.yai.ycode.ui

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.ContentCopy
import androidx.compose.material.icons.outlined.Groups
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.coreText

/** to a conversation from a row or a card in another: back to it when it is under this one, else on top */
fun Nav.follow(thread: Long) {
    val r = Route.Thread(thread)
    if (stack.contains(r)) backTo(r) else if (split) detail.add(r) else open(r)
}

/** the name in a row's words: a title, or a text of its own ("conversation 12") */
private fun rowName(r: J): String = r["name_id"].str?.let { L(it, "n" to r["name_n"].int) } ?: coreText(r["name"].s)

/** An own tool's row in words (rowWords' part for them): its verb with the name and the number in it, what follows */
fun ownWords(r: J): Pair<String, String> {
    val name = rowName(r)
    val arg = if (r["arg_name"].bool) name else r["arg"].s
    val short = if (arg.isNotEmpty() && name.codePointCount(0, name.length) > 18) name.substring(0, name.offsetByCodePoints(0, 16)).trim() + "…" else name   // (words after it: they show too)
    return (r["verb"].str?.let { L(it, "name" to short, "n" to r["n"].int) } ?: "") to arg
}

/** its right end: how it ended and how long it took ("exit 2 · 12s"; a wait's the other way round) */
fun ownMeta(r: J): String {
    val how = r["how"].str?.let { L(it, "n" to r["how_n"].int) } ?: ""
    val ms = if (r["ms"].isNull) -1 else r["ms"].int
    val took = if (ms < 1000) "" else if (ms < 10000 && !r["took_first"].bool) "%.1fs".format(ms / 1000.0) else durationText(ms / 1000)
    return (if (r["took_first"].bool) listOf(took, how) else listOf(how, took)).filter { it.isNotEmpty() }.joinToString(" · ")
}

/** a conversation's state in a word and its color: waiting for you, running, an error; "" idle */
@Composable
private fun stateWord(now: J): Pair<String, Color> {
    val y = Y.c
    return when {
        now["waiting"].bool -> L("mobile-status-waiting") to y.wait
        now["running"].bool -> L("mobile-status-running") to y.run
        now["status"].s == "error" -> L("mobile-status-error") to y.err
        else -> "" to y.dim
    }
}

@Composable
private fun Modifier.card(): Modifier {
    val y = Y.c
    return this.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(y.bubble).border(1.dp, y.line.copy(alpha = 0.6f), RoundedCornerShape(14.dp))
}

/** a row whose tap goes elsewhere: what went in and what came out from a long press */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun OwnTap(go: () -> Unit, details: (() -> Unit)?, tag: String, content: @Composable () -> Unit) {
    var menu by remember { mutableStateOf(false) }
    Box {
        Box(Modifier.combinedClickable(onClick = go, onLongClick = details?.let { { menu = true } }).testTag(tag)) { content() }
        if (details != null) DropdownMenu(menu, onDismissRequest = { menu = false }) {
            DropdownMenuItem(text = { Text(L("mobile-own-details")) }, onClick = { menu = false; details() })
        }
    }
}

/** a conversation sent out: what it is, how it does now (the item's document follows it), its branch and files */
@Composable
fun SentCard(own: J, row: J) {
    val y = Y.c
    val now = own["now"]
    val (word, color) = stateWord(now)
    val facts = listOf(now["branch"].s, if (now["files"].int > 0) L("chat-card-files", "n" to now["files"].int) else "").filter { it.isNotEmpty() }
    Column(Modifier.card().padding(horizontal = 14.dp, vertical = 11.dp), verticalArrangement = Arrangement.spacedBy(5.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Outlined.Groups, null, tint = y.dim, modifier = Modifier.size(15.dp))
            Spacer(Modifier.width(8.dp))
            Text(ownWords(row).first + "  " + agentName(now["agent"].s), style = MaterialTheme.typography.bodySmall, color = y.dim, maxLines = 1,
                overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
            if (now["running"].bool && !now["waiting"].bool) { CircularProgressIndicator(Modifier.size(12.dp), strokeWidth = 1.5.dp, color = y.run); Spacer(Modifier.width(6.dp)) }
            if (word.isNotEmpty()) Text(word, style = MaterialTheme.typography.bodySmall, color = color)
            Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(16.dp))
        }
        Text(coreText(now["title"].s), style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Medium, color = y.ink, maxLines = 2, overflow = TextOverflow.Ellipsis)
        if (facts.isNotEmpty()) Text(facts.joinToString(" · "), style = MaterialTheme.typography.labelSmall, color = y.faint, maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
    }
}

/** the conversations a list named, each to be opened; the ones gone by their number */
@Composable
fun OwnList(own: J, go: (Long) -> Unit) {
    val y = Y.c
    var all by remember { mutableStateOf(false) }
    val ts = own["threads"].arr
    Column(Modifier.fillMaxWidth()) {
        for (t in if (all) ts else ts.take(8)) {
            val gone = t["gone"].bool
            Row(Modifier.fillMaxWidth().clickable(enabled = !gone) { go(t["id"].i64) }.heightIn(min = 40.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(t["title"].s.takeIf { it.isNotEmpty() }?.let(::coreText) ?: L("chat-own-nth", "n" to t["id"].int), style = MaterialTheme.typography.bodySmall,
                    color = if (gone) y.faint else y.ink, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                if (!gone) Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(16.dp))
            }
        }
        if (ts.size > 8 && !all) TextButton(onClick = { all = true }, contentPadding = PaddingValues(0.dp)) { Text(L("mobile-show-all"), style = MaterialTheme.typography.labelMedium) }
        if (own["more"].int > 0) Text(L("chat-own-more", "n" to own["more"].int), style = MaterialTheme.typography.labelSmall, color = y.faint, modifier = Modifier.padding(vertical = 4.dp))
    }
}

/** A message another conversation sent (a report, a task...), as its cards: from whom, how it ended, its words; the head
 *  opens that conversation. A long press copies the message as the agent got it. */
@Composable
fun MessageCards(thread: Long, cards: List<J>, text: String, go: (Long) -> Unit) {
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        cards.forEachIndexed { i, c ->
            val to = c["thread"].i64
            key(i) { MessageCard(c, text, if (to > 0 && !c["gone"].bool && to != thread) ({ go(to) }) else null) }
        }
    }
}

fun cardFrom(c: J): String = c["title"].s.takeIf { it.isNotEmpty() }?.let(::coreText) ?: c["agent"].s.takeIf { it.isNotEmpty() }?.let(::agentName) ?: "YCode"

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun MessageCard(c: J, whole: String, go: (() -> Unit)?) {
    val y = Y.c
    val ctx = LocalContext.current
    var all by remember { mutableStateOf(false) }
    var menu by remember { mutableStateOf(false) }
    val text = c["text"].s
    val long = text.length > 1200 || text.count { it == '\n' } >= 14
    Column(Modifier.card()) {
        Box {
            Column(Modifier.fillMaxWidth().combinedClickable(onClick = { go?.invoke() }, onLongClick = { menu = true }).testTag("card-head").padding(horizontal = 14.dp, vertical = 11.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(L(c["label"].s), style = MaterialTheme.typography.bodySmall, color = y.dim)
                    c["how"].str?.let {
                        Text("  " + L(it), style = MaterialTheme.typography.bodySmall, color = when (c["end"].s) { "error" -> y.err; "waiting" -> y.wait; "done" -> y.rev; else -> y.dim })
                    }
                    Spacer(Modifier.weight(1f))
                    if (go != null) Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(16.dp))
                }
                Text(cardFrom(c), style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.SemiBold, color = y.ink, maxLines = 2, overflow = TextOverflow.Ellipsis)
                cardFacts(c).takeIf { it.isNotEmpty() }?.let { Text(it, style = MaterialTheme.typography.labelSmall, color = y.faint, maxLines = 2) }
            }
            DropdownMenu(menu, onDismissRequest = { menu = false }) {
                DropdownMenuItem(text = { Text(L("mobile-copy")) }, leadingIcon = { Icon(Icons.Outlined.ContentCopy, null) }, onClick = { menu = false; copyText(ctx, whole) })
            }
        }
        if (text.isNotEmpty()) Column(Modifier.padding(start = 14.dp, end = 14.dp, bottom = 11.dp)) {
            key(all) { StreamedText(if (long && !all) start(text) else text, true) }
            if (long) TextButton(onClick = { all = !all }, contentPadding = PaddingValues(0.dp)) {
                Text(L(if (all) "chat-card-less-text" else "chat-card-more-text"), style = MaterialTheme.typography.labelMedium)
            }
            if (c["cut"].int > 0) Text(L("chat-card-cut", "size" to countText(c["cut"].int)), style = MaterialTheme.typography.labelSmall, color = y.faint)
        }
    }
}

private fun start(s: String): String {
    val lines = s.split('\n').take(14).joinToString("\n")
    return if (lines.length > 900) lines.take(900).let { if (it.last().isHighSurrogate()) it.dropLast(1) else it } + "…" else lines
}

private fun cardFacts(c: J): String {
    val f = mutableListOf<String>()
    if (c["secs"].int > 0) f.add(durationText(c["secs"].int))
    if (c["tokens"].int > 0) f.add(L("chat-card-spent", "n" to countText(c["tokens"].int)))
    if (c["branch"].s.isNotEmpty()) f.add(L("chat-card-branch", "name" to c["branch"].s))
    if (c["files"].int > 0) f.add(L("chat-card-files", "n" to c["files"].int))
    if (c["ahead"].int > 0) f.add(L("chat-card-ahead", "n" to c["ahead"].int))
    if (c["dirty"].int > 0) f.add(L("chat-card-dirty", "n" to c["dirty"].int))
    return f.joinToString(" · ")
}

// ---- a request to call one ----

/** What a request asks, in a line: YCode's own tools in words ("Write to another conversation: X"), any other as it says it */
fun askTitle(ask: J): String {
    val own = ask["own"]
    if (own.isNull) return coreText(ask["title"].s)
    val what = L(own["kind"].s, "name" to own["tool"].s)
    val about = own["about"].s.takeIf { it.isNotEmpty() }?.let(::coreText) ?: if (own["thread"].i64 > 0) L("chat-own-nth", "n" to own["thread"].int) else ""
    return if (about.isEmpty()) what else L("chat-own-ask-about", "what" to what, "name" to about)
}

/** Every argument the agent gave (client/ownask.h: none left out), a line each, the long ones last in a block of their own */
@Composable
fun OwnAskRows(own: J, detail: String) {
    val y = Y.c
    Box(Modifier.fillMaxWidth().heightIn(max = 220.dp).clip(RoundedCornerShape(10.dp)).background(y.code).verticalScroll(rememberScrollState()).padding(11.dp).testTag("ask-own")) {
        SelectionContainer {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (own["cut"].bool) {
                    Text(L("chat-own-ask-cut"), style = MaterialTheme.typography.bodySmall, color = y.wait)
                    Text(detail, fontFamily = FontFamily.Monospace, fontSize = 11.5.sp, color = y.ink)
                }
                for (r in own["rows"].arr) {
                    val label = r["label"].str?.let { L(it) } ?: r["key"].s
                    val face = if (r["label"].isNull) FontFamily.Monospace else null
                    if (r["block"].bool) Column(verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text(label, style = MaterialTheme.typography.labelMedium, fontFamily = face, color = y.dim)
                        Text(rowValue(r), style = MaterialTheme.typography.bodySmall, color = y.ink)
                    } else Row {
                        Text(label, style = MaterialTheme.typography.labelMedium, fontFamily = face, color = y.dim, modifier = Modifier.width(96.dp))
                        Spacer(Modifier.width(10.dp))
                        Text(rowValue(r), style = MaterialTheme.typography.bodySmall, color = y.ink, modifier = Modifier.weight(1f))
                    }
                }
            }
        }
    }
}

private fun rowValue(r: J): String {
    val id = r["text"].str ?: return coreText(r["value"].s)
    val v = r["var"].str ?: return L(id)
    return L(id, v to if (v == "n") r["value"].s.toIntOrNull() ?: 0 else r["value"].s)
}
