// The system's own colors for now (2026-12-17: YCode's palette did not look right on iOS; a theme system later): the
// grouped backgrounds, labels, fills and separators of UIKit, the system blue as the tint, the system's state colors;
// monospace for code and small labels.
import SwiftUI
import UIKit

enum Theme {
    private static func dyn(_ dark: UInt32, _ light: UInt32) -> Color {
        Color(UIColor { $0.userInterfaceStyle == .dark ? UIColor(hex: dark) : UIColor(hex: light) })
    }
    static let bg = Color(uiColor: .systemBackground)
    static let groupBg = Color(uiColor: .systemGroupedBackground)
    static let card = Color(uiColor: .secondarySystemGroupedBackground)
    static let fill = Color(uiColor: .secondarySystemFill)
    static let fill2 = Color(uiColor: .tertiarySystemFill)
    static let bubble = Color(uiColor: .secondarySystemBackground)
    static let line = Color(uiColor: .separator)
    static let ink = Color(uiColor: .label)
    static let dim = Color(uiColor: .secondaryLabel)
    static let faint = Color(uiColor: .tertiaryLabel)
    static let accent = Color.accentColor
    static let onAccent = Color.white
    static let code = Color(uiColor: .secondarySystemBackground)
    static let run = Color(uiColor: .systemBlue)
    static let wait = Color(uiColor: .systemOrange)
    static let err = Color(uiColor: .systemRed)
    static let rev = Color(uiColor: .systemGreen)

    static let radius: CGFloat = 8
    static let mono = Font.system(.footnote, design: .monospaced)
    static let label = Font.system(size: 11, weight: .semibold, design: .monospaced)

    /// Its unread mark may be changed: a turn ended, and no other state shows before it (the window's may_unread).
    static func canMarkUnread(_ t: J) -> Bool {
        t["turns"].int > 0 && t["parent"].i64 == 0 && t["pending"].int == 0 && t["ask"].isNull && !t["archived"].bool
            && !["running", "starting", "error"].contains(t["status"].s) && t["bg_tasks"].int + t["bg_agents"].int == 0
    }

    /// A thread's state color: waiting, running, error, to review; nil for idle.
    static func state(_ t: J) -> Color? {
        if t["pending"].int > 0 || !t["ask"].isNull { return wait }
        switch t["status"].s {
        case "running", "starting": return run
        case "error": return err
        default: return t["unseen"].bool ? rev : nil
        }
    }

    /// The colors of src/syntax's token kinds (views.h file:'s "kinds"), by name.
    static func token(_ kind: String) -> Color {
        switch kind {
        case "keyword", "tag": return dyn(0xC678DD, 0xA626A4)
        case "type", "builtin": return dyn(0x56B6C2, 0x0184BC)
        case "string", "inserted": return dyn(0x98C379, 0x50A14F)
        case "number", "escape", "attribute": return dyn(0xD19A66, 0x986801)
        case "comment": return dim
        case "function", "decorator", "heading", "link": return dyn(0x61AFEF, 0x4078F2)
        case "deleted", "warning": return err
        case "property", "variable": return dyn(0xE06C75, 0xE45649)
        default: return ink
        }
    }
}

extension UIColor {
    convenience init(hex: UInt32) {
        self.init(red: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
    }
}

/// A small mono label in capitals, as the site's.
struct Tag: View {
    let text: String
    var body: some View { Text(text.uppercased()).font(Theme.label).tracking(0.8).foregroundStyle(Theme.dim) }
}

/// Times as the core gave them (R7): "2 min ago" from Unix seconds.
func ago(_ unix: Int) -> String {
    guard unix > 0 else { return "" }
    let s = Int(Date().timeIntervalSince1970) - unix
    if s < 60 { return L("mobile-ago-now") }
    if s < 3600 { return L("mobile-ago-min", ["n": s / 60]) }
    if s < 86400 { return L("mobile-ago-hour", ["n": s / 3600]) }
    return L("mobile-ago-day", ["n": s / 86400])
}
