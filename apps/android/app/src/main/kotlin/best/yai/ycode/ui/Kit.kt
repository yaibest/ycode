// The small pieces every screen uses: placeholders while data comes (never a blank page, never a spinner for a page),
// the running sweep, an agent's mark, the context ring, colored code lines, and the words the window writes the same
// way (counts with K / M / B, durations, "2 min ago").
package best.yai.ycode.ui

import android.content.ClipData
import android.content.Context
import android.content.Intent
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.Chat
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.CompositingStrategy
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.coreText

// ---- the conversation's room (v4: the text's side margin, the gap between items, the cards' margin) ----
object Space {
    val side = 20.dp
    val item = 16.dp
    val card = 12.dp
}

/** the link to the computer is up: commands go (otherwise the library drops them, ycc-not-connected) */
@Composable
fun linked(): Boolean = Client.doc("app").root["link"]["state"].s == "up"
fun linkedNow(): Boolean = Client.doc("app").root["link"]["state"].s == "up"

fun projectName(id: Long): String = Client.doc("projects").root["projects"].arr.firstOrNull { it["id"].i64 == id }?.get("name")?.s ?: ""
fun agentName(id: String): String = Client.doc("agents").root["agents"].arr.firstOrNull { it["id"].s == id }?.get("name")?.s ?: id

/** a thread's title: the core's id for one with no first message yet ("\u0001core-new-thread") in this language */
fun threadTitle(t: J): String = t["title"].str?.let(::coreText) ?: L("mobile-new-thread")

/** how the link goes (the library's "link" view): straight to the computer, through the relay by UDP or WebSocket, and its
 *  round trip ("直连 · 12 ms"); null before it is known */
fun linkQuality(): String? {
    val q = Client.doc("link").root
    val path = when (q["path"].int) { 1 -> L("mobile-link-direct"); 2 -> L("mobile-link-udp"); 3 -> L("mobile-link-ws"); else -> return null }
    val ms = if (q["rtt_ms"].int >= 0) q["rtt_ms"].int else q["ping_ms"].int
    return if (ms >= 0) "$path · $ms ms" else path
}

/** a token count with its unit (K / M / B), as the window writes them (kit_count_text) */
fun countText(n: Int): String {
    fun f(v: Double, u: String): String {
        val s = if (v < 100) "%.1f".format(v) else "%.0f".format(v)
        return (if (s.endsWith(".0")) s.dropLast(2) else s) + u
    }
    return when {
        n >= 1_000_000_000 -> f(n / 1e9, "B")
        n >= 1_000_000 -> f(n / 1e6, "M")
        n >= 1000 -> f(n / 1e3, "K")
        else -> "$n"
    }
}

/** "45s", "3m 10s", "1h 5m": the window's (kit_duration_text) */
fun durationText(s: Int): String = when {
    s >= 3600 -> "${s / 3600}h ${s % 3600 / 60}m"
    s >= 60 -> "${s / 60}m ${s % 60}s"
    else -> "${maxOf(0, s)}s"
}

/** times as the core gave them (R7): "2 min ago" from Unix seconds */
fun ago(unix: Int): String {
    if (unix <= 0) return ""
    val s = (System.currentTimeMillis() / 1000 - unix).toInt()
    return when {
        s < 60 -> L("mobile-ago-now")
        s < 3600 -> L("mobile-ago-min", "n" to s / 60)
        s < 86400 -> L("mobile-ago-hour", "n" to s / 3600)
        else -> L("mobile-ago-day", "n" to s / 86400)
    }
}

/** a byte count as the system writes file sizes */
fun bytesText(c: Context, n: Long): String = android.text.format.Formatter.formatShortFileSize(c, n)

fun copyText(c: Context, s: String) {
    val cm = c.getSystemService(android.content.ClipboardManager::class.java) ?: return
    cm.setPrimaryClip(ClipData.newPlainText("YCode", s))
}

fun shareText(c: Context, s: String) {
    val i = Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, s)
    c.startActivity(Intent.createChooser(i, null).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
}

// ---- placeholders ----

/** placeholder lines filling a height (the item's estimate): grey bars of uneven lengths; a user's message as a bubble */
@Composable
fun SkeletonLines(height: Dp, bubble: Boolean = false, modifier: Modifier = Modifier) {
    val y = Y.c
    if (bubble) {
        Row(modifier.fillMaxWidth().height(height)) {
            Spacer(Modifier.weight(1f).widthIn(min = 80.dp))
            Box(Modifier.weight(3f).height(maxOf(40.dp, height - 4.dp)).clip(RoundedCornerShape(20.dp)).background(y.fill))
        }
    } else {
        val n = maxOf(1, (height.value / 25).toInt()).coerceAtMost(40)
        Column(modifier.fillMaxWidth().height(height).graphicsLayer { alpha = 0.7f }, verticalArrangement = Arrangement.spacedBy(9.dp)) {
            repeat(n) { i ->
                Box(Modifier.then(if (i == n - 1 && n > 1) Modifier.fillMaxWidth(0.45f) else Modifier.fillMaxWidth())
                    .height(14.dp).clip(RoundedCornerShape(4.dp)).background(y.fill))
            }
        }
    }
}

/** a page with nothing in it: its icon, title and a line under */
@Composable
fun EmptyState(title: String, desc: String? = null, icon: ImageVector = Icons.AutoMirrored.Outlined.Chat, modifier: Modifier = Modifier) {
    val y = Y.c
    Column(modifier.fillMaxSize().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
        Icon(icon, null, tint = y.faint, modifier = Modifier.size(40.dp))
        Spacer(Modifier.height(12.dp))
        Text(title, style = MaterialTheme.typography.titleMedium, color = y.ink, textAlign = TextAlign.Center)
        if (!desc.isNullOrEmpty()) {
            Spacer(Modifier.height(6.dp))
            Text(desc, style = MaterialTheme.typography.bodyMedium, color = y.dim, textAlign = TextAlign.Center)
        }
    }
}

// ---- the running sweep ----

/** the running sweep (the window's tool rows and "Thinking…"): a lighter band passing over the content, every 1.6 s */
@Composable
fun Modifier.shimmer(on: Boolean): Modifier {
    if (!on) return this
    val ink = Y.c.ink
    val t = rememberInfiniteTransition(label = "sweep")
    val x by t.animateFloat(0f, 1f, infiniteRepeatable(tween(1600, easing = LinearEasing), RepeatMode.Restart), label = "x")
    return this.graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }.drawWithContent {
        drawContent()
        val w = maxOf(40f, size.width * 0.35f)
        val left = (x * 1.35f - 0.35f) * size.width
        drawRect(Brush.horizontalGradient(listOf(Color.Transparent, ink.copy(alpha = 0.85f), Color.Transparent), startX = left, endX = left + w),
            blendMode = BlendMode.SrcAtop)
    }
}

// ---- an agent's mark ----

/** a rounded square in its maker's color with its first letters */
@Composable
fun AgentMark(agent: String, size: Dp = 22.dp) {
    val a = Client.doc("agents").root["agents"].arr.firstOrNull { it["id"].s == agent }
    val brand = a?.get("brand")?.s ?: agent
    val name = a?.get("name")?.s ?: agent
    val color = when {
        "claude" in brand -> Color(0xFFD97857)
        "codex" in brand || "openai" in brand -> Color(0xFF10A37F)
        "gemini" in brand || "antigravity" in brand -> Color(0xFF4285F5)
        else -> Color(0xFF8E8E93)
    }
    val w = name.split(" ").filter { it.isNotEmpty() }
    val initials = if (w.size > 1) "${w[0].take(1)}${w[1].take(1)}" else name.take(2)
    Box(Modifier.size(size).clip(RoundedCornerShape(size * 0.28f)).background(color).clearAndSetSemantics {}, contentAlignment = Alignment.Center) {
        Text(initials, color = Color.White, fontSize = (size.value * 0.42f).sp, fontWeight = FontWeight.Black, maxLines = 1)
    }
}

/** how full the context is: a ring, orange past 80 %, red past 95 % */
@Composable
fun ContextRing(used: Int, size: Int) {
    val y = Y.c
    val f = if (size > 0) minOf(1f, used.toFloat() / size) else 0f
    val c = if (f > 0.95f) y.err else if (f > 0.8f) y.wait else y.dim
    Canvas(Modifier.size(18.dp)) {
        val st = Stroke(2.5.dp.toPx(), cap = StrokeCap.Round)
        drawArc(y.fill, 0f, 360f, false, style = st)
        drawArc(c, -90f, 360f * f, false, style = st)
    }
}

// ---- colored code ----

/** a line with its colors: k is [start, end, kind, ...] in UTF-16 units (client/views.c), as Kotlin's strings count */
fun coloredLine(y: YColors, l: J, kinds: List<String>): AnnotatedString {
    val s = l["t"].s
    return buildAnnotatedString {
        append(s)
        val k = l["k"].arr.map { it.int }
        var i = 0
        while (i + 2 < k.size) {
            val a = k[i]; val b = k[i + 1]; val kind = k[i + 2]
            if (a >= 0 && b > a && b <= s.length && kind < kinds.size) addStyle(SpanStyle(color = tokenColor(y, kinds[kind])), a, b)
            i += 3
        }
    }
}

/** a small monospace label in capitals, as the site's */
@Composable
fun Tag(text: String, modifier: Modifier = Modifier) {
    Text(text.uppercase(), style = TagStyle, color = Y.c.dim, modifier = modifier)
}

/** a dot of a color */
@Composable
fun Dot(color: Color, size: Dp = 8.dp) {
    Canvas(Modifier.size(size)) { drawCircle(color, radius = this.size.minDimension / 2, center = Offset(this.size.width / 2, this.size.height / 2)) }
}
