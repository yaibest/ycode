// A JSON value read loosely: a missing key or a wrong type is null / 0 / empty, never a crash (the views' documents,
// client/views.h). Parsed once per document version; never changed after.
package best.yai.ycode.client

import androidx.compose.runtime.Immutable
import org.json.JSONArray
import org.json.JSONObject
import org.json.JSONTokener

@Immutable
class J(val v: Any?) {
    operator fun get(k: String): J = J((v as? JSONObject)?.opt(k))
    operator fun get(i: Int): J = J((v as? JSONArray)?.let { if (i in 0 until it.length()) it.opt(i) else null })
    val str: String? get() = v as? String
    val s: String get() = (v as? String) ?: ""
    val int: Int get() = (v as? Number)?.toInt() ?: 0
    val i64: Long get() = (v as? Number)?.toLong() ?: 0L
    val bool: Boolean get() = (v as? Boolean) ?: ((v as? Number)?.toInt()?.let { it != 0 } ?: false)
    val num: Double get() = (v as? Number)?.toDouble() ?: 0.0
    val arr: List<J> get() = (v as? JSONArray)?.let { a -> List(a.length()) { J(a.opt(it)) } } ?: emptyList()
    val isNull: Boolean get() = v == null || v == JSONObject.NULL
    val keys: List<String> get() = (v as? JSONObject)?.keys()?.asSequence()?.toList() ?: emptyList()
    override fun equals(other: Any?): Boolean = other is J && other.v === v
    override fun hashCode(): Int = System.identityHashCode(v)
    override fun toString(): String = v?.toString() ?: "null"

    companion object {
        val NULL = J(null)
        fun parse(bytes: ByteArray): J = parse(String(bytes, Charsets.UTF_8))
        fun parse(text: String): J = try { J(JSONTokener(text).nextValue()) } catch (_: Exception) { NULL }
    }
}

/** a command or a value as JSON: maps, lists, strings, numbers, booleans and null */
fun toJson(v: Any?): Any = when (v) {
    null -> JSONObject.NULL
    is Map<*, *> -> JSONObject().also { o -> v.forEach { (k, x) -> o.put(k.toString(), toJson(x)) } }
    is List<*> -> JSONArray().also { a -> v.forEach { a.put(toJson(it)) } }
    is J -> v.v ?: JSONObject.NULL
    else -> v
}
