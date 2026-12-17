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

    func testDraftPermissionAnswer() throws {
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
