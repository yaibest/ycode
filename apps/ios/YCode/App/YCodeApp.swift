// The app (plan 17 step 5): three tabs (threads, projects, settings) and the pages each leads to; the conversation
// page is where they all go (docs/design/mobile/mobile.md "界面").
import SwiftUI
import Network
import RemoteFiles

@main
struct YCodeApp: App {
    @Environment(\.scenePhase) private var phase
    @State private var nav = Nav.shared
    @AppStorage("theme") private var theme = "system"
    init() {
        try? FileManager.default.removeItem(at: RemoteFiles.uploads)   // (copies a run before left)
        Client.shared.start()
        Nav.shared.watchNetwork()
    }

    var body: some Scene {
        WindowGroup {
            RootView()
                .environment(nav)
                .preferredColorScheme(theme == "dark" ? .dark : theme == "light" ? .light : nil)
                .tint(Theme.accent)
                .onOpenURL { url in
                    if url.absoluteString.hasPrefix("ycode://pair/") || url.absoluteString.hasPrefix("ycode://platform/") { Client.shared.openLink(url.absoluteString) }
                }
        }
        .onChange(of: phase) { _, p in nav.phase(p) }
    }
}

/// Where a tab's stack can go.
enum Route: Hashable {
    case thread(Int64)
    case draft(project: Int64)
    case project(Int64)
    case changes(thread: Int64, root: Int64, turn: Int)
    case diff(key: String, path: String)
    case files(root: Int64, path: String, thread: Int64)
    case preview(root: Int64, path: String, thread: Int64)
    case terminal(root: Int64, name: String)
    case edit(root: Int64, path: String)
    case computer(String)
    case usage, quota, licenses     // (Settings' pages: routes, not links, so the split layout opens them in its detail column)
}

/// The tabs and their stacks; back to the inbox after 30 minutes away (the system keeps the rest).
@Observable final class Nav {
    static let shared = Nav()
    var tab = 0
    var threads: [Route] = []
    var projects: [Route] = []
    var settings: [Route] = []
    var detail: [Route] = []     // the split layout's (iPad, a wide window): the detail column's stack, threads open there
    var split = false            // the split layout is shown (RootView sets it from the width)
    var quote: String?           // a file "quoted in the conversation" (Files' long press), for the composer to take
    var refill: String?          // a message gone back to ("back to here"): into the composer again
    private var left: Date?

    func open(_ r: Route) {
        if split {
            // a thread, a draft or a project starts the detail column afresh; a thread opened from a project's page goes
            // on from it; the rest go on from what is there
            switch r {
            case .thread: if case .project = detail.first, detail.count == 1 { detail.append(r) } else { detail = [r] }
            case .draft, .project, .computer, .usage, .quota, .licenses: detail = [r]
            default: detail.append(r)
            }
            return
        }
        if tab == 1 { projects.append(r) } else if tab == 2 { settings.append(r) } else { tab = 0; threads.append(r) }
    }

    /// the stack pages are on now
    var stack: [Route] {
        get { split ? detail : tab == 1 ? projects : tab == 2 ? settings : threads }
        set { if split { detail = newValue } else if tab == 1 { projects = newValue } else if tab == 2 { settings = newValue } else { threads = newValue } }
    }
    /// one page back
    func back() { if !stack.isEmpty { stack.removeLast() } }
    /// back to a page (the last time it is on the stack)
    func back(to r: Route) { if let i = stack.lastIndex(of: r) { stack.removeSubrange((i + 1)...) } }

    /// the layout changed (a window made wider or narrower): its pages carried over
    func setSplit(_ on: Bool) {
        guard on != split else { return }
        if on { detail = tab == 1 ? projects : tab == 2 ? settings : threads; threads = []; projects = []; settings = [] }
        else { if tab == 1 { projects = detail } else if tab == 2 { settings = detail } else { threads = detail }; detail = [] }
        split = on
    }

    /// the device's network watched: a change of interface (Wi-Fi <-> cellular, one coming or going) told to the library,
    /// so the link opens its sockets on the new one now, not after its own timeouts
    @ObservationIgnored private let paths = NWPathMonitor()
    @ObservationIgnored private var pathKey = ""
    func watchNetwork() {
        paths.pathUpdateHandler = { p in
            let key = p.status == .satisfied ? p.availableInterfaces.map { "\($0.type)" }.joined(separator: ",") : "none"
            DispatchQueue.main.async {
                let nav = Nav.shared
                guard key != nav.pathKey else { return }
                let first = nav.pathKey.isEmpty
                nav.pathKey = key
                if !first && key != "none" {
                    Client.shared.cmd(["op": "network_changed"])
                    MainActor.assumeIsolated { Desk.shared.visit?.session?.networkChanged(); Desk.shared.visit?.hurry() }   // (its own connection)
                }
            }
        }
        paths.start(queue: DispatchQueue(label: "dev.ycode.paths"))
    }

    @MainActor func phase(_ p: ScenePhase) {   // (Client is the main actor's)
        Client.shared.cmd(["op": "foreground", "on": p == .active])   // (a link down tries now, and each 15 s while looked at)
        if p == .background { left = Date() }
        if p == .active, let l = left, Date().timeIntervalSince(l) > 30 * 60 { tab = 0; threads = []; projects = []; detail = [] }
        if p == .active { left = nil }
    }
}

struct RootView: View {
    @Environment(Nav.self) private var nav
    @Environment(\.horizontalSizeClass) private var width
    var body: some View {
        Group {
            if width == .regular { SplitRoot() } else { tabs }
        }
        .background(Theme.bg)
        .uses("inbox", "bots", "app")
        .onChange(of: width, initial: true) { _, w in nav.setSplit(w == .regular) }
        .onChange(of: Client.shared.doc("inbox").ver) { _, _ in debugOpen() }
        .overlay(alignment: .top) { ToastView() }
        .modifier(DeskCover())
    }

    @ViewBuilder private var tabs: some View {
        @Bindable var nav = nav
        TabView(selection: $nav.tab) {
            NavigationStack(path: $nav.threads) { InboxView().destinations() }
                .tabItem { Label(L("mobile-tab-home"), systemImage: "square.grid.2x2") }
                .badge(Client.shared.doc("inbox").root["count_waiting"].int + Client.shared.doc("bots").root["count"].int)
                .tag(0)
            NavigationStack(path: $nav.projects) { ProjectsView().destinations() }
                .tabItem { Label(L("mobile-tab-projects"), systemImage: "folder") }
                .tag(1)
            NavigationStack(path: $nav.settings) { SettingsView().destinations() }
                .tabItem { Label(L("mobile-tab-settings"), systemImage: "gearshape") }
                .tag(2)
        }
    }
}

/// The wide layout (iPad, landscape on a large phone, a wide window): the tab's page in the sidebar (switched at its
/// bottom), what it opens in the detail column beside it.
struct SplitRoot: View {
    @Environment(Nav.self) private var nav
    @State private var columns: NavigationSplitViewVisibility = .all
    var body: some View {
        @Bindable var nav = nav
        NavigationSplitView(columnVisibility: $columns) {
            NavigationStack {
                Group {
                    switch nav.tab {
                    case 1: ProjectsView()
                    case 2: SettingsView()
                    default: InboxView()
                    }
                }
            }
            .safeAreaInset(edge: .bottom) {
                Picker("", selection: $nav.tab) {
                    Label(L("mobile-tab-home"), systemImage: "square.grid.2x2").tag(0)
                    Label(L("mobile-tab-projects"), systemImage: "folder").tag(1)
                    Label(L("mobile-tab-settings"), systemImage: "gearshape").tag(2)
                }
                .pickerStyle(.segmented)
                .padding(.horizontal, 16).padding(.vertical, 8)
                .background(.bar)
                .accessibilityIdentifier("split-tabs")
            }
            .navigationSplitViewColumnWidth(min: 300, ideal: 360, max: 440)
        } detail: {
            NavigationStack(path: $nav.detail) {
                ContentUnavailableView(L("mobile-split-empty"), systemImage: "bubble.left.and.bubble.right",
                                       description: Text(L("mobile-split-empty-desc")))
                    .destinations()
            }
        }
        .navigationSplitViewStyle(.balanced)
    }
}

#if DEBUG
/// Screenshots and tests (simulator only): YCODE_OPEN=thread|changes|files|preview:<path>|terminal|switcher|draft|desk|deskfiles|computer opens
/// that page of the newest thread once the inbox has come.
@MainActor private var opened = false
@MainActor func debugOpen() {
    guard !opened, let what = ProcessInfo.processInfo.environment["YCODE_OPEN"], !what.isEmpty else { return }
    if what == "desk" || what == "deskfiles" || what == "computer" {   // (the current computer's)
        let envs = Client.shared.doc("envs").root
        guard let e = envs["envs"].arr.first(where: { $0["id"].s == envs["current"].s }) else { return }
        opened = true
        if what == "computer" { Nav.shared.tab = 2; Nav.shared.open(.computer(e["id"].s)) } else { Desk.shared.open(e, what == "desk" ? .picture : .files) }
        return
    }
    if what.hasPrefix("thread:"), let id = Int64(what.dropFirst(7)) { opened = true; Nav.shared.open(.thread(id)); return }   // (a given one)
    let r = Client.shared.doc("inbox").root
    guard let t = (r["waiting"].arr + r["running"].arr + r["projects"].arr.flatMap { $0["threads"].arr }).max(by: { $0["updated"].int < $1["updated"].int }) else { return }
    opened = true
    let id = t["id"].i64, root = t["root"].i64, nav = Nav.shared
    switch what {
    case "draft": nav.open(.draft(project: t["project"].i64))
    case "changes": nav.open(.thread(id)); nav.open(.changes(thread: id, root: root, turn: t["turns"].int))
    case "files": nav.open(.thread(id)); nav.open(.files(root: root, path: "", thread: id))
    case "terminal": nav.open(.thread(id)); nav.open(.terminal(root: root, name: ""))
    default:
        if what.hasPrefix("preview:") { nav.open(.thread(id)); nav.open(.preview(root: root, path: String(what.dropFirst(8)), thread: id)) }
        else if what.hasPrefix("diff:") { nav.open(.thread(id)); nav.open(.diff(key: "diff:\(id):\(max(t["turns"].int, 1)):\(what.dropFirst(5))", path: String(what.dropFirst(5)))) }
        else { nav.open(.thread(id)) }
    }
}

/// YCODE_STALL=<seconds>: the phone too busy to take anything in for that long right after a draft's message goes, so what
/// the computer says meanwhile comes all at once (a UI test is another process: it cannot hold this one's main thread).
@MainActor func debugStall() {
    guard let s = ProcessInfo.processInfo.environment["YCODE_STALL"], let secs = Double(s) else { return }
    Thread.sleep(forTimeInterval: min(max(secs, 0), 10))
}
#else
@MainActor func debugOpen() {}
#endif

extension View {
    func destinations() -> some View {
        navigationDestination(for: Route.self) { r in
            switch r {
            case .thread(let id): ConversationView(thread: id)
            case .draft(let p): DraftView(project: p)
            case .project(let id): ProjectThreadsView(project: id)
            case .changes(let t, let root, let turn): ChangesView(thread: t, root: root, turn: turn)
            case .diff(let key, let path): DiffView(key: key, path: path)
            case .files(let root, let path, let t): FilesView(root: root, path: path, thread: t)
            case .preview(let root, let path, let t): PreviewView(root: root, path: path, thread: t)
            case .edit(let root, let path): EditView(root: root, path: path)
            case .terminal(let root, let name): TerminalScreen(root: root, name: name)
            case .computer(let id): ComputerView(id: id)
            case .usage: UsageView()
            case .quota: QuotaView()
            case .licenses: LicensesView()
            }
        }
    }
}

/// The library's toasts ("app" view), the latest one at a time; its words translated when they are ids.
struct ToastView: View {
    var body: some View {
        let ts = Client.shared.doc("app").root["toasts"].arr
        if let t = ts.last {
            Text(t["text"].s.hasPrefix("\u{1}") ? coreText(t["text"].s) : L(t["text"].s))
                .font(.footnote)
                .padding(.horizontal, 14).padding(.vertical, 10)
                .background(t["tone"].int == 2 ? Theme.err.opacity(0.92) : Theme.fill2, in: RoundedRectangle(cornerRadius: Theme.radius))
                .foregroundStyle(t["tone"].int == 2 ? .white : Theme.ink)
                .padding(.top, 6)
                .onTapGesture { Client.shared.cmd(["op": "toast_done", "id": t["id"].int]) }
                .task(id: t["id"].int) {
                    try? await Task.sleep(for: .seconds(4))
                    Client.shared.cmd(["op": "toast_done", "id": t["id"].int])
                }
                .transition(.move(edge: .top).combined(with: .opacity))
        }
    }
}
