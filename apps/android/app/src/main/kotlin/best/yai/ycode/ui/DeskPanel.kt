// What can be done to the computer looked at: in the lower half of a phone held upright (the picture stays in sight above
// it), at the right of a wide screen. After YRemote's phone app (apps/android, Panel.kt and Habits.kt, ours, Apache-2.0).
package best.yai.ycode.ui

import androidx.activity.compose.LocalActivity
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.VolumeOff
import androidx.compose.material.icons.automirrored.outlined.VolumeUp
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.outlined.CloseFullscreen
import androidx.compose.material.icons.outlined.ContentPaste
import androidx.compose.material.icons.outlined.DesktopWindows
import androidx.compose.material.icons.outlined.ExpandCircleDown
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Keyboard
import androidx.compose.material.icons.outlined.KeyboardCommandKey
import androidx.compose.material.icons.outlined.OpenInFull
import androidx.compose.material.icons.outlined.Pending
import androidx.compose.material.icons.outlined.QueryStats
import androidx.compose.material.icons.outlined.ScreenRotation
import androidx.compose.material.icons.outlined.TouchApp
import androidx.compose.material.icons.outlined.UnfoldMore
import androidx.compose.material.icons.outlined.ViewQuilt
import androidx.compose.material.icons.outlined.Visibility
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import android.content.SharedPreferences
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.edit
import best.yai.ycode.client.Client
import best.yai.ycode.client.L
import best.yai.yremote.engine.Yr
import best.yai.yremote.screen.BoardPage
import best.yai.yremote.screen.RemoteSession
import best.yai.yremote.screen.RemoteSize
import kotlinx.coroutines.delay
import kotlin.properties.ReadWriteProperty
import kotlin.reflect.KProperty

/** What the panel and the bar ask of the page. */
class DeskDeeds(val name: String, val tall: Boolean, val figures: Boolean, val flipFigures: () -> Unit,
            val turn: (() -> Unit)?,            // a phone: it has two ways to be held
            val files: () -> Unit, val end: () -> Unit, val close: () -> Unit)

private val round = RoundedCornerShape(12.dp)

@Composable
fun DeskPanel(s: RemoteSession, d: DeskDeeds, modifier: Modifier = Modifier) = YTheme("dark") {
    // (pointerInput: a touch between its buttons is not one on the screen under it)
    Column(modifier.background(Color(0xFF1C1C1E), RoundedCornerShape(18.dp)).pointerInput(Unit) {}.testTag("desk-panel")) {
        Row(Modifier.padding(start = 16.dp, end = 12.dp, top = 10.dp, bottom = 8.dp), Arrangement.spacedBy(10.dp), Alignment.CenterVertically) {
            Text(d.name, Modifier.weight(1f), Color.White, fontWeight = FontWeight.SemiBold, fontSize = 15.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Row(Modifier.clip(CircleShape).background(Color(0xFFD93A32)).clickable(onClick = d.end).padding(horizontal = 12.dp, vertical = 7.dp).testTag("desk-disconnect"), Arrangement.spacedBy(5.dp), Alignment.CenterVertically) {
                Icon(Icons.Filled.Close, null, Modifier.size(16.dp), Color.White)
                Text(D("disconnect"), color = Color.White, fontSize = 14.sp, fontWeight = FontWeight.Medium)
            }
        }
        Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(start = 12.dp, end = 12.dp, bottom = 14.dp), Arrangement.spacedBy(12.dp)) {
            Tiles(s, d)
            if (s.acts) { if (!d.tall || !deskHabits.direct) Touch(d.tall); Keys() }
            Picture(s)
        }
    }
}

// MARK: the tiles

private class Tile(val text: String, val icon: ImageVector, val on: Boolean = false, val tap: () -> Unit)

@Composable
private fun Tiles(s: RemoteSession, d: DeskDeeds) {
    val activity = LocalActivity.current
    var sent by remember { mutableStateOf(false) }
    LaunchedEffect(sent) { if (sent) { delay(1200); sent = false } }
    val l = buildList {
        if (s.acts && !d.tall) {
            add(Tile(D("keyboard"), Icons.Outlined.Keyboard, s.keyboard) { s.keyboard = !s.keyboard; d.close() })
            add(Tile(D("all-windows"), Icons.Outlined.ViewQuilt) { s.windows(); d.close() })
            add(Tile(D("show-desktop"), Icons.Outlined.DesktopWindows) { s.desktop(); d.close() })
        }
        if (d.turn != null) add(Tile(D("rotate"), Icons.Outlined.ScreenRotation, tap = d.turn))
        add(Tile(D(if (s.zoomed) "whole" else "larger"), if (s.zoomed) Icons.Outlined.CloseFullscreen else Icons.Outlined.OpenInFull) { s.zoom(if (s.zoomed) 1f else 2f) })
        // (the engine does not take a Mac's sound yet, libyremote os/audio_mac.m: said below, no button that does nothing)
        if (!s.mac) add(Tile(D("sound"), if (s.muted) Icons.AutoMirrored.Outlined.VolumeOff else Icons.AutoMirrored.Outlined.VolumeUp, !s.muted) { s.muted = !s.muted })
        if (s.canControl) add(Tile(D("look-only"), Icons.Outlined.Visibility, s.lookOnly) { s.keyboard = false; s.lookOnly = !s.lookOnly })
        if (s.acts) {
            add(Tile(D("send-clip"), if (sent) Icons.Filled.Check else Icons.Outlined.ContentPaste) { activity?.let { s.paste(it) }; sent = true })
            if (s.sas) add(Tile(D("sas"), Icons.Outlined.KeyboardCommandKey) { s.sendSAS() })
        }
        add(Tile(D("files"), Icons.Outlined.Folder) { d.files() })
        add(Tile(D("figures"), Icons.Outlined.QueryStats, d.figures, d.flipFigures))
    }
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val n = maxOf(3, ((maxWidth.value + 8) / 82).toInt())
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            for (row in l.chunked(n)) Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for (t in row) Tile(t, Modifier.weight(1f))
                repeat(n - row.size) { Spacer(Modifier.weight(1f)) }
            }
        }
    }
}

@Composable
private fun Tile(t: Tile, modifier: Modifier) {
    Column(modifier.heightIn(min = 66.dp).clip(round).background(if (t.on) Color(0xFF2F6BE0) else Color(0xFF333336)).clickable(onClick = t.tap).semantics { selected = t.on }.padding(4.dp),
        Arrangement.spacedBy(4.dp, Alignment.CenterVertically), Alignment.CenterHorizontally) {
        Icon(t.icon, null, Modifier.size(22.dp), Color.White)
        Text(t.text, color = Color.White, fontSize = 11.sp, lineHeight = 13.sp, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
    }
}

// MARK: the rows

@Composable
private fun Group(content: @Composable ColumnScope.() -> Unit) = Column(Modifier.fillMaxWidth().background(Color(0xFF29292C), round).padding(horizontal = 12.dp, vertical = 10.dp), Arrangement.spacedBy(8.dp), content = content)

@Composable
private fun Line(text: String, note: String? = null, end: @Composable () -> Unit) =
    Row(Modifier.fillMaxWidth().heightIn(min = 36.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text(text, color = Color.White, fontSize = 14.sp)
            if (note != null) Text(note, color = MaterialTheme.colorScheme.onSurfaceVariant, fontSize = 12.sp, lineHeight = 15.sp)
        }
        end()
    }

@Composable
private fun <T> Choice(of: List<Pair<T, String>>, now: T, pick: (T) -> Unit) = SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
    for ((i, o) in of.withIndex()) SegmentedButton(o.first == now, { pick(o.first) }, SegmentedButtonDefaults.itemShape(i, of.size), icon = {}) { Text(o.second, maxLines = 1, overflow = TextOverflow.Ellipsis, fontSize = 13.sp) }
}

/** What is chosen now, and the others when it is touched. */
@Composable
private fun Pick(now: String, tag: String, items: @Composable (close: () -> Unit) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Box {
        Row(Modifier.clip(CircleShape).clickable { open = true }.padding(horizontal = 8.dp, vertical = 8.dp).testTag(tag), Arrangement.spacedBy(2.dp), Alignment.CenterVertically) {
            Text(now, color = MaterialTheme.colorScheme.primary, fontSize = 14.sp, maxLines = 1)
            Icon(Icons.Outlined.UnfoldMore, null, Modifier.size(16.dp), MaterialTheme.colorScheme.primary)
        }
        DropdownMenu(open, { open = false }) { items { open = false } }
    }
}

@Composable
private fun Touch(tall: Boolean) = Group {
    // (upright the bar has it: the pad there or put away)
    if (!tall) Choice(listOf(false to D("touch-pad"), true to D("touch-direct")), deskHabits.direct) { deskHabits.direct = it }
    if (!deskHabits.direct) {
        Line(D("speed")) { Slider(deskHabits.speed, { deskHabits.speed = it }, Modifier.widthIn(max = 180.dp).semantics { contentDescription = D("speed") }, valueRange = Yr.SPEED_MIN..Yr.SPEED_MAX) }
        Line(D("mouse-keys")) { Switch(if (tall) deskHabits.keysTall else deskHabits.keysWide, { if (tall) deskHabits.keysTall = it else deskHabits.keysWide = it }, Modifier.testTag("mouse-keys")) }
    }
}

@Composable
private fun Keys() = Group {
    val maps = listOf(Yr.KM_AUTO to D("km-auto"), Yr.KM_CTRL_CMD to D("km-ctrl-cmd"), Yr.KM_ALT_CMD to D("km-alt-cmd"), Yr.KM_PHYSICAL to D("km-physical"))
    Line(D("key-map")) {
        Pick(maps.firstOrNull { it.first == deskHabits.keymap }?.second ?: "", "key-map") { close ->
            for ((k, t) in maps) DeskItem(t, if (k == deskHabits.keymap) Icons.Filled.Check else null) { close(); deskHabits.keymap = k }
        }
    }
    Line(D("typing"), D("typing-d")) { Switch(deskHabits.typing, { deskHabits.typing = it }, Modifier.testTag("typing")) }
}

@Composable
private fun Picture(s: RemoteSession) = Group {
    Choice(listOf(Yr.Q_SMOOTH to D("q-smooth"), Yr.Q_SHARP to D("q-sharp"), Yr.Q_ORIGINAL to D("q-original")), s.quality) { s.quality = it }
    if (s.displays > 1) Line(D("display")) {
        Pick(L("mobile-desk-display-n", "n" to "${s.display + 1}"), "display") { close ->
            for (i in 0 until s.displays) DeskItem(L("mobile-desk-display-n", "n" to "${i + 1}"), if (i == s.display) Icons.Filled.Check else null) { close(); s.showDisplay(i) }
        }
    }
    val z = if (s.modes && s.acts) s.sizes() else null
    if (z != null) Line(D("resolution")) {
        fun text(m: RemoteSize) = "${m.w} × ${m.h}"
        Pick(text(z.now), "resolution") { close ->
            @Composable fun size(t: String, on: Boolean, m: RemoteSize?) = DeskItem(t, if (on) Icons.Filled.Check else null) { close(); s.size(m) }
            size(D("res-own"), z.now == z.own, null)
            z.fit?.let { size(L("mobile-desk-res-fit", "size" to text(it)), z.now == it, it) }
            HorizontalDivider()
            for (m in z.all) size(text(m), z.now == m, m)
        }
    }
    if (s.seen && s.mac) Text(D("sound-mac"), color = MaterialTheme.colorScheme.onSurfaceVariant, fontSize = 12.sp)
    if (s.seen && !s.canControl) Text(D("view-only"), color = MaterialTheme.colorScheme.onSurfaceVariant, fontSize = 12.sp)
}

/** The five at the bottom of a phone held upright. */
@Composable
fun DeskBar(s: RemoteSession, panel: Boolean, set: (Boolean) -> Unit, modifier: Modifier = Modifier) = Box(modifier.fillMaxWidth(), Alignment.Center) {
    Row(Modifier.widthIn(max = 560.dp).fillMaxHeight()) {
        @Composable fun item(text: String, icon: ImageVector, tag: String, on: Boolean = false, tap: () -> Unit) =
            Column(Modifier.weight(1f).fillMaxHeight().clip(round).clickable(onClick = tap).testTag(tag), Arrangement.spacedBy(3.dp, Alignment.CenterVertically), Alignment.CenterHorizontally) {
                val c = if (on) Color(0xFF7FA9F5) else Color.White
                Icon(icon, null, Modifier.size(23.dp), c)
                Text(D(text), color = c, fontSize = 11.sp, lineHeight = 13.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        if (s.acts) {
            item("all-windows", Icons.Outlined.ViewQuilt, "bar-windows") { s.windows() }
            item("show-desktop", Icons.Outlined.DesktopWindows, "bar-desktop") { s.desktop() }
            // (the pad, or its room to the picture; from the panel first the pad again)
            item("touch-pad", Icons.Outlined.TouchApp, "bar-pad", !deskHabits.direct && !panel) { if (!panel || deskHabits.direct) deskHabits.direct = !deskHabits.direct; set(false) }
            item("keyboard", Icons.Outlined.Keyboard, "bar-keyboard") { set(false); s.keyboard = true }
        }
        item("menu", if (panel) Icons.Outlined.ExpandCircleDown else Icons.Outlined.Pending, "desk-menu", panel) { set(!panel) }
    }
}

@Composable
private fun DeskItem(text: String, icon: ImageVector?, tap: () -> Unit) =
    DropdownMenuItem({ Text(text, maxLines = 1, overflow = TextOverflow.Ellipsis) }, tap, trailingIcon = { if (icon != null) Icon(icon, null, tint = MaterialTheme.colorScheme.primary) })

/** How this person likes to work, kept on this device and given to every session. */
class DeskHabits(private val p: SharedPreferences) {
    private inner class Kept<T>(first: T, private val put: SharedPreferences.Editor.(T) -> Unit) : ReadWriteProperty<Any?, T> {
        private var now by mutableStateOf(first)
        override fun getValue(thisRef: Any?, property: KProperty<*>) = now
        override fun setValue(thisRef: Any?, property: KProperty<*>, value: T) { now = value; p.edit { put(value) } }
    }
    private fun flag(k: String, d: Boolean) = Kept(p.getBoolean(k, d)) { putBoolean(k, it) }
    private fun count(k: String, d: Int) = Kept(p.getInt(k, d)) { putInt(k, it) }

    var direct by flag("touch-direct", Client.app.resources.configuration.smallestScreenWidthDp >= 600)
    var speed by Kept(p.getFloat("pointer-speed", 1f)) { putFloat("pointer-speed", it) }
    var keysTall by flag("mouse-keys-tall", true)
    var keysWide by flag("mouse-keys-wide", false)
    var keymap by count("key-map", Yr.KM_AUTO)
    var typing by flag("typing", false)
    var board by count("board", BoardPage.TYPING)        // the keyboard's page
    var padSeen by count("pad-seen-2", 0)                // sessions with the pad: its hints go after the first ones

    fun give(s: RemoteSession) {
        if (s.direct != direct) s.direct = direct
        s.speed = speed
        s.keymap = keymap
        s.typing = typing
        s.board = board
    }
}

val deskHabits by lazy { DeskHabits(Client.app.getSharedPreferences("desk", 0)) }
