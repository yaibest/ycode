// The computer's remote desktop and files on the phone (docs/mobile.md "远程桌面和文件"), against the computers of
// tests/phone-desk.sh (TEST_RUNNER_YCODE_DESK_ON, _OFF, _VIEW: host:port:key; _FOLDER: the first one's, with hello.txt in
// it). What they were told and what lies in the folder afterwards is the script's to look at.
import XCTest

final class DeskUITests: XCTestCase {
    private let env = ProcessInfo.processInfo.environment
    private let app = XCUIApplication()

    override func setUp() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = env["YCODE_DESK_WIDE"] == nil ? .portrait : .landscapeLeft     // (TEST_RUNNER_YCODE_DESK_WIDE=1)
    }

    private func launch(_ which: String, open: String = "", zh: Bool = true, dark: Bool = false, sound: Bool = false) throws {
        guard let direct = env["YCODE_DESK_" + which] else { throw XCTSkip("the computers of tests/phone-desk.sh are not there") }
        app.launchEnvironment = ["YCODE_DIRECT": direct, "YCODE_OPEN": open, "YCODE_DESK_FOLDER": env["YCODE_DESK_FOLDER"] ?? "/nonexistent",
                                 "YCODE_DESK_SOUND": sound ? "1" : "0"]     // (what plays when an app is ended may stay with the Mac's coreaudiod, until no test starts)
        app.launchArguments = ["-AppleLanguages", zh ? "(zh-Hans)" : "(en)", "-theme", dark ? "dark" : "light", "-desk-touch-direct", "NO", "-desk-board", "0"]
        app.launch()
    }
    private func any(_ id: String) -> XCUIElement { app.descendants(matching: .any)[id].firstMatch }
    @discardableResult private func wait(_ e: XCUIElement, _ s: TimeInterval = 25) -> XCUIElement {
        if !e.waitForExistence(timeout: s) { shot("failed"); XCTFail("not there: \(e)") }
        return e
    }
    private func gone(_ e: XCUIElement, _ s: TimeInterval = 15) { XCTAssertTrue(e.waitForNonExistence(timeout: s), "\(e) still there") }
    private func shot(_ name: String) {
        let a = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        a.name = name
        a.lifetime = .keepAlways
        add(a)
    }
    /// The home page linked: its card says so, and its two ways in are there.
    private func home() {
        wait(app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS '已连接' OR label CONTAINS 'Connected'")).firstMatch, 30)     // (the card's menu says it, one element)
        wait(any("desk-open"))
    }

    /// The bar's, or in the panel where there is no bar (a wide one).
    private func keyboard() {
        if !app.buttons["键盘"].firstMatch.exists { any("desk-menu").tap() }
        wait(app.buttons["键盘"].firstMatch).tap()
    }
    /// The tab at the bottom, or the side's part of it on an iPad.
    private func settings() {
        let tab = app.tabBars.buttons.element(boundBy: 2)
        if tab.exists { tab.tap(); return }
        let part = app.segmentedControls.buttons.element(boundBy: 2)
        if part.exists { part.tap() } else { wait(app.buttons.matching(NSPredicate(format: "label == '设置' OR label == 'Settings'")).firstMatch).tap() }
    }

    /// The picture, a click, typing, the panel, the files from it, and out again with the link as it was.
    func testPicture() throws {
        try launch("ON")
        home()
        sleep(1)
        shot("home")
        any("desk-open").tap()
        wait(any("desk-menu"))
        XCTAssertTrue(app.staticTexts["desk-title"].waitForNonExistence(timeout: 10))
        any("screen").coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.7)).tap()     // (on the pad: a click)
        sleep(1)
        shot("picture")
        keyboard()
        wait(any("board-1"))
        sleep(1)
        shot("typing")
        any("board-2").tap()     // (the computer's keys: the phone's own keyboard stays away in a simulator with a real one)
        wait(any("pad-0b")).tap()
        shot("keys")
        any("board-1").tap()
        wait(any("shortcut-0"))
        shot("shortcuts")
        any("key-hide").tap()
        wait(any("desk-menu")).tap()
        wait(any("desk-panel"))
        sleep(1)
        shot("panel")

        // away and back: the picture goes on
        XCUIDevice.shared.press(.home)
        sleep(4)
        app.activate()
        wait(any("desk-panel"))
        gone(app.staticTexts["desk-title"], 20)

        app.buttons["文件"].firstMatch.tap()
        wait(any("entry-hello.txt"))
        shot("files")
        any("close-tool").tap()
        wait(any("desk-menu")).tap()
        wait(app.buttons["断开"].firstMatch).tap()
        gone(any("desk-menu"))
        home()
    }
    /// With the sound's player running: ended before the app is. (The computer here is a Mac, whose sound does not come yet:
    /// the panel says so in place of the button.)
    func testSound() throws {
        try launch("ON", sound: true)
        home()
        any("desk-open").tap()
        wait(any("desk-menu")).tap()
        wait(any("desk-panel"))
        XCTAssertFalse(app.buttons["声音"].exists)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'Mac 的声音'")).firstMatch.exists)
        wait(app.buttons["断开"].firstMatch).tap()
        gone(any("desk-menu"))
        home()
        sleep(1)
        app.terminate()
    }
    /// Out of the folder of that name. (Before iOS 26 the button has the folder's name it leads to, and no id: the bar's first.)
    private func back(_ name: String) {
        let bar = app.navigationBars[name], named = bar.buttons["BackButton"].firstMatch
        (named.exists ? named : bar.buttons.element(boundBy: 0)).tap()
    }
    private func folder(_ name: String) {
        wait(any("folder-menu")).tap()
        wait(app.buttons["新建文件夹"].firstMatch).tap()
        wait(app.alerts.textFields.firstMatch).typeText(name)
        app.alerts.buttons["好"].tap()
    }
    /// The connection breaks while the picture is there: a new grant is asked for by itself, and it goes on.
    func testCut() throws {
        try launch("ON")
        home()
        any("desk-files").tap()
        wait(any("entry-hello.txt"))
        folder("cut")     // (the script ends the computer's half of it)
        wait(app.staticTexts["desk-title"], 30)
        shot("lost")
        gone(app.staticTexts["desk-title"], 45)
        XCTAssertFalse(app.staticTexts["desk-no"].exists)
        folder("after the cut")
        wait(any("entry-after the cut"))
        any("close-tool").tap()
        home()
    }
    /// The files by themselves: a folder made, a photo sent into it, one got, with its progress.
    func testFiles() throws {
        try launch("ON")
        home()
        any("desk-files").tap()
        wait(any("entry-hello.txt"))
        folder("from the phone")
        wait(any("entry-from the phone"))
        sleep(1)
        any("entry-from the phone").tap()
        gone(any("entry-hello.txt"), 10)
        wait(any("folder-menu")).tap()
        wait(app.buttons["从相册选"].firstMatch).tap()
        let photo = app.images.matching(NSPredicate(format: "identifier BEGINSWITH 'PXGGridLayout'")).element(boundBy: 1)     // (the system's own page)
        wait(photo)
        sleep(2)     // (its sheet still comes up)
        photo.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.5)).tap()
        wait(app.navigationBars.buttons["Add"].firstMatch).tap()
        wait(app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'entry-'")).firstMatch, 40)
        shot("sent")
        back("from the phone")
        wait(any("entry-large.bin")).tap()
        wait(app.buttons["下载到手机"].firstMatch).tap()
        wait(any("transfers")).tap()
        shot("moving")
        wait(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH '完成'")).firstMatch, 240)     // (200 MB, on a busy machine)
        shot("transfers")
        app.navigationBars.buttons["完成"].firstMatch.tap()
        XCTAssertFalse(any("screen").exists)
        any("close-tool").tap()
        home()
    }
    /// The folders' page: into one and back, a file's menu, the menu of a long touch, some chosen and got at once.
    func testFolders() throws {
        try launch("ON")
        home()
        any("desk-files").tap()
        wait(any("entry-Pictures")).tap()
        wait(any("entry-one.txt"))
        XCTAssertFalse(any("entry-hello.txt").exists)
        back("Pictures")
        wait(any("entry-hello.txt")).tap()
        wait(app.buttons["重命名"].firstMatch)
        XCTAssertTrue(app.buttons["移到废纸篓"].firstMatch.exists)
        app.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.95)).tap()     // (away with it)
        gone(app.buttons["重命名"].firstMatch)
        any("entry-Pictures").press(forDuration: 1.2)
        wait(app.buttons["重命名"].firstMatch).tap()
        wait(app.alerts.textFields.firstMatch)
        app.alerts.buttons["取消"].tap()

        wait(any("folder-menu")).tap()
        wait(app.buttons["选择"].firstMatch).tap()
        wait(app.navigationBars["已选 0 项"])
        any("entry-Pictures").tap()     // (chosen, not gone into)
        any("entry-hello.txt").tap()
        wait(app.navigationBars["已选 2 项"])
        shot("chosen")
        any("entry-hello.txt").tap()
        wait(app.navigationBars["已选 1 项"])
        any("entry-hello.txt").tap()
        app.buttons["下载到手机"].firstMatch.tap()
        wait(any("folder-menu"))
        wait(any("entry-Pictures")).tap()     // (and links again)
        wait(any("entry-one.txt"))
        any("transfers").tap()
        let again = app.buttons["替换"].firstMatch     // (what a run before this one got is still on the phone: asked about)
        if again.waitForExistence(timeout: 2) { again.tap() }
        wait(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH '完成'")).firstMatch, 20)
        app.navigationBars.buttons["完成"].firstMatch.tap()
        any("close-tool").tap()
        home()
    }
    /// A computer that does not allow it: said before anything opens, with what to do; the same on its page.
    func testOff() throws {
        try launch("OFF")
        home()
        sleep(2)     // (what it can is known a moment after the link)
        any("desk-open").tap()
        wait(app.alerts.firstMatch)
        XCTAssertTrue(app.alerts.staticTexts.matching(NSPredicate(format: "label CONTAINS '允许远程桌面'")).firstMatch.exists)
        shot("off")
        app.alerts.buttons["好"].tap()
        settings()
        wait(any("computer-info"))
        let row = app.cells.containing(NSPredicate(format: "label CONTAINS '已连接'")).firstMatch     // (others stay from the runs before: the linked one)
        let list = app.coordinate(withNormalizedOffset: .init(dx: 0.12, dy: 0.75)), up = app.coordinate(withNormalizedOffset: .init(dx: 0.12, dy: 0.35))
        for _ in 0..<40 where !row.exists || !row.isHittable { list.press(forDuration: 0.02, thenDragTo: up) }     // (many runs, many of them; an iPad has the list on the left)
        wait(row).buttons["computer-info"].firstMatch.tap()
        wait(any("computer-link"))
        shot("computer-off")
    }
    /// Only let to look: the picture without what works it, and no files.
    func testView() throws {
        try launch("VIEW")
        home()
        let looks = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS '只能看'")).firstMatch
        if !looks.waitForExistence(timeout: 4) {     // (the script takes its grade down once it is seen: told with the next link)
            app.terminate()
            try launch("VIEW")
            home()
            wait(looks)
        }
        any("desk-open").tap()
        wait(any("desk-menu"))
        XCTAssertFalse(app.buttons["键盘"].exists)
        XCTAssertFalse(any("mouse-left").exists)
        any("screen").coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.3)).tap()
        any("desk-menu").tap()
        wait(any("desk-panel"))
        sleep(1)
        shot("view-only")
        app.buttons["文件"].firstMatch.tap()
        wait(app.alerts.firstMatch)
        shot("view-only-files")
        app.alerts.buttons["好"].tap()
        wait(any("desk-menu")).tap()
        app.buttons["断开"].firstMatch.tap()
        home()
        any("desk-files").tap()
        wait(app.alerts.firstMatch)
    }
    /// The same pages in English and dark.
    func testEnglishDark() throws {
        try launch("ON", zh: false, dark: true)
        home()
        sleep(1)
        shot("home-en-dark")
        any("desk-open").tap()
        wait(any("desk-menu")).tap()
        wait(any("desk-panel"))
        sleep(1)
        shot("panel-en-dark")
        app.buttons["Files"].firstMatch.tap()
        wait(any("entry-hello.txt"))
        sleep(1)
        shot("files-en-dark")
        any("close-tool").tap()
        wait(any("desk-menu")).tap()
        app.buttons["Disconnect"].firstMatch.tap()
        home()
        settings()
        wait(any("computer-info"))
        shot("settings-en-dark")
    }
}
