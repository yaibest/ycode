// YCode's tint over the platform's controls (docs/design/mobile/mobile.md "YCode 色调"): the site's dark palette and
// its light counterpart, the state colors, monospace for code and small labels, corners smaller than the system's.
import SwiftUI
import UIKit

enum Theme {
    private static func dyn(_ dark: UInt32, _ light: UInt32) -> Color {
        Color(UIColor { $0.userInterfaceStyle == .dark ? UIColor(hex: dark) : UIColor(hex: light) })
    }
    static let bg = dyn(0x08090B, 0xFAFBFC)
    static let card = dyn(0x0F1114, 0xFFFFFF)
    static let fill = dyn(0x15171B, 0xECEEF1)
    static let fill2 = dyn(0x22262D, 0xE2E5EA)
    static let line = dyn(0x1F2227, 0xDCDFE4)
    static let ink = dyn(0xECEEF1, 0x16181C)
    static let dim = dyn(0x7D838E, 0x6B717C)
    static let accent = dyn(0x6AA5FF, 0x2F6FDB)
    static let onAccent = dyn(0x06121F, 0xFFFFFF)
    static let code = dyn(0x1A1D22, 0xEEF0F3)
    static let run = dyn(0x6AA5FF, 0x2F6FDB)
    static let wait = dyn(0xF0A43A, 0xC77A12)
    static let err = dyn(0xF0645A, 0xD23B32)
    static let rev = dyn(0x45C08A, 0x22955F)

    static let radius: CGFloat = 8
    static let mono = Font.system(.footnote, design: .monospaced)
    static let label = Font.system(size: 11, weight: .semibold, design: .monospaced)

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
