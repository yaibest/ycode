// The switcher (the conversation's title) and a new thread as a draft of the conversation page.
import SwiftUI

/// Pick a project, start a thread in it; what waits and runs in every project; the project's threads.
struct SwitcherSheet: View {
    @Environment(Nav.self) private var nav
    @Environment(\.dismiss) private var dismiss
    let current: Int64
    @State var project: Int64
    @State private var query = ""

    init(current: Int64, project: Int64) { self.current = current; _project = State(initialValue: project) }

    var body: some View {
        let inbox = Client.shared.doc("inbox").root
        let ps = Client.shared.doc("projects").root["projects"].arr
        let mine = Client.shared.doc("threads:\(project)").root["threads"].arr
        NavigationStack {
            List {
                Section {
                    ForEach(filter(inbox["waiting"].arr + inbox["running"].arr), id: \.["id"].i64) { t in row(t, showProject: true) }
                } header: { Tag(text: L("mobile-switch-all-waiting")) }
                Section {
                    ForEach(filter(mine), id: \.["id"].i64) { t in row(t, showProject: false) }
                } header: { Tag(text: L("mobile-switch-project-threads", ["p": projectName(project)])) }
            }
            .listStyle(.insetGrouped)
            .scrollContentBackground(.hidden)
            .background(Theme.bg)
            .searchable(text: $query, prompt: L("mobile-search-threads"))
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Menu {
                        ForEach(ps, id: \.["id"].i64) { p in
                            Button { project = p["id"].i64 } label: {
                                if p["id"].i64 == project { Label(p["name"].s, systemImage: "checkmark") } else { Text(p["name"].s) }
                            }
                        }
                    } label: {
                        HStack(spacing: 4) { Text(projectName(project)).font(.headline); Image(systemName: "chevron.down").font(.caption.weight(.bold)) }
                    }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button { dismiss(); nav.open(.draft(project: project)) } label: {
                        Label(L("mobile-new-in-project", ["p": projectName(project)]), systemImage: "plus").labelStyle(.titleAndIcon)
                    }
                }
            }
        }
        .uses("threads:\(project)")
    }

    private func filter(_ ts: [J]) -> [J] {
        query.isEmpty ? ts : ts.filter { $0["title"].s.localizedCaseInsensitiveContains(query) }
    }

    private func row(_ t: J, showProject: Bool) -> some View {
        Button {
            dismiss()
            if t["id"].i64 != current { nav.open(.thread(t["id"].i64)) }
        } label: {
            HStack(spacing: 10) {
                Circle().fill(Theme.state(t) ?? .clear).frame(width: 9, height: 9)
                VStack(alignment: .leading, spacing: 2) {
                    Text(t["title"].str ?? L("mobile-new-thread")).foregroundStyle(Theme.ink).lineLimit(1)
                    Text((showProject ? (t["project_name"].s + " · ") : "") + t["agent"].s).font(.footnote).foregroundStyle(Theme.dim).lineLimit(1)
                }
            }
        }
        .listRowBackground(t["id"].i64 == current ? Theme.fill2 : Theme.card)
    }
}

/// A new thread: the conversation page with nothing in it yet. Its title is the project (changed in place); the
/// composer is the same, with the agent picked last and a worktree switch. Made when the first message goes.
struct DraftView: View {
    @Environment(Nav.self) private var nav
    @State var project: Int64
    @State private var agent = ""
    @State private var worktree = false
    @State private var sent: Set<Int64>? = nil

    init(project: Int64) { _project = State(initialValue: project) }

    var body: some View {
        let pick = Client.shared.doc("pick").root["agent"].s
        let agents = Client.shared.doc("agents").root["agents"].arr.filter { $0["available"].isNull || $0["available"].bool }
        let chosen = !agent.isEmpty ? agent : !pick.isEmpty ? pick : agents.first?["id"].s ?? ""
        let opts = Client.shared.doc("agentopts:\(chosen)").root["options"]
        let threads = Client.shared.doc("threads:\(project)").root["threads"].arr
        VStack(spacing: 0) {
            Spacer()
            Text(L("mobile-draft-note", ["p": projectName(project)])).font(.footnote).foregroundStyle(Theme.dim)
                .frame(maxWidth: .infinity, alignment: .leading).padding(18)
            Composer(thread: 0, project: project, configs: opts, draftAgent: name(agents, chosen), onSend: { text in
                sent = Set(threads.map { $0["id"].i64 })
                Client.shared.cmd(["op": "new_thread", "project": project, "agent": chosen, "text": text, "worktree": worktree])
            }, extra: AnyView(
                Toggle(isOn: $worktree) { Text(L("mobile-worktree")) }.toggleStyle(.button).buttonStyle(.bordered).controlSize(.small)
            ), autofocus: true)
        }
        .background(Theme.bg)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar(.hidden, for: .tabBar)
        .toolbar {
            ToolbarItem(placement: .principal) {
                Menu {
                    ForEach(Client.shared.doc("projects").root["projects"].arr, id: \.["id"].i64) { p in
                        Button(p["name"].s) { project = p["id"].i64 }
                    }
                } label: {
                    HStack(spacing: 3) { Text(L("mobile-new-thread-in", ["p": projectName(project)])).font(.subheadline.weight(.semibold)); Image(systemName: "chevron.down").font(.caption2.weight(.bold)) }
                        .foregroundStyle(Theme.ink)
                }
            }
            ToolbarItem(placement: .topBarTrailing) {
                Menu {
                    ForEach(agents, id: \.["id"].s) { a in Button(a["name"].s) { agent = a["id"].s } }
                } label: { Text(name(agents, chosen)).font(.footnote) }
            }
        }
        .uses("pick", "agents", "agentopts:\(chosen)", "threads:\(project)", "projects")
        .onChange(of: threads.map { $0["id"].i64 }) { _, ids in
            // the thread made from this draft: the conversation replaces the draft
            if let before = sent, let new = ids.first(where: { !before.contains($0) }) {
                sent = nil
                if !nav.threads.isEmpty { nav.threads.removeLast() }
                nav.open(.thread(new))
            }
        }
    }

    private func name(_ agents: [J], _ id: String) -> String { agents.first { $0["id"].s == id }?["name"].s ?? id }
}
