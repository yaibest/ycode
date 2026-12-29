// The switcher (the conversation's title) and a new thread as a draft of the conversation page.
package best.yai.ycode.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.outlined.AccountTree
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Laptop
import androidx.compose.material.icons.filled.UnfoldMore
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses

/** pick a project, start a thread in it; what waits and runs in every project; the project's threads */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SwitcherSheet(current: Long, startProject: Long, done: () -> Unit) {
    val y = Y.c
    var project by remember { mutableLongStateOf(startProject) }
    var query by remember { mutableStateOf("") }
    var picking by remember { mutableStateOf(false) }
    val inbox = Client.doc("inbox").root
    val ps = Client.doc("projects").root["projects"].arr
    val mine = Client.doc("threads:$project").root["threads"].arr
    fun filter(ts: List<J>) = if (query.isEmpty()) ts else ts.filter { threadTitle(it).contains(query, true) }
    Uses("threads:$project")
    ModalBottomSheet(onDismissRequest = done) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Box {
                TextButton(onClick = { picking = true }) {
                    Text(projectName(project), style = MaterialTheme.typography.titleMedium, maxLines = 1)
                    Icon(Icons.Filled.ArrowDropDown, null)
                }
                DropdownMenu(picking, onDismissRequest = { picking = false }) {
                    for (p in ps) DropdownMenuItem(text = { Text(p["name"].s) }, onClick = { picking = false; project = p["id"].i64 },
                        leadingIcon = { if (p["id"].i64 == project) Icon(Icons.Filled.Check, null) })
                }
            }
            Spacer(Modifier.weight(1f))
            FilledTonalButton(onClick = { done(); Nav.open(Route.Draft(project)) }) {
                Icon(Icons.Filled.Add, null, modifier = Modifier.size(18.dp))
                Spacer(Modifier.width(4.dp))
                Text(L("mobile-new-in-project", "p" to projectName(project)), maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
        OutlinedTextField(query, { query = it }, singleLine = true, placeholder = { Text(L("mobile-search-threads")) },
            modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp))
        LazyColumn(Modifier.fillMaxWidth().heightIn(max = 600.dp)) {
            item("h1") { Tag(L("mobile-switch-all-waiting"), Modifier.padding(start = 20.dp, top = 12.dp, bottom = 4.dp)) }
            items(filter(inbox["waiting"].arr + inbox["running"].arr), key = { "w" + it["id"].i64 }) { t ->
                ThreadRow(t, showProject = true, current = t["id"].i64 == current, picked = done)
            }
            item("h2") { Tag(L("mobile-switch-project-threads", "p" to projectName(project)), Modifier.padding(start = 20.dp, top = 16.dp, bottom = 4.dp)) }
            items(filter(mine), key = { "p" + it["id"].i64 }) { t -> ThreadRow(t, showProject = false, current = t["id"].i64 == current, picked = done) }
            item("end") { Spacer(Modifier.navigationBarsPadding()) }
        }
    }
}

/** A new thread (v4 section 9): an empty page, over the composer the computer (when there are several), the project and
 *  the worktree switch; the agent, model and permission in the composer as in a thread, kept here till the first
 *  message goes (CMD_NEW_THREAD's options). Made when the first message goes, the conversation then in its place. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun DraftScreen(startProject: Long) {
    val y = Y.c
    var project by rememberSaveable { mutableLongStateOf(startProject) }
    var agent by rememberSaveable { mutableStateOf("") }
    var worktree by rememberSaveable { mutableStateOf(false) }
    val options = remember { mutableStateMapOf<String, String>() }   // config id -> value, chosen here
    var sent by remember { mutableStateOf<Set<Long>?>(null) }
    var picking by remember { mutableStateOf(false) }
    var envMenu by remember { mutableStateOf(false) }
    val pick = Client.doc("pick").root["agent"].s
    val agents = Client.doc("agents").root["agents"].arr.filter { it["available"].isNull || it["available"].bool }
    val chosen = agent.ifEmpty { pick.ifEmpty { agents.firstOrNull()?.get("id")?.s ?: "" } }
    val opts = patched(Client.doc("agentopts:$chosen").root["options"], options.toMap())
    val threads = Client.doc("threads:$project").root["threads"].arr
    val envs = Client.doc("envs").root
    Uses("pick", "agents", "agentopts:$chosen", "threads:$project", "projects", "envs")
    // the thread made from this draft: the conversation replaces the draft
    LaunchedEffect(threads.map { it["id"].i64 }) {
        val before = sent ?: return@LaunchedEffect
        // (its agent may have sent out conversations of its own by the time the phone hears of it, listed before it: those are
        // no draft's; of what is left, the first made)
        val new = threads.filter { it["by"].i64 == 0L }.map { it["id"].i64 }.filter { it !in before }.minOrNull() ?: return@LaunchedEffect
        sent = null
        if (!Nav.split) Nav.back()
        Nav.open(Route.Thread(new))
    }
    Scaffold(topBar = { TopAppBar(navigationIcon = { BackButton() }, title = { Text(L("mobile-new-thread")) }) }, containerColor = y.bg,
        contentWindowInsets = WindowInsets.safeDrawing) { pad ->
        Column(Modifier.padding(pad).fillMaxSize()) {
            Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                Text(L("mobile-draft-ask"), style = MaterialTheme.typography.bodyLarge, color = y.faint)
            }
            Column(Modifier.padding(horizontal = 12.dp).padding(bottom = 4.dp)) {
                if (envs["envs"].arr.size > 1) Box {
                    WhereRow(Icons.Outlined.Laptop, envs["envs"].arr.firstOrNull { it["id"].s == envs["current"].s }?.get("name")?.s ?: "") { envMenu = true }
                    DropdownMenu(envMenu, onDismissRequest = { envMenu = false }) {
                        for (e in envs["envs"].arr) DropdownMenuItem(text = { Text(e["name"].s) }, onClick = { envMenu = false; Client.cmd("op" to "env_connect", "id" to e["id"].s) })
                    }
                }
                WhereRow(Icons.Outlined.Folder, projectName(project), Modifier.testTag("draft-project")) { picking = true }
                Row(Modifier.fillMaxWidth().clickable { worktree = !worktree }.padding(horizontal = 8.dp, vertical = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                    Icon(Icons.Outlined.AccountTree, null, tint = y.dim, modifier = Modifier.size(18.dp))
                    Spacer(Modifier.width(12.dp))
                    Text(L("mobile-worktree"), style = MaterialTheme.typography.bodyMedium, color = y.ink, modifier = Modifier.weight(1f))
                    Switch(worktree, { worktree = it }, modifier = Modifier.testTag("draft-worktree"))
                }
            }
            Box {
                Composer(thread = 0, project = project, agent = chosen, configs = opts, autofocus = true,
                    onSend = { text, files ->
                        sent = threads.map { it["id"].i64 }.toSet()
                        Client.cmd("op" to "new_thread", "project" to project, "agent" to chosen, "text" to text, "files" to files,
                            "worktree" to worktree, "options" to options.toMap())
                    },
                    onPickAgent = { if (it != agent) { agent = it; options.clear() } },
                    onSetOption = { id, v -> options[id] = v })
            }
        }
    }
    if (picking) ProjectPicker(project, { project = it }) { picking = false }
}

@Composable
private fun WhereRow(icon: androidx.compose.ui.graphics.vector.ImageVector, name: String, modifier: Modifier = Modifier, tap: () -> Unit) {
    val y = Y.c
    Row(modifier.fillMaxWidth().clickable(onClick = tap).padding(horizontal = 8.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        Icon(icon, null, tint = y.dim, modifier = Modifier.size(18.dp))
        Spacer(Modifier.width(12.dp))
        Text(name, style = MaterialTheme.typography.bodyMedium, color = y.ink, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Icon(Icons.Filled.UnfoldMore, null, tint = y.faint, modifier = Modifier.size(16.dp))
    }
}

/** the projects to start a thread in: searched by name and folder, the current one checked; one picked closes it */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ProjectPicker(current: Long, picked: (Long) -> Unit, done: () -> Unit) {
    val y = Y.c
    var query by remember { mutableStateOf("") }
    val ps = Client.doc("projects").root["projects"].arr
    val shown = if (query.isEmpty()) ps else ps.filter { it["name"].s.contains(query, true) || it["path"].s.contains(query, true) }
    Uses("projects")
    ModalBottomSheet(onDismissRequest = done) {
        Text(L("mobile-tab-projects"), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(horizontal = 16.dp))
        OutlinedTextField(query, { query = it }, singleLine = true, placeholder = { Text(L("mobile-search-projects")) },
            modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp))
        LazyColumn(Modifier.heightIn(max = 560.dp)) {
            if (shown.isEmpty()) item { Text(L("mobile-empty-projects"), color = y.dim, modifier = Modifier.padding(16.dp)) }
            items(shown, key = { it["id"].i64 }) { p ->
                ListItem(leadingContent = { ProjectTile(p["name"].s, 32) }, headlineContent = { Text(p["name"].s, maxLines = 1) },
                    supportingContent = { Text(projectNote(p), maxLines = 1, overflow = if (p["group"].bool) TextOverflow.Ellipsis else TextOverflow.MiddleEllipsis) },
                    trailingContent = { if (p["id"].i64 == current) Icon(Icons.Filled.Check, null, tint = y.accent) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                    modifier = Modifier.clickable { picked(p["id"].i64); done() })
            }
            item { Spacer(Modifier.navigationBarsPadding()) }
        }
    }
}
