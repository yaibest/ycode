// The computer's remote desktop and files on the phone (docs/mobile.md "远程桌面和文件"), against the computers of
// tests/phone-desk.sh or tools/android-test.sh --desk: YCODE_DESK_ON, _OFF, _VIEW (host:port:key; one that allows it, one that
// does not, one where this phone may only look) and _FOLDER (the first one's, with hello.txt in it). YCODE_DESK_BLIND: they
// have no picture to send (Linux in CI: no encoder), so the tests of it are skipped. What the computers were told and what lies
// in the folder afterwards is the script's to look at. The same as apps/ios/YCodeUITests/DeskUITests.swift.
package best.yai.ycode

import android.accessibilityservice.AccessibilityService
import android.app.UiAutomation
import android.content.Intent
import android.content.res.Configuration
import android.net.Uri
import android.os.LocaleList
import android.os.ParcelFileDescriptor
import android.provider.Settings
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.click
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createEmptyComposeRule
import androidx.compose.ui.test.longClick
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTouchInput
import androidx.lifecycle.Lifecycle
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import best.yai.ycode.client.Client
import best.yai.ycode.client.L
import best.yai.ycode.client.Strings
import best.yai.ycode.ui.Desk
import best.yai.ycode.ui.Nav
import best.yai.ycode.ui.Prefs
import best.yai.ycode.ui.deskHabits
import best.yai.yremote.engine.Yr
import best.yai.yremote.files.Moving
import best.yai.yremote.screen.RemoteState
import java.io.File
import org.junit.After
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith

@OptIn(ExperimentalTestApi::class)
@RunWith(AndroidJUnit4::class)
class DeskTest {
    @get:Rule val rule = createEmptyComposeRule()
    private val ins = InstrumentationRegistry.getInstrumentation()
    private val args = InstrumentationRegistry.getArguments()
    private val app = ins.targetContext

    /** On its side (YCODE_DESK_WIDE=1): turned by each test, since the launcher between them turns the device upright again. */
    @Before fun turn() {
        if (!wide) return
        if (turns == null) turns = Settings.System.getInt(app.contentResolver, Settings.System.ACCELEROMETER_ROTATION, 0) != 0
        assertTrue(ins.uiAutomation.setRotation(UiAutomation.ROTATION_FREEZE_90))
    }
    private var turns: Boolean? = null      // (whether it turned by itself before: put back, or a device held on its side stays so for the tests after)
    private val wide get() = args.getString("YCODE_DESK_WIDE") != null

    /** The app on one of the computers, its home page linked. */
    private fun launch(which: String, zh: Boolean = false, dark: Boolean = false): ActivityScenario<MainActivity> {
        val direct = args.getString("YCODE_DESK_$which")
        assumeTrue("the computers of tests/phone-desk.sh are not there", direct != null)
        speak(if (zh) "zh-CN" else "en-US")
        ins.runOnMainSync { Nav.reset(); Desk.visit = null; Desk.no = null }     // (one process for all tests)
        val s = ActivityScenario.launch<MainActivity>(Intent(app, MainActivity::class.java).putExtra("YCODE_DESK_FOLDER", args.getString("YCODE_DESK_FOLDER")))
        val link = direct!!.startsWith("ycode://pair/")     // (through a platform: YCODE_TEST_PLATFORM of the script)
        val (host, port, key) = if (link) listOf("", "0", "") else direct.split(":")
        ins.runOnMainSync {
            Prefs.pickTheme(if (dark) "dark" else "light")
            deskHabits.direct = false
            deskHabits.board = 0
            if (link) Client.openLink(direct) else Client.cmd("op" to "env_add_direct", "host" to host, "port" to port.toInt(), "key" to key)
        }
        rule.waitUntil("linked to $which", 30_000) {
            val e = Client.doc("envs").root
            Client.doc("app").root["link"]["state"].s == "up" && e["envs"].arr.any { it["id"].s == e["current"].s && if (link) it["kind"].s == "platform" else it["addr"].s.endsWith(":$port") }
        }
        home()
        if (wide) rule.waitUntil("it lies on its side", 10_000) {     // (turned again: the launcher, in front until just now, may have turned it back)
            var side = false
            s.onActivity { a -> a.resources.displayMetrics.let { side = it.widthPixels > it.heightPixels } }
            if (!side) turn()
            side
        }
        rule.waitUntil("what it can is known", 10_000) { Client.doc("desk").root["known"].bool }
        return s
    }
    private fun speak(tag: String) {
        Strings.init(app.createConfigurationContext(Configuration(app.resources.configuration).apply { setLocales(LocaleList.forLanguageTags(tag)) }))
    }
    @After fun plain() {
        if (wide) ins.uiAutomation.run { setRotation(UiAutomation.ROTATION_FREEZE_0); if (turns == true) setRotation(UiAutomation.ROTATION_UNFREEZE) }     // (upright again for the next tests)
        ins.runOnMainSync { Desk.visit?.end(); Desk.visit = null; Desk.no = null; if (args.getString("YCODE_DESK_ON") != null) Prefs.pickTheme("system") }
        speak("en-US")
    }

    private fun wait(what: SemanticsMatcher, ms: Long = 25_000) = rule.waitUntilAtLeastOneExists(what, ms)
    private fun wait(tag: String, ms: Long = 25_000) = wait(hasTestTag(tag), ms)
    private fun tap(tag: String) { wait(tag); rule.onAllNodesWithTag(tag).onFirst().performClick() }
    private fun has(tag: String) = rule.onAllNodesWithTag(tag).fetchSemanticsNodes().isNotEmpty()
    private fun gone(tag: String, ms: Long = 20_000) = rule.waitUntil("no $tag", ms) { !has(tag) }
    private fun home() = wait("desk-open")
    /** Kept on the device for the script to fetch (this app goes with its folders when the run ends). */
    private fun shot(name: String) {
        rule.waitForIdle()
        Thread.sleep(700)
        shell("mkdir -p $SHOTS")
        shell("screencap -p $SHOTS/$name.png")
    }
    private fun shell(line: String) { ParcelFileDescriptor.AutoCloseInputStream(ins.uiAutomation.executeShellCommand(line)).use { it.readBytes() } }
    /** The large one to this phone, where the last run's is not in its way. */
    private fun download() {
        shell("rm -f /sdcard/Download/YCode/large.bin")
        shell("find /sdcard/Download/YCode -name .yremote-*.part -delete")     // (half come, of an app that is gone since: this one may not touch it)
        tap("entry-large.bin")
        rule.onNodeWithText(L("mobile-desk-download")).performClick()
    }
    private fun seen() = assumeTrue("these computers have no picture", args.getString("YCODE_DESK_BLIND") == null)

    /** The picture, a click, typing, the panel, away and back, the files from it, and out again with the link as it was. */
    @Test fun deskPicture() {
        seen()
        launch("ON", zh = true).use { app ->
            shot("home")
            tap("desk-open")
            wait("desk-menu")
            gone("desk-title", 10_000)
            rule.onNodeWithTag("screen").performTouchInput { click(Offset(width * 0.5f, height * 0.68f)) }     // (on the pad: a click)
            shot("picture")
            if (has("bar-keyboard")) tap("bar-keyboard")
            else { tap("desk-menu"); wait("desk-panel"); rule.onNodeWithText(L("mobile-desk-keyboard")).performScrollTo().performClick() }     // (a wide one: no bar)
            wait("board-1")
            shot("typing")
            tap("board-2")
            shot("keys")
            rule.onNodeWithTag("screen").performTouchInput { click(Offset(width * 0.5f, height * 0.75f)) }     // (one of the computer's keys)
            tap("board-1")
            shot("shortcuts")
            tap("key-hide")
            tap("desk-menu")
            wait("desk-panel")
            shot("panel")

            app.moveToState(Lifecycle.State.CREATED)
            Thread.sleep(4000)
            app.moveToState(Lifecycle.State.RESUMED)
            wait("desk-panel")
            gone("desk-title")

            rule.onNodeWithText(L("mobile-desk-files")).performScrollTo().performClick()
            wait("entry-hello.txt")
            shot("files")
            tap("close-tool")
            tap("desk-menu")
            tap("desk-disconnect")
            gone("desk-menu")
            home()
            assertTrue("the threads' link stayed", Client.doc("app").root["link"]["state"].s == "up")
        }
    }
    /** The files by themselves: a folder made, a file sent into it, one got, with its progress. */
    @Test fun deskFiles() {
        launch("ON", zh = true).use {
            tap("desk-files")
            tap("folder-menu")
            rule.onNodeWithText(L("mobile-desk-new-folder")).performClick()
            wait("name")
            rule.onNodeWithTag("name").performTextInput("from the phone")
            tap("yes")
            tap("entry-from the phone")
            wait("folder-menu")
            // (what the system's own page of files gives back when one is picked)
            val note = File(app.cacheDir, "note.txt").apply { writeText("sent from the phone\n") }
            ins.runOnMainSync { Desk.visit!!.files!!.upload(listOf(Uri.fromFile(note)), args.getString("YCODE_DESK_FOLDER") + "/from the phone") }
            wait("entry-note.txt")
            tap("back")
            download()
            tap("transfers")
            shot("moving")
            rule.waitUntil("it is here", 240_000) { Desk.visit!!.files!!.moving.none { it.going } }     // (200 MB, at what a busy machine makes of it)
            assertTrue(Desk.visit!!.files!!.moving.all { it.state == Yr.TK_DONE && it.failed == 0 })
            wait(hasTestTag("transfer-state") and hasText(L("mobile-desk-tk-done"), substring = true))
            shot("transfers")
            tap("transfers-done")
            assertTrue(!has("screen"))
            tap("close-tool")
            home()
        }
    }
    /** The connection breaks while a file comes: a new grant is asked for by itself, and the file goes on from where it was. */
    @Test fun deskCut() {
        launch("ON").use {
            tap("desk-files")
            wait("entry-large.bin")
            val f = Desk.visit!!.files!!
            fun now(): Moving? { ins.runOnMainSync { f.look() }; return f.moving.lastOrNull() }
            download()
            rule.waitUntil("it began", 10_000) { (now()?.bytes ?: 0) > 0 }
            val m = now()!!
            ins.runOnMainSync { f.pause(m, true) }
            rule.waitUntil("it is paused", 10_000) { now()!!.held != 0 }
            val had = now()!!.bytes
            assertTrue("$had of ${m.all}", had > 0 && had < m.all)
            ins.runOnMainSync { f.newFolder(args.getString("YCODE_DESK_FOLDER")!!, "cut") }     // (the script ends the computer's half of it)
            rule.waitUntil("it broke", 30_000) { Desk.visit!!.session!!.state != RemoteState.LIVE }
            shot("lost")
            rule.waitUntil("it is back", 60_000) { Desk.visit!!.session!!.state == RemoteState.LIVE }
            assertTrue("the threads' link stayed", Client.doc("app").root["link"]["state"].s == "up")
            val then = now()!!
            assertTrue("${then.bytes} after $had", then.bytes >= had && then.held != 0)
            ins.runOnMainSync { f.pause(then, false) }
            tap("transfers")
            wait(hasTestTag("transfer-state") and hasText(L("mobile-desk-tk-done"), substring = true), 90_000)
            tap("transfers-done")
            tap("close-tool")
            home()
        }
    }
    /** The folders' page: into one and back, a file's menu, the menu of a long touch, some chosen and got at once. */
    @Test fun deskFolders() {
        launch("ON", zh = true).use {
            tap("desk-files")
            tap("entry-Pictures")
            wait("entry-one.txt")
            assertTrue(!has("entry-hello.txt"))
            tap("back")
            tap("entry-hello.txt")
            wait(hasText(L("mobile-desk-rename")))
            rule.onNodeWithText(L("mobile-desk-trash")).assertIsDisplayed()
            ins.uiAutomation.performGlobalAction(AccessibilityService.GLOBAL_ACTION_BACK)
            rule.waitUntilDoesNotExist(hasText(L("mobile-desk-rename")), 5_000)
            rule.onNodeWithTag("entry-Pictures").performTouchInput { longClick() }
            wait(hasText(L("mobile-desk-rename")))
            ins.uiAutomation.performGlobalAction(AccessibilityService.GLOBAL_ACTION_BACK)
            rule.waitUntilDoesNotExist(hasText(L("mobile-desk-rename")), 5_000)

            tap("folder-menu")
            rule.onNodeWithText(L("mobile-desk-select")).performClick()
            tap("entry-Pictures")     // (chosen, not gone into)
            tap("entry-hello.txt")
            wait(hasText(L("mobile-desk-select-n", "n" to "2")))
            shot("chosen")
            shell("rm -rf /sdcard/Download/YCode/hello.txt /sdcard/Download/YCode/Pictures")
            rule.onNodeWithText(L("mobile-desk-download")).performClick()
            tap("entry-Pictures")     // (and gone into again)
            wait("entry-one.txt")
            rule.waitUntil("they are here", 20_000) { Desk.visit!!.files!!.moving.let { m -> m.isNotEmpty() && m.all { it.state == Yr.TK_DONE && it.failed == 0 } } }
            tap("close-tool")
            home()
        }
    }
    /** A computer that does not allow it: said before anything opens, with what to do; the same on its page. */
    @Test fun deskOff() {
        launch("OFF", zh = true).use {
            tap("desk-open")
            wait(hasText(L("mobile-desk-do-off"), substring = true))
            shot("off")
            tap("desk-ok")
            tap("tab-2")
            val info = rule.onAllNodesWithTag("computer-info")
            wait("computer-info")
            info[info.fetchSemanticsNodes().size - 1].performScrollTo().performClick()
            wait("computer-link")
            rule.onNodeWithTag("desk-why").assertIsDisplayed()
            shot("computer-off")
        }
    }
    /** Only let to look: the picture without what works it, and no files. */
    @Test fun deskView() {
        launch("VIEW", zh = true).use {
            // (the script takes this phone's grade down once it is seen: told with the next link. Once in any case: let go of and connected again at once)
            for (n in 1..5) {
                if (n > 1 && Client.doc("desk").root["look"].bool) break
                Thread.sleep(2000)
                val id = Client.doc("envs").root["current"].s
                Client.cmd("op" to "env_disconnect", "id" to id)
                rule.waitUntil("not linked", 10_000) { Client.doc("app").root["link"]["state"].s != "up" }
                Client.cmd("op" to "env_connect", "id" to id)
                rule.waitUntil("linked again", 20_000) { Client.doc("app").root["link"]["state"].s == "up" && Client.doc("desk").root["known"].bool }
            }
            wait(SemanticsMatcher("only looks") { it.config.toString().contains(L("mobile-desk-looks")) })
            tap("desk-files")
            wait(hasText(L("mobile-desk-do-files-view"), substring = true))
            tap("desk-ok")
            if (args.getString("YCODE_DESK_BLIND") != null) return
            tap("desk-open")
            wait("desk-menu")
            gone("desk-title", 10_000)
            assertTrue(!has("bar-keyboard") && !has("bar-pad"))
            rule.onNodeWithTag("screen").performTouchInput { click(center) }
            tap("desk-menu")
            wait("desk-panel")
            shot("view-only")
            tap("desk-disconnect")
            home()
        }
    }
    /** No encoder on that computer: said in words, with the way back. */
    @Test fun deskBlind() {
        assumeTrue("these computers have a picture", args.getString("YCODE_DESK_BLIND") != null)
        launch("ON").use {
            tap("desk-open")
            wait("desk-no")
            shot("blind")
            tap("desk-back")
            home()
            assertTrue("the threads' link stayed", Client.doc("app").root["link"]["state"].s == "up")
        }
    }
    /** The same pages in English and dark. */
    @Test fun deskDark() {
        launch("ON", dark = true).use {
            shot("home-en-dark")
            if (args.getString("YCODE_DESK_BLIND") == null) {
                tap("desk-open")
                tap("desk-menu")
                wait("desk-panel")
                gone("desk-title", 10_000)
                shot("panel-en-dark")
                tap("desk-disconnect")
                home()
            }
            tap("desk-files")
            wait("entry-hello.txt")
            shot("files-en-dark")
            tap("close-tool")
            home()
            tap("tab-2")
            wait("computer-info")
            shot("settings-en-dark")
        }
    }
    private companion object { const val SHOTS = "/sdcard/Download/ycode-desk-shots" }
}
