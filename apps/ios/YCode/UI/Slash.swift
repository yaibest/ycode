// "/" commands (docs/agents.md "“/”命令和压缩"; the window's composer.c slash_menu): typed at the start of the composer,
// one word, a list over the text of the agent's commands (the C library's slash view: the session's list, else its
// agent's last) and YCode's own, filtered as it is typed, best first as the window's (a name starting with it, then
// one holding it, then a description; by group, then name). A tap: YCode's own done here, the agent's filled in as
// "/name " to be sent as the message's text.
import SwiftUI

/// YCode's own commands (composer.c OWN_NAMES): what they need to be offered
enum OwnCommand: String, CaseIterable {
    case model, effort, rename, clear
    var label: String { L("mobile-cmd-" + rawValue) }
    var hint: String { self == .rename ? "<name>" : "" }
}

struct SlashEntry: Identifiable {
    let name, description, hint: String
    let group: Int          // 0 YCode's own, then builtin, project, user, skill, plugin, other (ui/model.h UI_CMD_*)
    let own: OwnCommand?
    var id: String { (own == nil ? "a:" : "o:") + name }
}

enum Slash {
    static let shown = 60   // matches listed (SLASH_SHOWN); the rest found by typing more
    private static let groups = ["builtin", "project", "user", "skill", "plugin", "other"]

    /// the "/query" being typed: the whole text, one word; nil none
    static func query(_ text: String) -> String? {
        guard text.hasPrefix("/"), !text.contains(where: { $0 == " " || $0 == "\n" || $0 == "\t" }) else { return nil }
        return String(text.dropFirst())
    }

    /// the matches, best first
    static func matches(_ q: String, commands: [J], own: [OwnCommand]) -> [SlashEntry] {
        var all: [SlashEntry] = own.map { SlashEntry(name: $0.rawValue, description: $0.label, hint: $0.hint, group: 0, own: $0) }
        let ownNames = Set(own.map(\.rawValue))
        for c in commands {
            let name = c["name"].s
            guard !name.isEmpty, !ownNames.contains(name) else { continue }   // (YCode does it: the agent's of that name not listed)
            let g = (groups.firstIndex(of: c["group"].s) ?? groups.count - 1) + 1
            all.append(SlashEntry(name: name, description: coreText(c["description"].s), hint: c["hint"].s, group: g, own: nil))
        }
        let scored = all.compactMap { e -> (Int, SlashEntry)? in
            guard let s = score(e.name, e.description, q) else { return nil }
            return (s * 8 + e.group, e)
        }
        return scored.sorted { $0.0 != $1.0 ? $0.0 < $1.0 : $0.1.name < $1.1.name }.prefix(shown).map(\.1)
    }

    private static func score(_ name: String, _ desc: String, _ q: String) -> Int? {
        if q.isEmpty || name.lowercased().hasPrefix(q.lowercased()) { return name.count }
        if let r = name.range(of: q, options: .caseInsensitive) { return 1000 + name.distance(from: name.startIndex, to: r.lowerBound) }
        if desc.range(of: q, options: .caseInsensitive) != nil { return 2000 }
        return nil
    }
}

/// The list over the composer's text while a "/word" is typed.
struct SlashList: View {
    let thread: Int64
    let agent: String
    let query: String
    let own: [OwnCommand]
    let picked: (SlashEntry) -> Void

    var body: some View {
        let key = "slash:\(thread):cmds:\(agent)"
        let found = Slash.matches(query, commands: Client.shared.doc(key).root["commands"].arr, own: own)
        VStack(spacing: 0) {
            if found.isEmpty { Color.clear.frame(height: 0) }   // (still there: its view used while the word is typed)
            else {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(found) { e in
                            Button { picked(e) } label: {
                                HStack(alignment: .firstTextBaseline, spacing: 8) {
                                    Text("/" + e.name).font(.callout.monospaced().weight(.medium)).foregroundStyle(Theme.ink).lineLimit(1)
                                    if !e.hint.isEmpty { Text(e.hint).font(.caption.monospaced()).foregroundStyle(Theme.faint).lineLimit(1) }
                                    Text(e.description).font(.caption).foregroundStyle(Theme.dim).lineLimit(1)
                                    Spacer(minLength: 0)
                                    if e.own != nil { Image(systemName: "sparkle").font(.system(size: 10)).foregroundStyle(Theme.faint) }
                                }
                                .padding(.vertical, 8).padding(.horizontal, 4)
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .accessibilityIdentifier("slash-" + e.name)
                        }
                    }
                }
                .frame(height: min(CGFloat(found.count) * 37, 222))   // (to its rows, at most six then it scrolls)
                .transition(.opacity)
            }
        }
        .uses(key)
    }
}

// "@" files (the window's composer.c mention list): the word being typed at the end starting with "@", the folder's
// files matching it (the C library's files:<root>:<query>, the quick open's fuzzy match over the core's file index),
// a tap puts "@<path> " in its place.
enum Mention {
    /// the "@query" at the end: where its "@" is and what follows; nil none
    static func query(_ text: String) -> (at: String.Index, q: String)? {
        guard let at = text.lastIndex(of: "@") else { return nil }
        if at != text.startIndex, !text[text.index(before: at)].isWhitespace { return nil }   // (an address, not a mention)
        let q = text[text.index(after: at)...]
        guard !q.contains(where: { $0.isWhitespace }), q.count <= 120 else { return nil }
        return (at, String(q))
    }
}

struct MentionList: View {
    let root: Int64
    let query: String
    let picked: (String) -> Void

    var body: some View {
        let key = "files:\(root):\(query)"
        let found = Array(Client.shared.doc(key).root["files"].arr.prefix(Slash.shown))
        VStack(spacing: 0) {
            if found.isEmpty { Color.clear.frame(height: 0) }
            else {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(found, id: \.["path"].s) { f in
                            let path = f["path"].s
                            Button { picked(path) } label: {
                                HStack(spacing: 8) {
                                    Image(systemName: "doc").font(.system(size: 12)).foregroundStyle(Theme.faint)
                                    Text((path as NSString).lastPathComponent).font(.callout).foregroundStyle(Theme.ink).lineLimit(1)
                                    Text((path as NSString).deletingLastPathComponent).font(.caption).foregroundStyle(Theme.faint)
                                        .lineLimit(1).truncationMode(.head)
                                    Spacer(minLength: 0)
                                }
                                .padding(.vertical, 8).padding(.horizontal, 4)
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .accessibilityIdentifier("mention-" + path)
                        }
                    }
                }
                .frame(height: min(CGFloat(found.count) * 37, 222))
                .transition(.opacity)
            }
        }
        .uses(key)
    }
}
