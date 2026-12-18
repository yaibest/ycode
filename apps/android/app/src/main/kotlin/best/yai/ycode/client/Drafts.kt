// What is written in a composer and not sent yet, kept per computer and thread (a new thread's per project): back when
// the page comes back, after the app was put away or ended by the system. The client's own state (R5: unsaved
// backups belong to the client), in the app's preferences. Bounded as the window's (session.c thread_drafts): at most
// MAX of them and BYTES in all, the least recently written out first.
package best.yai.ycode.client

import android.content.Context
import android.content.SharedPreferences
import org.json.JSONObject

object Drafts {
    const val MAX = 64             // drafts kept (THREAD_DRAFTS_MAX)
    const val BYTES = 128 shl 10   // their text in all (THREAD_DRAFTS_BYTES)
    private const val KEY = "drafts.v1"
    private class Entry(val text: String, val at: Double)
    private lateinit var prefs: SharedPreferences
    private val all = HashMap<String, Entry>()

    fun init(c: Context) {
        prefs = c.getSharedPreferences("ycode", Context.MODE_PRIVATE)
        runCatching {
            val o = JSONObject(prefs.getString(KEY, "{}")!!)
            o.keys().forEach { k -> o.optJSONObject(k)?.let { all[k] = Entry(it.optString("text"), it.optDouble("at")) } }
        }
    }

    /** the key of a thread's composer ("<computer>:t<thread>") or a new thread's in a project ("<computer>:p<project>") */
    fun key(thread: Long, project: Long): String {
        val env = Client.doc("envs").root["current"].s
        return if (thread != 0L) "$env:t$thread" else "$env:p$project"
    }

    fun text(k: String): String = all[k]?.text ?: ""

    /** written (empty: gone); the oldest go past the bounds */
    fun set(k: String, text: String) {
        if (text.isEmpty()) { if (all.remove(k) == null) return }
        else all[k] = Entry(text.take(32 shl 10), System.currentTimeMillis() / 1000.0)
        while (all.size > MAX || all.values.sumOf { it.text.toByteArray().size } > BYTES) {
            val old = all.minByOrNull { it.value.at }?.key ?: break
            all.remove(old)
        }
        val o = JSONObject()
        all.forEach { (key, e) -> o.put(key, JSONObject().put("text", e.text).put("at", e.at)) }
        prefs.edit().putString(KEY, o.toString()).apply()
    }

    val count: Int get() = all.size   // (tests)
}
