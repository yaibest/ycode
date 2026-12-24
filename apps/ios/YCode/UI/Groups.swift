// Project groups (plan 26; docs/design/group/group.md): a project of several, with a folder of its own. A conversation in
// one works in its members' folders, so the pages behind it (files, changes, the terminal) show those too. From the
// "projects" view: "group", "members" [{id, root (0 off the list), name}].
import Foundation

struct Place: Hashable { let root: Int64, name: String }

/// the project group whose own folder that root is; nil: a project's, or a worktree's
@MainActor func groupAt(_ root: Int64) -> J? {
    root == 0 ? nil : Client.shared.doc("projects").root["projects"].arr.first { $0["group"].bool && $0["root"].i64 == root }
}

/// a group's members that are there, in its order; own: its own folder's root, last (0: without)
@MainActor func places(_ group: J, own: Int64) -> [Place] {
    group["members"].arr.filter { $0["root"].i64 != 0 }.map { Place(root: $0["root"].i64, name: $0["name"].s) }
        + (own == 0 ? [] : [Place(root: own, name: L("group-own-folder"))])
}

/// the name of the member of the group at `root` whose folder `at` is; "" none
@MainActor func memberName(of root: Int64, at: Int64) -> String {
    guard at != 0, at != root, let g = groupAt(root) else { return "" }
    return places(g, own: 0).first { $0.root == at }?.name ?? ""
}

/// what stands under a project's name in the lists: its folder, a group's members instead
@MainActor func projectNote(_ p: J) -> String {
    guard p["group"].bool else { return p["path"].s }
    return L("mobile-project-group", ["names": p["members"].arr.map { $0["name"].s }.joined(separator: L("mobile-list-comma"))])
}
