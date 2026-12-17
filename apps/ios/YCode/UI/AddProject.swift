// Adding a project from the phone (docs/remote.md "远程时添加项目"; the window's ui_add_project): the computer's folders
// (the C library's browse:<path>, RK_BROWSE: its home first, a folder a line, hidden ones apart, at most YC_BROWSE_MAX),
// walked in a sheet; "add this folder" asks for the workspace's trust as the window does (agents run the hooks and MCP
// servers a folder configures without asking), then CMD_ADD_PROJECT. A folder that is a project already is just opened.
import SwiftUI

struct AddProjectSheet: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(Nav.self) private var nav
    @State private var path = AddProjectSheet.start   // asked of the core ("" its home); the folder it resolved comes back as "dir"
    @State private var hidden = false
    @State private var trusting = false
    @State private var query = ""

    var body: some View {
        let key = "browse:" + path
        let r = Client.shared.doc(key).root
        let dir = r["dir"].s
        let all = (r["folders"].arr + (hidden ? r["hidden"].arr : [])).map(\.s)
        let shown = query.isEmpty ? all : all.filter { $0.localizedCaseInsensitiveContains(query) }
        NavigationStack {
            List {
                Section {
                    HStack(spacing: 8) {
                        Image(systemName: "folder.fill").foregroundStyle(Theme.accent)
                        Text(dir.isEmpty ? " " : dir).font(Theme.mono).foregroundStyle(Theme.ink).lineLimit(2).truncationMode(.head)
                            .accessibilityIdentifier("browse-dir")
                    }
                    if dir != "/" && !dir.isEmpty {
                        Button { go((dir as NSString).deletingLastPathComponent) } label: {
                            Label(L("mobile-browse-up"), systemImage: "arrow.turn.left.up")
                        }
                        .accessibilityIdentifier("browse-up")
                    }
                }
                Section {
                    if r["state"].s == "error" {
                        Text(coreText(r["error"].s)).font(.footnote).foregroundStyle(Theme.err)
                    } else if !Client.shared.doc(key).present || (r["state"].s == "loading" && all.isEmpty) {
                        ForEach(0..<6, id: \.self) { _ in SkeletonLines(height: 18) }
                    } else if shown.isEmpty {
                        Text(L("mobile-browse-empty")).font(.footnote).foregroundStyle(Theme.dim)
                    }
                    ForEach(shown, id: \.self) { f in
                        Button { go(dir == "/" ? "/" + f : dir + "/" + f) } label: {
                            HStack(spacing: 10) {
                                Image(systemName: "folder").foregroundStyle(f.hasPrefix(".") ? Theme.faint : Theme.dim)
                                Text(f).foregroundStyle(Theme.ink).lineLimit(1)
                                Spacer(minLength: 0)
                                Image(systemName: "chevron.right").font(.caption2.weight(.semibold)).foregroundStyle(Theme.faint)
                            }
                        }
                        .accessibilityIdentifier("browse-" + f)
                    }
                    if r["more"].int > 0 {
                        Text(L("mobile-browse-more", ["n": r["more"].int])).font(.footnote).foregroundStyle(Theme.dim)
                    }
                }
                if !r["hidden"].arr.isEmpty {
                    Section { Toggle(L("mobile-browse-hidden"), isOn: $hidden) }
                }
            }
            .listStyle(.insetGrouped)
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always), prompt: L("mobile-browse-search"))
            .animation(.easeOut(duration: 0.16), value: dir)
            .navigationTitle(L("mobile-project-add"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(L("mobile-close")) { dismiss() } }
            }
            .safeAreaInset(edge: .bottom) {
                Button { add(dir) } label: {
                    Text(L("mobile-browse-here")).font(.body.weight(.semibold)).frame(maxWidth: .infinity).padding(.vertical, 14)
                        .background(Theme.ink, in: Capsule()).foregroundStyle(Theme.bg)
                }
                .disabled(dir.isEmpty || !linked())
                .opacity(dir.isEmpty || !linked() ? 0.4 : 1)
                .padding(.horizontal, Space.card).padding(.bottom, 8)
                .accessibilityIdentifier("browse-add")
            }
            .alert(L("mobile-trust-title"), isPresented: $trusting) {
                Button(L("mobile-cancel"), role: .cancel) {}
                Button(L("mobile-trust-ok")) {
                    Client.shared.cmd(["op": "add_project", "path": dir])
                    dismiss()
                }
            } message: { Text(L("mobile-trust-desc") + "\n\n" + dir) }
        }
        .presentationDragIndicator(.visible)
        .uses(key)
    }

    /// where it starts: the computer's home (tests, debug builds: YCODE_BROWSE, a scratch folder on the test host)
    private static var start: String {
        #if DEBUG
        if let p = ProcessInfo.processInfo.environment["YCODE_BROWSE"] { return p }
        #endif
        return ""
    }

    private func go(_ p: String) { query = ""; withAnimation(.easeOut(duration: 0.16)) { path = p } }

    /// a project already: opened, no trust asked again (the window's); else trust asked
    private func add(_ dir: String) {
        if let p = Client.shared.doc("projects").root["projects"].arr.first(where: { $0["path"].s == dir }) {
            dismiss()
            nav.open(.project(p["id"].i64))
            return
        }
        trusting = true
    }
}
