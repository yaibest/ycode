// The home page (every project's threads in the Dock's four groups, then by project), the projects, one project's
// threads and a whole group. Rows: swipe right / left for the quick action (allow / deny a request; put off / archive),
// a long press starts selecting (Android's way): the contextual bar then pins, puts off or archives the selected ones.
package best.yai.ycode.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Archive
import androidx.compose.material.icons.filled.Bolt
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.Error
import androidx.compose.material.icons.filled.MarkEmailRead
import androidx.compose.material.icons.filled.MarkEmailUnread
import androidx.compose.material.icons.filled.PanTool
import androidx.compose.material.icons.filled.PushPin
import androidx.compose.material.icons.filled.Schedule
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Unarchive
import androidx.compose.material.icons.outlined.AccountTree
import androidx.compose.material.icons.outlined.Bolt
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Forum
import androidx.compose.material.icons.outlined.Laptop
import androidx.compose.material.icons.outlined.Memory
import androidx.compose.material.icons.outlined.MoreVert
import androidx.compose.material.icons.outlined.PushPin
import androidx.compose.material.icons.outlined.WifiOff
import androidx.compose.material.icons.filled.UnfoldMore
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExtendedFloatingActionButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SwipeToDismissBox
import androidx.compose.material3.SwipeToDismissBoxValue
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.rememberSwipeToDismissBoxState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText
import kotlinx.coroutines.launch

/** the four groups a person acts on (the computer's Dock has the same), and the two put-away lists */
private data class Group(val key: String, val title: String, val icon: ImageVector)
private val GROUPS = listOf(
    Group("waiting", "mobile-group-waiting", Icons.Filled.PanTool),
    Group("error", "mobile-group-error", Icons.Filled.Error),
    Group("running", "mobile-group-running", Icons.Filled.Bolt),
    Group("review", "mobile-group-review", Icons.Filled.Check),
)
private const val SHOWN_PER_GROUP = 3   // each group's newest on the home page; the rest on its own page

@Composable
private fun groupColor(key: String): Color = when (key) { "waiting" -> Y.c.wait; "error" -> Y.c.err; "running" -> Y.c.run; "review" -> Y.c.rev; else -> Y.c.dim }

/** The threads selected by a long press, with the bar's actions over them. */
class Selection {
    val ids = mutableStateListOf<Long>()
    val on: Boolean get() = ids.isNotEmpty()
    fun toggle(id: Long) { if (id in ids) ids.remove(id) else ids.add(id) }
    fun clear() = ids.clear()
}

/** the back arrow of a page pushed over another */
@Composable
fun BackButton() {
    IconButton(onClick = { Nav.back() }, modifier = Modifier.testTag("back")) {
        Icon(Icons.AutoMirrored.Filled.ArrowBack, L("mobile-a11y-back"))
    }
}

/** the bar while threads are selected: how many, and what to do with them (one selected: renamed too) */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SelectionBar(sel: Selection, threads: List<J>) {
    val chosen = threads.filter { it["id"].i64 in sel.ids }
    var renaming by remember { mutableStateOf<J?>(null) }
    var menu by remember { mutableStateOf(false) }
    androidx.activity.compose.BackHandler { sel.clear() }
    TopAppBar(
        title = { Text(L("mobile-selected", "n" to sel.ids.size)) },
        navigationIcon = { IconButton(onClick = { sel.clear() }) { Icon(Icons.Filled.Close, L("mobile-cancel")) } },
        colors = TopAppBarDefaults.topAppBarColors(containerColor = Y.c.selection),
        actions = {
            val allPinned = chosen.isNotEmpty() && chosen.all { it["pinned"].bool }
            val allArchived = chosen.isNotEmpty() && chosen.all { it["archived"].bool }
            IconButton(onClick = { chosen.forEach { mark(it, "pin", if (allPinned) 0 else 1) }; sel.clear() }) {
                Icon(if (allPinned) Icons.Outlined.PushPin else Icons.Filled.PushPin, L(if (allPinned) "mobile-unpin" else "mobile-pin"))
            }
            IconButton(onClick = { chosen.forEach { mark(it, "snooze", if (it["snooze_until"].int > 0) 0 else snoozeUntil()) }; sel.clear() }) {
                Icon(Icons.Filled.Schedule, L("mobile-snooze"))
            }
            IconButton(onClick = { chosen.forEach { mark(it, "archive", if (allArchived) 0 else 1) }; sel.clear() }, modifier = Modifier.testTag("sel-archive")) {
                Icon(if (allArchived) Icons.Filled.Unarchive else Icons.Filled.Archive, L(if (allArchived) "mobile-unarchive" else "mobile-archive"))
            }
            val markable = chosen.filter(::canMarkUnread)
            val allUnread = markable.isNotEmpty() && markable.all { it["unseen"].bool }
            if (chosen.size == 1 || markable.isNotEmpty()) {
                Box {
                    IconButton(onClick = { menu = true }) { Icon(Icons.Outlined.MoreVert, L("mobile-a11y-more")) }
                    DropdownMenu(menu, onDismissRequest = { menu = false }) {
                        if (markable.isNotEmpty()) DropdownMenuItem(text = { Text(L(if (allUnread) "mobile-mark-read" else "mobile-mark-unread")) },
                            leadingIcon = { Icon(if (allUnread) Icons.Filled.MarkEmailRead else Icons.Filled.MarkEmailUnread, null) },
                            onClick = { menu = false; markable.forEach { mark(it, "unread", if (allUnread) 0 else 1) }; sel.clear() })
                        if (chosen.size == 1) DropdownMenuItem(text = { Text(L("mobile-rename")) }, leadingIcon = { Icon(Icons.Filled.Edit, null) },
                            onClick = { menu = false; renaming = chosen[0] })
                    }
                }
            }
        })
    renaming?.let { t -> RenameDialog(t) { renaming = null; sel.clear() } }
}

/** a thread renamed (the window's) */
@Composable
fun RenameDialog(t: J, done: () -> Unit) {
    var name by remember { mutableStateOf(t["title"].str?.let(::coreText) ?: "") }
    AlertDialog(onDismissRequest = done, title = { Text(L("mobile-rename")) },
        text = { OutlinedTextField(name, { name = it }, singleLine = true, label = { Text(L("mobile-name")) }) },
        confirmButton = {
            TextButton(onClick = {
                val n = name.trim()
                if (n.isNotEmpty()) Client.cmd("op" to "rename_thread", "thread" to t["id"].i64, "title" to n)
                done()
            }) { Text(L("mobile-done")) }
        },
        dismissButton = { TextButton(onClick = done) { Text(L("mobile-cancel")) } })
}

private fun mark(t: J, what: String, value: Int) = Client.cmd("op" to "mark", "thread" to t["id"].i64, "what" to what, "value" to value)
private fun snoozeUntil() = (System.currentTimeMillis() / 1000 + 3 * 3600).toInt()

/** the app bar of a list page: its title, a search that opens in the bar, its actions; the selection's bar instead while
 *  threads are selected */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ListBar(title: String, query: String, onQuery: (String) -> Unit, searchHint: String, back: Boolean,
            sel: Selection? = null, threads: List<J> = emptyList(), actions: @Composable () -> Unit = {}) {
    if (sel != null && sel.on) { SelectionBar(sel, threads); return }
    var searching by rememberSaveable { mutableStateOf(query.isNotEmpty()) }
    val focus = remember { FocusRequester() }
    if (searching) {
        androidx.activity.compose.BackHandler { searching = false; onQuery("") }
        TopAppBar(
            navigationIcon = { IconButton(onClick = { searching = false; onQuery("") }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, L("mobile-cancel")) } },
            title = {
                TextField(query, onQuery, singleLine = true, placeholder = { Text(searchHint) },
                    modifier = Modifier.fillMaxWidth().focusRequester(focus).testTag("search"),
                    colors = TextFieldDefaults.colors(focusedContainerColor = Color.Transparent, unfocusedContainerColor = Color.Transparent,
                        focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent))
            },
            actions = { if (query.isNotEmpty()) IconButton(onClick = { onQuery("") }) { Icon(Icons.Filled.Close, L("mobile-clear")) } })
        LaunchedEffect(Unit) { focus.requestFocus() }
    } else {
        TopAppBar(
            title = { Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
            navigationIcon = { if (back) BackButton() },
            actions = {
                IconButton(onClick = { searching = true }, modifier = Modifier.testTag("search-open")) { Icon(Icons.Filled.Search, searchHint) }
                actions()
            })
    }
}

@Composable
fun InboxScreen() {
    val r = Client.doc("inbox").root
    val linked = linked()
    val projects = r["projects"].arr
    val shown = GROUPS.filter { r[it.key].arr.isNotEmpty() }
    var query by rememberSaveable { mutableStateOf("") }
    val q = query.trim()
    val sel = remember { Selection() }
    var allBots by rememberSaveable { mutableStateOf(false) }
    val list = rememberLazyListState()
    val all = GROUPS.flatMap { r[it.key].arr } + projects.flatMap { it["threads"].arr }
    Uses("projects", "agents", "envs", "link", *(if (q.isEmpty()) emptyArray() else arrayOf("find:$q")))
    Scaffold(
        topBar = { ListBar(L("mobile-tab-home"), query, { query = it }, L("mobile-search-threads"), back = false, sel = sel, threads = all) },
        floatingActionButton = {
            val p = lastProject(r)
            if (p != 0L && !sel.on) ExtendedFloatingActionButton(
                text = { Text(L("mobile-new-thread")) }, icon = { Icon(Icons.Filled.Edit, null) },
                expanded = list.firstVisibleItemIndex == 0, onClick = { Nav.open(Route.Draft(p)) },
                modifier = Modifier.testTag("new-thread"))
        },
        containerColor = Y.c.bg,
    ) { pad ->
        LazyColumn(state = list, contentPadding = PaddingValues(bottom = 96.dp), modifier = Modifier.padding(pad).fillMaxSize().testTag("inbox")) {
            if (q.isNotEmpty()) { foundThreads(q, sel); return@LazyColumn }
            item("computer") { ComputerCard(r) }
            botsWaiting(allBots) { allBots = !allBots }
            if (shown.isEmpty() && projects.isEmpty()) item("empty") {
                EmptyState(if (linked) L("mobile-home-empty-title") else L("mobile-home-unlinked-title"),
                    if (linked) L("mobile-empty-threads") else L("mobile-home-unlinked"),
                    if (linked) Icons.Outlined.Forum else Icons.Outlined.WifiOff, Modifier.heightIn(min = 280.dp))
            }
            // (each group a card: its heading above, its newest rows in it, "All N" its last row)
            for (g in shown) {
                val n = r["count_${g.key}"].int
                val rows = r[g.key].arr.take(SHOWN_PER_GROUP)
                val slots = rows.size + if (n > SHOWN_PER_GROUP) 1 else 0
                item("g-${g.key}") {
                    SectionHead(L(g.title), n, groupColor(g.key), live = g.key == "running") { Nav.open(Route.Group("inbox", g.key, g.title)) }
                }
                itemsIndexed(rows, key = { _, t -> "g-${g.key}-${t["id"].i64}" }) { i, t ->
                    CardSlot(i, slots) { ThreadRow(t, showProject = true, sel = sel, container = Y.c.card) }
                }
                if (n > SHOWN_PER_GROUP) item("g-${g.key}-all") {
                    CardSlot(slots - 1, slots) { MoreRow(L("mobile-project-all", "n" to n)) { Nav.open(Route.Group("inbox", g.key, g.title)) } }
                }
            }
            for (p in projects) {
                val pid = p["id"].i64
                val rows = p["threads"].arr
                val more = p["count"].int > rows.size
                val slots = rows.size + if (more) 1 else 0
                item("p-$pid") { ProjectHead(p) { Nav.open(Route.Project(pid)) } }
                itemsIndexed(rows, key = { _, t -> "p-$pid-${t["id"].i64}" }) { i, t ->
                    CardSlot(i, slots) { ThreadRow(t, showProject = false, sel = sel, container = Y.c.card) }
                }
                if (more) item("p-$pid-all") { CardSlot(slots - 1, slots) { MoreRow(L("mobile-project-all", "n" to p["count"].int)) { Nav.open(Route.Project(pid)) } } }
            }
            val away = listOf(Triple("later", "mobile-group-later", Icons.Filled.Schedule), Triple("archived", "mobile-group-archived", Icons.Filled.Archive))
                .filter { r["count_${it.first}"].int > 0 }
            if (away.isNotEmpty()) {
                item("putaway") { Spacer(Modifier.height(20.dp)) }
                itemsIndexed(away, key = { _, a -> "m-${a.first}" }) { i, (key, title, icon) ->
                    CardSlot(i, away.size) {
                        PutAwayRow(icon, L(title), r["count_$key"].int, Modifier.testTag("marked-$key")) { Nav.open(Route.Group("marked:$key", "threads", title)) }
                    }
                }
            }
        }
    }
}

private fun lastProject(r: J): Long =
    r["projects"].arr.flatMap { it["threads"].arr }.maxByOrNull { it["updated"].int }?.get("project")?.i64
        ?: Client.doc("projects").root["projects"][0]["id"].i64

/** every project's threads matching the words (the library's find:, titles and project names, the archived too) */
private fun LazyListScope.foundThreads(q: String, sel: Selection) {
    val d = Client.doc("find:$q")
    val ts = d.root["threads"].arr
    if (ts.isEmpty() && d.present) item("none") { Text(L("mobile-search-none"), color = Y.c.dim, modifier = Modifier.padding(Space.side)) }
    items(ts, key = { "f-${it["id"].i64}" }) { t -> ThreadRow(t, showProject = true, sel = sel) }
    if (d.root["more"].int > 0) item("more") { Text(L("mobile-search-more", "n" to d.root["more"].int), color = Y.c.dim, modifier = Modifier.padding(Space.side)) }
}

/** The computer this phone is on, how the link is, what it has; tapped: switch computers or go add one. */
@Composable
private fun ComputerCard(stats: J) {
    val y = Y.c
    val envs = Client.doc("envs").root
    val current = envs["current"].s
    val name = envs["envs"].arr.firstOrNull { it["id"].s == current }?.get("name")?.s
    val link = Client.doc("app").root["link"]
    val up = link["state"].s == "up"
    val agents = Client.doc("agents").root["agents"].arr.count { it["available"].isNull || it["available"].bool }
    var menu by remember { mutableStateOf(false) }
    Column(Modifier.padding(horizontal = Space.card).padding(top = 4.dp, bottom = 4.dp).clip(RoundedCornerShape(20.dp)).background(y.card).padding(16.dp)) {
        Box {
            Row(Modifier.fillMaxWidth().clickable { menu = true }.testTag("computer"), verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.size(36.dp).clip(RoundedCornerShape(9.dp)).background(y.accentFill), contentAlignment = Alignment.Center) {
                    Icon(Icons.Outlined.Laptop, null, tint = Color.White, modifier = Modifier.size(20.dp))
                }
                Spacer(Modifier.width(12.dp))
                Column(Modifier.weight(1f)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(name ?: L("mobile-link-none"), style = MaterialTheme.typography.titleMedium, color = y.ink, maxLines = 1, overflow = TextOverflow.Ellipsis)
                        Icon(Icons.Filled.UnfoldMore, null, tint = y.dim, modifier = Modifier.size(16.dp))
                    }
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Dot(if (up) y.rev else if (link["failed"].bool) y.err else y.wait, 7.dp)
                        Spacer(Modifier.width(6.dp))
                        Text(when {
                            current.isEmpty() -> L("mobile-link-none")
                            up -> L("mobile-connected") + (linkQuality()?.let { " · $it" } ?: "")
                            link["failed"].bool -> L(link["status"].s)
                            else -> L("mobile-connecting")
                        }, style = MaterialTheme.typography.bodySmall, color = y.dim, maxLines = 1, overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.testTag("link-quality"))
                    }
                }
            }
            DropdownMenu(menu, onDismissRequest = { menu = false }) {
                for (e in envs["envs"].arr) {
                    DropdownMenuItem(text = { Text(e["name"].s) }, onClick = { menu = false; Client.cmd("op" to "env_connect", "id" to e["id"].s) },
                        leadingIcon = { Icon(if (e["id"].s == current) Icons.Filled.Check else Icons.Outlined.Laptop, null) })
                }
                HorizontalDivider()
                DropdownMenuItem(text = { Text(L("mobile-computer-add")) }, leadingIcon = { Icon(Icons.Filled.Add, null) },
                    onClick = { menu = false; Nav.select(2) })
            }
        }
        Spacer(Modifier.height(16.dp))
        Row {
            Stat(Icons.Outlined.Folder, stats["count_projects"].int, "mobile-stat-projects")
            Stat(Icons.Outlined.Forum, stats["count_threads"].int, "mobile-stat-threads")
            Stat(Icons.Outlined.Bolt, stats["count_running"].int, "mobile-stat-running")
            Stat(Icons.Outlined.Memory, agents, "mobile-stat-agents")
        }
        envs["envs"].arr.firstOrNull { it["id"].s == current }?.let { DeskWays(it, Modifier.padding(top = 12.dp)) }
    }
}

@Composable
private fun androidx.compose.foundation.layout.RowScope.Stat(icon: ImageVector, n: Int, label: String) {
    val y = Y.c
    // (a small tile each: the icon and the number on one line, the word under)
    Column(Modifier.weight(1f).padding(horizontal = 3.dp).clip(RoundedCornerShape(12.dp)).background(y.fill.copy(alpha = if (y.dark) 0.55f else 0.7f))
        .padding(vertical = 10.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Icon(icon, null, tint = y.accent, modifier = Modifier.size(15.dp))
            Spacer(Modifier.width(5.dp))
            Text("$n", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold, color = y.ink)
        }
        Text(L(label), style = MaterialTheme.typography.labelSmall, color = y.dim, maxLines = 1)
    }
}

/** a group's heading: its dot (pulsing while live), name and how many; opens it whole */
@Composable
private fun SectionHead(title: String, count: Int, color: Color, live: Boolean, open: () -> Unit) {
    val y = Y.c
    Row(Modifier.fillMaxWidth().padding(top = 18.dp).clickable(onClick = open).padding(start = Space.side, end = 16.dp, top = 6.dp, bottom = 8.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.shimmer(live)) { Dot(color) }
        Spacer(Modifier.width(10.dp))
        Text(title, style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold, color = y.ink)
        Spacer(Modifier.width(6.dp))
        Text("$count", style = MaterialTheme.typography.titleSmall, color = y.dim, modifier = Modifier.weight(1f))
        Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(20.dp))
    }
}

/** a project's heading on the home page: its letters, name, what waits and runs, how many; opens its page */
@Composable
private fun ProjectHead(p: J, open: () -> Unit) {
    val y = Y.c
    Row(Modifier.fillMaxWidth().padding(top = 18.dp).clickable(onClick = open).padding(start = Space.side, end = 16.dp, top = 6.dp, bottom = 8.dp),
        verticalAlignment = Alignment.CenterVertically) {
        ProjectTile(p["name"].s, 22)
        Spacer(Modifier.width(10.dp))
        Row(Modifier.weight(1f), verticalAlignment = Alignment.CenterVertically) {
            Text(p["name"].s, style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold, color = y.ink, maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f, fill = false))
            Text("  ${p["count"].int}", style = MaterialTheme.typography.titleSmall, color = y.dim)
        }
        if (p["waiting"].int > 0) Counted(Icons.Filled.PanTool, p["waiting"].int, y.wait)
        if (p["running"].int > 0) Counted(Icons.Filled.Bolt, p["running"].int, y.run)
        Icon(Icons.Outlined.ChevronRight, null, tint = y.faint, modifier = Modifier.size(20.dp).padding(start = 2.dp))
    }
}

@Composable
private fun Counted(icon: ImageVector, n: Int, c: Color) {
    Row(Modifier.padding(start = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Icon(icon, null, tint = c, modifier = Modifier.size(13.dp))
        Text("$n", style = MaterialTheme.typography.labelLarge, color = c, modifier = Modifier.padding(start = 2.dp))
    }
}

/** a project's letters on a tile */
@Composable
fun ProjectTile(name: String, side: Int, accent: Boolean = false) {
    val y = Y.c
    Box(Modifier.size(side.dp).clip(RoundedCornerShape((side / 4).dp)).background(if (accent) y.accentFill else y.fill2), contentAlignment = Alignment.Center) {
        Text(name.take(2).uppercase(), fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold, fontSize = (side * 0.38f).sp,
            color = if (accent) Color.White else y.ink)
    }
}

@Composable
private fun MoreRow(text: String, open: () -> Unit) {
    val y = Y.c
    Row(Modifier.fillMaxWidth().clickable(onClick = open).heightIn(min = 48.dp).padding(start = 66.dp, end = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(text, style = MaterialTheme.typography.labelLarge, color = y.accent, modifier = Modifier.weight(1f))
        Icon(Icons.Outlined.ChevronRight, null, tint = y.accent, modifier = Modifier.size(18.dp))
    }
}

/** one row of a card: the card's corners on its first and last, a hairline between rows (from where the text starts) */
@Composable
fun CardSlot(i: Int, n: Int, content: @Composable () -> Unit) {
    val y = Y.c
    val r = 18.dp
    val shape = RoundedCornerShape(topStart = if (i == 0) r else 0.dp, topEnd = if (i == 0) r else 0.dp,
        bottomStart = if (i == n - 1) r else 0.dp, bottomEnd = if (i == n - 1) r else 0.dp)
    Box(Modifier.padding(horizontal = Space.card).clip(shape).background(y.card)) {
        content()
        if (i > 0) HorizontalDivider(Modifier.padding(start = 66.dp), color = y.line.copy(alpha = 0.7f), thickness = 0.5.dp)
    }
}

@Composable
private fun PutAwayRow(icon: ImageVector, title: String, n: Int, modifier: Modifier, open: () -> Unit) {
    val y = Y.c
    Row(modifier.fillMaxWidth().clickable(onClick = open).heightIn(min = 52.dp).padding(start = 23.dp, end = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        Icon(icon, null, tint = y.dim, modifier = Modifier.size(20.dp))
        Spacer(Modifier.width(23.dp))
        Text(title, style = MaterialTheme.typography.bodyLarge, color = y.ink, modifier = Modifier.weight(1f))
        Text("$n", style = MaterialTheme.typography.labelLarge, color = y.dim)
    }
}

/** A thread in a list: title, where and what, the state's mark at the right. Tap opens it (or, while selecting, selects
 *  it); a long press starts selecting; swipe right / left: allow / deny a request, else put off / archive. */
@OptIn(ExperimentalFoundationApi::class, ExperimentalMaterial3Api::class)
@Composable
fun ThreadRow(t: J, showProject: Boolean, sel: Selection? = null, current: Boolean = false, container: Color? = null, picked: (() -> Unit)? = null) {
    val y = Y.c
    val id = t["id"].i64
    val waiting = !t["ask"].isNull
    val selected = sel != null && id in sel.ids
    val scope = rememberCoroutineScope()
    val swipe = rememberSwipeToDismissBoxState()
    val allow = if (waiting) option(t, "allow") else null
    SwipeToDismissBox(
        state = swipe,
        enableDismissFromStartToEnd = sel?.on != true && (allow != null || !waiting),
        enableDismissFromEndToStart = sel?.on != true,
        onDismiss = { v ->
            if (v == SwipeToDismissBoxValue.StartToEnd) {
                if (allow != null) answer(t, allow) else mark(t, "snooze", if (t["snooze_until"].int > 0) 0 else snoozeUntil())
            } else if (v == SwipeToDismissBoxValue.EndToStart) {
                when {
                    waiting -> answer(t, option(t, "reject"))
                    t["archived"].bool -> mark(t, "archive", 0)
                    t["snooze_until"].int > 0 -> mark(t, "snooze", 0)
                    else -> mark(t, "archive", 1)
                }
            }
            scope.launch { swipe.reset() }
        },
        backgroundContent = { SwipeBack(swipe.dismissDirection, waiting, t) },
    ) {
        val bg by animateColorAsState(if (selected) y.selection else if (current) y.fill else container ?: y.bg, label = "row")
        Row(Modifier.fillMaxWidth().background(bg)
            .combinedClickable(
                onClick = { if (sel?.on == true) sel.toggle(id) else { picked?.invoke(); Nav.open(Route.Thread(id)) } },
                onLongClick = { sel?.toggle(id) },
                onLongClickLabel = L("mobile-select"))
            .heightIn(min = 68.dp).padding(start = 16.dp, end = 16.dp, top = 10.dp, bottom = 10.dp)
            .semantics { stateDescription = stateWords(t) }
            .testTag("thread-row"),
            verticalAlignment = Alignment.CenterVertically) {
            // the agent's mark, its state as a badge on its corner
            Box(Modifier.size(38.dp)) {
                AgentMark(t["agent"].s, 36.dp)
                stateColor(t)?.let { c ->
                    Box(Modifier.align(Alignment.BottomEnd).size(13.dp).clip(CircleShape).background(bg).padding(2.dp).clip(CircleShape).background(c))
                }
            }
            Spacer(Modifier.width(14.dp))
            Column(Modifier.weight(1f)) {
                Text(threadTitle(t), style = MaterialTheme.typography.bodyLarge,
                    fontWeight = if (t["unseen"].bool || !t["ask"].isNull) FontWeight.SemiBold else FontWeight.Normal,
                    color = y.ink, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Spacer(Modifier.height(2.dp))
                Text(subtitle(t, showProject), style = MaterialTheme.typography.bodySmall, color = stateWordColor(t) ?: y.dim, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            Spacer(Modifier.width(10.dp))
            // when, and under it the marks: pinned, in a worktree, the state
            Column(horizontalAlignment = Alignment.End, verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(ago(t["updated"].int), style = MaterialTheme.typography.labelSmall, color = y.faint, maxLines = 1)
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    if (t["pinned"].bool) Icon(Icons.Filled.PushPin, null, tint = y.faint, modifier = Modifier.size(13.dp))
                    if (t["worktree"].bool) Icon(Icons.Outlined.AccountTree, null, tint = y.faint, modifier = Modifier.size(13.dp))
                    StateMark(t)
                }
            }
        }
    }
}

/** what is under a row as it is swiped: the action's color and icon on the side it is swiped from */
@Composable
private fun SwipeBack(dir: SwipeToDismissBoxValue, waiting: Boolean, t: J) {
    val y = Y.c
    val (color, icon, words) = when (dir) {
        SwipeToDismissBoxValue.StartToEnd -> if (waiting) Triple(y.rev, Icons.Filled.Check, L("mobile-allow")) else Triple(y.wait, Icons.Filled.Schedule, L(if (t["snooze_until"].int > 0) "mobile-unsnooze" else "mobile-snooze"))
        SwipeToDismissBoxValue.EndToStart -> if (waiting) Triple(y.err, Icons.Filled.Close, L("mobile-deny")) else Triple(y.fill2, if (t["archived"].bool) Icons.Filled.Unarchive else Icons.Filled.Archive,
            L(if (t["archived"].bool) "mobile-unarchive" else if (t["snooze_until"].int > 0) "mobile-unsnooze" else "mobile-archive"))
        else -> Triple(Color.Transparent, null, "")
    }
    Box(Modifier.fillMaxSize().background(color).padding(horizontal = 24.dp),
        contentAlignment = if (dir == SwipeToDismissBoxValue.StartToEnd) Alignment.CenterStart else Alignment.CenterEnd) {
        if (icon != null) Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            val ink = if (color == y.fill2) y.ink else Color.White
            Icon(icon, null, tint = ink)
            Text(words, color = ink, style = MaterialTheme.typography.labelLarge)
        }
    }
}

/** the state's mark: the hand (waiting), turning (running), a red sign (error), a dot (done, not looked at) */
@Composable
fun StateMark(t: J) {
    val y = Y.c
    when {
        !t["ask"].isNull || t["pending"].int > 0 -> Icon(Icons.Filled.PanTool, null, tint = y.wait, modifier = Modifier.size(15.dp))
        t["status"].s == "running" || t["status"].s == "starting" || t["bg_tasks"].int + t["bg_agents"].int > 0 ->
            CircularProgressIndicator(Modifier.size(14.dp), strokeWidth = 2.dp, color = y.run)
        t["status"].s == "error" -> Icon(Icons.Filled.Error, null, tint = y.err, modifier = Modifier.size(16.dp))
        t["unseen"].bool -> Dot(y.accent)
        else -> Spacer(Modifier.size(1.dp))
    }
}

/** the second line's color when it says the state: waiting amber, an error red, running blue */
@Composable
private fun stateWordColor(t: J): Color? = when {
    !t["ask"].isNull -> Y.c.wait
    t["status"].s == "error" -> Y.c.err
    t["status"].s == "running" || t["status"].s == "starting" -> Y.c.run
    else -> null
}

/** what its marks say, for TalkBack */
private fun stateWords(t: J): String {
    val w = mutableListOf<String>()
    when {
        !t["ask"].isNull || t["pending"].int > 0 -> w.add(L("mobile-status-waiting"))
        t["status"].s == "running" || t["status"].s == "starting" -> w.add(L("mobile-status-running"))
        t["status"].s == "error" -> w.add(L("mobile-status-error"))
        t["unseen"].bool -> w.add(L("mobile-status-review"))
    }
    if (t["pinned"].bool) w.add(L("mobile-pin"))
    if (t["worktree"].bool) w.add(L("mobile-worktree"))
    return w.joinToString(", ")
}

private fun subtitle(t: J, showProject: Boolean): String {
    val parts = mutableListOf<String>()
    if (showProject) t["project_name"].str?.let { parts.add(it) }
    val ask = t["ask"]["title"].str
    when {
        ask != null -> parts.add(askTitle(t["ask"]))
        t["status"].s == "error" && t["error"].str != null -> parts.add(coreText(t["error"].s))
        t["status"].s == "running" || t["status"].s == "starting" -> parts.add(L("mobile-status-running"))
        t["bg_agents"].int > 0 -> parts.add(L("chat-agents-running", "n" to t["bg_agents"].int))
        t["bg_tasks"].int > 0 -> parts.add(L("chat-background", "n" to t["bg_tasks"].int))
        else -> parts.add(agentName(t["agent"].s))   // (the time is at the right)
    }
    return parts.joinToString(" · ")
}

/** the request's option of a kind (ACP: allow_once, reject_once ...), by its kind's start */
private fun option(t: J, kind: String): String? {
    for (o in t["ask"]["options"].arr) {
        val k = o["kind"].s
        val id = o["optionId"].str ?: o["id"].str
        if (k.startsWith(kind) || (id ?: "").startsWith(kind)) return id
    }
    return null
}

private fun answer(t: J, option: String?) =
    Client.cmd("op" to "permission", "thread" to t["id"].i64, "seq" to t["ask"]["seq"].int, "option" to option)

// ---- projects ----

@Composable
fun ProjectsScreen() {
    val y = Y.c
    val ps = Client.doc("projects").root["projects"].arr
    var query by rememberSaveable { mutableStateOf("") }
    val shown = if (query.isEmpty()) ps else ps.filter { it["name"].s.contains(query, ignoreCase = true) }
    val linked = linked()
    Uses("projects", "app")
    Scaffold(
        topBar = {
            ListBar(L("mobile-tab-projects"), query, { query = it }, L("mobile-search-projects"), back = false) {
                IconButton(onClick = { Nav.open(Route.AddProject) }, enabled = linked, modifier = Modifier.testTag("project-add")) {
                    Icon(Icons.Filled.Add, L("mobile-project-add"))
                }
            }
        },
        containerColor = y.bg,
    ) { pad ->
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            if (ps.isEmpty()) item {
                EmptyState(if (linked) L("mobile-empty-projects") else L("mobile-home-unlinked-title"),
                    if (linked) null else L("mobile-connect-first"), if (linked) Icons.Outlined.Folder else Icons.Outlined.WifiOff, Modifier.heightIn(min = 320.dp))
            }
            items(shown, key = { it["id"].i64 }) { p ->
                Row(Modifier.fillMaxWidth().clickable { Nav.open(Route.Project(p["id"].i64)) }.padding(horizontal = Space.side, vertical = 12.dp),
                    verticalAlignment = Alignment.CenterVertically) {
                    ProjectTile(p["name"].s, 40, accent = true)
                    Spacer(Modifier.width(14.dp))
                    Column(Modifier.weight(1f)) {
                        Text(p["name"].s, style = MaterialTheme.typography.bodyLarge, color = y.ink, maxLines = 1, overflow = TextOverflow.Ellipsis)
                        Text(projectNote(p), style = MaterialTheme.typography.bodySmall.let { if (p["group"].bool) it else it.copy(fontFamily = FontFamily.Monospace) }, color = y.dim,
                            maxLines = 1, overflow = if (p["group"].bool) TextOverflow.Ellipsis else TextOverflow.MiddleEllipsis)
                        Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.padding(top = 4.dp)) {
                            Chip(p["waiting"].int, "mobile-status-waiting", y.wait)
                            Chip(p["running"].int, "mobile-status-running", y.run)
                            Chip(p["review"].int, "mobile-status-review", y.rev)
                            Chip(p["errors"].int, "mobile-status-error", y.err)
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun Chip(n: Int, id: String, c: Color) {
    if (n <= 0) return
    Text("${L(id)} $n", style = MaterialTheme.typography.labelSmall, color = c,
        modifier = Modifier.clip(RoundedCornerShape(4.dp)).background(c.copy(alpha = 0.15f)).padding(horizontal = 6.dp, vertical = 2.dp))
}

/** a project's threads, newest first (the put-away in their own lists), with a search and the new thread's button */
@Composable
fun ProjectThreadsScreen(project: Long) {
    val key = "threads:$project"
    val ts = Client.doc(key).root["threads"].arr.filter { !it["archived"].bool && it["snooze_until"].int == 0 }
    var query by rememberSaveable { mutableStateOf("") }
    val shown = if (query.isEmpty()) ts else ts.filter { threadTitle(it).contains(query, ignoreCase = true) }
    val sel = remember { Selection() }
    val list = rememberLazyListState()
    Uses(key, "projects")
    Scaffold(
        topBar = { ListBar(projectName(project), query, { query = it }, L("mobile-search-threads"), back = true, sel = sel, threads = ts) },
        floatingActionButton = {
            if (!sel.on) ExtendedFloatingActionButton(text = { Text(L("mobile-new-thread")) }, icon = { Icon(Icons.Filled.Edit, null) },
                expanded = list.firstVisibleItemIndex == 0, onClick = { Nav.open(Route.Draft(project)) }, modifier = Modifier.testTag("new-thread"))
        },
        containerColor = Y.c.bg,
    ) { pad ->
        LazyColumn(state = list, contentPadding = PaddingValues(bottom = 96.dp), modifier = Modifier.padding(pad).fillMaxSize()) {
            if (ts.isEmpty() && Client.doc(key).present) item { EmptyState(L("mobile-empty-threads"), null, Icons.Outlined.Forum, Modifier.heightIn(min = 320.dp)) }
            if (!Client.doc(key).present) item { Column(Modifier.padding(Space.side)) { repeat(6) { SkeletonLines(44.dp); Spacer(Modifier.height(14.dp)) } } }
            items(shown, key = { it["id"].i64 }) { t -> ThreadRow(t, showProject = false, sel = sel) }
        }
    }
}

/** one of the four groups whole (as the inbox lists it: its newest 50), or the archived / later list (its own view) */
@Composable
fun GroupScreen(doc: String, key: String, title: String) {
    val d = Client.doc(doc)
    val ts = d.root[key].arr
    val sel = remember { Selection() }
    var query by rememberSaveable { mutableStateOf("") }
    val shown = if (query.isEmpty()) ts else ts.filter { threadTitle(it).contains(query, ignoreCase = true) }
    Uses(doc)
    Scaffold(topBar = { ListBar(L(title), query, { query = it }, L("mobile-search-threads"), back = true, sel = sel, threads = ts) }, containerColor = Y.c.bg) { pad ->
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            if (ts.isEmpty() && d.present) item { EmptyState(L("mobile-group-empty"), null, Icons.Outlined.Forum, Modifier.heightIn(min = 320.dp)) }
            items(shown, key = { it["id"].i64 }) { t -> ThreadRow(t, showProject = true, sel = sel) }
        }
    }
}
