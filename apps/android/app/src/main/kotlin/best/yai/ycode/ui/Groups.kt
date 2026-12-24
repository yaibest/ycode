// Project groups (plan 26; docs/design/group/group.md): a project of several, with a folder of its own. A conversation in
// one works in its members' folders, so the pages behind it (files, changes, the terminal) show those too. From the
// "projects" view: "group", "members" [{id, root (0 off the list), name}].
package best.yai.ycode.ui

import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L

data class Place(val root: Long, val name: String)

/** the project group whose own folder that root is; null: a project's, or a worktree's */
fun groupAt(root: Long): J? = if (root == 0L) null else Client.doc("projects").root["projects"].arr.firstOrNull { it["group"].bool && it["root"].i64 == root }

/** a group's members that are there, in its order; own: its own folder's root, last (0: without) */
fun places(group: J, own: Long): List<Place> =
    group["members"].arr.filter { it["root"].i64 != 0L }.map { Place(it["root"].i64, it["name"].s) } +
        if (own == 0L) emptyList() else listOf(Place(own, L("group-own-folder")))

/** the name of the member of the group at `root` whose folder `at` is; "" none */
fun memberName(root: Long, at: Long): String =
    if (at == 0L || at == root) "" else groupAt(root)?.let { g -> places(g, 0).firstOrNull { it.root == at }?.name } ?: ""

/** what stands under a project's name in the lists: its folder, a group's members instead */
fun projectNote(p: J): String =
    if (!p["group"].bool) p["path"].s else L("mobile-project-group", "names" to p["members"].arr.joinToString(L("mobile-list-comma")) { it["name"].s })
