// Translation (the window's: docs/design/agent/translation.md, translation-send.md; views/translate.c). A reply: a
// "Translate" in its actions -- translated by the computer's text task, streamed under it, stopped, shown or hidden,
// tried again when it failed; kept by the core, so the window shows the same. A message of yours translated before it
// went (the computer's switch, translation.send): a line under it says so, opens what the agent got; when it failed,
// the message has not gone: try again, or send it as written.
import SwiftUI

/// the language replies go into: the computer's setting (translation.language), else the phone's own
@MainActor func replyLang() -> String {
    let set = Client.shared.doc("settings").root["settings"]["translation.language"].s
    if !set.isEmpty { return set }
    let p = Locale.preferredLanguages.first ?? "en"
    return p.hasPrefix("zh") ? "zh-CN" : p.hasPrefix("ja") ? "ja" : p.hasPrefix("ko") ? "ko" : "en"
}

/// a language's name in this phone's language ("zh-CN" -> "中文（中国）"; "" English, the send setting's default)
func langName(_ tag: String) -> String {
    let t = tag.isEmpty ? "en" : tag
    return Locale.current.localizedString(forIdentifier: t) ?? t
}

/// the replies whose translation shows, for the whole conversation (the window keeps UI_TR_KEYS; here the page's)
@Observable final class TrShown { var set: Set<Int> = [] }

/// a reply's translation key in the language replies go into
@MainActor func trKey(_ thread: Int64, _ seq: Int) -> String { "tr:\(thread):\(seq):\(replyLang())" }

/// The reply's "Translate": not asked -> translated and shown; running -> stopped; done -> shown or hidden; failed -> again.
struct TranslateButton: View {
    let thread: Int64
    let seq: Int
    let shown: TrShown
    var body: some View {
        let key = trKey(thread, seq)
        let state = Client.shared.doc(key).root["tr"]["state"].s
        let open = shown.set.contains(seq)
        Button {
            switch state {
            case "waiting", "running": Client.shared.cmd(["op": "translate", "thread": thread, "seq": seq, "lang": replyLang(), "stop": true])
            case "done": toggle()
            default:   // none, error: (again)
                Client.shared.cmd(["op": "translate", "thread": thread, "seq": seq, "lang": replyLang()])
                withAnimation(.easeOut(duration: 0.16)) { _ = shown.set.insert(seq) }
            }
        } label: {
            Image(systemName: state == "waiting" || state == "running" ? "stop.circle" : open && state == "done" ? "character.bubble.fill" : "character.bubble")
                .target()
        }
        .accessibilityLabel(state == "waiting" || state == "running" ? L("chat-translate-stop") : state == "done" ? (open ? L("chat-translate-hide") : L("chat-translate-show"))
                            : state == "error" ? L("chat-translate-retry") : L("chat-translate"))
        .accessibilityIdentifier("translate")
        .uses(key, "settings")
    }
    private func toggle() { withAnimation(.easeOut(duration: 0.16)) { if shown.set.contains(seq) { shown.set.remove(seq) } else { shown.set.insert(seq) } } }
}

/// The translation under a reply: its head (language, model), the text streamed as it comes (placeholders before its
/// first piece), a note when only the start was translated, the failure with a retry.
struct TranslationView: View {
    let thread: Int64
    let seq: Int
    var body: some View {
        let key = trKey(thread, seq)
        let tr = Client.shared.doc(key).root["tr"]
        let state = tr["state"].s
        HStack(alignment: .top, spacing: 10) {
            Rectangle().fill(Theme.line).frame(width: 2)
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 6) {
                    Text(L("chat-translation-head", ["lang": langName(replyLang())])).font(.caption).foregroundStyle(Theme.dim)
                        .shimmer(state == "waiting" || state == "running")
                    if let model = tr["model"].str, !model.isEmpty { Text("· " + model).font(.caption).foregroundStyle(Theme.faint) }
                    Spacer()
                    if state == "done" {
                        Button { UIPasteboard.general.string = tr["text"].s } label: { Image(systemName: "doc.on.doc").font(.caption) }
                            .accessibilityLabel(L("mobile-copy"))
                            .foregroundStyle(Theme.dim)
                    }
                }
                if state == "error" {
                    Text(coreText(tr["error"].str ?? L("chat-translate-failed"))).font(.footnote).foregroundStyle(Theme.err)
                    Button(L("chat-translate-retry")) { Client.shared.cmd(["op": "translate", "thread": thread, "seq": seq, "lang": replyLang()]) }
                        .font(.footnote.weight(.semibold))
                } else if tr["text"].s.isEmpty {
                    SkeletonLines(height: 50)
                } else {
                    StreamedText(text: tr["text"].s, done: state == "done")
                    if tr["cut"].bool { Text(L("chat-translate-cut")).font(.caption).foregroundStyle(Theme.dim) }
                }
            }
        }
        .transition(.opacity)
        .uses(key, "settings")
    }
}

/// A message of yours translated before it went (its item's detail "send"): translating; sent translated (opens what the
/// agent got); sent as written; failed (it has not gone: again, or as written).
struct SentTranslation: View {
    let thread: Int64
    let seq: Int
    let send: J
    let shown: TrShown
    var body: some View {
        let state = send["state"].s
        let lang = langName(send["lang"].s)
        let open = shown.set.contains(-seq) || state == "running" || state == "waiting" || state == "failed"   // (-seq: a sent one's, apart from replies)
        VStack(alignment: .trailing, spacing: 8) {
            switch state {
            case "waiting", "running":
                Text(L("chat-sent-translating", ["lang": lang])).font(.caption).foregroundStyle(Theme.dim).shimmer(true)
            case "done":
                Button { withAnimation(.easeOut(duration: 0.16)) { if shown.set.contains(-seq) { shown.set.remove(-seq) } else { shown.set.insert(-seq) } } } label: {
                    HStack(spacing: 4) {
                        Text(L("chat-sent-translated", ["lang": lang]))
                        Image(systemName: "chevron.right").font(.system(size: 9, weight: .semibold)).rotationEffect(.degrees(open ? 90 : 0))
                    }
                    .font(.caption).foregroundStyle(Theme.dim)
                }
                .accessibilityIdentifier("sent-translation")
            case "original":
                Text(L("chat-sent-as-written")).font(.caption).foregroundStyle(Theme.dim)
            case "failed":
                VStack(alignment: .trailing, spacing: 6) {
                    Text(L("chat-sent-failed")).font(.caption.weight(.semibold)).foregroundStyle(Theme.err)
                    if let e = send["error"].str, !e.isEmpty { Text(coreText(e)).font(.caption).foregroundStyle(Theme.dim).multilineTextAlignment(.trailing) }
                    HStack(spacing: 10) {
                        Button(L("chat-sent-original")) { Client.shared.cmd(["op": "send_original", "thread": thread, "seq": seq]) }
                            .accessibilityIdentifier("send-original")
                        Button(L("chat-sent-retry")) { Client.shared.cmd(["op": "send_retry", "thread": thread, "seq": seq]) }
                            .fontWeight(.semibold)
                            .accessibilityIdentifier("send-retry")
                    }
                    .font(.footnote)
                }
            default: EmptyView()
            }
            if open && (state == "done" || state == "running" || state == "waiting"), !send["text"].s.isEmpty {
                VStack(alignment: .leading, spacing: 6) {
                    Text(L("chat-sent-head", ["lang": lang])).font(.caption).foregroundStyle(Theme.dim)
                    Text(send["text"].s).font(.callout).foregroundStyle(Theme.ink).textSelection(.enabled)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                .padding(12)
                .overlay(RoundedRectangle(cornerRadius: 14).stroke(Theme.line))
                .transition(.opacity)
            }
        }
        .frame(maxWidth: .infinity, alignment: .trailing)
    }
}
