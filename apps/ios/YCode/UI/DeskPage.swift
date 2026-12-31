// A visit to a computer: its picture, what works it around it (a phone held upright: a pad and a bar below; else over it), its
// files in front, and what is said while there is no picture. After YRemote's phone app (apps/ios/YRemote/RemotePage.swift, ours, Apache-2.0).
import RemoteFiles
import RemoteScreen
import SwiftUI
import YRemoteEngine

struct DeskPage: View {
    @ObservedObject var visit: DeskVisit
    let leave: () -> Void
    @AppStorage("theme") private var theme = "system"

    var body: some View {
        ZStack {
            (visit.tool == .picture ? Color.black : Theme.bg).ignoresSafeArea()
            if let s = visit.session {
                DeskSessionPage(visit: visit, session: s, leave: leave).id(ObjectIdentifier(s))
            } else {
                DeskNotice(visit: visit, session: nil, leave: leave)
            }
        }
        .preferredColorScheme(visit.tool == .picture ? .dark : theme == "dark" ? .dark : theme == "light" ? .light : nil)
        .tint(Theme.accent)
        .uses("desk", "envs", "app")
        .onChange(of: Client.shared.doc("desk").ver) { _, _ in visit.look() }
        .onAppear { UIApplication.shared.isIdleTimerDisabled = true; visit.start() }
        .onDisappear { UIApplication.shared.isIdleTimerDisabled = false }
    }
}

private struct DeskSessionPage: View {
    @ObservedObject var visit: DeskVisit
    @ObservedObject var session: RemoteSession
    let leave: () -> Void
    @State private var left: Date?
    @State private var figures = false
    @State private var panel = false
    @State private var turned = false
    @ObservedObject private var habits = DeskHabits.shared
    @State private var asking = false
    @State private var second = Timer.publish(every: 1, on: .main, in: .common).autoconnect()
    @State private var held = UIBackgroundTaskIdentifier.invalid
    @Environment(\.scenePhase) private var phase
    private var tool: DeskTool { visit.tool }

    /// Taller than wide by so much: the picture above, what works it below. By the room there is, not by the device: windows
    /// come in every size.
    private static let upright: CGFloat = 1.2
    private static let bar: CGFloat = 54
    private static let keyRow: CGFloat = 40

    var body: some View {
        GeometryReader { g in
            let safe = g.safeAreaInsets, w = g.size.width + safe.leading + safe.trailing, h = g.size.height + safe.top + safe.bottom
            let tall = h > w * Self.upright
            let zone = min(max(h * 0.46, 320), 460, h * 0.56)     // (as high as a keyboard: that takes its place and the picture stays)
            let pad = tall && !session.direct && session.acts
            let board = session.keyboard && session.board != BoardPage.typing && session.acts && tool == .picture
            let glass = h < 500                                   // (a phone on its side: the keys over the picture, seen through)
            let keys = tall ? zone : glass ? min(h * 0.62, 260) : min(h * 0.45, 380) + safe.bottom
            let low = board ? (glass && !tall ? 0 : keys) : !tall ? 0 : pad ? zone : Self.bar + safe.bottom
            let words = deskBoard(mac: Int(session.hostOS) <= YR_OS_MAC)
            ZStack(alignment: .topTrailing) {
                if session.picture {
                    RemoteScreen(session, words: words, low: low, fill: tall && session.acts && (pad || w < 600), split: tall && !session.direct,
                                 front: tool == .picture && session.seen && session.state == .live)
                        .ignoresSafeArea(.all, edges: tall ? .bottom : .vertical).accessibilityHidden(tool != .picture)     // (the keyboard's too: the view says itself what it covers)
                }
                if tool == .picture, session.seen {
                    if tall { below(pad: pad, room: zone - Self.bar - safe.bottom, board: board) } else { over }
                    if board {
                        Board(session, words: words, glass: glass && !tall).frame(height: keys - safe.bottom)
                            .background(Color(white: 0.09).opacity(glass && !tall ? 0 : 1).ignoresSafeArea(edges: [.bottom, .horizontal]))
                            .frame(maxHeight: .infinity, alignment: .bottom)
                    }
                }
                if tool == .files, let f = visit.files { FilesPage(files: f, session: session, name: visit.name) { back() } }
                if session.state != .live || visit.why != nil || (tool == .picture && !session.seen) { DeskNotice(visit: visit, session: session, leave: end) }
            }
            .animation(.snappy(duration: 0.2), value: panel)
            .statusBarHidden(tool == .picture && !tall)
            .persistentSystemOverlays(tool == .picture && !tall ? .hidden : .automatic)
            .defersSystemGestures(on: tool == .picture && !tall ? .all : [])
        }
        .ignoresSafeArea(.keyboard, edges: tool == .picture ? .all : [])
        .onReceive(second) { _ in if figures { session.measure() } }
        .onAppear { habits.give(session); visit.news() }
        .onDisappear { release(); if turned { DeskTurn.to(.portrait) } }
        .onChange(of: habits.values) { _, _ in habits.give(session) }
        .onChange(of: session.board) { _, b in if habits.board != b { habits.board = b } }
        .onChange(of: session.seen) { _, s in if s, !session.direct { habits.padSeen += 1 } }
        .onChange(of: session.state) { _, _ in visit.news() }
        .onChange(of: session.refused) { _, _ in visit.news() }
        .onChange(of: session.wantsGrant) { _, _ in visit.news() }
        .onChange(of: phase) { _, p in
            if p == .background {
                left = Date()
                session.away()
                // (iOS lets it run half a minute more when it says why: files go on that long, the rest when it is back)
                if visit.files?.busy == true { held = UIApplication.shared.beginBackgroundTask { release() } }
            } else if p == .active, let l = left {
                left = nil
                release()
                session.back(after: Date().timeIntervalSince(l))
                visit.hurry()
            }
        }
        .confirmationDialog(L("mobile-desk-tasks-going"), isPresented: $asking, titleVisibility: .visible) {
            Button(L("mobile-desk-disconnect"), role: .destructive, action: leave)
        } message: { Text(L("mobile-desk-tasks-going-d")) }
        .alert(visit.filesNo?.text ?? "", isPresented: .init(get: { visit.filesNo != nil }, set: { if !$0 { visit.filesNo = nil } })) { Button(L("mobile-desk-ok")) {} } message: {
            if let h = visit.filesNo?.help { Text(h) }
        }
    }

    private func release() {
        if held != .invalid { UIApplication.shared.endBackgroundTask(held); held = .invalid }
    }
    private func show(_ t: DeskTool) { panel = false; visit.show(t) }
    /// The files' Done: to the picture, or away when they were opened by themselves.
    private func back() { if session.picture { show(.picture) } else { end() } }
    private func end() { if visit.files?.busy == true { asking = true } else { leave() } }

    private func deeds(tall: Bool) -> DeskDeeds {
        DeskDeeds(name: visit.name, tall: tall, turns: UIDevice.current.userInterfaceIdiom == .phone, figures: $figures,
                  turn: { panel = false; turned = true; DeskTurn.to(tall ? .landscapeRight : .portrait) }, files: { show(.files) }, end: end, close: { panel = false })
    }

    /// Held upright: the pad (or the panel in its place) and the bar, where the thumbs are.
    private func below(pad: Bool, room: CGFloat, board: Bool) -> some View {
        // (typing with a keyboard of its own attached: iOS leaves the bar of keys alone at the bottom, where ours is; with its
        // own on the screen that covers all of this)
        let typing = session.keyboard && session.board == BoardPage.typing && !panel
        return VStack(spacing: 0) {
            HStack { Spacer(minLength: 0); if figures { DeskFigures(meter: session.meter) } }.padding(2)
            Spacer(minLength: 0).allowsHitTesting(false)
            if board {
                EmptyView()
            } else if panel {
                DeskPanel(session: session, deeds: deeds(tall: true)).frame(maxWidth: 560).frame(height: room - 8).padding(.horizontal, 8).padding(.top, 8)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            } else if pad {
                TouchPad(session, hints: habits.padSeen <= 3 ? ["pad-hint", "pad-hint-two", "pad-hint-picture"].map(D) : [], names: habits.keysTall ? Self.buttons : nil).frame(height: room - (typing ? Self.keyRow : 0))
            }
            if typing { Color.clear.frame(height: Self.bar + Self.keyRow) } else if !board { DeskBar(session: session, panel: $panel).frame(height: Self.bar) }
        }
    }
    private static var buttons: [String] { ["mouse-left", "mouse-middle", "mouse-right"].map(D) }

    /// A wide one: over the picture, as little as can be.
    private var over: some View {
        ZStack(alignment: .topTrailing) {
            if panel {
                Color.clear.contentShape(.rect).onTapGesture { panel = false }.ignoresSafeArea().accessibilityHidden(true)
                DeskPanel(session: session, deeds: deeds(tall: false)).frame(width: 340).padding(8).transition(.move(edge: .trailing).combined(with: .opacity))
            } else {
                HStack(alignment: .top, spacing: 8) {
                    if figures { DeskFigures(meter: session.meter) }
                    Button { panel = true } label: {
                        Image(systemName: "ellipsis").font(.headline).frame(width: 40, height: 32).foregroundStyle(.white).background(.black.opacity(0.45), in: .capsule)
                            .frame(width: 52, height: 44).contentShape(.rect)     // (the whole of it is the button: what misses it is a finger on the screen)
                    }
                    .buttonStyle(.plain).accessibilityLabel(D("menu")).accessibilityIdentifier("desk-menu")
                }
                .padding(2)
            }
            if habits.keysWide, !session.direct, session.acts, !session.keyboard {
                MouseKeys(session, names: Self.buttons).frame(width: 220, height: 50).padding(10)
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomLeading)
            }
        }
    }
}

/// While there is no picture: what is waited for, or why it ended and what can be done.
private struct DeskNotice: View {
    @ObservedObject var visit: DeskVisit
    let session: RemoteSession?
    let leave: () -> Void
    @State private var late = false

    var body: some View {
        let why = visit.why
        VStack(spacing: 14) {
            if why == nil { ProgressView().tint(.white) }
            Text(title).font(.headline).multilineTextAlignment(.center).accessibilityIdentifier("desk-title")
            if let w = why {
                Text(w.text).font(.subheadline).multilineTextAlignment(.center).accessibilityIdentifier("desk-no")
                if let h = w.help { Text(h).font(.footnote).foregroundStyle(.white.opacity(0.75)).multilineTextAlignment(.center) }
            } else if late {
                Text(D("late")).font(.footnote).foregroundStyle(.white.opacity(0.75)).multilineTextAlignment(.center)
            }
            HStack(spacing: 12) {
                Button(D("back"), action: leave).accessibilityIdentifier("desk-back")
                if why != nil { Button(D("again")) { visit.start() }.accessibilityIdentifier("desk-again") }
            }
            .buttonStyle(.bordered).tint(.white)
        }
        .foregroundStyle(.white).padding(24).frame(maxWidth: 380)
        .background(Color(white: 0.12).opacity(0.94), in: .rect(cornerRadius: 18))
        .padding(16)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .task(id: why == nil) { late = false; try? await Task.sleep(for: .seconds(12)); late = !Task.isCancelled }
    }
    private var title: String {
        let n = ["name": visit.name]
        if visit.why != nil {
            return L(visit.wasLive ? "mobile-desk-ended" : visit.tool == .files ? "mobile-desk-files-no" : "mobile-desk-no", n)
        }
        if visit.wasLive, session?.state != .live { return L("mobile-desk-lost", n) }
        return L(session == nil ? "mobile-desk-asking" : "mobile-desk-connecting", n)
    }
}

private struct DeskFigures: View {
    @ObservedObject var meter: RemoteMeter
    var body: some View {
        let f = meter.figures
        return Text(verbatim: "\(f.width)×\(f.height)  \(Int(f.fps.rounded())) fps  \(Int(f.kbps)) kbit/s\nRTT \(f.rtt)  dec \(ms(f.decode))  show \(ms(f.show))  input \(ms(f.input)) ms")
            .font(.system(size: 11, design: .monospaced)).foregroundStyle(.white).padding(6).background(.black.opacity(0.55), in: .rect(cornerRadius: 6))
            .allowsHitTesting(false)
    }
    private func ms(_ v: Double) -> String { String(format: "%.1f", v) }
}
