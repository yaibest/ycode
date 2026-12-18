// The composer: the text over a row of ＋ and the permission (left), the agent's mark with model · thinking and the
// context ring (right), send (stop while it runs and nothing is written). Its three sheets: the model (and the agent),
// the permission, the context. "/" at the start lists the agent's commands and YCode's own; "@" at the end the folder's
// files. What is written and not sent is kept (Drafts).
package best.yai.ycode.ui

import android.graphics.BitmapFactory
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.outlined.InsertDriveFile
import androidx.compose.material.icons.filled.ArrowUpward
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Stop
import androidx.compose.material.icons.outlined.Add
import androidx.compose.material.icons.outlined.AlternateEmail
import androidx.compose.material.icons.outlined.AutoAwesome
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.GppGood
import androidx.compose.material.icons.outlined.GppMaybe
import androidx.compose.material.icons.outlined.Image
import androidx.compose.material.icons.outlined.RemoveModerator
import androidx.compose.material.icons.outlined.Shield
import androidx.compose.material.icons.filled.Shield
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SecondaryTabRow
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Switch
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.Drafts
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText
import java.io.ByteArrayOutputStream
import java.util.concurrent.Executors

private enum class ComposerSheet { Model, Permission, Context }
private var nextAttach = 1                                 // the app's own count for pictures sent (given back in "attached")
private val pictures = Executors.newSingleThreadExecutor() // (a picture read and made a PNG off the main thread)

@Composable
fun Composer(thread: Long, project: Long, agent: String, configs: J, running: Boolean = false, threadDoc: J = J.NULL,
             onSend: ((String, List<String>) -> Unit)? = null, onPickAgent: ((String) -> Unit)? = null,
             onSetOption: ((String, String) -> Unit)? = null, extra: (@Composable () -> Unit)? = null, autofocus: Boolean = false) {
    val y = Y.c
    val ctx = LocalContext.current
    val draftKey = Drafts.key(thread, project)
    var value by remember(draftKey) { mutableStateOf(TextFieldValue(Drafts.text(draftKey).let { it }, TextRange(Drafts.text(draftKey).length))) }
    val text = value.text
    fun setText(s: String) { value = TextFieldValue(s, TextRange(s.length)); Drafts.set(draftKey, s) }
    var steer by remember { mutableStateOf(false) }
    var sheet by remember { mutableStateOf<ComposerSheet?>(null) }
    var plus by remember { mutableStateOf(false) }
    val waiting = remember { mutableStateListOf<Int>() }   // pictures sent to the host, their paths not back yet
    val files = remember { mutableStateListOf<String>() }  // their paths there, for the message
    val focus = remember { FocusRequester() }
    var focused by remember { mutableStateOf(false) }
    val on = linked()
    val agentDoc = Client.doc("agents").root["agents"].arr.firstOrNull { it["id"].s == agent } ?: J.NULL
    val acp = agentDoc["driver"].s == "acp"
    val canSteer = agentDoc["driver"].s in listOf("claude", "codex")
    val all = configs.arr
    val mode = all.firstOrNull { it["category"].s == "mode" || it["id"].s == "mode" }
    val root = if (thread != 0L) threadDoc["root"].i64 else Client.doc("projects").root["projects"].arr.firstOrNull { it["id"].i64 == project }?.get("root")?.i64 ?: 0L

    // (what was quoted from Files, a message gone back to: into the text)
    LaunchedEffect(Nav.quote) { Nav.quote?.let { q -> setText(text + (if (text.isEmpty()) "" else " ") + "@$q "); Nav.quote = null } }
    LaunchedEffect(Nav.refill) { Nav.refill?.let { r -> setText(r); Nav.refill = null; focus.requestFocus() } }
    LaunchedEffect(running) { if (!running) steer = false }
    LaunchedEffect(Unit) { if (autofocus) focus.requestFocus() }
    // a picture's path on the host has come back (EV_ATTACHED, by the seq it was sent with)
    val app = Client.doc("app")
    LaunchedEffect(app.ver) {
        for (a in app.root["attached"].arr) {
            val seq = a["seq"].int
            if (seq !in waiting) continue
            waiting.remove(seq)
            a["path"].str?.let { files.add(it) }
        }
    }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickMultipleVisualMedia(4)) { uris -> uris.forEach { attach(ctx, it, thread, project, waiting) } }

    val own = remember(all, thread) { ownCommands(all, thread) }
    fun doOwn(o: OwnCommand, args: String) {
        when (o) {
            OwnCommand.MODEL, OwnCommand.EFFORT -> sheet = ComposerSheet.Model
            OwnCommand.RENAME -> Client.cmd("op" to "rename_thread", "thread" to thread, "title" to args)
            OwnCommand.CLEAR -> Nav.open(Route.Draft(project))
        }
    }
    fun send() {
        val s = text.trim()
        if (s.isEmpty() || !linkedNow()) return   // (not reached: what is written stays)
        if (ownSent(s, own)?.let { (o, args) -> doOwn(o, args); true } == true) { setText(""); return }
        if (onSend != null) onSend(s, files.toList())
        else Client.cmd("op" to "prompt", "thread" to thread, "text" to s, "files" to files.toList(), "steer" to (running && steer))
        setText("")
        files.clear()
    }

    Column(Modifier.padding(horizontal = Space.card).padding(bottom = 6.dp).fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(y.bubble)
        .border(1.dp, y.line.copy(alpha = 0.6f), RoundedCornerShape(26.dp)).padding(start = 16.dp, end = 10.dp, top = 8.dp, bottom = 8.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp)) {
        if (files.isNotEmpty() || waiting.isNotEmpty()) Row(Modifier.horizontalScroll(rememberScrollState()).padding(top = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (f in files) Row(Modifier.clip(CircleShape).background(y.fill).padding(start = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                Icon(Icons.Outlined.Image, null, modifier = Modifier.size(14.dp), tint = y.dim)
                Text(f.substringAfterLast('/'), style = MaterialTheme.typography.labelMedium, maxLines = 1, modifier = Modifier.padding(start = 4.dp).widthIn(max = 160.dp))
                IconButton(onClick = { files.remove(f) }, modifier = Modifier.size(32.dp)) { Icon(Icons.Filled.Close, L("mobile-a11y-remove-attachment"), modifier = Modifier.size(14.dp)) }
            }
            for (w in waiting) Box(Modifier.clip(CircleShape).background(y.fill).padding(8.dp)) { CircularProgressIndicator(Modifier.size(14.dp), strokeWidth = 2.dp) }
        }
        val slash = slashQuery(text)
        val mention = mentionQuery(text)
        if (slash != null && agent.isNotEmpty()) SlashList(thread, agent, slash, own) { e ->
            if (e.own != null && e.own != OwnCommand.RENAME) { setText(""); doOwn(e.own, "") } else setText("/" + e.name + " ")
        } else if (mention != null && root != 0L) MentionList(root, mention.second) { path -> setText(text.substring(0, mention.first) + "@" + path + " ") }
        TextField(value, { value = it; Drafts.set(draftKey, it.text) }, maxLines = 8,
            placeholder = { Text(placeholder(thread, running, steer, agent), style = MaterialTheme.typography.bodyLarge) },
            textStyle = MaterialTheme.typography.bodyLarge, modifier = Modifier.fillMaxWidth().focusRequester(focus).onFocusChanged { focused = it.isFocused }.testTag("composer"),
            colors = TextFieldDefaults.colors(focusedContainerColor = Color.Transparent, unfocusedContainerColor = Color.Transparent,
                focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent))
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box {
                IconButton(onClick = { plus = true }, modifier = Modifier.size(40.dp).testTag("attach")) {
                    Box(Modifier.size(30.dp).border(1.dp, y.line, CircleShape), contentAlignment = Alignment.Center) { Icon(Icons.Outlined.Add, L("mobile-a11y-attach"), modifier = Modifier.size(18.dp)) }
                }
                DropdownMenu(plus, onDismissRequest = { plus = false }) {
                    DropdownMenuItem(text = { Text(L("mobile-attach-photo")) }, leadingIcon = { Icon(Icons.Outlined.Image, null) },
                        onClick = { plus = false; pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) })
                    DropdownMenuItem(text = { Text(L("mobile-attach-file")) }, leadingIcon = { Icon(Icons.Outlined.AlternateEmail, null) },
                        onClick = { plus = false; setText("$text@"); focus.requestFocus() })
                }
            }
            if (mode != null || acp) IconButton(onClick = { sheet = ComposerSheet.Permission }, modifier = Modifier.size(40.dp).testTag("permission")) {
                val auto = threadDoc["auto_approve"].bool
                val v = mode?.get("currentValue")?.s?.lowercase() ?: ""
                val first = mode?.get("options")?.arr?.firstOrNull()?.get("value")?.s == mode?.get("currentValue")?.s
                Icon(when { auto -> Icons.Outlined.GppGood; dangerous(v) -> Icons.Outlined.RemoveModerator; mode == null || first -> Icons.Outlined.Shield; else -> Icons.Filled.Shield },
                    L("mobile-a11y-permission"), tint = when { auto -> y.rev; dangerous(v) -> y.err; else -> y.ink }, modifier = Modifier.size(20.dp))
            }
            if (running && canSteer) Text(L(if (steer) "mobile-steer" else "mobile-queue"), style = MaterialTheme.typography.labelMedium,
                color = if (steer) y.wait else y.dim, modifier = Modifier.clip(CircleShape).background(if (steer) y.wait.copy(alpha = 0.18f) else y.fill)
                    .clickable { steer = !steer }.padding(horizontal = 10.dp, vertical = 6.dp))
            extra?.invoke()
            Spacer(Modifier.weight(1f))
            Row(Modifier.clip(RoundedCornerShape(8.dp)).clickable { sheet = ComposerSheet.Model }.heightIn(min = 40.dp).padding(horizontal = 6.dp).testTag("model"),
                verticalAlignment = Alignment.CenterVertically) {
                val next = threadDoc["agent_next"]["agent"].str
                AgentMark(next ?: agent, 16.dp)
                Spacer(Modifier.width(5.dp))
                if (next != null) Text(agentName(next) + (threadDoc["agent_next"]["model"].str?.let { " · $it" } ?: ""), style = MaterialTheme.typography.labelMedium,
                    fontWeight = FontWeight.SemiBold, color = y.accent, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.widthIn(max = 150.dp))
                else Text(modelLabel(all, agent), style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.SemiBold, color = y.ink, maxLines = 1,
                    overflow = TextOverflow.Ellipsis, modifier = Modifier.widthIn(max = 150.dp))
            }
            if (thread != 0L && threadDoc["usage"]["context"].int > 0) {
                val used = threadDoc["usage"]["tokens"].int
                val size = threadDoc["usage"]["context"].int
                IconButton(onClick = { sheet = ComposerSheet.Context }, modifier = Modifier.size(40.dp)
                    .semantics { contentDescription = L("mobile-a11y-context", "pct" to minOf(100, used * 100 / maxOf(1, size))) }) { ContextRing(used, size) }
            }
            if (running && text.isEmpty()) {
                IconButton(onClick = { Client.cmd("op" to if (threadDoc["force_stop"].bool) "force_stop" else "stop", "thread" to thread) }, enabled = on, modifier = Modifier.size(40.dp).testTag("stop")) {
                    Box(Modifier.size(32.dp).clip(CircleShape).background(if (on) y.ink else y.fill), contentAlignment = Alignment.Center) {
                        Icon(Icons.Filled.Stop, L("mobile-stop"), tint = y.bg, modifier = Modifier.size(16.dp))
                    }
                }
            } else {
                val empty = text.isBlank() || !on
                IconButton(onClick = ::send, enabled = !empty, modifier = Modifier.size(40.dp).testTag("send")) {
                    Box(Modifier.size(32.dp).clip(CircleShape).background(if (empty) y.fill else y.ink), contentAlignment = Alignment.Center) {
                        Icon(Icons.Filled.ArrowUpward, L("mobile-a11y-send"), tint = if (empty) y.faint else y.bg, modifier = Modifier.size(18.dp))
                    }
                }
            }
        }
    }
    when (sheet) {
        ComposerSheet.Model -> ModelSheet(thread, agent, configs, running, onPickAgent, onSetOption, threadDoc["agent_next"]["agent"].str) { sheet = null }
        ComposerSheet.Permission -> PermissionSheet(thread, agent, configs, threadDoc["auto_approve"].bool, acp, onSetOption) { sheet = null }
        ComposerSheet.Context -> ContextSheet(thread, threadDoc, agent) { sheet = null }
        null -> {}
    }
}

private fun placeholder(thread: Long, running: Boolean, steer: Boolean, agent: String): String = when {
    running -> L(if (steer) "mobile-reply-steer" else "mobile-reply-queued")
    thread == 0L -> L("mobile-draft-placeholder", "agent" to agentName(agent))
    else -> L("mobile-reply")
}

private fun modelLabel(all: List<J>, agent: String): String {
    val m = all.firstOrNull { it["category"].s == "model" || it["id"].s == "model" } ?: return agentName(agent)
    var s = optionName(m, m["currentValue"].s)
    thinkingConfig(all)?.let { s += " · " + optionName(it, it["currentValue"].s) }
    return s
}

/** a picture from the library, as a PNG to the host (its path comes back in "app"'s attached) */
private fun attach(ctx: android.content.Context, uri: Uri, thread: Long, project: Long, waiting: MutableList<Int>) {
    val seq = nextAttach++
    waiting.add(seq)
    val main = android.os.Handler(android.os.Looper.getMainLooper())
    pictures.execute {
        val png = runCatching {
            val bm = ctx.contentResolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it) } ?: return@runCatching null
            ByteArrayOutputStream().also { bm.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, it) }.toByteArray()
        }.getOrNull()
        main.post { if (png == null || !Client.attach(thread, project, seq, 0, null, png)) waiting.remove(seq) }
    }
}

/** a mode value that lets everything through (Claude's bypassPermissions, Codex's full access, an ACP agent's own) */
fun dangerous(v: String) = "bypass" in v || "full" in v || "danger" in v || "yolo" in v

/** an option's name as the agent gave it, translated when it is one of the core's */
fun optionName(cfg: J, value: String): String = flatOptions(cfg).firstOrNull { it["value"].s == value }?.let { coreText(it["name"].str ?: value) } ?: coreText(value)
fun flatOptions(cfg: J): List<J> = cfg["options"].arr.flatMap { if (it["options"].arr.isEmpty()) listOf(it) else it["options"].arr }
fun thinkingConfig(all: List<J>): J? = all.firstOrNull { it["category"].s.startsWith("thought") || it["id"].s.startsWith("thought") || it["id"].s == "effort" || it["id"].s == "thinking" }

/** the agent's options with the values chosen in a draft as their current ones */
fun patched(configs: J, chosen: Map<String, String>): J {
    if (chosen.isEmpty()) return configs
    val arr = configs.v as? org.json.JSONArray ?: return configs
    val out = org.json.JSONArray()
    for (i in 0 until arr.length()) {
        val c = arr.optJSONObject(i)
        val id = c?.optString("id")
        if (c != null && id != null && chosen.containsKey(id)) out.put(org.json.JSONObject(c.toString()).put("currentValue", chosen[id])) else out.put(arr.opt(i))
    }
    return J(out)
}

// ---- the sheets ----

/** The model sheet, in two tabs. Model: the thinking level (segmented), then the models this session reported, with a
 *  search when there are many. Agent: in a draft, the agent to start with; in a thread, another to switch to (with one
 *  of its models). While the turn runs it only shows. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ModelSheet(thread: Long, agent: String, configs: J, locked: Boolean, onPickAgent: ((String) -> Unit)?, onSetOption: ((String, String) -> Unit)?,
                       next: String?, done: () -> Unit) {
    val y = Y.c
    var tab by rememberSaveable { mutableIntStateOf(0) }
    var query by remember { mutableStateOf("") }
    var other by remember { mutableStateOf<String?>(null) }   // another agent's models shown (a thread's switch)
    val all = configs.arr
    val model = all.firstOrNull { it["category"].s == "model" || it["id"].s == "model" }
    val thinking = thinkingConfig(all)
    val agents = Client.doc("agents").root["agents"].arr
    val models = model?.let(::flatOptions) ?: emptyList()
    fun set(cfg: J, v: String) {
        if (locked) return
        if (thread == 0L) onSetOption?.invoke(cfg["id"].s, v) else Client.cmd("op" to "set_config", "thread" to thread, "id" to cfg["id"].s, "value" to v)
    }
    ModalBottomSheet(onDismissRequest = done, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = false)) {
        if (other != null) { AgentModels(other!!, back = { other = null }) { m ->
            Client.cmd(buildMap { put("op", "set_agent"); put("thread", thread); put("agent", other); if (m != null) put("model", m) }); done()
        }; return@ModalBottomSheet }
        SecondaryTabRow(selectedTabIndex = tab) {
            Tab(tab == 0, { tab = 0 }, text = { Text(L("mobile-model")) })
            Tab(tab == 1, { tab = 1 }, text = { Text(L("mobile-agent")) }, modifier = Modifier.testTag("tab-agent"))
        }
        if (locked) Text(L("mobile-busy-locked"), style = MaterialTheme.typography.bodySmall, color = y.wait, modifier = Modifier.padding(16.dp))
        LazyColumn(Modifier.fillMaxWidth().heightIn(max = 560.dp).testTag("model-list")) {
            if (tab == 0) {
                if (thinking != null) item("thinking") {
                    Column(Modifier.padding(16.dp)) {
                        Text(L("mobile-thinking"), style = MaterialTheme.typography.labelLarge, color = y.dim)
                        Spacer(Modifier.height(8.dp))
                        val opts = flatOptions(thinking)
                        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
                            opts.forEachIndexed { i, o ->
                                SegmentedButton(selected = o["value"].s == thinking["currentValue"].s, onClick = { set(thinking, o["value"].s) }, enabled = !locked,
                                    shape = SegmentedButtonDefaults.itemShape(i, opts.size)) { Text(coreText(o["name"].s), maxLines = 1) }
                            }
                        }
                    }
                }
                if (models.size >= 8) item("search") {
                    OutlinedTextField(query, { query = it }, singleLine = true, placeholder = { Text(L("mobile-search-models")) }, modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp))
                }
                if (model == null || models.isEmpty()) item("none") { Text(L("mobile-model-none"), color = y.dim, modifier = Modifier.padding(16.dp)) }
                else {
                    item("head") { Text(agentName(agent), style = MaterialTheme.typography.labelLarge, color = y.dim, modifier = Modifier.padding(start = 16.dp, top = 12.dp, bottom = 4.dp)) }
                    val shown = if (query.isEmpty()) models else models.filter { coreText(it["name"].s).contains(query, true) || it["value"].s.contains(query, true) }
                    items(shown, key = { "m-" + it["value"].s }) { o ->
                        OptionRow(coreText(o["name"].s), o["description"].str?.let(::coreText), o["value"].s == model["currentValue"].s, !locked) { set(model, o["value"].s) }
                    }
                }
            } else if (thread == 0L) {
                items(agents, key = { "a-" + it["id"].s }) { a ->
                    val usable = a["available"].isNull || a["available"].bool
                    AgentRow(a, usable, a["id"].s == agent, Modifier.testTag("agent-" + a["id"].s)) { onPickAgent?.invoke(a["id"].s); tab = 0 }
                }
                item("note") { Text(L("mobile-agent-model-note"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp)) }
            } else {
                agents.firstOrNull { it["id"].s == agent }?.let { me ->
                    item("me") {
                        AgentRow(me, true, next == null, Modifier.testTag("agent-$agent"), enabled = next != null) {   // (its own again: the switch undone)
                            Client.cmd("op" to "set_agent", "thread" to thread, "agent" to agent); done()
                        }
                    }
                }
                items(agents.filter { it["id"].s != agent && (it["available"].isNull || it["available"].bool) }, key = { "o-" + it["id"].s }) { a ->
                    AgentRow(a, true, a["id"].s == next, Modifier.testTag("agent-" + a["id"].s), chevron = true) { other = a["id"].s }
                }
                item("note") { Text(L("mobile-switch-note"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp)) }
            }
            item("end") { Spacer(Modifier.height(24.dp)) }
        }
    }
}

@Composable
private fun OptionRow(name: String, desc: String?, current: Boolean, enabled: Boolean, tag: String? = null, pick: () -> Unit) {
    val y = Y.c
    ListItem(headlineContent = { Text(name) }, supportingContent = desc?.takeIf { it.isNotEmpty() }?.let { { Text(it, maxLines = 2, overflow = TextOverflow.Ellipsis) } },
        trailingContent = if (current) { { Icon(Icons.Filled.Check, null, tint = y.accent) } } else null,
        colors = ListItemDefaults.colors(containerColor = Color.Transparent),
        modifier = Modifier.clickable(enabled = enabled, onClick = pick).then(if (tag != null) Modifier.testTag(tag) else Modifier))
}

@Composable
private fun AgentRow(a: J, usable: Boolean, current: Boolean, modifier: Modifier = Modifier, enabled: Boolean = usable, chevron: Boolean = false, pick: () -> Unit) {
    val y = Y.c
    val why = a["missing"].str ?: if (usable) null else L("mobile-not-connected")
    ListItem(leadingContent = { Box(Modifier.then(if (usable) Modifier else Modifier.padding(0.dp))) { AgentMark(a["id"].s, 26.dp) } },
        headlineContent = { Text(a["name"].s, color = if (usable) y.ink else y.dim) },
        supportingContent = (why ?: a["detail"].str)?.let { { Text(it, maxLines = 1, overflow = TextOverflow.Ellipsis) } },
        trailingContent = { if (current) Icon(Icons.Filled.Check, null, tint = y.accent) else if (chevron) Icon(Icons.Outlined.ChevronRight, null, tint = y.faint) },
        colors = ListItemDefaults.colors(containerColor = Color.Transparent),
        modifier = modifier.clickable(enabled = enabled, onClick = pick))
}

/** another agent's models, to switch to it with one of them: what it reported last (agentopts:<agent>), its default
 *  first; one never run has only its default */
@Composable
private fun AgentModels(agent: String, back: () -> Unit, picked: (String?) -> Unit) {
    val y = Y.c
    val key = "agentopts:$agent"
    val all = Client.doc(key).root["options"].arr
    val model = all.firstOrNull { it["category"].s == "model" || it["id"].s == "model" }
    val models = model?.let(::flatOptions) ?: emptyList()
    var query by remember { mutableStateOf("") }
    Uses(key)
    androidx.activity.compose.BackHandler(onBack = back)
    Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(horizontal = 4.dp)) {
        BackIconButton(back)
        AgentMark(agent, 22.dp)
        Text(agentName(agent), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(start = 10.dp))
    }
    LazyColumn(Modifier.fillMaxWidth().heightIn(max = 560.dp)) {
        item("default") {
            ListItem(leadingContent = { Icon(Icons.Outlined.AutoAwesome, null) }, headlineContent = { Text(L("mobile-agent-default-model")) },
                colors = ListItemDefaults.colors(containerColor = Color.Transparent), modifier = Modifier.clickable { picked(null) }.testTag("agent-model-default"))
        }
        if (models.size >= 8) item("search") {
            OutlinedTextField(query, { query = it }, singleLine = true, placeholder = { Text(L("mobile-search-models")) }, modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp))
        }
        if (models.isNotEmpty()) {
            val shown = if (query.isEmpty()) models else models.filter { coreText(it["name"].s).contains(query, true) || it["value"].s.contains(query, true) }
            items(shown, key = { it["value"].s }) { o -> OptionRow(coreText(o["name"].s), o["description"].str?.let(::coreText), false, true, "agent-model-" + o["value"].s) { picked(o["value"].s) } }
        } else if (Client.doc(key).present) item("unknown") { Text(L("mobile-agent-models-unknown"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp)) }
        item("end") { Spacer(Modifier.height(24.dp)) }
    }
}

@Composable
fun BackIconButton(back: () -> Unit) {
    IconButton(onClick = back) { Icon(Icons.AutoMirrored.Filled.ArrowBack, L("mobile-a11y-back")) }
}

/** the agent's own modes (only what it reported; the one that lets everything through in red), and for an ACP agent
 *  YCode's answering for you, apart: it is not one of the agent's modes */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun PermissionSheet(thread: Long, agent: String, configs: J, auto: Boolean, acp: Boolean, onSetOption: ((String, String) -> Unit)?, done: () -> Unit) {
    val y = Y.c
    val mode = configs.arr.firstOrNull { it["category"].s == "mode" || it["id"].s == "mode" }
    ModalBottomSheet(onDismissRequest = done) {
        Text(L("mobile-permission"), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp))
        LazyColumn(Modifier.heightIn(max = 560.dp)) {
            if (mode != null) {
                items(flatOptions(mode), key = { it["value"].s }) { o ->
                    val danger = dangerous(o["value"].s.lowercase())
                    ListItem(headlineContent = { Text(coreText(o["name"].s), color = if (danger) y.err else y.ink) },
                        supportingContent = o["description"].str?.takeIf { it.isNotEmpty() }?.let { { Text(coreText(it)) } },
                        trailingContent = if (o["value"].s == mode["currentValue"].s) { { Icon(Icons.Filled.Check, null, tint = y.accent) } } else null,
                        colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                        modifier = Modifier.clickable {
                            if (thread == 0L) onSetOption?.invoke(mode["id"].s, o["value"].s) else Client.cmd("op" to "set_config", "thread" to thread, "id" to mode["id"].s, "value" to o["value"].s)
                        })
                }
                item("note") { Text(L("mobile-perm-note", "agent" to agentName(agent)), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp)) }
            }
            if (acp && thread != 0L) item("auto") {
                HorizontalDivider(color = y.line)
                Text(L("mobile-auto-section"), style = MaterialTheme.typography.labelLarge, color = y.dim, modifier = Modifier.padding(start = 16.dp, top = 12.dp))
                ListItem(headlineContent = { Text(L("mobile-auto-title")) }, supportingContent = { Text(L("mobile-auto-desc")) },
                    trailingContent = { Switch(auto, { Client.cmd("op" to "set_config", "thread" to thread, "id" to "_auto", "value" to if (it) "1" else "0") }) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent))
            }
            item("end") { Spacer(Modifier.height(24.dp)) }
        }
    }
}

/** the thread's context and spending; compact when the agent has the command */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ContextSheet(thread: Long, t: J, agent: String, done: () -> Unit) {
    val y = Y.c
    val used = t["usage"]["tokens"].int
    val size = t["usage"]["context"].int
    val driver = Client.doc("agents").root["agents"].arr.firstOrNull { it["id"].s == agent }?.get("driver")?.s ?: ""
    ModalBottomSheet(onDismissRequest = done) {
        Column(Modifier.padding(horizontal = 16.dp).padding(bottom = 32.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Text(L("mobile-context"), style = MaterialTheme.typography.titleMedium)
            Row { Text(L("mobile-context-used"), modifier = Modifier.weight(1f)); Text("${countText(used)} / ${countText(size)} · ${if (size > 0) used * 100 / size else 0}%", color = y.dim) }
            LinearProgressIndicator(progress = { if (size > 0) minOf(1f, used.toFloat() / size) else 0f }, modifier = Modifier.fillMaxWidth())
            t["usage"]["cost"].str?.takeIf { it.isNotEmpty() }?.let { Row { Text(L("mobile-context-cost"), modifier = Modifier.weight(1f)); Text(it, color = y.dim) } }
            if (driver == "claude" || driver == "codex") {
                HorizontalDivider(color = y.line)
                ListItem(headlineContent = { Text(L("mobile-compact")) }, supportingContent = { Text(L("mobile-compact-desc")) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                    modifier = Modifier.clickable { Client.cmd("op" to "prompt", "thread" to thread, "text" to "/compact", "files" to emptyList<String>()); done() })
            }
        }
    }
}

// ---- "/" commands (the window's composer.c slash_menu) ----

/** YCode's own commands (composer.c OWN_NAMES) */
enum class OwnCommand(val word: String) {
    MODEL("model"), EFFORT("effort"), RENAME("rename"), CLEAR("clear");
    val label: String get() = L("mobile-cmd-$word")
    val hint: String get() = if (this == RENAME) "<name>" else ""
}

class SlashEntry(val name: String, val description: String, val hint: String, val group: Int, val own: OwnCommand?)

/** YCode's own "/" commands offered here (composer.c own_offered): what they need */
private fun ownCommands(all: List<J>, thread: Long): List<OwnCommand> {
    val out = mutableListOf<OwnCommand>()
    if (all.any { it["category"].s == "model" || it["id"].s == "model" }) out.add(OwnCommand.MODEL)
    if (thinkingConfig(all) != null) out.add(OwnCommand.EFFORT)
    if (thread != 0L) out.add(OwnCommand.RENAME)
    out.add(OwnCommand.CLEAR)
    return out
}

/** "/name args" sent: YCode's own (done here), else null (the agent's, sent as text) */
private fun ownSent(s: String, own: List<OwnCommand>): Pair<OwnCommand, String>? {
    if (!s.startsWith("/")) return null
    val word = s.drop(1).takeWhile { !it.isWhitespace() }
    val args = s.drop(1 + word.length).trim()
    val o = own.firstOrNull { it.word == word } ?: return null
    if ((o == OwnCommand.MODEL || o == OwnCommand.EFFORT) && args.isNotEmpty()) return null   // ("/model opus": the agent's own)
    if (o == OwnCommand.RENAME && args.isEmpty()) return null
    return o to args
}

private const val SLASH_SHOWN = 60   // matches listed (SLASH_SHOWN); the rest found by typing more
private val SLASH_GROUPS = listOf("builtin", "project", "user", "skill", "plugin", "other")

/** the "/query" being typed: the whole text, one word; null none */
fun slashQuery(text: String): String? = if (text.startsWith("/") && text.none { it == ' ' || it == '\n' || it == '\t' }) text.drop(1) else null

/** the "@query" at the end: where its "@" is and what follows; null none */
fun mentionQuery(text: String): Pair<Int, String>? {
    val at = text.lastIndexOf('@')
    if (at < 0) return null
    if (at > 0 && !text[at - 1].isWhitespace()) return null   // (an address, not a mention)
    val q = text.substring(at + 1)
    if (q.any { it.isWhitespace() } || q.length > 120) return null
    return at to q
}

private fun slashMatches(q: String, commands: List<J>, own: List<OwnCommand>): List<SlashEntry> {
    val all = own.map { SlashEntry(it.word, it.label, it.hint, 0, it) }.toMutableList()
    val ownNames = own.map { it.word }.toSet()
    for (c in commands) {
        val name = c["name"].s
        if (name.isEmpty() || name in ownNames) continue   // (YCode does it: the agent's of that name not listed)
        val g = (SLASH_GROUPS.indexOf(c["group"].s).takeIf { it >= 0 } ?: SLASH_GROUPS.size - 1) + 1
        all.add(SlashEntry(name, coreText(c["description"].s), c["hint"].s, g, null))
    }
    fun score(e: SlashEntry): Int? = when {
        q.isEmpty() || e.name.lowercase().startsWith(q.lowercase()) -> e.name.length
        e.name.contains(q, true) -> 1000 + e.name.lowercase().indexOf(q.lowercase())
        e.description.contains(q, true) -> 2000
        else -> null
    }
    return all.mapNotNull { e -> score(e)?.let { (it * 8 + e.group) to e } }
        .sortedWith(compareBy<Pair<Int, SlashEntry>> { it.first }.thenBy { it.second.name }).take(SLASH_SHOWN).map { it.second }
}

/** the list over the composer's text while a "/word" is typed: its height to its rows, at most six, then it scrolls */
@Composable
private fun SlashList(thread: Long, agent: String, query: String, own: List<OwnCommand>, picked: (SlashEntry) -> Unit) {
    val y = Y.c
    val key = "slash:$thread:cmds:$agent"
    val found = slashMatches(query, Client.doc(key).root["commands"].arr, own)
    Uses(key)
    if (found.isEmpty()) return
    LazyColumn(Modifier.fillMaxWidth().heightIn(max = (minOf(found.size, 6) * 40).dp).padding(top = 4.dp)) {
        items(found, key = { (if (it.own == null) "a:" else "o:") + it.name }) { e ->
            Row(Modifier.fillMaxWidth().height(40.dp).clickable { picked(e) }.padding(horizontal = 4.dp).testTag("slash-" + e.name),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("/" + e.name, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Medium, fontSize = 14.sp, color = y.ink, maxLines = 1)
                if (e.hint.isNotEmpty()) Text(e.hint, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.faint, maxLines = 1)
                Text(e.description, style = MaterialTheme.typography.bodySmall, color = y.dim, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                if (e.own != null) Icon(Icons.Outlined.AutoAwesome, null, tint = y.faint, modifier = Modifier.size(12.dp))
            }
        }
    }
}

/** the folder's files matching the "@word" (the quick open's fuzzy match over the core's file index) */
@Composable
private fun MentionList(root: Long, query: String, picked: (String) -> Unit) {
    val y = Y.c
    val key = "files:$root:$query"
    val found = Client.doc(key).root["files"].arr.take(SLASH_SHOWN)
    Uses(key)
    if (found.isEmpty()) return
    LazyColumn(Modifier.fillMaxWidth().heightIn(max = (minOf(found.size, 6) * 40).dp).padding(top = 4.dp)) {
        items(found, key = { it["path"].s }) { f ->
            val path = f["path"].s
            Row(Modifier.fillMaxWidth().height(40.dp).clickable { picked(path) }.padding(horizontal = 4.dp).testTag("mention-$path"),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Icon(Icons.AutoMirrored.Outlined.InsertDriveFile, null, tint = y.faint, modifier = Modifier.size(14.dp))
                Text(path.substringAfterLast('/'), style = MaterialTheme.typography.bodyMedium, color = y.ink, maxLines = 1)
                Text(path.substringBeforeLast('/', ""), style = MaterialTheme.typography.bodySmall, color = y.faint, maxLines = 1, overflow = TextOverflow.StartEllipsis, modifier = Modifier.weight(1f))
            }
        }
    }
}
