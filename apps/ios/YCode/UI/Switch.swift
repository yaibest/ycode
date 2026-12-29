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
        query.isEmpty ? ts : ts.filter { threadTitle($0).localizedCaseInsensitiveContains(query) }
    }

    private func row(_ t: J, showProject: Bool) -> some View {
        Button {
            dismiss()
            if t["id"].i64 != current { nav.open(.thread(t["id"].i64)) }
        } label: {
            HStack(spacing: 10) {
                Circle().fill(Theme.state(t) ?? .clear).frame(width: 9, height: 9)
                VStack(alignment: .leading, spacing: 2) {
                    Text(threadTitle(t)).foregroundStyle(Theme.ink).lineLimit(1)
                    Text((showProject ? (t["project_name"].s + " · ") : "") + t["agent"].s).font(.footnote).foregroundStyle(Theme.dim).lineLimit(1)
                }
            }
        }
        .listRowBackground(t["id"].i64 == current ? Theme.fill2 : Theme.card)
    }
}

/// A new thread (v4 section 9): an empty page, over the composer the computer (when there are several), the project
/// and the worktree switch; the agent, model and permission in the composer as in a thread, kept here till the first
/// message goes (CMD_NEW_THREAD's options). Made when the first message goes, the conversation then in its place.
struct DraftView: View {
    @Environment(Nav.self) private var nav
    @State var project: Int64
    @State private var agent = ""
    @State private var worktree = false
    @State private var options: [String: String] = [:]   // config id -> value, chosen here
    @State private var sent: Set<Int64>? = nil
    @State private var picking = false

    init(project: Int64) { _project = State(initialValue: project) }

    var body: some View {
        let pick = Client.shared.doc("pick").root["agent"].s
        let agents = Client.shared.doc("agents").root["agents"].arr.filter { $0["available"].isNull || $0["available"].bool }
        let chosen = !agent.isEmpty ? agent : !pick.isEmpty ? pick : agents.first?["id"].s ?? ""
        let opts = patched(Client.shared.doc("agentopts:\(chosen)").root["options"], options)
        let threads = Client.shared.doc("threads:\(project)").root["threads"].arr
        let envs = Client.shared.doc("envs").root
        let projects = Client.shared.doc("projects").root["projects"].arr
        VStack(spacing: 0) {
            Spacer()
            Text(L("mobile-draft-ask")).font(.callout).foregroundStyle(Theme.faint)
            Spacer()
            VStack(alignment: .leading, spacing: 0) {
                if envs["envs"].arr.count > 1 {
                    Menu {
                        ForEach(envs["envs"].arr, id: \.["id"].s) { e in
                            Button(e["name"].s) { Client.shared.cmd(["op": "env_connect", "id": e["id"].s]) }
                        }
                    } label: { whereRow("laptopcomputer", envs["envs"].arr.first { $0["id"].s == envs["current"].s }?["name"].s ?? "") }
                }
                Button { picking = true } label: { whereRow("folder", projectName(project)) }
                    .accessibilityIdentifier("draft-project")
                Toggle(isOn: $worktree) {
                    HStack(spacing: 10) {
                        Image(systemName: "arrow.triangle.branch").font(.system(size: 15)).foregroundStyle(Theme.dim).frame(width: 20)
                        Text(L("mobile-worktree")).font(.callout).foregroundStyle(Theme.ink)
                    }
                }
                .padding(.horizontal, 8).padding(.vertical, 6)
            }
            .padding(.horizontal, 12).padding(.bottom, 4)
            Composer(thread: 0, project: project, agent: chosen, configs: opts, onSend: { text, files in
                sent = Set(threads.map { $0["id"].i64 })
                Client.shared.cmd(["op": "new_thread", "project": project, "agent": chosen, "text": text, "files": files, "worktree": worktree,
                                   "options": options])
                #if DEBUG
                debugStall()
                #endif
            }, onPickAgent: { if $0 != agent { agent = $0; options = [:] } }, onSetOption: { options[$0] = $1 }, autofocus: true)
        }
        .background(Theme.bg)
        .navigationTitle("")
        .navigationBarTitleDisplayMode(.inline)
        .toolbarRole(.editor)
        .toolbar(.hidden, for: .tabBar)
        .sheet(isPresented: $picking) { ProjectPicker(current: project) { project = $0 } }
        .uses("pick", "agents", "agentopts:\(chosen)", "threads:\(project)", "projects", "envs")
        .onChange(of: threads.map { $0["id"].i64 }) { _, _ in
            // the thread made from this draft: the conversation replaces the draft. (Its agent may have sent out conversations
            // of its own by the time the phone hears of it, listed before it: those are no draft's; of what is left, the first made)
            if let before = sent, let new = threads.filter({ $0["by"].i64 == 0 }).map({ $0["id"].i64 }).filter({ !before.contains($0) }).min() {
                sent = nil
                if !nav.split { nav.back() }   // (the split layout's: the thread takes the draft's place)
                nav.open(.thread(new))
            }
        }
    }

    private func whereRow(_ icon: String, _ name: String) -> some View {
        HStack(spacing: 10) {
            Image(systemName: icon).font(.system(size: 15)).foregroundStyle(Theme.dim).frame(width: 20)
            Text(name).font(.callout).foregroundStyle(Theme.ink).lineLimit(1)
            Image(systemName: "chevron.up.chevron.down").font(.caption2.weight(.semibold)).foregroundStyle(Theme.faint)
            Spacer()
        }
        .padding(.horizontal, 8).padding(.vertical, 9)
        .contentShape(Rectangle())
    }
}

/// The projects to start a thread in: searched by name and folder, the current one checked; one picked closes it.
struct ProjectPicker: View {
    @Environment(\.dismiss) private var dismiss
    let current: Int64
    let picked: (Int64) -> Void
    @State private var query = ""
    var body: some View {
        let ps = Client.shared.doc("projects").root["projects"].arr
        let shown = query.isEmpty ? ps : ps.filter { $0["name"].s.localizedCaseInsensitiveContains(query) || $0["path"].s.localizedCaseInsensitiveContains(query) }
        NavigationStack {
            List {
                if shown.isEmpty { Text(L("mobile-empty-projects")).foregroundStyle(Theme.dim) }
                ForEach(shown, id: \.["id"].i64) { p in
                    Button { picked(p["id"].i64); dismiss() } label: {
                        HStack(spacing: 12) {
                            Text(String(p["name"].s.prefix(2)).uppercased())
                                .font(.system(size: 11, weight: .bold, design: .monospaced))
                                .frame(width: 30, height: 30)
                                .background(Theme.fill, in: RoundedRectangle(cornerRadius: 8, style: .continuous))
                                .foregroundStyle(Theme.ink)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(p["name"].s).foregroundStyle(Theme.ink).lineLimit(1)
                                Text(projectNote(p)).font(.caption).foregroundStyle(Theme.dim).lineLimit(1).truncationMode(.middle)
                            }
                            Spacer()
                            if p["id"].i64 == current { Image(systemName: "checkmark").foregroundStyle(Theme.accent) }
                        }
                    }
                }
            }
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always), prompt: L("mobile-search-projects"))
            .navigationTitle(L("mobile-tab-projects")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(L("mobile-cancel")) { dismiss() } } }
        }
        .presentationDetents([.medium, .large])
        .uses("projects")
    }
}

/// the agent's options with the values chosen in a draft as their current ones
func patched(_ configs: J, _ chosen: [String: String]) -> J {
    guard !chosen.isEmpty, let arr = configs.v as? [Any] else { return configs }
    return J(arr.map { c -> Any in
        guard var d = c as? [String: Any], let id = d["id"] as? String, let v = chosen[id] else { return c }
        d["currentValue"] = v
        return d
    })
}
