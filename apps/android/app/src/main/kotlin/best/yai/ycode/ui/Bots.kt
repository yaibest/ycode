// What the bots wait for their owner with (the library's "bots" view; docs/design/bot/assistant.md BT8, BT13), at the top of the
// home page: a question answered by an option or in words, an automation it wants agreed to or not, one that stopped
// itself turned on again, a line for its memory taken or dropped. Requests of a bot's conversations are threads that wait,
// in the group under it. (iOS: Bots.swift)
package best.yai.ycode.ui

import androidx.compose.animation.animateContentSize
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.coreText
import kotlinx.coroutines.delay
import java.text.DateFormat
import java.util.Date
import java.util.Locale

private const val SHOWN = 3   // of what matters most; the rest opened in place

/** the group: its heading, its cards, "N more" */
fun LazyListScope.botsWaiting(all: Boolean, toggle: () -> Unit) {
    val r = Client.doc("bots").root
    val cards = r["waiting"].arr
    if (cards.isEmpty()) return
    item("bots") {
        Row(Modifier.fillMaxWidth().padding(top = 18.dp).padding(start = Space.side, end = 16.dp, top = 6.dp, bottom = 8.dp).testTag("bots-waiting"),
            verticalAlignment = Alignment.CenterVertically) {
            Dot(Y.c.wait)
            Spacer(Modifier.width(10.dp))
            Text(L("mobile-bots-waiting"), style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold, color = Y.c.ink)
            Spacer(Modifier.width(6.dp))
            Text("${r["count"].int}", style = MaterialTheme.typography.titleSmall, color = Y.c.dim)
        }
    }
    val rows = if (all) cards else cards.take(SHOWN)
    val more = cards.size > SHOWN
    val slots = rows.size + if (more) 1 else 0
    itemsIndexed(rows, key = { _, c -> "bot-${c["bot"].i64}-${c["kind"].s}-${c["id"].i64}" }) { i, c -> CardSlot(i, slots) { BotCard(c) } }
    if (more) item("bots-more") {
        CardSlot(slots - 1, slots) {
            TextButton(onClick = toggle, modifier = Modifier.padding(horizontal = 4.dp)) { Text(if (all) L("mobile-bots-less") else L("bothome-more", "n" to cards.size - SHOWN)) }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun BotCard(c: J) {
    val y = Y.c
    val kind = c["kind"].s
    val id = c["id"].i64
    var answer by rememberSaveable(id, kind) { mutableStateOf("") }
    var whole by remember(id, kind) { mutableStateOf(false) }
    var sent by remember(id, kind) { mutableStateOf(false) }   // answered: its buttons wait for the computer's word
    LaunchedEffect(sent) { if (sent) { delay(4000); sent = false } }   // (refused, or the link gone meanwhile: open to be answered again)
    val on = linked() && !sent
    fun send(vararg op: Pair<String, Any?>) { Client.cmd(*op); sent = true }
    val small = MaterialTheme.typography.bodySmall
    Column(Modifier.fillMaxWidth().animateContentSize().padding(horizontal = 16.dp, vertical = 14.dp).testTag("bot-card-$kind"), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(c["name"].s, style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.SemiBold, color = y.dim, maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f, fill = false))
            Text("  " + ago(c["at"].int), style = MaterialTheme.typography.labelMedium, color = y.faint)
            if (c["thread"].i64 > 0) {
                Spacer(Modifier.weight(1f))
                Text(L("bothome-open"), style = MaterialTheme.typography.labelLarge, color = y.accent,
                    modifier = Modifier.clickable { Nav.open(Route.Thread(c["thread"].i64)) }.padding(horizontal = 8.dp, vertical = 4.dp))
            }
        }
        Text(when (kind) {
            "new" -> L("bot-ask-new", "name" to c["title"].s)
            "change" -> L("bot-ask-change", "name" to c["title"].s)
            "delete" -> L("bot-ask-delete", "name" to c["title"].s)
            "purpose" -> L("bot-ask-purpose")
            "skill" -> L(if (c["changed"].bool) "botskill-would-change" else "botskill-would-learn", "name" to c["title"].s)
            else -> c["title"].s
        }, style = MaterialTheme.typography.titleSmall, color = y.ink)
        if (kind == "stopped") Text(L(if (c["watch"].bool) "bot-card-stopped-watch" else "bot-card-stopped"), style = small, color = y.wait)
        if (kind == "memory") c["from"].str?.takeIf { it.isNotEmpty() }?.let { Text(L("bothome-memory-from", "from" to it), style = small, color = y.dim) }
        if (kind == "skill") c["from"].str?.takeIf { it.isNotEmpty() }?.let { Text(L("botskill-from", "from" to coreText(it)), style = small, color = y.dim) }
        val check = c["check"].str ?: ""
        botWhen(c["when"])?.let { w ->
            Text(if (check.isEmpty()) w else w + " · " + L(if (c["changed"].bool) "bot-card-changed" else "bot-card-success"), style = small, color = y.dim)
        }
        if (check.isNotEmpty()) Text(check, style = small, fontFamily = Y.mono, color = y.dim, maxLines = if (whole) Int.MAX_VALUE else 3, overflow = TextOverflow.Ellipsis)
        c["detail"].str?.takeIf { it.isNotEmpty() }?.let {
            Text(coreText(it), style = small, color = y.dim, maxLines = if (whole) Int.MAX_VALUE else 4, overflow = TextOverflow.Ellipsis, modifier = Modifier.clickable { whole = !whole })
        }
        val main = ButtonDefaults.buttonColors(containerColor = y.ink, contentColor = y.bg)
        when (kind) {
            "question" -> {
                val options = c["options"].arr
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    options.forEachIndexed { i, o ->
                        val act = { send("op" to "bot_answer", "id" to id, "how" to "reply", "option" to i) }
                        if (i == 0) Button(act, enabled = on, colors = main, modifier = Modifier.testTag("bot-option-$i")) { Text(o.s) }
                        else FilledTonalButton(act, enabled = on, modifier = Modifier.testTag("bot-option-$i")) { Text(o.s) }
                    }
                }
                OutlinedTextField(answer, { answer = it.take(4096) }, placeholder = { Text(L(if (options.isEmpty()) "bot-ask-write" else "bot-ask-or-write")) },
                    maxLines = 4, enabled = on, modifier = Modifier.fillMaxWidth().testTag("bot-answer"))
                Row {
                    TextButton({ send("op" to "bot_answer", "id" to id, "how" to "dismiss") }, enabled = on) { Text(L("bot-ask-dismiss"), color = y.dim) }
                    Spacer(Modifier.weight(1f))
                    if (answer.isNotBlank()) Button({ send("op" to "bot_answer", "id" to id, "how" to "reply", "text" to answer) }, enabled = on, colors = main,
                        modifier = Modifier.testTag("bot-ask-send")) { Text(L("bot-ask-send")) }
                }
            }
            "stopped" -> Button({ send("op" to "automation_on", "id" to id) }, enabled = on, colors = main, modifier = Modifier.testTag("bot-card-resume")) { Text(L("bot-card-resume")) }
            "skill" -> {   // read whole, and agreed to, at the computer
                Text(L("botskill-phone"), style = small, color = y.dim)
                FilledTonalButton({ send("op" to "bot_skill_refuse", "bot" to c["bot"].i64, "name" to c["title"].s, "at" to c["at"].i64) }, enabled = on,
                    modifier = Modifier.testTag("botskill-refuse")) { Text(L("botskill-refuse")) }
            }
            "memory" -> Two(on, "botmem-take", "botmem-drop") { yes -> send("op" to "bot_memory", "bot" to c["bot"].i64, "id" to id, "take" to yes) }
            else -> Two(on, "bot-ask-agree", "bot-ask-refuse") { yes -> send("op" to "bot_answer", "id" to id, "how" to if (yes) "accept" else "refuse") }
        }
    }
}

@Composable
private fun Two(on: Boolean, yes: String, no: String, act: (Boolean) -> Unit) = Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
    Button({ act(true) }, enabled = on, colors = ButtonDefaults.buttonColors(containerColor = Y.c.ink, contentColor = Y.c.bg), modifier = Modifier.testTag(yes)) { Text(L(yes)) }
    FilledTonalButton({ act(false) }, enabled = on, modifier = Modifier.testTag(no)) { Text(L(no)) }
}

/** An automation's time in words, from the library's "when" (src/proto/cronsay.h; the window's ui_bot_when_words); null: none */
fun botWhen(w: J): String? {
    if (w.isNull) return null
    if (w["watch"].bool) return L("bot-when-watch")
    if (w["hook"].bool) return L("bot-when-hook")
    if (w["at"].i64 > 0) return L("bot-when-once", "when" to DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(w["at"].i64 * 1000)))
    w["cron"].str?.let { return it }
    val days = listOf("bot-sun", "bot-mon", "bot-tue", "bot-wed", "bot-thu", "bot-fri", "bot-sat", "bot-day-work")
    val n = w["day"].int
    val day = L(days.getOrNull(n) ?: "bot-day-every")
    val every = w["every"].int
    if (every == 0) return day + String.format(Locale.ROOT, " %02d:%02d", w["h"].int, w["m"].int)
    val each = when (every) { 1 -> L("bot-when-minute"); 60 -> L("bot-every-hour"); else -> L("bot-when-minutes", "n" to every) }
    if (!w["h"].isNull) return L("bot-when-window", "days" to day, "hours" to "${w["h"].int}–${w["h2"].int}", "each" to each)
    return if (n < 0) each else "$day · $each"
}
