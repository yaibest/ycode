// The one activity: edge to edge, the app's screens, the deep links (ycode://pair, ycode://platform) and the
// launcher's shortcut (a new thread).
package best.yai.ycode

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import best.yai.ycode.client.Client
import best.yai.ycode.client.Debug
import best.yai.ycode.ui.AppRoot
import best.yai.ycode.ui.Nav
import best.yai.ycode.ui.Prefs

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge(SystemBarStyle.auto(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT))
        super.onCreate(savedInstanceState)
        if (BuildConfig.DEBUG) Debug.args = debugArgs(intent)
        Prefs.init(this)
        Client.start(this, Debug.args)
        (application as YCodeApp).watchNetwork()
        handle(intent)
        setContent { AppRoot() }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handle(intent)
    }

    private fun handle(i: Intent?) {
        val link = i?.dataString
        if (link != null && (link.startsWith("ycode://pair/") || link.startsWith("ycode://platform/"))) Client.openLink(link)
        if (i?.action == "best.yai.ycode.NEW_THREAD") Nav.newThreadFromShortcut()
    }

    /** (debug builds) YCODE_* extras of the launching intent (adb shell am start -e YCODE_DIRECT host:port:key ...) */
    private fun debugArgs(i: Intent?): Map<String, String> {
        val e = i?.extras ?: return emptyMap()
        return e.keySet().filter { it.startsWith("YCODE_") }.associateWith { e.getString(it) ?: "" }
    }
}
