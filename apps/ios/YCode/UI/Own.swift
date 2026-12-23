// YCode's own tools in a conversation (plan 25, docs/design/agent/own-tools.md OT12): what a row says, in this app's
// language (the C library gives the parts: client/ownsay.h); a row about a conversation goes to it; one sent out is a card
// that says how it does now; a message another conversation sent is its cards; a request to call one lists every argument.
import SwiftUI

extension Nav {
    /// to a conversation from a row or a card in another: back to it when it is under this one, else on top
    func follow(_ thread: Int64) {
        let r = Route.thread(thread)
        if stack.contains(r) { back(to: r) } else if split { detail.append(r) } else { open(r) }
    }
}

/// the name in a row's words: a title, or a text of its own ("conversation 12")
private func rowName(_ r: J) -> String { r["name_id"].str.map { L($0, ["n": r["name_n"].int]) } ?? coreText(r["name"].s) }

/// An own tool's row in words (rowWords' part for them): its verb with the name and the number in it, what follows
func ownWords(_ r: J) -> (verb: String, arg: String) {
    let name = rowName(r), arg = r["arg_name"].bool ? name : r["arg"].s
    let short = !arg.isEmpty && name.count > 18 ? name.prefix(16).trimmingCharacters(in: .whitespaces) + "…" : name   // (words after it: they show too)
    return (r["verb"].str.map { L($0, ["name": short, "n": r["n"].int]) } ?? "", arg)
}

/// its right end: how it ended and how long it took ("exit 2 · 12s"; a wait's the other way round)
func ownMeta(_ r: J) -> String {
    let how = r["how"].str.map { L($0, ["n": r["how_n"].int]) } ?? ""
    let ms = r["ms"].isNull ? -1 : r["ms"].int
    let took = ms < 1000 ? "" : ms < 10000 && !r["took_first"].bool ? String(format: "%.1fs", Double(ms) / 1000) : duration(ms / 1000)
    return (r["took_first"].bool ? [took, how] : [how, took]).filter { !$0.isEmpty }.joined(separator: " · ")
}

/// a conversation's state in a word and its color: waiting for you, running, an error; "" idle
private func stateWord(_ now: J) -> (String, Color) {
    if now["waiting"].bool { return (L("mobile-status-waiting"), Theme.wait) }
    if now["running"].bool { return (L("mobile-status-running"), Theme.run) }
    if now["status"].s == "error" { return (L("mobile-status-error"), Theme.err) }
    return ("", Theme.dim)
}

/// a conversation sent out: what it is, how it does now (the item's document follows it), its branch and files; a tap opens it
struct SentCard: View {
    let own: J
    let row: J
    let go: () -> Void
    var body: some View {
        let now = own["now"]
        let (word, color) = stateWord(now)
        let facts = [now["branch"].s, now["files"].int > 0 ? L("chat-card-files", ["n": now["files"].int]) : ""].filter { !$0.isEmpty }
        Button(action: go) {
            VStack(alignment: .leading, spacing: 5) {
                HStack(spacing: 8) {
                    Image(systemName: "person.2").font(.system(size: 12, weight: .medium)).frame(width: 16).foregroundStyle(Theme.dim)
                    Text(ownWords(row).verb).foregroundStyle(Theme.dim)
                    Text(agentName(now["agent"].s)).foregroundStyle(Theme.dim).lineLimit(1)
                    Spacer(minLength: 4)
                    if now["running"].bool && !now["waiting"].bool { ProgressView().controlSize(.mini) }
                    if !word.isEmpty { Text(word).foregroundStyle(color) }
                    Image(systemName: "chevron.right").font(.system(size: 10, weight: .semibold)).foregroundStyle(Theme.faint)
                }
                .font(.caption)
                Text(coreText(now["title"].s)).font(.footnote.weight(.medium)).foregroundStyle(Theme.ink).lineLimit(2).multilineTextAlignment(.leading)
                if !facts.isEmpty { Text(facts.joined(separator: " · ")).font(.caption2).foregroundStyle(Theme.faint).lineLimit(1).truncationMode(.middle) }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 14).padding(.vertical, 11)
            .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 14, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).stroke(Theme.line.opacity(0.6)))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("own-card")
    }
}

/// the conversations a list named, each to be opened; the ones gone by their number
struct OwnList: View {
    let own: J
    let go: (Int64) -> Void
    @State private var all = false
    var body: some View {
        let ts = own["threads"].arr, shown = all ? ts : Array(ts.prefix(8))
        VStack(alignment: .leading, spacing: 0) {
            ForEach(shown, id: \.["id"].int) { t in
                let title = t["title"].str.flatMap { $0.isEmpty ? nil : coreText($0) } ?? L("chat-own-nth", ["n": t["id"].int])
                Button { go(t["id"].i64) } label: {
                    HStack {
                        Text(title).font(.footnote).foregroundStyle(t["gone"].bool ? Theme.faint : Theme.ink).lineLimit(1)
                        Spacer(minLength: 4)
                        if !t["gone"].bool { Image(systemName: "chevron.right").font(.system(size: 10, weight: .semibold)).foregroundStyle(Theme.faint) }
                    }
                    .frame(minHeight: 36).contentShape(Rectangle())
                }
                .buttonStyle(.plain).disabled(t["gone"].bool)
            }
            if ts.count > shown.count { Button(L("mobile-show-all")) { all = true }.font(.caption).frame(minHeight: 32) }
            if own["more"].int > 0 { Text(L("chat-own-more", ["n": own["more"].int])).font(.caption2).foregroundStyle(Theme.faint).padding(.vertical, 4) }
        }
    }
}

/// A message another conversation sent (a report, a task...), as its cards: from whom, how it ended, its words; the head
/// opens that conversation.
struct MessageCards: View {
    let thread: Int64
    let cards: [J]
    let go: (Int64) -> Void
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ForEach(Array(cards.enumerated()), id: \.offset) { _, c in MessageCard(c: c, go: c["thread"].i64 > 0 && !c["gone"].bool && c["thread"].i64 != thread ? { go(c["thread"].i64) } : nil) }
        }
    }
}

@MainActor func cardFrom(_ c: J) -> String { c["title"].s.isEmpty ? (c["agent"].s.isEmpty ? "YCode" : agentName(c["agent"].s)) : coreText(c["title"].s) }

private struct MessageCard: View {
    let c: J
    let go: (() -> Void)?
    @State private var all = false
    var body: some View {
        let text = c["text"].s
        let long = text.utf8.count > 1200 || text.split(separator: "\n", omittingEmptySubsequences: false).count > 14
        VStack(alignment: .leading, spacing: 8) {
            Button { go?() } label: {
                VStack(alignment: .leading, spacing: 4) {
                    HStack(spacing: 6) {
                        Text(L(c["label"].s)).foregroundStyle(Theme.dim)
                        if let how = c["how"].str { Text(L(how)).foregroundStyle(c["end"].s == "error" ? Theme.err : c["end"].s == "waiting" ? Theme.wait : c["end"].s == "done" ? Theme.rev : Theme.dim) }
                        Spacer(minLength: 4)
                        if go != nil { Image(systemName: "chevron.right").font(.system(size: 10, weight: .semibold)).foregroundStyle(Theme.faint) }
                    }
                    .font(.caption)
                    Text(cardFrom(c)).font(.footnote.weight(.semibold)).foregroundStyle(Theme.ink).lineLimit(2).multilineTextAlignment(.leading)
                    if !facts.isEmpty { Text(facts).font(.caption2).foregroundStyle(Theme.faint).lineLimit(2).multilineTextAlignment(.leading) }
                }
                .frame(maxWidth: .infinity, alignment: .leading).contentShape(Rectangle())
            }
            .buttonStyle(.plain).disabled(go == nil)
            .accessibilityIdentifier("card-head")
            if !text.isEmpty {
                StreamedText(text: long && !all ? start(text) : text, done: true).id(all)
                if long { Button(L(all ? "chat-card-less-text" : "chat-card-more-text")) { all.toggle() }.font(.caption) }
                if c["cut"].int > 0 { Text(L("chat-card-cut", ["size": count(c["cut"].int)])).font(.caption2).foregroundStyle(Theme.faint) }
            }
        }
        .padding(.horizontal, 14).padding(.vertical, 12)
        .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 14, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).stroke(Theme.line.opacity(0.6)))
    }
    private func start(_ s: String) -> String {
        let lines = s.split(separator: "\n", omittingEmptySubsequences: false).prefix(14).joined(separator: "\n")
        return lines.count > 900 ? String(lines.prefix(900)) + "…" : lines
    }
    private var facts: String {
        var f: [String] = []
        if c["secs"].int > 0 { f.append(duration(c["secs"].int)) }
        if c["tokens"].int > 0 { f.append(L("chat-card-spent", ["n": count(c["tokens"].int)])) }
        if let b = c["branch"].str, !b.isEmpty { f.append(L("chat-card-branch", ["name": b])) }
        if c["files"].int > 0 { f.append(L("chat-card-files", ["n": c["files"].int])) }
        if c["ahead"].int > 0 { f.append(L("chat-card-ahead", ["n": c["ahead"].int])) }
        if c["dirty"].int > 0 { f.append(L("chat-card-dirty", ["n": c["dirty"].int])) }
        return f.joined(separator: " · ")
    }
}

/// a long press' menu on a row that has one (none: the row as it is, no empty menu)
struct OwnMenu<M: View>: ViewModifier {
    let on: Bool
    @ViewBuilder let menu: () -> M
    func body(content: Content) -> some View { if on { content.contextMenu { menu() } } else { content } }
}

// MARK: - a request to call one

/// What a request asks, in a line: YCode's own tools in words ("Write to another conversation: X"), any other as it says it
func askTitle(_ ask: J) -> String {
    let own = ask["own"]
    guard !own.isNull else { return coreText(ask["title"].s) }
    let what = L(own["kind"].s, ["name": own["tool"].s])
    let about = own["about"].s.isEmpty ? (own["thread"].i64 > 0 ? L("chat-own-nth", ["n": own["thread"].int]) : "") : coreText(own["about"].s)
    return about.isEmpty ? what : L("chat-own-ask-about", ["what": what, "name": about])
}

/// Every argument the agent gave (client/ownask.h: none left out), a line each, the long ones last in a block of their own
struct OwnAskRows: View {
    let own: J
    let detail: String
    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                if own["cut"].bool {
                    Text(L("chat-own-ask-cut")).font(.caption).foregroundStyle(Theme.wait)
                    Text(detail).font(.system(size: 11.5, design: .monospaced)).foregroundStyle(Theme.ink)
                }
                ForEach(Array(own["rows"].arr.enumerated()), id: \.offset) { _, r in
                    let label = Text(r["label"].str.map { L($0) } ?? r["key"].s).font(r["label"].isNull ? .caption.monospaced() : .caption).foregroundStyle(Theme.dim)
                    if r["block"].bool {
                        VStack(alignment: .leading, spacing: 3) { label; Text(value(r)).font(.footnote).foregroundStyle(Theme.ink) }
                    } else {
                        HStack(alignment: .firstTextBaseline, spacing: 10) {
                            label.frame(width: 96, alignment: .leading)
                            Text(value(r)).font(.footnote).foregroundStyle(Theme.ink)
                        }
                    }
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled)
        }
        .frame(maxHeight: 220).fixedSize(horizontal: false, vertical: true)
        .padding(11).background(Theme.code, in: RoundedRectangle(cornerRadius: 10))
        .accessibilityIdentifier("ask-own")
    }
    private func value(_ r: J) -> String {
        guard let id = r["text"].str else { return coreText(r["value"].s) }
        guard let v = r["var"].str else { return L(id) }
        return L(id, [v: v == "n" ? Int(r["value"].s) ?? 0 : r["value"].s as Any])
    }
}
