// An answer as Markdown (mikepenz/multiplatform-markdown-renderer): while it streams, only the growing end is parsed
// again (its streaming state, fed what was added); once done, the whole text. Code blocks colored by YCode's own lexers
// (ycc_highlight, src/syntax), as the window and the file preview color them.
package best.yai.ycode.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.ContentCopy
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.L
import com.mikepenz.markdown.compose.components.markdownComponents
import com.mikepenz.markdown.compose.elements.MarkdownCodeBlock
import com.mikepenz.markdown.compose.elements.MarkdownCodeFence
import com.mikepenz.markdown.m3.Markdown
import com.mikepenz.markdown.m3.markdownColor
import com.mikepenz.markdown.m3.markdownTypography
import com.mikepenz.markdown.model.rememberStreamingMarkdownState

@Composable
fun StreamedText(text: String, done: Boolean) {
    val y = Y.c
    val body = MaterialTheme.typography.bodyLarge.copy(lineHeight = 24.sp, color = y.ink)
    val colors = markdownColor(text = y.ink, codeBackground = y.code, inlineCodeBackground = y.fill, dividerColor = y.line, tableBackground = y.card)
    val typo = markdownTypography(
        h1 = MaterialTheme.typography.titleLarge.copy(fontWeight = FontWeight.Bold),
        h2 = MaterialTheme.typography.titleMedium.copy(fontWeight = FontWeight.Bold),
        h3 = MaterialTheme.typography.titleSmall.copy(fontWeight = FontWeight.Bold),
        h4 = MaterialTheme.typography.titleSmall.copy(fontWeight = FontWeight.Bold),
        h5 = MaterialTheme.typography.titleSmall, h6 = MaterialTheme.typography.titleSmall,
        text = body, paragraph = body, ordered = body, bullet = body, list = body, quote = body.copy(color = y.dim),
        code = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
        inlineCode = body.copy(fontFamily = FontFamily.Monospace, fontSize = 14.sp),
    )
    val components = markdownComponents(
        codeFence = { m -> MarkdownCodeFence(m.content, m.node, m.typography.code) { code, lang, _ -> CodeBlockView(lang, code) } },
        codeBlock = { m -> MarkdownCodeBlock(m.content, m.node, m.typography.code) { code, lang, _ -> CodeBlockView(lang, code) } },
    )
    SelectionContainer {
        if (done) Markdown(text, colors = colors, typography = typo, components = components)
        else {
            // (fed what was added; a text that does not go on from what was fed -- an item replaced -- starts a new state)
            var gen by remember { mutableIntStateOf(0) }
            val fed = remember { StringBuilder() }
            key(gen) {
                val state = rememberStreamingMarkdownState()
                LaunchedEffect(text) {
                    if (!text.startsWith(fed)) { fed.setLength(0); gen++; return@LaunchedEffect }
                    if (text.length > fed.length) { val add = text.substring(fed.length); fed.append(add); state.append(add) }
                }
                Markdown(state, colors = colors, typography = typo, components = components)
            }
        }
    }
}

/** a code block: its language and a copy button over the lines, colored by YCode's lexers; long lines scroll sideways */
@Composable
fun CodeBlockView(language: String?, code: String) {
    val y = Y.c
    val ctx = LocalContext.current
    val j = remember(language, code) { Client.highlight(language, code) }
    val kinds = j["kinds"].arr.map { it.s }
    Column(Modifier.fillMaxWidth().padding(vertical = 4.dp).clip(RoundedCornerShape(10.dp)).background(y.code).padding(start = 10.dp, bottom = 10.dp)) {
        Row(verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) {
            Tag(j["language"].str ?: language ?: "")
            Spacer(Modifier.weight(1f))
            IconButton(onClick = { copyText(ctx, code) }) { Icon(Icons.Outlined.ContentCopy, L("mobile-copy"), tint = y.dim, modifier = Modifier.size(16.dp)) }
        }
        Column(Modifier.horizontalScroll(rememberScrollState()).padding(end = 10.dp)) {
            for (l in j["lines"].arr) Text(coloredLine(y, l, kinds), fontFamily = FontFamily.Monospace, fontSize = 12.sp, lineHeight = 17.sp, softWrap = false)
        }
    }
}
