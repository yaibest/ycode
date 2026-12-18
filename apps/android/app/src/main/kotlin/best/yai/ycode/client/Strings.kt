// The app's text (plan 17; tools/gen-mobile-strings.py): the same Fluent files as the window's, compiled to
// assets/strings.json (the iOS app's too). This puts the variables in and picks a select's variant; an id the language
// lacks falls back to English, one nobody has shows as it is (a program's own words come through so).
package best.yai.ycode.client

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

object Strings {
    private var source = JSONObject()
    private var current = JSONObject()
    private var english = true
    var tag = "en-US"
        private set

    fun init(c: Context) {
        runCatching {
            val doc = JSONObject(c.assets.open("strings.json").use { String(it.readBytes(), Charsets.UTF_8) })
            val locales = doc.getJSONObject("locales")
            source = locales.optJSONObject(doc.optString("source", "en-US")) ?: JSONObject()
            val lang = c.resources.configuration.locales[0].language
            tag = if (lang == "zh") "zh-CN" else "en-US"
            english = tag == "en-US"
            current = locales.optJSONObject(tag) ?: source
        }
    }

    private fun plural(n: Int) = if (english) (if (n == 1) "one" else "other") else "other"

    fun text(id: String, args: Map<String, Any?> = emptyMap()): String {
        if (id.startsWith("\u0001")) return core(id)
        val parts = current.optJSONArray(id) ?: source.optJSONArray(id) ?: return id
        return render(parts, args)
    }

    /** The core's words (proto/msg.h YC_T): "\u0001<id>", its variables $a and $b each after a "\u001f"; a variable that
     *  is an id itself (YC_T_REF, a leading "\u000e") is translated too. An id nobody knows shows as its name. */
    fun core(s: String): String {
        val f = s.drop(1).split('\u001f', limit = 3)
        fun arg(i: Int): String = if (i >= f.size) "" else if (f[i].startsWith("\u000e")) text(f[i].drop(1)) else f[i]
        val parts = current.optJSONArray(f[0]) ?: source.optJSONArray(f[0]) ?: return f[0]
        return render(parts, mapOf("a" to arg(1), "b" to arg(2)))
    }

    private fun render(parts: JSONArray, args: Map<String, Any?>): String {
        val out = StringBuilder()
        for (i in 0 until parts.length()) {
            when (val p = parts.opt(i)) {
                is String -> out.append(p)
                is JSONObject -> {
                    if (p.has("v")) out.append(args[p.getString("v")]?.toString() ?: "")
                    else if (p.has("s")) {
                        val value = args[p.getString("s")]
                        val num = (value as? Number)?.toInt()
                        val cases = p.getJSONArray("c")
                        val list = List(cases.length()) { cases.getJSONArray(it) }
                        val pick = list.firstOrNull { num != null && it.optString(0) == num.toString() }
                            ?: list.firstOrNull { num != null && it.optString(0) == plural(num) }
                            ?: list.firstOrNull { value is String && it.optString(0) == value }
                            ?: list.firstOrNull { it.optBoolean(1) }
                        pick?.optJSONArray(2)?.let { out.append(render(it, args)) }
                    }
                }
            }
        }
        return out.toString()
    }
}

/** Text from the core or a program: the core's own words ("\u0001<id>…") translated, anything else as it came (an
 *  agent's words that happen to look like an id are not taken for one). */
fun coreText(s: String): String = if (s.startsWith("\u0001")) Strings.core(s) else s

/** Shorthand: L("mobile-tab-threads"), L("mobile-project-all", "n" to 2). */
fun L(id: String, vararg args: Pair<String, Any?>): String = Strings.text(id, mapOf(*args))
