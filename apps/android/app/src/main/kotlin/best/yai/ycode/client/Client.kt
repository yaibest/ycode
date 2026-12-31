// The app's side of include/ycode_client.h (plan 17; docs/mobile.md "Android"). Everything about the host, the
// protocol and what the core says is the C library's; this only keeps the documents of the views the screens show, one
// observable box per key, so a streamed token recomposes the one item it is in and nothing else.
package best.yai.ycode.client

import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import android.util.Log
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import best.yai.ycode.BuildConfig
import best.yai.yremote.screen.RemoteGrant
import java.io.File
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.util.concurrent.Executors
import org.json.JSONObject

/** One view's document (client/views.h): its JSON as it last came, and its version. */
@Stable
class Doc {
    var root by mutableStateOf(J.NULL)
    var ver by mutableLongStateOf(0L)
    val present: Boolean get() = ver > 0
}

object Client {
    private val main = Handler(Looper.getMainLooper())
    private var opened = false
    private val docs = HashMap<String, Doc>()
    private val refs = HashMap<String, Int>()
    private var draining = false
    private var lastDrain = 0L
    private var drainDue = false
    private val net = Executors.newSingleThreadExecutor()
    lateinit var app: Context
        private set
    /** the library's folder (env/<id>/ in it goes with that computer); how the computers list this phone */
    lateinit var dir: File
        private set
    var name = ""
        private set
    /** debug: settings written on the computer once its settings came (tests: the translation's agent a mock) */
    private var pendingSettings: JSONObject? = null
    private var envDrop = false

    /** Opens the library: its data in the app's no-backup folder, connected to the computer last used. */
    fun start(context: Context, debugArgs: Map<String, String> = emptyMap()) {
        if (opened) return
        app = context.applicationContext
        Secrets.init(app)
        Drafts.init(app)
        dir = File(app.noBackupFilesDir, "ycode").apply { mkdirs() }
        if (BuildConfig.DEBUG && debugArgs["YCODE_VCACHE_WIPE"] != null) File(dir, "viewcache").deleteRecursively()
        name = deviceName()
        val build = BuildConfig.VERSION_NAME
        opened = Native.open(dir.absolutePath.toByteArray(), name.toByteArray(), build.toByteArray())
        if (BuildConfig.DEBUG) {
            envDrop = debugArgs["YCODE_ENV_DROP"] != null
            if (envDrop) use("envs")
            debugArgs["YCODE_SETTINGS"]?.let { s -> runCatching { JSONObject(s) }.getOrNull()?.let { pendingSettings = it; use("settings") } }
            debugArgs["YCODE_DIRECT"]?.split(":")?.let { p ->
                if (p.size == 3) p[1].toIntOrNull()?.let { port -> cmd("op" to "env_add_direct", "host" to p[0], "port" to port, "key" to p[2]) }
            }
        }
    }

    /** how the computer lists this phone: the name the person gave it, else its model */
    private fun deviceName(): String {
        val given = runCatching { Settings.Global.getString(app.contentResolver, Settings.Global.DEVICE_NAME) }.getOrNull()
        return given?.takeIf { it.isNotBlank() } ?: Build.MODEL ?: "Android"
    }

    /** The box of a key; it fills once a screen showing it uses it (Uses(key)). */
    fun doc(key: String): Doc = docs.getOrPut(key) { Doc() }

    fun use(key: String) {
        if (dump) Log.d("ycode", "ycc use $key")
        val n = (refs[key] ?: 0) + 1
        refs[key] = n
        if (n == 1 && opened) Native.use(key.toByteArray())
        load(key)
    }

    fun drop(key: String) {
        val n = refs[key] ?: return
        if (n <= 1) { refs.remove(key); if (opened) Native.drop(key.toByteArray()) } else refs[key] = n - 1
    }

    /** A command (client/cmds.h): cmd("op" to "prompt", "thread" to 12, "text" to "…"). */
    fun cmd(vararg fields: Pair<String, Any?>) = cmd(mapOf(*fields))
    fun cmd(op: Map<String, Any?>) {
        if (!opened) return
        Native.cmd(toJson(op).toString().toByteArray())
    }

    /** The grant the "desk" view says is ready (client/desk.h), once: a secret, handed to the engine and not kept. */
    fun deskTake(seq: Int): RemoteGrant? {
        val j = (if (opened) Native.deskTake(seq) else null)?.let { b -> runCatching { JSONObject(String(b, Charsets.UTF_8)) }.getOrNull() } ?: return null
        fun of(k: String) = if (j.isNull(k)) null else j.getString(k)
        return of("give")?.let { RemoteGrant(it.toByteArray(), of("platform")?.toByteArray(), of("host")) }
    }

    /** A "ycode://pair/..." or "ycode://platform/..." link (scanned, pasted, opened). A pairing link on a platform this
     *  phone lacks names where its config is (?a=<host>, the computer adds it): fetched first and handed along; the
     *  library takes it only when its id is the link's, so a wrong address cannot pass another platform off. */
    fun openLink(link: String) {
        if (link.startsWith("ycode://platform/")) { cmd("op" to "platform_add", "config" to link); return }
        if (!link.startsWith("ycode://pair/")) return
        val platform = link.removePrefix("ycode://pair/").substringBefore('/')
        val known = doc("envs").root["platforms"].arr.any { it["id"].s == platform }
        val addr = runCatching { URI(link).rawQuery }.getOrNull()?.split('&')
            ?.firstOrNull { it.startsWith("a=") }?.removePrefix("a=")
        if (known || addr.isNullOrEmpty() || addr.length >= 256 || !addr.all { it.isLetterOrDigit() || it in ".-:" }) {
            cmd("op" to "pair", "link" to link); return
        }
        net.execute {
            // (at most 256 KB taken; anything else: paired without it, the library then says to import the platform)
            val config = runCatching {
                val c = URL("https://$addr/.well-known/ycode-platform.json").openConnection() as HttpURLConnection
                c.connectTimeout = 20_000; c.readTimeout = 20_000; c.useCaches = false
                try {
                    if (c.responseCode != 200) null else c.inputStream.use { s ->
                        val buf = s.readNBytesCompat(256 shl 10)
                        if (buf.size >= 256 shl 10) null else String(buf, Charsets.UTF_8)
                    }
                } finally { c.disconnect() }
            }.getOrNull()
            main.post { cmd(buildMap { put("op", "pair"); put("link", link); if (config != null) put("config", config) }) }
        }
    }

    fun attach(thread: Long, project: Long, seq: Int, kind: Int, name: String?, data: ByteArray): Boolean =
        opened && Native.attach(thread, project, seq, kind, name?.toByteArray(), data)

    // ---- a code block's colors (src/syntax, the window's): kept for the last ones asked ----
    private val colored = object : LinkedHashMap<String, J>(64, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, J>?) = size > 64   // (at most 64 kept)
    }
    fun highlight(lang: String?, code: String): J {
        val key = (lang ?: "") + "\u0000" + code
        colored[key]?.let { return it }
        val j = highlightOff(lang, code)
        colored[key] = j
        return j
    }
    /** the same off the main thread (ycc_highlight touches no state of the library): the editor's */
    fun highlightOff(lang: String?, code: String): J =
        Native.highlight(lang?.toByteArray(), code.toByteArray())?.let { J.parse(it) } ?: J.NULL

    /** a view's bytes beside its document (image:'s pixels), copied */
    fun bytes(key: String): ByteArray? = if (opened) Native.bytes(key.toByteArray()) else null

    // ---- terminals (client/term.h): the bytes are read, not kept here ----
    /** at: the root a new shell starts in instead of root (a project group's member), 0 root itself */
    fun termOpen(root: Long, idx: Int, at: Long, cols: Int, rows: Int) = opened && Native.termOpen(root, idx, at, cols, rows)
    fun termInput(root: Long, idx: Int, bytes: ByteArray) { if (opened && bytes.isNotEmpty()) Native.termInput(root, idx, bytes) }
    fun termResize(root: Long, idx: Int, cols: Int, rows: Int) { if (opened) Native.termResize(root, idx, cols, rows) }
    fun termClose(root: Long, idx: Int) { if (opened) Native.termClose(root, idx) }
    /** what has come since the last read (at most 64 KB a call); ended: the shell has */
    fun termRead(root: Long, idx: Int): Triple<ByteArray, Boolean, Int> {
        if (!opened) return Triple(ByteArray(0), true, -1)
        val info = IntArray(2)
        val b = Native.termRead(root, idx, info) ?: ByteArray(0)
        return Triple(b, info[0] != 0, info[1])
    }

    fun stats(): J = Native.stats()?.let { J.parse(it) } ?: J.NULL

    /** the library's thread woke us */
    internal fun wake() { main.post { drain() } }

    /** Every changed key's document fetched, on the main thread -- at most every 80 ms (a streamed answer's 30 batches
     *  a second redraw ~12 times; nothing is lost: the library keeps the keys marked until they are fetched). */
    fun drain() {
        if (!opened || draining) return
        val since = SystemClock.uptimeMillis() - lastDrain
        if (since < 80) {
            if (!drainDue) { drainDue = true; main.postDelayed({ drainDue = false; drain() }, 80 - since) }
            return
        }
        lastDrain = SystemClock.uptimeMillis()
        draining = true
        try {
            while (true) {
                val k = Native.nextChange() ?: break
                load(String(k, Charsets.UTF_8))
            }
        } finally { draining = false }
    }

    private val dump get() = BuildConfig.DEBUG && Debug.args["YCODE_DUMP"] != null

    private fun load(key: String) {
        if (!opened || refs[key] == null) return
        val ver = LongArray(1)
        val bytes = Native.view(key.toByteArray(), ver) ?: return
        val d = doc(key)
        if (ver[0] == d.ver) return
        if (dump) Log.d("ycode", "ycc view $key v${ver[0]}: ${String(bytes, 0, minOf(bytes.size, 600))}")
        d.root = J.parse(bytes)
        d.ver = ver[0]
        if (BuildConfig.DEBUG) debugLoaded(key, d)
    }

    private fun debugLoaded(key: String, d: Doc) {
        val ps = pendingSettings
        if (ps != null && key == "settings" && !d.root["cached"].bool && !d.root["settings"].isNull) {
            ps.keys().forEach { k -> cmd("op" to "setting_set", "key" to k, "value" to J(ps.opt(k))) }
            pendingSettings = null
        }
        if (envDrop && key == "envs" && d.root["envs"].arr.isNotEmpty()) {   // (YCODE_ENV_DROP: once the catalog has come)
            envDrop = false
            d.root["envs"].arr.filter { it["kind"].s == "direct" }.forEach { cmd("op" to "env_remove", "id" to it["id"].s) }
            d.root["envs"].arr.firstOrNull { it["kind"].s != "direct" }?.let { cmd("op" to "env_connect", "id" to it["id"].s) }
        }
    }
}

/** (debug builds) the launch's test arguments: instrumentation arguments or the intent's extras, by YCODE_* name */
object Debug { var args: Map<String, String> = emptyMap() }

private fun java.io.InputStream.readNBytesCompat(max: Int): ByteArray {
    val out = java.io.ByteArrayOutputStream()
    val buf = ByteArray(8192)
    while (out.size() < max) {
        val n = read(buf, 0, minOf(buf.size, max - out.size()))
        if (n < 0) break
        out.write(buf, 0, n)
    }
    return out.toByteArray()
}

/** The keys' documents stay current while the composable is shown; keys that change (a thread's agent known later)
 *  are used before the old ones are let go of, so a key kept across the change is never dropped. */
@Composable
fun Uses(vararg keys: String) {
    val list = keys.toList()
    val held = remember { HeldKeys() }
    DisposableEffect(list) { held.set(list); onDispose { } }
    DisposableEffect(Unit) { onDispose { held.set(emptyList()) } }
}

private class HeldKeys {
    private var keys: List<String> = emptyList()
    fun set(now: List<String>) {
        now.filter { it !in keys }.forEach { Client.use(it) }
        keys.filter { it !in now }.forEach { Client.drop(it) }
        keys = now
    }
}
