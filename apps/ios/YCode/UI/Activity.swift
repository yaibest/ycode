// Sub-agents and background tasks (docs/subagents.md, the window's activity bar and its side panel; on the phone one
// sheet, moving inside it): a bar over the composer says what works in the background; it opens the sheet's list --
// the sub-agents of the turn, the background tasks, those just ended. A sub-agent opens its own conversation in the
// sheet (read only), a task its command and the end of its output (asked again each second) with a stop that asks
// twice. A sub-agent's row in the conversation opens the same sheet at its conversation.
import SwiftUI

/// where the sheet is: its list, a sub-agent's conversation, a task's output
enum ActRoute: Hashable { case sub(Int64), task(String) }

/// The sheet over a conversation: shown or not, and where in it.
@Observable final class ActivityPresenter {
    var shown = false
    var path: [ActRoute] = []
    /// open the sheet at a place (nil: its list); when it is open already, the place is pushed in it
    func go(_ r: ActRoute?) {
        if shown { if let r { path.append(r) } } else { path = r.map { [$0] } ?? []; shown = true }
    }
}

/// what of a thread works in the background now: sub-agents running, background tasks, those just ended
struct Activity {
    let agents: [J], running: [J], tasks: [J], ended: [J]
    init(_ t: J) {
        agents = t["subagents"].arr
        running = agents.filter { $0["ended_ms"].int == 0 }
        tasks = t["background"].arr
        ended = t["background_ended"].arr
    }
    var any: Bool { !agents.isEmpty || !tasks.isEmpty || !ended.isEmpty }
    /// the bar's words: "2 sub-agents running · 1 background task" (the window's)
    var summary: String {
        var parts: [String] = []
        if !running.isEmpty { parts.append(L("chat-agents-running", ["n": running.count])) }
        else if !agents.isEmpty { parts.append(L("chat-agents-done", ["n": agents.count])) }
        if !tasks.isEmpty { parts.append(L("chat-background", ["n": tasks.count])) }
        if !ended.isEmpty { parts.append(L("chat-background-ended", ["n": ended.count])) }
        return parts.joined(separator: " · ")
    }
}

/// The bar over the composer: what works in the background, a sweep while something runs; opens the sheet.
struct ActivityBar: View {
    let t: J
    let presenter: ActivityPresenter
    var body: some View {
        let a = Activity(t)
        if a.any {
            Button { presenter.go(nil) } label: {
                HStack(spacing: 8) {
                    if !a.running.isEmpty || !a.tasks.isEmpty { ProgressView().controlSize(.mini) }
                    else { Image(systemName: "checkmark.circle").font(.footnote).foregroundStyle(Theme.dim) }
                    Text(a.summary).font(.footnote).foregroundStyle(Theme.ink).lineLimit(1)
                        .shimmer(!a.running.isEmpty)
                    Spacer(minLength: 4)
                    Image(systemName: "chevron.up").font(.caption2.weight(.semibold)).foregroundStyle(Theme.faint)
                }
                .padding(.horizontal, 14).padding(.vertical, 9)
                .background(Theme.bubble, in: Capsule())
                .overlay(Capsule().stroke(Theme.line.opacity(0.6)))
            }
            .padding(.horizontal, Space.card).padding(.bottom, 6)
            .accessibilityIdentifier("activity-bar")
            .transition(.opacity)
        }
    }
}

/// The sheet: its own navigation, the list at its root.
struct ActivitySheet: View {
    @Environment(Nav.self) private var nav
    let thread: Int64
    @Bindable var presenter: ActivityPresenter
    var body: some View {
        NavigationStack(path: $presenter.path) {
            ActivityList(thread: thread, presenter: presenter)
                .navigationDestination(for: ActRoute.self) { r in
                    switch r {
                    case .sub(let id): ConversationView(thread: id, embedded: true).environment(presenter)
                    case .task(let id): TaskOutputView(thread: thread, task: id)
                    }
                }
        }
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
        .environment(nav)
    }
}

/// The list: the sub-agents (what, the step now, steps · time · tokens), the background tasks (what, how long of its
/// limit), those just ended (how).
struct ActivityList: View {
    @Environment(\.dismiss) private var dismiss
    let thread: Int64
    let presenter: ActivityPresenter
    var body: some View {
        let t = Client.shared.doc("thread:\(thread)").root
        let a = Activity(t)
        List {
            if !t["ask"].isNull {
                Section { ParentWaits(parent: thread) { dismiss() } }
                    .listRowInsets(EdgeInsets()).listRowBackground(Color.clear)
            }
            if !a.any { Text(L("mobile-activity-none")).foregroundStyle(Theme.dim) }
            if !a.agents.isEmpty {
                Section(L("mobile-activity-agents")) {
                    ForEach(a.agents, id: \.["seq"].int) { s in
                        let child = s["thread"].i64
                        Button { if child > 0 { presenter.path.append(.sub(child)) } } label: { AgentLine(s: s, opens: child > 0) }
                            .disabled(child == 0)
                    }
                }
            }
            if !a.tasks.isEmpty {
                Section(L("mobile-activity-tasks")) {
                    ForEach(a.tasks, id: \.["id"].s) { k in
                        Button { presenter.path.append(.task(k["id"].s)) } label: { TaskLine(k: k) }
                    }
                }
            }
            if !a.ended.isEmpty {
                Section(L("mobile-activity-ended")) {
                    ForEach(a.ended, id: \.["id"].s) { k in EndedLine(k: k) }
                }
            }
        }
        .navigationTitle(L("mobile-activity")).navigationBarTitleDisplayMode(.inline)
        .toolbar { ToolbarItem(placement: .confirmationAction) { Button(L("mobile-done")) { dismiss() } } }
        .uses("thread:\(thread)")
    }
}

/// a sub-agent: what it was given, its step now (swept while it runs), steps · time · tokens
private struct AgentLine: View {
    let s: J
    let opens: Bool
    var body: some View {
        let running = s["ended_ms"].int == 0
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: "person.2").font(.system(size: 13)).foregroundStyle(running ? Theme.run : Theme.dim).frame(width: 20).padding(.top, 2)
            VStack(alignment: .leading, spacing: 3) {
                Text(s["what"].s).foregroundStyle(Theme.ink).lineLimit(2)
                if let step = s["step"].str, !step.isEmpty {
                    Text(step).font(.caption.monospaced()).foregroundStyle(Theme.dim).lineLimit(1).truncationMode(.middle).shimmer(running)
                }
                Text(meta).font(.caption2.monospacedDigit()).foregroundStyle(Theme.faint)
            }
            Spacer(minLength: 4)
            if opens { Image(systemName: "chevron.right").font(.caption.weight(.semibold)).foregroundStyle(Theme.faint).padding(.top, 2) }
        }
    }
    private var meta: String {
        var parts = [L(s["ended_ms"].int == 0 ? "chat-sub-running" : "chat-sub-idle"), L("mobile-sub-steps", ["n": s["steps"].int])]
        let start = s["started_ms"].int, end = s["ended_ms"].int > 0 ? s["ended_ms"].int : Int(Date().timeIntervalSince1970 * 1000)
        if start > 0, end > start { parts.append(duration((end - start) / 1000)) }
        if s["tokens"].int > 0 { parts.append(L("mobile-sub-tokens", ["n": count(s["tokens"].int)])) }
        return parts.joined(separator: " · ")
    }
}

/// how long a task has run, of its limit when known ("12 min / 1 h"): the window's, warned past nine tenths
func taskRan(_ k: J) -> (String, Bool) {
    let since = k["since_ms"].int
    let ran = since > 0 ? max(0, Int(Date().timeIntervalSince1970) - since / 1000) : 0
    let limit = k["limit_ms"].int / 1000
    if limit > 0 {
        let lim = limit >= 3600 ? L("chat-background-limit-hours", ["n": limit / 3600])
            : limit >= 60 ? L("chat-background-limit-minutes", ["n": limit / 60]) : L("chat-background-limit-seconds", ["n": limit])
        return (L("mobile-task-ran-limit", ["t": duration(ran), "limit": lim]), ran * 10 >= limit * 9)
    }
    return (since > 0 ? L("mobile-task-ran", ["t": duration(ran)]) : "", false)
}

/// a background task: its kind's mark, what it does, how long it has run (of its limit)
private struct TaskLine: View {
    let k: J
    var body: some View {
        TimelineView(.periodic(from: .now, by: 1)) { _ in
            let (ran, warn) = taskRan(k)
            HStack(alignment: .top, spacing: 10) {
                Image(systemName: k["kind"].s.contains("agent") ? "person.2" : "terminal").font(.system(size: 13)).foregroundStyle(Theme.run)
                    .frame(width: 20).padding(.top, 2)
                VStack(alignment: .leading, spacing: 3) {
                    Text(k["what"].s).font(.callout.monospaced()).foregroundStyle(Theme.ink).lineLimit(2).truncationMode(.middle)
                    if !ran.isEmpty { Text(ran).font(.caption2.monospacedDigit()).foregroundStyle(warn ? Theme.wait : Theme.faint) }
                }
                Spacer(minLength: 4)
                Image(systemName: "chevron.right").font(.caption.weight(.semibold)).foregroundStyle(Theme.faint).padding(.top, 2)
            }
        }
    }
}

/// how a background task ended (YC_BG_END_*: the window's words)
func endedText(_ k: J) -> String {
    let since = k["since_ms"].int, ended = k["ended_ms"].int
    let t = since > 0 && ended > since ? duration((ended - since) / 1000) : ""
    switch k["how"].int {
    case 1: return L("chat-background-done", ["t": t])
    case 2: return L("chat-background-failed", ["t": t])
    case 3: return L("chat-background-timeout", ["t": duration(k["limit_ms"].int / 1000)])
    case 4: return L("chat-background-stopped")
    case 5: return L("chat-background-agent-stopped")
    case 6: return L("chat-background-killed", ["t": t])
    case 7: return L("chat-background-gone")
    default: return L("chat-background-left", ["t": t])
    }
}

private struct EndedLine: View {
    let k: J
    var body: some View {
        let bad = [2, 3, 6, 7].contains(k["how"].int)
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: bad ? "exclamationmark.circle" : "checkmark.circle").font(.system(size: 13))
                .foregroundStyle(bad ? Theme.err : Theme.rev).frame(width: 20).padding(.top, 2)
            VStack(alignment: .leading, spacing: 3) {
                Text(k["what"].s).font(.callout.monospaced()).foregroundStyle(Theme.dim).lineLimit(2).truncationMode(.middle)
                Text(endedText(k)).font(.caption2).foregroundStyle(bad ? Theme.err : Theme.faint)
            }
        }
    }
}

/// A background task: its command whole, the end of its output (asked again each second, kept at its end), and a stop
/// that asks twice (3 s to tap again: the window's rule, a stray tap stopped one once).
struct TaskOutputView: View {
    let thread: Int64
    let task: String
    @State private var sure = false
    var body: some View {
        let t = Client.shared.doc("thread:\(thread)").root
        let k = t["background"].arr.first { $0["id"].s == task }
        let cmdKey = "bgcmd:\(thread):\(task)", outKey = "bgout:\(thread):\(task)"
        let cmd = Client.shared.doc(cmdKey).root, out = Client.shared.doc(outKey).root
        ScrollViewReader { proxy in
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    if let k { Text(taskRan(k).0).font(.caption.monospacedDigit()).foregroundStyle(Theme.dim) }
                    else { Text(L("mobile-task-gone")).font(.caption).foregroundStyle(Theme.dim) }
                    Tag(text: L("mobile-task-command"))
                    Block(text: cmd["text"].str.flatMap { $0.isEmpty ? nil : $0 } ?? (k?["what"].s ?? ""), lines: 8)
                    Tag(text: L("mobile-task-output"))
                    if out["state"].s == "loading" { SkeletonLines(height: 120) }
                    else if out["text"].s.isEmpty { Text(L("chat-background-no-output")).font(.footnote).foregroundStyle(Theme.dim) }
                    else {
                        Text(out["text"].s).font(.system(size: 11.5, design: .monospaced)).foregroundStyle(Theme.ink).textSelection(.enabled)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(10).background(Theme.code, in: RoundedRectangle(cornerRadius: 8))
                    }
                    Color.clear.frame(height: 1).id("end")
                }
                .padding(.horizontal, Space.side).padding(.vertical, 12)
            }
            .onChange(of: out["text"].s.count) { _, _ in proxy.scrollTo("end", anchor: .bottom) }
        }
        .safeAreaInset(edge: .bottom) {
            if let k, k["stoppable"].bool {
                Button {
                    if sure { Client.shared.cmd(["op": "bg_stop", "thread": thread, "id": task]); sure = false }
                    else { sure = true; DispatchQueue.main.asyncAfter(deadline: .now() + 3) { sure = false } }
                } label: {
                    Text(sure ? L("mobile-task-stop-sure") : L("chat-background-stop")).font(.subheadline.weight(.semibold))
                        .frame(maxWidth: .infinity).padding(.vertical, 12)
                        .background(sure ? Theme.err : Theme.bubble, in: Capsule())
                        .foregroundStyle(sure ? Color.white : Theme.err)
                }
                .padding(.horizontal, Space.card).padding(.bottom, 8)
                .accessibilityIdentifier("task-stop")
            }
        }
        .navigationTitle(k?["what"].s ?? task).navigationBarTitleDisplayMode(.inline)
        .uses("thread:\(thread)", cmdKey, outKey)
    }
}

/// The main conversation waits for an answer (a sub-agent's request comes in its parent's session): said in the sheet's
/// list and in a sub-agent's conversation, with what it asks; a tap goes back to the main conversation's card.
struct ParentWaits: View {
    let parent: Int64
    let go: () -> Void
    var body: some View {
        let t = Client.shared.doc("thread:\(parent)").root
        VStack(spacing: 0) {
            if !t["ask"].isNull {
                Button(action: go) {
                    HStack(spacing: 10) {
                        Image(systemName: "hand.raised.fill").font(.system(size: 13)).foregroundStyle(Theme.wait)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(L("mobile-sub-waiting")).font(.footnote.weight(.semibold)).foregroundStyle(Theme.ink)
                            if t["ask"]["title"].str != nil { Text(askTitle(t["ask"])).font(.caption).foregroundStyle(Theme.dim).lineLimit(2) }
                        }
                        Spacer(minLength: 4)
                        Text(L("mobile-sub-waiting-go")).font(.footnote.weight(.semibold)).foregroundStyle(Theme.accent)
                    }
                    .padding(.horizontal, 14).padding(.vertical, 10)
                    .background(Theme.wait.opacity(0.12), in: RoundedRectangle(cornerRadius: 14, style: .continuous))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("parent-waits")
                .transition(.opacity)
            } else { Color.clear.frame(height: 0) }
        }
        .animation(.easeOut(duration: 0.16), value: t["ask"].isNull)
        .uses("thread:\(parent)")
    }
}
