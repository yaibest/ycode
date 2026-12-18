// Translation (the window's: docs/design/agent/translation.md, translation-send.md). A reply: a "Translate" in its
// actions -- translated by the computer's text task, streamed under it, stopped, shown or hidden, tried again when it
// failed; kept by the core, so the window shows the same. A message of yours translated before it went (the computer's
// switch, translation.send): a line under it says so and opens what the agent got; when it failed, the message has not
// gone: try again, or send it as written. Translating a selection is the system's own (its text menu's Translate).
package best.yai.ycode.ui

import androidx.compose.animation.animateContentSize
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.ChevronRight
import androidx.compose.material.icons.outlined.ContentCopy
import androidx.compose.material.icons.outlined.StopCircle
import androidx.compose.material.icons.outlined.Translate
import androidx.compose.material.icons.filled.Translate
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Strings
import best.yai.ycode.client.Uses
import best.yai.ycode.client.coreText
import java.util.Locale

/** the language replies go into: the computer's setting (translation.language), else the phone's own */
fun replyLang(): String {
    val set = Client.doc("settings").root["settings"]["translation.language"].s
    if (set.isNotEmpty()) return set
    val p = Locale.getDefault().language
    return when (p) { "zh" -> "zh-CN"; "ja" -> "ja"; "ko" -> "ko"; else -> "en" }
}

/** a language's name in the phone's language ("zh-CN" -> "中文（中国）"; "" English, the send setting's default) */
fun langName(tag: String): String {
    val l = Locale.forLanguageTag(if (tag.isEmpty()) "en" else tag)
    return l.getDisplayName(Locale.forLanguageTag(Strings.tag)).ifEmpty { tag }
}

private fun trKey(thread: Long, seq: Int) = "tr:$thread:$seq:${replyLang()}"

/** the reply's "Translate": not asked -> translated and shown; running -> stopped; done -> shown or hidden; failed -> again */
@Composable
fun TranslateButton(thread: Long, seq: Int, conv: ConvState) {
    val y = Y.c
    val key = trKey(thread, seq)
    val state = Client.doc(key).root["tr"]["state"].s
    val open = conv.tr[seq] == true
    Uses(key, "settings")
    val label = when (state) {
        "waiting", "running" -> L("chat-translate-stop")
        "done" -> L(if (open) "chat-translate-hide" else "chat-translate-show")
        "error" -> L("chat-translate-retry")
        else -> L("chat-translate")
    }
    IconButton(onClick = {
        when (state) {
            "waiting", "running" -> Client.cmd("op" to "translate", "thread" to thread, "seq" to seq, "lang" to replyLang(), "stop" to true)
            "done" -> conv.toggleTr(seq)
            else -> { Client.cmd("op" to "translate", "thread" to thread, "seq" to seq, "lang" to replyLang()); conv.tr[seq] = true }
        }
    }, modifier = Modifier.testTag("translate")) {
        Icon(when { state == "waiting" || state == "running" -> Icons.Outlined.StopCircle; open && state == "done" -> Icons.Filled.Translate; else -> Icons.Outlined.Translate },
            label, tint = y.dim, modifier = Modifier.size(18.dp))
    }
}

/** the translation under a reply: its head (language, model), the text streamed as it comes (placeholders before its
 *  first piece), a note when only the start was translated, the failure with a retry */
@Composable
fun TranslationView(thread: Long, seq: Int) {
    val y = Y.c
    val ctx = LocalContext.current
    val key = trKey(thread, seq)
    val tr = Client.doc(key).root["tr"]
    val state = tr["state"].s
    Uses(key, "settings")
    Row(Modifier.height(IntrinsicSize.Min).animateContentSize()) {
        Box(Modifier.width(2.dp).fillMaxHeight().background(y.line))
        Spacer(Modifier.width(10.dp))
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(L("chat-translation-head", "lang" to langName(replyLang())), style = MaterialTheme.typography.labelMedium, color = y.dim,
                    modifier = Modifier.shimmer(state == "waiting" || state == "running"))
                tr["model"].str?.takeIf { it.isNotEmpty() }?.let { Text(" · $it", style = MaterialTheme.typography.labelMedium, color = y.faint) }
                Spacer(Modifier.weight(1f))
                if (state == "done") IconButton(onClick = { copyText(ctx, tr["text"].s) }, modifier = Modifier.size(32.dp)) {
                    Icon(Icons.Outlined.ContentCopy, L("mobile-copy"), tint = y.dim, modifier = Modifier.size(15.dp))
                }
            }
            when {
                state == "error" -> {
                    Text(coreText(tr["error"].str ?: L("chat-translate-failed")), style = MaterialTheme.typography.bodySmall, color = y.err)
                    TextButton(onClick = { Client.cmd("op" to "translate", "thread" to thread, "seq" to seq, "lang" to replyLang()) }) { Text(L("chat-translate-retry")) }
                }
                tr["text"].s.isEmpty() -> SkeletonLines(50.dp)
                else -> {
                    StreamedText(tr["text"].s, state == "done")
                    if (tr["cut"].bool) Text(L("chat-translate-cut"), style = MaterialTheme.typography.labelSmall, color = y.dim)
                }
            }
        }
    }
}

/** a message of yours translated before it went (its item's detail "send"): translating; sent translated (opens what the
 *  agent got); sent as written; failed (it has not gone: again, or as written) */
@Composable
fun SentTranslation(thread: Long, seq: Int, send: J, conv: ConvState) {
    val y = Y.c
    val state = send["state"].s
    val lang = langName(send["lang"].s)
    val open = conv.tr[-seq] == true || state == "running" || state == "waiting" || state == "failed"   // (-seq: a sent one's)
    Column(Modifier.fillMaxWidth().animateContentSize(), horizontalAlignment = Alignment.End, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        when (state) {
            "waiting", "running" -> Text(L("chat-sent-translating", "lang" to lang), style = MaterialTheme.typography.labelMedium, color = y.dim, modifier = Modifier.shimmer(true))
            "done" -> Row(Modifier.clickable { conv.toggleTr(-seq) }.testTag("sent-translation"), verticalAlignment = Alignment.CenterVertically) {
                Text(L("chat-sent-translated", "lang" to lang), style = MaterialTheme.typography.labelMedium, color = y.dim)
                Icon(Icons.Outlined.ChevronRight, null, tint = y.dim, modifier = Modifier.size(14.dp).rotate(if (open) 90f else 0f))
            }
            "original" -> Text(L("chat-sent-as-written"), style = MaterialTheme.typography.labelMedium, color = y.dim)
            "failed" -> Column(horizontalAlignment = Alignment.End) {
                Text(L("chat-sent-failed"), style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.SemiBold, color = y.err)
                send["error"].str?.takeIf { it.isNotEmpty() }?.let { Text(coreText(it), style = MaterialTheme.typography.labelMedium, color = y.dim, textAlign = TextAlign.End) }
                Row {
                    TextButton(onClick = { Client.cmd("op" to "send_original", "thread" to thread, "seq" to seq) }, modifier = Modifier.testTag("send-original")) { Text(L("chat-sent-original")) }
                    TextButton(onClick = { Client.cmd("op" to "send_retry", "thread" to thread, "seq" to seq) }, modifier = Modifier.testTag("send-retry")) {
                        Text(L("chat-sent-retry"), fontWeight = FontWeight.SemiBold)
                    }
                }
            }
        }
        if (open && (state == "done" || state == "running" || state == "waiting") && send["text"].s.isNotEmpty()) {
            Column(Modifier.fillMaxWidth().border(1.dp, y.line, RoundedCornerShape(14.dp)).padding(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(L("chat-sent-head", "lang" to lang), style = MaterialTheme.typography.labelMedium, color = y.dim)
                SelectionContainer { Text(send["text"].s, style = MaterialTheme.typography.bodyMedium, color = y.ink) }
            }
        }
    }
}
