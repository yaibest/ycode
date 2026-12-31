// The iOS app against a real host with the mock agent (plan 17 step 5; docs/mobile.md "iOS 的测试"): what a person does
// first -- a new thread from a draft, its permission answered, the answer read.
//   TEST_RUNNER_YCODE_DIRECT=127.0.0.1:<port>:<key> xcodebuild test -scheme YCode -destination 'platform=iOS Simulator,...'
import XCTest

final class YCodeUITests: XCTestCase {
    func launch(open: String, settings: String? = nil, stall: Int = 0) -> XCUIApplication {
        let app = XCUIApplication()
        guard let direct = ProcessInfo.processInfo.environment["YCODE_DIRECT"] else { XCTFail("YCODE_DIRECT (a test host) is not set"); return app }
        app.launchEnvironment = ["YCODE_DIRECT": direct, "YCODE_OPEN": open]
        if let settings { app.launchEnvironment["YCODE_SETTINGS"] = settings }
        if stall > 0 { app.launchEnvironment["YCODE_STALL"] = String(stall) }   // (busy that many seconds once a draft is sent)
        app.launch()
        return app
    }

    /// In a draft: the agent picked by its id (the core remembers the last one used: a test after another may get its)
    func pickAgent(_ app: XCUIApplication, _ id: String) {
        let model = app.buttons["model"]
        XCTAssertTrue(model.waitForExistence(timeout: 20), "the draft's model button")
        model.tap()
        app.buttons["Agent"].tap()
        let row = app.buttons["agent-" + id]
        sleep(1)
        for _ in 0..<5 where !(row.exists && row.isHittable) { app.swipeUp(); sleep(1) }   // (the half-high sheet, a lazy list: the user
                                                                                           // agents after the built-in ones, made as they show)
        XCTAssertTrue(row.exists, id + " in the list")
        row.tap()
        (app.buttons["完成"].exists ? app.buttons["完成"] : app.buttons["Done"]).tap()
    }

    /// the composer emptied: its text deleted a key at a time (the drafts keep what earlier runs left in it)
    func clear(_ field: XCUIElement) {
        field.tap()
        let n = ((field.value as? String) ?? "").count
        if n > 0 && field.value as? String != field.placeholderValue {
            field.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: n + 2))
        }
    }

    /// With the keyboard up: the composer's keys stand over it, none on another, and one of them takes its tap (since iOS 26
    /// the keyboard's own bar floats over what is under it: "put it away" lay on "send", and "model" did not answer)
    func keysFree(_ app: XCUIApplication, _ page: String) {
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 10), page + ": the keyboard up")
        XCTAssertTrue(app.buttons["hide-keyboard"].waitForExistence(timeout: 5), page + ": the key to put it away")
        sleep(1)   // (it has come to rest)
        let words = app.otherElements["SystemInputAssistantView"].firstMatch   // (the row of suggestions, over its keys)
        let top = min(app.keyboards.firstMatch.frame.minY, words.exists ? words.frame.minY : .infinity)
        let keys = ["attach", "model", "send", "hide-keyboard"]
        for (i, k) in keys.enumerated() {
            let at = app.buttons[k].firstMatch
            XCTAssertTrue(at.exists && (k == "attach" || at.isHittable), page + ": " + k + " can be tapped")   // (a menu's button is said to be none on iOS 18: it is tapped below)
            XCTAssertLessThanOrEqual(at.frame.maxY, top, page + ": " + k + " is over the keyboard")
            for other in keys[(i + 1)...] { XCTAssertFalse(at.frame.intersects(app.buttons[other].firstMatch.frame), page + ": " + k + " and " + other + " apart") }
        }
        app.buttons["model"].tap()
        XCTAssertTrue(app.buttons["Agent"].waitForExistence(timeout: 5), page + ": the model's sheet")
        (app.buttons["完成"].exists ? app.buttons["完成"] : app.buttons["Done"]).tap()
        XCTAssertTrue(app.buttons["Agent"].waitForNonExistence(timeout: 5), page + ": the sheet gone")
        if !app.keyboards.firstMatch.exists { (app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]).tap(); sleep(1) }
        app.buttons["attach"].firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).tap()
        let photo = app.buttons.matching(NSPredicate(format: "label IN %@", ["相册", "Photo"])).firstMatch
        XCTAssertTrue(photo.waitForExistence(timeout: 5), page + ": the menu of what can be added")
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.2)).tap()
        XCTAssertTrue(photo.waitForNonExistence(timeout: 5), page + ": the menu gone")
    }

    func shot(_ app: XCUIApplication, _ name: String) {
        let a = XCTAttachment(screenshot: app.screenshot())
        a.name = name
        a.lifetime = .keepAlways
        add(a)
    }

    /// On a phone (TEST_RUNNER_YCODE_SHOTS=1): the pages as they are with the computer it is paired with, for looking at
    /// -- the home page, the newest thread (its end, then further up), the composer's menus. Nothing is sent.
    func testDeviceShots() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] != nil else { throw XCTSkip("TEST_RUNNER_YCODE_SHOTS not set") }
        var app = XCUIApplication()
        app.launchEnvironment = ["YCODE_OPEN": ""]
        app.launch()
        sleep(8)
        shot(app, "home")
        app.swipeUp()
        sleep(1)
        shot(app, "home-2")
        app.terminate()
        app = XCUIApplication()
        app.launchEnvironment = ["YCODE_OPEN": "thread"]
        app.launch()
        sleep(10)
        shot(app, "thread-end")
        app.swipeDown(velocity: .slow)
        sleep(2)
        shot(app, "thread-up")
        app.swipeDown(velocity: .fast)
        app.swipeDown(velocity: .fast)
        sleep(2)
        shot(app, "thread-up2")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        if composer.exists { composer.tap(); sleep(1); shot(app, "composer-focused") }
    }

    /// The tool rows (v4): a paced run of tool calls with detail -- the running one's sweep, then the run folded, opened.
    func testToolRows() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the draft's composer")
        composer.tap()
        composer.typeText(ProcessInfo.processInfo.environment["YCODE_PROMPT"] ?? "paced tools with detail")
        app.buttons["send"].tap()
        sleep(3)
        shot(app, "tools-running")
        let allow = app.buttons["ask-allow"]
        if allow.waitForExistence(timeout: 30) { shot(app, "tools-asked"); allow.tap() }
        sleep(4)
        shot(app, "tools-done")
        let run = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "读取了")).firstMatch
        if run.waitForExistence(timeout: 5) { run.tap(); sleep(1); shot(app, "tools-open") }
    }

    /// What a bot waits for its owner with (a host of tools/android-test.sh --bots --host-only; TEST_RUNNER_YCODE_BOTS=1):
    /// each answered on the home page, all gone.
    func testBotsWaiting() throws {
        guard ProcessInfo.processInfo.environment["YCODE_BOTS"] != nil else { throw XCTSkip("TEST_RUNNER_YCODE_BOTS not set") }
        let app = launch(open: "")
        func tap(_ id: String) {
            let b = app.buttons[id].firstMatch
            XCTAssertTrue(b.waitForExistence(timeout: 20), id)
            for _ in 0..<4 where !b.isHittable { app.swipeUp(velocity: .slow) }
            b.tap()
            sleep(1)
        }
        XCTAssertTrue(app.buttons["bot-option-0"].waitForExistence(timeout: 20), "the question's options")
        shot(app, "bots")
        tap("bot-option-0")
        tap("bot-ask-agree")
        tap("bot-card-resume")
        shot(app, "bots-2")
        tap("botmem-take")
        let field = app.descendants(matching: .any)["bot-answer"].firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 10), "the open question's line")
        field.tap()
        field.typeText("the team one")
        shot(app, "bots-writing")
        tap("bot-ask-send")
        let head = app.descendants(matching: .any)["bots-waiting"].firstMatch
        XCTAssertTrue(head.waitForNonExistence(timeout: 15), "all answered")
        shot(app, "bots-done")
    }

    /// A project group (a host of tools/android-test.sh --group --host-only; TEST_RUNNER_YCODE_GROUP=1): its members in the
    /// files, the changes and the terminal of a conversation in it.
    func testProjectGroup() throws {
        guard ProcessInfo.processInfo.environment["YCODE_GROUP"] != nil else { throw XCTSkip("TEST_RUNNER_YCODE_GROUP not set") }
        func has(_ app: XCUIApplication, _ words: String...) -> Bool {
            app.descendants(matching: .any).containing(NSPredicate(format: words.map { _ in "label CONTAINS %@" }.joined(separator: " OR "), argumentArray: words)).firstMatch.waitForExistence(timeout: 20)
        }
        var app = launch(open: "files")
        let member = app.buttons["member-webshop"]
        XCTAssertTrue(member.waitForExistence(timeout: 20), "the members in the group's files")
        shot(app, "group-files")
        member.tap()
        XCTAssertTrue(app.navigationBars["webshop"].waitForExistence(timeout: 10), "the member's own files, its name over them")
        let readme = app.buttons.containing(NSPredicate(format: "label CONTAINS 'README.md'")).firstMatch
        XCTAssertTrue(readme.waitForExistence(timeout: 10), "its files")
        shot(app, "group-member-files")
        readme.press(forDuration: 1.2)
        let quote = app.buttons.containing(NSPredicate(format: "label CONTAINS '引用' OR label CONTAINS 'Quote'")).firstMatch
        XCTAssertTrue(quote.waitForExistence(timeout: 5), "its menu")
        quote.tap()
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 10), "back in the conversation")
        sleep(1)
        XCTAssertTrue((composer.value as? String ?? "").contains("webshop/README.md"), "the path with the member's name before it: \(composer.value ?? "")")
        clear(composer)

        app = launch(open: "changes")
        let tree = app.segmentedControls.firstMatch.buttons.element(boundBy: 1)
        XCTAssertTrue(tree.waitForExistence(timeout: 20), "the working tree's tab")
        tree.tap()
        XCTAssertTrue(has(app, "hello-app", "HELLO-APP") && has(app, "webshop", "WEBSHOP"), "each member's changes under its name")
        shot(app, "group-changes")
        app.buttons.containing(NSPredicate(format: "label CONTAINS 'README.md'")).element(boundBy: 1).tap()
        XCTAssertTrue(has(app, "Changed in webshop"), "the second member's own diff")

        app = launch(open: "terminal")
        let title = app.buttons["term-switch"]
        XCTAssertTrue(title.waitForExistence(timeout: 20), "the terminal's title")
        XCTAssertTrue(has(app, "hello-app"), "a new one starts in the first member")
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 10), "its keyboard up")
        sleep(2)
        app.typeText("pwd\n")
        sleep(1)
        shot(app, "group-term-1")
        title.tap()
        sleep(1)
        shot(app, "group-term-menu")
        app.buttons["webshop"].firstMatch.tap()
        sleep(3)
        XCTAssertTrue(title.label.contains("webshop"), "one in the member chosen: \(title.label)")
        app.typeText("pwd\n")
        sleep(1)
        shot(app, "group-term-2")
        title.tap()
        sleep(1)
        app.buttons["hello-app"].firstMatch.tap()
        sleep(2)
        XCTAssertTrue(title.label.contains("hello-app"), "back to the first: \(title.label)")
        shot(app, "group-term-back")   // (its output there again, no stray replies)
        title.tap()
        sleep(1)
        app.buttons.containing(NSPredicate(format: "label CONTAINS '关闭这个' OR label CONTAINS 'Close this'")).firstMatch.tap()
        sleep(2)
        XCTAssertTrue(title.label.contains("webshop"), "closed: the other one: \(title.label)")
        app.terminate()

        app = launch(open: "terminal")   // (what still runs comes back, no new one made)
        XCTAssertTrue(title.waitForExistence(timeout: 20))
        sleep(3)
        XCTAssertTrue(app.buttons["term-switch"].label.contains("webshop"), "the one that runs")
        shot(app, "group-term-again")
        app.buttons["term-switch"].tap()
        sleep(1)
        app.buttons.containing(NSPredicate(format: "label CONTAINS '关闭这个' OR label CONTAINS 'Close this'")).firstMatch.tap()
        XCTAssertTrue(app.buttons["more"].waitForExistence(timeout: 10), "the last one closed: back to the conversation")
    }

    /// The thread's menu opens with one tap; the model sheet's two tabs.
    func testMenuAndSheets() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "thread")
        let more = app.buttons["more"]
        XCTAssertTrue(more.waitForExistence(timeout: 20), "the menu button")
        more.tap()
        sleep(1)
        shot(app, "menu")
        XCTAssertTrue(app.buttons.containing(NSPredicate(format: "label CONTAINS %@", "终端")).firstMatch.exists || app.buttons["Terminal"].exists, "one tap opens the menu")
        app.tap()
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3)).tap()
        sleep(1)
        app.buttons["model"].tap()
        sleep(1)
        shot(app, "sheet-model")
        app.buttons["Agent"].tap()
        sleep(1)
        shot(app, "sheet-agent")
    }

    /// The draft's project: a sheet with a search.
    func testProjectPicker() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        let row = app.buttons["draft-project"]
        XCTAssertTrue(row.waitForExistence(timeout: 20), "the draft's project row")
        row.tap()
        sleep(1)
        shot(app, "project-picker")
    }

    /// Performance on a long thread (TEST_RUNNER_YCODE_PERF_THREAD=<id>; nothing marked seen): the app connected and on
    /// its home first, then the thread opened (debugOpen, once the inbox came): how long till its entries and first item
    /// (the app's own probe); then ten flings up into what was not read yet, the hitches measured, skeletons counted.
    func testPerfOpenScroll() throws {
        guard let id = ProcessInfo.processInfo.environment["YCODE_PERF_THREAD"] else { throw XCTSkip("TEST_RUNNER_YCODE_PERF_THREAD not set") }
        let app = XCUIApplication()
        var env = ["YCODE_OPEN": "thread:" + id, "YCODE_NOLOOK": "1"]
        if let d = ProcessInfo.processInfo.environment["YCODE_DIRECT"] { env["YCODE_DIRECT"] = d }
        if ProcessInfo.processInfo.environment["YCODE_PLAIN"] != nil { env["YCODE_PLAIN"] = "1" }
        app.launchEnvironment = env.merging(["YCODE_VCACHE_WIPE": "1"]) { a, _ in a }   // (the first open cold)
        app.launch()
        let probe = app.otherElements["perf-probe"].exists ? app.otherElements["perf-probe"] : app.descendants(matching: .any)["perf-probe"]
        XCTAssertTrue(probe.waitForExistence(timeout: 40), "the conversation page")
        var label = ""
        for _ in 0..<100 {
            label = probe.label
            if !label.contains("item=-1") && !label.contains("entries=-1") && !label.contains("live=-1") { break }
            usleep(200_000)
        }
        print("perf open: " + label)
        sleep(2)
        shot(app, "perf-open")
        // where the rows are (a blank screen with its rows built: their frames say where they sit)
        let texts = app.staticTexts.allElementsBoundByIndex.prefix(12)
        let window = app.windows.firstMatch.frame
        print("perf frames: window \(window) " + texts.map { "[\($0.frame.origin.y.rounded()),\($0.frame.height.rounded()) \($0.label.prefix(12))]" }.joined(separator: " "))
        if let sv = app.scrollViews.allElementsBoundByIndex.first {
            print("perf scroll: \(sv.frame)")
            let tree = sv.debugDescription.split(separator: "\n").prefix(40).joined(separator: " | ")
            print("perf tree: " + tree)
        }
        let opts = XCTMeasureOptions()
        opts.iterationCount = 1
        measure(metrics: [XCTOSSignpostMetric.scrollDecelerationMetric], options: opts) {
            for _ in 0..<10 { app.swipeDown(velocity: .fast) }
        }
        print("perf scrolled: " + probe.label)
        shot(app, "perf-scrolled")
        // opened again after a restart: what the display cache keeps shows first
        app.terminate()
        app.launchEnvironment = env
        app.launch()
        let probe2 = app.descendants(matching: .any)["perf-probe"]
        XCTAssertTrue(probe2.waitForExistence(timeout: 40), "the conversation page again")
        for _ in 0..<100 {
            label = probe2.label
            if !label.contains("live=-1") { break }
            usleep(200_000)
        }
        print("perf reopen: " + label)
        shot(app, "perf-reopen")
    }

    /// Sub-agents and background tasks (mock Claude): a long background shell -- the bar, the sheet's list, its output,
    /// stop asked twice; then a sub-agent's row opening its own conversation in the sheet.
    func testActivity() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock-claude")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        composer.tap()
        composer.typeText("background long")
        app.buttons["send"].tap()
        let bar = app.buttons["activity-bar"]
        XCTAssertTrue(bar.waitForExistence(timeout: 30), "the activity bar")
        sleep(1)
        shot(app, "act-bar")
        bar.tap()
        sleep(1)
        shot(app, "act-list")
        let task = app.buttons.containing(NSPredicate(format: "label CONTAINS %@", "wait a little")).firstMatch
        XCTAssertTrue(task.waitForExistence(timeout: 10), "the background task in the list")
        task.tap()
        sleep(3)
        shot(app, "act-output")
        let stop = app.buttons["task-stop"]
        XCTAssertTrue(stop.waitForExistence(timeout: 10), "its stop")
        stop.tap()
        shot(app, "act-stop-sure")
        stop.tap()
        sleep(3)
        shot(app, "act-stopped")
        app.swipeDown(velocity: .fast)   // (the sheet down)
        sleep(1)
        let comp2 = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        comp2.tap()
        comp2.typeText("subagent")
        app.buttons["send"].tap()
        let row = app.descendants(matching: .any).matching(identifier: "agent-row").firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 30), "the sub-agent's row")
        sleep(2)
        shot(app, "act-row")
        row.tap()
        sleep(2)
        shot(app, "act-sub")
    }

    /// Translation (mock Claude translates, as the window's self test has it; never a real CLI): a reply translated
    /// under it; a message translated before it went (the computer's switch on), opened; one whose translation fails
    /// (MOCK-FAIL), sent as written. The switch goes back off at the end.
    func testTranslate() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft", settings: #"{"translation.agent": "mock-claude", "translation.send": null}"#)
        pickAgent(app, "mock-claude")
        var composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        composer.tap()
        composer.typeText("echo: Hello there, a reply to translate.")
        app.buttons["send"].tap()
        let tr = app.buttons.matching(identifier: "translate").firstMatch
        XCTAssertTrue(tr.waitForExistence(timeout: 30), "the reply's Translate")
        tr.tap()
        sleep(3)
        shot(app, "tr-reply")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "Hello there")).count >= 2, "the reply and its translation")
        // the switch on (as the settings page would set it), then a message in Chinese
        app.terminate()
        let app2 = launch(open: "thread", settings: #"{"translation.agent": "mock-claude", "translation.send": true}"#)
        sleep(6)
        composer = app2.textViews["composer"].exists ? app2.textViews["composer"] : app2.textFields["composer"]
        composer.tap()
        composer.typeText("echo: 你好，帮我看一下这个文件")
        app2.buttons["send"].tap()
        sleep(5)
        shot(app2, "tr-sent")
        let sent = app2.buttons.matching(identifier: "sent-translation").firstMatch
        if sent.waitForExistence(timeout: 10) { sent.tap(); sleep(1); shot(app2, "tr-sent-open") }
        composer.tap()
        composer.typeText("echo: 这次 MOCK-FAIL 会失败")
        app2.buttons["send"].tap()
        let original = app2.buttons["send-original"]
        XCTAssertTrue(original.waitForExistence(timeout: 30), "the failed one's send as written")
        shot(app2, "tr-failed")
        original.tap()
        sleep(4)
        shot(app2, "tr-original")
        app2.terminate()
        _ = launch(open: "", settings: #"{"translation.send": null}"#)   // (the switch back off)
        sleep(6)
    }

    /// An agent's questions (mock Claude's AskUserQuestion: one choice, then several): the card, one at a time, answered;
    /// the agent gets the answers (its reply says them).
    func testQuestions() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock-claude")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        composer.tap()
        composer.typeText("questions")
        app.buttons["send"].tap()
        let first = app.buttons["question-option-0"]
        XCTAssertTrue(first.waitForExistence(timeout: 30), "the question card")
        shot(app, "q-first")
        first.tap()   // (one choice: on to the next)
        sleep(1)
        shot(app, "q-second")
        app.buttons["question-option-0"].tap()
        app.buttons["question-option-1"].tap()
        let submit = app.buttons["question-submit"]
        XCTAssertTrue(submit.waitForExistence(timeout: 5), "the answer button on the last question")
        submit.tap()
        sleep(4)
        shot(app, "q-answered")
        XCTAssertFalse(app.buttons["question-submit"].exists, "the card gone once answered")
    }

    /// Not reached (a computer that is not there): the bar says so, what is written stays, sending waits.
    func testOffline() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = XCUIApplication()
        app.launchEnvironment = ["YCODE_DIRECT": "127.0.0.1:9:" + String(repeating: "0", count: 64), "YCODE_OPEN": "thread:1"]
        app.launch()
        let bar = app.descendants(matching: .any)["offline-bar"]
        XCTAssertTrue(bar.waitForExistence(timeout: 20), "the offline bar")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        clear(composer)
        composer.typeText("written while away")
        XCTAssertFalse(app.buttons["send"].isEnabled, "send waits for the link")
        shot(app, "offline")
        clear(composer)   // (the draft is kept: it would grow run after run)
    }

    /// What is written and not sent comes back: the thread left and opened again, the app ended and started again.
    func testUnsentKept() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        var app = launch(open: "thread")
        var composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the composer")
        clear(composer)
        composer.typeText("half a thought")
        app.terminate()
        app = launch(open: "thread")
        composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the composer again")
        sleep(2)
        XCTAssertEqual(composer.value as? String, "half a thought", "the unsent text back")
        shot(app, "unsent-back")
        clear(composer)   // (not left for the other tests)
    }

    /// Archived and put off: out of the projects' groups, one row each at the home page's bottom, its list in a sheet,
    /// and back from there.
    func testPutAway() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "")
        let row = app.buttons.matching(identifier: "thread-row").firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 20), "a thread on the home page")
        let title = row.label
        row.press(forDuration: 1.0)
        let archive = app.buttons["归档"].exists ? app.buttons["归档"] : app.buttons["Archive"]
        XCTAssertTrue(archive.waitForExistence(timeout: 5), "the row's menu")
        archive.tap()
        let marked = app.buttons["marked-archived"]
        for _ in 0..<6 where !(marked.exists && marked.isHittable) { app.swipeUp(); sleep(1) }
        XCTAssertTrue(marked.exists, "the archived row at the bottom")
        shot(app, "putaway-home")
        marked.tap()
        let inSheet = app.buttons.matching(NSPredicate(format: "identifier == 'thread-row' AND label == %@", title)).firstMatch
        XCTAssertTrue(inSheet.waitForExistence(timeout: 10), "the archived thread in its list")
        shot(app, "putaway-sheet")
        inSheet.press(forDuration: 1.0)
        let back = app.buttons["取消归档"].exists ? app.buttons["取消归档"] : app.buttons["Unarchive"]
        XCTAssertTrue(back.waitForExistence(timeout: 5), "unarchive in its menu")
        back.tap()
        sleep(2)
        shot(app, "putaway-back")
        (app.buttons["关闭"].exists ? app.buttons["关闭"] : app.buttons["Close"]).tap()
        sleep(1)
        XCTAssertFalse(marked.exists, "nothing archived: no row at the bottom")
    }

    /// "/" at the composer's start: the list (YCode's own and the agent's), filtered as typed; "/rename x" done here.
    func testSlash() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "thread")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the composer")
        composer.tap()
        composer.typeText("/")
        XCTAssertTrue(app.buttons["slash-clear"].waitForExistence(timeout: 10), "the list with YCode's own")
        shot(app, "slash-all")
        composer.typeText("ren")
        let rename = app.buttons["slash-rename"]
        XCTAssertTrue(rename.waitForExistence(timeout: 5), "filtered to rename")
        XCTAssertFalse(app.buttons["slash-clear"].exists, "the rest filtered out")
        rename.tap()
        XCTAssertEqual(composer.value as? String, "/rename ", "filled in")
        XCTAssertFalse(rename.exists, "the list gone after the word")
        composer.typeText("Renamed by slash")
        app.buttons["send"].tap()
        XCTAssertTrue(app.staticTexts["Renamed by slash"].waitForExistence(timeout: 10), "the thread renamed")
        shot(app, "slash-renamed")
    }

    /// "@" and a few letters: the folder's files matching, a tap puts the path in.
    func testMention() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "thread")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the composer")
        composer.tap()
        composer.typeText("look at @mock")
        let row = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'mention-'")).firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 10), "files matching")
        shot(app, "mention")
        let path = String(row.identifier.dropFirst("mention-".count))
        row.tap()
        XCTAssertEqual(composer.value as? String, "look at @" + path + " ", "the path put in")
        XCTAssertFalse(row.exists, "the list gone")
        composer.press(forDuration: 1.2)
        if app.menuItems["全选"].exists { app.menuItems["全选"].tap() } else if app.menuItems["Select All"].exists { app.menuItems["Select All"].tap() }
        composer.typeText(XCUIKeyboardKey.delete.rawValue)
    }

    /// A sub-agent's tool waits for an answer (asked in the main session): the activity sheet and the sub-agent's own
    /// conversation say so; a tap goes back to the main conversation's card.
    func testSubagentWaits() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock-claude")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        composer.tap()
        composer.typeText("subagent asks")
        app.buttons["send"].tap()
        let bar = app.buttons["activity-bar"]
        XCTAssertTrue(bar.waitForExistence(timeout: 30), "the activity bar")
        sleep(2)
        bar.tap()
        let waits = app.buttons["parent-waits"]
        XCTAssertTrue(waits.waitForExistence(timeout: 10), "the notice in the sheet")
        shot(app, "subwait-list")
        let sub = app.buttons.containing(NSPredicate(format: "label CONTAINS %@", "write a note")).firstMatch
        XCTAssertTrue(sub.waitForExistence(timeout: 10), "the sub-agent in the list")
        sub.tap()
        XCTAssertTrue(app.buttons["parent-waits"].waitForExistence(timeout: 10), "the notice in its conversation")
        shot(app, "subwait-sub")
        app.buttons["parent-waits"].tap()
        let allow = app.buttons["ask-allow"]
        XCTAssertTrue(allow.waitForExistence(timeout: 10), "back at the main conversation's card")
        shot(app, "subwait-card")
        allow.tap()
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "sub-agent is done")).firstMatch.waitForExistence(timeout: 20), "answered: it goes on")
    }

    /// YCode's own tools (plan 25 step 6): a conversation sent out is a card, a row about it goes to it, the request to
    /// write to it lists what is sent; its report is a card too, whose head goes to it; from there back to the first.
    func testOwnTools() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft", stall: 3)   // (the conversation it sends out is there with it: not the one to open)
        pickAgent(app, "mock-claude")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        composer.tap()
        composer.typeText("phone own tools")
        app.buttons["send"].tap()
        let rows = app.descendants(matching: .any)["ask-own"].firstMatch
        XCTAssertTrue(rows.waitForExistence(timeout: 40), "the request's own rows")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "Say what it returns")).firstMatch.exists, "the whole message")
        shot(app, "own-ask")
        app.buttons["ask-allow"].tap()
        let head = app.buttons["card-head"].firstMatch
        XCTAssertTrue(head.waitForExistence(timeout: 40), "its report, a card")
        sleep(2)
        shot(app, "own-report")
        let card = app.buttons["own-card"].firstMatch
        for _ in 0..<6 where !(card.exists && card.isHittable) { app.swipeDown(); usleep(600_000) }
        XCTAssertTrue(card.exists, "the conversation sent out, a card")
        shot(app, "own-card")
        card.tap()
        let task = app.buttons["card-head"].firstMatch   // (its own page: the task it was given, from the first)
        XCTAssertTrue(task.waitForExistence(timeout: 20), "in it")
        sleep(1)
        shot(app, "own-there")
        for _ in 0..<6 where !(task.exists && task.isHittable) { app.swipeDown(); usleep(600_000) }
        task.tap()   // (back to the one that sent it: not a third page on top)
        XCTAssertTrue(app.buttons["own-card"].firstMatch.waitForExistence(timeout: 20), "back at the first")
        let run = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@ OR label CONTAINS %@", "3 个工具", "3 tools")).firstMatch   // (the turn's calls, folded)
        for _ in 0..<6 where !(run.exists && run.isHittable) { app.swipeDown(); usleep(600_000) }
        run.tap()
        let row = app.descendants(matching: .any)["own-row"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 10), "a row about it")
        let list = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@ OR label CONTAINS %@", "列出", "isted")).firstMatch
        XCTAssertTrue(list.exists, "the list's row")
        list.tap()
        sleep(1)
        shot(app, "own-row")
        row.tap()
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "quick rich markdown")).firstMatch.waitForExistence(timeout: 20), "the row goes to it")
        shot(app, "own-row-there")
    }

    /// Put away past the grace (the link let go while in the background) and back: the page as it was at once, the link
    /// up again by itself, sending works. (YCODE_AWAY: seconds away, 45 by default; on the phone too.)
    func testBackground() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "thread")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the composer")
        let away = UInt32(ProcessInfo.processInfo.environment["YCODE_AWAY"] ?? "") ?? 45
        XCUIDevice.shared.press(.home)
        sleep(away)
        app.activate()
        XCTAssertTrue(composer.waitForExistence(timeout: 3), "the page as it was")
        shot(app, "back-at-once")
        let bar = app.descendants(matching: .any)["offline-bar"]
        let up = NSPredicate(format: "exists == false")
        expectation(for: up, evaluatedWith: bar)
        waitForExpectations(timeout: 20)
        clear(composer)
        composer.typeText("after the background")
        XCTAssertTrue(app.buttons["send"].isEnabled, "the link up again")
        app.buttons["send"].tap()
        XCTAssertTrue(app.staticTexts["after the background"].waitForExistence(timeout: 15), "sent")
        shot(app, "back-sent")
    }

    /// A project added from the phone: the computer's folders walked, the trust asked, the project there after. (It starts
    /// in a scratch folder of the test host, YCODE_BROWSE, the host's home never added; a second run finds it a project
    /// already and opens it.)
    func testAddProject() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        guard let scratch = ProcessInfo.processInfo.environment["YCODE_SCRATCH"] else { throw XCTSkip("YCODE_SCRATCH (the host's scratch folder) not set") }
        let app = XCUIApplication()
        app.launchEnvironment = ["YCODE_DIRECT": ProcessInfo.processInfo.environment["YCODE_DIRECT"] ?? "", "YCODE_BROWSE": scratch + "/addme"]
        app.launch()
        app.tabBars.buttons.element(boundBy: 1).tap()
        let add = app.buttons["project-add"]
        XCTAssertTrue(add.waitForExistence(timeout: 20), "the add button")
        add.tap()
        let dir = app.staticTexts["browse-dir"]
        XCTAssertTrue(dir.waitForExistence(timeout: 10), "the folder shown")
        let first = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'browse-' AND NOT identifier IN {'browse-up','browse-add','browse-dir'}")).firstMatch
        XCTAssertTrue(first.waitForExistence(timeout: 10), "its folders")
        shot(app, "browse-home")
        let before = dir.label
        first.tap()
        let moved = NSPredicate(format: "label != %@", before)
        expectation(for: moved, evaluatedWith: dir)
        waitForExpectations(timeout: 10)
        XCTAssertTrue(app.buttons["browse-up"].exists, "up a folder")
        app.buttons["browse-up"].tap()
        expectation(for: NSPredicate(format: "label == %@", before), evaluatedWith: dir)
        waitForExpectations(timeout: 10)
        app.buttons["browse-add"].tap()
        let trust = app.alerts.firstMatch
        if trust.waitForExistence(timeout: 5) {
            shot(app, "browse-trust")
            trust.buttons.element(boundBy: 1).tap()   // (trust and add)
            XCTAssertTrue(app.staticTexts["addme"].waitForExistence(timeout: 15), "the project listed")
            shot(app, "browse-added")
        } else {
            XCTAssertFalse(app.buttons["browse-add"].exists, "a project already: opened")
        }
    }

    /// Back to here: a new thread of two turns, the second message's menu, "keep the files": one turn left, the message
    /// back in the composer.
    func testBackHere() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock-claude")
        let composer = { app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"] }
        composer().tap()
        composer().typeText("first turn")
        app.buttons["send"].tap()
        XCTAssertTrue(app.buttons["send"].waitForExistence(timeout: 30), "the thread's composer")
        sleep(4)
        composer().tap()
        composer().typeText("second turn")
        app.buttons["send"].tap()
        let second = app.staticTexts["second turn"]
        XCTAssertTrue(second.waitForExistence(timeout: 20), "the second message")
        sleep(4)   // (its turn over: going back is offered when it is not running)
        second.press(forDuration: 1.0)
        let back = app.buttons["回到这里"].exists ? app.buttons["回到这里"] : app.buttons["Back to here"]
        XCTAssertTrue(back.waitForExistence(timeout: 5), "back to here in its menu")
        shot(app, "back-menu")
        back.tap()
        let keep = app.buttons["保留文件"].exists ? app.buttons["保留文件"] : app.buttons["Keep the files"]
        XCTAssertTrue(keep.waitForExistence(timeout: 5), "the confirm")
        shot(app, "back-confirm")
        keep.tap()
        let gone = NSPredicate(format: "exists == false")
        expectation(for: gone, evaluatedWith: app.staticTexts["second turn"])
        waitForExpectations(timeout: 20)
        XCTAssertEqual(composer().value as? String, "second turn", "the message back in the composer")
        XCTAssertTrue(app.staticTexts["first turn"].exists, "the first turn stays")
        shot(app, "back-done")
    }

    /// The simple editor: a file's preview, edit, a line written, saved (on the computer's disk after); then changed on the
    /// computer while edited: saving asks first. (YCODE_SCRATCH: the test host's folders, each project with an edit-me.c.)
    func testEdit() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        guard let scratch = ProcessInfo.processInfo.environment["YCODE_SCRATCH"] else { throw XCTSkip("YCODE_SCRATCH not set") }
        let files = ["proj", "proj2", "addme"].map { scratch + "/" + $0 + "/edit-me.c" }
        let start = "int main(void) {\n    return 0;\n}\n"
        for f in files { try start.write(toFile: f, atomically: true, encoding: .utf8) }
        let app = launch(open: "preview:edit-me.c")
        let edit = app.buttons["edit"]
        XCTAssertTrue(edit.waitForExistence(timeout: 20), "edit on the preview")
        edit.tap()
        let editor = app.textViews["editor"]
        XCTAssertTrue(editor.waitForExistence(timeout: 10), "the editor")
        sleep(1)
        shot(app, "edit-open")
        editor.tap()
        editor.typeText("// from the phone\n")
        sleep(1)
        shot(app, "edit-typed")
        app.buttons["save"].tap()
        let saved = NSPredicate { _, _ in files.contains { ((try? String(contentsOfFile: $0, encoding: .utf8)) ?? "").contains("// from the phone") } }
        expectation(for: saved, evaluatedWith: nil)
        waitForExpectations(timeout: 15)
        XCTAssertFalse(app.buttons["save"].isEnabled, "nothing to save after")
        // changed on the computer while edited here
        editor.typeText("// second\n")
        let target = files.first { ((try? String(contentsOfFile: $0, encoding: .utf8)) ?? "").contains("// from the phone") }!
        try "changed on the computer\n".write(toFile: target, atomically: true, encoding: .utf8)
        sleep(3)
        app.buttons["save"].tap()
        let alert = app.alerts.firstMatch
        XCTAssertTrue(alert.waitForExistence(timeout: 5), "asked before saving over it")
        shot(app, "edit-conflict")
        alert.buttons.element(boundBy: alert.buttons.count - 1).tap()   // (cancel)
        try start.write(toFile: target, atomically: true, encoding: .utf8)
    }

    /// The home page's search: every project's threads by their words, the archived too.
    func testSearchThreads() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "")
        let row = app.buttons.matching(identifier: "thread-row").firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 20), "the home page")
        app.swipeDown()   // (the search field shown)
        let field = app.searchFields.firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 5), "the search field")
        field.tap()
        field.typeText("paced tools")
        let found = app.buttons.matching(NSPredicate(format: "identifier == 'thread-row' AND label CONTAINS %@", "paced tools")).firstMatch
        XCTAssertTrue(found.waitForExistence(timeout: 10), "a match")
        XCTAssertFalse(app.buttons.matching(NSPredicate(format: "identifier == 'thread-row' AND label CONTAINS %@", "questions")).firstMatch.exists, "the rest not")
        shot(app, "search")
        field.typeText("zzzz no such")
        XCTAssertTrue(app.staticTexts["没有匹配的会话。"].waitForExistence(timeout: 5) || app.staticTexts["No thread matches."].exists, "none")
    }

    /// A picture's preview: decoded on the computer, shown here. (Each test project has a pic.png.)
    func testImagePreview() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "preview:pic.png")
        XCTAssertTrue(app.images["image"].waitForExistence(timeout: 20), "the picture")
        sleep(1)
        shot(app, "image-preview")
    }

    /// A text file over 1 MB: its start shown, how large it is said. (Each test project has a big.log of 2 MB.)
    func testLargePreview() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "preview:big.log")
        XCTAssertTrue(app.staticTexts["large-head"].waitForExistence(timeout: 20), "its start")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "line 1 of a big log")).firstMatch.waitForExistence(timeout: 20), "the first line")
        shot(app, "large-preview")
    }

    /// A thread in a worktree: made (the banner while it is), its menu's worktree part, deleted with it (what goes said).
    func testWorktree() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock-claude")
        let wt = app.switches.firstMatch
        XCTAssertTrue(wt.waitForExistence(timeout: 10), "the worktree switch")
        if (wt.value as? String) != "1" { wt.coordinate(withNormalizedOffset: CGVector(dx: 0.9, dy: 0.5)).tap() }
        XCTAssertEqual(wt.value as? String, "1", "in a worktree")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        composer.tap()
        composer.typeText("in a worktree")
        app.buttons["send"].tap()
        XCTAssertTrue(app.staticTexts["in a worktree"].waitForExistence(timeout: 30), "the thread")
        sleep(5)
        let more = app.buttons["more"]
        XCTAssertTrue(more.waitForExistence(timeout: 10), "its menu")
        more.tap()
        let apply = app.buttons["应用到项目目录"].exists ? app.buttons["应用到项目目录"] : app.buttons["Apply to the project's folder"]
        XCTAssertTrue(apply.waitForExistence(timeout: 5), "the worktree part of the menu")
        shot(app, "wt-menu")
        let del = app.buttons["删除会话"].exists ? app.buttons["删除会话"] : app.buttons["Delete thread"]
        del.tap()
        let ok = app.buttons["delete-ok"]
        XCTAssertTrue(ok.waitForExistence(timeout: 5), "the delete sheet")
        XCTAssertTrue(app.switches["delete-wt"].waitForExistence(timeout: 10), "its worktree can go with it")
        shot(app, "wt-delete")
        ok.tap()
        XCTAssertTrue(app.buttons.matching(identifier: "thread-row").firstMatch.waitForExistence(timeout: 10), "back on the list")
        XCTAssertFalse(app.buttons.matching(NSPredicate(format: "identifier == 'thread-row' AND label CONTAINS %@", "in a worktree")).firstMatch.exists, "gone")
    }

    /// Another agent with one of its models in one step: the thread's model sheet, the Agent tab, an agent, its model.
    func testAgentWithModel() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "thread")
        let model = app.buttons["model"]
        XCTAssertTrue(model.waitForExistence(timeout: 20), "the model button")
        model.tap()
        app.buttons["Agent"].tap()
        let other = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'agent-mock' AND identifier != 'agent-mock-claude'")).firstMatch
        for _ in 0..<3 where !other.waitForExistence(timeout: 3) { app.swipeUp() }   // (below the computer's real ones, when it has many)
        XCTAssertTrue(other.waitForExistence(timeout: 10), "another agent")
        other.tap()
        let def = app.buttons["agent-model-default"]
        XCTAssertTrue(def.waitForExistence(timeout: 10), "its models")
        sleep(1)
        shot(app, "agent-models")
        let first = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'agent-model-' AND identifier != 'agent-model-default'")).firstMatch
        (first.exists ? first : def).tap()
        XCTAssertTrue(app.buttons["model"].waitForExistence(timeout: 10), "back at the conversation")
        let label = NSPredicate(format: "label CONTAINS %@", "Mock agent")
        expectation(for: label, evaluatedWith: app.buttons["model"])
        waitForExpectations(timeout: 10)   // (the next message's agent shown on the button)
        shot(app, "agent-switched")
        app.buttons["model"].tap()   // (back to its own agent: the switch undone)
        app.buttons["Agent"].tap()
        let mine = app.buttons["agent-mock-claude"]
        XCTAssertTrue(mine.waitForExistence(timeout: 5), "its own agent, to undo it")
        mine.tap()
        expectation(for: NSPredicate(format: "NOT (label CONTAINS %@)", "Mock agent"), evaluatedWith: app.buttons["model"])
        waitForExpectations(timeout: 10)
    }

    /// Usage on the computer, read only: Settings, Usage, the week's totals; today.
    func testUsage() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "")
        app.tabBars.buttons.element(boundBy: 2).tap()
        let row = app.buttons["usage"]
        for _ in 0..<4 where !(row.exists && row.isHittable) { app.swipeUp(); sleep(1) }
        XCTAssertTrue(row.waitForExistence(timeout: 20), "usage in Settings")
        row.tap()
        let tokens = app.staticTexts["Token"].exists ? app.staticTexts["Token"] : app.staticTexts["Tokens"]
        XCTAssertTrue(tokens.waitForExistence(timeout: 20), "its totals")
        shot(app, "usage-week")
        (app.buttons["今天"].exists ? app.buttons["今天"] : app.buttons["Today"]).tap()
        sleep(2)
        shot(app, "usage-day")
        // the home page after it: its link said (path and round trip), a thread opens
        app.navigationBars.buttons.element(boundBy: 0).tap()
        app.tabBars.buttons.element(boundBy: 0).tap()
        let q = app.descendants(matching: .any)["link-quality"].firstMatch   // (the card's head is a menu: a button that says it)
        XCTAssertTrue(q.waitForExistence(timeout: 10), "the link line")
        XCTAssertTrue(q.label.contains("ms"), "its round trip: \(q.label)")
        app.buttons.matching(identifier: "thread-row").firstMatch.tap()
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "a thread opens after Usage")
    }

    /// The wide layout (an iPad): the list on the left, a thread opened beside it, both there; turned to landscape and
    /// back. (Skipped on a phone's width.)
    func testSplit() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "")
        guard app.segmentedControls["split-tabs"].waitForExistence(timeout: 20) else { throw XCTSkip("not the wide layout here") }
        XCUIDevice.shared.orientation = .landscapeLeft
        let row = app.buttons.matching(identifier: "thread-row").firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 20), "the list")
        shot(app, "split-empty")
        row.tap()
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the thread beside it")
        XCTAssertTrue(row.exists, "the list still there")
        sleep(1)
        shot(app, "split-landscape")
        XCUIDevice.shared.orientation = .portrait
        sleep(2)
        shot(app, "split-portrait")
        app.segmentedControls["split-tabs"].buttons.element(boundBy: 1).tap()
        sleep(1)
        shot(app, "split-projects")
        // Settings' Usage, then back to the home page: a thread still opens beside it (it once took over the detail column)
        app.segmentedControls["split-tabs"].buttons.element(boundBy: 2).tap()
        let usage = app.buttons["usage"]
        for _ in 0..<4 where !(usage.exists && usage.isHittable) { app.swipeUp(); sleep(1) }
        XCTAssertTrue(usage.waitForExistence(timeout: 10), "usage in Settings")
        usage.tap()
        sleep(2)
        shot(app, "split-usage")
        app.segmentedControls["split-tabs"].buttons.element(boundBy: 0).tap()
        let row2 = app.buttons.matching(identifier: "thread-row").element(boundBy: 1)
        XCTAssertTrue(row2.waitForExistence(timeout: 10), "the list again")
        row2.tap()
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "a thread opens after Usage")
        shot(app, "split-after-usage")
    }

    /// VoiceOver: the system's audit (every control described, hit areas) on the home page and in a conversation.
    func testAccessibility() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "")
        XCTAssertTrue(app.buttons.matching(identifier: "thread-row").firstMatch.waitForExistence(timeout: 20), "the home page")
        try app.performAccessibilityAudit(for: [.sufficientElementDescription, .hitRegion]) { issue in
            if issue.auditType == .hitRegion, issue.element?.elementType == .staticText { return true }
            print("a11y home: \(issue.auditType) \(issue.compactDescription) \(issue.element?.debugDescription.prefix(160) ?? "")")
            return false
        }
        app.buttons.matching(identifier: "thread-row").firstMatch.tap()
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "a conversation")
        sleep(2)
        try app.performAccessibilityAudit(for: [.sufficientElementDescription, .hitRegion]) { issue in
            if issue.auditType == .hitRegion, issue.element?.elementType == .staticText { return true }   // (text, not a target)
            if issue.auditType == .hitRegion, (issue.element?.frame.height ?? 0) >= 30 { return true }       // (the composer's row: 30 points, as the system's)
            print("a11y thread: \(issue.auditType) \(issue.compactDescription) \(issue.element?.debugDescription.prefix(160) ?? "")")
            return false
        }
    }

    /// The keyboard goes away: the composer's key over it, a tap on the conversation; the terminal's key in its bar, and
    /// its last line above the keyboard, not under it.
    func testKeyboard() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "thread")
        XCTAssertTrue(app.buttons["more"].waitForExistence(timeout: 20), "the conversation")   // (which kind of field the composer is, is known once it is there)
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the composer")
        composer.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5), "the keyboard up")
        let hide = app.buttons["hide-keyboard"]
        XCTAssertTrue(hide.waitForExistence(timeout: 5), "the key to put it away")
        shot(app, "kb-composer")
        keysFree(app, "a conversation")
        if !hide.exists { composer.tap() }   // (the sheet may have taken the keyboard with it)
        XCTAssertTrue(hide.waitForExistence(timeout: 5), "the key again")
        hide.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForNonExistence(timeout: 5), "put away by its key")
        composer.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5), "up again")
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.15)).tap()   // (beside the words: a card there would open)
        XCTAssertTrue(app.keyboards.firstMatch.waitForNonExistence(timeout: 5), "put away by a tap on the conversation")
        // the terminal
        app.buttons["more"].tap()
        (app.buttons["终端"].exists ? app.buttons["终端"] : app.buttons["Terminal"]).tap()
        let key = app.buttons["term-keyboard"]
        XCTAssertTrue(key.waitForExistence(timeout: 10), "the terminal's keyboard key")
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 10), "its keyboard up")
        sleep(2)
        let kbTop = app.keyboards.firstMatch.frame.minY
        let term = app.otherElements.containing(.any, identifier: "term-keyboard").firstMatch
        _ = term
        shot(app, "kb-terminal")
        key.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForNonExistence(timeout: 5), "put away by its key")
        XCTAssertGreaterThan(kbTop, 100, "(the keyboard was where it is)")
        shot(app, "kb-terminal-down")
        key.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5), "up again by its key")
        // a new thread: its keyboard comes up by itself
        app.terminate()
        let draft = launch(open: "draft")
        XCTAssertTrue(draft.buttons["model"].waitForExistence(timeout: 20), "the draft")
        keysFree(draft, "a draft")
        shot(draft, "kb-draft")
    }

    func testDraftPermissionAnswer() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
        pickAgent(app, "mock")
        let composer = app.textViews["composer"].exists ? app.textViews["composer"] : app.textFields["composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20), "the draft's composer")
        composer.tap()
        composer.typeText("hello from the ui test")
        shot(app, "draft-typed")
        app.buttons["send"].tap()
        let allow = app.buttons["ask-allow"]
        XCTAssertTrue(allow.waitForExistence(timeout: 30), "the permission request on the new thread")
        shot(app, "asked")
        allow.tap()
        let done = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "Done. I")).firstMatch
        XCTAssertTrue(done.waitForExistence(timeout: 30), "the streamed answer")
        shot(app, "answered")
    }
}
