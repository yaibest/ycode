// Where the screens go: three destinations (home, projects, settings) each with its own back stack, and the pages
// they lead to; the conversation page is where they all go (docs/design/mobile/mobile.md "界面"). In the wide layout
// (a tablet, a foldable open, a phone on its side) the destination's page is the list pane and what it opens goes in
// the detail pane's own stack.
package best.yai.ycode.ui

import android.content.Context
import android.content.SharedPreferences
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.SnapshotStateList
import best.yai.ycode.client.Client

/** The pages. The three roots are the destinations themselves; the rest are pushed over them. */
sealed interface Route {
    data object Home : Route
    data object Projects : Route
    data object Settings : Route
    data class Thread(val id: Long) : Route
    data class Draft(val project: Long) : Route
    data class Project(val id: Long) : Route
    data class Changes(val thread: Long, val root: Long, val turn: Int) : Route
    data class Diff(val key: String, val path: String) : Route
    data class Files(val root: Long, val path: String, val thread: Long) : Route
    data class Preview(val root: Long, val path: String, val thread: Long) : Route
    data class Terminal(val root: Long, val name: String) : Route
    data class Edit(val root: Long, val path: String) : Route
    data class Group(val doc: String, val key: String, val title: String) : Route
    data object AddProject : Route
    data class Computer(val id: String) : Route
    data object Usage : Route
    data object Quota : Route
    data object Licenses : Route
}

object Nav {
    var tab by mutableIntStateOf(0)
    val stacks: List<SnapshotStateList<Route>> = listOf(
        mutableStateListOf<Route>(Route.Home), mutableStateListOf<Route>(Route.Projects), mutableStateListOf<Route>(Route.Settings))
    /** the wide layout's detail pane: what is open beside the list (empty: nothing) */
    val detail = mutableStateListOf<Route>()
    var split by mutableStateOf(false)
        private set
    /** a file "quoted in the conversation" (Files' long press), for the composer to take */
    var quote by mutableStateOf<String?>(null)
    /** a message gone back to ("back to here"): into the composer again */
    var refill by mutableStateOf<String?>(null)
    private var left = 0L

    val stack: SnapshotStateList<Route> get() = if (split) detail else stacks[tab]

    fun open(r: Route) {
        if (split) {
            // a thread, a draft or a project starts the detail pane afresh; a thread opened from a project's page goes on
            // from it; the rest go on from what is there
            when (r) {
                is Route.Thread -> if (detail.size == 1 && detail[0] is Route.Project) detail.add(r) else detail.replaceAll(r)
                is Route.Draft, is Route.Project, is Route.Computer, Route.Usage, Route.Quota, Route.Licenses -> detail.replaceAll(r)
                else -> detail.add(r)
            }
            return
        }
        stacks[tab].add(r)
    }

    /** one page back; false when there is none (the destination's root: the system's back goes on from there) */
    fun back(): Boolean {
        val s = stack
        if (split) { if (s.isEmpty()) return false; s.removeAt(s.lastIndex); return true }
        if (s.size > 1) { s.removeAt(s.lastIndex); return true }
        return false
    }

    /** back to a page (the last time it is on the stack) */
    fun backTo(r: Route) {
        val s = stack
        val i = s.lastIndexOf(r)
        if (i >= 0) while (s.size > i + 1) s.removeAt(s.lastIndex)
    }

    /** a destination picked in the bar: picked again, back to its root (Material's rule) */
    fun select(t: Int) {
        if (t == tab && !split) { val s = stacks[t]; while (s.size > 1) s.removeAt(s.lastIndex) }
        tab = t
    }

    /** the layout changed (a window made wider or narrower): its pages carried over */
    fun changeSplit(on: Boolean) {
        if (on == split) return
        if (on) {
            detail.replaceAll(stacks[tab].drop(1))
            stacks.forEach { it.replaceAll(it.first()) }
        } else {
            val s = stacks[tab]
            s.replaceAll(listOf(s.first()) + detail)
            detail.clear()
        }
        split = on
    }

    /** every destination back to its root, nothing in the detail pane (tests: each starts from the home page) */
    fun reset() {
        tab = 0
        stacks.forEach { it.replaceAll(it.first()) }
        detail.clear()
    }

    fun wentAway() { left = System.currentTimeMillis() }
    fun cameBack() {
        if (left > 0 && System.currentTimeMillis() - left > 30 * 60 * 1000L) {   // (30 minutes away: back to the inbox)
            tab = 0
            stacks.forEach { it.replaceAll(it.first()) }
            detail.clear()
        }
        left = 0
    }

    /** the launcher's shortcut: a draft in the project last used */
    fun newThreadFromShortcut() {
        val r = Client.doc("inbox").root
        val p = r["projects"].arr.flatMap { it["threads"].arr }.maxByOrNull { it["updated"].int }?.get("project")?.i64
            ?: Client.doc("projects").root["projects"][0]["id"].i64
        pendingDraft = true
        if (p != 0L) { pendingDraft = false; tab = 0; open(Route.Draft(p)) }
    }
    /** a shortcut taken before the projects came: opened once they do */
    var pendingDraft = false
}

private fun <T> SnapshotStateList<T>.replaceAll(one: T) { clear(); add(one) }
private fun <T> SnapshotStateList<T>.replaceAll(all: List<T>) { clear(); addAll(all) }

/** the app's own preferences (the look) */
object Prefs {
    private lateinit var p: SharedPreferences
    var theme by mutableStateOf("system")
        private set
    fun init(c: Context) {
        p = c.getSharedPreferences("ycode", Context.MODE_PRIVATE)
        theme = p.getString("theme", "system") ?: "system"
    }
    fun pickTheme(v: String) { theme = v; p.edit().putString("theme", v).apply() }
}
