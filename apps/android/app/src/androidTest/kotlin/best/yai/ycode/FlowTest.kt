// The Android app against a real host with the mock agent (plan 17 step 6; docs/mobile.md "Android 的测试"): what a
// person does, through the screens. The host is given as an instrumentation argument (never a real agent's account):
//   gradle :app:connectedDebugAndroidTest -Pandroid.testInstrumentationRunnerArguments.YCODE_DIRECT=10.0.2.2:<port>:<key>
package best.yai.ycode

import android.content.Intent
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createEmptyComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.longClick
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.onFirst
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith

@OptIn(ExperimentalTestApi::class)
@RunWith(AndroidJUnit4::class)
class FlowTest {
    @get:Rule val rule = createEmptyComposeRule()

    private fun launch(vararg extra: Pair<String, String>): ActivityScenario<MainActivity> {
        val args = InstrumentationRegistry.getArguments()
        val direct = args.getString("YCODE_DIRECT")
        assumeTrue("YCODE_DIRECT (a test host) is not set", direct != null)
        val ctx = InstrumentationRegistry.getInstrumentation().targetContext
        val i = Intent(ctx, MainActivity::class.java).putExtra("YCODE_DIRECT", direct)
        for ((k, v) in extra) i.putExtra(k, v)
        InstrumentationRegistry.getInstrumentation().runOnMainSync { best.yai.ycode.ui.Nav.reset() }   // (one process for all tests)
        return ActivityScenario.launch(i)
    }

    /** The first of them scrolled to and tapped, the same one throughout: onFirst() looks again at each step, and one that comes
     *  above it meanwhile (a row whose content is only now here) would be tapped where it is, outside the list. */
    private fun tapFirst(what: SemanticsMatcher) {
        val id = rule.onAllNodes(what).onFirst().fetchSemanticsNode().id
        rule.onNode(SemanticsMatcher("the node $id") { it.id == id }).performScrollTo().performClick()
    }

    /** Tapped until what it does is there: a new thread's page moves up with the keyboard as it opens, and a tap on its way there
     *  is where the button was. */
    private fun tapUntil(tag: String, done: () -> Boolean) {
        var at = 0L
        rule.waitUntil("$tag tapped", 10_000) {
            if (at != 0L && done()) return@waitUntil true
            val now = android.os.SystemClock.uptimeMillis()
            if (now - at > 1500) { at = now; rule.onNodeWithTag(tag).performClick() }
            false
        }
    }
    private fun send() = tapUntil("send") { rule.onAllNodes(hasText("What should the agent do?")).fetchSemanticsNodes().isEmpty() }

    /** a new thread with the mock agent: typed, sent, its request allowed, the answer seen */
    @Test fun draftPermissionAnswer() {
        launch().use {
            rule.waitUntilAtLeastOneExists(hasTestTag("new-thread"), 20_000)
            rule.onNodeWithTag("new-thread").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag("model"), 10_000)
            tapUntil("model") { rule.onAllNodes(hasTestTag("tab-agent")).fetchSemanticsNodes().isNotEmpty() }
            rule.onNodeWithTag("tab-agent").performClick()
            rule.onNodeWithTag("model-list").performScrollToNode(hasTestTag("agent-mock"))
            tapFirst(hasTestTag("agent-mock"))   // (never the real CLIs this computer has)
            InstrumentationRegistry.getInstrumentation().uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
            rule.waitUntilAtLeastOneExists(hasTestTag("composer"), 5_000)
            rule.onNodeWithTag("composer").performTextInput("tools with detail")
            send()
            rule.waitUntilAtLeastOneExists(hasText("Allow once"), 30_000)
            rule.onNodeWithText("Allow once").performClick()
            rule.waitUntilAtLeastOneExists(hasText("Done. I wrote", substring = true), 30_000)
            rule.waitUntilAtLeastOneExists(hasText("Changed 1 file", substring = true), 30_000)
        }
    }

    /** the thread's pages behind ⋮: changes, a diff, files, a file's colored preview */
    @Test fun menuPages() {
        launch().use {
            rule.waitUntilAtLeastOneExists(hasTestTag("thread-row"), 20_000)
            rule.onAllNodesWithTag("thread-row").onFirst().performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag("more"), 10_000)
            rule.onNodeWithTag("more").performClick()
            rule.onNodeWithTag("menu-files").performClick()
            rule.waitUntilAtLeastOneExists(hasText("README.md"), 10_000)
            rule.onNodeWithText("README.md").performClick()
            rule.waitUntilAtLeastOneExists(hasText("A test project.", substring = true), 10_000)
        }
    }

    /** a new thread with an agent picked in the draft's model sheet, its first message sent; stall: the phone too busy to take
     *  anything in for that long right after, so what the host says meanwhile comes all at once */
    private fun startWith(agent: String, text: String, stall: Long = 0, worktree: Boolean = false) {
        rule.waitUntilAtLeastOneExists(hasTestTag("new-thread"), 20_000)
        rule.onNodeWithTag("new-thread").performClick()
        rule.waitUntilAtLeastOneExists(hasTestTag("model"), 10_000)
        tapUntil("model") { rule.onAllNodes(hasTestTag("tab-agent")).fetchSemanticsNodes().isNotEmpty() }
        rule.onNodeWithTag("tab-agent").performClick()
        rule.onNodeWithTag("model-list").performScrollToNode(hasTestTag("agent-$agent"))
        tapFirst(hasTestTag("agent-$agent"))
        InstrumentationRegistry.getInstrumentation().uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
        rule.waitUntilAtLeastOneExists(hasTestTag("composer"), 5_000)
        if (worktree) { rule.onNodeWithTag("draft-worktree").performClick(); rule.onNodeWithTag("draft-worktree").assertIsOn() }
        rule.onNodeWithTag("composer").performTextInput(text)
        if (stall == 0L) { send(); return }
        rule.onNodeWithTag("send").performClick()
        InstrumentationRegistry.getInstrumentation().runOnMainSync { Thread.sleep(stall) }
    }

    /** mock Claude's sub-agent: its row in the conversation opens the activity sheet at its own conversation, read only */
    @Test fun subagent() {
        launch().use {
            startWith("mock-claude", "subagent")
            rule.waitUntilAtLeastOneExists(hasTestTag("agent-row"), 30_000)
            rule.onAllNodesWithTag("agent-row").onFirst().performClick()
            rule.waitUntilAtLeastOneExists(hasText(best.yai.ycode.client.L("mobile-sub-readonly")), 15_000)
        }
    }

    /** a thread in a worktree, deleted: that can go with it (said once the host has looked, never "it stays" before that) */
    @Test fun worktreeDeleted() {
        launch().use {
            startWith("mock-claude", "in a worktree", worktree = true)
            rule.waitUntilAtLeastOneExists(hasText("Done."), 40_000)
            rule.waitUntil(10_000) {   // (its turn over: deleting is not offered while it runs)
                rule.onNodeWithTag("more").performClick()
                val on = runCatching { rule.onNodeWithTag("menu-delete").assertIsEnabled() }.isSuccess
                if (!on) InstrumentationRegistry.getInstrumentation().uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
                on
            }
            rule.onNodeWithTag("menu-delete").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag("delete-wt"), 15_000)
            shot("wt-delete")
            rule.onNodeWithTag("delete-ok").performClick()
            rule.waitUntilDoesNotExist(hasText("in a worktree"), 15_000)
        }
    }

    /** a picture of the screen, kept on the device (adb pull /sdcard/Android/data/best.yai.ycode/files) when YCODE_SHOTS is given */
    private fun shot(name: String) {
        val inst = InstrumentationRegistry.getInstrumentation()
        if (InstrumentationRegistry.getArguments().getString("YCODE_SHOTS") == null) return
        rule.waitForIdle()
        val f = java.io.File(inst.targetContext.getExternalFilesDir(null), "$name.png")
        inst.uiAutomation.takeScreenshot()?.let { b -> f.outputStream().use { b.compress(android.graphics.Bitmap.CompressFormat.PNG, 90, it) } }
    }

    /** YCode's own tools (plan 25 step 6): a conversation sent out is a card, a row about it goes to it, the request to
     *  write to it lists what is sent; its report is a card too, whose head goes to it; from there back to the first */
    @Test fun ownTools() {
        launch().use {
            startWith("mock-claude", "phone own tools", stall = 3_000)   // (the conversation it sends out is there with it: not the one to open)
            rule.waitUntilAtLeastOneExists(hasTestTag("ask-own"), 40_000)
            rule.waitUntilAtLeastOneExists(hasText("Say what it returns", substring = true), 5_000)
            shot("own-ask")
            rule.onNodeWithTag("ask-allow").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag("card-head"), 40_000)
            rule.waitUntilAtLeastOneExists(hasText("Got the report", substring = true), 20_000)
            shot("own-report")
            rule.onAllNodesWithTag("own-card").onFirst().performScrollTo()
            shot("own-card")
            tapFirst(hasTestTag("own-card"))
            rule.waitUntilDoesNotExist(hasTestTag("own-card"), 10_000)
            rule.waitUntilAtLeastOneExists(hasTestTag("card-head"), 20_000)   // (its own page: what it was told, from the first)
            shot("own-there")
            tapFirst(hasTestTag("card-head"))   // (back to the one that sent it: not a third page on top)
            rule.waitUntil(10_000) { best.yai.ycode.ui.Nav.stack.size == 2 }
            val folded = hasText(best.yai.ycode.client.L("chat-tools-other", "n" to 3), substring = true, ignoreCase = true)
            rule.waitUntilAtLeastOneExists(folded, 10_000)
            tapFirst(folded)
            rule.waitUntilNodeCount(hasTestTag("own-row"), 2, 10_000)   // (what it read and what it sent: the second is there first, the first above the list's top)
            shot("own-row")
            tapFirst(hasTestTag("own-row"))
            rule.waitUntil(10_000) { best.yai.ycode.ui.Nav.stack.size == 3 }
            rule.waitUntilAtLeastOneExists(hasTestTag("card-head"), 20_000)
            shot("own-row-there")
        }
    }

    /** what a bot waits for its owner with (a host of tools/android-test.sh --bots): each answered on the home page, all gone */
    @Test fun botsWaiting() {
        assumeTrue("not a host with a bot (YCODE_BOTS)", InstrumentationRegistry.getArguments().getString("YCODE_BOTS") != null)
        fun see(tag: String) {
            rule.waitUntilAtLeastOneExists(hasTestTag("inbox"), 20_000)
            rule.waitUntil(20_000) {
                runCatching { rule.onNodeWithTag("inbox").performScrollToNode(hasTestTag(tag)) }.isSuccess && rule.onAllNodesWithTag(tag).fetchSemanticsNodes().isNotEmpty()
            }
        }
        launch().use {
            see("bot-option-0")
            tapFirst(hasTestTag("bot-option-0"))
            see("bot-ask-agree")
            tapFirst(hasTestTag("bot-ask-agree"))
            see("bot-card-resume")   // (three show: these come up as the ones above are answered)
            tapFirst(hasTestTag("bot-card-resume"))
            see("botmem-take")
            tapFirst(hasTestTag("botmem-take"))
            see("bot-answer")
            rule.onNodeWithTag("bot-answer").performTextInput("the team one")
            see("bot-ask-send")
            tapFirst(hasTestTag("bot-ask-send"))
            rule.waitUntil(15_000) { rule.onAllNodesWithTag("bots-waiting").fetchSemanticsNodes().isEmpty() }
        }
    }

    /** a project group (a host of tools/android-test.sh --group): its members in the files, the changes and the terminal of
     *  a conversation in it */
    @Test fun projectGroup() {
        // (the shell's words come and are drawn: frames only go on while the rule waits)
        fun settle(ms: Long) { val end = android.os.SystemClock.uptimeMillis() + ms; rule.waitUntil(ms + 5_000) { android.os.SystemClock.uptimeMillis() >= end } }
        assumeTrue("not a host with a project group (YCODE_GROUP)", InstrumentationRegistry.getArguments().getString("YCODE_GROUP") != null)
        fun back() = InstrumentationRegistry.getInstrumentation().runOnMainSync { best.yai.ycode.ui.Nav.back() }
        fun page(tag: String) {
            rule.waitUntilAtLeastOneExists(hasTestTag("more"), 10_000)
            rule.onNodeWithTag("more").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag(tag), 5_000)
            rule.onNodeWithTag(tag).performClick()
        }
        fun title(words: String) = rule.waitUntil(15_000) {
            rule.onAllNodes(hasTestTag("term-title") and hasText(words, substring = true), useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty()
        }
        fun menu(tag: String) {
            rule.onNodeWithTag("term-switch").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag(tag), 5_000)
            if (tag == "term-new-webshop") shot("group-term-menu")
            rule.onNodeWithTag(tag).performClick()
        }
        launch("YCODE_OPEN" to "files").use {
            rule.waitUntilAtLeastOneExists(hasTestTag("member-webshop"), 20_000)
            rule.waitUntilAtLeastOneExists(hasText("AGENTS.md"), 10_000)   // (its own folder after them)
            shot("group-files")
            rule.onNodeWithTag("member-webshop").performClick()
            rule.waitUntilAtLeastOneExists(hasText("README.md"), 10_000)
            shot("group-member-files")
            rule.onNodeWithText("README.md").performTouchInput { longClick() }
            rule.waitUntilAtLeastOneExists(hasText(best.yai.ycode.client.L("mobile-quote-in-chat")), 5_000)
            rule.onNodeWithText(best.yai.ycode.client.L("mobile-quote-in-chat")).performClick()
            rule.waitUntilAtLeastOneExists(hasText("webshop/README.md", substring = true), 10_000)   // (the member's name before the path)
            page("menu-changes")
            val tree = hasText(best.yai.ycode.client.L("mobile-working-tree"))
            rule.waitUntilAtLeastOneExists(tree, 20_000)
            rule.onNode(tree).performClick()
            rule.waitUntil(15_000) { rule.onAllNodesWithText("README.md").fetchSemanticsNodes().size == 2 }
            rule.onNodeWithText("hello-app").assertExists()
            rule.onNodeWithText("webshop").assertExists()
            shot("group-changes")
            rule.onAllNodesWithText("README.md")[1].performClick()
            rule.waitUntilAtLeastOneExists(hasText("Changed in webshop", substring = true), 10_000)   // (the second member's own diff)
            back(); back()
            page("menu-terminal")
            title("hello-app")        // (a new one starts in the first member)
            settle(2500)
            shot("group-term-1")
            menu("term-new-webshop")
            title("webshop")
            settle(2500)
            shot("group-term-2")
            menu("term-0")
            title("hello-app")
            settle(1500)
            shot("group-term-back")   // (its output there again)
            menu("term-close")
            title("webshop")          // (the other one)
            back()
            page("menu-terminal")
            title("webshop")          // (what still runs comes back, no new one made)
            settle(1500)
            shot("group-term-again")
            menu("term-close")        // (the last one: back to the conversation)
            rule.waitUntilAtLeastOneExists(hasTestTag("composer"), 10_000)
        }
    }
}
