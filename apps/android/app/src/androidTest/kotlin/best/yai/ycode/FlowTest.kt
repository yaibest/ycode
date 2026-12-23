// The Android app against a real host with the mock agent (plan 17 step 6; docs/mobile.md "Android 的测试"): what a
// person does, through the screens. The host is given as an instrumentation argument (never a real agent's account):
//   gradle :app:connectedDebugAndroidTest -Pandroid.testInstrumentationRunnerArguments.YCODE_DIRECT=10.0.2.2:<port>:<key>
package best.yai.ycode

import android.content.Intent
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createEmptyComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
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

    /** a new thread with the mock agent: typed, sent, its request allowed, the answer seen */
    @Test fun draftPermissionAnswer() {
        launch().use {
            rule.waitUntilAtLeastOneExists(hasTestTag("new-thread"), 20_000)
            rule.onNodeWithTag("new-thread").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag("model"), 10_000)
            rule.onNodeWithTag("model").performClick()
            rule.waitUntilAtLeastOneExists(hasTestTag("tab-agent"), 5_000)
            rule.onNodeWithTag("tab-agent").performClick()
            rule.onNodeWithTag("model-list").performScrollToNode(hasTestTag("agent-mock"))
            rule.onAllNodesWithTag("agent-mock").onFirst().performClick()   // (never the real CLIs this computer has)
            InstrumentationRegistry.getInstrumentation().uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
            rule.waitUntilAtLeastOneExists(hasTestTag("composer"), 5_000)
            rule.onNodeWithTag("composer").performTextInput("tools with detail")
            rule.onNodeWithTag("send").performClick()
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

    /** a new thread with an agent picked in the draft's model sheet, its first message sent */
    private fun startWith(agent: String, text: String) {
        rule.waitUntilAtLeastOneExists(hasTestTag("new-thread"), 20_000)
        rule.onNodeWithTag("new-thread").performClick()
        rule.waitUntilAtLeastOneExists(hasTestTag("model"), 10_000)
        rule.onNodeWithTag("model").performClick()
        rule.waitUntilAtLeastOneExists(hasTestTag("tab-agent"), 5_000)
        rule.onNodeWithTag("tab-agent").performClick()
        rule.onNodeWithTag("model-list").performScrollToNode(hasTestTag("agent-$agent"))
        rule.onAllNodesWithTag("agent-$agent").onFirst().performClick()
        InstrumentationRegistry.getInstrumentation().uiAutomation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
        rule.waitUntilAtLeastOneExists(hasTestTag("composer"), 5_000)
        rule.onNodeWithTag("composer").performTextInput(text)
        rule.onNodeWithTag("send").performClick()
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
            rule.onNodeWithTag("bot-option-0").performClick()
            see("bot-ask-agree")
            rule.onNodeWithTag("bot-ask-agree").performClick()
            see("bot-card-resume")   // (three show: these come up as the ones above are answered)
            rule.onNodeWithTag("bot-card-resume").performClick()
            see("botmem-take")
            rule.onNodeWithTag("botmem-take").performClick()
            see("bot-answer")
            rule.onNodeWithTag("bot-answer").performTextInput("the team one")
            see("bot-ask-send")
            rule.onNodeWithTag("bot-ask-send").performClick()
            rule.waitUntil(15_000) { rule.onAllNodesWithTag("bots-waiting").fetchSemanticsNodes().isEmpty() }
        }
    }
}
