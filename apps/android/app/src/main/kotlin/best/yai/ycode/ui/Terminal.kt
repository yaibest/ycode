// The folder's terminal: connectbot's termlib parses and draws (libvterm inside), the bytes come from the C library's
// ring (ycc_term_read, which acks them so the host goes on) and the keys go back to it. Over the keyboard a row of the
// keys a phone lacks (Esc, Tab, Ctrl, the arrows, | ~ /); the view shrinks with the keyboard and the shell is told its
// new size. A phone on its side gets the wider terminal as it is.
package best.yai.ycode.ui

import android.os.Looper
import androidx.compose.foundation.background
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
import androidx.compose.material.icons.outlined.Keyboard
import androidx.compose.material.icons.outlined.KeyboardHide
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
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

@Composable
fun TerminalScreen(root: Long, name: String) {
    val key = "term:$root:0"
    val d = Client.doc(key)
    val keyboard = LocalSoftwareKeyboardController.current
    val focus = remember { FocusRequester() }
    var typing by remember { mutableStateOf(true) }
    val mods = remember { Mods() }
    val emulator = remember(root) {
        TerminalEmulatorFactory.create(
            looper = Looper.getMainLooper(), initialRows = 24, initialCols = 80, defaultForeground = TERM_FG, defaultBackground = TERM_BG,
            onKeyboardInput = { bytes -> Client.termInput(root, 0, bytes) },
            onResize = { dim -> Client.termResize(root, 0, dim.columns, dim.rows) })
    }
    var opened by remember { mutableStateOf(false) }
    DisposableEffect(emulator) { onDispose { emulator.close() } }   // (the shell stays: opening again attaches)
    Uses(key)
    LaunchedEffect(Unit) {
        val dim = emulator.dimensions
        opened = Client.termOpen(root, 0, maxOf(dim.columns, 20), maxOf(dim.rows, 5))
    }
    // everything waiting fed to the terminal, each time the term: view says more has come
    LaunchedEffect(d.ver, opened) {
        while (true) {
            val (bytes, _, _) = Client.termRead(root, 0)
            if (bytes.isEmpty()) break
            emulator.writeInput(bytes, 0, bytes.size)
        }
    }
    fun send(s: String) {
        var b = s.toByteArray()
        if (mods.ctrl > 0 && s.length == 1 && s[0].isLetter()) b = byteArrayOf((s[0].uppercaseChar().code and 0x1f).toByte())
        if (mods.alt > 0) b = byteArrayOf(0x1b) + b
        mods.clearTransients()
        Client.termInput(root, 0, b)
    }
    Scaffold(topBar = {
        PageBar(L("mobile-terminal") + if (name.isNotEmpty()) " · $name" else "") {
            IconButton(onClick = { if (typing) keyboard?.hide() else { focus.requestFocus(); keyboard?.show() }; typing = !typing }, modifier = Modifier.testTag("term-keyboard")) {
                Icon(if (typing) Icons.Outlined.KeyboardHide else Icons.Outlined.Keyboard, L(if (typing) "mobile-a11y-hide-keyboard" else "mobile-a11y-show-keyboard"))
            }
        }
    }, containerColor = TERM_BG, contentWindowInsets = WindowInsets.safeDrawing) { pad ->
        Column(Modifier.padding(pad).fillMaxSize()) {
            Box(Modifier.weight(1f).fillMaxWidth()) {
                Terminal(terminalEmulator = emulator, modifier = Modifier.fillMaxSize().testTag("terminal"), backgroundColor = TERM_BG, foregroundColor = TERM_FG,
                    keyboardEnabled = true, showSoftKeyboard = true, focusRequester = focus, modifierManager = mods,
                    onImeVisibilityChanged = { typing = it })
                if (d.root["exited"].bool) Text(L("mobile-term-ended", "n" to d.root["status"].int), style = MaterialTheme.typography.bodySmall, color = TERM_FG,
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
}
