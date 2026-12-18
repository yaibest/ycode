// The plans' usage, read only (docs/usage.md "额度"; the window's Settings > Agent > Usage, its quota part): each account
// the computer knows -- the CLIs' own logins first, then the providers' keys -- its plan's windows (how much is used,
// when it resets), its balance, when it ends, or why it cannot say. The core asks (RK_QUOTA); the phone shows the
// answers (quota:<profile>) and can ask again (the bar's refresh, or pulling the list down).
package best.yai.ycode.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.Refresh
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import best.yai.ycode.client.Uses
import java.text.DateFormat
import java.util.Date
import kotlinx.coroutines.delay

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun QuotaScreen() {
    val y = Y.c
    val agents = Client.doc("agents").root["agents"].arr.filter { !it["disabled"].bool }
    // the CLIs' own accounts first, then the providers (a CLI not installed has nothing to say)
    val shown = agents.filter { it["url"].isNull && it["available"].bool } + agents.filter { !it["url"].isNull }
    val answers = shown.map { it to Client.doc("quota:" + it["id"].s) }
    val told = answers.filter { (_, d) -> val q = d.root["quota"]; !q.isNull && q["source"].s != "none" && !q["waiting"].bool }
    val waiting = answers.filter { it.second.root["quota"]["waiting"].bool }
    val known = answers.all { it.second.present }
    var refreshing by remember { mutableStateOf(false) }
    LaunchedEffect(refreshing) { if (refreshing) { delay(1200); refreshing = false } }
    fun refresh() { Client.cmd("op" to "quota_refresh"); refreshing = true }
    Uses("agents", *shown.map { "quota:" + it["id"].s }.toTypedArray())
    Scaffold(topBar = {
        PageBar(L("mobile-quota")) { IconButton(onClick = ::refresh, enabled = linked()) { Icon(Icons.Outlined.Refresh, L("usage-quota-refresh")) } }
    }, containerColor = y.bg) { pad ->
        PullToRefreshBox(refreshing, ::refresh, Modifier.padding(pad).fillMaxSize()) {
            LazyColumn(Modifier.fillMaxSize()) {
                item("about") { Text(L("usage-quota-about"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp)) }
                for ((a, d) in told) item("q" + a["id"].s) { QuotaSection(a, d.root["quota"]) }
                if (waiting.isNotEmpty()) {
                    item("hw") { SettingsHead(L("usage-group-waiting")) }
                    for ((a, _) in waiting) item("w" + a["id"].s) {
                        Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp)) {
                            Text(a["name"].s, modifier = Modifier.weight(1f))
                            Text(L("usage-waiting"), style = MaterialTheme.typography.bodySmall, color = y.dim)
                        }
                    }
                    item("wn") { Text(L("usage-waiting-note"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(horizontal = 16.dp)) }
                }
                if (told.isEmpty() && waiting.isEmpty()) item("none") {
                    if (known || shown.isEmpty()) Text(L("usage-no-agents"), style = MaterialTheme.typography.bodySmall, color = y.dim, modifier = Modifier.padding(16.dp))
                    else Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(16.dp)) { repeat(3) { SkeletonLines(18.dp) } }
                }
                item("end") { Spacer(Modifier.height(32.dp)) }
            }
        }
    }
}

/** one account: "Claude Code · Max", its windows with a bar, its balance, when it ends, why it has nothing */
@Composable
private fun QuotaSection(agent: J, q: J) {
    val y = Y.c
    Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(top = 12.dp)) {
            AgentMark(agent["id"].s, 18.dp)
            Spacer(Modifier.width(8.dp))
            Text(agent["name"].s + (q["plan"].str?.let { " · $it" } ?: ""), style = MaterialTheme.typography.titleSmall, color = y.accent)
        }
        for (w in q["windows"].arr.take(8)) WindowRow(w)
        for (b in q["balance"].arr) Row {
            Text(when (b["kind"].s) { "voucher" -> L("usage-balance-voucher"); "wallet" -> L("usage-balance-wallet"); "quota" -> L("usage-balance-quota"); else -> L("usage-balance") }, modifier = Modifier.weight(1f))
            Text(amount(b["amount"].num, b["currency"].s.ifEmpty { "usd" }))
        }
        if (q["expires"].int > 0) Row {
            Text(L("usage-expires"), modifier = Modifier.weight(1f))
            Text(DateFormat.getDateInstance(DateFormat.SHORT).format(Date(q["expires"].i64 * 1000)), style = MaterialTheme.typography.bodySmall, color = y.dim)
        }
        if (q["windows"].arr.isEmpty() && q["balance"].arr.isEmpty() && q["error"].isNull) {
            if (q["asking"].bool) SkeletonLines(18.dp) else Text(L("usage-quota-empty"), style = MaterialTheme.typography.bodySmall, color = y.dim)
        }
        if (!q["error"].isNull) Text(errorLine(q["error"], q["at"].i64), style = MaterialTheme.typography.bodySmall, color = y.wait)
        if (q["source"].s == "session" && q["windows"].arr.isNotEmpty()) Text(L("usage-about"), style = MaterialTheme.typography.bodySmall, color = y.dim)
        HorizontalDivider(color = y.line, modifier = Modifier.padding(top = 6.dp))
    }
}

private fun errorLine(e: J, at: Long): String {
    val text = e["text"].s
    return when (e["kind"].s) {
        "auth" -> L("usage-quota-auth", "text" to text)
        "unsupported" -> L("usage-quota-unsupported")
        "need_cred" -> L("usage-quota-need-cred", "text" to text)
        "shape" -> L("usage-quota-shape", "text" to text)
        else -> if (at > 0) L("usage-quota-stale", "at" to DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(Date(at * 1000)), "text" to text)
                else L("usage-quota-failed", "text" to text)
    }
}

/** a plan's window: its name, when it resets, a bar and how much is used (the window's window_row) */
@Composable
private fun WindowRow(w: J) {
    val y = Y.c
    val pct = if (w["used_pct"].isNull) -1.0 else w["used_pct"].num
    val used = if (w["used"].isNull) -1.0 else w["used"].num
    val limit = if (w["limit"].isNull) -1.0 else w["limit"].num
    val unit = w["unit"].s
    val right = when {
        used >= 0 && limit > 0 && unit.isNotEmpty() && unit != "percent" -> amount(used, unit) + " / " + amount(limit, unit)
        pct >= 0 -> "%.0f%%".format(pct)
        used >= 0 -> amount(used, unit)
        else -> ""
    }
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row {
            Text(windowName(w["name"].s), modifier = Modifier.weight(1f))
            Text(right, color = if (pct >= 80) y.wait else y.ink)
        }
        if (pct >= 0) LinearProgressIndicator(progress = { minOf(1f, (pct / 100).toFloat()) }, modifier = Modifier.fillMaxWidth(),
            color = if (pct >= 95) y.err else if (pct >= 80) y.wait else y.accent)
        resets(w["resets"].i64)?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = y.dim) }
    }
}

/** "Resets in 2 h 13 min (14:30)"; past or unknown: none */
private fun resets(at: Long): String? {
    val left = (at - System.currentTimeMillis() / 1000).toInt()
    if (at <= 0 || left <= 0) return null
    val date = Date(at * 1000)
    val clock = if (left < 86400) DateFormat.getTimeInstance(DateFormat.SHORT).format(date) else DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(date)
    return when {
        left >= 86400 -> L("usage-resets-days", "d" to left / 86400, "h" to left % 86400 / 3600, "at" to clock)
        left >= 3600 -> L("usage-resets-hours", "h" to left / 3600, "m" to left % 3600 / 60, "at" to clock)
        else -> L("usage-resets-minutes", "m" to maxOf(1, left / 60), "at" to clock)
    }
}

/** a window's name as the window words it (ui_quota_window_name): "5h", "week" ..., "week opus" scoped */
private fun windowName(name: String): String {
    val parts = name.split(" ", limit = 2)
    if (parts.size == 2 && parts[0] in listOf("5h", "week", "day", "month")) return windowName(parts[0]) + " · " + parts[1]
    return when (name) {
        "5h" -> L("usage-window-5h"); "week" -> L("usage-window-week"); "day" -> L("usage-window-day"); "month" -> L("usage-window-month")
        "mcp" -> L("usage-window-mcp"); "quota", "limit", "used", "plan" -> L("usage-window-quota")
        else -> L("usage-window-other", "name" to name)
    }
}

/** an amount in its unit: money with its sign, tokens as K / M / B, else the number and the unit */
private fun amount(v: Double, unit: String): String = when (unit.lowercase()) {
    "usd", "$" -> "$%.2f".format(v)
    "cny", "rmb", "¥" -> "¥%.2f".format(v)
    "tokens", "token" -> countText(v.toInt())
    else -> (if (v == Math.rint(v)) v.toLong().toString() else "%.2f".format(v)) + if (unit.isEmpty()) "" else " $unit"
}
