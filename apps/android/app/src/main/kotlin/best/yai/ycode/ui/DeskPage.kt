// A visit to a computer: its picture, what works it around it (a phone held upright: a pad and a bar below; else over it), its
// files in front, and what is said while there is no picture. After YRemote's phone app (apps/android, RemotePage.kt, ours, Apache-2.0).
package best.yai.ycode.ui

import android.app.Activity
import android.content.pm.ActivityInfo
import android.os.Build
import android.os.SystemClock
import android.provider.Settings
import android.view.OrientationEventListener
import androidx.activity.compose.BackHandler
import androidx.activity.compose.LocalActivity
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import best.yai.ycode.client.Client
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.yremote.files.FilesPage
import best.yai.yremote.files.RemoteFiles
import best.yai.yremote.screen.BoardAt
import best.yai.yremote.screen.BoardPage
import best.yai.yremote.screen.MouseKeys
import best.yai.yremote.screen.RemoteScreen
import best.yai.yremote.screen.RemoteSession
import best.yai.yremote.screen.RemoteState
import best.yai.yremote.screen.TouchPad
import kotlinx.coroutines.delay
import java.util.Locale

/** Taller than wide by so much: the picture above, what works it below. By the room there is, not by the device: windows
 *  come in every size. */
private const val UPRIGHT = 1.2f
private const val BAR = 56f
/** How far the panel comes in from. No further: what of it began off the screen could stay unknown to a screen reader (what
 *  the system keeps of the page then is not told of the move). */
private val SLIDE = 24.dp

/** Over the whole app: the visit; and why there cannot be one. */
@Composable
fun DeskOver() {
    Desk.visit?.let { v -> key(v) { DeskPage(v) { v.end(); Desk.visit = null } } }
    Desk.no?.let { (title, why) -> DeskAsk(title, listOfNotNull(why.text, why.help).joinToString("\n\n"), null, { Desk.no = null }) {} }
}

@Composable
private fun DeskPage(v: DeskVisit, leave: () -> Unit) = BoxWithConstraints(Modifier.fillMaxSize().background(if (v.tool == DeskTool.PICTURE) Color.Black else Y.c.bg)
    .pointerInput(Unit) { detectTapGestures {} }) {     // (what misses its buttons is not a finger on the app under it)
    val view = LocalView.current
    val window = LocalActivity.current?.window
    val tall = maxHeight > maxWidth * UPRIGHT
    val dark = v.tool == DeskTool.PICTURE
    val full = dark && !tall
    Uses("desk", "envs", "app")
    LaunchedEffect(Unit) { v.start() }
    LaunchedEffect(Client.doc("desk").ver) { v.look() }
    DisposableEffect(Unit) { view.keepScreenOn = true; onDispose { view.keepScreenOn = false } }
    DisposableEffect(full, dark) {
        val bars = window?.let { WindowCompat.getInsetsController(it, view) }
        val light = bars?.isAppearanceLightStatusBars ?: false
        bars?.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        if (full) bars?.hide(WindowInsetsCompat.Type.systemBars())
        if (dark) { bars?.isAppearanceLightStatusBars = false; bars?.isAppearanceLightNavigationBars = false }
        onDispose {
            bars?.show(WindowInsetsCompat.Type.systemBars())
            bars?.isAppearanceLightStatusBars = light
            bars?.isAppearanceLightNavigationBars = light
        }
    }
    val s = v.session
    val f = v.files
    if (s != null && f != null) key(s) { SessionPage(v, s, f, tall, maxWidth.value, maxHeight.value, leave) } else { BackHandler { leave() }; Notice(v, null, leave) }
}

@Composable
private fun BoxScope.SessionPage(v: DeskVisit, s: RemoteSession, files: RemoteFiles, tall: Boolean, w: Float, h: Float, leave: () -> Unit) {
    val activity = LocalActivity.current
    val turn = remember { activity?.let { Turn(it) } }
    var figures by remember { mutableStateOf(false) }
    var asking by remember { mutableStateOf(false) }
    var panel by remember { mutableStateOf(false) }
    var left by remember { mutableLongStateOf(0L) }

    fun show(t: DeskTool) { panel = false; v.show(t) }
    fun end() { if (files.busy) asking = true else leave() }
    /** The files' end: to the picture, or away when they were opened by themselves. */
    fun back() { if (s.picture) show(DeskTool.PICTURE) else end() }

    LaunchedEffect(s.state, s.refused, s.wantsGrant) { v.news() }
    LaunchedEffect(figures) { while (figures) { delay(1000); s.measure() } }
    LaunchedEffect(deskHabits.direct, deskHabits.speed, deskHabits.keymap, deskHabits.typing) { deskHabits.give(s) }
    LaunchedEffect(s.seen) { if (s.seen && !s.direct) deskHabits.padSeen++ }
    DisposableEffect(Unit) {
        onDispose { turn?.end() }
    }
    LifecycleEventEffect(Lifecycle.Event.ON_STOP) { left = SystemClock.elapsedRealtime(); s.away() }
    LifecycleEventEffect(Lifecycle.Event.ON_START) { if (left != 0L) { s.back((SystemClock.elapsedRealtime() - left) / 1000.0); left = 0; v.hurry() } }

    val picture = v.tool == DeskTool.PICTURE && s.seen
    val slide = with(LocalDensity.current) { SLIDE.roundToPx() }
    val edge = WindowInsets.navigationBars.getBottom(LocalDensity.current) / LocalDensity.current.density
    val zone = minOf(maxOf(h * 0.46f, 320f), 460f, h * 0.56f)     // (as high as a keyboard: that takes its place and the picture stays)
    val pad = tall && !s.direct && s.acts
    val names = listOf(D("mouse-left"), D("mouse-middle"), D("mouse-right"))
    val keys = when {
        !picture || panel || s.keyboard || s.direct || !s.acts -> null
        tall -> if (deskHabits.keysTall) MouseKeys(names, (w - minOf(w - 20, 540f)) / 2, BAR + edge, minOf(w - 20, 540f)) else null
        else -> if (deskHabits.keysWide) MouseKeys(names, 10f, 10f, 220f) else null
    }
    val board = if (!picture || !s.keyboard || s.board == BoardPage.TYPING || !s.acts) null else {
        val glass = !tall && h < 500                               // (a phone on its side: the keys over the picture, seen through)
        BoardAt(if (tall) zone - edge else if (glass) minOf(h * 0.62f, 260f) else minOf(h * 0.45f, 380f), edge, glass)
    }
    LaunchedEffect(s.board) { deskHabits.board = s.board }
    KeysToo(picture && s.state == RemoteState.LIVE && s.acts)
    if (s.picture) RemoteScreen(s, deskBoard(s.mac), Modifier.fillMaxSize().windowInsetsPadding(if (tall) WindowInsets.statusBars.union(WindowInsets.displayCutout).only(WindowInsetsSides.Top) else WindowInsets.displayCutout.only(WindowInsetsSides.Horizontal)),
        low = if (board != null) (if (board.glass) 0f else board.height + edge) else if (!tall) 0f else if (pad) zone else BAR + edge,
        fill = tall && s.acts && (pad || w < 600), split = tall && !s.direct, front = picture && s.state == RemoteState.LIVE, keys = keys, board = board)
    val deeds = DeskDeeds(v.name, tall, figures, { figures = !figures }, turn?.takeIf { it.can }?.let { t -> { panel = false; t.to(wide = tall) } }, { show(DeskTool.FILES) }, ::end) { panel = false }
    if (picture) {
        BackHandler { if (board != null) s.keyboard = false else panel = !panel }
        if (tall) {
            Column(Modifier.align(Alignment.TopEnd).windowInsetsPadding(WindowInsets.statusBars.union(WindowInsets.displayCutout)).padding(2.dp)) { if (figures) Figures(s) }
            // (the phone's keyboard and its bar take this place)
            if (!s.keyboard) Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().windowInsetsPadding(WindowInsets.navigationBars), horizontalAlignment = Alignment.CenterHorizontally) {
                val room = (zone - BAR - edge).dp
                Box(Modifier.fillMaxWidth().height(room), Alignment.BottomCenter) {
                    if (pad && !panel) TouchPad(if (deskHabits.padSeen <= 3) listOf(D("pad-hint"), D("pad-hint-two"), D("pad-hint-picture")) else listOf(),
                        Modifier.fillMaxSize().padding(start = 10.dp, end = 10.dp, top = 8.dp, bottom = if (deskHabits.keysTall) 58.dp else 0.dp))
                    Slid(panel, slideInVertically { slide }, slideOutVertically { slide }) { DeskPanel(s, deeds, Modifier.widthIn(max = 560.dp).fillMaxSize().padding(start = 8.dp, end = 8.dp, top = 8.dp)) }
                }
                DeskBar(s, panel, { panel = it }, Modifier.height(BAR.dp))
            }
        } else Box(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.displayCutout)) {
            if (panel) Box(Modifier.fillMaxSize().pointerInput(Unit) { detectTapGestures { panel = false } })
            else Row(Modifier.align(Alignment.TopEnd).padding(2.dp), Arrangement.spacedBy(8.dp)) {
                if (figures) Figures(s)
                // (the whole of it is the button: what misses it is a finger on the screen)
                Box(Modifier.size(56.dp, 48.dp).clickable { panel = true }.testTag("desk-menu"), Alignment.Center) {
                    Box(Modifier.size(42.dp, 32.dp).background(Color.Black.copy(alpha = 0.45f), CircleShape), Alignment.Center) { Icon(Icons.Filled.MoreHoriz, D("menu"), tint = Color.White) }
                }
            }
            Slid(panel, slideInHorizontally { slide }, slideOutHorizontally { slide }, Modifier.align(Alignment.TopEnd)) { DeskPanel(s, deeds, Modifier.width(356.dp).padding(8.dp)) }
        }
    }
    if (v.tool == DeskTool.FILES) FilesPage(files, s, v.name, ::back)
    if (s.state != RemoteState.LIVE || v.why != null || v.tool == DeskTool.PICTURE && !s.seen) { BackHandler { end() }; Notice(v, s, ::end) }
    if (asking) DeskAsk(D("tasks-going"), D("tasks-going-d"), D("disconnect"), { asking = false }) { leave() }
    v.filesNo?.let { DeskAsk(it.text, it.help, null, { v.filesNo = null }) {} }
}

@Composable
private fun Slid(on: Boolean, enter: EnterTransition, exit: ExitTransition, modifier: Modifier = Modifier, content: @Composable () -> Unit) =
    AnimatedVisibility(on, modifier, enter + fadeIn(), exit + fadeOut()) { content() }

/** A real keyboard's keys that are else the system's (the search key, Alt+Tab) are the other computer's while its picture is
 *  in front. (Android 16 QPR2 on; Esc held gives them back) */
@Composable
private fun KeysToo(on: Boolean) {
    val window = LocalActivity.current?.window ?: return
    if (Build.VERSION.SDK_INT >= 36 && Build.VERSION.SDK_INT_FULL >= Build.VERSION_CODES_FULL.BAKLAVA_1) DisposableEffect(on) {
        window.attributes = window.attributes.apply { setKeyboardCaptureEnabled(on) }
        onDispose { if (on) window.attributes = window.attributes.apply { setKeyboardCaptureEnabled(false) } }
    }
}

/** Turns the phone's picture without the phone (its lock on turning does not matter then). Where the lock is off the phone
 *  has its say again once it is held that way. */
private class Turn(private val a: Activity) : OrientationEventListener(a) {
    private var wide = false
    val can = a.resources.configuration.smallestScreenWidthDp < 600      // (a larger one: the system does not listen)
    fun to(wide: Boolean) {
        this.wide = wide
        a.requestedOrientation = if (wide) ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE else ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
        if (Settings.System.getInt(a.contentResolver, Settings.System.ACCELEROMETER_ROTATION, 0) == 1) enable()
    }
    override fun onOrientationChanged(deg: Int) {
        if (deg == ORIENTATION_UNKNOWN) return
        val side = deg in 60..120 || deg in 240..300
        val up = deg !in 30..330 || deg in 150..210
        if (if (wide) side else up) end()
    }
    fun end() { disable(); a.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED }
}

@Composable
private fun Figures(s: RemoteSession) {
    val f = s.figures
    fun ms(v: Double) = String.format(Locale.ROOT, "%.1f", v)
    Text("${f.width}×${f.height}  ${Math.round(f.fps)} fps  ${f.kbps.toInt()} kbit/s\nRTT ${f.rtt}  dec ${ms(f.decode)}  show ${ms(f.show)}  input ${ms(f.input)} ms",
        Modifier.background(Color.Black.copy(alpha = 0.55f), RoundedCornerShape(6.dp)).padding(6.dp), Color.White, fontSize = 11.sp, fontFamily = FontFamily.Monospace, lineHeight = 14.sp)
}

/** While there is no picture: what is waited for, or why it ended and what can be done. */
@Composable
private fun Notice(v: DeskVisit, s: RemoteSession?, leave: () -> Unit) {
    val why = v.why
    var late by remember { mutableStateOf(false) }
    LaunchedEffect(why == null) { late = false; delay(12_000); late = true }
    val title = when {
        why != null -> if (v.wasLive) "ended" else if (v.tool == DeskTool.FILES) "files-no" else "no"
        v.wasLive && s?.state != RemoteState.LIVE -> "lost"
        else -> if (s == null) "asking" else "connecting"
    }
    Box(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing).imePadding(), Alignment.Center) {
        YTheme("dark") {
            Surface(Modifier.padding(24.dp).widthIn(max = 380.dp), RoundedCornerShape(18.dp), Color(0xF01E2023), Color.White) {
                Column(Modifier.padding(24.dp), Arrangement.spacedBy(14.dp), Alignment.CenterHorizontally) {
                    if (why == null) CircularProgressIndicator()
                    Text(L("mobile-desk-$title", "name" to v.name), Modifier.testTag("desk-title"), style = MaterialTheme.typography.titleMedium, textAlign = TextAlign.Center)
                    if (why != null) {
                        Text(why.text, Modifier.testTag("desk-no"), style = MaterialTheme.typography.bodyMedium, textAlign = TextAlign.Center)
                        why.help?.let { Text(it, color = Color.White.copy(alpha = 0.75f), style = MaterialTheme.typography.bodySmall, textAlign = TextAlign.Center) }
                    } else if (late) Text(D("late"), color = Color.White.copy(alpha = 0.75f), style = MaterialTheme.typography.bodySmall, textAlign = TextAlign.Center)
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        OutlinedButton(leave, Modifier.testTag("desk-back")) { Text(D("back")) }
                        if (why != null) OutlinedButton({ v.start() }, Modifier.testTag("desk-again")) { Text(D("again")) }
                    }
                }
            }
        }
    }
}

/** A question, or (no yes) a line to be read. */
@Composable
fun DeskAsk(title: String, text: String?, yes: String?, leave: () -> Unit, go: () -> Unit) =
    AlertDialog(leave, confirmButton = { TextButton({ leave(); go() }, Modifier.testTag("desk-ok")) { Text(yes ?: D("ok")) } },
        dismissButton = if (yes != null) ({ TextButton(leave) { Text(L("mobile-cancel")) } }) else null,
        title = { Text(title, style = MaterialTheme.typography.titleMedium) }, text = text?.let { { Text(it, Modifier.testTag("desk-why")) } })
