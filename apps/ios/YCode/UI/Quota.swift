// The plans' usage, read only (docs/usage.md "额度"; the window's Settings > Agent > Usage, its quota part): each account
// the computer knows -- the CLIs' own logins first, then the providers' keys -- its plan's windows (how much is used, when
// it resets), its balance, when it ends, or why it cannot say. The core asks (RK_QUOTA: a CLI reports its own, a provider
// is asked with its key, only at its own address); the phone shows the answers (quota:<profile>) and can ask again.
import SwiftUI

struct QuotaView: View {
    var body: some View {
        let agents = Client.shared.doc("agents").root["agents"].arr.filter { !$0["disabled"].bool }
        // the CLIs' own accounts first, then the providers (a CLI not installed has nothing to say)
        let shown = agents.filter { $0["url"].isNull && $0["available"].bool } + agents.filter { !$0["url"].isNull }
        let keys = shown.map { "quota:" + $0["id"].s }
        let answers = shown.map { ($0, Client.shared.doc("quota:" + $0["id"].s)) }
        let told = answers.filter { a in let q = a.1.root["quota"]; return !q.isNull && q["source"].s != "none" && !q["waiting"].bool }
        let waiting = answers.filter { $0.1.root["quota"]["waiting"].bool }
        let known = answers.allSatisfy { $0.1.present }
        List {
            Section { Text(L("usage-quota-about")).font(.footnote).foregroundStyle(Theme.dim) }
            ForEach(told, id: \.0["id"].s) { a, d in QuotaSection(agent: a, q: d.root["quota"]) }
            if !waiting.isEmpty {
                Section {
                    ForEach(waiting, id: \.0["id"].s) { a, _ in
                        HStack { Text(a["name"].s); Spacer(); Text(L("usage-waiting")).font(.footnote).foregroundStyle(Theme.dim) }
                    }
                } header: { Text(L("usage-group-waiting")) } footer: { Text(L("usage-waiting-note")) }
            }
            if told.isEmpty && waiting.isEmpty {
                Section {
                    if known || shown.isEmpty { Text(L("usage-no-agents")).font(.footnote).foregroundStyle(Theme.dim) }
                    else { ForEach(0..<3, id: \.self) { _ in SkeletonLines(height: 18) } }
                }
            }
        }
        .listStyle(.insetGrouped)
        .refreshable { Client.shared.cmd(["op": "quota_refresh"]) }
        .navigationTitle(L("mobile-quota"))
        .navigationBarTitleDisplayMode(.inline)
        .toolbar(.hidden, for: .tabBar)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button { Client.shared.cmd(["op": "quota_refresh"]) } label: { Image(systemName: "arrow.clockwise") }
                    .accessibilityLabel(L("usage-quota-refresh"))
                    .disabled(!linked())
            }
        }
        .modifier(Uses(keys: ["agents"] + keys))
    }
}

/// One account: "Claude Code · Max", its windows with a bar, its balance, when it ends, why it has nothing.
private struct QuotaSection: View {
    let agent: J
    let q: J
    var body: some View {
        let plan = q["plan"].str
        Section {
            ForEach(Array(q["windows"].arr.prefix(8).enumerated()), id: \.offset) { _, w in WindowRow(w: w) }
            ForEach(Array(q["balance"].arr.enumerated()), id: \.offset) { _, b in
                HStack {
                    Text(balanceName(b["kind"].s))
                    Spacer()
                    Text(money(b["amount"].num, b["currency"].s)).font(.callout.monospacedDigit())
                }
            }
            if q["expires"].int > 0 {
                HStack {
                    Text(L("usage-expires"))
                    Spacer()
                    Text(Date(timeIntervalSince1970: TimeInterval(q["expires"].int)).formatted(date: .numeric, time: .omitted))
                        .font(.footnote).foregroundStyle(Theme.dim)
                }
            }
            if q["windows"].arr.isEmpty && q["balance"].arr.isEmpty && q["error"].isNull {
                if q["asking"].bool { SkeletonLines(height: 18) } else { Text(L("usage-quota-empty")).font(.footnote).foregroundStyle(Theme.dim) }
            }
            if !q["error"].isNull { Text(errorLine(q["error"], at: q["at"].int)).font(.footnote).foregroundStyle(Theme.wait) }
        } header: {
            HStack(spacing: 6) {
                AgentMark(agent: agent["id"].s, size: 16)
                Text(agent["name"].s + (plan.map { " · " + $0 } ?? ""))
            }
        } footer: {
            if q["source"].s == "session" && !q["windows"].arr.isEmpty { Text(L("usage-about")) }
        }
    }

    private func balanceName(_ k: String) -> String {
        switch k {
        case "voucher": return L("usage-balance-voucher")
        case "wallet": return L("usage-balance-wallet")
        case "quota": return L("usage-balance-quota")
        default: return L("usage-balance")
        }
    }

    private func errorLine(_ e: J, at: Int) -> String {
        let text = e["text"].s
        switch e["kind"].s {
        case "auth": return L("usage-quota-auth", ["text": text])
        case "unsupported": return L("usage-quota-unsupported")
        case "need_cred": return L("usage-quota-need-cred", ["text": text])
        case "shape": return L("usage-quota-shape", ["text": text])
        default:
            if at > 0 {
                let when = Date(timeIntervalSince1970: TimeInterval(at)).formatted(.dateTime.month(.twoDigits).day(.twoDigits).hour().minute())
                return L("usage-quota-stale", ["at": when, "text": text])
            }
            return L("usage-quota-failed", ["text": text])
        }
    }
}

/// a plan's window: its name, when it resets, a bar and how much is used (the window's window_row)
private struct WindowRow: View {
    let w: J
    var body: some View {
        let pct = (w["used_pct"].v as? NSNumber)?.doubleValue ?? -1
        let used = (w["used"].v as? NSNumber)?.doubleValue ?? -1
        let limit = (w["limit"].v as? NSNumber)?.doubleValue ?? -1
        let unit = w["unit"].s
        VStack(alignment: .leading, spacing: 6) {
            HStack(alignment: .firstTextBaseline) {
                Text(windowName(w["name"].s))
                Spacer()
                Text(right(pct, used, limit, unit)).font(.callout.monospacedDigit())
                    .foregroundStyle(pct >= 80 ? Theme.wait : Theme.ink)
            }
            if pct >= 0 {
                ProgressView(value: min(1, pct / 100)).tint(pct >= 95 ? Theme.err : pct >= 80 ? Theme.wait : Theme.accent)
            }
            if let r = resets(w["resets"].int) { Text(r).font(.caption).foregroundStyle(Theme.dim) }
        }
        .padding(.vertical, 2)
        .accessibilityElement(children: .combine)
    }

    private func right(_ pct: Double, _ used: Double, _ limit: Double, _ unit: String) -> String {
        if used >= 0 && limit > 0 && !unit.isEmpty && unit != "percent" { return amount(used, unit) + " / " + amount(limit, unit) }
        if pct >= 0 { return String(format: "%.0f%%", pct) }
        return used >= 0 ? amount(used, unit) : ""
    }

    /// "Resets in 2 h 13 min (14:30)"; past or unknown: none
    private func resets(_ at: Int) -> String? {
        let left = at - Int(Date().timeIntervalSince1970)
        guard at > 0, left > 0 else { return nil }
        let date = Date(timeIntervalSince1970: TimeInterval(at))
        let clock = left < 86400 ? date.formatted(date: .omitted, time: .shortened) : date.formatted(.dateTime.month(.twoDigits).day(.twoDigits).hour().minute())
        if left >= 86400 { return L("usage-resets-days", ["d": left / 86400, "h": left % 86400 / 3600, "at": clock]) }
        if left >= 3600 { return L("usage-resets-hours", ["h": left / 3600, "m": left % 3600 / 60, "at": clock]) }
        return L("usage-resets-minutes", ["m": max(1, left / 60), "at": clock])
    }
}

/// a window's name as the window words it (ui_quota_window_name): "5h", "week" ..., "week opus" scoped
func windowName(_ name: String) -> String {
    let parts = name.split(separator: " ", maxSplits: 1).map(String.init)
    if parts.count == 2, ["5h", "week", "day", "month"].contains(parts[0]) { return windowName(parts[0]) + " · " + parts[1] }
    switch name {
    case "5h": return L("usage-window-5h")
    case "week": return L("usage-window-week")
    case "day": return L("usage-window-day")
    case "month": return L("usage-window-month")
    case "mcp": return L("usage-window-mcp")
    case "quota", "limit", "used", "plan": return L("usage-window-quota")
    default: return L("usage-window-other", ["name": name])
    }
}

/// an amount in its unit: money with its sign, tokens as K / M / B, else the number and the unit
private func amount(_ v: Double, _ unit: String) -> String {
    switch unit.lowercased() {
    case "usd", "$": return String(format: "$%.2f", v)
    case "cny", "rmb", "¥": return String(format: "¥%.2f", v)
    case "tokens", "token": return count(Int(v))
    default: return (v == v.rounded() ? String(Int(v)) : String(format: "%.2f", v)) + (unit.isEmpty ? "" : " " + unit)
    }
}

private func money(_ v: Double, _ currency: String) -> String { amount(v, currency.isEmpty ? "usd" : currency) }
