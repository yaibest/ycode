// The computer's remote desktop and its files (docs/mobile.md "远程桌面和文件"): one visit at a time, over the app's pages.
// The way in is the library's (client/desk.h): a one-time grant asked of the computer's core over the link the threads use;
// the picture and the files are yremote-kit's, on a connection of their own. So leaving ends that one and nothing else.
// The same as apps/ios/YCode/UI/Desk.swift.
package best.yai.ycode.ui

import android.os.Environment
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.outlined.Delete
import androidx.compose.material.icons.outlined.DesktopWindows
import androidx.compose.material.icons.outlined.Edit
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Laptop
import androidx.compose.material.icons.outlined.Link
import androidx.compose.material.icons.outlined.LinkOff
import androidx.compose.material.icons.outlined.Visibility
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import best.yai.ycode.client.Client
import best.yai.ycode.client.Debug
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.yremote.engine.Engine
import best.yai.yremote.engine.Yr
import best.yai.yremote.files.RemoteFiles
import best.yai.yremote.screen.RemoteGrant
import best.yai.yremote.screen.RemoteRefusal
import best.yai.yremote.screen.RemoteSession
import best.yai.yremote.screen.RemoteState
import java.io.File
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

enum class DeskTool { PICTURE, FILES }

/** What can be done about each reason, by the reason's id: the library's, the core's, or the engine's here. */
data class DeskWhy(val id: String) {
    val text: String get() = L(id)
    val help: String? get() = helps[id]?.let { L("mobile-desk-do-$it") }
    /** It may well go away by itself: asked again without a word while a visit was on. */
    val passing: Boolean get() = id in setOf("ycc-desk-no-link", "core-desk-timeout", "core-desk-starting", "core-desk-busy", "core-desk-platform", "mobile-desk-why-net")
    companion object {
        private val helps = mapOf(
            "ycc-not-connected" to "net", "ycc-desk-no-link" to "net", "core-desk-timeout" to "net", "mobile-desk-why-net" to "net",
            "ycc-desk-off" to "off", "core-desk-off" to "off", "core-desk-os" to "os", "ycc-desk-old" to "old",
            "ycc-desk-files-old" to "files-old", "core-desk-files-old" to "service", "ycc-desk-files-view" to "files-view",
            "core-desk-starting" to "again", "core-desk-busy" to "again", "core-desk-platform" to "again", "core-desk-refused" to "again",
            "mobile-desk-why-grant" to "again", "core-desk-failed" to "failed", "core-desk-screen" to "screen", "mobile-desk-why-screen" to "screen",
            "mobile-desk-why-full" to "full", "mobile-desk-why-update" to "update", "mobile-desk-why-codec" to "update", "mobile-desk-why-hello" to "update")
    }
}

object Desk {
    var visit by mutableStateOf<DeskVisit?>(null)
    /** said before anything opens: the computer cannot now */
    var no by mutableStateOf<Pair<String, DeskWhy>?>(null)
    private var seq = 0
    fun next() = ++seq

    /** Of the current computer, as the "desk" view has it: null it can, or it is not known yet. */
    fun why(tool: DeskTool): DeskWhy? {
        val d = Client.doc("desk").root
        return if (d["known"].bool) d[if (tool == DeskTool.FILES) "files" else "screen"]["why"].str?.let(::DeskWhy) else null
    }

    fun open(env: J, tool: DeskTool) {
        if (visit != null) return
        val here = env["id"].s == Client.doc("envs").root["current"].s
        val w = if (here) why(tool) else null
        if (w != null) no = L(if (tool == DeskTool.FILES) "mobile-desk-files-no" else "mobile-desk-no", "name" to env["name"].s) to w
        else visit = DeskVisit(env["id"].s, env["name"].s, tool, !here)
    }
}

/** From the tap to the way out: the grants asked for and the session they opened. */
class DeskVisit(val env: String, val name: String, tool: DeskTool, private var connect: Boolean) {
    var tool by mutableStateOf(tool); private set
    var session by mutableStateOf<RemoteSession?>(null); private set
    var files by mutableStateOf<RemoteFiles?>(null); private set
    var why by mutableStateOf<DeskWhy?>(null); private set          // it stopped: what is said, with "try again"
    var wasLive by mutableStateOf(false); private set
    var filesNo by mutableStateOf<DeskWhy?>(null)                   // the picture is there, the files are not to be had: said over it
    private var seq = 0
    private var asking = false
    private var again = 0                                           // asked again since it was last live
    private var grants = 0                                          // grants that did not let it in
    private var later: Job? = null
    private var mute: Job? = null                                   // it was asked, and has not said a word yet
    private var renewed = false                                     // for that, since it was last live
    private val scope = MainScope()

    // ---- the grant ----

    fun start() {
        why = null
        again = 0
        grants = 0
        // (a session that is over for good is of no use; one that waits goes on with what it was moving)
        session?.let { if (it.state == RemoteState.CLOSED || it.state == RemoteState.REFUSED && !it.refused.another) drop() }
        ask()
    }
    private fun ask() {
        later?.cancel()
        later = null
        if (connect || Client.doc("envs").root["current"].s != env) { Client.cmd("op" to "env_connect", "id" to env); connect = false }
        seq = Desk.next()
        asking = true
        Client.cmd("op" to "desk_open", "seq" to seq, "want" to if (session?.picture ?: (tool == DeskTool.PICTURE)) "screen" else "files")
    }
    /** The "desk" view changed: how the ask went. */
    fun look() {
        val a = Client.doc("desk").root["ask"]
        if (!asking || a["seq"].int != seq) return
        when (a["state"].s) {
            "ready" -> { asking = false; Client.deskTake(seq)?.let(::enter) ?: stop(DeskWhy("core-desk-timeout")) }
            "no" -> { asking = false; stop(DeskWhy(a["why"].s)) }
        }
    }
    private fun enter(g: RemoteGrant) {
        try {
            session?.let { it.regrant(g); return }
            val picture = tool == DeskTool.PICTURE
            Engine.start(null)     // (the library is loaded: Native)
            val s = RemoteSession(Client.app, g, Client.name, File(Client.dir, "env/$env/desk"), if (picture) Yr.PERM_VIEW else Yr.PERM_FS, toolsOnly = !picture)
            // (tests: never in the person's own folders)
            files = RemoteFiles(Client.app, s, { w, a -> deskWord(w, a) }, File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "YCode"),
                Client.app.getSharedPreferences("desk", 0), Debug.args["YCODE_DESK_FOLDER"])
            session = s
        } catch (e: IllegalStateException) { stop(DeskWhy(e.message ?: "mobile-desk-why-net")) }
    }

    // ---- how the session goes ----

    /** The session's news: live, a grant wanted, a no. */
    fun news() {
        val s = session ?: return
        if (s.state != RemoteState.ASKING) { mute?.cancel(); mute = null }
        else if (wasLive && !renewed && mute == null) mute = scope.launch {
            // (that half of the computer began anew: the session still up here is one it does not know, and would be given up
            // only after minutes. Another one, once; then a new grant is wanted, as after any break)
            delay(MUTE)
            mute = null
            renewed = true
            session?.back(60.0)
        }
        when (s.state) {
            RemoteState.LIVE -> { wasLive = true; again = 0; grants = 0; renewed = false; why = null }
            RemoteState.CONNECTING, RemoteState.ASKING -> if (s.wantsGrant && !asking && later == null && why == null) ask()
            RemoteState.REFUSED, RemoteState.CLOSED ->
                if (s.state == RemoteState.REFUSED && s.refused.another) {
                    if (asking || later != null || why != null) return
                    grants++
                    if (grants < GRANT_TRIES) ask() else stop(DeskWhy("mobile-desk-why-grant"))
                } else why = reason(s)
        }
    }
    /** A no: soon again by itself when the visit was on and the reason may pass, else said. */
    private fun stop(w: DeskWhy) {
        if (!wasLive || !w.passing || again >= WAITS.size) { why = w; return }
        val ms = WAITS[again++]
        later = scope.launch { delay(ms); later = null; ask() }
    }
    /** The front again, another network: what waited goes on now. */
    fun hurry() { if (later != null) { again = 0; ask() } }

    private fun reason(s: RemoteSession): DeskWhy = when (s.refused) {
        RemoteRefusal.SCREEN -> DeskWhy("mobile-desk-why-screen")
        RemoteRefusal.FULL -> DeskWhy("mobile-desk-why-full")
        else -> DeskWhy(when (val w = s.why) {
            "" -> "mobile-desk-why-net"
            "update", "codec", "encoder", "hello" -> "mobile-desk-why-$w"
            "the host ended it" -> "mobile-desk-why-ended"
            "bad messages" -> "mobile-desk-why-bad"
            else -> if (w.startsWith("capture: ")) L("mobile-desk-why-capture", "why" to w.drop(9)) else w
        })
    }

    // ---- what is in front ----

    fun show(t: DeskTool) {
        val s = session ?: return
        if (t == tool) return
        if (t == DeskTool.FILES && !s.files) {
            // (the computer's own reason; else it is on its way: a moment after the picture)
            filesNo = Desk.why(DeskTool.FILES) ?: DeskWhy("mobile-desk-files-not-granted")
            return
        }
        s.keyboard = false
        tool = t
        if (t == DeskTool.PICTURE && !s.picture) { s.showPicture(); news() } else s.cover(t != DeskTool.PICTURE)
    }
    fun networkChanged() { session?.networkChanged(); hurry() }

    private fun drop() {
        files?.close()
        session?.close()
        files = null
        session = null
    }
    fun end() {
        later?.cancel()
        later = null
        mute?.cancel()
        mute = null
        asking = false
        Client.cmd("op" to "desk_cancel")
        drop()
    }
    private companion object {
        val WAITS = longArrayOf(3000, 5000, 10_000, 20_000, 40_000, 60_000)
        const val GRANT_TRIES = 3
        const val MUTE = 4000L
    }
}

/** The two ways in, on the home page's card and the computer's page. */
@Composable
fun DeskWays(env: J, modifier: Modifier = Modifier) {
    Uses("desk", "envs")
    val here = env["id"].s == Client.doc("envs").root["current"].s
    val screen = if (here) Desk.why(DeskTool.PICTURE) else null
    Row(modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp)) {
        Way("mobile-desk", Icons.Outlined.DesktopWindows, "desk-open", screen != null, here && screen == null && Client.doc("desk").root["look"].bool, Modifier.weight(1f)) { Desk.open(env, DeskTool.PICTURE) }
        Way("mobile-desk-files", Icons.Outlined.Folder, "desk-files", here && Desk.why(DeskTool.FILES) != null, false, Modifier.weight(1f)) { Desk.open(env, DeskTool.FILES) }
    }
}

@Composable
private fun Way(label: String, icon: ImageVector, tag: String, off: Boolean, look: Boolean, modifier: Modifier, tap: () -> Unit) {
    val y = Y.c
    Row(modifier.heightIn(min = 48.dp).clip(RoundedCornerShape(12.dp)).background(y.fill.copy(alpha = if (y.dark) 0.55f else 0.7f)).clickable(onClick = tap).padding(horizontal = 8.dp).testTag(tag),
        Arrangement.spacedBy(7.dp, Alignment.CenterHorizontally), Alignment.CenterVertically) {
        Icon(icon, null, Modifier.size(19.dp), if (off) y.dim else y.accent)
        Text(L(label), color = if (off) y.dim else y.ink, style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
        if (look) Icon(Icons.Outlined.Visibility, L("mobile-desk-looks"), Modifier.size(15.dp).testTag("desk-looks"), y.dim)
    }
}

/** One computer's page (Settings): what it is, its link, the ways in, taking it off the list. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ComputerScreen(id: String) {
    val y = Y.c
    Uses("envs", "app", "link", "desk")
    val envs = Client.doc("envs").root
    val link = Client.doc("app").root["link"]
    val e = envs["envs"].arr.firstOrNull { it["id"].s == id } ?: return
    val current = envs["current"].s == id
    val up = current && link["state"].s == "up"
    var asking by remember { mutableStateOf(false) }
    var naming by remember { mutableStateOf(false) }
    Scaffold(topBar = { TopAppBar(title = { Text(e["name"].s, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        navigationIcon = { IconButton({ Nav.back() }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, L("mobile-desk-back")) } }) }, containerColor = y.bg) { pad ->
        Column(Modifier.padding(pad).fillMaxSize().verticalScroll(rememberScrollState()), horizontalAlignment = Alignment.CenterHorizontally) {
            Icon(Icons.Outlined.Laptop, null, Modifier.padding(top = 12.dp).size(64.dp), if (up) y.accent else y.dim)
            Text(e["name"].s, Modifier.padding(top = 8.dp, start = 16.dp, end = 16.dp), style = MaterialTheme.typography.titleLarge, color = y.ink, textAlign = TextAlign.Center)
            Row(Modifier.padding(top = 4.dp), Arrangement.spacedBy(6.dp), Alignment.CenterVertically) {
                Dot(if (up) y.rev else if (!current) y.faint else if (link["failed"].bool) y.err else y.wait, 7.dp)
                Text(if (up) L("mobile-connected") + (linkQuality()?.let { " · $it" } ?: "") else if (!current) L("mobile-disconnected") else if (link["failed"].bool) L(link["status"].s) else L("mobile-connecting"),
                    style = MaterialTheme.typography.bodySmall, color = y.dim)
            }
            DeskWays(e, Modifier.widthIn(max = 460.dp).padding(horizontal = 16.dp, vertical = 16.dp))
            // (why not, and what to do, without a tap)
            val w = if (up) Desk.why(DeskTool.PICTURE) ?: Desk.why(DeskTool.FILES) else null
            if (w != null) Column(Modifier.widthIn(max = 460.dp).fillMaxWidth().padding(horizontal = 16.dp).clip(RoundedCornerShape(16.dp)).background(y.card).padding(16.dp).testTag("desk-why"), Arrangement.spacedBy(6.dp)) {
                Text(w.text, style = MaterialTheme.typography.bodyMedium, color = y.ink)
                w.help?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = y.dim) }
            }
            Spacer(Modifier.size(8.dp))
            Fact("mobile-computer-way", L(if (e["kind"].s == "direct") "mobile-computer-direct" else "mobile-computer-platform"))
            Fact("mobile-computer-address", e["addr"].s, mono = true)
            SettingRow(if (current) Icons.Outlined.LinkOff else Icons.Outlined.Link, L(if (current) "mobile-computer-disconnect" else "mobile-computer-connect"), tag = "computer-link") {
                Client.cmd("op" to if (current) "env_disconnect" else "env_connect", "id" to id)
            }
            SettingRow(Icons.Outlined.Edit, L("mobile-rename"), tag = "computer-rename") { naming = true }
            SettingRow(Icons.Outlined.Delete, L("mobile-computer-remove"), tag = "computer-remove") { asking = true }
        }
    }
    if (asking) DeskAsk(L("mobile-computer-remove-ask", "name" to e["name"].s), L("mobile-computer-remove-d"), L("mobile-remove"), { asking = false }) { Nav.back(); Client.cmd("op" to "env_remove", "id" to id) }
    if (naming) RenameComputer(e) { naming = false }
}

@Composable
private fun Fact(label: String, value: String, mono: Boolean = false) =
    ListItem(headlineContent = { Text(L(label)) }, supportingContent = { Text(value, fontFamily = if (mono) FontFamily.Monospace else null, maxLines = 1, overflow = TextOverflow.MiddleEllipsis) },
        colors = ListItemDefaults.colors(containerColor = Color.Transparent))

@Composable
fun RenameComputer(e: J, done: () -> Unit) {
    var name by remember(e["id"].s) { mutableStateOf(e["name"].s) }
    AlertDialog(onDismissRequest = done, title = { Text(L("mobile-rename")) },
        text = { OutlinedTextField(name, { name = it }, singleLine = true, label = { Text(L("mobile-name")) }) },
        confirmButton = { TextButton(onClick = { if (name.isNotBlank()) Client.cmd("op" to "env_rename", "id" to e["id"].s, "name" to name.trim()); done() }) { Text(L("mobile-done")) } },
        dismissButton = { TextButton(onClick = done) { Text(L("mobile-cancel")) } })
}
