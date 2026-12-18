// The secrets the C library keeps apart from its catalog file (include/ycode_client.h ycc_secret_*_fn): a computer's
// direct key, by name ("ycode.env.<id>"). Each sealed with AES-GCM under a key that lives in the Android Keystore
// (never leaves it), the sealed bytes in the app's no-backup folder: this device only, never in a backup -- a phone
// restored elsewhere pairs again. Called on the library's thread (and from ycc_open); the Keystore is safe there.
package best.yai.ycode.client

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.io.File
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

object Secrets {
    private const val ALIAS = "best.yai.ycode.secrets"
    private const val MAX = 4096   // a secret's most bytes (a direct key is 64)
    private lateinit var dir: File
    private val lock = Any()   // (the library's thread and ycc_open on the main one)

    fun init(c: Context) { dir = File(c.noBackupFilesDir, "secrets").apply { mkdirs() } }

    private fun file(name: String) = File(dir, name.toByteArray().joinToString("") { "%02x".format(it) })

    private fun key(): SecretKey {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (ks.getKey(ALIAS, null) as? SecretKey)?.let { return it }
        val g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
        g.init(KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .build())
        return g.generateKey()
    }

    /** written (null: removed); false when it could not be (the library then keeps it in its file, as before) */
    fun put(name: String, value: String?): Boolean = synchronized(lock) {
        runCatching {
            val f = file(name)
            if (value == null) return@runCatching !f.exists() || f.delete()
            val c = Cipher.getInstance("AES/GCM/NoPadding")
            c.init(Cipher.ENCRYPT_MODE, key())
            val sealed = c.iv + c.doFinal(value.toByteArray())
            val tmp = File(dir, f.name + ".tmp")
            tmp.writeBytes(byteArrayOf(c.iv.size.toByte()) + sealed)
            tmp.renameTo(f)   // (written whole, then renamed: never a half file)
        }.getOrDefault(false)
    }

    fun get(name: String): String? = synchronized(lock) {
        runCatching {
            val f = file(name)
            if (!f.exists() || f.length() > MAX) return@runCatching null
            val b = f.readBytes()
            val n = b[0].toInt()
            val c = Cipher.getInstance("AES/GCM/NoPadding")
            c.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, b, 1, n))
            String(c.doFinal(b, 1 + n, b.size - 1 - n), Charsets.UTF_8)
        }.getOrNull()
    }
}
