// The iOS app against a real host with the mock agent (plan 17 step 5; docs/mobile.md "iOS 的测试"): what a person does
// first -- a new thread from a draft, its permission answered, the answer read.
//   TEST_RUNNER_YCODE_DIRECT=127.0.0.1:<port>:<key> xcodebuild test -scheme YCode -destination 'platform=iOS Simulator,...'
import XCTest

final class YCodeUITests: XCTestCase {
    func launch(open: String) -> XCUIApplication {
        let app = XCUIApplication()
        guard let direct = ProcessInfo.processInfo.environment["YCODE_DIRECT"] else { XCTFail("YCODE_DIRECT (a test host) is not set"); return app }
        app.launchEnvironment = ["YCODE_DIRECT": direct, "YCODE_OPEN": open]
        app.launch()
        return app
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

    func testDraftPermissionAnswer() throws {
        guard ProcessInfo.processInfo.environment["YCODE_SHOTS"] == nil else { throw XCTSkip("device shots run") }
        let app = launch(open: "draft")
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
