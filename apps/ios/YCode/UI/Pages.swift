// The pages behind the conversation's menu -- changes and their diffs, files and a file's preview, the terminal --
// all on the thread's folder (its worktree when it has one); and Settings.
import SwiftUI
import SwiftTerm
import UIKit

struct ChangesView: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    let root: Int64
    let turn: Int
    @State private var which = 0

    var body: some View {
        let key = which == 0 ? "changes:\(thread):\(max(turn, 1))" : "wchanges:\(root)"
        let d = Client.shared.doc(key).root
        let files = d["files"].arr
        List {
            Picker("", selection: $which) { Text(L("mobile-this-turn")).tag(0); Text(L("mobile-working-tree")).tag(1) }
                .pickerStyle(.segmented).listRowBackground(Color.clear)
            if d["state"].s == "error" { Text(L("mobile-loading-failed", ["why": L(d["error"].s)])).foregroundStyle(Theme.err) }
            else if d["state"].s == "ready" && files.isEmpty { Text(L("mobile-no-changes")).foregroundStyle(Theme.dim) }
            ForEach(files, id: \.["path"].s) { f in
                Button {
                    let dk = which == 0 ? "diff:\(thread):\(max(turn, 1)):\(f["path"].s)" : "wdiff:\(root):\(f["path"].s)"
                    nav.open(.diff(key: dk, path: f["path"].s))
                } label: {
                    HStack(spacing: 10) {
                        Text(f["status"].s).font(Theme.mono.weight(.bold)).foregroundStyle(f["status"].s == "D" ? Theme.err : f["status"].s == "M" ? Theme.wait : Theme.rev).frame(width: 16)
                        Text(f["path"].s).font(Theme.mono).foregroundStyle(Theme.ink).lineLimit(1).truncationMode(.middle)
                        Spacer(minLength: 4)
                        Text("+\(f["added"].int)").font(Theme.mono).foregroundStyle(Theme.rev)
                        Text("−\(f["removed"].int)").font(Theme.mono).foregroundStyle(Theme.err)
                    }
                }
                .listRowBackground(Theme.card)
            }
        }
        .listStyle(.insetGrouped).scrollContentBackground(.hidden).background(Theme.bg)
        .navigationTitle(L("mobile-changes")).navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
        .uses(key)
    }
}

struct DiffView: View {
    let key: String
    let path: String
    var body: some View {
        let d = Client.shared.doc(key).root
        ScrollView([.vertical]) {
            LazyVStack(alignment: .leading, spacing: 0) {
                ForEach(Array(d["hunks"].arr.enumerated()), id: \.offset) { _, h in
                    Text("@@ −\(h["old_start"].int) +\(h["new_start"].int) @@").font(Theme.mono).foregroundStyle(Theme.dim).padding(.vertical, 6).padding(.horizontal, 10)
                    ForEach(Array(h["lines"].arr.enumerated()), id: \.offset) { _, l in
                        let t = l["t"].s
                        Text(t + " " + l["s"].s).font(Theme.mono).lineLimit(nil)
                            .frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 10)
                            .background(t == "+" ? Theme.rev.opacity(0.16) : t == "-" ? Theme.err.opacity(0.14) : .clear)
                            .foregroundStyle(Theme.ink)
                    }
                }
                if d["truncated"].bool { Text(L("mobile-truncated")).font(.footnote).foregroundStyle(Theme.dim).padding(10) }
            }
        }
        .background(Theme.bg)
        .navigationTitle((path as NSString).lastPathComponent).navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
        .uses(key)
    }
}

struct FilesView: View {
    @Environment(Nav.self) private var nav
    let root: Int64
    let path: String
    let thread: Int64
    @State private var query = ""

    var body: some View {
        let key = query.isEmpty ? "dir:\(root):\(path)" : "files:\(root):\(query)"
        let d = Client.shared.doc(key).root
        List {
            if query.isEmpty {
                ForEach(d["entries"].arr, id: \.["name"].s) { e in
                    let full = path.isEmpty ? e["name"].s : path + "/" + e["name"].s
                    let isDir = e["kind"].s == "dir" || e["kind"].s == "link_dir"
                    Button { nav.open(isDir ? .files(root: root, path: full, thread: thread) : .preview(root: root, path: full, thread: thread)) } label: {
                        HStack(spacing: 10) {
                            Image(systemName: isDir ? "folder" : "doc").foregroundStyle(isDir ? Theme.accent : Theme.dim).frame(width: 18)
                            Text(e["name"].s).foregroundStyle(e["ignored"].bool ? Theme.dim : Theme.ink).lineLimit(1)
                        }
                    }
                    .contextMenu { if !isDir { menu(full) } }
                    .listRowBackground(Theme.card)
                }
            } else {
                ForEach(d["files"].arr, id: \.["path"].s) { f in
                    Button { nav.open(.preview(root: root, path: f["path"].s, thread: thread)) } label: {
                        Text(f["path"].s).font(Theme.mono).foregroundStyle(Theme.ink).lineLimit(1).truncationMode(.middle)
                    }
                    .contextMenu { menu(f["path"].s) }
                    .listRowBackground(Theme.card)
                }
            }
        }
        .listStyle(.insetGrouped).scrollContentBackground(.hidden).background(Theme.bg)
        .searchable(text: $query, prompt: L("mobile-search-files"))
        .navigationTitle(path.isEmpty ? L("mobile-files") : (path as NSString).lastPathComponent).navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
        .uses(key)
    }

    @ViewBuilder private func menu(_ p: String) -> some View {
        Button(L("mobile-quote-in-chat"), systemImage: "at") { nav.quote = p; back() }
        Button(L("mobile-preview"), systemImage: "doc.text") { nav.open(.preview(root: root, path: p, thread: thread)) }
        Button(L("mobile-copy-path"), systemImage: "doc.on.doc") { UIPasteboard.general.string = p }
    }

    /// back to the conversation the files were opened from
    private func back() {
        if let i = nav.threads.lastIndex(of: .thread(thread)) { nav.threads.removeSubrange((i + 1)...) }
        else if let i = nav.projects.lastIndex(of: .thread(thread)) { nav.projects.removeSubrange((i + 1)...) }
    }
}

/// A file read only, colored by src/syntax (the window's colors): a line at a time, built as it scrolls in.
struct PreviewView: View {
    let root: Int64
    let path: String
    let thread: Int64
    var body: some View {
        let key = "file:\(root):\(path)"
        let d = Client.shared.doc(key).root
        let kinds = d["kinds"].arr.map(\.s)
        GeometryReader { geo in
        ScrollView([.vertical, .horizontal]) {
            LazyVStack(alignment: .leading, spacing: 0) {
                switch d["kind"].s {
                case "binary", "image": Text(L("mobile-binary")).foregroundStyle(Theme.dim).padding()
                case "large": Text(L("mobile-large")).foregroundStyle(Theme.dim).padding()
                default:
                    ForEach(Array(d["lines"].arr.enumerated()), id: \.offset) { i, l in
                        HStack(alignment: .top, spacing: 10) {
                            Text("\(i + 1)").font(Theme.mono).foregroundStyle(Theme.dim.opacity(0.7)).frame(minWidth: 30, alignment: .trailing)
                            Text(colored(l, kinds)).font(Theme.mono).fixedSize()
                        }
                    }
                    if d["truncated"].bool { Text(L("mobile-truncated")).font(.footnote).foregroundStyle(Theme.dim).padding(10) }
                }
            }
            .padding(.vertical, 8)
            .frame(minWidth: geo.size.width, minHeight: geo.size.height, alignment: .topLeading)   // (from the top left, not centered)
        }
        }
        .background(Theme.bg)
        .navigationTitle((path as NSString).lastPathComponent).navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
        .uses(key)
    }

    /// a line with its colors: k is [start, end, kind, ...] in UTF-16 units (views.c), as NSString counts
    private func colored(_ l: J, _ kinds: [String]) -> AttributedString {
        let s = l["t"].s
        let ns = s as NSString
        let m = NSMutableAttributedString(string: s, attributes: [.foregroundColor: UIColor(Theme.ink)])
        let k = l["k"].arr.map(\.int)
        var i = 0
        while i + 2 < k.count {
            let a = k[i], b = k[i + 1], kind = k[i + 2]
            if a >= 0, b > a, b <= ns.length, kind < kinds.count { m.addAttribute(.foregroundColor, value: UIColor(Theme.token(kinds[kind])), range: NSRange(location: a, length: b - a)) }
            i += 3
        }
        return (try? AttributedString(m, including: \.uiKit)) ?? AttributedString(s)
    }
}

/// The folder's terminal (SwiftTerm parses and draws; its keyboard accessory has Esc, Ctrl, Tab, the arrows).
struct TerminalScreen: View {
    let root: Int64
    let name: String
    var body: some View {
        let key = "term:\(root):0"
        let d = Client.shared.doc(key)
        TermView(root: root, idx: 0, ver: d.ver)
            .ignoresSafeArea(.keyboard, edges: .bottom)
            .background(Color(UIColor(hex: 0x0B0C0E)))
            .navigationTitle(L("mobile-terminal")).navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
            .overlay(alignment: .bottom) {
                if d.root["exited"].bool { Text(L("mobile-term-ended", ["n": d.root["status"].int])).font(.footnote).padding(8).background(Theme.fill2, in: Capsule()).padding() }
            }
            .uses(key)
    }
}

struct TermView: UIViewRepresentable {
    let root: Int64
    let idx: Int32
    let ver: UInt64   // (the "term:" view's version: bytes are waiting)

    func makeCoordinator() -> Coord { Coord(root: root, idx: idx) }

    func makeUIView(context: Context) -> TerminalView {
        let v = TerminalView(frame: .zero)
        v.terminalDelegate = context.coordinator
        v.nativeBackgroundColor = UIColor(hex: 0x0B0C0E)
        v.nativeForegroundColor = UIColor(hex: 0xD6DAE0)
        context.coordinator.view = v
        DispatchQueue.main.async {
            let t = v.terminalDimensions
            _ = Client.shared.termOpen(root: root, idx: idx, cols: Int32(max(t.cols, 20)), rows: Int32(max(t.rows, 5)))
            _ = v.becomeFirstResponder()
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

struct SettingsView: View {
    @AppStorage("theme") private var theme = "dark"
    @State private var adding = false
    @State private var host = ""
    @State private var port = ""
    @State private var key = ""
    @State private var name = ""

    var body: some View {
        let envs = Client.shared.doc("envs").root
        let link = Client.shared.doc("app").root["link"]
        List {
            Section {
                ForEach(envs["envs"].arr, id: \.["id"].s) { e in
                    let current = e["id"].s == envs["current"].s
                    Button { Client.shared.cmd(["op": current ? "env_disconnect" : "env_connect", "id": e["id"].s]) } label: {
                        HStack {
                            Image(systemName: e["kind"].s == "direct" ? "desktopcomputer" : "network")
                            VStack(alignment: .leading, spacing: 2) {
                                Text(e["name"].s).foregroundStyle(Theme.ink)
                                Text(e["addr"].s).font(Theme.mono).foregroundStyle(Theme.dim)
                            }
                            Spacer()
                            if current { Text(link["state"].s == "up" ? L("mobile-connected") : L("mobile-connecting")).font(.footnote).foregroundStyle(link["state"].s == "up" ? Theme.rev : Theme.dim) }
                        }
                    }
                    .swipeActions { Button(L("mobile-remove"), role: .destructive) { Client.shared.cmd(["op": "env_remove", "id": e["id"].s]) } }
                }
                Button(L("mobile-pair-paste"), systemImage: "link") {
                    if let s = UIPasteboard.general.string?.trimmingCharacters(in: .whitespacesAndNewlines) {
                        Client.shared.cmd(["op": s.hasPrefix("ycode://platform/") ? "platform_add" : "pair", s.hasPrefix("ycode://platform/") ? "config" : "link": s])
                    }
                }
                Button(L("mobile-add-direct"), systemImage: "plus") { adding = true }
            } header: { Tag(text: L("mobile-computers")) } footer: { Text(L("mobile-pair-hint")) }
            Section {
                Picker(L("mobile-appearance"), selection: $theme) {
                    Text(L("mobile-theme-dark")).tag("dark"); Text(L("mobile-theme-light")).tag("light"); Text(L("mobile-theme-system")).tag("system")
                }
            } header: { Tag(text: L("mobile-appearance")) }
        }
        .listStyle(.insetGrouped).scrollContentBackground(.hidden).background(Theme.bg)
        .navigationTitle(L("mobile-tab-settings"))
        .sheet(isPresented: $adding) {
            NavigationStack {
                Form {
                    TextField(L("mobile-name"), text: $name)
                    TextField(L("mobile-host"), text: $host).textInputAutocapitalization(.never).autocorrectionDisabled()
                    TextField(L("mobile-port"), text: $port).keyboardType(.numberPad)
                    TextField(L("mobile-key"), text: $key).font(Theme.mono).textInputAutocapitalization(.never).autocorrectionDisabled()
                }
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) { Button(L("mobile-cancel")) { adding = false } }
                    ToolbarItem(placement: .confirmationAction) {
                        Button(L("mobile-add")) {
                            Client.shared.cmd(["op": "env_add_direct", "name": name, "host": host, "port": Int(port) ?? 0, "key": key.trimmingCharacters(in: .whitespaces)])
                            adding = false
                        }
                        .disabled(host.isEmpty || Int(port) == nil || key.count != 64)
                    }
                }
            }
            .presentationDetents([.medium])
        }
        .uses("envs")
    }
}
