// The conversation page (docs/design/mobile/mobile.md "对话页"): only the conversation; the composer box holds the
// agent, model, thinking and permission; changes, files and terminal are pages behind the menu at the top right.
// The items are read a page and an item at a time, for the ones on screen only (LazyVStack): memory and work follow
// what is shown, not the conversation's length.
import SwiftUI
import MarkdownView
import PhotosUI

/// proto/msg.h's item kinds and tool states
enum IT { static let user = 1, text = 2, thought = 3, tool = 4, plan = 5, permission = 6, error = 7, info = 8, compact = 9, steer = 10 }
enum TS { static let pending = 0, running = 1, done = 2, failed = 3, skipped = 4 }

struct ConversationView: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    @State private var switcher = false

    var body: some View {
        let t = Client.shared.doc("thread:\(thread)").root
        let pageItems = max(1, t["page_items"].int)
        let pages = (t["count"].int + pageItems - 1) / pageItems
        let turn = t["turns"].int
        let changesKey = "changes:\(thread):\(max(turn, 1))"
        let nchanges = Client.shared.doc(changesKey).root["files"].arr.count
        VStack(spacing: 0) {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 10) {
                    ForEach(0..<pages, id: \.self) { p in PageView(thread: thread, page: p) }
                }
                .padding(.horizontal, 14).padding(.vertical, 10)
            }
            .defaultScrollAnchor(.bottom)
            .scrollDismissesKeyboard(.interactively)
            if !t["ask"].isNull { ApprovalCard(thread: thread, ask: t["ask"]) }
            // the agent's options: what its session reported (EV_CONFIG), else worked out for the thread (its agent not running)
            let optsKey = "topts:\(thread):\(t["agent"].s)"
            Composer(thread: thread, project: t["project"].i64, configs: t["configs"].arr.isEmpty ? Client.shared.doc(optsKey).root["options"] : t["configs"],
                     running: t["status"].s == "running" || t["status"].s == "starting")
                .uses(optsKey)
        }
        .background(Theme.bg)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar(.hidden, for: .tabBar)
        .toolbar {
            ToolbarItem(placement: .principal) {
                Button { switcher = true } label: {
                    VStack(spacing: 0) {
                        HStack(spacing: 3) {
                            Text(threadTitle(t)).font(.subheadline.weight(.semibold)).lineLimit(1)
                            Image(systemName: "chevron.down").font(.caption2.weight(.bold)).foregroundStyle(Theme.accent)
                        }
                        HStack(spacing: 5) {
                            Text(projectName(t["project"].i64) + " · " + t["agent"].s).font(.caption2).foregroundStyle(Theme.dim)
                            if let wt = t["worktree_name"].str {
                                Text(wt).font(.system(size: 10, design: .monospaced)).foregroundStyle(Theme.rev)
                                    .padding(.horizontal, 4).overlay(RoundedRectangle(cornerRadius: 3).stroke(Theme.rev.opacity(0.5)))
                            }
                        }
                    }
                    .foregroundStyle(Theme.ink)
                }
            }
            ToolbarItem(placement: .topBarTrailing) {
                Menu {
                    Section {
                        Button { nav.open(.changes(thread: thread, root: t["root"].i64, turn: turn)) } label: {
                            Label("\(L("mobile-changes"))  \(L("mobile-changes-n", ["n": nchanges]))", systemImage: "plusminus")
                        }
                        Button { nav.open(.files(root: t["root"].i64, path: "", thread: thread)) } label: {
                            Label(L("mobile-files"), systemImage: "folder")
                        }
                        Button { nav.open(.terminal(root: t["root"].i64, name: t["worktree_name"].str ?? projectName(t["project"].i64))) } label: {
                            Label(L("mobile-terminal"), systemImage: "terminal")
                        }
                    }
                    Section {
                        Button { nav.open(.draft(project: t["project"].i64)) } label: {
                            Label(L("mobile-new-in-project", ["p": projectName(t["project"].i64)]), systemImage: "square.and.pencil")
                        }
                        Button { Client.shared.cmd(["op": "mark", "thread": thread, "what": "pin", "value": t["pinned"].bool ? 0 : 1]) } label: {
                            Label(t["pinned"].bool ? L("mobile-unpin") : L("mobile-pin"), systemImage: "pin")
                        }
                        Button { Client.shared.cmd(["op": "mark", "thread": thread, "what": "archive", "value": 1]) } label: {
                            Label(L("mobile-archive"), systemImage: "archivebox")
                        }
                    }
                    if t["status"].s == "running" {
                        Button(role: .destructive) { Client.shared.cmd(["op": "stop", "thread": thread]) } label: { Label(L("mobile-stop"), systemImage: "stop.circle") }
                    }
                } label: {
                    Image(systemName: "ellipsis.circle")
                        .overlay(alignment: .topTrailing) {
                            if nchanges > 0 {
                                Text("\(nchanges)").font(.system(size: 9, weight: .bold, design: .monospaced))
                                    .padding(.horizontal, 3).background(Theme.accent, in: Capsule()).foregroundStyle(Theme.onAccent)
                                    .offset(x: 7, y: -6)
                            }
                        }
                }
            }
        }
        .sheet(isPresented: $switcher) { SwitcherSheet(current: thread, project: t["project"].i64).presentationDetents([.medium, .large]) }
        .uses("thread:\(thread)", changesKey)
        .onAppear { if t["unseen"].bool { Client.shared.cmd(["op": "seen", "thread": thread, "turn": turn]) } }
    }
}

@MainActor func projectName(_ id: Int64) -> String {
    Client.shared.doc("projects").root["projects"].arr.first { $0["id"].i64 == id }?["name"].s ?? ""
}

/// The entries of one page (64 items): which items, of what kind; each item's content is its own key.
struct PageView: View {
    let thread: Int64
    let page: Int
    var body: some View {
        let key = "page:\(thread):\(page)"
        let entries = Client.shared.doc(key).root["entries"].arr
        // (in a stack, not on the ForEach: with no entries yet there would be no view to use the key, and none would come)
        VStack(alignment: .leading, spacing: 10) {
            if entries.isEmpty {   // (a skeleton till the page comes: a lazy stack does not show a view of no height, nor say it appeared)
                ForEach(0..<3, id: \.self) { _ in RoundedRectangle(cornerRadius: Theme.radius).fill(Theme.fill).frame(height: 18).opacity(0.6) }
            }
            ForEach(entries, id: \.["seq"].int) { e in ItemView(thread: thread, seq: e["seq"].int, kind: e["kind"].int) }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .uses(key)
    }
}

struct ItemView: View {
    let thread: Int64
    let seq: Int
    let kind: Int
    @State private var open = false

    var body: some View {
        let key = "item:\(thread):\(seq)"
        let d = Client.shared.doc(key)
        let it = d.root
        Group {
            if !it["loaded"].bool { RoundedRectangle(cornerRadius: Theme.radius).fill(Theme.fill).frame(height: 18).opacity(0.6) }   // (skeleton)
            else {
                switch kind {
                case IT.user, IT.steer:
                    HStack { Spacer(minLength: 40); Text(it["text"].s).padding(.horizontal, 12).padding(.vertical, 8)
                        .background(Theme.accent, in: RoundedRectangle(cornerRadius: 16)).foregroundStyle(Theme.onAccent) }
                case IT.text:
                    StreamedText(text: it["text"].s, done: it["status"].int != TS.running && it["status"].int != TS.pending)
                case IT.thought:
                    Text(it["text"].s).font(.footnote).italic().foregroundStyle(Theme.dim).lineLimit(open ? nil : 2).onTapGesture { open.toggle() }
                case IT.tool, IT.permission:
                    ToolRow(it: it, open: $open)
                case IT.error:
                    Text(coreText(it["text"].s)).font(.footnote).foregroundStyle(Theme.err)
                case IT.plan:
                    PlanView(text: it["text"].s)
                default:
                    Text(coreText(it["text"].s)).font(.footnote).foregroundStyle(Theme.dim)
                }
            }
        }
        .transition(.opacity)
        .animation(.easeOut(duration: 0.2), value: it["loaded"].bool)   // (the content fades in when it comes)
        .uses(key)
    }
}

/// An answer as Markdown, parsed again only where it grows (MarkdownView's streaming source); code blocks colored by
/// src/syntax, as the window colors them.
struct StreamedText: View {
    let text: String
    let done: Bool
    @State private var source = StreamingMarkdownSource()
    var body: some View {
        StreamingMarkdownReader(source) { MarkdownView($0) }
            .markdownCodeBlockStyle(YCodeBlock())
            .font(.body).foregroundStyle(Theme.ink).textSelection(.enabled)
            .onAppear { source.text = text; if done { source.finishStreaming() } }
            .onChange(of: text) { _, t in source.text = t }
            .onChange(of: done) { _, d in if d { source.finishStreaming() } }
    }
}

struct YCodeBlock: MarkdownCodeBlockStyle {
    func makeBody(configuration: Configuration) -> some View { CodeBlockView(language: configuration.language, code: configuration.code) }
}

/// A code block: its language and a copy button over the lines, colored by YCode's lexers; long lines scroll sideways.
struct CodeBlockView: View {
    let language: String?
    let code: String
    var body: some View {
        let j = Client.shared.highlight(lang: language, code: code)
        let kinds = j["kinds"].arr.map(\.s)
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Tag(text: j["language"].str ?? language ?? "")
                Spacer()
                Button { UIPasteboard.general.string = code } label: { Image(systemName: "doc.on.doc").font(.caption) }
            }
            ScrollView(.horizontal, showsIndicators: false) {
                VStack(alignment: .leading, spacing: 1) {
                    ForEach(Array(j["lines"].arr.enumerated()), id: \.offset) { _, l in Text(coloredLine(l, kinds)).font(Theme.mono).fixedSize() }
                }
            }
        }
        .padding(10)
        .background(Theme.code, in: RoundedRectangle(cornerRadius: Theme.radius))
    }
}

/// a line with its colors: k is [start, end, kind, ...] in UTF-16 units (client/views.c), as NSString counts
func coloredLine(_ l: J, _ kinds: [String]) -> AttributedString {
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

/// A tool call folded to a line: its title and state; open, its input and output.
struct ToolRow: View {
    let it: J
    @Binding var open: Bool
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 8) {
                if it["kind"].int == IT.permission {   // (a request: answered or not, not a tool's state)
                    Image(systemName: it["resolved"].bool ? "checkmark.shield" : "shield").foregroundStyle(it["resolved"].bool ? Theme.dim : Theme.wait)
                } else {
                switch it["status"].int {
                case TS.running, TS.pending: ProgressView().controlSize(.mini)
                case TS.failed: Image(systemName: "xmark.circle").foregroundStyle(Theme.err)
                default: Image(systemName: "checkmark.circle").foregroundStyle(Theme.dim)
                }
                }
                Text(coreText(it["title"].str ?? it["text"].s)).font(Theme.mono).foregroundStyle(Theme.ink).lineLimit(1)
                Spacer(minLength: 0)
            }
            if open {
                if let i = it["input"].str, !i.isEmpty { Text(i).font(Theme.mono).foregroundStyle(Theme.dim).textSelection(.enabled) }
                if let o = it["output"].str, !o.isEmpty { Text(o).font(Theme.mono).foregroundStyle(Theme.ink).textSelection(.enabled).lineLimit(40) }
            }
        }
        .padding(.horizontal, 10).padding(.vertical, 7)
        .background(Theme.fill, in: RoundedRectangle(cornerRadius: Theme.radius))
        .contentShape(Rectangle())
        .onTapGesture { withAnimation(.easeOut(duration: 0.16)) { open.toggle() } }
    }
}

/// The request waiting, above the composer: its options as the agent gave them.
struct ApprovalCard: View {
    let thread: Int64
    let ask: J
    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 8) {
                Circle().fill(Theme.wait).frame(width: 8, height: 8)
                Text(coreText(ask["title"].s)).font(.subheadline.weight(.semibold)).lineLimit(2)
            }
            if let detail = ask["detail"].str, !detail.isEmpty {
                Text(detail).font(Theme.mono).lineLimit(6).padding(8).frame(maxWidth: .infinity, alignment: .leading)
                    .background(Theme.code, in: RoundedRectangle(cornerRadius: 6))
            }
            HStack(spacing: 8) {
                ForEach(Array(ask["options"].arr.enumerated()), id: \.offset) { i, o in
                    let id = o["optionId"].str ?? o["id"].str ?? ""
                    let reject = o["kind"].s.hasPrefix("reject") || id.hasPrefix("reject")
                    Button(o["name"].s) { Client.shared.cmd(["op": "permission", "thread": thread, "seq": ask["seq"].int, "option": id]) }
                        .accessibilityIdentifier("ask-" + id)
                        .font(.subheadline.weight(.semibold))
                        .frame(maxWidth: .infinity).padding(.vertical, 9)
                        .background(i == 0 ? Theme.accent : Theme.fill, in: RoundedRectangle(cornerRadius: Theme.radius))
                        .foregroundStyle(i == 0 ? Theme.onAccent : reject ? Theme.err : Theme.accent)
                }
            }
        }
        .padding(12)
        .background(Theme.card, in: RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(Theme.line))
        .padding(.horizontal, 10).padding(.bottom, 6)
    }
}

/// The composer box: the text over a row of ＋, agent · model (with thinking), permission, send (stop while it runs).
/// The choices are the agent's own (ACP configOptions, only what this session reported).
struct Composer: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    let project: Int64
    let configs: J
    var running = false
    var draftAgent: String? = nil
    var onSend: ((String, [String]) -> Void)? = nil
    var extra: AnyView? = nil
    var autofocus = false
    @State private var text = ""
    @FocusState private var focused: Bool
    @State private var picked: [PhotosPickerItem] = []
    @State private var picking = false
    @State private var waiting: [Int32] = []          // pictures sent to the host, their paths not back yet (the "app" view's attached)
    @State private var files: [String] = []           // their paths there, for the message
    private static var nextSeq: Int32 = 1

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            if !files.isEmpty || !waiting.isEmpty {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(files, id: \.self) { f in
                            HStack(spacing: 4) {
                                Image(systemName: "photo").font(.caption)
                                Text((f as NSString).lastPathComponent).font(.caption).lineLimit(1)
                                Button { files.removeAll { $0 == f } } label: { Image(systemName: "xmark").font(.caption2) }
                            }
                            .padding(.horizontal, 8).padding(.vertical, 4).background(Theme.fill, in: RoundedRectangle(cornerRadius: 6))
                        }
                        ForEach(waiting, id: \.self) { _ in ProgressView().controlSize(.mini).padding(6).background(Theme.fill, in: RoundedRectangle(cornerRadius: 6)) }
                    }
                }
            }
            TextField(L("mobile-reply"), text: $text, axis: .vertical)
                .lineLimit(1...8)
                .focused($focused)
                .accessibilityIdentifier("composer")
            HStack(spacing: 6) {
                Menu {
                    Button(L("mobile-attach-photo"), systemImage: "photo") { picking = true }
                    Button(L("mobile-attach-file"), systemImage: "at") { text += "@" }
                } label: { Image(systemName: "plus").frame(width: 28, height: 28).background(Theme.fill, in: Circle()) }
                .accessibilityIdentifier("attach")
                ConfigMenu(thread: thread, configs: configs, category: "model", agent: draftAgent)
                ConfigMenu(thread: thread, configs: configs, category: "mode", agent: nil, icon: "shield")
                if let extra { extra }
                Spacer(minLength: 0)
                if running && text.isEmpty {
                    Button { Client.shared.cmd(["op": "stop", "thread": thread]) } label: {
                        Image(systemName: "stop.fill").font(.system(size: 12)).frame(width: 30, height: 30).background(Theme.ink, in: Circle()).foregroundStyle(Theme.bg)
                    }
                } else {
                    Button(action: send) {
                        Image(systemName: "arrow.up").font(.system(size: 14, weight: .bold)).frame(width: 30, height: 30)
                            .background(text.isEmpty ? Theme.fill : Theme.accent, in: Circle())
                            .foregroundStyle(text.isEmpty ? Theme.dim : Theme.onAccent)
                    }
                    .disabled(text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    .accessibilityIdentifier("send")
                }
            }
            .font(.footnote)
        }
        .padding(.leading, 14).padding(.trailing, 10).padding(.vertical, 10)
        .background(Theme.card, in: RoundedRectangle(cornerRadius: 10))
        .overlay(RoundedRectangle(cornerRadius: 10).stroke(Theme.line))
        .padding(.horizontal, 10).padding(.bottom, 6)
        .onAppear {
            if let q = nav.quote { text += (text.isEmpty ? "" : " ") + "@" + q + " "; nav.quote = nil }
            if autofocus { focused = true }
        }
        .photosPicker(isPresented: $picking, selection: $picked, maxSelectionCount: 4, matching: .images)
        .onChange(of: picked) { _, items in
            for item in items { Task { await attach(item) } }
            picked = []
        }
        .onChange(of: Client.shared.doc("app").ver) { _, _ in
            // a picture's path on the host has come back (EV_ATTACHED, by the seq it was sent with)
            for a in Client.shared.doc("app").root["attached"].arr {
                let seq = Int32(a["seq"].int)
                guard waiting.contains(seq) else { continue }
                waiting.removeAll { $0 == seq }
                if let p = a["path"].str { files.append(p) }
            }
        }
    }

    private func send() {
        let s = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !s.isEmpty else { return }
        if let onSend { onSend(s, files) } else { Client.shared.cmd(["op": "prompt", "thread": thread, "text": s, "files": files]) }
        text = ""
        files = []
    }

    /// a picture from the library, as a PNG to the host (its path comes back in "app"'s attached)
    private func attach(_ item: PhotosPickerItem) async {
        guard let data = try? await item.loadTransferable(type: Data.self), let png = UIImage(data: data)?.pngData() else { return }
        let seq = Composer.nextSeq
        Composer.nextSeq += 1
        await MainActor.run {
            if Client.shared.attach(thread: thread, project: project, seq: seq, kind: 0, name: nil, data: png) { waiting.append(seq) }
        }
    }
}

/// One of the agent's options as a menu in the composer: by its category ("model" also shows the thinking level next
/// to it, "mode" the permission). Nothing when the session has no such option.
struct ConfigMenu: View {
    let thread: Int64
    let configs: J
    let category: String
    let agent: String?
    var icon: String? = nil

    var body: some View {
        let all = configs.arr
        let cfg = all.first { $0["category"].s == category || $0["id"].s == category }
        let thinking = category == "model" ? all.first { $0["category"].s.hasPrefix("thought") || $0["id"].s.hasPrefix("thought") || $0["id"].s == "effort" } : nil
        if let cfg {
            Menu {
                if let agent { Section(L("mobile-agent")) { Text(agent) } }
                Section(category == "model" ? L("mobile-model") : L("mobile-permission")) { choices(cfg) }
                if let thinking { Section(L("mobile-thinking")) { choices(thinking) } }
            } label: {
                HStack(spacing: 4) {
                    if let icon { Image(systemName: icon) }
                    Text(label(cfg, thinking)).lineLimit(1)
                    Image(systemName: "chevron.down").font(.system(size: 9, weight: .bold))
                }
                .padding(.horizontal, 9).padding(.vertical, 5)
                .background(Theme.fill, in: RoundedRectangle(cornerRadius: 6))
                .foregroundStyle(Theme.ink)
            }
        }
    }

    private func name(_ cfg: J, _ value: String) -> String {
        for o in flat(cfg) where o["value"].s == value { return o["name"].str ?? value }
        return value
    }
    private func flat(_ cfg: J) -> [J] { cfg["options"].arr.flatMap { $0["options"].arr.isEmpty ? [$0] : $0["options"].arr } }
    private func label(_ cfg: J, _ thinking: J?) -> String {
        let m = name(cfg, cfg["currentValue"].s)
        if let thinking { return m + " · " + name(thinking, thinking["currentValue"].s) }
        return m
    }
    @ViewBuilder private func choices(_ cfg: J) -> some View {
        ForEach(Array(flat(cfg).enumerated()), id: \.offset) { _, o in
            Button {
                Client.shared.cmd(["op": "set_config", "thread": thread, "id": cfg["id"].s, "value": o["value"].s])
            } label: {
                if o["value"].s == cfg["currentValue"].s { Label(o["name"].s, systemImage: "checkmark") } else { Text(o["name"].s) }
            }
        }
    }
}

/// The agent's plan (its entries' content and status, as the core keeps them: JSON) as a checklist.
struct PlanView: View {
    let text: String
    var body: some View {
        let entries = J(try? JSONSerialization.jsonObject(with: Data(text.utf8))).arr
        VStack(alignment: .leading, spacing: 5) {
            ForEach(Array(entries.enumerated()), id: \.offset) { _, e in
                let st = e["status"].s
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Image(systemName: st == "completed" ? "checkmark.circle.fill" : st == "in_progress" ? "circle.dotted" : "circle")
                        .foregroundStyle(st == "completed" ? Theme.rev : st == "in_progress" ? Theme.run : Theme.dim)
                    Text(e["content"].s).font(.footnote).foregroundStyle(st == "completed" ? Theme.dim : Theme.ink)
                        .strikethrough(st == "completed", color: Theme.dim)
                }
            }
        }
        .padding(10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Theme.fill, in: RoundedRectangle(cornerRadius: Theme.radius))
    }
}
