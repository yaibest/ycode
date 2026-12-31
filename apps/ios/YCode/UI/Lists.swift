// The inbox (every project's threads: waiting, running, recent), the projects and one project's threads.
import SwiftUI

struct InboxView: View {
    @Environment(Nav.self) private var nav
    @State private var sheet: HomeSheet?
    @State private var query = ""
    private static let shownPerGroup = 3   // each group's newest on the page; the rest in its sheet

    /// The four groups a person acts on (the computer's Dock has the same): only the ones with something in them.
    private static let groups: [(key: String, title: String, icon: String, color: Color, live: Bool)] = [
        ("waiting", "mobile-group-waiting", "hand.raised.fill", Theme.wait, false),
        ("error", "mobile-group-error", "exclamationmark.triangle.fill", Theme.err, false),
        ("running", "mobile-group-running", "bolt.fill", Theme.run, true),
        ("review", "mobile-group-review", "checkmark.seal.fill", Theme.rev, false),
    ]

    /// archived, put off till later: out of the projects' groups, each one row at the bottom opening its list
    private static let putAway: [(key: String, title: String, icon: String)] = [
        ("later", "mobile-group-later", "clock"),
        ("archived", "mobile-group-archived", "archivebox"),
    ]

    var body: some View {
        let r = Client.shared.doc("inbox").root
        let linked = Client.shared.doc("app").root["link"]["state"].s == "up"
        let projects = r["projects"].arr
        let shown = Self.groups.filter { !r[$0.key].arr.isEmpty }
        let q = query.trimmingCharacters(in: .whitespaces)
        List {
            if !q.isEmpty { FoundThreads(query: q) } else {
            Section { ComputerCard(stats: r) }
            BotsWaiting()
            if shown.isEmpty && projects.isEmpty {
                Section {
                    ContentUnavailableView(linked ? L("mobile-home-empty-title") : L("mobile-home-unlinked-title"),
                                           systemImage: linked ? "bubble.left.and.bubble.right" : "bolt.horizontal.circle",
                                           description: Text(linked ? L("mobile-empty-threads") : L("mobile-home-unlinked")))
                }
                
            }
            ForEach(shown, id: \.key) { g in
                Section {
                    let all = r[g.key].arr
                    Button { sheet = .group(g.key) } label: {
                        GroupTitle(title: L(g.title), icon: g.icon, color: g.color, count: r["count_" + g.key].int, live: g.live)
                    }
                    ForEach(all.prefix(Self.shownPerGroup), id: \.["id"].i64) { t in ThreadRow(t: t, showProject: true) }
                    if r["count_" + g.key].int > Self.shownPerGroup {
                        Button { sheet = .group(g.key) } label: {
                            Text(L("mobile-project-all", ["n": r["count_" + g.key].int])).font(.footnote).foregroundStyle(Theme.accent)
                        }
                    }
                }
                
            }
            ForEach(projects, id: \.["id"].i64) { p in
                Section {
                    Button { sheet = .project(p["id"].i64) } label: { ProjectTitle(p: p) }
                    ForEach(p["threads"].arr, id: \.["id"].i64) { t in ThreadRow(t: t, showProject: false) }
                    if p["count"].int > p["threads"].arr.count {
                        Button { sheet = .project(p["id"].i64) } label: {
                            Text(L("mobile-project-all", ["n": p["count"].int])).font(.footnote).foregroundStyle(Theme.accent)
                        }
                    }
                }
                
            }
            if r["count_archived"].int + r["count_later"].int > 0 {
                Section {
                    ForEach(Self.putAway, id: \.key) { g in
                        if r["count_" + g.key].int > 0 {
                            Button { sheet = .marked(g.key) } label: {
                                GroupTitle(title: L(g.title), icon: g.icon, color: Theme.dim, count: r["count_" + g.key].int, live: false)
                            }
                            .accessibilityIdentifier("marked-" + g.key)
                        }
                    }
                }
            }
            }
        }
        .listStyle(.insetGrouped)
        .searchable(text: $query, prompt: L("mobile-search-threads"))
        .modifier(Uses(keys: q.isEmpty ? [] : ["find:" + q]))   // (the list's: a section with no rows yet never appears)
        .navigationTitle(L("mobile-tab-home"))
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button { nav.open(.draft(project: lastProject(r))) } label: { Image(systemName: "square.and.pencil") }
                    .accessibilityLabel(L("mobile-new-thread-here"))
                    .disabled(lastProject(r) == 0)
            }
        }
        .sheet(item: $sheet) { s in
            switch s {
            case .project(let id): ProjectThreadsSheet(project: id).environment(nav)
            case .group(let key):
                let g = Self.groups.first { $0.key == key }!
                GroupThreadsSheet(key: key, title: L(g.title)).environment(nav)
            case .marked(let key):
                GroupThreadsSheet(doc: "marked:" + key, key: "threads", title: L(Self.putAway.first { $0.key == key }!.title)).environment(nav)
            }
        }
        .uses("projects", "agents", "envs", "link")
    }

    private func lastProject(_ r: J) -> Int64 {
        let all = r["projects"].arr.flatMap { $0["threads"].arr }
        return all.max { $0["updated"].int < $1["updated"].int }?["project"].i64
            ?? Client.shared.doc("projects").root["projects"][0]["id"].i64
    }
}

/// how the link goes (the library's "link" view): its path -- straight to the computer, through the platform's relay by
/// UDP or by WebSocket -- and its round trip ("直连 · 12 ms"); nil before it is known
@MainActor func linkQuality() -> String? {
    let q = Client.shared.doc("link").root
    let path: String
    switch q["path"].int {
    case 1: path = L("mobile-link-direct")
    case 2: path = L("mobile-link-udp")
    case 3: path = L("mobile-link-ws")
    default: return nil
    }
    let ms = q["rtt_ms"].int >= 0 ? q["rtt_ms"].int : q["ping_ms"].int
    return ms >= 0 ? path + " · \(ms) ms" : path
}

/// Every project's threads matching the words (the library's find:, titles and project names, the archived too), newest
/// first; its own empty state.
struct FoundThreads: View {
    let query: String
    var body: some View {
        let key = "find:" + query
        let r = Client.shared.doc(key).root
        let ts = r["threads"].arr
        Section {
            if ts.isEmpty && Client.shared.doc(key).present {
                Text(L("mobile-search-none")).font(.footnote).foregroundStyle(Theme.dim)
            }
            ForEach(ts, id: \.["id"].i64) { t in ThreadRow(t: t, showProject: true) }
            if r["more"].int > 0 { Text(L("mobile-search-more", ["n": r["more"].int])).font(.footnote).foregroundStyle(Theme.dim) }
        }
    }
}

enum HomeSheet: Identifiable, Hashable {
    case project(Int64), group(String), marked(String)
    var id: String { switch self { case .project(let p): "p\(p)"; case .group(let g): "g" + g; case .marked(let m): "m" + m } }
}

/// One of the four groups whole (as the inbox lists it: its newest 50), or the archived / later list (its own view),
/// over the home page.
struct GroupThreadsSheet: View {
    @Environment(\.dismiss) private var dismiss
    var doc = "inbox"
    let key: String, title: String
    var body: some View {
        let ts = Client.shared.doc(doc).root[key].arr
        NavigationStack {
            List {
                ForEach(ts, id: \.["id"].i64) { t in ThreadRow(t: t, showProject: true, picked: { dismiss() }) }
            }
            .listStyle(.insetGrouped)
            .overlay { if ts.isEmpty && Client.shared.doc(doc).present { ContentUnavailableView(L("mobile-group-empty"), systemImage: "tray") } }
            .navigationTitle(title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(L("mobile-close")) { dismiss() } } }
        }
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
        .uses(doc)
    }
}

/// The computer this phone is on, how the link is, and what it has: projects, threads, running, agents. The menu
/// switches computers or goes to Settings to add one.
struct ComputerCard: View {
    let stats: J
    var body: some View {
        let envs = Client.shared.doc("envs").root
        let current = envs["current"].s
        let name = envs["envs"].arr.first { $0["id"].s == current }?["name"].s
        let link = Client.shared.doc("app").root["link"]
        let up = link["state"].s == "up"
        let agents = Client.shared.doc("agents").root["agents"].arr.filter { $0["available"].isNull || $0["available"].bool }.count
        VStack(spacing: 14) {
            Menu {
                ForEach(envs["envs"].arr, id: \.["id"].s) { e in
                    Button { Client.shared.cmd(["op": "env_connect", "id": e["id"].s]) } label: {
                        if e["id"].s == current { Label(e["name"].s, systemImage: "checkmark") } else { Label(e["name"].s, systemImage: "desktopcomputer") }
                    }
                }
                Divider()
                Button { Nav.shared.tab = 2 } label: { Label(L("mobile-computer-add"), systemImage: "plus") }
            } label: {
                HStack(spacing: 12) {
                    Image(systemName: "laptopcomputer").font(.system(size: 15, weight: .semibold)).foregroundStyle(.white)
                        .frame(width: 34, height: 34).background(Theme.accent, in: RoundedRectangle(cornerRadius: 8, style: .continuous))
                    VStack(alignment: .leading, spacing: 3) {
                        HStack(spacing: 4) {
                            Text(name ?? L("mobile-link-none")).font(.headline).foregroundStyle(Theme.ink).lineLimit(1)
                            Image(systemName: "chevron.up.chevron.down").font(.caption2.weight(.semibold)).foregroundStyle(Theme.dim)
                        }
                        HStack(spacing: 5) {
                            Circle().fill(up ? Theme.rev : link["failed"].bool ? Theme.err : Theme.wait).frame(width: 7, height: 7)
                            Text(current.isEmpty ? L("mobile-link-none") : up ? L("mobile-connected") + (linkQuality().map { " · " + $0 } ?? "")
                                 : link["failed"].bool ? L(link["status"].s) : L("mobile-connecting"))
                                .font(.caption).foregroundStyle(Theme.dim).lineLimit(1)
                                .accessibilityIdentifier("link-quality")
                        }
                    }
                    Spacer(minLength: 0)
                }
                .contentShape(Rectangle())
            }
            Divider().overlay(Theme.line)
            HStack {
                stat("folder", stats["count_projects"].int, "mobile-stat-projects")
                stat("bubble.left.and.bubble.right", stats["count_threads"].int, "mobile-stat-threads")
                stat("bolt", stats["count_running"].int, "mobile-stat-running")
                stat("cpu", agents, "mobile-stat-agents")
            }
            if let e = envs["envs"].arr.first(where: { $0["id"].s == current }) { DeskWays(env: e) }
        }
        .padding(.vertical, 6)
    }

    private func stat(_ icon: String, _ n: Int, _ label: String) -> some View {
        VStack(spacing: 3) {
            Image(systemName: icon).font(.footnote).foregroundStyle(Theme.accent)
            Text("\(n)").font(.title3.weight(.medium).monospacedDigit()).foregroundStyle(Theme.ink)
            Text(L(label)).font(.caption2).foregroundStyle(Theme.dim)
        }
        .frame(maxWidth: .infinity)
    }
}

/// A group's heading: its tile (pulsing while live), name and how many.
private struct GroupTitle: View {
    let title: String, icon: String, color: Color, count: Int
    var live = false
    var body: some View {
        HStack(spacing: 8) {
            Circle().fill(color).frame(width: 8, height: 8)
                .symbolEffect(.pulse, isActive: live)
            Text(title).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.ink)
            Text("\(count)").font(.subheadline.monospacedDigit()).foregroundStyle(Theme.dim)
            Spacer(minLength: 4)
            Image(systemName: "chevron.right").font(.caption.weight(.semibold)).foregroundStyle(Theme.faint)
        }
    }
}

/// A project's heading on the home page: its letters, name, what waits and runs, how many threads; opens them all.
private struct ProjectTitle: View {
    let p: J
    var body: some View {
        HStack(spacing: 12) {
            Text(String(p["name"].s.prefix(2)).uppercased())
                .font(.system(size: 11, weight: .bold, design: .monospaced))
                .frame(width: 28, height: 28)
                .background(Theme.fill2, in: RoundedRectangle(cornerRadius: 7, style: .continuous))
                .foregroundStyle(Theme.ink)
            Text(p["name"].s).font(.headline).foregroundStyle(Theme.ink).lineLimit(1)
            Spacer(minLength: 4)
            if p["waiting"].int > 0 { Label("\(p["waiting"].int)", systemImage: "hand.raised.fill").foregroundStyle(Theme.wait) }
            if p["running"].int > 0 { Label("\(p["running"].int)", systemImage: "bolt.fill").foregroundStyle(Theme.run) }
            Text("\(p["count"].int)").foregroundStyle(Theme.dim)
            Image(systemName: "chevron.right").font(.caption.weight(.semibold)).foregroundStyle(Theme.dim)
        }
        .font(.subheadline.monospacedDigit())
        .labelStyle(.titleAndIcon)
        .contentShape(Rectangle())
    }
}

/// All of a project's threads, over the home page; one picked closes it and opens the thread.
struct ProjectThreadsSheet: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(Nav.self) private var nav
    let project: Int64
    var body: some View {
        NavigationStack {
            ProjectThreadsList(project: project, picked: { dismiss() })
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) { Button(L("mobile-close")) { dismiss() } }
                    ToolbarItem(placement: .topBarTrailing) {
                        Button { dismiss(); nav.open(.draft(project: project)) } label: { Image(systemName: "square.and.pencil") }
                    .accessibilityLabel(L("mobile-new-thread-here"))
                    }
                }
        }
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
    }
}

extension J { subscript(dynamicKey k: String) -> J { self[k] } }

/// A thread in a list: its state's dot, title, where and what, when; swipe to answer a request, long press for the rest.
struct ThreadRow: View {
    @Environment(Nav.self) private var nav
    let t: J
    var showProject = true
    var picked: (() -> Void)? = nil

    var body: some View {
        Button { picked?(); nav.open(.thread(t["id"].i64)) } label: {
            // (v4 section 10: one line of title; under it the project and one thing -- the request, the error, the time;
            // the state as small marks at the right instead of words)
            HStack(alignment: .center, spacing: 10) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(threadTitle(t)).font(.body).foregroundStyle(Theme.ink).lineLimit(1)
                    Text(subtitle).font(.caption).foregroundStyle(Theme.dim).lineLimit(1)
                }
                Spacer(minLength: 4)
                HStack(spacing: 8) {
                    if t["pinned"].bool { Image(systemName: "pin.fill").font(.system(size: 10)).foregroundStyle(Theme.faint) }
                    if t["worktree"].bool { Image(systemName: "arrow.triangle.branch").font(.system(size: 11)).foregroundStyle(Theme.faint) }
                    mark
                }
            }
        }
        
        .accessibilityIdentifier("thread-row")
        .accessibilityValue(stateWords)
        .swipeActions(edge: .trailing, allowsFullSwipe: false) {
            if !t["ask"].isNull, let allow = option(kind: "allow") {
                Button(L("mobile-deny"), role: .destructive) { answer(option(kind: "reject")) }
                Button(L("mobile-allow")) { answer(allow) }.tint(Theme.rev)
            } else if t["archived"].bool {
                Button(L("mobile-unarchive")) { mark("archive", 0) }.tint(Theme.fill2)
            } else if t["snooze_until"].int > 0 {
                Button(L("mobile-unsnooze")) { mark("snooze", 0) }.tint(Theme.fill2)
            } else {
                Button(L("mobile-archive")) { mark("archive", 1) }.tint(Theme.fill2)
            }
        }
        .contextMenu {
            if Theme.canMarkUnread(t) {
                Button(t["unseen"].bool ? L("mobile-mark-read") : L("mobile-mark-unread"), systemImage: t["unseen"].bool ? "checkmark.circle" : "circle.fill") {
                    mark("unread", t["unseen"].bool ? 0 : 1)
                }
            }
            Button(t["pinned"].bool ? L("mobile-unpin") : L("mobile-pin"), systemImage: "pin") { mark("pin", t["pinned"].bool ? 0 : 1) }
            if t["snooze_until"].int > 0 { Button(L("mobile-unsnooze"), systemImage: "clock.arrow.circlepath") { mark("snooze", 0) } }
            else { Button(L("mobile-snooze"), systemImage: "clock") { mark("snooze", Int(Date().timeIntervalSince1970) + 3 * 3600) } }
            if t["archived"].bool { Button(L("mobile-unarchive"), systemImage: "tray.and.arrow.up") { mark("archive", 0) } }
            else { Button(L("mobile-archive"), systemImage: "archivebox") { mark("archive", 1) } }
        }
    }

    /// what its marks say, for VoiceOver
    private var stateWords: String {
        var w: [String] = []
        if !t["ask"].isNull || t["pending"].int > 0 { w.append(L("mobile-status-waiting")) }
        else if t["status"].s == "running" || t["status"].s == "starting" { w.append(L("mobile-status-running")) }
        else if t["status"].s == "error" { w.append(L("mobile-status-error")) }
        else if t["unseen"].bool { w.append(L("mobile-status-review")) }
        if t["pinned"].bool { w.append(L("mobile-pin")) }
        if t["worktree"].bool { w.append(L("mobile-worktree")) }
        return w.joined(separator: ", ")
    }

    private var subtitle: String {
        var parts: [String] = []
        if showProject, let p = t["project_name"].str { parts.append(p) }
        if t["ask"]["title"].str != nil { parts.append(askTitle(t["ask"])) }
        else if t["status"].s == "error", let e = t["error"].str { parts.append(coreText(e)) }
        else if t["status"].s == "running" || t["status"].s == "starting" { parts.append(L("mobile-status-running")) }
        else if t["bg_agents"].int > 0 { parts.append(L("chat-agents-running", ["n": t["bg_agents"].int])) }
        else if t["bg_tasks"].int > 0 { parts.append(L("chat-background", ["n": t["bg_tasks"].int])) }
        else { parts.append(ago(t["updated"].int)) }
        return parts.joined(separator: " · ")
    }
    /// the state's mark: the hand (waiting), turning (running), a red sign (error), a dot (done, not looked at)
    @ViewBuilder private var mark: some View {
        if !t["ask"].isNull || t["pending"].int > 0 { Image(systemName: "hand.raised.fill").font(.system(size: 12)).foregroundStyle(Theme.wait) }
        else if t["status"].s == "running" || t["status"].s == "starting" || t["bg_tasks"].int + t["bg_agents"].int > 0 { ProgressView().controlSize(.mini) }
        else if t["status"].s == "error" { Image(systemName: "exclamationmark.circle.fill").font(.system(size: 13)).foregroundStyle(Theme.err) }
        else if t["unseen"].bool { Circle().fill(Theme.accent).frame(width: 8, height: 8) }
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
    @State private var adding = false
    var body: some View {
        let ps = Client.shared.doc("projects").root["projects"].arr
        let shown = query.isEmpty ? ps : ps.filter { $0["name"].s.localizedCaseInsensitiveContains(query) }
        List {
            if ps.isEmpty {
                let linked = Client.shared.doc("app").root["link"]["state"].s == "up"
                ContentUnavailableView(linked ? L("mobile-empty-projects") : L("mobile-home-unlinked-title"),
                                       systemImage: linked ? "folder" : "bolt.horizontal.circle",
                                       description: linked ? nil : Text(L("mobile-connect-first")))
                    .listRowBackground(Color.clear)
            }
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
                            Text(projectNote(p)).font(p["group"].bool ? .footnote : Theme.mono).foregroundStyle(Theme.dim).lineLimit(1).truncationMode(.middle)
                            HStack(spacing: 6) {
                                count(p["waiting"].int, "mobile-status-waiting", Theme.wait)
                                count(p["running"].int, "mobile-status-running", Theme.run)
                                count(p["review"].int, "mobile-status-review", Theme.rev)
                                count(p["errors"].int, "mobile-status-error", Theme.err)
                            }
                        }
                    }
                }
                
            }
        }
        .listStyle(.insetGrouped)
        .searchable(text: $query, prompt: L("mobile-search-projects"))
        .navigationTitle(L("mobile-tab-projects"))
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button { adding = true } label: { Image(systemName: "plus") }
                    .accessibilityLabel(L("mobile-project-add"))
                    .accessibilityIdentifier("project-add")
                    .disabled(!linked())
            }
        }
        .sheet(isPresented: $adding) { AddProjectSheet().environment(nav) }
        .uses("projects", "app")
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
        ProjectThreadsList(project: project)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { nav.open(.draft(project: project)) } label: { Image(systemName: "square.and.pencil") }
                    .accessibilityLabel(L("mobile-new-thread-here"))
                }
            }
    }
}

/// A project's threads, newest first; with a search when there are many.
struct ProjectThreadsList: View {
    let project: Int64
    var picked: (() -> Void)? = nil
    @State private var query = ""
    var body: some View {
        let key = "threads:\(project)"
        let ts = Client.shared.doc(key).root["threads"].arr.filter { !$0["archived"].bool && $0["snooze_until"].int == 0 }   // (the put-away in their own lists)
        let shown = query.isEmpty ? ts : ts.filter { threadTitle($0).localizedCaseInsensitiveContains(query) }
        let name = Client.shared.doc("projects").root["projects"].arr.first { $0["id"].i64 == project }?["name"].s ?? ""
        List {
            if ts.isEmpty { Text(L("mobile-empty-threads")).foregroundStyle(Theme.dim) }
            ForEach(shown, id: \.["id"].i64) { t in ThreadRow(t: t, showProject: false, picked: picked) }
        }
        .listStyle(.insetGrouped)
        .searchable(text: $query, prompt: L("mobile-search-threads"))
        .navigationTitle(name)
        .navigationBarTitleDisplayMode(.inline)
        .uses(key, "projects")
    }
}

/// A thread's title: the core's id for one with no first message yet ("\u{1}core-new-thread") in this language.
func threadTitle(_ t: J) -> String { t["title"].str.map(coreText) ?? L("mobile-new-thread") }
