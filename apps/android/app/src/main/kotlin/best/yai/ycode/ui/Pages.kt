// The pages behind the conversation's menu -- changes and their diffs, files and a file's preview -- all on the thread's
// folder (its worktree when it has one); the usage; and Settings.
package best.yai.ycode.ui

import android.content.ClipboardManager
import android.graphics.Bitmap
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.rememberTransformableState
import androidx.compose.foundation.gestures.transformable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.InsertDriveFile
import androidx.compose.material.icons.automirrored.outlined.Launch
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.outlined.BarChart
import androidx.compose.material.icons.outlined.ContentPaste
import androidx.compose.material.icons.outlined.Edit
import androidx.compose.material.icons.outlined.Folder
import androidx.compose.material.icons.outlined.Info
import androidx.compose.material.icons.outlined.Laptop
import androidx.compose.material.icons.outlined.MoreVert
import androidx.compose.material.icons.outlined.Palette
import androidx.compose.material.icons.outlined.Public
import androidx.compose.material.icons.outlined.QrCodeScanner
import androidx.compose.material.icons.outlined.Speed
import androidx.compose.material.icons.outlined.Translate
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SecondaryTabRow
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Switch
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.BuildConfig
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** a pushed page's bar: back and a title */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PageBar(title: String, actions: @Composable () -> Unit = {}) {
    TopAppBar(navigationIcon = { BackButton() }, title = { Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis) }, actions = { actions() })
}

@Composable
fun ChangesScreen(thread: Long, root: Long, turn: Int) {
    val y = Y.c
    var which by rememberSaveable { mutableIntStateOf(0) }
    // a project group's working trees: its members', each under its name, then its own folder's
    val folders = if (which == 1) groupAt(root)?.let { places(it, root) } else null
    val keys = folders?.map { "wchanges:${it.root}" } ?: listOf(if (which == 0) "changes:$thread:${maxOf(turn, 1)}" else "wchanges:$root")
    val d = Client.doc(keys[0]).root
    val none = keys.all { Client.doc(it).root["state"].s == "ready" && Client.doc(it).root["files"].arr.isEmpty() }
    Uses("projects", *keys.toTypedArray())
    Scaffold(topBar = { PageBar(L("mobile-changes")) }, containerColor = y.bg) { pad ->
        Column(Modifier.padding(pad)) {
            SecondaryTabRow(selectedTabIndex = which) {
                Tab(which == 0, { which = 0 }, text = { Text(L("mobile-this-turn")) })
                Tab(which == 1, { which = 1 }, text = { Text(L("mobile-working-tree")) })
            }
            LazyColumn(Modifier.fillMaxSize()) {
                if (folders == null && d["state"].s == "error") item { Text(L("mobile-loading-failed", "why" to L(d["error"].s)), color = y.err, modifier = Modifier.padding(Space.side)) }
                else if (none) item { EmptyState(L("mobile-no-changes"), null, Icons.AutoMirrored.Outlined.InsertDriveFile, Modifier.heightIn(min = 300.dp)) }
                else if (keys.none { Client.doc(it).present }) item { Column(Modifier.padding(Space.side), verticalArrangement = Arrangement.spacedBy(14.dp)) { repeat(6) { SkeletonLines(20.dp) } } }
                if (folders == null) changedFiles(d["files"].arr) { p -> if (which == 0) "diff:$thread:${maxOf(turn, 1)}:$p" else "wdiff:$root:$p" }
                else for (f in folders) {
                    val files = Client.doc("wchanges:${f.root}").root["files"].arr
                    if (files.isEmpty()) continue
                    item("at${f.root}") { PlaceHead(f.name) }
                    changedFiles(files, "${f.root}:") { p -> "wdiff:${f.root}:$p" }
                }
            }
        }
    }
}

/** a list of changes; diff: the key of a path's diff (a folder's is asked of that folder) */
private fun LazyListScope.changedFiles(files: List<J>, id: String = "", diff: (String) -> String) {
    items(files, key = { id + it["path"].s }) { f ->
        val y = Y.c
        Row(Modifier.fillMaxWidth().clickable { Nav.open(Route.Diff(diff(f["path"].s), f["path"].s)) }.padding(horizontal = Space.side, vertical = 14.dp),
            verticalAlignment = Alignment.CenterVertically) {
            val st = f["status"].s
            Text(st, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold, color = when (st) { "D" -> y.err; "M" -> y.wait; else -> y.rev }, modifier = Modifier.width(20.dp))
            Text(f["path"].s, fontFamily = FontFamily.Monospace, fontSize = 13.sp, color = y.ink, maxLines = 1, overflow = TextOverflow.MiddleEllipsis, modifier = Modifier.weight(1f))
            Text(" +${f["added"].int}", fontFamily = FontFamily.Monospace, fontSize = 13.sp, color = y.rev)
            Text(" −${f["removed"].int}", fontFamily = FontFamily.Monospace, fontSize = 13.sp, color = y.err)
        }
    }
}

/** the head of a project group's folder in a list */
@Composable
private fun PlaceHead(name: String) =
    Text(name, style = MaterialTheme.typography.labelLarge, color = Y.c.dim, maxLines = 1, overflow = TextOverflow.Ellipsis,
        modifier = Modifier.padding(start = Space.side, end = Space.side, top = 18.dp, bottom = 4.dp))

@Composable
fun DiffScreen(key: String, path: String) {
    val y = Y.c
    val d = Client.doc(key).root
    Uses(key)
    Scaffold(topBar = { PageBar(path.substringAfterLast('/')) }, containerColor = y.bg) { pad ->
        val hunks = d["hunks"].arr
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            if (!Client.doc(key).present) item { Column(Modifier.padding(Space.side), verticalArrangement = Arrangement.spacedBy(8.dp)) { repeat(16) { SkeletonLines(13.dp) } } }
            for ((hi, h) in hunks.withIndex()) {
                item("h$hi") { Text("@@ −${h["old_start"].int} +${h["new_start"].int} @@", fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.dim, modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)) }
                itemsIndexed(h["lines"].arr, key = { i, _ -> "h$hi-$i" }) { _, l ->
                    val t = l["t"].s
                    Text(t + " " + l["s"].s, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.ink,
                        modifier = Modifier.fillMaxWidth().background(if (t == "+") y.rev.copy(alpha = 0.16f) else if (t == "-") y.err.copy(alpha = 0.14f) else Color.Transparent)
                            .padding(horizontal = 10.dp))
                }
            }
            if (d["truncated"].bool) item { Text(L("mobile-truncated"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(10.dp)) }
        }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
fun FilesScreen(root: Long, path: String, thread: Long) {
    val y = Y.c
    val ctx = LocalContext.current
    var query by rememberSaveable { mutableStateOf("") }
    val key = if (query.isEmpty()) "dir:$root:$path" else "files:$root:$query"
    val d = Client.doc(key).root
    val group = if (path.isEmpty() && query.isEmpty()) groupAt(root) else null
    // the member of the conversation's project group this folder is ("" its own folder): said in the title, and before a
    // path quoted, as the window writes it ("name/path"; the core tells the agent the whole path)
    val member = memberName(Client.doc("thread:$thread").root["root"].i64, root)
    Uses(key, "projects", "thread:$thread")
    @Composable fun row(name: String, full: String, isDir: Boolean, dim: Boolean, mono: Boolean) {
        var menu by remember { mutableStateOf(false) }
        Box {
            Row(Modifier.fillMaxWidth().combinedClickable(onClick = { Nav.open(if (isDir) Route.Files(root, full, thread) else Route.Preview(root, full, thread)) },
                onLongClick = { if (!isDir) menu = true }).padding(horizontal = Space.side, vertical = 13.dp), verticalAlignment = Alignment.CenterVertically) {
                Icon(if (isDir) Icons.Outlined.Folder else Icons.AutoMirrored.Outlined.InsertDriveFile, null, tint = if (isDir) y.accent else y.dim, modifier = Modifier.size(20.dp))
                Spacer(Modifier.width(14.dp))
                Text(name, color = if (dim) y.dim else y.ink, maxLines = 1, overflow = TextOverflow.MiddleEllipsis,
                    fontFamily = if (mono) FontFamily.Monospace else null, fontSize = if (mono) 13.sp else 15.sp)
            }
            DropdownMenu(menu, onDismissRequest = { menu = false }) {
                DropdownMenuItem(text = { Text(L("mobile-quote-in-chat")) }, onClick = { menu = false; Nav.quote = if (member.isEmpty()) full else "$member/$full"; Nav.backTo(Route.Thread(thread)) })
                DropdownMenuItem(text = { Text(L("mobile-preview")) }, onClick = { menu = false; Nav.open(Route.Preview(root, full, thread)) })
                DropdownMenuItem(text = { Text(L("mobile-copy-path")) }, onClick = { menu = false; copyText(ctx, full) })
            }
        }
    }
    Scaffold(topBar = { ListBar(if (path.isNotEmpty()) path.substringAfterLast('/') else member.ifEmpty { L("mobile-files") }, query, { query = it }, L("mobile-search-files"), back = true) },
        containerColor = y.bg) { pad ->
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            if (group != null) {   // (a project group's own folder: its members first, each opens its own)
                items(places(group, 0), key = { "at${it.root}" }) { p ->
                    Row(Modifier.fillMaxWidth().clickable { Nav.open(Route.Files(p.root, "", thread)) }.padding(horizontal = Space.side, vertical = 13.dp).testTag("member-${p.name}"),
                        verticalAlignment = Alignment.CenterVertically) {
                        ProjectTile(p.name, 24, accent = true)
                        Spacer(Modifier.width(12.dp))
                        Text(p.name, color = y.ink, fontSize = 15.sp, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                    }
                }
                item("own") { PlaceHead(L("group-own-folder")) }
            }
            if (!Client.doc(key).present) item { Column(Modifier.padding(Space.side), verticalArrangement = Arrangement.spacedBy(16.dp)) { repeat(8) { SkeletonLines(18.dp) } } }
            if (query.isEmpty()) items(d["entries"].arr, key = { it["name"].s }) { e ->
                val full = if (path.isEmpty()) e["name"].s else path + "/" + e["name"].s
                row(e["name"].s, full, e["kind"].s == "dir" || e["kind"].s == "link_dir", e["ignored"].bool, false)
            } else items(d["files"].arr, key = { it["path"].s }) { f -> row(f["path"].s, f["path"].s, false, false, true) }
        }
    }
}

/** a file read only, colored by src/syntax (the window's colors): a line at a time, built as it scrolls in */
@Composable
fun PreviewScreen(root: Long, path: String, thread: Long) {
    val y = Y.c
    val key = "file:$root:$path"
    val d = Client.doc(key).root
    val kinds = d["kinds"].arr.map { it.s }
    Uses(key)
    Scaffold(topBar = {
        PageBar(path.substringAfterLast('/')) {
            if (d["kind"].s == "text") IconButton(onClick = { Nav.open(Route.Edit(root, path)) }, modifier = Modifier.testTag("edit")) { Icon(Icons.Outlined.Edit, L("mobile-edit")) }
        }
    }, containerColor = y.bg) { pad ->
        BoxWithConstraints(Modifier.padding(pad).fillMaxSize()) {
            when (d["kind"].s) {
                "image" -> ImagePreview(root, path, maxWidth.value)
                "binary" -> EmptyState(L("mobile-binary"), null, Icons.AutoMirrored.Outlined.InsertDriveFile)
                "large" -> CodeLines(maxWidth.value) { headLines(root, path) }
                "" -> Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) { repeat(14) { SkeletonLines(13.dp) } }
                else -> CodeLines(maxWidth.value) {
                    itemsIndexed(d["lines"].arr) { i, l -> NumberedLine(i, l, kinds) }
                    if (d["truncated"].bool) item { Text(L("mobile-truncated"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(10.dp)) }
                }
            }
        }
    }
}

/** the lines in a list that scrolls both ways (long lines sideways, the whole page together) */
@Composable
private fun CodeLines(width: Float, content: LazyListScope.() -> Unit) {
    LazyColumn(Modifier.fillMaxSize().horizontalScroll(rememberScrollState()).widthIn(min = width.dp), contentPadding = PaddingValues(vertical = 8.dp), content = content)
}

@Composable
private fun NumberedLine(i: Int, l: J, kinds: List<String>) {
    val y = Y.c
    Row {
        Text("${i + 1}", fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = y.faint, modifier = Modifier.widthIn(min = 40.dp).padding(end = 10.dp),
            textAlign = androidx.compose.ui.text.style.TextAlign.End)
        Text(coloredLine(y, l, kinds), fontFamily = FontFamily.Monospace, fontSize = 12.sp, lineHeight = 17.sp, softWrap = false, modifier = Modifier.padding(end = 16.dp))
    }
}

/** a text file over 1 MB: its start (RK_FILEHEAD, 256 KB ended at a line's end), colored, and how much more there is */
private fun LazyListScope.headLines(root: Long, path: String) {
    val key = "head:$root:262144:$path"
    item("uses") { Uses(key) }
    item("head") {
        val y = Y.c
        val ctx = LocalContext.current
        val d = Client.doc(key).root
        when {
            d["state"].s == "error" -> Text(coreText(d["error"].s), color = y.dim, modifier = Modifier.padding(16.dp))
            d["size"].int == 0 -> Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) { repeat(14) { SkeletonLines(13.dp) } }
            else -> Text(L("mobile-large-head", "size" to bytesText(ctx, d["size"].i64)), style = MaterialTheme.typography.bodySmall, color = y.dim,
                modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp).testTag("large-head"))
        }
    }
    item("lines") {
        val y = Y.c
        val d = Client.doc(key).root
        val kinds = d["kinds"].arr.map { it.s }
        Column { d["lines"].arr.forEachIndexed { i, l -> NumberedLine(i, l, kinds) } }
        if (d["cut"].bool || d["truncated"].bool) Text(L("mobile-truncated"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(10.dp))
    }
}

/** a picture of the folder, decoded by the core (RK_IMAGE, its longer side what the screen needs, at most YCC_IMAGE_SIDE)
 *  and handed over as pixels (ycc_bytes); pinched to zoom, a double tap zooms in or back */
@Composable
private fun ImagePreview(root: Long, path: String, widthDp: Float) {
    val y = Y.c
    val density = LocalDensity.current.density
    val side = minOf(2048, (maxOf(widthDp, 320f) * density).toInt())
    val key = "image:$root:$side:$path"
    val doc = Client.doc(key)
    Uses(key)
    val bitmap by produceState<Bitmap?>(null, doc.ver) {
        val w = doc.root["w"].int
        val h = doc.root["h"].int
        val px = if (w > 0 && h > 0) Client.bytes(key) else null
        if (px != null && px.size == w * h * 4) value = withContext(Dispatchers.Default) {
            // (RGBA8, straight alpha as the core decodes it, into the system's ARGB ints)
            val ints = IntArray(w * h)
            for (i in ints.indices) {
                val o = i * 4
                ints[i] = (px[o + 3].toInt() and 0xFF shl 24) or (px[o].toInt() and 0xFF shl 16) or (px[o + 1].toInt() and 0xFF shl 8) or (px[o + 2].toInt() and 0xFF)
            }
            Bitmap.createBitmap(ints, w, h, Bitmap.Config.ARGB_8888)
        }
    }
    var scale by remember { mutableFloatStateOf(1f) }
    var offset by remember { mutableStateOf(androidx.compose.ui.geometry.Offset.Zero) }
    val zoom = rememberTransformableState { z, pan, _ -> scale = (scale * z).coerceIn(1f, 6f); offset += pan }
    Column(Modifier.fillMaxSize().padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        val b = bitmap
        when {
            b != null -> {
                Image(b.asImageBitmap(), path, modifier = Modifier.fillMaxWidth().weight(1f, fill = false).testTag("image")
                    .graphicsLayer { scaleX = scale; scaleY = scale; translationX = offset.x; translationY = offset.y }
                    .transformable(zoom)
                    .pointerInput(Unit) { detectTapGestures(onDoubleTap = { if (scale > 1f) { scale = 1f; offset = androidx.compose.ui.geometry.Offset.Zero } else scale = 2.5f }) })
                Text("${doc.root["width"].int} × ${doc.root["height"].int}", style = MaterialTheme.typography.labelMedium, color = y.dim)
            }
            doc.root["state"].s == "error" || doc.root["too_big"].bool -> Text(doc.root["error"].str?.let(::coreText) ?: L("mobile-binary"), color = y.dim)
            else -> Box(Modifier.fillMaxWidth().aspectRatio(1.5f).clip(RoundedCornerShape(10.dp)).background(y.fill))
        }
    }
}

// ---- usage ----

/** the agents' usage on the computer, read only (docs/usage.md; RK_USAGE through the usage: view): today, this week or
 *  this month, its totals and the range before, then by model */
@Composable
fun UsageScreen() {
    val y = Y.c
    var range by rememberSaveable { mutableStateOf("week") }
    val key = "usage:range=$range;back=0;group=model"
    val u = Client.doc(key).root["usage"]
    val tot = u["totals"]
    val prev = u["prev"]
    fun tokens(s: J) = s["in"].int + s["out"].int + s["cr"].int + s["cw"].int
    fun money(v: Double) = "$%.2f".format(v)
    Uses(key)
    Scaffold(topBar = { PageBar(L("mobile-usage")) }, containerColor = y.bg) { pad ->
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            item("range") {
                val ranges = listOf("day" to "mobile-usage-day", "week" to "mobile-usage-week", "month" to "mobile-usage-month")
                SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(16.dp)) {
                    ranges.forEachIndexed { i, (v, id) -> SegmentedButton(range == v, { range = v }, SegmentedButtonDefaults.itemShape(i, ranges.size)) { Text(L(id)) } }
                }
            }
            if (u.isNull) item("sk") { Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(16.dp)) { repeat(3) { SkeletonLines(18.dp) } } }
            else {
                item("tokens") { Stat(L("mobile-usage-tokens"), countText(tokens(tot)), countText(tokens(prev))) }
                item("req") { Stat(L("mobile-usage-requests"), countText(tot["req"].int), countText(prev["req"].int)) }
                if (tot["cost_n"].int > 0) item("cost") { Stat(L("mobile-usage-cost"), money(tot["cost"].num), money(prev["cost"].num)) }
                item("note") { Text(L("mobile-usage-note"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp)) }
                val rank = u["rank"].arr
                if (rank.isNotEmpty()) {
                    item("h") { SettingsHead(L("mobile-usage-by-model")) }
                    itemsIndexed(rank) { _, r ->
                        ListItem(headlineContent = { Text(if (r["name"].s.isEmpty()) L("mobile-usage-unknown") else coreText(r["name"].s), maxLines = 1) },
                            trailingContent = {
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    Text(countText(tokens(r)), color = y.dim)
                                    if (r["cost_n"].int > 0) Text("  " + money(r["cost"].num), style = MaterialTheme.typography.labelSmall, color = y.faint)
                                }
                            }, colors = ListItemDefaults.colors(containerColor = Color.Transparent))
                    }
                }
            }
        }
    }
}

@Composable
private fun Stat(name: String, value: String, was: String) {
    val y = Y.c
    Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp), verticalAlignment = Alignment.Bottom) {
        Text(name, style = MaterialTheme.typography.bodyLarge, color = y.ink, modifier = Modifier.weight(1f))
        Text(value, style = MaterialTheme.typography.titleLarge, color = y.ink)
        Text("  " + L("mobile-usage-was", "v" to was), style = MaterialTheme.typography.labelSmall, color = y.faint)
    }
}

// ---- settings ----

@Composable
fun SettingsHead(s: String) = Text(s, style = MaterialTheme.typography.labelLarge, color = Y.c.accent, modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 24.dp, bottom = 6.dp))

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SettingsScreen() {
    val y = Y.c
    val ctx = LocalContext.current
    val envs = Client.doc("envs").root
    val link = Client.doc("app").root["link"]
    val up = link["state"].s == "up"
    var adding by remember { mutableStateOf(false) }
    var scanning by remember { mutableStateOf(false) }
    var theming by remember { mutableStateOf(false) }
    var renaming by remember { mutableStateOf<J?>(null) }
    Uses("settings", "app", "link", "envs")
    Scaffold(topBar = { TopAppBar(title = { Text(L("mobile-tab-settings")) }) }, containerColor = y.bg) { pad ->
        LazyColumn(Modifier.padding(pad).fillMaxSize()) {
            item("h-computers") { SettingsHead(L("mobile-computers")) }
            items(envs["envs"].arr, key = { "e" + it["id"].s }) { e ->
                val current = e["id"].s == envs["current"].s
                var menu by remember { mutableStateOf(false) }
                ListItem(
                    leadingContent = { Icon(if (e["kind"].s == "direct") Icons.Outlined.Laptop else Icons.Outlined.Public, null) },
                    headlineContent = { Text(e["name"].s) },
                    supportingContent = {
                        Column {
                            Text(e["addr"].s, fontFamily = FontFamily.Monospace, fontSize = 12.sp, maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
                            if (current) Text(if (up) L("mobile-connected") + (linkQuality()?.let { " · $it" } ?: "") else L("mobile-connecting"),
                                color = if (up) y.rev else y.dim, style = MaterialTheme.typography.labelMedium)
                        }
                    },
                    trailingContent = {
                        Box {
                            IconButton(onClick = { menu = true }) { Icon(Icons.Outlined.MoreVert, L("mobile-a11y-more")) }
                            DropdownMenu(menu, onDismissRequest = { menu = false }) {
                                DropdownMenuItem(text = { Text(L(if (current) "mobile-disconnect" else "mobile-connect")) },
                                    onClick = { menu = false; Client.cmd("op" to if (current) "env_disconnect" else "env_connect", "id" to e["id"].s) })
                                DropdownMenuItem(text = { Text(L("mobile-rename")) }, onClick = { menu = false; renaming = e })
                                DropdownMenuItem(text = { Text(L("mobile-remove"), color = y.err) }, onClick = { menu = false; Client.cmd("op" to "env_remove", "id" to e["id"].s) })
                            }
                        }
                    },
                    colors = ListItemDefaults.colors(containerColor = if (current) y.card else Color.Transparent),
                    modifier = Modifier.clickable { Client.cmd("op" to if (current) "env_disconnect" else "env_connect", "id" to e["id"].s) })
            }
            item("scan") { SettingRow(Icons.Outlined.QrCodeScanner, L("mobile-pair-scan"), tag = "pair-scan") { scanning = true } }
            item("paste") {
                SettingRow(Icons.Outlined.ContentPaste, L("mobile-pair-paste"), tag = "pair-paste") {
                    val cm = ctx.getSystemService(ClipboardManager::class.java)
                    cm?.primaryClip?.getItemAt(0)?.coerceToText(ctx)?.toString()?.trim()?.takeIf { it.isNotEmpty() }?.let { Client.openLink(it) }
                }
            }
            item("direct") { SettingRow(Icons.Filled.Add, L("mobile-add-direct"), tag = "add-direct") { adding = true } }
            item("hint") { Text(L("mobile-pair-hint"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(horizontal = 16.dp, vertical = 6.dp)) }
            // translation: the computer's settings (the window shows the same), only while one is connected
            if (up) {
                val set = Client.doc("settings").root["settings"]
                item("h-tr") { SettingsHead(L("mobile-translation")) }
                item("tr") {
                    ListItem(leadingContent = { Icon(Icons.Outlined.Translate, null) }, headlineContent = { Text(L("mobile-translate-send")) },
                        supportingContent = { Text(L("mobile-translate-send-desc") + "\n" + L("mobile-translate-into", "lang" to langName(replyLang()))) },
                        trailingContent = {
                            Switch(set["translation.send"].bool, { Client.cmd("op" to "setting_set", "key" to "translation.send", "value" to if (it) true else null) },
                                modifier = Modifier.testTag("translate-send"))
                        }, colors = ListItemDefaults.colors(containerColor = Color.Transparent))
                }
                item("h-usage") { SettingsHead(L("mobile-usage")) }
                item("usage") { SettingRow(Icons.Outlined.BarChart, L("mobile-usage"), tag = "usage") { Nav.open(Route.Usage) } }
                item("quota") { SettingRow(Icons.Outlined.Speed, L("mobile-quota"), tag = "quota") { Nav.open(Route.Quota) } }
            }
            item("h-look") { SettingsHead(L("mobile-appearance")) }
            item("look") {
                SettingRow(Icons.Outlined.Palette, L("mobile-appearance"), L(when (Prefs.theme) { "dark" -> "mobile-theme-dark"; "light" -> "mobile-theme-light"; else -> "mobile-theme-system" })) { theming = true }
            }
            item("h-about") { SettingsHead(L("mobile-about")) }
            item("version") { SettingRow(Icons.Outlined.Info, L("mobile-version", "v" to BuildConfig.VERSION_NAME)) {} }
            item("licenses") { SettingRow(Icons.AutoMirrored.Outlined.Launch, L("mobile-licenses")) { Nav.open(Route.Licenses) } }
            item("end") { Spacer(Modifier.height(32.dp)) }
        }
    }
    if (adding) AddDirectDialog { adding = false }
    if (scanning) ScanSheet { scanning = false }
    renaming?.let { e ->
        var name by remember(e) { mutableStateOf(e["name"].s) }
        AlertDialog(onDismissRequest = { renaming = null }, title = { Text(L("mobile-rename")) },
            text = { OutlinedTextField(name, { name = it }, singleLine = true, label = { Text(L("mobile-name")) }) },
            confirmButton = { TextButton(onClick = { if (name.isNotBlank()) Client.cmd("op" to "env_rename", "id" to e["id"].s, "name" to name.trim()); renaming = null }) { Text(L("mobile-done")) } },
            dismissButton = { TextButton(onClick = { renaming = null }) { Text(L("mobile-cancel")) } })
    }
    if (theming) AlertDialog(onDismissRequest = { theming = false }, title = { Text(L("mobile-appearance")) },
        text = {
            Column {
                for ((v, id) in listOf("system" to "mobile-theme-system", "light" to "mobile-theme-light", "dark" to "mobile-theme-dark")) {
                    Row(Modifier.fillMaxWidth().clickable { Prefs.pickTheme(v); theming = false }.padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                        RadioButton(Prefs.theme == v, { Prefs.pickTheme(v); theming = false })
                        Text(L(id))
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = { theming = false }) { Text(L("mobile-cancel")) } })
}

@Composable
fun SettingRow(icon: androidx.compose.ui.graphics.vector.ImageVector, title: String, value: String? = null, tag: String? = null, tap: () -> Unit) {
    ListItem(leadingContent = { Icon(icon, null) }, headlineContent = { Text(title) }, supportingContent = value?.let { { Text(it) } },
        colors = ListItemDefaults.colors(containerColor = Color.Transparent),
        modifier = Modifier.clickable(onClick = tap).then(if (tag != null) Modifier.testTag(tag) else Modifier))
}

/** a computer reached straight (its host, port and the 64-hex key `ycode remote key` gives) */
@Composable
private fun AddDirectDialog(done: () -> Unit) {
    var name by remember { mutableStateOf("") }
    var host by remember { mutableStateOf("") }
    var port by remember { mutableStateOf("") }
    var key by remember { mutableStateOf("") }
    val ok = host.isNotBlank() && port.toIntOrNull() != null && key.trim().length == 64
    AlertDialog(onDismissRequest = done, title = { Text(L("mobile-add-direct")) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedTextField(name, { name = it }, singleLine = true, label = { Text(L("mobile-name")) })
                OutlinedTextField(host, { host = it.trim() }, singleLine = true, label = { Text(L("mobile-host")) }, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, autoCorrectEnabled = false))
                OutlinedTextField(port, { port = it.filter(Char::isDigit) }, singleLine = true, label = { Text(L("mobile-port")) }, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number))
                OutlinedTextField(key, { key = it }, singleLine = true, label = { Text(L("mobile-key")) }, textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
                    keyboardOptions = KeyboardOptions(autoCorrectEnabled = false))
            }
        },
        confirmButton = {
            TextButton(onClick = { Client.cmd("op" to "env_add_direct", "name" to name, "host" to host, "port" to (port.toIntOrNull() ?: 0), "key" to key.trim()); done() }, enabled = ok) { Text(L("mobile-add")) }
        },
        dismissButton = { TextButton(onClick = done) { Text(L("mobile-cancel")) } })
}

/** the open-source licenses the app carries (tools/gen-third-party-licenses.py) */
@Composable
fun LicensesScreen() {
    val y = Y.c
    val ctx = LocalContext.current
    val text by produceState("") { value = withContext(Dispatchers.IO) { runCatching { ctx.assets.open("THIRD-PARTY-LICENSES.txt").use { String(it.readBytes()) } }.getOrDefault("") } }
    Scaffold(topBar = { PageBar(L("mobile-licenses")) }, containerColor = y.bg) { pad ->
        val parts = remember(text) { text.split("\n\n").chunked(8).map { it.joinToString("\n\n") } }
        LazyColumn(Modifier.padding(pad).fillMaxSize(), contentPadding = PaddingValues(16.dp)) {
            items(parts) { Text(it, fontFamily = FontFamily.Monospace, fontSize = 11.sp, color = y.ink) }
        }
    }
}
