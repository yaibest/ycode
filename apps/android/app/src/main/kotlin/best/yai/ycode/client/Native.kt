// The C library's functions (include/ycode_client.h) through the JNI bridge (src/main/c/ycc_jni.c). Strings cross as
// UTF-8 bytes; the wrappers in Client.kt are what the app calls.
package best.yai.ycode.client

object Native {
    init { System.loadLibrary("ycode_jni") }

    @JvmStatic external fun open(dir: ByteArray, name: ByteArray, build: ByteArray): Boolean
    @JvmStatic external fun close()
    @JvmStatic external fun cmd(json: ByteArray): Boolean
    @JvmStatic external fun use(key: ByteArray): Boolean
    @JvmStatic external fun drop(key: ByteArray)
    @JvmStatic external fun nextChange(): ByteArray?
    @JvmStatic external fun view(key: ByteArray, ver: LongArray): ByteArray?
    @JvmStatic external fun bytes(key: ByteArray): ByteArray?
    @JvmStatic external fun stats(): ByteArray?
    @JvmStatic external fun highlight(lang: ByteArray?, code: ByteArray): ByteArray?
    @JvmStatic external fun attach(thread: Long, project: Long, seq: Int, kind: Int, name: ByteArray?, data: ByteArray): Boolean
    @JvmStatic external fun termOpen(root: Long, idx: Int, at: Long, cols: Int, rows: Int): Boolean
    @JvmStatic external fun termInput(root: Long, idx: Int, bytes: ByteArray): Boolean
    @JvmStatic external fun termResize(root: Long, idx: Int, cols: Int, rows: Int): Boolean
    @JvmStatic external fun termClose(root: Long, idx: Int): Boolean
    @JvmStatic external fun termRead(root: Long, idx: Int, info: IntArray): ByteArray?

    /** the remote desktop's grant, once (ycc_desk_take); a secret: not logged, not kept */
    @JvmStatic external fun deskTake(seq: Int): ByteArray?

    // ---- called from C, on the library's thread ----

    /** the views changed: fetched on the main thread (Client.drain) */
    @JvmStatic fun onWake() { Client.wake() }

    @JvmStatic fun secretPut(name: ByteArray, value: ByteArray?): Boolean =
        Secrets.put(String(name, Charsets.UTF_8), value?.let { String(it, Charsets.UTF_8) })

    @JvmStatic fun secretGet(name: ByteArray): ByteArray? = Secrets.get(String(name, Charsets.UTF_8))?.toByteArray(Charsets.UTF_8)
}
