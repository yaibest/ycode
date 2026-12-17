// The app's text (plan 17; tools/gen-mobile-strings.py): the same Fluent files as the window's, compiled to
// Resources/strings.json. This puts the variables in and picks a select's variant; an id the language lacks falls back
// to English, one nobody has shows as it is (a program's own words come through so).
import Foundation

enum Strings {
    private static let table: (source: [String: Any], current: [String: Any], plural: (Int) -> String) = {
        guard let url = Bundle.main.url(forResource: "strings", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let doc = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let locales = doc["locales"] as? [String: Any] else { return ([:], [:], { _ in "other" }) }
        let source = locales[doc["source"] as? String ?? "en-US"] as? [String: Any] ?? [:]
        let lang = Locale.preferredLanguages.first ?? "en"
        let tag = lang.hasPrefix("zh") ? "zh-CN" : "en-US"
        let current = locales[tag] as? [String: Any] ?? source
        let plural: (Int) -> String = tag == "en-US" ? { $0 == 1 ? "one" : "other" } : { _ in "other" }
        return (source, current, plural)
    }()

    static func text(_ id: String, _ args: [String: Any] = [:]) -> String {
        if id.hasPrefix("\u{1}") { return core(id) }
        guard let parts = (table.current[id] ?? table.source[id]) as? [Any] else { return id }
        return render(parts, args)
    }

    /// The core's words (proto/msg.h YC_T): "\u{1}<id>", its variables $a and $b each after a "\u{1f}"; a variable that
    /// is an id itself (YC_T_REF, a leading "\u{e}") is translated too. An id nobody knows shows as its name.
    static func core(_ s: String) -> String {
        let f = s.dropFirst().split(separator: "\u{1f}", maxSplits: 2, omittingEmptySubsequences: false).map(String.init)
        func arg(_ i: Int) -> String {
            guard i < f.count else { return "" }
            return f[i].hasPrefix("\u{e}") ? text(String(f[i].dropFirst())) : f[i]
        }
        guard let parts = (table.current[f[0]] ?? table.source[f[0]]) as? [Any] else { return f[0] }
        return render(parts, ["a": arg(1), "b": arg(2)])
    }

    private static func render(_ parts: [Any], _ args: [String: Any]) -> String {
        var out = ""
        for p in parts {
            if let s = p as? String { out += s; continue }
            guard let d = p as? [String: Any] else { continue }
            if let v = d["v"] as? String { out += args[v].map { "\($0)" } ?? "" }
            else if let s = d["s"] as? String, let cases = d["c"] as? [[Any]] {
                let value = args[s]
                let num = (value as? Int) ?? (value as? NSNumber)?.intValue
                let key = num.map { String($0) }, cat = num.map(table.plural)
                let pick = cases.first { ($0[0] as? String) == key } ?? cases.first { ($0[0] as? String) == cat }
                    ?? cases.first { ($0[0] as? String) == (value as? String) } ?? cases.first { ($0[1] as? Bool) == true }
                if let pick, let ps = pick[2] as? [Any] { out += render(ps, args) }
            }
        }
        return out
    }
}

/// Text from the core or a program: the core's own words ("\u{1}<id>…") translated, anything else as it came (an agent's
/// words that happen to look like an id are not taken for one).
func coreText(_ s: String) -> String { s.hasPrefix("\u{1}") ? Strings.core(s) : s }

/// Shorthand: L("mobile-tab-threads"), L("mobile-filter-waiting", ["n": 2]).
func L(_ id: String, _ args: [String: Any] = [:]) -> String { Strings.text(id, args) }

/// (debug builds, YCODE_DUMP set: what the views do, to the console)
func debugPrint(_ s: @autoclosure () -> String) {
    #if DEBUG
    if ProcessInfo.processInfo.environment["YCODE_DUMP"] != nil { print(s()) }
    #endif
}
