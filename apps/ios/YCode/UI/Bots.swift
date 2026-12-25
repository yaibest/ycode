// What the bots wait for their owner with (the library's "bots" view; docs/design/bot/assistant.md BT8, BT13), at the top of the
// home page: a question answered by an option or in words, an automation it wants agreed to or not, one that stopped
// itself turned on again, a line for its memory taken or dropped. Requests of a bot's conversations are threads that wait,
// in the group under it.
import SwiftUI

struct BotsWaiting: View {
    @State private var all = false
    private static let shown = 3   // the newest of what matters most; the rest opened in place
    var body: some View {
        let r = Client.shared.doc("bots").root
        let cards = r["waiting"].arr
        if !cards.isEmpty {
            Section {
                HStack(spacing: 8) {
                    Circle().fill(Theme.wait).frame(width: 8, height: 8)
                    Text(L("mobile-bots-waiting")).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.ink)
                    Text("\(r["count"].int)").font(.subheadline.monospacedDigit()).foregroundStyle(Theme.dim)
                }
                .accessibilityIdentifier("bots-waiting")
                ForEach(Array(cards.prefix(all ? cards.count : Self.shown)), id: \.botKey) { c in BotCard(c: c) }
                if cards.count > Self.shown {
                    Button { withAnimation(.easeOut(duration: 0.16)) { all.toggle() } } label: {
                        Text(all ? L("mobile-bots-less") : L("bothome-more", ["n": cards.count - Self.shown])).font(.footnote).foregroundStyle(Theme.accent)
                    }
                }
            }
        }
    }
}

private extension J {
    var botKey: String { "\(self["bot"].i64)-\(self["kind"].s)-\(self["id"].i64)" }
}

private struct BotCard: View {
    let c: J
    @Environment(Nav.self) private var nav
    @State private var answer = ""
    @State private var whole = false
    @State private var sent = false   // answered: its buttons wait for the computer's word
    @FocusState private var writing: Bool

    var body: some View {
        let kind = c["kind"].s
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 6) {
                Text(c["name"].s).font(.caption.weight(.semibold)).foregroundStyle(Theme.dim).lineLimit(1)
                Text(ago(c["at"].int)).font(.caption).foregroundStyle(Theme.faint)
                Spacer(minLength: 4)
                if c["thread"].i64 > 0 {
                    Button(L("bothome-open")) { nav.open(.thread(c["thread"].i64)) }.font(.caption).foregroundStyle(Theme.accent)
                }
            }
            Text(title(kind)).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.ink).fixedSize(horizontal: false, vertical: true)
            if kind == "stopped" { Text(L(c["watch"].bool ? "bot-card-stopped-watch" : "bot-card-stopped")).font(.footnote).foregroundStyle(Theme.wait) }
            if kind == "memory", let from = c["from"].str, !from.isEmpty { Text(L("bothome-memory-from", ["from": from])).font(.footnote).foregroundStyle(Theme.dim) }
            if kind == "skill" {
                if let from = c["from"].str, !from.isEmpty { Text(L("botskill-from", ["from": coreText(from)])).font(.footnote).foregroundStyle(Theme.dim) }
            }
            if let w = botWhen(c["when"]) {
                Text(c["check"].s.isEmpty ? w : w + " · " + L(c["changed"].bool ? "bot-card-changed" : "bot-card-success")).font(.footnote).foregroundStyle(Theme.dim)
            }
            if !c["check"].s.isEmpty { Text(c["check"].s).font(Theme.mono).foregroundStyle(Theme.dim).lineLimit(whole ? nil : 3) }
            if let d = c["detail"].str, !d.isEmpty {
                Text(coreText(d)).font(.footnote).foregroundStyle(Theme.dim).lineLimit(whole ? nil : 4)
                    .onTapGesture { withAnimation(.easeOut(duration: 0.16)) { whole.toggle() } }
            }
            buttons(kind).disabled(sent || !linked()).opacity(sent || !linked() ? 0.5 : 1)
        }
        .padding(.vertical, 6)
        .buttonStyle(.borderless)   // (each its own in a list's row)
        .task(id: sent) {   // (refused, or the link gone meanwhile: open to be answered again)
            guard sent else { return }
            try? await Task.sleep(for: .seconds(4))
            sent = false
        }
    }

    private func title(_ kind: String) -> String {
        switch kind {
        case "new": L("bot-ask-new", ["name": c["title"].s])
        case "change": L("bot-ask-change", ["name": c["title"].s])
        case "delete": L("bot-ask-delete", ["name": c["title"].s])
        case "purpose": L("bot-ask-purpose")
        case "skill": L(c["changed"].bool ? "botskill-would-change" : "botskill-would-learn", ["name": c["title"].s])
        default: c["title"].s
        }
    }

    @ViewBuilder private func buttons(_ kind: String) -> some View {
        switch kind {
        case "question":
            let options = c["options"].arr
            if !options.isEmpty {
                VStack(spacing: 8) {
                    ForEach(Array(options.enumerated()), id: \.offset) { i, o in
                        Button { send(["op": "bot_answer", "id": c["id"].i64, "how": "reply", "option": i]) } label: {
                            Text(o.s).font(.callout).frame(maxWidth: .infinity).padding(.vertical, 9).padding(.horizontal, 12)
                                .background(i == 0 ? Theme.ink : Theme.fill, in: RoundedRectangle(cornerRadius: 12))
                                .foregroundStyle(i == 0 ? Theme.bg : Theme.ink)
                        }
                        .accessibilityIdentifier("bot-option-\(i)")
                    }
                }
            }
            HStack(alignment: .bottom, spacing: 8) {
                TextField(L(options.isEmpty ? "bot-ask-write" : "bot-ask-or-write"), text: $answer, axis: .vertical).lineLimit(1...4).font(.callout)
                    .focused($writing)
                    .padding(.horizontal, 12).padding(.vertical, 9)
                    .background(Theme.fill, in: RoundedRectangle(cornerRadius: 12))
                    .accessibilityIdentifier("bot-answer")
                if !answer.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                    pill("bot-ask-send", true) { writing = false; send(["op": "bot_answer", "id": c["id"].i64, "how": "reply", "text": String(answer.prefix(4096))]) }
                }
            }
            Button(L("bot-ask-dismiss")) { send(["op": "bot_answer", "id": c["id"].i64, "how": "dismiss"]) }.font(.footnote).foregroundStyle(Theme.dim)
        case "stopped":
            pill("bot-card-resume", true) { send(["op": "automation_on", "id": c["id"].i64]) }
        case "skill":   // read whole, and agreed to, at the computer
            Text(L("botskill-phone")).font(.footnote).foregroundStyle(Theme.dim)
            pill("botskill-refuse", false) { send(["op": "bot_skill_refuse", "bot": c["bot"].i64, "name": c["title"].s, "at": c["at"].i64]) }
        case "memory":
            HStack(spacing: 10) {
                pill("botmem-take", true) { send(["op": "bot_memory", "bot": c["bot"].i64, "id": c["id"].i64, "take": true]) }
                pill("botmem-drop", false) { send(["op": "bot_memory", "bot": c["bot"].i64, "id": c["id"].i64, "take": false]) }
            }
        default:
            HStack(spacing: 10) {
                pill("bot-ask-agree", true) { send(["op": "bot_answer", "id": c["id"].i64, "how": "accept"]) }
                pill("bot-ask-refuse", false) { send(["op": "bot_answer", "id": c["id"].i64, "how": "refuse"]) }
            }
        }
    }

    private func pill(_ text: String, _ main: Bool, _ act: @escaping () -> Void) -> some View {
        Button(action: act) {
            Text(L(text)).font(.footnote.weight(.semibold)).padding(.horizontal, 16).padding(.vertical, 8)
                .background(main ? Theme.ink : Theme.fill, in: Capsule()).foregroundStyle(main ? Theme.bg : Theme.ink)
        }
        .accessibilityIdentifier(text)
    }

    private func send(_ op: [String: Any]) {
        Client.shared.cmd(op)
        withAnimation(.easeOut(duration: 0.16)) { sent = true }
    }
}

/// An automation's time in words, from the library's "when" (src/proto/cronsay.h; the window's ui_bot_when_words); nil: none
func botWhen(_ w: J) -> String? {
    if w.isNull { return nil }
    if w["watch"].bool { return L("bot-when-watch") }
    if w["hook"].bool { return L("bot-when-hook") }
    if w["at"].i64 > 0 {
        let d = Date(timeIntervalSince1970: TimeInterval(w["at"].i64))
        return L("bot-when-once", ["when": d.formatted(date: .abbreviated, time: .shortened)])
    }
    if let cron = w["cron"].str { return cron }
    let days = ["bot-sun", "bot-mon", "bot-tue", "bot-wed", "bot-thu", "bot-fri", "bot-sat", "bot-day-work"]
    let n = w["day"].int, day = n >= 0 && n < days.count ? L(days[n]) : L("bot-day-every")
    let every = w["every"].int
    if every == 0 { return day + String(format: " %02d:%02d", w["h"].int, w["m"].int) }
    let each = every == 1 ? L("bot-when-minute") : every == 60 ? L("bot-every-hour") : L("bot-when-minutes", ["n": every])
    if !w["h"].isNull { return L("bot-when-window", ["days": day, "hours": "\(w["h"].int)–\(w["h2"].int)", "each": each]) }
    return n < 0 ? each : day + " · " + each
}
