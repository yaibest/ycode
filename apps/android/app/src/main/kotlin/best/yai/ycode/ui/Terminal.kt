// The folder's terminals: connectbot's termlib parses and draws (libvterm inside), the bytes come from the C library's
// ring (ycc_term_read, which acks them so the host goes on) and the keys go back to it. Over the keyboard a row of the
// keys a phone lacks (Esc, Tab, Ctrl, the arrows, | ~ /); the view shrinks with the keyboard and the shell is told its
// new size. A phone on its side gets the wider terminal as it is.
package best.yai.ycode.ui

import android.os.Looper
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.outlined.Keyboard
import androidx.compose.material.icons.outlined.KeyboardHide
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull
import org.connectbot.terminal.ModifierManager
import org.connectbot.terminal.Terminal
import org.connectbot.terminal.TerminalEmulatorFactory

private val TERM_BG = Color(0xFF0B0C0E)
private val TERM_FG = Color(0xFFD6DAE0)

/** Ctrl and Alt from the key row: one-shot (cleared after the next key), or locked with a second tap */
private class Mods : ModifierManager {
    var ctrl by mutableStateOf(0)   // 0 off, 1 the next key, 2 locked
    var alt by mutableStateOf(0)
    override fun isCtrlActive() = ctrl > 0
    override fun isAltActive() = alt > 0
    override fun isShiftActive() = false
    override fun clearTransients() { if (ctrl == 1) ctrl = 0; if (alt == 1) alt = 0 }
}

private data class Shown(val idx: Int, val at: Long)   // at: where a new one starts (0 the folder itself)

private const val MOST = 8                                       // (YC_TERMS)
private val last = HashMap<Long, Int>()                          // a folder's shell looked at last (main thread)

/** where a shell runs, as a name: a project group's member, else "Terminal" */
private fun placeName(root: Long, at: Long) = memberName(root, at).ifEmpty { L("mobile-terminal") }

/** a run configuration's or a server's name; else where it is, and its number after the first */
private fun shellTitle(root: Long, t: J): String =
    t["run"].s.ifEmpty { placeName(root, t["at"].i64) + if (t["num"].int > 1) " ${t["num"].int}" else "" }

/** The folder's shells, the computer's windows' too (the "terms:" view): one at a time, the others in the title's menu,
 *  new ones from it -- in a project group in the member chosen. The one looked at last comes back first. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun TerminalScreen(root: Long, name: String) {
    val list = Client.doc("terms:$root")
    val terms = list.root["terms"].arr
    var shown by remember(root) { mutableStateOf<Shown?>(null) }
    val titles = remember(root) { mutableStateMapOf<Int, String>() }   // (one that ended is no longer listed: its name stays)
    val termKey = "term:$root:${shown?.idx ?: 0}"
    val d = Client.doc(termKey).root
    val keyboard = LocalSoftwareKeyboardController.current
    val focus = remember { FocusRequester() }
    var typing by remember { mutableStateOf(true) }
    var menu by remember { mutableStateOf(false) }
    Uses(termKey, "terms:$root", "projects")

    fun show(idx: Int, at: Long = 0) { if (shown?.idx != idx) { last[root] = idx; shown = Shown(idx, at) } }
    // a new shell: the first number none runs on (nor the one shown: the list says it a moment later)
    fun openNew(at: Long) {
        val taken = Client.doc("terms:$root").root["terms"].arr.map { it["idx"].int } + listOfNotNull(shown?.idx)
        val idx = (0 until MOST).firstOrNull { it !in taken } ?: return
        titles[idx] = placeName(root, at)
        show(idx, at)
    }
    fun listed(late: Boolean) {
        val l = Client.doc("terms:$root").root
        val ts = l["terms"].arr
        for (t in ts) titles[t["idx"].int] = shellTitle(root, t)
        if (shown != null || !(late || l["state"].s == "ready" && !l["refreshing"].bool)) return
        val l0 = last[root]
        when {
            l0 != null && ts.any { it["idx"].int == l0 } -> show(l0)
            ts.isNotEmpty() -> show((ts.firstOrNull { it["run"].s.isEmpty() } ?: ts[0])["idx"].int)
            else -> openNew(groupAt(root)?.let { places(it, 0).firstOrNull()?.root } ?: 0)   // (a group's first member, as the window)
        }
    }
    // the one shown is gone: another, else back to the conversation
    fun next(gone: Int?) {
        last.remove(root)
        val rest = Client.doc("terms:$root").root["terms"].arr.map { it["idx"].int }.filter { it != gone }
        if (rest.isEmpty()) Nav.back() else show(rest[0])
    }
    LaunchedEffect(list.ver) { listed(false) }
    LaunchedEffect(root) { delay(1500); listed(true) }   // (a computer from before the list never answers it: a shell then as it always was)
    // closed at the computer: only once it was seen open here (a number used again still says its last shell's end at first)
    var live by remember(root) { mutableStateOf<Shown?>(null) }
    val there = d["open"].bool
    val closed = d["closed"].bool
    LaunchedEffect(there, closed, shown) { if (there && !closed) live = shown else if (closed && shown != null && live === shown) next(shown?.idx) }

    @Composable fun item(text: String, icon: ImageVector?, tag: String = "", enabled: Boolean = true, tap: () -> Unit) =
        DropdownMenuItem(text = { Text(text, maxLines = 1, overflow = TextOverflow.Ellipsis) }, onClick = { menu = false; tap() }, enabled = enabled,
            leadingIcon = { if (icon != null) Icon(icon, null) }, modifier = Modifier.testTag(tag))
    Scaffold(topBar = {
        TopAppBar(navigationIcon = { BackButton() }, title = {
            Box {
                Column(Modifier.clip(RoundedCornerShape(8.dp)).clickable { menu = true }.testTag("term-switch").padding(horizontal = 6.dp, vertical = 2.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(shown?.let { titles[it.idx] } ?: L("mobile-terminal"), style = MaterialTheme.typography.titleMedium, maxLines = 1,
                            overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false).testTag("term-title"))
                        Icon(Icons.Filled.ArrowDropDown, null)
                    }
                    if (name.isNotEmpty()) Text(name, style = MaterialTheme.typography.labelSmall, color = Y.c.dim, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                DropdownMenu(menu, onDismissRequest = { menu = false }) {
                    for (t in terms) { val idx = t["idx"].int; item(shellTitle(root, t), if (idx == shown?.idx) Icons.Filled.Check else null, "term-$idx") { show(idx) } }
                    if (terms.isNotEmpty()) HorizontalDivider()
                    val group = groupAt(root)
                    if (group == null) item(L("mobile-term-new"), Icons.Filled.Add, "term-new", terms.size < MOST) { openNew(0) }
                    else {
                        Text(L("mobile-term-new-in"), style = MaterialTheme.typography.labelMedium, color = Y.c.dim, modifier = Modifier.padding(start = 12.dp, top = 8.dp, bottom = 2.dp))
                        for (p in places(group, root)) item(p.name, Icons.Filled.Add, "term-new-${p.name}", terms.size < MOST) { openNew(if (p.root == root) 0 else p.root) }
                    }
                    shown?.let { s ->
                        HorizontalDivider()
                        item(L("mobile-term-close"), Icons.Filled.Close, "term-close") { Client.termClose(root, s.idx); next(s.idx) }
                    }
                }
            }
        }, actions = {
            IconButton(onClick = { if (typing) keyboard?.hide() else { focus.requestFocus(); keyboard?.show() }; typing = !typing }, modifier = Modifier.testTag("term-keyboard")) {
                Icon(if (typing) Icons.Outlined.KeyboardHide else Icons.Outlined.Keyboard, L(if (typing) "mobile-a11y-hide-keyboard" else "mobile-a11y-show-keyboard"))
            }
        })
    }, containerColor = TERM_BG, contentWindowInsets = WindowInsets.safeDrawing) { pad ->
        Box(Modifier.padding(pad).fillMaxSize()) { shown?.let { s -> key(s) { Shell(root, s, focus) { typing = it } } } }
    }
}

/** one shell: its output, and over the keyboard the keys a phone lacks */
@Composable
private fun Shell(root: Long, s: Shown, focus: FocusRequester, onKeyboard: (Boolean) -> Unit) {
    val d = Client.doc("term:$root:${s.idx}")
    val mods = remember { Mods() }
    var opened by remember { mutableStateOf(false) }
    var size by remember { mutableStateOf<Pair<Int, Int>?>(null) }   // columns, rows once laid out
    val emulator = remember {
        TerminalEmulatorFactory.create(
            looper = Looper.getMainLooper(), initialRows = 24, initialCols = 80, defaultForeground = TERM_FG, defaultBackground = TERM_BG,
            onKeyboardInput = { bytes -> Client.termInput(root, s.idx, bytes) },
            onResize = { dim -> size = dim.columns to dim.rows; if (opened) Client.termResize(root, s.idx, dim.columns, dim.rows) })
    }
    DisposableEffect(emulator) { onDispose { emulator.close() } }   // (the shell stays: opening again attaches)
    LaunchedEffect(Unit) {
        // once it is laid out: opened at 80 columns and made narrower at once, the shell's first prompts would wrap
        withTimeoutOrNull(500) { snapshotFlow { size }.first { it != null } }
        val (cols, rows) = size ?: emulator.dimensions.let { it.columns to it.rows }
        opened = Client.termOpen(root, s.idx, s.at, maxOf(cols, 20), maxOf(rows, 5))
    }
    // everything waiting fed to the terminal, each time the term: view says more has come
    LaunchedEffect(d.ver, opened) {
        while (true) {
            val (bytes, _, _) = Client.termRead(root, s.idx)
            if (bytes.isEmpty()) break
            emulator.writeInput(bytes, 0, bytes.size)
        }
    }
    fun send(t: String) {
        var b = t.toByteArray()
        if (mods.ctrl > 0 && t.length == 1 && t[0].isLetter()) b = byteArrayOf((t[0].uppercaseChar().code and 0x1f).toByte())
        if (mods.alt > 0) b = byteArrayOf(0x1b) + b
        mods.clearTransients()
        Client.termInput(root, s.idx, b)
    }
    Column(Modifier.fillMaxSize()) {
        Box(Modifier.weight(1f).fillMaxWidth()) {
            Terminal(terminalEmulator = emulator, modifier = Modifier.fillMaxSize().testTag("terminal"), backgroundColor = TERM_BG, foregroundColor = TERM_FG,
                keyboardEnabled = true, showSoftKeyboard = true, focusRequester = focus, modifierManager = mods,
                onImeVisibilityChanged = onKeyboard)
            if (d.root["exited"].bool && !d.root["closed"].bool) Text(L("mobile-term-ended", "n" to d.root["status"].int), style = MaterialTheme.typography.bodySmall, color = TERM_FG,
                modifier = Modifier.align(Alignment.BottomCenter).padding(16.dp).clip(CircleShape).background(Color(0xFF2E333C)).padding(horizontal = 14.dp, vertical = 8.dp))
        }
        // the keys a phone's keyboard lacks
        Row(Modifier.fillMaxWidth().background(Color(0xFF16181C)).horizontalScroll(rememberScrollState()).padding(horizontal = 4.dp)) {
            @Composable fun k(label: String, on: Boolean = false, tap: () -> Unit) {
                TextButton(onClick = tap, modifier = Modifier.padding(horizontal = 1.dp).clip(RoundedCornerShape(6.dp))
                    .background(if (on) Color(0xFF3D6FC4) else Color.Transparent)) { Text(label, color = TERM_FG, fontFamily = FontFamily.Monospace, fontSize = 14.sp) }
            }
            k("Esc") { send("\u001b") }
            k("Tab") { send("\t") }
            k("Ctrl", mods.ctrl > 0) { mods.ctrl = (mods.ctrl + 1) % 3 }
            k("Alt", mods.alt > 0) { mods.alt = (mods.alt + 1) % 3 }
            k("←") { send("\u001b[D") }
            k("↑") { send("\u001b[A") }
            k("↓") { send("\u001b[B") }
            k("→") { send("\u001b[C") }
            k("|") { send("|") }
            k("~") { send("~") }
            k("/") { send("/") }
            k("-") { send("-") }
        }
    }
}
