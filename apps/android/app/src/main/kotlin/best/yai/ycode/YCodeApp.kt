// The process: the C library opened once (a process has one), the app's text loaded, the network and the app's being
// in front told to it.
package best.yai.ycode

import android.app.Application
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.os.Handler
import android.os.Looper
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.ProcessLifecycleOwner
import best.yai.ycode.client.Client
import best.yai.ycode.client.Strings
import best.yai.ycode.ui.Desk
import best.yai.ycode.ui.Nav
import best.yai.yremote.files.RemoteFiles

class YCodeApp : Application() {
    override fun onCreate() {
        super.onCreate()
        Strings.init(this)
        Thread { RemoteFiles.uploads(this).deleteRecursively() }.start()   // (copies a run before left)
        ProcessLifecycleOwner.get().lifecycle.addObserver(object : DefaultLifecycleObserver {
            // (a link down tries now, and each 15 s while looked at; back after 30 minutes away: the inbox)
            override fun onStart(owner: LifecycleOwner) { Client.cmd("op" to "foreground", "on" to true); Nav.cameBack() }
            override fun onStop(owner: LifecycleOwner) { Client.cmd("op" to "foreground", "on" to false); Nav.wentAway() }
        })
    }

    /** The device's network watched: a change of the default network (Wi-Fi <-> cellular, a VPN) told to the library, so
     *  the link opens its sockets on the new one now, not after its own timeouts. */
    fun watchNetwork() {
        if (watching) return
        watching = true
        val cm = getSystemService(ConnectivityManager::class.java) ?: return
        val main = Handler(Looper.getMainLooper())
        var last: String? = null
        cm.registerDefaultNetworkCallback(object : ConnectivityManager.NetworkCallback() {
            override fun onCapabilitiesChanged(network: Network, caps: NetworkCapabilities) {
                val key = "$network:" + listOf(NetworkCapabilities.TRANSPORT_WIFI, NetworkCapabilities.TRANSPORT_CELLULAR,
                    NetworkCapabilities.TRANSPORT_ETHERNET, NetworkCapabilities.TRANSPORT_VPN).filter { caps.hasTransport(it) }.joinToString(",")
                main.post {
                    val first = last == null
                    if (key != last) { last = key; if (!first) { Client.cmd("op" to "network_changed"); Desk.visit?.networkChanged() } }
                }
            }
            override fun onLost(network: Network) { main.post { last = "none" } }
        })
    }
    private var watching = false
}
