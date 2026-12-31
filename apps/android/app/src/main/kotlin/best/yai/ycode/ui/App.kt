// The root: the theme, the destinations (a bottom bar on a phone, a rail with a list and a detail pane when wide), each
// destination's back stack, and the library's toasts as snackbars.
package best.yai.ycode.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.width
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Settings
import androidx.compose.material.icons.outlined.SpaceDashboard
import androidx.compose.material.icons.filled.Folder
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.SpaceDashboard
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.Icon
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.SnackbarDuration
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.SnackbarResult
import androidx.compose.material3.Text
import androidx.compose.material3.VerticalDivider
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.testTagsAsResourceId
import androidx.compose.ui.unit.dp
import androidx.navigation3.runtime.NavEntry
import androidx.navigation3.runtime.rememberSaveableStateHolderNavEntryDecorator
import androidx.navigation3.ui.NavDisplay
import best.yai.ycode.client.Client
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText

private data class Dest(val label: String, val on: ImageVector, val off: ImageVector)

@Composable
fun AppRoot() {
    YTheme(Prefs.theme) {
        Uses("inbox", "bots", "app", "projects", "envs")
        val snack = remember { SnackbarHostState() }
        Toasts(snack)
        LaunchedEffect(Client.doc("projects").ver) { if (Nav.pendingDraft) Nav.newThreadFromShortcut() }
        LaunchedEffect(Client.doc("inbox").ver) { debugOpen() }
        val y = Y.c
        // (debug builds: the test tags are resource ids too, for uiautomator and adb scripts)
        BoxWithConstraints(Modifier.fillMaxSize().background(y.bg).semantics { testTagsAsResourceId = best.yai.ycode.BuildConfig.DEBUG }) {
            val wide = maxWidth >= 600.dp
            LaunchedEffect(wide) { Nav.changeSplit(wide) }
            // (under a visit the pages are there, not to be reached)
            Box(if (Desk.visit != null) Modifier.clearAndSetSemantics {} else Modifier) { if (wide && Nav.split) WideRoot() else if (!wide && !Nav.split) NarrowRoot() }
            DeskOver()
            SnackbarHost(snack, Modifier.align(Alignment.BottomCenter))
        }
    }
}

private val dests @Composable get() = listOf(
    Dest(L("mobile-tab-home"), Icons.Filled.SpaceDashboard, Icons.Outlined.SpaceDashboard),
    Dest(L("mobile-tab-projects"), Icons.Filled.Folder, Icons.Outlined.Folder),
    Dest(L("mobile-tab-settings"), Icons.Filled.Settings, Icons.Outlined.Settings),
)

@Composable
private fun NarrowRoot() {
    val stack = Nav.stacks[Nav.tab]
    // (back at a destination's root other than home: to home, Material's rule; at home's: the app goes)
    BackHandler(enabled = Nav.tab != 0 && stack.size == 1) { Nav.tab = 0 }
    val holder = rememberSaveableStateHolder()
    Column(Modifier.fillMaxSize()) {
        Box(Modifier.weight(1f)) {
            holder.SaveableStateProvider("tab${Nav.tab}") { Pages(stack) }
        }
        AnimatedVisibility(stack.size == 1, enter = expandVertically() + fadeIn(), exit = shrinkVertically() + fadeOut()) {
            NavigationBar {
                val waiting = Client.doc("inbox").root["count_waiting"].int + Client.doc("bots").root["count"].int
                dests.forEachIndexed { i, d ->
                    NavigationBarItem(
                        selected = Nav.tab == i, onClick = { Nav.select(i) }, label = { Text(d.label) },
                        modifier = Modifier.testTag("tab-$i"),
                        icon = {
                            BadgedBox(badge = { if (i == 0 && waiting > 0) Badge { Text("$waiting") } }) {
                                Icon(if (Nav.tab == i) d.on else d.off, null)
                            }
                        })
                }
            }
        }
    }
}

/** the wide layout: the rail, the destination's page as the list, what it opens beside it */
@Composable
private fun WideRoot() {
    BackHandler(enabled = Nav.detail.isEmpty() && Nav.tab != 0) { Nav.tab = 0 }
    Row(Modifier.fillMaxSize()) {
        NavigationRail(Modifier.testTag("rail")) {
            val waiting = Client.doc("inbox").root["count_waiting"].int + Client.doc("bots").root["count"].int
            dests.forEachIndexed { i, d ->
                NavigationRailItem(
                    selected = Nav.tab == i, onClick = { Nav.select(i) }, label = { Text(d.label) },
                    modifier = Modifier.testTag("tab-$i"),
                    icon = { BadgedBox(badge = { if (i == 0 && waiting > 0) Badge { Text("$waiting") } }) { Icon(if (Nav.tab == i) d.on else d.off, null) } })
            }
        }
        Box(Modifier.width(380.dp).fillMaxHeight()) { Screen(Nav.stacks[Nav.tab].first()) }
        VerticalDivider()
        Box(Modifier.weight(1f).fillMaxHeight()) {
            if (Nav.detail.isEmpty()) EmptyState(L("mobile-split-empty"), L("mobile-split-empty-desc"))
            else Pages(Nav.detail)
        }
    }
}

@Composable
private fun Pages(stack: List<Route>) {
    NavDisplay(
        backStack = stack,
        onBack = { Nav.back() },
        entryDecorators = listOf(rememberSaveableStateHolderNavEntryDecorator()),
        entryProvider = { r -> NavEntry(r) { Screen(r) } },
    )
}

@Composable
fun Screen(r: Route) {
    when (r) {
        Route.Home -> InboxScreen()
        Route.Projects -> ProjectsScreen()
        Route.Settings -> SettingsScreen()
        is Route.Thread -> ConversationScreen(r.id)
        is Route.Draft -> DraftScreen(r.project)
        is Route.Project -> ProjectThreadsScreen(r.id)
        is Route.Changes -> ChangesScreen(r.thread, r.root, r.turn)
        is Route.Diff -> DiffScreen(r.key, r.path)
        is Route.Files -> FilesScreen(r.root, r.path, r.thread)
        is Route.Preview -> PreviewScreen(r.root, r.path, r.thread)
        is Route.Terminal -> TerminalScreen(r.root, r.name)
        is Route.Edit -> EditScreen(r.root, r.path)
        is Route.Group -> GroupScreen(r.doc, r.key, r.title)
        Route.AddProject -> AddProjectScreen()
        is Route.Computer -> ComputerScreen(r.id)
        Route.Usage -> UsageScreen()
        Route.Quota -> QuotaScreen()
        Route.Licenses -> LicensesScreen()
    }
}

/** The library's toasts ("app" view): the latest as a snackbar, its words translated when they are ids; done when it
 *  goes (timed out or swiped). */
@Composable
private fun Toasts(snack: SnackbarHostState) {
    val ts = Client.doc("app").root["toasts"].arr
    val t = ts.lastOrNull() ?: return
    val id = t["id"].int
    val text = t["text"].s.let { if (it.startsWith("\u0001")) coreText(it) else L(it) }
    LaunchedEffect(id) {
        val r = snack.showSnackbar(text, withDismissAction = true, duration = SnackbarDuration.Short)
        if (r == SnackbarResult.Dismissed || r == SnackbarResult.ActionPerformed) Client.cmd("op" to "toast_done", "id" to id)
    }
}

/** (debug builds) YCODE_OPEN=thread|changes|files|preview:<path>|diff:<path>|terminal|draft|desk|deskfiles|computer|thread:<id>: that page of
 *  the newest thread once the inbox has come (screenshots, tests) */
private var opened = false
private fun debugOpen() {
    if (!best.yai.ycode.BuildConfig.DEBUG || opened) return
    val what = best.yai.ycode.client.Debug.args["YCODE_OPEN"]?.takeIf { it.isNotEmpty() } ?: return
    if (what in listOf("desk", "deskfiles", "computer")) {   // (the current computer's)
        val envs = Client.doc("envs").root
        val e = envs["envs"].arr.firstOrNull { it["id"].s == envs["current"].s } ?: return
        opened = true
        if (what == "computer") { Nav.select(2); Nav.open(Route.Computer(e["id"].s)) } else Desk.open(e, if (what == "desk") DeskTool.PICTURE else DeskTool.FILES)
        return
    }
    if (what.startsWith("thread:")) { what.drop(7).toLongOrNull()?.let { opened = true; Nav.open(Route.Thread(it)) }; return }
    val r = Client.doc("inbox").root
    val t = (r["waiting"].arr + r["running"].arr + r["projects"].arr.flatMap { it["threads"].arr }).maxByOrNull { it["updated"].int } ?: return
    opened = true
    val id = t["id"].i64
    val root = t["root"].i64
    when {
        what == "draft" -> Nav.open(Route.Draft(t["project"].i64))
        what == "changes" -> { Nav.open(Route.Thread(id)); Nav.open(Route.Changes(id, root, t["turns"].int)) }
        what == "files" -> { Nav.open(Route.Thread(id)); Nav.open(Route.Files(root, "", id)) }
        what == "terminal" -> { Nav.open(Route.Thread(id)); Nav.open(Route.Terminal(root, "")) }
        what.startsWith("preview:") -> { Nav.open(Route.Thread(id)); Nav.open(Route.Preview(root, what.drop(8), id)) }
        what.startsWith("diff:") -> { Nav.open(Route.Thread(id)); Nav.open(Route.Diff("diff:$id:${maxOf(t["turns"].int, 1)}:${what.drop(5)}", what.drop(5))) }
        else -> Nav.open(Route.Thread(id))
    }
}
