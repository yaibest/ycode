// The conversation page (v4, research/ycode-手机端会话页v4.html; docs/mobile.md "会话页"): only the conversation. Tool
// calls are drawn by the window's rule (client/toolrow.h): a verb in its state's tense and its object, a sweep over the
// running one, two or more in a row folded to one row; a turn ends with how long it took and, for the last, what it
// changed. A request waiting takes the composer's place. The composer holds the permission (the shield), the model and
// thinking (the agent's mark), the context (the ring). The items are read a page and an item at a time, for the ones
// on screen only (LazyVStack).
import SwiftUI
import MarkdownView
import PhotosUI

/// proto/msg.h's item kinds and tool states
enum IT { static let user = 1, text = 2, thought = 3, tool = 4, plan = 5, permission = 6, error = 7, info = 8, compact = 9, steer = 10 }
enum TS { static let pending = 0, running = 1, done = 2, failed = 3, skipped = 4 }

struct ConversationView: View {
    @Environment(Nav.self) private var nav
    @Environment(\.scenePhase) private var phase
    let thread: Int64
    var embedded = false                  // in the activity sheet (a sub-agent's conversation): its own bar is the sheet's
    @Environment(ActivityPresenter.self) private var outer: ActivityPresenter?   // the sheet's, when embedded
    @State private var own = ActivityPresenter()   // this page's sheet (sub-agents, background tasks)
    @State private var switcher = false
    @State private var seenSent = 0       // the turn whose end was said seen (CMD_THREAD_SEEN), the window's seen_sent
    @State private var reviewedSent = 0   // the turn said reviewed (CMD_REVIEWED)
    @State private var runs = OpenRuns()  // the runs opened (shared by the pieces: a run may go on into the next)
    @State private var trShown = TrShown() // the translations shown (replies', and of messages sent translated)

    var body: some View {
        let t = Client.shared.doc("thread:\(thread)").root
        let rowItems = max(1, t["rows"].int)   // (the C library's pieces of the index, YCC_ROWS: built a piece at a time)
        let pages = (t["count"].int + rowItems - 1) / rowItems
        let turn = t["turns"].int
        let busy = t["status"].s == "running" || t["status"].s == "starting"
        let changesKey = "changes:\(thread):\(max(turn, 1))"
        let changes = Client.shared.doc(changesKey).root["files"].arr
        let sub = t["parent"].i64 > 0   // a sub-agent's own conversation: read only
        let presenter = embedded ? (outer ?? own) : own
        VStack(spacing: 0) {
            // The conversation upside down (the chat apps' way): the scroll view flipped, each row flipped back, the newest
            // first in the content, so it opens at offset 0 and the lazy stack builds from there. Anchored at its bottom
            // instead, a long thread's estimated height (143k points for 4074 items) left the rows at the end never built:
            // a black page on the phone till a swipe (measured, 12-17). Older pieces come in above without moving what shows.
            ScrollView {
                LazyVStack(alignment: .leading, spacing: Space.item) {
                    Color.clear.frame(height: 1)
                    if !busy && !changes.isEmpty { ChangesCard(thread: thread, root: t["root"].i64, turn: turn, files: changes).flipped() }
                    if busy { ThinkingLine(t: t).flipped() }
                    QueueView(thread: thread, queue: t["queue"].arr, held: t["queue_held"].bool).flipped()
                    ForEach((0..<pages).reversed(), id: \.self) { p in
                        PageView(thread: thread, page: p, busy: busy, lastSeq: t["last_seq"].int, runs: runs).flipped()
                    }
                    // nothing yet (the thread's index on its way, nothing kept from before): placeholders at once, never a
                    // black page
                    if pages == 0 && t["count"].isNull { OpeningSkeleton().flipped() }
                }
                .padding(.horizontal, Space.side).padding(.top, 24).padding(.bottom, 12)
            }
            .flipped()
            .modifier(NoEdgeEffect())
            .scrollDismissesKeyboard(.immediately)   // (flipped: the interactive drag would go the wrong way)
            .simultaneousGesture(TapGesture().onEnded { hideKeyboard() })   // (a tap on the conversation: the keyboard away)
            if !linked() { OfflineBar() }
            if !sub { WorktreeBanner(thread: thread, t: t) }
            if !sub { ActivityBar(t: t, presenter: presenter) }
            if sub {
                // (no composer: a sub-agent takes no messages; its requests come in its parent's conversation)
                ParentWaits(parent: t["parent"].i64) {
                    if embedded { presenter.shown = false } else { nav.open(.thread(t["parent"].i64)) }
                }
                .padding(.horizontal, Space.card).padding(.bottom, 6)
                HStack(spacing: 10) {
                    Image(systemName: "eye").font(.footnote).foregroundStyle(Theme.dim)
                    Text(L("mobile-sub-readonly")).font(.footnote).foregroundStyle(Theme.dim)
                    Spacer()
                    if !embedded {
                        Button(L("mobile-sub-open-parent")) { nav.open(.thread(t["parent"].i64)) }.font(.footnote.weight(.semibold))
                    }
                }
                .padding(.horizontal, Space.side).padding(.vertical, 12)
                .background(Theme.bubble)
            } else if !t["ask"]["questions"].arr.isEmpty {   // (the agent asks questions: a form, not a permission)
                QuestionCard(thread: thread, ask: t["ask"])
                    .id(t["ask"]["seq"].int)   // (another request: the form from its start)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            } else if !t["ask"].isNull {
                AskCard(thread: thread, ask: t["ask"], agent: agentName(t["agent"].s), more: max(0, t["pending"].int - 1))
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            } else {
                // the agent's options: what its session reported (EV_CONFIG), else worked out for the thread (its agent not running)
                let optsKey = "topts:\(thread):\(t["agent"].s)"
                Composer(thread: thread, project: t["project"].i64, agent: t["agent"].s,
                         configs: t["configs"].arr.isEmpty ? Client.shared.doc(optsKey).root["options"] : t["configs"],
                         running: busy, threadDoc: t)
                    .uses(optsKey)
                    .transition(.opacity)
            }
        }
        .animation(.easeOut(duration: 0.22), value: t["ask"].isNull)
        .background(Theme.bg)
        .navigationTitle("")
        .navigationBarTitleDisplayMode(.inline)
        .toolbarRole(.editor)   // (the back button without the last page's title: room for this one's)
        // (the scroll view upside down tells the bar it sits at the top: the bar's own background, or the rows show under it)
        .toolbarBackground(Theme.bg, for: .navigationBar)
        .toolbarBackground(.visible, for: .navigationBar)
        .toolbar(.hidden, for: .tabBar)
        .toolbar {
            BareItem(placement: .topBarLeading) {
                Button { switcher = true } label: {
                    VStack(alignment: .leading, spacing: 0) {
                        Text(threadTitle(t)).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.ink).lineLimit(1)
                        HStack(spacing: 4) {
                            Text(subtitle(t)).lineLimit(1)
                            if busy { Text(L("mobile-status-running")).foregroundStyle(Theme.run) }
                            else if !t["ask"].isNull { Text(L("mobile-status-waiting")).foregroundStyle(Theme.wait) }
                        }
                        .font(.caption2).foregroundStyle(Theme.dim)
                    }
                    .frame(maxWidth: 180, alignment: .leading)
                }
            }
            // (two items, a fixed space between: on iOS 26 and later each its own glass, not one capsule; the title narrow
            // enough that the system does not fold them into its overflow menu, where "more" took two taps)
            if !sub && !embedded {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { nav.open(.draft(project: t["project"].i64)) } label: { Image(systemName: "square.and.pencil").font(.system(size: 17)) }
                        .accessibilityLabel(L("mobile-new-thread-here"))
                }
                TrailingSpace()
                ToolbarItem(placement: .topBarTrailing) { MoreMenu(thread: thread, t: t, nchanges: changes.count, busy: busy) }
            }
        }
        .environment(presenter)
        .environment(trShown)
        .sheet(isPresented: Binding(get: { !embedded && own.shown }, set: { own.shown = $0 })) {
            ActivitySheet(thread: thread, presenter: own)
        }
        .sheet(isPresented: $switcher) { SwitcherSheet(current: thread, project: t["project"].i64).presentationDetents([.medium, .large]) }
        .uses("thread:\(thread)", changesKey, "agents")
        .onAppear {
            look(t)
            #if DEBUG
            Client.shared.perfOpened()
            #endif
        }
        #if DEBUG
        .overlay(alignment: .topLeading) {   // (the UI tests read how the opening went)
            PerfProbe().frame(width: 1, height: 1).uses("link")
        }
        #endif
        .onChange(of: Client.shared.doc("thread:\(thread)").ver) { _, _ in
            let now = Client.shared.doc("thread:\(thread)").root
            look(now)
            #if DEBUG
            if !now["cached"].bool && !now["count"].isNull { Client.shared.perfLive() }
            #endif
        }
        .onChange(of: phase) { _, _ in look(Client.shared.doc("thread:\(thread)").root) }
    }

    /// The window's rule (ui/view.c notifications): while the thread is on screen and the app in front, a turn's end is
    /// seen once it ends, and a turn waiting for review is accepted (looked at); the core keeps both, so the window, the
    /// list and the Dock know too.
    private func look(_ t: J) {
        guard phase == .active, t["id"].i64 == thread, !t["cached"].bool, t["parent"].i64 == 0 else { return }   // (the kept copy is not
                                                                                                                // what is now; a sub-agent's has no turns of its own)
        #if DEBUG
        if ProcessInfo.processInfo.environment["YCODE_NOLOOK"] != nil { return }   // (measuring on someone's real threads: change nothing)
        #endif
        let busy = t["status"].s == "running" || t["status"].s == "starting"
        let turns = t["turns"].int
        if !busy && turns > seenSent {
            seenSent = turns
            Client.shared.cmd(["op": "seen", "thread": thread, "turn": turns])
        }
        let review = t["review"]["turn"].int
        if review > 0 && review != reviewedSent {
            reviewedSent = review
            Client.shared.cmd(["op": "reviewed", "thread": thread, "turn": review])
        }
    }

    private func subtitle(_ t: J) -> String {
        var parts = [projectName(t["project"].i64), agentName(t["agent"].s)]
        if let wt = t["worktree_name"].str { parts.append(wt) }
        if t["bg_agents"].int > 0 { parts.append(L("chat-agents-running", ["n": t["bg_agents"].int])) }   // (the window's title bar has them)
        else if t["bg_tasks"].int > 0 { parts.append(L("chat-background", ["n": t["bg_tasks"].int])) }
        return parts.filter { !$0.isEmpty }.joined(separator: " · ")
    }
}

@MainActor func projectName(_ id: Int64) -> String {
    Client.shared.doc("projects").root["projects"].arr.first { $0["id"].i64 == id }?["name"].s ?? ""
}

@MainActor func agentName(_ id: String) -> String {
    Client.shared.doc("agents").root["agents"].arr.first { $0["id"].s == id }?["name"].s ?? id
}

/// a toolbar item without the glass round it (iOS 26 and later): the title, as plain text over the page
struct BareItem<C: View>: ToolbarContent {
    let placement: ToolbarItemPlacement
    @ViewBuilder let content: () -> C
    var body: some ToolbarContent {
        if #available(iOS 26.0, *) { ToolbarItem(placement: placement, content: content).sharedBackgroundVisibility(.hidden) }
        else { ToolbarItem(placement: placement, content: content) }
    }
}

/// a fixed space between two toolbar items (iOS 26 and later: they get a glass each); none before
struct TrailingSpace: ToolbarContent {
    var body: some ToolbarContent {
        if #available(iOS 26.0, *) { ToolbarSpacer(.fixed, placement: .topBarTrailing) }
    }
}

/// the link to the computer is up: commands go (otherwise the library drops them, ycc-not-connected)
@MainActor func linked() -> Bool { Client.shared.doc("app").root["link"]["state"].s == "up" }

/// Over the composer while the computer is not reached: which one it is connecting to, or why not. What is written
/// stays; sending, stopping and answering wait for the link (the library would drop them).
struct OfflineBar: View {
    var body: some View {
        let app = Client.shared.doc("app").root
        let envs = Client.shared.doc("envs").root
        let name = envs["envs"].arr.first { $0["id"].s == envs["current"].s }?["name"].s ?? ""
        let link = app["link"]
        let text = envs["current"].s.isEmpty ? L("mobile-link-none")
            : link["failed"].bool ? L("mobile-link-down", ["name": name, "why": L(link["status"].s)]) : L("mobile-link-connecting", ["name": name])
        HStack(spacing: 8) {
            if link["failed"].bool || envs["current"].s.isEmpty { Image(systemName: "wifi.exclamationmark").foregroundStyle(Theme.wait) }
            else { ProgressView().controlSize(.mini) }
            Text(text).font(.footnote).foregroundStyle(Theme.dim).lineLimit(2)
            Spacer(minLength: 0)
        }
        .padding(.horizontal, Space.side).padding(.vertical, 8)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("offline-bar")
        .uses("envs", "app")
    }
}

/// The menu at the top right: what to look at, the thread's own, and the rest.
struct MoreMenu: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    let t: J
    let nchanges: Int
    let busy: Bool
    @State private var renaming = false
    @State private var name = ""
    @State private var deleting = false
    var body: some View {
        Menu {
            Section {
                Button { nav.open(.changes(thread: thread, root: t["root"].i64, turn: t["turns"].int)) } label: {
                    Label("\(L("mobile-changes"))  \(L("mobile-changes-n", ["n": nchanges]))", systemImage: "plusminus")
                }
                Button { nav.open(.files(root: t["root"].i64, path: "", thread: thread)) } label: { Label(L("mobile-files"), systemImage: "folder") }
                Button { nav.open(.terminal(root: t["root"].i64, name: t["worktree_name"].str ?? projectName(t["project"].i64))) } label: {
                    Label(L("mobile-terminal"), systemImage: "terminal")
                }
            }
            Section {
                Button { name = t["title"].str.map(coreText) ?? ""; renaming = true } label: { Label(L("mobile-rename"), systemImage: "pencil") }
                if Theme.canMarkUnread(t) {   // (stays so until the thread is left and opened again)
                    Button { Client.shared.cmd(["op": "mark", "thread": thread, "what": "unread", "value": t["unseen"].bool ? 0 : 1]) } label: {
                        Label(t["unseen"].bool ? L("mobile-mark-read") : L("mobile-mark-unread"), systemImage: t["unseen"].bool ? "checkmark.circle" : "circle.fill")
                    }
                }
                Button { Client.shared.cmd(["op": "mark", "thread": thread, "what": "pin", "value": t["pinned"].bool ? 0 : 1]) } label: {
                    Label(t["pinned"].bool ? L("mobile-unpin") : L("mobile-pin"), systemImage: "pin")
                }
                Button { Client.shared.cmd(["op": "mark", "thread": thread, "what": "snooze", "value": Int(Date().timeIntervalSince1970) + 3 * 3600]) } label: {
                    Label(L("mobile-snooze"), systemImage: "clock")
                }
            }
            WorktreeMenu(thread: thread, t: t, busy: busy)
            Section {
                if busy {
                    Button(role: .destructive) { Client.shared.cmd(["op": t["force_stop"].bool ? "force_stop" : "stop", "thread": thread]) } label: {
                        Label(L("mobile-stop"), systemImage: "stop.circle")
                    }
                }
                Button(role: .destructive) { Client.shared.cmd(["op": "mark", "thread": thread, "what": "archive", "value": 1]) } label: {
                    Label(L("mobile-archive"), systemImage: "archivebox")
                }
                Button(role: .destructive) { deleting = true } label: { Label(L("mobile-delete-thread"), systemImage: "trash") }
                    .disabled(busy || !linked())
            }
        } label: { Image(systemName: "ellipsis").font(.system(size: 17, weight: .semibold)).frame(width: 28, height: 28) }
        .accessibilityLabel(L("mobile-a11y-more"))
        .accessibilityIdentifier("more")
        .sheet(isPresented: $deleting) { DeleteThreadSheet(thread: thread, t: t).environment(nav) }
        .alert(L("mobile-rename"), isPresented: $renaming) {
            TextField(L("mobile-name"), text: $name)
            Button(L("mobile-cancel"), role: .cancel) {}
            Button(L("mobile-done")) {
                let n = name.trimmingCharacters(in: .whitespacesAndNewlines)
                if !n.isEmpty { Client.shared.cmd(["op": "rename_thread", "thread": thread, "title": n]) }
            }
        }
    }
}

/// The messages queued after the turn (the core keeps them): each a dashed bubble; long press to send it now, edit it or
/// take it out. Held (the turn before was stopped or failed): a line to go on.
struct QueueView: View {
    let thread: Int64
    let queue: [J]
    let held: Bool
    @State private var editing: J? = nil
    @State private var text = ""
    var body: some View {
        if !queue.isEmpty {
            VStack(alignment: .trailing, spacing: 8) {
                ForEach(queue, id: \.["id"].int) { q in
                    HStack {
                        Spacer(minLength: 48)
                        VStack(alignment: .trailing, spacing: 4) {
                            if q["cards"].arr.isEmpty { Text(q["text"].s).font(.callout).foregroundStyle(Theme.dim).lineLimit(6) }
                            else {   // (another conversation's report: what it is and from whom)
                                ForEach(Array(q["cards"].arr.enumerated()), id: \.offset) { _, c in
                                    Text(L(c["how"].str ?? c["label"].s) + " · " + cardFrom(c)).font(.footnote).foregroundStyle(Theme.dim).lineLimit(2)
                                }
                            }
                            Text(L("mobile-queued")).font(.caption2).foregroundStyle(Theme.faint)
                        }
                        .padding(.horizontal, 16).padding(.vertical, 10)
                        .overlay(RoundedRectangle(cornerRadius: 20, style: .continuous).strokeBorder(Theme.line, style: StrokeStyle(lineWidth: 1, dash: [4, 3])))
                        .contextMenu {
                            Button(L("mobile-queue-send-now"), systemImage: "arrow.up.circle") { act("send_now", q) }
                            Button(L("mobile-queue-edit"), systemImage: "pencil") { text = q["text"].s; editing = q }
                            Button(L("mobile-remove"), systemImage: "trash", role: .destructive) { act("remove", q) }
                        }
                    }
                }
                if held {
                    HStack(spacing: 10) {
                        Text(L("mobile-queue-held")).font(.footnote).foregroundStyle(Theme.dim)
                        Button(L("mobile-queue-resume")) { Client.shared.cmd(["op": "queue", "thread": thread, "action": "resume"]) }.font(.footnote.weight(.semibold))
                    }
                }
            }
            .frame(maxWidth: .infinity, alignment: .trailing)
            .alert(L("mobile-queue-edit"), isPresented: Binding(get: { editing != nil }, set: { if !$0 { editing = nil } })) {
                TextField("", text: $text, axis: .vertical)
                Button(L("mobile-cancel"), role: .cancel) {}
                Button(L("mobile-done")) {
                    if let q = editing, !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                        Client.shared.cmd(["op": "queue", "thread": thread, "action": "edit", "id": q["id"].int, "text": text])
                    }
                }
            }
        }
    }
    private func act(_ action: String, _ q: J) { Client.shared.cmd(["op": "queue", "thread": thread, "action": action, "id": q["id"].int]) }
}

/// Placeholder lines filling a height (the item's estimate): grey bars of uneven lengths; a user's message as a bubble.
struct SkeletonLines: View {
    let height: CGFloat
    var bubble = false
    var body: some View {
        if bubble {
            HStack { Spacer(minLength: 80); RoundedRectangle(cornerRadius: 20, style: .continuous).fill(Theme.fill).frame(height: max(40, height - 4)) }
                .frame(height: height)
        } else {
            let n = max(1, Int(height / 25))
            VStack(alignment: .leading, spacing: 9) {
                ForEach(0..<min(n, 40), id: \.self) { i in
                    RoundedRectangle(cornerRadius: 4).fill(Theme.fill)
                        .frame(maxWidth: i == n - 1 && n > 1 ? 180 : .infinity).frame(height: 14)
                }
            }
            .frame(height: height, alignment: .top)
            .opacity(0.7)
        }
    }
}

/// A thread opening with nothing yet: a message and an answer's worth of placeholders.
struct OpeningSkeleton: View {
    var body: some View {
        VStack(alignment: .leading, spacing: Space.item) {
            SkeletonLines(height: 48, bubble: true)
            SkeletonLines(height: 28)
            SkeletonLines(height: 120)
            SkeletonLines(height: 28)
            SkeletonLines(height: 48, bubble: true)
            SkeletonLines(height: 160)
        }
        #if DEBUG
        .onAppear { Client.shared.skeletons += 1 }
        #endif
    }
}

#if DEBUG
/// the opening's numbers for the UI tests, as an accessibility label ("entries=… item=… skeletons=…"), read every 0.2 s
struct PerfProbe: View {
    var body: some View {
        TimelineView(.periodic(from: .now, by: 0.2)) { _ in
            let c = Client.shared
            let l = c.doc("link").root
            Color.clear.accessibilityElement().accessibilityIdentifier("perf-probe")
                .accessibilityLabel(String(format: "entries=%.0f item=%.0f live=%.0f skeletons=%d rtt=%d ping=%d first_n=%d p50=%d p90=%d max=%d vc_hits=%d vc_files=%d",
                                           c.entriesMs, c.itemMs, c.liveMs, c.skeletons, l["rtt_ms"].int, l["ping_ms"].int, l["first"]["n"].int,
                                           l["first"]["p50_ms"].int, l["first"]["p90_ms"].int, l["first"]["max_ms"].int,
                                           l["viewcache"]["hits"].int, l["viewcache"]["files"].int))
        }
    }
}
#endif

// MARK: - pages and items

/// The entries of one page (64 items): which items, of what kind, the runs of tool calls and the turns' ends; each
/// item's content is its own key.
/// iOS 26 and later: no blur at the scroll view's edges (flipped, the system laid it over the whole conversation)
struct NoEdgeEffect: ViewModifier {
    func body(content: Content) -> some View {
        if #available(iOS 26.0, *) { content.scrollEdgeEffectHidden(true, for: .all) } else { content }
    }
}

extension View {
    /// upside down (the conversation's scroll view, and each of its rows back)
    func flipped() -> some View { scaleEffect(x: 1, y: -1, anchor: .center) }
}

/// The view kept at the end while it is there (iOS 18: the bottom anchor for size changes too, and whether the person
/// scrolled up; before 18 the first layout's anchor and the explicit scrolls only)
struct StickToEnd: ViewModifier {
    @Binding var atEnd: Bool
    func body(content: Content) -> some View {
        if #available(iOS 18.0, *) {
            content
                .defaultScrollAnchor(.bottom, for: .sizeChanges)
                .onScrollGeometryChange(for: Bool.self) { g in
                    g.contentOffset.y + g.containerSize.height >= g.contentSize.height - 60
                } action: { _, now in atEnd = now }
        } else { content }
    }
}

/// the runs of tool calls opened (their first's seq), for the whole conversation
@Observable final class OpenRuns { var set: Set<Int> = [] }

struct PageView: View {
    let thread: Int64
    let page: Int
    let busy: Bool
    let lastSeq: Int
    let runs: OpenRuns
    private var opened: Set<Int> { runs.set }

    // (a plain stack: the entries straight in the conversation's lazy stack, or in a lazy stack of the page's own, were
    // never built under the bottom anchor (measured blank, 12-17); a page's 64 are built together)
    var body: some View {
        let key = "rows:\(thread):\(page)"
        let entries = Client.shared.doc(key).root["entries"].arr
        VStack(alignment: .leading, spacing: Space.item) {
            if entries.isEmpty {   // (a skeleton till the page comes: a lazy stack does not show a view of no height, nor say it appeared)
                SkeletonLines(height: 120)
                    #if DEBUG
                    .onAppear { Client.shared.skeletons += 1 }
                    #endif
            }
            // (a closed run's members are no rows at all: an empty one would still take the stack's spacing)
            ForEach(entries.filter { $0["in_run"].int == 0 || opened.contains($0["in_run"].int) }, id: \.["seq"].int) { e in
                VStack(alignment: .leading, spacing: Space.item) { entry(e) }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    #if DEBUG
                    .onAppear { Client.shared.perfMark(entries: true) }
                    #endif
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .uses(key)
    }

    @ViewBuilder private func entry(_ e: J) -> some View {
        let seq = e["seq"].int
        let inRun = e["in_run"].int
        if inRun > 0 {
            if opened.contains(inRun) { member(seq: seq, kind: e["kind"].int) }
        } else if !e["run"].isNull {
            let open = opened.contains(seq)
            RunRow(thread: thread, run: e["run"], open: open) { toggle(seq) }
            if open { member(seq: seq, kind: e["kind"].int) }
        } else {
            ItemView(thread: thread, seq: seq, kind: e["kind"].int, live: busy && seq == lastSeq, estimate: estimate(e))
        }
        if !e["end"].isNull { TurnEnd(thread: thread, seq: seq, kind: e["kind"].int, secs: e["end"]["secs"].int) }
    }

    /// an item's height before its content comes, from the index (its bytes and lines): the window's estimate, so the
    /// list does not jump when it does
    private func estimate(_ e: J) -> CGFloat {
        let len = e["len"].int, lines = e["lines"].int
        switch e["kind"].int {
        case IT.user, IT.steer: return min(220, 44 + CGFloat(max(0, max(lines, len / 34))) * 21)
        case IT.text:
            let rows = max(lines + 1, len / 30 + 1)   // (about 30 bytes a line at this width: CJK is 3 bytes a character)
            return min(1400, CGFloat(rows) * 25)
        case IT.plan: return 70
        default: return 28
        }
    }

    /// a run's member, one level in, hanging from a line
    private func member(seq: Int, kind: Int) -> some View {
        HStack(alignment: .top, spacing: 10) {
            Rectangle().fill(Theme.line).frame(width: 1).padding(.leading, 7)
            ItemView(thread: thread, seq: seq, kind: kind, live: false)
        }
    }

    private func toggle(_ seq: Int) {
        withAnimation(.easeOut(duration: 0.16)) { if runs.set.contains(seq) { runs.set.remove(seq) } else { runs.set.insert(seq) } }
    }
}

/// "back to here": to just after the turn before a message, its text into the composer again
struct BackTo { let turn: Int; let fresh: Bool; let text: String }
enum BackKind { case native, fresh }

struct ItemView: View {
    @Environment(TrShown.self) private var trShown: TrShown?
    @Environment(Nav.self) private var nav: Nav?
    @Environment(ActivityPresenter.self) private var presenter: ActivityPresenter?
    @State private var backTo: BackTo?
    let thread: Int64
    let seq: Int
    let kind: Int
    var live = false
    var estimate: CGFloat = 28   // its height till its content comes
    @State private var open = false

    /// how the thread can go back to after `turn` (the window's ui_revert_kind); nil not (running, a sub-agent's, no checkpoints)
    private func backKind(_ turn: Int) -> BackKind? {
        let t = Client.shared.doc("thread:\(thread)").root
        guard turn >= 0, t["parent"].i64 == 0, t["status"].s != "running", t["status"].s != "starting", linked() else { return nil }
        let rv = t["revert"]
        if rv["native"].bool && (rv["handoff"].int == 0 || turn > rv["handoff"].int) { return .native }
        return rv["fresh"].bool ? .fresh : nil
    }

    private func goBack(_ b: BackTo, keep: Bool) {
        Client.shared.cmd(["op": "revert", "thread": thread, "turn": b.turn, "keep": keep, "fresh": b.fresh])
        nav?.refill = b.text
    }

    var body: some View {
        let key = "item:\(thread):\(seq)"
        let it = Client.shared.doc(key).root
        Group {
            if !it["loaded"].bool {
                SkeletonLines(height: estimate, bubble: kind == IT.user || kind == IT.steer)   // (skeleton, about as tall as it will be)
                #if DEBUG
                    .onAppear { Client.shared.skeletons += 1 }
                #endif
            } else {
                switch kind {
                case IT.user, IT.steer:
                    if !it["cards"].arr.isEmpty {   // (another conversation's words, not a person's: Own.swift)
                        MessageCards(thread: thread, cards: it["cards"].arr) { id in presenter?.shown = false; (nav ?? Nav.shared).follow(id) }
                            .contextMenu { Button(L("mobile-copy"), systemImage: "doc.on.doc") { UIPasteboard.general.string = it["text"].s } }
                    } else {
                    VStack(alignment: .trailing, spacing: 6) {
                    HStack {
                        Spacer(minLength: 48)
                        Text(it["text"].s).font(.callout).foregroundStyle(Theme.ink)
                            .lineSpacing(3)
                            .padding(.horizontal, 16).padding(.vertical, 12)
                            .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 20, style: .continuous))
                            .contentShape(.contextMenuPreview, RoundedRectangle(cornerRadius: 20, style: .continuous))
                            .contextMenu {
                                Button(L("mobile-copy"), systemImage: "doc.on.doc") { UIPasteboard.general.string = it["text"].s }
                                if kind == IT.user, let k = backKind(it["turn"].int - 1) {
                                    Button(L(k == .fresh ? "mobile-back-here-fresh" : "mobile-back-here"), systemImage: "arrow.uturn.backward") {
                                        backTo = BackTo(turn: it["turn"].int - 1, fresh: k == .fresh, text: it["text"].s)
                                    }
                                }
                            }
                            .accessibilityIdentifier("user-\(seq)")
                    }
                    if !it["detail"]["send"].isNull, let trShown {   // (translated before it was sent: translation-send.md)
                        SentTranslation(thread: thread, seq: seq, send: it["detail"]["send"], shown: trShown)
                    }
                    }
                    }
                case IT.text:
                    VStack(alignment: .leading, spacing: 10) {
                    #if DEBUG
                    if ProcessInfo.processInfo.environment["YCODE_PLAIN"] != nil { Text(it["text"].s).font(.callout) }   // (measuring: no Markdown)
                    else { StreamedText(text: it["text"].s, done: it["status"].int != TS.running && it["status"].int != TS.pending) }
                    #else
                    StreamedText(text: it["text"].s, done: it["status"].int != TS.running && it["status"].int != TS.pending)
                    #endif
                    if trShown?.set.contains(seq) == true { TranslationView(thread: thread, seq: seq) }
                    }
                case IT.thought:
                    ThoughtRow(text: it["text"].s, live: live, open: $open)
                case IT.tool:
                    ToolLine(thread: thread, it: it, open: $open)
                case IT.permission:
                    Label(it["resolved"].bool ? L("mobile-answered") : L("mobile-waiting-answer"),
                          systemImage: it["resolved"].bool ? "checkmark.shield" : "hand.raised")
                        .font(.footnote).foregroundStyle(it["resolved"].bool ? Theme.dim : Theme.wait)
                case IT.error:
                    Label(coreText(it["text"].s), systemImage: "exclamationmark.triangle").font(.footnote).foregroundStyle(Theme.err)
                case IT.plan:
                    PlanView(text: it["text"].s)
                default:
                    Text(coreText(it["text"].s)).font(.footnote).foregroundStyle(Theme.dim)
                }
            }
        }
        .transition(.opacity)
        .animation(.easeOut(duration: 0.2), value: it["loaded"].bool)   // (the content fades in when it comes)
        .confirmationDialog(L("mobile-revert-title"), isPresented: Binding(get: { backTo != nil }, set: { if !$0 { backTo = nil } }),
                            titleVisibility: .visible, presenting: backTo) { b in
            let busyFolder = Client.shared.doc("thread:\(thread)").root["revert"]["folder_busy"].bool
            if !busyFolder { Button(L("mobile-revert-ok"), role: .destructive) { goBack(b, keep: false) } }
            Button(L("mobile-revert-keep")) { goBack(b, keep: true) }
            Button(L("mobile-cancel"), role: .cancel) {}
        } message: { b in
            let busyFolder = Client.shared.doc("thread:\(thread)").root["revert"]["folder_busy"].bool
            let desc = b.fresh ? (b.turn > 0 ? "mobile-revert-fresh-desc-turn" : "mobile-revert-fresh-desc-start")
                               : (b.turn > 0 ? "mobile-revert-desc-turn" : "mobile-revert-desc-start")
            Text(busyFolder ? L("mobile-revert-other-runs") + "\n\n" + L(desc) : L(desc))
        }
        #if DEBUG
        .onChange(of: it["loaded"].bool) { _, l in if l { Client.shared.perfMark(entries: false) } }
        .onAppear { if it["loaded"].bool { Client.shared.perfMark(entries: false) } }
        #endif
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
            // (the system's sizes, a step under the body's: callout for text, headings from title3 down; Dynamic Type)
            .font(UIFont.preferredFont(forTextStyle: .callout), for: .body)
            .font(UIFont.preferredFont(forTextStyle: .callout), for: .blockQuote)
            .font(boldFont(.title3), for: .h1)
            .font(boldFont(.headline), for: .h2)
            .font(boldFont(.subheadline), for: .h3)
            .font(boldFont(.subheadline), for: .h4)
            .foregroundStyle(Theme.ink).textSelection(.enabled)
            .lineSpacing(5)
            .onAppear { source.text = text; if done { source.finishStreaming() } }
            .onChange(of: text) { _, t in source.text = t }
            .onChange(of: done) { _, d in if d { source.finishStreaming() } }
    }
}

private func boldFont(_ style: UIFont.TextStyle) -> UIFont {
    let f = UIFont.preferredFont(forTextStyle: style)
    return UIFont(descriptor: f.fontDescriptor.withSymbolicTraits(.traitBold) ?? f.fontDescriptor, size: f.pointSize)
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
                Button { UIPasteboard.general.string = code } label: { Image(systemName: "doc.on.doc").font(.caption).frame(width: 32, height: 32).contentShape(Rectangle()) }
                    .accessibilityLabel(L("mobile-copy"))
            }
            ScrollView(.horizontal, showsIndicators: false) {
                VStack(alignment: .leading, spacing: 1) {
                    ForEach(Array(j["lines"].arr.enumerated()), id: \.offset) { _, l in Text(coloredLine(l, kinds)).font(Theme.mono).fixedSize() }
                }
            }
        }
        .padding(10)
        .background(Theme.code, in: RoundedRectangle(cornerRadius: 10))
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

// MARK: - tool rows (the window's rule: client/toolrow.h)

/// a tool kind's symbol
func toolIcon(_ tk: String) -> String {
    switch tk {
    case "read": return "doc.text"
    case "edit": return "pencil"
    case "search": return "magnifyingglass"
    case "execute": return "terminal"
    case "fetch": return "globe"
    case "list": return "folder"
    case "agent": return "person.2"
    default: return "wrench.and.screwdriver"
    }
}

/// A row's words: the verb in its state's tense (dim) and its object; the detail's own words instead when it has them.
func rowWords(_ r: J) -> (verb: String, arg: String) {
    if !r["arg_name"].isNull { return ownWords(r) }   // (one of YCode's own tools: Own.swift)
    if let about = r["about"].str { return (about, "") }
    let verb = r["verb"].str.map { L($0) } ?? ""
    var arg = r["arg"].s
    if r["steps"].int > 0 { arg += " · " + L("chat-agent-steps", ["n": r["steps"].int]) }
    return (verb, arg)
}

/// what the detail adds at the right: how it ended, how long, an edit's counts, a read's lines, a search's finds
func rowMeta(_ r: J) -> String {
    if !r["arg_name"].isNull { return ownMeta(r) }
    var parts: [String] = []
    if r["interrupted"].bool { parts.append(L("chat-tool-interrupted")) }
    else if r["exit"].int != 0, !r["exit"].isNull { parts.append(L("chat-tool-exit", ["n": r["exit"].int])) }
    if r["ms"].int >= 1000 { parts.append(String(format: "%.1fs", Double(r["ms"].int) / 1000)) }
    if r["files"].int > 0, r["add"].int + r["del"].int > 0 { parts.append("+\(r["add"].int) −\(r["del"].int)") }
    else if r["from"].int > 0 { parts.append(L("chat-read-lines", ["from": r["from"].int, "to": r["to"].int])) }
    else if !r["found"].isNull { parts.append(L("chat-search-found", ["n": r["found"].int])) }
    else if r["code"].int >= 400 { parts.append("\(r["code"].int)") }
    return parts.joined(separator: " · ")
}

/// One line of a row: the kind's icon in its state's color, the words (a sweep over them while it runs), the meta, a
/// chevron when it opens.
struct RowLine: View {
    let icon: String
    let verb: String
    let arg: String
    var meta = ""
    var mark = 0              // 1 running, 2 done, 3 failed
    var shimmer = false
    var chevron: Bool? = nil  // nil: none; else open or not
    var sentence = false      // a run's summary: up to two lines, cut at the end (a path is cut in its middle)
    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: icon).font(.system(size: 12, weight: .medium)).frame(width: 16)
                .foregroundStyle(mark == 3 ? Theme.err : Theme.dim)
            (Text(verb.isEmpty ? "" : verb + " ").foregroundStyle(Theme.dim) + Text(arg).foregroundStyle(shimmer ? Theme.dim : Theme.ink))
                .font(.footnote).lineLimit(sentence ? 2 : 1).truncationMode(sentence ? .tail : .middle)
                .shimmer(shimmer)
            Spacer(minLength: 4)
            if !meta.isEmpty { Text(meta).font(.caption2.monospacedDigit()).foregroundStyle(mark == 3 ? Theme.err : Theme.faint).lineLimit(1) }
            if let open = chevron {
                Image(systemName: "chevron.right").font(.system(size: 10, weight: .semibold)).foregroundStyle(Theme.faint)
                    .rotationEffect(.degrees(open ? 90 : 0))
            }
        }
        .frame(minHeight: 28)
        .contentShape(Rectangle())
    }
}

/// A tool call: its row; opened, the command whole, the edit's diffs, the output's last lines.
struct ToolLine: View {
    let thread: Int64
    let it: J
    @Binding var open: Bool
    @Environment(Nav.self) private var nav: Nav?
    @Environment(ActivityPresenter.self) private var presenter: ActivityPresenter?
    var body: some View {
        let r = it["row"]
        let child = it["child"].i64
        let own = it["own"]
        let to = own["now"].isNull || own["thread"].i64 == thread ? 0 : own["thread"].i64   // (a conversation the row is about, still there: a tap goes to it)
        let (verb, arg) = rowWords(r)
        let d = it["detail"]
        VStack(alignment: .leading, spacing: 6) {
            if to > 0 && own["card"].bool {
                SentCard(own: own, row: r) { follow(to) }.modifier(OwnMenu(on: hasMore(it)) { details })
            } else {
            RowLine(icon: toolIcon(r["tk"].s), verb: verb, arg: arg, meta: rowMeta(r), mark: r["mark"].int, shimmer: r["shimmer"].bool,
                    chevron: child > 0 || to > 0 ? false : hasMore(it) ? open : nil)
                .onTapGesture {
                    if child > 0, let presenter { presenter.go(.sub(child)); return }   // (its own conversation, in the sheet)
                    if to > 0 { follow(to); return }
                    if hasMore(it) { withAnimation(.easeOut(duration: 0.16)) { open.toggle() } }
                }
                .accessibilityIdentifier(child > 0 ? "agent-row" : to > 0 ? "own-row" : "")
                .modifier(OwnMenu(on: to > 0 && hasMore(it)) { details })
            }
            if open {
                VStack(alignment: .leading, spacing: 6) {
                    if !own["threads"].arr.isEmpty { OwnList(own: own, go: follow) }   // (instead of the table the agent read)
                    else if let line = d["cmd"]["line"].str { Block(text: "$ " + line) }
                    else if let i = it["input"].str, !i.isEmpty, d["files"].arr.isEmpty { Block(text: i, lines: 8) }
                    ForEach(Array(d["files"].arr.prefix(4).enumerated()), id: \.offset) { _, f in
                        if let diff = f["diff"].str { DiffBlock(path: d["files"].arr.count > 1 ? f["path"].str : nil, diff: diff) }
                    }
                    if d["files"].arr.isEmpty || r["mark"].int == 3, own["threads"].arr.isEmpty || own["more"].int > 0, let o = it["output"].str, !o.isEmpty { Block(text: o, lines: 12, tail: r["mark"].int == 1) }
                }
                .padding(.leading, 24)
                .transition(.opacity)
            }
        }
    }
    /// what went in and what came out, of a row whose tap goes elsewhere
    private var details: some View {
        Button(L("mobile-own-details"), systemImage: "text.alignleft") { withAnimation(.easeOut(duration: 0.16)) { open.toggle() } }
    }
    private func follow(_ id: Int64) {
        presenter?.shown = false   // (from a sub-agent's conversation in the sheet: over the page under it)
        (nav ?? Nav.shared).follow(id)
    }
    private func hasMore(_ it: J) -> Bool {
        !it["detail"].isNull || !(it["input"].str ?? "").isEmpty || !(it["output"].str ?? "").isEmpty
    }
}

/// Monospace text in a block, folded at a number of lines (the first ones, or the last while it still grows).
struct Block: View {
    let text: String
    var lines = 0
    var tail = false
    @State private var all = false
    var body: some View {
        let ls = text.split(separator: "\n", omittingEmptySubsequences: false)
        let cut = lines > 0 && ls.count > lines && !all
        let shown = cut ? (tail ? ls.suffix(lines) : ls.prefix(lines)).joined(separator: "\n") : text
        VStack(alignment: .leading, spacing: 4) {
            Text(shown).font(.system(size: 11.5, design: .monospaced)).foregroundStyle(Theme.ink).textSelection(.enabled)
                .frame(maxWidth: .infinity, alignment: .leading)
            if cut { Button(L("mobile-show-all")) { all = true }.font(.caption) }
        }
        .padding(9)
        .background(Theme.code, in: RoundedRectangle(cornerRadius: 8))
    }
}

/// An edit's diff: added lines green, removed red, folded at 12.
struct DiffBlock: View {
    let path: String?
    let diff: String
    @State private var all = false
    var body: some View {
        let ls = diff.split(separator: "\n", omittingEmptySubsequences: false).filter { !$0.hasPrefix("+++") && !$0.hasPrefix("---") }
        let shown = all ? Array(ls) : Array(ls.prefix(12))
        VStack(alignment: .leading, spacing: 1) {
            if let path { Text(path).font(.caption2.monospaced()).foregroundStyle(Theme.dim).padding(.bottom, 3) }
            ForEach(Array(shown.enumerated()), id: \.offset) { _, l in
                Text(String(l)).font(.system(size: 11, design: .monospaced))
                    .foregroundStyle(l.hasPrefix("+") ? Theme.rev : l.hasPrefix("-") ? Theme.err : l.hasPrefix("@@") ? Theme.dim : Theme.ink)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(l.hasPrefix("+") ? Theme.rev.opacity(0.08) : l.hasPrefix("-") ? Theme.err.opacity(0.08) : .clear)
            }
            if ls.count > 12 && !all { Button(L("mobile-show-all")) { all = true }.font(.caption).padding(.top, 3) }
        }
        .padding(9)
        .background(Theme.code, in: RoundedRectangle(cornerRadius: 8))
    }
}

/// Two or more tool calls in a row: while one runs, that one's row; once all are done, what they did, counted by kind.
struct RunRow: View {
    let thread: Int64
    let run: J
    let open: Bool
    let toggle: () -> Void
    var body: some View {
        let running = run["running"].int
        Group {
            if running > 0 { RunningMember(thread: thread, seq: running, open: open) }
            else {
                let parts = run["counts"].arr.map { L($0[0].s, ["n": $0[1].int]) }
                RowLine(icon: toolIcon(run["tk"].s), verb: "", arg: sentence(parts.joined(separator: L("chat-tools-sep"))),
                        mark: run["failed"].int > 0 ? 3 : 2, chevron: open, sentence: true)
            }
        }
        .onTapGesture(perform: toggle)
    }
    private func sentence(_ s: String) -> String { s.prefix(1).uppercased() + s.dropFirst() }
}

/// a run's row while one of it runs: that one's words and sweep
private struct RunningMember: View {
    let thread: Int64
    let seq: Int
    let open: Bool
    var body: some View {
        let r = Client.shared.doc("item:\(thread):\(seq)").root["row"]
        let (verb, arg) = rowWords(r)
        RowLine(icon: toolIcon(r["tk"].s), verb: verb, arg: arg, mark: 1, shimmer: true, chevron: open)
            .uses("item:\(thread):\(seq)")
    }
}

/// A thought: "Thought" and a chevron; while it streams, "Thinking…" with the sweep.
struct ThoughtRow: View {
    let text: String
    let live: Bool
    @Binding var open: Bool
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            if live { RowLine(icon: "sparkles", verb: "", arg: L("chat-thinking"), mark: 1, shimmer: true) }
            else {
                RowLine(icon: "sparkles", verb: L("chat-thought"), arg: "", mark: 2, chevron: text.isEmpty ? nil : open)
                    .onTapGesture { withAnimation(.easeOut(duration: 0.16)) { open.toggle() } }
                if open { Text(text).font(.footnote).foregroundStyle(Theme.dim).padding(.leading, 24).textSelection(.enabled) }
            }
        }
    }
}

/// The end of a running turn when nothing else moves: "Thinking…" with the sweep (the window's idle line).
struct ThinkingLine: View {
    let t: J
    var body: some View {
        let last = Client.shared.doc("item:\(t["id"].i64):\(t["last_seq"].int)").root
        // (a streamed answer or a running tool shows its own progress)
        if !(last["kind"].int == IT.text && last["status"].int == TS.running) && last["row"]["mark"].int != 1 && last["kind"].int != IT.thought {
            RowLine(icon: "sparkles", verb: "", arg: L("chat-thinking"), mark: 1, shimmer: true)
        }
        Color.clear.frame(height: 0).uses("item:\(t["id"].i64):\(t["last_seq"].int)")
    }
}

/// A turn's end: how long it took ("worked 2m 13s"); under an answer, copy and quote.
struct TurnEnd: View {
    @Environment(Nav.self) private var nav
    @Environment(TrShown.self) private var trShown: TrShown?
    let thread: Int64
    let seq: Int
    let kind: Int
    let secs: Int
    @State private var copied = false
    var body: some View {
        HStack(spacing: 0) {
            if kind == IT.text {
                Button { copy() } label: { Image(systemName: copied ? "checkmark" : "doc.on.doc").target() }
                    .accessibilityLabel(L("mobile-copy"))
                ShareLink(item: Client.shared.doc("item:\(thread):\(seq)").root["text"].s) { Image(systemName: "square.and.arrow.up").target() }
                    .accessibilityLabel(L("mobile-a11y-share"))
                if let trShown { TranslateButton(thread: thread, seq: seq, shown: trShown) }
            }
            Spacer()
            if secs > 0 { Text(L("chat-turn-worked", ["time": duration(secs)])).font(.caption2).foregroundStyle(Theme.faint) }
        }
        .font(.footnote).foregroundStyle(Theme.dim)
        .padding(.top, -14).padding(.bottom, -10).padding(.leading, -13)   // (the targets' room, the icons where they were)
    }
    private func copy() {
        UIPasteboard.general.string = Client.shared.doc("item:\(thread):\(seq)").root["text"].s
        copied = true
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { copied = false }
    }
}

/// "2 min 13 s" as the window writes it (kit_duration_text's units)
func duration(_ s: Int) -> String {
    let f = DateComponentsFormatter()
    f.allowedUnits = s >= 3600 ? [.hour, .minute] : s >= 60 ? [.minute, .second] : [.second]
    f.unitsStyle = .short
    return f.string(from: TimeInterval(s)) ?? "\(s)s"
}

/// The last turn's changes: the files, + and −; a file opens its diff.
struct ChangesCard: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    let root: Int64
    let turn: Int
    let files: [J]
    @State private var all = false
    var body: some View {
        let add = files.reduce(0) { $0 + $1["added"].int }, del = files.reduce(0) { $0 + $1["removed"].int }
        let shown = all ? files : Array(files.prefix(3))
        VStack(spacing: 0) {
            Button { nav.open(.changes(thread: thread, root: root, turn: turn)) } label: {
                HStack {
                    Text(L("mobile-changed-files", ["n": files.count])).foregroundStyle(Theme.ink)
                    Text("+\(add)").foregroundStyle(Theme.rev)
                    Text("−\(del)").foregroundStyle(Theme.err)
                    Spacer()
                    Image(systemName: "chevron.right").font(.caption.weight(.semibold)).foregroundStyle(Theme.faint)
                }
                .font(.footnote).padding(.horizontal, 12).padding(.vertical, 10)
            }
            ForEach(shown, id: \.["path"].s) { f in
                Divider()
                Button { nav.open(.diff(key: "diff:\(thread):\(max(turn, 1)):\(f["path"].s)", path: f["path"].s)) } label: {
                    HStack {
                        Text(f["path"].s).font(.caption.monospaced()).foregroundStyle(Theme.ink).lineLimit(1).truncationMode(.head)
                        Spacer(minLength: 8)
                        Text("+\(f["added"].int)").foregroundStyle(Theme.rev)
                        Text("−\(f["removed"].int)").foregroundStyle(Theme.err)
                    }
                    .font(.caption.monospacedDigit()).padding(.horizontal, 12).padding(.vertical, 8)
                }
                .accessibilityLabel(L("mobile-a11y-file-change", ["path": f["path"].s, "add": f["added"].int, "del": f["removed"].int]))
            }
            if files.count > 3 && !all {
                Divider()
                Button(L("mobile-more-files", ["n": files.count - 3])) { withAnimation { all = true } }
                    .font(.caption).padding(.vertical, 8)
            }
        }
        .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 14))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(Theme.line.opacity(0.6)))
    }
}

/// The conversation's room (v4, 2026-12-17: the first cut was cramped): the text's side margin, the gap between items,
/// the cards' (composer, request) margin.
enum Space {
    static let side: CGFloat = 24
    static let item: CGFloat = 18
    static let card: CGFloat = 14
}

// MARK: - the sweep

/// The running sweep (the window's tool rows and "Thinking…"): a lighter band passing over the text, about every 1.6 s.
struct Shimmer: ViewModifier {
    let on: Bool
    func body(content: Content) -> some View {
        if !on { content } else {
            content.overlay {
                TimelineView(.animation) { tl in
                    let x = tl.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 1.6) / 1.6
                    GeometryReader { g in
                        LinearGradient(colors: [.clear, Theme.ink.opacity(0.85), .clear], startPoint: .leading, endPoint: .trailing)
                            .frame(width: max(40, g.size.width * 0.35))
                            .offset(x: (x * 1.6 - 0.35) * g.size.width)
                    }
                }
                .mask(content)
                .allowsHitTesting(false)
            }
        }
    }
}

extension View {
    func shimmer(_ on: Bool) -> some View { modifier(Shimmer(on: on)) }
}

// MARK: - the request waiting

/// A request waiting, in the composer's place: what it asks, the command or the edit, the agent's options (allow once
/// the primary), a line to tell the agent what to do instead, and deny.
struct AskCard: View {
    let thread: Int64
    let ask: J
    let agent: String
    let more: Int
    @State private var tell = ""
    @FocusState private var telling: Bool

    var body: some View {
        let options = ask["options"].arr
        let reject = options.first { isReject($0) }
        let others = options.filter { !isReject($0) }
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text(L("mobile-ask-kind")).font(.caption).foregroundStyle(Theme.dim)
                if more > 0 { Text("· " + L("mobile-ask-more", ["n": more])).font(.caption).foregroundStyle(Theme.dim) }
            }
            Text(askTitle(ask)).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.ink).lineLimit(3)
            if !ask["own"].isNull {
                if !ask["own"]["rows"].arr.isEmpty || ask["own"]["cut"].bool { OwnAskRows(own: ask["own"], detail: ask["detail"].s) }
            } else if let detail = ask["detail"].str, !detail.isEmpty {
                ScrollView { Text(detail).font(.system(size: 11.5, design: .monospaced)).frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled) }
                    .frame(maxHeight: 96).fixedSize(horizontal: false, vertical: true)
                    .padding(9).background(Theme.code, in: RoundedRectangle(cornerRadius: 10))
            }
            ForEach(Array(others.enumerated()), id: \.offset) { i, o in
                Button { answer(id(o)) } label: {
                    Text(coreText(o["name"].s)).font(.subheadline.weight(i == 0 ? .semibold : .regular)).frame(maxWidth: .infinity).padding(.vertical, 12)
                        .background(i == 0 ? Theme.ink : Color.clear, in: Capsule())
                        .overlay(Capsule().stroke(i == 0 ? Color.clear : Theme.line))
                        .foregroundStyle(i == 0 ? Theme.bg : Theme.ink)
                }
                .accessibilityIdentifier("ask-" + id(o))
            }
            Divider().padding(.top, 2)
            HStack(spacing: 8) {
                Image(systemName: "pencil").font(.footnote).foregroundStyle(Theme.faint)
                TextField(L("mobile-ask-tell", ["agent": agent]), text: $tell).font(.footnote).focused($telling).submitLabel(.send)
                    .onSubmit { deny(reject) }
                if let reject {
                    Button { deny(reject) } label: {
                        Text(reject["name"].str.map { _ in L("mobile-deny") } ?? L("mobile-deny")).font(.footnote)
                            .padding(.horizontal, 12).padding(.vertical, 5).overlay(Capsule().stroke(Theme.line))
                    }
                    .foregroundStyle(Theme.ink)
                    .accessibilityIdentifier("ask-" + id(reject))
                }
            }
        }
        .disabled(!linked())
        .opacity(linked() ? 1 : 0.5)
        .padding(18)
        .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 26, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 26, style: .continuous).stroke(Theme.line.opacity(0.6)))
        .padding(.horizontal, Space.card).padding(.bottom, 6)
    }

    private func id(_ o: J) -> String { o["optionId"].str ?? o["id"].str ?? "" }
    private func isReject(_ o: J) -> Bool { o["kind"].s.hasPrefix("reject") || id(o).hasPrefix("reject") || id(o) == "deny" }
    private func answer(_ option: String) { Client.shared.cmd(["op": "permission", "thread": thread, "seq": ask["seq"].int, "option": option]) }
    /// deny; what was written goes to the agent next (queued after the turn, as any message sent while it runs)
    private func deny(_ reject: J?) {
        let say = tell.trimmingCharacters(in: .whitespacesAndNewlines)
        Client.shared.cmd(["op": "permission", "thread": thread, "seq": ask["seq"].int, "option": reject.map(id) as Any? ?? NSNull()])
        if !say.isEmpty { Client.shared.cmd(["op": "prompt", "thread": thread, "text": say, "files": [String]()]) }
        tell = ""
    }
}

// MARK: - the composer

/// The composer: the text over a row of ＋ and the permission (left), the agent's mark with model · thinking and the
/// context ring (right), send (stop while it runs and nothing is written). (No sweep round its border on a phone.)
struct Composer: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    let project: Int64
    var agent: String
    let configs: J
    var running = false
    var threadDoc: J = J(nil)
    var onSend: ((String, [String]) -> Void)? = nil
    var onPickAgent: ((String) -> Void)? = nil
    var onSetOption: ((String, String) -> Void)? = nil   // a draft: an option chosen before the thread is
    var extra: AnyView? = nil
    var autofocus = false
    @State private var text = ""
    @FocusState private var focused: Bool
    @State private var picked: [PhotosPickerItem] = []
    @State private var picking = false
    @State private var waiting: [Int32] = []          // pictures sent to the host, their paths not back yet (the "app" view's attached)
    @State private var files: [String] = []           // their paths there, for the message
    @State private var steer = false
    @State private var sheet: ComposerSheet?
    private static var nextSeq: Int32 = 1

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            if !files.isEmpty || !waiting.isEmpty {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(files, id: \.self) { f in
                            HStack(spacing: 4) {
                                Image(systemName: "photo").font(.caption)
                                Text((f as NSString).lastPathComponent).font(.caption).lineLimit(1)
                                Button { files.removeAll { $0 == f } } label: { Image(systemName: "xmark").font(.caption2) }
                                    .accessibilityLabel(L("mobile-a11y-remove-attachment"))
                            }
                            .padding(.horizontal, 8).padding(.vertical, 4).background(Theme.fill, in: Capsule())
                        }
                        ForEach(waiting, id: \.self) { _ in ProgressView().controlSize(.mini).padding(6).background(Theme.fill, in: Capsule()) }
                    }
                }
            }
            if let q = Slash.query(text), !agent.isEmpty {
                SlashList(thread: thread, agent: agent, query: q, own: ownCommands, picked: slashPicked)
            } else if let m = Mention.query(text), root != 0 {
                MentionList(root: root, query: m.q) { path in text = String(text[..<m.at]) + "@" + path + " " }
            }
            HStack(alignment: .top, spacing: 8) {
                TextField(placeholder, text: $text, axis: .vertical)
                    .font(.callout)
                    .lineLimit(1...8)
                    .focused($focused)
                    .accessibilityIdentifier("composer")
                // (in here, not in the keyboard's own bar: since iOS 26 that one floats, over the row of buttons below, and takes their taps)
                if focused {
                    Button { focused = false } label: {
                        Image(systemName: "keyboard.chevron.compact.down").font(.system(size: 16)).foregroundStyle(Theme.dim)
                            .frame(width: 30, height: 30).contentShape(Rectangle())
                    }
                    .padding(.vertical, -5)   // (no higher than a line of text)
                    .accessibilityLabel(L("mobile-a11y-hide-keyboard"))
                    .accessibilityIdentifier("hide-keyboard")
                }
            }
            HStack(spacing: 10) {
                Menu {
                    Button(L("mobile-attach-photo"), systemImage: "photo") { picking = true }
                    Button(L("mobile-attach-file"), systemImage: "at") { text += "@" }
                } label: { Image(systemName: "plus").font(.system(size: 15, weight: .medium)).frame(width: 30, height: 30).overlay(Circle().stroke(Theme.line)) }
                .accessibilityLabel(L("mobile-a11y-attach"))
                .accessibilityIdentifier("attach")
                if modeConfig != nil || isACP {
                    Button { sheet = .permission } label: { Image(systemName: shieldIcon).font(.system(size: 15)).foregroundStyle(shieldColor).frame(width: 30, height: 30) }
                        .accessibilityLabel(L("mobile-a11y-permission"))
                }
                if running && canSteer {
                    Button { steer.toggle() } label: {
                        Text(steer ? L("mobile-steer") : L("mobile-queue")).font(.caption.weight(.medium))
                            .padding(.horizontal, 8).padding(.vertical, 4).background(steer ? Theme.wait.opacity(0.18) : Theme.fill, in: Capsule())
                            .foregroundStyle(steer ? Theme.wait : Theme.dim)
                    }
                }
                if let extra { extra }
                Spacer(minLength: 0)
                Button { sheet = .model } label: {
                    HStack(spacing: 5) {
                        if let next = threadDoc["agent_next"]["agent"].str {   // (switched: who answers the next message, its model)
                            AgentMark(agent: next, size: 15)
                            Text(agentName(next) + (threadDoc["agent_next"]["model"].str.map { " · " + $0 } ?? ""))
                                .font(.caption.weight(.semibold)).foregroundStyle(Theme.accent).lineLimit(1)
                        } else {
                            AgentMark(agent: agent, size: 15)
                            Text(modelLabel).font(.caption.weight(.semibold)).foregroundStyle(Theme.ink).lineLimit(1)
                        }
                    }
                    .frame(minHeight: 30).contentShape(Rectangle())
                }
                .accessibilityIdentifier("model")
                if thread != 0, threadDoc["usage"]["context"].int > 0 {
                    Button { sheet = .context } label: { ContextRing(used: threadDoc["usage"]["tokens"].int, size: threadDoc["usage"]["context"].int).frame(width: 30, height: 30).contentShape(Rectangle()) }
                        .accessibilityLabel(L("mobile-a11y-context", ["pct": min(100, threadDoc["usage"]["tokens"].int * 100 / max(1, threadDoc["usage"]["context"].int))]))
                }
                if running && text.isEmpty {
                    Button { Client.shared.cmd(["op": threadDoc["force_stop"].bool ? "force_stop" : "stop", "thread": thread]) } label: {
                        Image(systemName: "stop.fill").font(.system(size: 11)).frame(width: 30, height: 30).background(Theme.ink, in: Circle()).foregroundStyle(Theme.bg)
                    }
                    .accessibilityLabel(L("mobile-stop"))
                    .disabled(!linked())
                    .opacity(linked() ? 1 : 0.4)
                } else {
                    let empty = text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || !linked()
                    Button(action: send) {
                        Image(systemName: "arrow.up").font(.system(size: 14, weight: .bold)).frame(width: 30, height: 30)
                            .background(empty ? Theme.fill : Theme.ink, in: Circle())
                            .foregroundStyle(empty ? Theme.faint : Theme.bg)
                    }
                    .disabled(empty)
                    .accessibilityLabel(L("mobile-a11y-send"))
                    .accessibilityIdentifier("send")
                }
            }
        }
        .padding(.leading, 16).padding(.trailing, 12).padding(.top, 14).padding(.bottom, 11)
        .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 26, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 26, style: .continuous).stroke(Theme.line.opacity(0.6)))
        .padding(.horizontal, Space.card).padding(.bottom, 6)
        .onAppear {
            if text.isEmpty { text = Drafts.text(Drafts.key(thread: thread, project: project)) }   // (what was written and not sent)
            if let q = nav.quote { text += (text.isEmpty ? "" : " ") + "@" + q + " "; nav.quote = nil }
            if autofocus { focused = true }
        }
        .onChange(of: running) { _, r in if !r { steer = false } }
        .onChange(of: nav.refill) { _, r in if let r { text = r; nav.refill = nil; focused = true } }
        .onChange(of: text) { _, now in Drafts.set(Drafts.key(thread: thread, project: project), now) }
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
        .sheet(item: $sheet) { s in
            Group {
                switch s {
                case .model: ModelSheet(thread: thread, agent: agent, configs: configs, locked: running, onPickAgent: onPickAgent, onSetOption: onSetOption,
                                        next: threadDoc["agent_next"]["agent"].str)
                case .permission: PermissionSheet(thread: thread, agent: agent, configs: configs, auto: threadDoc["auto_approve"].bool, acp: isACP, onSetOption: onSetOption)
                case .context: ContextSheet(thread: thread, t: threadDoc, agent: agent)
                }
            }
            .environment(nav)
        }
    }

    private var placeholder: String {
        if running { return steer ? L("mobile-reply-steer") : L("mobile-reply-queued") }
        return thread == 0 ? L("mobile-draft-placeholder", ["agent": agentName(agent)]) : L("mobile-reply")
    }
    private var agentDoc: J { Client.shared.doc("agents").root["agents"].arr.first { $0["id"].s == agent } ?? J(nil) }
    private var isACP: Bool { agentDoc["driver"].s == "acp" }
    private var canSteer: Bool { ["claude", "codex"].contains(agentDoc["driver"].s) }
    private var modeConfig: J? { configs.arr.first { $0["category"].s == "mode" || $0["id"].s == "mode" } }
    private var shieldIcon: String {
        if threadDoc["auto_approve"].bool { return "checkmark.shield.fill" }
        guard let m = modeConfig else { return "shield" }
        let v = m["currentValue"].s.lowercased()
        if dangerous(v) { return "shield.slash.fill" }
        return m["options"].arr.first.map { $0["value"].s } == m["currentValue"].s ? "shield" : "shield.lefthalf.filled"
    }
    private var shieldColor: Color {
        if threadDoc["auto_approve"].bool { return Theme.rev }
        return dangerous(modeConfig?["currentValue"].s.lowercased() ?? "") ? Theme.err : Theme.ink
    }
    private var modelLabel: String {
        let all = configs.arr
        guard let m = all.first(where: { $0["category"].s == "model" || $0["id"].s == "model" }) else { return agentName(agent) }
        var s = optionName(m, m["currentValue"].s)
        if let th = thinkingConfig(all) { s += " · " + optionName(th, th["currentValue"].s) }
        return s
    }

    /// the folder its "@" files are in: the thread's, a draft's project's
    private var root: Int64 {
        if thread != 0 { return threadDoc["root"].i64 }
        return Client.shared.doc("projects").root["projects"].arr.first { $0["id"].i64 == project }?["root"].i64 ?? 0
    }

    /// YCode's own "/" commands offered here (composer.c own_offered): what they need
    private var ownCommands: [OwnCommand] {
        let all = configs.arr
        var out: [OwnCommand] = []
        if all.contains(where: { $0["category"].s == "model" || $0["id"].s == "model" }) { out.append(.model) }
        if thinkingConfig(all) != nil { out.append(.effort) }
        if thread != 0 { out.append(.rename) }
        out.append(.clear)
        return out
    }

    private func slashPicked(_ e: SlashEntry) {
        if let own = e.own, own != .rename { text = ""; doOwn(own, args: "") }
        else { text = "/" + e.name + " " }   // (the rest written after it, then sent)
    }

    private func doOwn(_ own: OwnCommand, args: String) {
        switch own {
        case .model, .effort: sheet = .model
        case .rename: Client.shared.cmd(["op": "rename_thread", "thread": thread, "title": args])
        case .clear: nav.open(.draft(project: project))
        }
    }

    /// "/name args" sent: YCode's own done here (true), the rest go to the agent as text
    private func ownSent(_ s: String) -> Bool {
        guard s.hasPrefix("/") else { return false }
        let word = s.dropFirst().prefix { !$0.isWhitespace }
        let args = s.dropFirst(1 + word.count).trimmingCharacters(in: .whitespacesAndNewlines)
        guard let own = OwnCommand(rawValue: String(word)), ownCommands.contains(own) else { return false }
        if (own == .model || own == .effort) && !args.isEmpty { return false }   // ("/model opus": the agent's own)
        if own == .rename && args.isEmpty { return false }
        doOwn(own, args: args)
        return true
    }

    private func send() {
        let s = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !s.isEmpty, linked() else { return }   // (not reached: what is written stays)
        if ownSent(s) { text = ""; Drafts.set(Drafts.key(thread: thread, project: project), ""); return }
        if let onSend { onSend(s, files) }
        else { Client.shared.cmd(["op": "prompt", "thread": thread, "text": s, "files": files, "steer": running && steer]) }
        text = ""
        files = []
        Drafts.set(Drafts.key(thread: thread, project: project), "")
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

enum ComposerSheet: String, Identifiable { case model, permission, context; var id: String { rawValue } }

/// a mode value that lets everything through (Claude's bypassPermissions, Codex's full access, an ACP agent's own)
func dangerous(_ v: String) -> Bool { v.contains("bypass") || v.contains("full") || v.contains("danger") || v.contains("yolo") }

/// an option's name as the agent gave it, translated when it is one of the core's
func optionName(_ cfg: J, _ value: String) -> String {
    for o in flatOptions(cfg) where o["value"].s == value { return coreText(o["name"].str ?? value) }
    return coreText(value)
}
func flatOptions(_ cfg: J) -> [J] { cfg["options"].arr.flatMap { $0["options"].arr.isEmpty ? [$0] : $0["options"].arr } }
func thinkingConfig(_ all: [J]) -> J? {
    all.first { $0["category"].s.hasPrefix("thought") || $0["id"].s.hasPrefix("thought") || $0["id"].s == "effort" || $0["id"].s == "thinking" }
}

/// An agent's mark: a rounded square in its maker's color with its first letters.
struct AgentMark: View {
    let agent: String
    var size: CGFloat = 22
    var body: some View {
        let a = Client.shared.doc("agents").root["agents"].arr.first { $0["id"].s == agent }
        let brand = a?["brand"].s ?? agent
        let name = a?["name"].s ?? agent
        RoundedRectangle(cornerRadius: size * 0.28, style: .continuous)
            .fill(color(brand))
            .frame(width: size, height: size)
            .overlay(Text(initials(name)).font(.system(size: size * 0.42, weight: .heavy)).foregroundStyle(.white))
            .accessibilityHidden(true)   // (its name is beside it)
    }
    private func color(_ b: String) -> Color {
        if b.contains("claude") { return Color(red: 0.85, green: 0.47, blue: 0.34) }
        if b.contains("codex") || b.contains("openai") { return Color(red: 0.06, green: 0.64, blue: 0.5) }
        if b.contains("gemini") || b.contains("antigravity") { return Color(red: 0.26, green: 0.52, blue: 0.96) }
        return Color(uiColor: .systemGray)
    }
    private func initials(_ n: String) -> String {
        let w = n.split(separator: " ")
        return w.count > 1 ? String(w[0].prefix(1) + w[1].prefix(1)) : String(n.prefix(2))
    }
}

/// How full the context is: a ring, orange past 80 %, red past 95 %.
struct ContextRing: View {
    let used: Int
    let size: Int
    var body: some View {
        let f = size > 0 ? min(1, Double(used) / Double(size)) : 0
        ZStack {
            Circle().stroke(Theme.fill, lineWidth: 2.5)
            Circle().trim(from: 0, to: f).stroke(f > 0.95 ? Theme.err : f > 0.8 ? Theme.wait : Theme.dim, style: StrokeStyle(lineWidth: 2.5, lineCap: .round))
                .rotationEffect(.degrees(-90))
        }
        .frame(width: 17, height: 17)
    }
}

// MARK: - the composer's sheets

/// The model sheet, in two tabs. Model: the thinking level at the top (a segmented control), then the models this
/// session reported, with a search when there are many. Agent: in a draft, the agent to start with; in a thread, the
/// others to switch to (from the next message). While the turn runs it only shows.
struct ModelSheet: View {
    @Environment(\.dismiss) private var dismiss
    let thread: Int64
    let agent: String
    let configs: J
    let locked: Bool
    var onPickAgent: ((String) -> Void)? = nil
    var onSetOption: ((String, String) -> Void)? = nil
    var next: String? = nil   // another agent lined up for the next message (EV_AGENT_NEXT)
    @State private var tab = 0
    @State private var query = ""
    private static let searchFrom = 8   // models listed before a search is offered

    var body: some View {
        let all = configs.arr
        let model = all.first { $0["category"].s == "model" || $0["id"].s == "model" }
        let thinking = thinkingConfig(all)
        let agents = Client.shared.doc("agents").root["agents"].arr
        let models = model.map(flatOptions) ?? []
        let shown = query.isEmpty ? models : models.filter {
            coreText($0["name"].s).localizedCaseInsensitiveContains(query) || $0["value"].s.localizedCaseInsensitiveContains(query)
        }
        NavigationStack {
            List {
                if locked { Text(L("mobile-busy-locked")).font(.footnote).foregroundStyle(Theme.wait) }
                if tab == 0 {
                    if let thinking {
                        Section(L("mobile-thinking")) {
                            Picker(L("mobile-thinking"), selection: Binding(get: { thinking["currentValue"].s }, set: { set(thinking, $0) })) {
                                ForEach(Array(flatOptions(thinking).enumerated()), id: \.offset) { _, o in Text(coreText(o["name"].s)).tag(o["value"].s) }
                            }
                            .pickerStyle(.segmented)
                            .listRowBackground(Color.clear)
                            .listRowInsets(EdgeInsets())
                        }
                    }
                    if let model {
                        Section(agentName(agent)) {
                            if models.isEmpty { Text(L("mobile-model-none")).foregroundStyle(Theme.dim) }
                            ForEach(Array(shown.enumerated()), id: \.offset) { _, o in
                                Button { set(model, o["value"].s) } label: {
                                    HStack {
                                        VStack(alignment: .leading, spacing: 2) {
                                            Text(coreText(o["name"].s)).foregroundStyle(Theme.ink)
                                            if let d = o["description"].str, !d.isEmpty { Text(coreText(d)).font(.caption).foregroundStyle(Theme.dim).lineLimit(2) }
                                        }
                                        Spacer()
                                        if o["value"].s == model["currentValue"].s { Image(systemName: "checkmark").foregroundStyle(Theme.accent) }
                                    }
                                }
                            }
                        }
                    } else { Text(L("mobile-model-none")).foregroundStyle(Theme.dim) }
                } else if thread == 0 {
                    Section {
                        ForEach(agents, id: \.["id"].s) { a in
                            let usable = a["available"].isNull || a["available"].bool
                            Button { onPickAgent?(a["id"].s); tab = 0 } label: { agentRow(a, usable: usable, current: a["id"].s == agent) }
                                .disabled(!usable)
                                .accessibilityIdentifier("agent-" + a["id"].s)
                        }
                    } footer: { Text(L("mobile-agent-model-note")) }
                } else {
                    let others = agents.filter { $0["id"].s != agent && ($0["available"].isNull || $0["available"].bool) }
                    Section {
                        if let me = agents.first(where: { $0["id"].s == agent }) {
                            if next != nil {   // (its own again: the switch undone)
                                Button { Client.shared.cmd(["op": "set_agent", "thread": thread, "agent": agent]); dismiss() } label: { agentRow(me, usable: true, current: false) }
                                    .accessibilityIdentifier("agent-" + agent)
                            } else { agentRow(me, usable: true, current: true) }
                        }
                        ForEach(others, id: \.["id"].s) { a in
                            NavigationLink(value: a["id"].s) { agentRow(a, usable: true, current: a["id"].s == next) }
                                .accessibilityIdentifier("agent-" + a["id"].s)
                        }
                    } footer: { Text(L("mobile-switch-note")) }
                }
            }
            .modifier(MaybeSearch(on: tab == 0 && models.count >= Self.searchFrom, text: $query, prompt: L("mobile-search-models")))
            .disabled(locked)
            .navigationDestination(for: String.self) { other in
                AgentModels(agent: other) { model in   // (the agent and its model in one step: the switch's next start)
                    var c: [String: Any] = ["op": "set_agent", "thread": thread, "agent": other]
                    if let model { c["model"] = model }
                    Client.shared.cmd(c)
                    dismiss()
                }
            }
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .principal) {
                    Picker("", selection: $tab) {
                        Text(L("mobile-model")).tag(0)
                        Text(L("mobile-agent")).tag(1)
                    }
                    .pickerStyle(.segmented)
                    .frame(width: 200)
                }
                ToolbarItem(placement: .confirmationAction) { Button(L("mobile-done")) { dismiss() } }
            }
        }
        .presentationDetents([.medium, .large])
    }
    private struct MaybeSearch: ViewModifier {
        let on: Bool
        @Binding var text: String
        let prompt: String
        func body(content: Content) -> some View {
            if on { content.searchable(text: $text, placement: .navigationBarDrawer(displayMode: .always), prompt: prompt) } else { content }
        }
    }

    private func set(_ cfg: J, _ value: String) {
        guard !locked else { return }
        if thread == 0 { onSetOption?(cfg["id"].s, value) }
        else { Client.shared.cmd(["op": "set_config", "thread": thread, "id": cfg["id"].s, "value": value]) }
    }
    private func agentRow(_ a: J, usable: Bool, current: Bool) -> some View {
        HStack(spacing: 10) {
            AgentMark(agent: a["id"].s, size: 24).opacity(usable ? 1 : 0.4)
            VStack(alignment: .leading, spacing: 1) {
                Text(a["name"].s).foregroundStyle(usable ? Theme.ink : Theme.dim)
                if let why = a["missing"].str ?? (usable ? nil : L("mobile-not-connected")) { Text(why).font(.caption).foregroundStyle(Theme.dim) }
                else if let d = a["detail"].str { Text(d).font(.caption).foregroundStyle(Theme.dim).lineLimit(1) }
            }
            Spacer()
            if current { Image(systemName: "checkmark").foregroundStyle(Theme.accent) }
        }
    }
}

/// Another agent's models, to switch to it with one of them: what it reported last (agentopts:<agent>, the core keeps an
/// agent's last options), its default first; one never run has only its default.
struct AgentModels: View {
    let agent: String
    let picked: (String?) -> Void
    @State private var query = ""
    var body: some View {
        let key = "agentopts:" + agent
        let all = Client.shared.doc(key).root["options"].arr
        let model = all.first { $0["category"].s == "model" || $0["id"].s == "model" }
        let models = model.map(flatOptions) ?? []
        let shown = query.isEmpty ? models : models.filter {
            coreText($0["name"].s).localizedCaseInsensitiveContains(query) || $0["value"].s.localizedCaseInsensitiveContains(query)
        }
        List {
            Section {
                Button { picked(nil) } label: {
                    Label(L("mobile-agent-default-model"), systemImage: "sparkles").foregroundStyle(Theme.ink)
                }
                .accessibilityIdentifier("agent-model-default")
            }
            if !models.isEmpty {
                Section(L("mobile-model")) {
                    ForEach(Array(shown.enumerated()), id: \.offset) { _, o in
                        Button { picked(o["value"].s) } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(coreText(o["name"].s)).foregroundStyle(Theme.ink)
                                if let d = o["description"].str, !d.isEmpty { Text(coreText(d)).font(.caption).foregroundStyle(Theme.dim).lineLimit(2) }
                            }
                        }
                        .accessibilityIdentifier("agent-model-" + o["value"].s)
                    }
                }
            } else if Client.shared.doc(key).present {
                Text(L("mobile-agent-models-unknown")).font(.footnote).foregroundStyle(Theme.dim)
            }
        }
        .modifier(SearchWhen(on: models.count >= 8, text: $query))
        .navigationTitle(agentName(agent))
        .navigationBarTitleDisplayMode(.inline)
        .uses(key)
    }
    private struct SearchWhen: ViewModifier {
        let on: Bool
        @Binding var text: String
        func body(content: Content) -> some View {
            if on { content.searchable(text: $text, placement: .navigationBarDrawer(displayMode: .always), prompt: L("mobile-search-models")) } else { content }
        }
    }
}

/// The agent's own modes (only what it reported; the one that lets everything through in red), and for an ACP agent
/// YCode's answering for you, apart: it is not one of the agent's modes.
struct PermissionSheet: View {
    @Environment(\.dismiss) private var dismiss
    let thread: Int64
    let agent: String
    let configs: J
    let auto: Bool
    let acp: Bool
    var onSetOption: ((String, String) -> Void)? = nil
    var body: some View {
        let mode = configs.arr.first { $0["category"].s == "mode" || $0["id"].s == "mode" }
        NavigationStack {
            List {
                if let mode {
                    Section { ForEach(Array(flatOptions(mode).enumerated()), id: \.offset) { _, o in
                        Button {
                            if thread == 0 { onSetOption?(mode["id"].s, o["value"].s) }
                            else { Client.shared.cmd(["op": "set_config", "thread": thread, "id": mode["id"].s, "value": o["value"].s]) }
                        } label: {
                            HStack {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(coreText(o["name"].s)).foregroundStyle(dangerous(o["value"].s.lowercased()) ? Theme.err : Theme.ink)
                                    if let d = o["description"].str, !d.isEmpty { Text(coreText(d)).font(.caption).foregroundStyle(Theme.dim) }
                                }
                                Spacer()
                                if o["value"].s == mode["currentValue"].s { Image(systemName: "checkmark").foregroundStyle(Theme.accent) }
                            }
                        }
                    } } footer: { Text(L("mobile-perm-note", ["agent": agentName(agent)])) }
                }
                if acp && thread != 0 {
                    Section {
                        Toggle(isOn: Binding(get: { auto }, set: { Client.shared.cmd(["op": "set_config", "thread": thread, "id": "_auto", "value": $0 ? "1" : "0"]) })) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(L("mobile-auto-title"))
                                Text(L("mobile-auto-desc")).font(.caption).foregroundStyle(Theme.dim)
                            }
                        }
                    } header: { Text(L("mobile-auto-section")) }
                }
            }
            .navigationTitle(L("mobile-permission")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button(L("mobile-done")) { dismiss() } } }
        }
        .presentationDetents([.medium])
    }
}

/// The thread's context and spending; compact when the agent has the command.
struct ContextSheet: View {
    @Environment(\.dismiss) private var dismiss
    let thread: Int64
    let t: J
    let agent: String
    var body: some View {
        let used = t["usage"]["tokens"].int, size = t["usage"]["context"].int
        let driver = Client.shared.doc("agents").root["agents"].arr.first { $0["id"].s == agent }?["driver"].s ?? ""
        NavigationStack {
            List {
                Section {
                    LabeledContent(L("mobile-context-used"), value: "\(count(used)) / \(count(size)) · \(size > 0 ? used * 100 / size : 0)%")
                    ProgressView(value: size > 0 ? min(1, Double(used) / Double(size)) : 0)
                    if let c = t["usage"]["cost"].str, !c.isEmpty { LabeledContent(L("mobile-context-cost"), value: c) }
                }
                if driver == "claude" || driver == "codex" {
                    Section {
                        Button {
                            Client.shared.cmd(["op": "prompt", "thread": thread, "text": "/compact", "files": [String]()])
                            dismiss()
                        } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(L("mobile-compact"))
                                Text(L("mobile-compact-desc")).font(.caption).foregroundStyle(Theme.dim)
                            }
                        }
                    }
                }
            }
            .navigationTitle(L("mobile-context")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button(L("mobile-done")) { dismiss() } } }
        }
        .presentationDetents([.medium])
    }
}

/// whatever has the keyboard lets it go
@MainActor func hideKeyboard() { UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil) }

extension View {
    /// a small icon's touch target: 44 points square (the platform's least), the icon in its middle
    func target() -> some View { frame(width: 44, height: 44).contentShape(Rectangle()) }
}

/// a token count with its unit (K / M / B), as the window writes them (kit_count_text)
func count(_ n: Int) -> String {
    func f(_ v: Double, _ u: String) -> String {
        let s = v < 100 ? String(format: "%.1f", v) : String(format: "%.0f", v)
        return (s.hasSuffix(".0") ? String(s.dropLast(2)) : s) + u
    }
    if n >= 1_000_000_000 { return f(Double(n) / 1e9, "B") }
    if n >= 1_000_000 { return f(Double(n) / 1e6, "M") }
    if n >= 1000 { return f(Double(n) / 1e3, "K") }
    return "\(n)"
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
        .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 10))
    }
}
