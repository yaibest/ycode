// The computer's remote desktop and its files (docs/mobile.md "远程桌面和文件"): one visit at a time, over the app's pages.
// The way in is the library's (client/desk.h): a one-time grant asked of the computer's core over the link the threads use;
// the picture and the files are yremote-kit's, on a connection of their own. So leaving ends that one and nothing else.
import AVFoundation
import RemoteFiles
import RemoteScreen
import SwiftUI
import YRemoteEngine

enum DeskTool { case picture, files }

/// What can be done about each reason, by the reason's id: the library's and the core's (without "ycc-desk-", "core-desk-").
struct DeskWhy: Equatable {
    let id: String
    var text: String { L(id) }
    var help: String? { Self.helps[id].map { L("mobile-desk-do-" + $0) } }
    /// It may well go away by itself: asked again without a word while a visit was on.
    var passing: Bool { ["ycc-desk-no-link", "core-desk-timeout", "core-desk-starting", "core-desk-busy", "core-desk-platform", "mobile-desk-why-net"].contains(id) }
    private static let helps = [
        "ycc-not-connected": "net", "ycc-desk-no-link": "net", "core-desk-timeout": "net", "mobile-desk-why-net": "net",
        "ycc-desk-off": "off", "core-desk-off": "off", "core-desk-os": "os", "ycc-desk-old": "old",
        "ycc-desk-files-old": "files-old", "core-desk-files-old": "service", "ycc-desk-files-view": "files-view",
        "core-desk-starting": "again", "core-desk-busy": "again", "core-desk-platform": "again", "core-desk-refused": "again",
        "mobile-desk-why-grant": "again", "core-desk-failed": "failed", "core-desk-screen": "screen", "mobile-desk-why-screen": "screen",
        "mobile-desk-why-full": "full", "mobile-desk-why-update": "update", "mobile-desk-why-codec": "update", "mobile-desk-why-hello": "update",
    ]
}

@MainActor final class Desk: ObservableObject {
    static let shared = Desk()
    @Published var visit: DeskVisit?
    @Published var no: (title: String, why: DeskWhy)?      // said before anything opens: the computer cannot now
    private static var seq = 0
    static func next() -> Int { seq += 1; return seq }

    /// Of the current computer, as the "desk" view has it: nil it can, or it is not known yet.
    static func why(_ tool: DeskTool) -> DeskWhy? {
        let d = Client.shared.doc("desk").root
        guard d["known"].bool else { return nil }
        return d[tool == .files ? "files" : "screen"]["why"].str.map(DeskWhy.init)
    }

    func open(_ env: J, _ tool: DeskTool) {
        guard visit == nil else { return }
        let name = env["name"].s, current = env["id"].s == Client.shared.doc("envs").root["current"].s
        if current, let w = Desk.why(tool) { no = (L(tool == .files ? "mobile-desk-files-no" : "mobile-desk-no", ["name": name]), w); return }
        visit = DeskVisit(env: env["id"].s, name: name, tool: tool, connect: !current)
    }
}

/// From the tap to the way out: the grants asked for and the session they opened.
@MainActor final class DeskVisit: ObservableObject, Identifiable {
    let env: String, name: String
    @Published private(set) var tool: DeskTool
    @Published private(set) var session: RemoteSession?
    @Published private(set) var why: DeskWhy?          // it stopped: what is said, with "try again"
    @Published private(set) var wasLive = false
    @Published var filesNo: DeskWhy?                   // the picture is there, the files are not to be had: said over it
    private(set) var files: RemoteFiles?               // the session's (not published: its progress is the files page's to watch)
    private var seq = 0, asking = false, connect: Bool
    private var again = 0, grants = 0                  // asked again since it was last live; grants that did not let it in
    private var later: Task<Void, Never>?
    private var sound = true, hears = false
    private var mute: Task<Void, Never>?                            // it was asked, and has not said a word yet
    private var renewed = false                                     // for that, since it was last live
    private static let waits = [3.0, 5, 10, 20, 40, 60]
    private static let grantTries = 3

    init(env: String, name: String, tool: DeskTool, connect: Bool) {
        self.env = env
        self.name = name
        self.tool = tool
        self.connect = connect
    }

    // ---- the grant ----

    func start() {
        why = nil
        again = 0
        grants = 0
        // (a session that is over for good is of no use; one that waits goes on with what it was moving)
        if let s = session, s.state == .closed || s.state == .refused && !s.refused.another { drop() }
        ask()
    }
    private func ask() {
        later?.cancel()
        later = nil
        if connect || Client.shared.doc("envs").root["current"].s != env { Client.shared.cmd(["op": "env_connect", "id": env]); connect = false }
        seq = Desk.next()
        asking = true
        Client.shared.cmd(["op": "desk_open", "seq": seq, "want": (session?.picture ?? (tool == .picture)) ? "screen" : "files"])
    }
    /// The "desk" view changed: how the ask went.
    func look() {
        let a = Client.shared.doc("desk").root["ask"]
        guard asking, a["seq"].int == seq else { return }
        switch a["state"].s {
        case "ready":
            asking = false
            guard let g = Client.shared.deskTake(seq) else { stop(DeskWhy(id: "core-desk-timeout")); return }
            enter(g)
        case "no":
            asking = false
            stop(DeskWhy(id: a["why"].s))
        default: break
        }
    }
    private func enter(_ g: RemoteGrant) {
        do {
            if let s = session { try s.regrant(g); return }
            #if DEBUG
            let folder = ProcessInfo.processInfo.environment["YCODE_DESK_FOLDER"]     // (tests: never in the person's own folders)
            let sound = ProcessInfo.processInfo.environment["YCODE_DESK_SOUND"] != "0"     // (tests: none but the one for it)
            #else
            let folder: String? = nil, sound = true
            #endif
            let picture = tool == .picture
            self.sound = sound
            hear()
            let s = try RemoteSession(grant: g, name: UIDevice.current.name, dir: Client.shared.dir.appendingPathComponent("env/\(env)/desk", isDirectory: true),
                                      need: picture ? .view : .files, sound: sound, toolsOnly: !picture)
            files = RemoteFiles(s, folder: folder, words: deskWord)
            session = s
        } catch { stop(DeskWhy(id: error.localizedDescription)) }
    }

    // ---- how the session goes ----

    /// The session's news: live, a grant wanted, a no.
    func news() {
        guard let s = session else { return }
        if s.state != .asking {
            mute?.cancel()
            mute = nil
        } else if wasLive, !renewed, mute == nil {
            // (that half of the computer began anew: the session still up here is one it does not know, and would be given up
            // only after minutes. Another one, once; then a new grant is wanted, as after any break)
            mute = Task { [weak self] in
                try? await Task.sleep(for: .seconds(4))
                guard !Task.isCancelled, let self else { return }
                self.mute = nil
                self.renewed = true
                self.session?.back(after: 60)
            }
        }
        switch s.state {
        case .live:
            wasLive = true
            renewed = false
            again = 0
            grants = 0
            why = nil
        case .connecting, .asking:
            if s.wantsGrant, !asking, later == nil, why == nil { ask() }
        case .refused where s.refused.another:
            guard !asking, later == nil, why == nil else { return }
            grants += 1
            if grants < Self.grantTries { ask() } else { stop(DeskWhy(id: "mobile-desk-why-grant")) }
        case .refused, .closed: why = Self.reason(s)
        }
    }
    /// A no: soon again by itself when the visit was on and the reason may pass, else said.
    private func stop(_ w: DeskWhy) {
        guard wasLive, w.passing, again < Self.waits.count else { why = w; return }
        let s = Self.waits[again]
        again += 1
        later = Task { [weak self] in
            try? await Task.sleep(for: .seconds(s))
            guard !Task.isCancelled, let self else { return }
            self.later = nil
            self.ask()
        }
    }
    /// The front again, another network: what waited goes on now.
    func hurry() { if later != nil { again = 0; ask() } }

    private static func reason(_ s: RemoteSession) -> DeskWhy {
        switch s.refused {
        case .screen: return DeskWhy(id: "mobile-desk-why-screen")
        case .full: return DeskWhy(id: "mobile-desk-why-full")
        default: break
        }
        switch s.why {
        case "": return DeskWhy(id: "mobile-desk-why-net")
        case "update", "codec", "encoder", "hello": return DeskWhy(id: "mobile-desk-why-" + s.why)
        case "the host ended it": return DeskWhy(id: "mobile-desk-why-ended")
        case "bad messages": return DeskWhy(id: "mobile-desk-why-bad")
        default: return DeskWhy(id: s.why.hasPrefix("capture: ") ? L("mobile-desk-why-capture", ["why": String(s.why.dropFirst(9))]) : s.why)
        }
    }

    // ---- what is in front ----

    func show(_ t: DeskTool) {
        guard let s = session, t != tool else { return }
        if t == .files, !s.files {
            // (the computer's own reason; else it is on its way: a moment after the picture)
            filesNo = Desk.why(.files) ?? DeskWhy(id: "mobile-desk-files-not-granted")
            return
        }
        s.keyboard = false
        tool = t
        if t == .picture, !s.picture { s.showPicture(); news() } else { s.cover(t != .picture) }
    }

    /// Beside what else the phone plays. For the files alone too: the engine's player runs with any session.
    private func hear() {
        guard sound, !hears else { return }
        hears = true
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
        try? AVAudioSession.sharedInstance().setActive(true)
    }
    private func drop() {
        session?.close()
        session = nil
        files = nil
    }
    func end() {
        later?.cancel()
        later = nil
        mute?.cancel()
        mute = nil
        asking = false
        Client.shared.cmd(["op": "desk_cancel"])
        drop()
        if hears { try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation) }     // (its player has ended with the session)
        hears = false
    }
}

/// The two ways in, on the home page's card and the computer's page.
struct DeskWays: View {
    let env: J
    var body: some View {
        let d = Client.shared.doc("desk").root, here = env["id"].s == Client.shared.doc("envs").root["current"].s
        HStack(spacing: 10) {
            way("mobile-desk", "display", .picture, off: here && Desk.why(.picture) != nil, look: here && d["look"].bool && Desk.why(.picture) == nil).accessibilityIdentifier("desk-open")
            way("mobile-desk-files", "folder", .files, off: here && Desk.why(.files) != nil, look: false).accessibilityIdentifier("desk-files")
        }
        .uses("desk", "envs")
    }
    private func way(_ label: String, _ icon: String, _ tool: DeskTool, off: Bool, look: Bool) -> some View {
        Button { Desk.shared.open(env, tool) } label: {
            HStack(spacing: 7) {
                Image(systemName: icon).font(.subheadline).foregroundStyle(off ? Theme.dim : Theme.accent)
                Text(L(label)).font(.subheadline.weight(.medium)).foregroundStyle(off ? Theme.dim : Theme.ink).lineLimit(1).minimumScaleFactor(0.8)
                if look { Image(systemName: "eye").font(.caption).foregroundStyle(Theme.dim).accessibilityLabel(L("mobile-desk-looks")) }
            }
            .padding(.horizontal, 6).frame(maxWidth: .infinity, minHeight: 44)
            .background(Theme.fill2, in: RoundedRectangle(cornerRadius: 10, style: .continuous)).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}

/// Over the whole app: the visit, and why there cannot be one.
struct DeskCover: ViewModifier {
    @ObservedObject private var desk = Desk.shared
    func body(content: Content) -> some View {
        content
            .fullScreenCover(item: $desk.visit) { v in DeskPage(visit: v) { v.end(); desk.visit = nil } }
            .alert(desk.no?.title ?? "", isPresented: .init(get: { desk.no != nil }, set: { if !$0 { desk.no = nil } })) { Button(L("mobile-desk-ok")) {} } message: {
                if let w = desk.no?.why { Text([w.text, w.help].compactMap { $0 }.joined(separator: "\n\n")) }
            }
    }
}

/// One computer's page (Settings): what it is, its link, the ways in, taking it off the list.
struct ComputerView: View {
    let id: String
    @State private var asking = false
    @State private var naming = false
    @State private var word = ""
    var body: some View {
        let envs = Client.shared.doc("envs").root, link = Client.shared.doc("app").root["link"]
        let current = envs["current"].s == id, up = current && link["state"].s == "up"
        if let e = envs["envs"].arr.first(where: { $0["id"].s == id }) {
            List {
                Section {
                    VStack(spacing: 8) {
                        Image(systemName: "desktopcomputer").font(.system(size: 46, weight: .light)).foregroundStyle(up ? Theme.accent : Theme.dim).frame(height: 60)
                        Text(e["name"].s).font(.title2.weight(.semibold)).multilineTextAlignment(.center)
                        HStack(spacing: 5) {
                            Circle().fill(up ? Theme.rev : !current ? Theme.faint : link["failed"].bool ? Theme.err : Theme.wait).frame(width: 7, height: 7)
                            Text(up ? L("mobile-connected") + (linkQuality().map { " · " + $0 } ?? "") : !current ? L("mobile-disconnected") : link["failed"].bool ? L(link["status"].s) : L("mobile-connecting"))
                        }
                        .font(.footnote).foregroundStyle(Theme.dim)
                        DeskWays(env: e).padding(.top, 10)
                    }
                    .frame(maxWidth: 460).frame(maxWidth: .infinity).padding(.vertical, 6)
                }
                .listRowBackground(Color.clear).listRowInsets(EdgeInsets()).listRowSeparator(.hidden)
                if up, let w = Desk.why(.picture) ?? Desk.why(.files) {     // (why not, and what to do, without a tap)
                    Section { VStack(alignment: .leading, spacing: 6) { Text(w.text).font(.subheadline); if let h = w.help { Text(h).font(.footnote).foregroundStyle(Theme.dim) } } }
                        .accessibilityIdentifier("desk-why")
                }
                Section {
                    LabeledContent(L("mobile-computer-way"), value: L(e["kind"].s == "direct" ? "mobile-computer-direct" : "mobile-computer-platform"))
                    LabeledContent(L("mobile-computer-address")) { Text(e["addr"].s).font(Theme.mono).lineLimit(1).truncationMode(.middle).textSelection(.enabled) }
                }
                Section {
                    Button(L(current ? "mobile-computer-disconnect" : "mobile-computer-connect"), systemImage: current ? "bolt.slash" : "bolt") {
                        Client.shared.cmd(["op": current ? "env_disconnect" : "env_connect", "id": id])
                    }
                    .accessibilityIdentifier("computer-link")
                    Button(L("mobile-rename"), systemImage: "pencil") { word = e["name"].s; naming = true }
                        .alert(L("mobile-rename"), isPresented: $naming) {
                            TextField(L("mobile-name"), text: $word)
                            Button(L("mobile-cancel"), role: .cancel) {}
                            Button(L("mobile-done")) {
                                let n = word.trimmingCharacters(in: .whitespacesAndNewlines)
                                if !n.isEmpty { Client.shared.cmd(["op": "env_rename", "id": id, "name": n]) }
                            }
                        }
                    Button(L("mobile-computer-remove"), systemImage: "trash", role: .destructive) { asking = true }
                        .tint(Theme.err)
                        .confirmationDialog(L("mobile-computer-remove-ask", ["name": e["name"].s]), isPresented: $asking, titleVisibility: .visible) {
                            Button(L("mobile-remove"), role: .destructive) { Nav.shared.back(); Client.shared.cmd(["op": "env_remove", "id": id]) }
                        } message: { Text(L("mobile-computer-remove-d")) }
                }
            }
            .listStyle(.insetGrouped)
            .navigationTitle(e["name"].s).navigationBarTitleDisplayMode(.inline)
            .uses("envs", "app", "link", "desk")
        } else {
            Color.clear.uses("envs")
        }
    }
}
