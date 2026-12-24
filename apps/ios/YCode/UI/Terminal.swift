// The folder's terminals: SwiftTerm parses and draws (its keyboard accessory has Esc, Ctrl, Tab, the arrows), the bytes
// come from the C library's ring.
import SwiftUI
import SwiftTerm
import UIKit

/// the terminal's view, for the keyboard key in the bar (the terminal itself takes every key, so it cannot be told to go)
@Observable final class TermHandle {
    weak var view: TerminalView?
    var typing = false
}

/// The folder's shells, the computer's windows' too (the "terms:" view): one at a time, the others in the title's menu, new
/// ones from it -- in a project group in the member chosen. The one looked at last comes back first.
struct TerminalScreen: View {
    @Environment(Nav.self) private var nav
    let root: Int64
    let name: String
    private struct Shown: Hashable { var idx: Int32, at: Int64 }   // at: where a new one starts (0 the folder itself)
    private static var last: [Int64: Int32] = [:]
    private static let most = 8                                    // (YC_TERMS)
    @State private var shown: Shown?
    @State private var live = -1                                   // the idx shown, once its shell is there
    @State private var titles: [Int32: String] = [:]               // (one that ended is no longer listed: its name stays)
    @State private var handle = TermHandle()

    var body: some View {
        let list = Client.shared.doc("terms:\(root)")
        let terms = list.root["terms"].arr
        let key = "term:\(root):\(shown?.idx ?? 0)"
        let d = Client.shared.doc(key)
        ZStack {
            Color(UIColor(hex: 0x0B0C0E)).ignoresSafeArea()
            if let s = shown {
                // (above the keyboard, not under it: the view shrinks with it and the shell is told its new rows)
                TermView(root: root, idx: s.idx, at: s.at, ver: d.ver, handle: handle).id(s)
            }
        }
        .navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
        .toolbarBackground(Color(UIColor(hex: 0x0B0C0E)), for: .navigationBar).toolbarBackground(.visible, for: .navigationBar)
        .toolbarColorScheme(.dark, for: .navigationBar)   // (the bar over it is dark in both themes, the clock's words light)
        .toolbar {
            ToolbarItem(placement: .principal) { switcher(terms) }
            ToolbarItem(placement: .topBarTrailing) {
                Button {
                    if handle.typing { _ = handle.view?.resignFirstResponder() } else { _ = handle.view?.becomeFirstResponder() }
                } label: { Image(systemName: handle.typing ? "keyboard.chevron.compact.down" : "keyboard") }
                    .accessibilityLabel(L(handle.typing ? "mobile-a11y-hide-keyboard" : "mobile-a11y-show-keyboard"))
                    .accessibilityIdentifier("term-keyboard")
            }
        }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillShowNotification)) { _ in handle.typing = handle.view?.isFirstResponder ?? false }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillHideNotification)) { _ in handle.typing = false }
        .overlay(alignment: .bottom) {
            if shown != nil && d.root["exited"].bool && !d.root["closed"].bool {
                Text(L("mobile-term-ended", ["n": d.root["status"].int])).font(.footnote).padding(8).background(Theme.fill2, in: Capsule()).padding()
            }
        }
        .onChange(of: list.ver, initial: true) { _, _ in listed() }
        // closed at the computer: only once it was seen open here (a number used again still says its last shell's end at first)
        .onChange(of: [Int(shown?.idx ?? -1), !d.root["open"].bool ? 0 : d.root["closed"].bool ? 2 : 1], initial: true) { _, now in
            if now[1] == 1 { live = now[0] } else if now[1] == 2 && live == now[0] { next(after: shown?.idx) }
        }
        .task {   // (a computer from before the list never answers it: a shell then as it always was)
            try? await Task.sleep(for: .seconds(1.5))
            listed(late: true)
        }
        .uses(key, "terms:\(root)", "projects")
    }

    /// where a new one starts unless one says otherwise: a group's first member (as the window's, till one is chosen there)
    private var startAt: Int64 { groupAt(root).flatMap { places($0, own: 0).first?.root } ?? 0 }

    private func listed(late: Bool = false) {
        let d = Client.shared.doc("terms:\(root)").root
        let terms = d["terms"].arr
        for t in terms { titles[Int32(t["idx"].int)] = title(t) }
        guard shown == nil, late || (d["state"].s == "ready" && !d["refreshing"].bool) else { return }
        let idxs = terms.map { Int32($0["idx"].int) }
        if let l = Self.last[root], idxs.contains(l) { show(l) }
        else if let f = terms.first(where: { $0["run"].s.isEmpty }) ?? terms.first { show(Int32(f["idx"].int)) }
        else { open(new: startAt) }
    }

    private func show(_ idx: Int32, at: Int64 = 0) {
        if shown?.idx == idx { return }
        Self.last[root] = idx
        live = -1
        shown = Shown(idx: idx, at: at)
    }

    /// a new shell: the first number none runs on (nor the one shown: the list says it a moment later)
    private func open(new at: Int64) {
        let taken = Set(Client.shared.doc("terms:\(root)").root["terms"].arr.map { Int32($0["idx"].int) } + (shown.map { [$0.idx] } ?? []))
        guard let idx = (0..<Int32(Self.most)).first(where: { !taken.contains($0) }) else { return }
        titles[idx] = place(at)
        show(idx, at: at)
    }

    /// the one shown is gone: another, else back to the conversation
    private func next(after gone: Int32?) {
        let rest = Client.shared.doc("terms:\(root)").root["terms"].arr.map { Int32($0["idx"].int) }.filter { $0 != gone }
        Self.last[root] = nil
        if let r = rest.first { shown = nil; show(r) } else { nav.back() }
    }

    private func place(_ at: Int64) -> String {
        let m = memberName(of: root, at: at)
        return m.isEmpty ? L("mobile-terminal") : m
    }
    /// a run configuration's or a server's name; else where it is, and its number after the first
    private func title(_ t: J) -> String {
        if !t["run"].s.isEmpty { return t["run"].s }
        return place(t["at"].i64) + (t["num"].int > 1 ? " \(t["num"].int)" : "")
    }

    private func switcher(_ terms: [J]) -> some View {
        Menu {
            Section {
                ForEach(terms, id: \.["idx"].int) { t in
                    let idx = Int32(t["idx"].int)
                    Button { show(idx) } label: { if idx == shown?.idx { Label(title(t), systemImage: "checkmark") } else { Text(title(t)) } }
                }
            }
            if let g = groupAt(root) {
                Section(L("mobile-term-new-in")) {
                    ForEach(places(g, own: root), id: \.root) { p in
                        Button { open(new: p.root == root ? 0 : p.root) } label: { Label(p.name, systemImage: "plus") }
                    }
                }
                .disabled(terms.count >= Self.most)
            } else {
                Section { Button { open(new: 0) } label: { Label(L("mobile-term-new"), systemImage: "plus") } }.disabled(terms.count >= Self.most)
            }
            if let s = shown {
                Section {
                    Button(role: .destructive) { Client.shared.termClose(root: root, idx: s.idx); next(after: s.idx) } label: { Label(L("mobile-term-close"), systemImage: "xmark") }
                }
            }
        } label: {
            VStack(spacing: 0) {
                HStack(spacing: 4) {
                    Text(shown.flatMap { titles[$0.idx] } ?? L("mobile-terminal")).font(.headline).lineLimit(1)
                    Image(systemName: "chevron.down").font(.caption2.weight(.bold)).opacity(0.6)
                }
                if !name.isEmpty { Text(name).font(.caption2).opacity(0.6).lineLimit(1) }
            }
            .foregroundStyle(Color(UIColor(hex: 0xD6DAE0)))
        }
        .accessibilityIdentifier("term-switch")
    }
}

struct TermView: UIViewRepresentable {
    let root: Int64
    let idx: Int32
    let at: Int64     // where a new shell starts (0 root itself)
    let ver: UInt64   // (the "term:" view's version: bytes are waiting)
    var handle: TermHandle? = nil

    func makeCoordinator() -> Coord { Coord(root: root, idx: idx) }

    func makeUIView(context: Context) -> TerminalView {
        let v = TerminalView(frame: .zero)
        v.terminalDelegate = context.coordinator
        v.nativeBackgroundColor = UIColor(hex: 0x0B0C0E)
        v.nativeForegroundColor = UIColor(hex: 0xD6DAE0)
        context.coordinator.view = v
        handle?.view = v
#if DEBUG   // (a UI test waits for the app to stand still, up to a minute a time while a cursor blinks)
        if ProcessInfo.processInfo.environment["YCODE_OPEN"] != nil { v.feed(text: "\u{1b}[2 q") }
#endif
        DispatchQueue.main.async {
            let t = v.terminalDimensions
            _ = Client.shared.termOpen(root: root, idx: idx, at: at, cols: Int32(max(t.cols, 20)), rows: Int32(max(t.rows, 5)))
            _ = v.becomeFirstResponder()
            handle?.typing = v.isFirstResponder
        }
        return v
    }

    func updateUIView(_ v: TerminalView, context: Context) { context.coordinator.pump() }

    static func dismantleUIView(_ v: TerminalView, coordinator: Coord) {}   // (the shell stays: opening again attaches)

    final class Coord: NSObject, TerminalViewDelegate {
        let root: Int64, idx: Int32
        weak var view: TerminalView?
        init(root: Int64, idx: Int32) { self.root = root; self.idx = idx }

        /// everything waiting fed to the terminal (the library acks it, so the host goes on)
        func pump() {
            guard let v = view else { return }
            while true {
                let r = Client.shared.termRead(root: root, idx: idx)
                if r.bytes.isEmpty { break }
                v.feed(byteArray: r.bytes[...])
            }
        }
        func send(source: TerminalView, data: ArraySlice<UInt8>) { Client.shared.termInput(root: root, idx: idx, Array(data)) }
        func sizeChanged(source: TerminalView, newCols: Int, newRows: Int) { Client.shared.termResize(root: root, idx: idx, cols: Int32(newCols), rows: Int32(newRows)) }
        func setTerminalTitle(source: TerminalView, title: String) {}
        func hostCurrentDirectoryUpdate(source: TerminalView, directory: String?) {}
        func scrolled(source: TerminalView, position: Double) {}
        func requestOpenLink(source: TerminalView, link: String, params: [String: String]) { if let u = URL(string: link) { UIApplication.shared.open(u) } }
        func bell(source: TerminalView) {}
        func clipboardCopy(source: TerminalView, content: Data) { UIPasteboard.general.string = String(data: content, encoding: .utf8) }
        func iTermContent(source: TerminalView, content: ArraySlice<UInt8>) {}
        func rangeChanged(source: TerminalView, startY: Int, endY: Int) {}
    }
}
