// The inbox (every project's threads: waiting, running, recent), the projects and one project's threads.
import SwiftUI

struct InboxView: View {
    @Environment(Nav.self) private var nav
    @State private var filter = 0
    @State private var query = ""

    var body: some View {
        let inbox = Client.shared.doc("inbox")
        let r = inbox.root
        let linked = Client.shared.doc("app").root["link"]["state"].s == "up"
        List {
            if !linked { LinkBanner().listRowBackground(Color.clear).listRowInsets(EdgeInsets()) }
            Picker("", selection: $filter) {
                Text(L("mobile-filter-all")).tag(0)
                Text(L("mobile-filter-waiting", ["n": r["count_waiting"].int])).tag(1)
                Text(L("mobile-filter-running", ["n": r["count_running"].int])).tag(2)
            }
            .pickerStyle(.segmented)
            .listRowBackground(Color.clear)
            .listRowInsets(EdgeInsets(top: 4, leading: 0, bottom: 4, trailing: 0))
            group("mobile-group-waiting", r["waiting"].arr)
            if filter != 1 { group("mobile-group-running", r["running"].arr) }
            if filter == 0 { group("mobile-group-recent", r["recent"].arr) }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
        .searchable(text: $query, prompt: L("mobile-search-threads"))
        .navigationTitle(L("mobile-tab-threads"))
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button { nav.open(.draft(project: lastProject(r))) } label: { Image(systemName: "square.and.pencil") }
                    .disabled(Client.shared.doc("projects").root["projects"].arr.isEmpty && lastProject(r) == 0)
            }
        }
        .uses("projects")
    }

    private func lastProject(_ r: J) -> Int64 {
        let all = r["waiting"].arr + r["running"].arr + r["recent"].arr
        return all.max { $0["updated"].int < $1["updated"].int }?["project"].i64
            ?? Client.shared.doc("projects").root["projects"][0]["id"].i64
    }

    @ViewBuilder private func group(_ title: String, _ ts: [J]) -> some View {
        let shown = query.isEmpty ? ts : ts.filter { threadTitle($0).localizedCaseInsensitiveContains(query) || $0["project_name"].s.localizedCaseInsensitiveContains(query) }
        if !shown.isEmpty {
            Section { ForEach(shown, id: \.["id"].i64) { t in ThreadRow(t: t, showProject: true) } } header: { Tag(text: L(title)) }
        }
    }
}

extension J { subscript(dynamicKey k: String) -> J { self[k] } }

/// A thread in a list: its state's dot, title, where and what, when; swipe to answer a request, long press for the rest.
struct ThreadRow: View {
    @Environment(Nav.self) private var nav
    let t: J
    var showProject = true

    var body: some View {
        Button { nav.open(.thread(t["id"].i64)) } label: {
            HStack(alignment: .center, spacing: 10) {
                Circle().fill(Theme.state(t) ?? .clear).frame(width: 9, height: 9)
                VStack(alignment: .leading, spacing: 2) {
                    Text(threadTitle(t)).font(.body).foregroundStyle(Theme.ink).lineLimit(1)
                    Text(subtitle).font(.footnote).foregroundStyle(Theme.dim).lineLimit(1)
                }
                Spacer(minLength: 4)
                VStack(alignment: .trailing, spacing: 4) {
                    Text(when).font(.caption2).foregroundStyle(Theme.dim)
                    if let (label, color) = badge { Text(label).font(.caption2.weight(.semibold)).foregroundStyle(color) }
                }
            }
        }
        .listRowBackground(Theme.card)
        .swipeActions(edge: .trailing, allowsFullSwipe: false) {
            if !t["ask"].isNull, let allow = option(kind: "allow") {
                Button(L("mobile-deny"), role: .destructive) { answer(option(kind: "reject")) }
                Button(L("mobile-allow")) { answer(allow) }.tint(Theme.rev)
            } else {
                Button(L("mobile-archive")) { mark("archive", 1) }.tint(Theme.fill2)
            }
        }
        .contextMenu {
            Button(t["pinned"].bool ? L("mobile-unpin") : L("mobile-pin"), systemImage: "pin") { mark("pin", t["pinned"].bool ? 0 : 1) }
            Button(L("mobile-snooze"), systemImage: "clock") { mark("snooze", Int(Date().timeIntervalSince1970) + 3 * 3600) }
            Button(L("mobile-archive"), systemImage: "archivebox") { mark("archive", 1) }
        }
    }

    private var subtitle: String {
        var parts: [String] = []
        if showProject, let p = t["project_name"].str { parts.append(p) }
        parts.append(t["agent"].s)
        if let a = t["ask"]["title"].str { parts.append(coreText(a)) } else if let e = t["error"].str { parts.append(coreText(e)) }
        return parts.joined(separator: " · ")
    }
    private var when: String { t["status"].s == "running" && t["ask"].isNull ? L("mobile-status-running") : ago(t["updated"].int) }
    private var badge: (String, Color)? {
        if !t["ask"].isNull { return (L("mobile-status-waiting"), Theme.wait) }
        if t["status"].s == "error" { return (L("mobile-status-error"), Theme.err) }
        if t["unseen"].bool { return (L("mobile-status-review"), Theme.rev) }
        return nil
    }
    /// the request's option of a kind (ACP: allow_once, reject_once ...), by its kind's start
    private func option(kind: String) -> String? {
        for o in t["ask"]["options"].arr {
            let k = o["kind"].s, id = o["optionId"].str ?? o["id"].str
            if k.hasPrefix(kind) || (id ?? "").hasPrefix(kind) { return id }
        }
        return nil
    }
    private func answer(_ option: String?) {
        Client.shared.cmd(["op": "permission", "thread": t["id"].i64, "seq": t["ask"]["seq"].int, "option": option as Any? ?? NSNull()])
    }
    private func mark(_ what: String, _ value: Int) { Client.shared.cmd(["op": "mark", "thread": t["id"].i64, "what": what, "value": value]) }
}

struct ProjectsView: View {
    @Environment(Nav.self) private var nav
    @State private var query = ""
    var body: some View {
        let ps = Client.shared.doc("projects").root["projects"].arr
        let shown = query.isEmpty ? ps : ps.filter { $0["name"].s.localizedCaseInsensitiveContains(query) }
        List {
            if ps.isEmpty { Text(L("mobile-empty-projects")).foregroundStyle(Theme.dim) }
            ForEach(shown, id: \.["id"].i64) { p in
                Button { nav.open(.project(p["id"].i64)) } label: {
                    HStack(spacing: 12) {
                        Text(String(p["name"].s.prefix(2)).uppercased())
                            .font(.system(size: 12, weight: .bold, design: .monospaced))
                            .frame(width: 34, height: 34)
                            .background(Theme.accent, in: RoundedRectangle(cornerRadius: Theme.radius))
                            .foregroundStyle(Theme.onAccent)
                        VStack(alignment: .leading, spacing: 3) {
                            Text(p["name"].s).foregroundStyle(Theme.ink)
                            Text(p["path"].s).font(Theme.mono).foregroundStyle(Theme.dim).lineLimit(1).truncationMode(.middle)
                            HStack(spacing: 6) {
                                count(p["waiting"].int, "mobile-status-waiting", Theme.wait)
                                count(p["running"].int, "mobile-status-running", Theme.run)
                                count(p["review"].int, "mobile-status-review", Theme.rev)
                                count(p["errors"].int, "mobile-status-error", Theme.err)
                            }
                        }
                    }
                }
                .listRowBackground(Theme.card)
            }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
        .searchable(text: $query, prompt: L("mobile-search-projects"))
        .navigationTitle(L("mobile-tab-projects"))
        .uses("projects")
    }

    @ViewBuilder private func count(_ n: Int, _ id: String, _ c: Color) -> some View {
        if n > 0 {
            Text("\(L(id)) \(n)").font(.caption2.weight(.semibold)).foregroundStyle(c)
                .padding(.horizontal, 6).padding(.vertical, 2)
                .background(c.opacity(0.15), in: RoundedRectangle(cornerRadius: 4))
        }
    }
}

struct ProjectThreadsView: View {
    @Environment(Nav.self) private var nav
    let project: Int64
    var body: some View {
        let key = "threads:\(project)"
        let ts = Client.shared.doc(key).root["threads"].arr
        let name = Client.shared.doc("projects").root["projects"].arr.first { $0["id"].i64 == project }?["name"].s ?? ""
        List {
            if ts.isEmpty { Text(L("mobile-empty-threads")).foregroundStyle(Theme.dim) }
            ForEach(ts, id: \.["id"].i64) { t in ThreadRow(t: t, showProject: false) }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
        .navigationTitle(name)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button { nav.open(.draft(project: project)) } label: { Image(systemName: "square.and.pencil") }
            }
        }
        .uses(key)
    }
}

/// How the link is when it is not up: connecting to which computer, or why not; none chosen: say so.
struct LinkBanner: View {
    var body: some View {
        let app = Client.shared.doc("app").root
        let envs = Client.shared.doc("envs").root
        let name = envs["envs"].arr.first { $0["id"].s == envs["current"].s }?["name"].s ?? ""
        let link = app["link"]
        let text = envs["current"].s.isEmpty ? L("mobile-link-none")
            : link["failed"].bool ? L("mobile-link-down", ["name": name, "why": L(link["status"].s)]) : L("mobile-link-connecting", ["name": name])
        HStack(spacing: 8) {
            if !envs["current"].s.isEmpty && !link["failed"].bool { ProgressView().controlSize(.mini) }
            else { Image(systemName: "bolt.horizontal.circle").foregroundStyle(link["failed"].bool ? Theme.err : Theme.dim) }
            Text(text).font(.footnote).foregroundStyle(Theme.dim)
            Spacer()
        }
        .padding(.horizontal, 12).padding(.vertical, 8)
        .background(Theme.fill, in: RoundedRectangle(cornerRadius: Theme.radius))
        .uses("envs")
    }
}

/// A thread's title: the core's id for one with no first message yet ("\u{1}core-new-thread") in this language.
func threadTitle(_ t: J) -> String { t["title"].str.map(coreText) ?? L("mobile-new-thread") }
