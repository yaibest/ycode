// What is written in a composer and not sent yet, kept per computer and thread (a new thread's per project): back when
// the page comes back, after the app was put away or ended by the system. The client's own state (R5: unsaved
// backups belong to the client), in the app's defaults. Bounded as the window's (session.c thread_drafts): at most
// MAX of them and BYTES in all, the least recently written out first.
import Foundation

@MainActor enum Drafts {
    static let max = 64            // drafts kept (THREAD_DRAFTS_MAX)
    static let bytes = 128 << 10   // their text in all (THREAD_DRAFTS_BYTES)
    private static let key = "drafts.v1"
    private struct Entry: Codable { var text: String; var at: Double }
    private static var all: [String: Entry] = {
        guard let d = UserDefaults.standard.data(forKey: key), let m = try? JSONDecoder().decode([String: Entry].self, from: d) else { return [:] }
        return m
    }()

    /// the key of a thread's composer ("<computer>:t<thread>") or a new thread's in a project ("<computer>:p<project>")
    static func key(thread: Int64, project: Int64) -> String {
        let env = Client.shared.doc("envs").root["current"].s
        return thread != 0 ? "\(env):t\(thread)" : "\(env):p\(project)"
    }

    static func text(_ k: String) -> String { all[k]?.text ?? "" }

    /// written (empty: gone); the oldest go past the bounds
    static func set(_ k: String, _ text: String) {
        if text.isEmpty { if all.removeValue(forKey: k) == nil { return } }
        else { all[k] = Entry(text: String(text.prefix(32 << 10)), at: Date().timeIntervalSince1970) }
        while all.count > max || all.values.reduce(0, { $0 + $1.text.utf8.count }) > bytes {
            guard let old = all.min(by: { $0.value.at < $1.value.at })?.key else { break }
            all.removeValue(forKey: old)
        }
        if let d = try? JSONEncoder().encode(all) { UserDefaults.standard.set(d, forKey: key) }
    }

    static var count: Int { all.count }   // (tests)
}
