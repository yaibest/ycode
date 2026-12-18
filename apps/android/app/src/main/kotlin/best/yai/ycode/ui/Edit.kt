// The simple editor (decided 12-18: a plain text field and src/syntax's colors, no completion, no lint): a text file of
// the folder opened from its preview, its text whole from the core (the C library's edit:<root>:<path>, at most
// YCC_EDIT_BYTES), saved through the core (save_file, CMD_SAVE_FILE: a temporary file beside it renamed over it; R1).
// Saved over a newer one only when asked: the version it was begun from is kept, and a change on the computer meanwhile
// is said before saving. Colors after each pause in typing, made off the main thread (ycc_highlight is pure), laid
// over the text by a visual transformation (the text and the caret untouched); past YCC_SNIPPET_LINES the rest plain.
package best.yai.ycode.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.InsertDriveFile
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.OffsetMapping
import androidx.compose.ui.text.input.TransformedText
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

/** the colors of a text, as spans over it (offsets in UTF-16, the lines' own k made absolute) */
private class Colored(val text: String, val spans: List<AnnotatedString.Range<SpanStyle>>)

@Composable
fun EditScreen(root: Long, path: String) {
    val y = Y.c
    val key = "edit:$root:$path"
    val doc = Client.doc(key)
    val d = doc.root
    var text by remember { mutableStateOf("") }
    var base by remember { mutableLongStateOf(0L) }      // the file's version the text was begun from
    var began by remember { mutableStateOf(false) }
    var dirty by remember { mutableStateOf(false) }
    var saving by remember { mutableIntStateOf(0) }       // the "saved" count when a save was sent (0 none)
    var conflict by remember { mutableStateOf(false) }
    var leaving by remember { mutableStateOf(false) }
    var colored by remember { mutableStateOf<Colored?>(null) }
    val app = Client.doc("app")
    Uses(key, "app")

    // the file's text came (first, or newer): taken while nothing is changed here; a save of ours come back is the new base
    LaunchedEffect(doc.ver) {
        if (d["kind"].s != "text") return@LaunchedEffect
        val t = d["text"].str ?: return@LaunchedEffect
        val v = d["ver"].i64
        if (!began) { text = t; base = v; began = true; return@LaunchedEffect }
        if (saving != 0 || !dirty) { if (!dirty) text = t; base = v }
    }
    // our save's answer (EV_FILE_SAVED, in the app view's "saved"); the library also says it in a toast
    LaunchedEffect(app.ver) {
        if (saving == 0) return@LaunchedEffect
        val s = app.root["saved"].arr.lastOrNull { it["root"].i64 == root && it["path"].s == path && it["n"].int >= saving } ?: return@LaunchedEffect
        saving = 0
        if (s["ok"].bool) dirty = false
    }
    // the colors after a pause, off the main thread
    LaunchedEffect(text, d["language"].s) {
        delay(if (colored == null) 0 else 350)
        val lang = d["language"].str
        val code = text
        colored = withContext(Dispatchers.Default) { color(y, lang, code) }
    }
    fun send() {
        val before = app.root["saved"].arr.maxOfOrNull { it["n"].int } ?: 0
        saving = before + 1
        Client.cmd("op" to "save_file", "root" to root, "path" to path, "text" to text)
    }
    BackHandler(dirty) { leaving = true }
    Scaffold(topBar = {
        PageBar(path.substringAfterLast('/') + if (dirty) " •" else "") {
            TextButton(onClick = { if (d["ver"].i64 != base) conflict = true else send() }, enabled = dirty && saving == 0 && linked(), modifier = Modifier.testTag("save")) {
                Text(L("mobile-save"), fontWeight = FontWeight.SemiBold)
            }
        }
    }, containerColor = y.bg, contentWindowInsets = WindowInsets.safeDrawing) { pad ->
        when {
            d["too_big"].bool || (d["kind"].str != null && d["kind"].s != "text") ->
                EmptyState(L("mobile-edit-cannot"), L("mobile-edit-too-big"), Icons.AutoMirrored.Outlined.InsertDriveFile, Modifier.padding(pad))
            !began -> Column(Modifier.padding(pad).padding(Space.side), verticalArrangement = Arrangement.spacedBy(10.dp)) { repeat(12) { SkeletonLines(14.dp) } }
            else -> {
                val c = colored
                BasicTextField(text, { if (it != text) { text = it; dirty = true } },
                    textStyle = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 13.sp, lineHeight = 19.sp, color = y.ink),
                    cursorBrush = SolidColor(y.accent),
                    keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.None, autoCorrectEnabled = false),
                    visualTransformation = { s ->
                        TransformedText(if (c != null && c.text == s.text) AnnotatedString(s.text, c.spans) else s, OffsetMapping.Identity)
                    },
                    modifier = Modifier.padding(pad).fillMaxSize().padding(12.dp).testTag("editor"))
            }
        }
    }
    if (conflict) AlertDialog(onDismissRequest = { conflict = false }, title = { Text(L("mobile-edit-conflict-title")) }, text = { Text(L("mobile-edit-conflict-desc")) },
        confirmButton = { TextButton(onClick = { conflict = false; send() }) { Text(L("mobile-edit-overwrite"), color = y.err) } },
        dismissButton = {
            TextButton(onClick = { conflict = false; text = d["text"].s; base = d["ver"].i64; dirty = false }) { Text(L("mobile-edit-reload")) }
        })
    if (leaving) AlertDialog(onDismissRequest = { leaving = false }, title = { Text(L("mobile-edit-discard-title")) },
        confirmButton = { TextButton(onClick = { leaving = false; dirty = false; Nav.back() }) { Text(L("mobile-edit-discard"), color = y.err) } },
        dismissButton = { TextButton(onClick = { leaving = false }) { Text(L("mobile-edit-keep")) } })
}

/** the code's colors as spans (ycc_highlight's lines, their offsets made absolute) */
private fun color(y: YColors, lang: String?, code: String): Colored {
    val j: J = Client.highlightOff(lang, code)
    val kinds = j["kinds"].arr.map { it.s }
    val spans = ArrayList<AnnotatedString.Range<SpanStyle>>()
    var start = 0
    for (l in j["lines"].arr) {
        val k = l["k"].arr.map { it.int }
        var i = 0
        while (i + 2 < k.size) {
            val a = start + k[i]
            val b = start + k[i + 1]
            val kind = k[i + 2]
            if (a >= 0 && b > a && b <= code.length && kind < kinds.size) spans.add(AnnotatedString.Range(SpanStyle(color = tokenColor(y, kinds[kind])), a, b))
            i += 3
        }
        val nl = code.indexOf('\n', start)
        if (nl < 0) break
        start = nl + 1
    }
    return Colored(code, spans)
}
