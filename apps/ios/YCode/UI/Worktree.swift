// A thread's worktree on the phone (docs/search-git-terminal.md "工作树"; plan 17 D6): what the window's worktree block,
// review bar and delete dialog do. Over the composer, while it is made or when it could not be (retry, run in the
// project's folder instead, made again, its setup again or skipped); in the ⋯ menu, its work applied into the project's
// folder (with its uncommitted changes or not), updated to its base, a merge left with conflicts handed to the agent or
// taken back; deleting the thread asks what goes with it (RK_WTSUMMARY: its uncommitted files snapshotted, its own
// commits and its branch, ignored files gone).
import SwiftUI

/// The line over the composer while its worktree is not ready.
struct WorktreeBanner: View {
    let thread: Int64
    let t: J
    var body: some View {
        let state = t["wt"]["state"].s
        if ["preparing", "failed", "missing", "setup_failed"].contains(state) {
            VStack(alignment: .leading, spacing: 10) {
                HStack(spacing: 8) {
                    if state == "preparing" { ProgressView().controlSize(.small) }
                    else { Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(Theme.wait) }
                    Text(words(state)).font(.footnote).foregroundStyle(Theme.ink).fixedSize(horizontal: false, vertical: true)
                }
                if let e = t["wt"]["error"].str, !e.isEmpty, state != "preparing" {
                    Text(e).font(.caption.monospaced()).foregroundStyle(Theme.dim).lineLimit(4)
                }
                HStack(spacing: 10) {
                    switch state {
                    case "preparing": button("chat-worktree-cancel") { Client.shared.cmd(["op": "stop", "thread": thread]) }
                    case "failed":
                        button("chat-worktree-retry", primary: true) { act("retry") }
                        button("chat-worktree-in-project") { act("in_project") }
                    case "missing": button("chat-worktree-recreate", primary: true) { act("recreate") }
                    default:
                        button("chat-worktree-setup-again", primary: true) { act("setup_again") }
                        button("chat-worktree-setup-skip") { act("setup_skip") }
                    }
                }
            }
            .padding(14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 18, style: .continuous))
            .padding(.horizontal, Space.card).padding(.bottom, 6)
            .accessibilityIdentifier("wt-banner")
            .transition(.opacity)
        }
    }

    private func words(_ state: String) -> String {
        switch state {
        case "preparing": return L("chat-worktree-making", ["branch": t["branch"].str ?? t["worktree_name"].s])
        case "failed": return L("chat-worktree-failed")
        case "missing": return L("chat-worktree-missing")
        default: return L("chat-worktree-setup-failed")
        }
    }

    private func act(_ what: String) { Client.shared.cmd(["op": "worktree", "thread": thread, "do": what]) }

    @ViewBuilder private func button(_ id: String, primary: Bool = false, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(L(id)).font(.footnote.weight(.semibold)).padding(.horizontal, 12).padding(.vertical, 6)
                .background(primary ? Theme.ink : Theme.fill, in: Capsule())
                .foregroundStyle(primary ? Theme.bg : Theme.ink)
        }
        .disabled(!linked())
        .accessibilityIdentifier("wt-" + id)
    }
}

/// The ⋯ menu's worktree part (a thread in one, ready).
struct WorktreeMenu: View {
    let thread: Int64
    let t: J
    let busy: Bool
    var body: some View {
        if t["wt"]["state"].s == "ready" || (!t["wt"].isNull && t["wt"]["state"].s == "none") {
            Section(t["worktree_name"].str ?? L("mobile-worktree")) {
                if t["wt"]["merging"].bool {
                    Button { Client.shared.cmd(["op": "prompt", "thread": thread, "text": L("composer-wt-resolve-prompt"), "files": [String]()]) } label: {
                        Label(L("composer-wt-resolve"), systemImage: "wand.and.stars")
                    }
                    Button { act("merge_abort") } label: { Label(L("composer-wt-abort"), systemImage: "arrow.uturn.backward") }
                } else {
                    Button { act("apply") } label: { Label(L("composer-wt-apply"), systemImage: "square.and.arrow.down.on.square") }
                    Button { act("apply", all: true) } label: { Label(L("composer-wt-apply-all"), systemImage: "square.and.arrow.down.on.square.fill") }
                    Button { act("update") } label: { Label(L("composer-wt-update"), systemImage: "arrow.triangle.merge") }
                }
            }
            .disabled(busy || !linked())
        }
    }
    private func act(_ what: String, all: Bool = false) { Client.shared.cmd(["op": "worktree", "thread": thread, "do": what, "all": all]) }
}

/// Deleting a thread: what goes with it, its worktree's part from the core (wtsum:), the window's words.
struct DeleteThreadSheet: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(Nav.self) private var nav
    let thread: Int64
    let t: J
    @State private var withTree = true
    @State private var withBranch = false

    var body: some View {
        let hasTree = !t["wt"].isNull
        let key = "wtsum:\(thread)"
        let s = Client.shared.doc(key).root
        let known = !s["deletable"].isNull   // (being looked at, or it could not be: that is not "it cannot go")
        let deletable = s["deletable"].bool
        let branch = t["branch"].str ?? t["worktree_name"].s
        NavigationStack {
            List {
                Section { Text(L("threads-delete-desc")).font(.callout) }
                if hasTree {
                    Section {
                        if !known && s["state"].s == "error" { Text(coreText(s["error"].s)).font(.footnote).foregroundStyle(Theme.err) }
                        else if !known { SkeletonLines(height: 18) }
                        else if deletable {
                            Toggle(L("threads-delete-wt"), isOn: $withTree).accessibilityIdentifier("delete-wt")
                            if withTree {
                                if s["changed"].int > 0 { note(L("threads-delete-changed", ["n": s["changed"].int])) }
                                if s["ahead"].int > 0 {
                                    Toggle(L("threads-delete-branch", ["branch": branch, "n": s["ahead"].int]), isOn: $withBranch)
                                    if !withBranch { note(L("threads-delete-ahead", ["n": s["ahead"].int, "branch": branch])) }
                                }
                                if s["ignored"].int > 0 {
                                    note(L("threads-delete-ignored", ["n": s["ignored"].int,
                                                                      "size": ByteCountFormatter.string(fromByteCount: Int64(s["ignored_bytes"].int), countStyle: .file)]))
                                    ForEach(s["paths"].arr.map(\.s), id: \.self) { p in Text(p).font(.caption.monospaced()).foregroundStyle(Theme.dim).lineLimit(1).truncationMode(.middle) }
                                }
                            }
                        } else { note(L("threads-delete-wt-shared")) }
                    }
                }
                let bg = t["background"].arr.count
                if bg > 0 { Section { note(L("threads-delete-background", ["n": bg])) } }
            }
            .listStyle(.insetGrouped)
            .navigationTitle(L("threads-delete-title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(L("mobile-cancel")) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button(L("threads-delete-ok"), role: .destructive) {
                        let wt = hasTree && deletable && withTree ? (withBranch ? 2 : 1) : 0
                        Client.shared.cmd(["op": "delete_thread", "thread": thread, "worktree": wt])
                        dismiss()
                        nav.back()
                    }
                    .foregroundStyle(Theme.err)
                    .disabled(!linked())
                    .accessibilityIdentifier("delete-ok")
                }
            }
        }
        .uses(hasTree ? [key] : [])   // (the page's, not its row's: a row is another one once the answer is there, and gave it back as it went)
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
    }

    private func note(_ s: String) -> some View { Text(s).font(.footnote).foregroundStyle(Theme.dim) }
}
