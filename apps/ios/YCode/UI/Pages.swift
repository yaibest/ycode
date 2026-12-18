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
                
            }
        }
        .listStyle(.insetGrouped)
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
                    
                }
            } else {
                ForEach(d["files"].arr, id: \.["path"].s) { f in
                    Button { nav.open(.preview(root: root, path: f["path"].s, thread: thread)) } label: {
                        Text(f["path"].s).font(Theme.mono).foregroundStyle(Theme.ink).lineLimit(1).truncationMode(.middle)
                    }
                    .contextMenu { menu(f["path"].s) }
                    
                }
            }
        }
        .listStyle(.insetGrouped)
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
        nav.back(to: .thread(thread))
    }
}

/// A file read only, colored by src/syntax (the window's colors): a line at a time, built as it scrolls in.
struct PreviewView: View {
    @Environment(Nav.self) private var nav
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
                case "image": ImagePreview(root: root, path: path, width: geo.size.width)
                case "binary": Text(L("mobile-binary")).foregroundStyle(Theme.dim).padding()
                case "large": HeadLines(root: root, path: path)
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
        .toolbar {
            if d["kind"].s == "text" {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { nav.open(.edit(root: root, path: path)) } label: { Image(systemName: "square.and.pencil") }
                        .accessibilityLabel(L("mobile-edit"))
                        .accessibilityIdentifier("edit")
                }
            }
        }
        .uses(key)
    }

    private func colored(_ l: J, _ kinds: [String]) -> AttributedString { coloredLine(l, kinds) }
}

/// A text file over 1 MB: its start (RK_FILEHEAD, 256 KB ended at a line's end), colored, and how much more there is.
struct HeadLines: View {
    let root: Int64
    let path: String
    var body: some View {
        let key = "head:\(root):262144:\(path)"
        let d = Client.shared.doc(key).root
        let kinds = d["kinds"].arr.map(\.s)
        Group {
            if d["state"].s == "error" {
                Text(coreText(d["error"].s)).foregroundStyle(Theme.dim).padding()
            } else if d["size"].int == 0 {
                VStack(alignment: .leading, spacing: 8) { ForEach(0..<14, id: \.self) { _ in SkeletonLines(height: 13) } }.padding(12)
            } else {
                Text(L("mobile-large-head", ["size": ByteCountFormatter.string(fromByteCount: Int64(d["size"].int), countStyle: .file)]))
                    .font(.footnote).foregroundStyle(Theme.dim).padding(.horizontal, 10).padding(.bottom, 6)
                    .accessibilityIdentifier("large-head")
                ForEach(Array(d["lines"].arr.enumerated()), id: \.offset) { i, l in
                    HStack(alignment: .top, spacing: 10) {
                        Text("\(i + 1)").font(Theme.mono).foregroundStyle(Theme.dim.opacity(0.7)).frame(minWidth: 30, alignment: .trailing)
                        Text(coloredLine(l, kinds)).font(Theme.mono).fixedSize()
                    }
                }
                if d["cut"].bool || d["truncated"].bool { Text(L("mobile-truncated")).font(.footnote).foregroundStyle(Theme.dim).padding(10) }
            }
        }
        .uses(key)
    }
}

/// A picture of the folder, decoded by the core (RK_IMAGE, its longer side what the screen needs, at most YCC_IMAGE_SIDE)
/// and handed over as pixels (ycc_bytes); pinched to zoom.
struct ImagePreview: View {
    let root: Int64
    let path: String
    let width: CGFloat
    @State private var image: UIImage?
    @State private var scale: CGFloat = 1
    @GestureState private var pinch: CGFloat = 1

    var body: some View {
        let side = min(2048, Int(max(width, 320) * UIScreen.main.scale))
        let key = "image:\(root):\(side):\(path)"
        let d = Client.shared.doc(key)
        VStack(alignment: .leading, spacing: 8) {
            if let image {
                Image(uiImage: image).resizable().interpolation(.high).scaledToFit()
                    .frame(width: max(width - 24, 50) * scale * pinch)
                    .gesture(MagnifyGesture().updating($pinch) { v, s, _ in s = v.magnification }
                        .onEnded { v in scale = min(6, max(1, scale * v.magnification)) })
                    .onTapGesture(count: 2) { withAnimation(.easeOut(duration: 0.2)) { scale = scale > 1 ? 1 : 2.5 } }
                    .accessibilityIdentifier("image")
                Text(verbatim: "\(d.root["width"].int) × \(d.root["height"].int)").font(.caption).foregroundStyle(Theme.dim)
            } else if d.root["state"].s == "error" || d.root["too_big"].bool {
                Text(d.root["error"].str.map(coreText) ?? L("mobile-binary")).foregroundStyle(Theme.dim)
            } else {
                RoundedRectangle(cornerRadius: 10).fill(Theme.fill).frame(width: max(width - 24, 50), height: max(width - 24, 50) * 0.66)
            }
        }
        .padding(12)
        .onChange(of: d.ver) { _, _ in load(key, d.root) }
        .onAppear { load(key, d.root) }
        .uses(key)
    }

    /// the pixels as an image (RGBA8, straight alpha as the core decodes them)
    private func load(_ key: String, _ r: J) {
        let w = r["w"].int, h = r["h"].int
        guard w > 0, h > 0, let px = Client.shared.bytes(key), px.count == w * h * 4,
              let provider = CGDataProvider(data: px as CFData),
              let cg = CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
                               space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue),
                               provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
        else { return }
        image = UIImage(cgImage: cg)
    }
}

/// The agents' usage on the computer, read only (docs/usage.md; RK_USAGE through the usage: view): today, this week or
/// this month, its totals and how it went the range before, then by model.
struct UsageView: View {
    @State private var range = "week"
    var body: some View {
        let key = "usage:range=\(range);back=0;group=model"
        let d = Client.shared.doc(key).root
        let u = d["usage"]
        let tot = u["totals"], prev = u["prev"]
        List {
            Section {
                Picker("", selection: $range) {
                    Text(L("mobile-usage-day")).tag("day"); Text(L("mobile-usage-week")).tag("week"); Text(L("mobile-usage-month")).tag("month")
                }
                .pickerStyle(.segmented)
                .listRowBackground(Color.clear).listRowInsets(EdgeInsets())
            }
            if u.isNull {
                Section { ForEach(0..<3, id: \.self) { _ in SkeletonLines(height: 18) } }
            } else {
                Section {
                    stat(L("mobile-usage-tokens"), count(tokens(tot)), was: count(tokens(prev)))
                    stat(L("mobile-usage-requests"), count(tot["req"].int), was: count(prev["req"].int))
                    if tot["cost_n"].int > 0 { stat(L("mobile-usage-cost"), money(tot["cost"].num), was: money(prev["cost"].num)) }
                } footer: { Text(L("mobile-usage-note")) }
                let rank = u["rank"].arr
                if !rank.isEmpty {
                    Section(L("mobile-usage-by-model")) {
                        ForEach(Array(rank.enumerated()), id: \.offset) { _, r in
                            HStack {
                                Text(r["name"].s.isEmpty ? L("mobile-usage-unknown") : coreText(r["name"].s)).foregroundStyle(Theme.ink).lineLimit(1)
                                Spacer()
                                Text(count(tokens(r))).font(.callout.monospacedDigit()).foregroundStyle(Theme.dim)
                                if r["cost_n"].int > 0 { Text(money(r["cost"].num)).font(.caption.monospacedDigit()).foregroundStyle(Theme.faint) }
                            }
                        }
                    }
                }
            }
        }
        .listStyle(.insetGrouped)
        .navigationTitle(L("mobile-usage"))
        .navigationBarTitleDisplayMode(.inline)
        .toolbar(.hidden, for: .tabBar)
        .uses(key)
    }
    private func tokens(_ s: J) -> Int { s["in"].int + s["out"].int + s["cr"].int + s["cw"].int }
    private func money(_ v: Double) -> String { String(format: "$%.2f", v) }
    private func stat(_ name: String, _ value: String, was: String) -> some View {
        HStack(alignment: .firstTextBaseline) {
            Text(name).foregroundStyle(Theme.ink)
            Spacer()
            Text(value).font(.title3.weight(.semibold).monospacedDigit()).foregroundStyle(Theme.ink)
            Text(L("mobile-usage-was", ["v": was])).font(.caption).foregroundStyle(Theme.faint)
        }
    }
}

/// The folder's terminal (SwiftTerm parses and draws; its keyboard accessory has Esc, Ctrl, Tab, the arrows).
/// the terminal's view, for the keyboard key in the bar (the terminal itself takes every key, so it cannot be told to go)
@Observable final class TermHandle {
    weak var view: TerminalView?
    var typing = false
}

struct TerminalScreen: View {
    let root: Int64
    let name: String
    @State private var handle = TermHandle()
    var body: some View {
        let key = "term:\(root):0"
        let d = Client.shared.doc(key)
        // (above the keyboard, not under it: the view shrinks with it and the shell is told its new rows)
        TermView(root: root, idx: 0, ver: d.ver, handle: handle)
            .background(Color(UIColor(hex: 0x0B0C0E)))
            .navigationTitle(L("mobile-terminal")).navigationBarTitleDisplayMode(.inline).toolbar(.hidden, for: .tabBar)
            .toolbar {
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
                if d.root["exited"].bool { Text(L("mobile-term-ended", ["n": d.root["status"].int])).font(.footnote).padding(8).background(Theme.fill2, in: Capsule()).padding() }
            }
            .uses(key)
    }
}

struct TermView: UIViewRepresentable {
    let root: Int64
    let idx: Int32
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
        DispatchQueue.main.async {
            let t = v.terminalDimensions
            _ = Client.shared.termOpen(root: root, idx: idx, cols: Int32(max(t.cols, 20)), rows: Int32(max(t.rows, 5)))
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

struct SettingsView: View {
    @Environment(Nav.self) private var nav
    @AppStorage("theme") private var theme = "system"   // (the app's default: YCodeApp's)
    @State private var adding = false
    @State private var scanning = false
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
                            if current {
                                VStack(alignment: .trailing, spacing: 2) {
                                    Text(link["state"].s == "up" ? L("mobile-connected") : L("mobile-connecting")).font(.footnote).foregroundStyle(link["state"].s == "up" ? Theme.rev : Theme.dim)
                                    if link["state"].s == "up", let q = linkQuality() { Text(q).font(.caption2).foregroundStyle(Theme.dim) }
                                }
                            }
                        }
                    }
                    .swipeActions { Button(L("mobile-remove"), role: .destructive) { Client.shared.cmd(["op": "env_remove", "id": e["id"].s]) } }
                }
                Button(L("mobile-pair-scan"), systemImage: "qrcode.viewfinder") { scanning = true }
                Button(L("mobile-pair-paste"), systemImage: "link") {
                    if let s = UIPasteboard.general.string?.trimmingCharacters(in: .whitespacesAndNewlines) {
                        Client.shared.openLink(s)
                    }
                }
                Button(L("mobile-add-direct"), systemImage: "plus") { adding = true }
            } header: { Tag(text: L("mobile-computers")) } footer: { Text(L("mobile-pair-hint")) }
            // translation: the computer's settings (its environment's: the window shows the same), only while one is connected
            if Client.shared.doc("app").root["link"]["state"].s == "up" {
                let set = Client.shared.doc("settings").root["settings"]
                Section {
                    Toggle(isOn: Binding(get: { set["translation.send"].bool },
                                         set: { Client.shared.cmd(["op": "setting_set", "key": "translation.send", "value": $0 ? true : NSNull()]) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(L("mobile-translate-send"))
                            Text(L("mobile-translate-send-desc")).font(.caption).foregroundStyle(Theme.dim)
                        }
                    }
                    .accessibilityIdentifier("translate-send")
                    Text(L("mobile-translate-into", ["lang": langName(replyLang())])).font(.footnote).foregroundStyle(Theme.dim)
                } header: { Tag(text: L("mobile-translation")) }
            }
            if Client.shared.doc("app").root["link"]["state"].s == "up" {
                Section {
                    Button { nav.open(.usage) } label: { Label(L("mobile-usage"), systemImage: "chart.bar") }
                        .accessibilityIdentifier("usage")
                    Button { nav.open(.quota) } label: { Label(L("mobile-quota"), systemImage: "gauge.with.dots.needle.33percent") }
                        .accessibilityIdentifier("quota")
                }
            }
            Section {
                Picker(L("mobile-appearance"), selection: $theme) {
                    Text(L("mobile-theme-dark")).tag("dark"); Text(L("mobile-theme-light")).tag("light"); Text(L("mobile-theme-system")).tag("system")
                }
            } header: { Tag(text: L("mobile-appearance")) }
            Section {
                Text(L("mobile-version", ["v": Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? ""])).foregroundStyle(Theme.dim)
                Button(L("mobile-licenses")) { nav.open(.licenses) }
            } header: { Tag(text: L("mobile-about")) }
        }
        .listStyle(.insetGrouped)
        .navigationTitle(L("mobile-tab-settings"))
        .uses("settings", "app", "link")
        .sheet(isPresented: $scanning) { ScanSheet() }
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
