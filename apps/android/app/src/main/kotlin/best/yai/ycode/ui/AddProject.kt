// Adding a project from the phone (docs/remote.md "远程时添加项目"; the window's ui_add_project): the computer's folders
// (the C library's browse:<path>, RK_BROWSE: its home first, hidden ones apart, at most YC_BROWSE_MAX), walked on a page
// of its own (system back retraces the folders walked); "add this folder" asks for the workspace's trust as the window does
// (agents run the hooks and MCP servers a folder configures without asking), then CMD_ADD_PROJECT. A folder that is a
// project already is just opened.
package best.yai.ycode.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Folder
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.DriveFolderUpload
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.BuildConfig
import best.yai.ycode.client.Client
import best.yai.ycode.client.Debug
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText

@Composable
fun AddProjectScreen() {
    val y = Y.c
    // asked of the core ("" its home; tests, debug builds: YCODE_BROWSE, a scratch folder on the test host)
    var path by rememberSaveable { mutableStateOf(if (BuildConfig.DEBUG) Debug.args["YCODE_BROWSE"] ?: "" else "") }
    var hidden by rememberSaveable { mutableStateOf(false) }
    var trusting by remember { mutableStateOf(false) }
    var query by rememberSaveable { mutableStateOf("") }
    val key = "browse:$path"
    val doc = Client.doc(key)
    val r = doc.root
    val dir = r["dir"].s
    val all = (r["folders"].arr + if (hidden) r["hidden"].arr else emptyList()).map { it.s }
    val shown = if (query.isEmpty()) all else all.filter { it.contains(query, true) }
    val on = linked()
    // (system back retraces the folders walked, then leaves the page, as the system's own pickers do)
    val trail = remember { mutableStateListOf<String>() }
    fun go(p: String) { query = ""; trail.add(path); path = p }
    fun up() = go(dir.substringBeforeLast('/', "").ifEmpty { "/" })
    BackHandler(trail.isNotEmpty()) { query = ""; path = trail.removeAt(trail.lastIndex) }
    Uses(key)
    Scaffold(topBar = { ListBar(L("mobile-project-add"), query, { query = it }, L("mobile-browse-search"), back = true) },
        bottomBar = {
            Button(onClick = {
                val p = Client.doc("projects").root["projects"].arr.firstOrNull { it["path"].s == dir }
                if (p != null) { Nav.back(); Nav.open(Route.Project(p["id"].i64)) } else trusting = true   // (a project already: opened, no trust asked again)
            }, enabled = dir.isNotEmpty() && on, colors = ButtonDefaults.buttonColors(containerColor = y.ink, contentColor = y.bg),
                modifier = Modifier.fillMaxWidth().navigationBarsPadding().padding(horizontal = Space.card, vertical = 8.dp).testTag("browse-add")) {
                Text(L("mobile-browse-here"), fontWeight = FontWeight.SemiBold, modifier = Modifier.padding(vertical = 6.dp))
            }
        }, containerColor = y.bg) { pad ->
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            item("dir") {
                Row(Modifier.fillMaxWidth().padding(horizontal = Space.side, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Icon(Icons.Filled.Folder, null, tint = y.accent)
                    Spacer(Modifier.width(10.dp))
                    Text(dir.ifEmpty { " " }, fontFamily = FontFamily.Monospace, fontSize = 13.sp, color = y.ink, maxLines = 1, overflow = TextOverflow.StartEllipsis,
                        modifier = Modifier.testTag("browse-dir"))
                }
            }
            if (dir != "/" && dir.isNotEmpty()) item("up") {
                ListItem(leadingContent = { Icon(Icons.Outlined.DriveFolderUpload, null) }, headlineContent = { Text(L("mobile-browse-up")) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent), modifier = Modifier.clickable { up() }.testTag("browse-up"))
            }
            item("div") { HorizontalDivider(color = y.line) }
            when {
                r["state"].s == "error" -> item("err") { Text(coreText(r["error"].s), style = MaterialTheme.typography.bodySmall, color = y.err, modifier = Modifier.padding(Space.side)) }
                !doc.present || (r["state"].s == "loading" && all.isEmpty()) -> item("sk") {
                    Column(Modifier.padding(Space.side), verticalArrangement = Arrangement.spacedBy(16.dp)) { repeat(6) { SkeletonLines(18.dp) } }
                }
                shown.isEmpty() -> item("empty") { Text(L("mobile-browse-empty"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(Space.side)) }
            }
            items(shown, key = { it }) { f ->
                ListItem(leadingContent = { Icon(Icons.Outlined.Folder, null, tint = if (f.startsWith(".")) y.faint else y.dim) },
                    headlineContent = { Text(f, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                    trailingContent = { Icon(Icons.Outlined.ChevronRight, null, tint = y.faint) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                    modifier = Modifier.clickable { go(if (dir == "/") "/$f" else "$dir/$f") }.testTag("browse-$f"))
            }
            if (r["more"].int > 0) item("more") { Text(L("mobile-browse-more", "n" to r["more"].int), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(Space.side)) }
            if (r["hidden"].arr.isNotEmpty()) item("hidden") {
                ListItem(headlineContent = { Text(L("mobile-browse-hidden")) }, trailingContent = { Switch(hidden, { hidden = it }) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent))
            }
        }
    }
    if (trusting) AlertDialog(onDismissRequest = { trusting = false }, title = { Text(L("mobile-trust-title")) },
        text = { Text(L("mobile-trust-desc") + "\n\n" + dir) },
        confirmButton = { TextButton(onClick = { trusting = false; Client.cmd("op" to "add_project", "path" to dir); Nav.back() }, modifier = Modifier.testTag("trust-ok")) { Text(L("mobile-trust-ok")) } },
        dismissButton = { TextButton(onClick = { trusting = false }) { Text(L("mobile-cancel")) } })
}
