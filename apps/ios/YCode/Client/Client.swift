// The app's side of include/ycode_client.h (plan 17; docs/mobile.md "iOS"). Everything about the host, the protocol and
// what the core says is the C library's; this only keeps the documents of the views the screens show, one observable
// box per key, so a streamed token redraws the one item it is in and nothing else.
import Foundation
import UIKit
import Observation
import RemoteScreen
import YcodeClient

/// One view's document (client/views.h): its JSON as it last came, and its version.
@Observable final class Doc {
    var root = J(nil)
    var ver: UInt64 = 0
    var present: Bool { ver > 0 }
}

@MainActor final class Client {
    static let shared = Client()

    private var c: OpaquePointer?
    private(set) var dir = URL(fileURLWithPath: NSTemporaryDirectory())   // the library's folder; env/<id>/ in it goes with that computer
    private var docs: [String: Doc] = [:]
    private var refs: [String: Int] = [:]
    private var draining = false
    private var envDrop = false
    private var pendingSettings: [String: Any] = [:]

    /// Opens the library: its data in Application Support (kept from iCloud backups), connected to the computer last used.
    func start() {
        guard c == nil else { return }
        let fm = FileManager.default
        var dir = (try? fm.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true))
            ?? URL(fileURLWithPath: NSTemporaryDirectory())
        dir.appendPathComponent("ycode", isDirectory: true)
        try? fm.createDirectory(at: dir, withIntermediateDirectories: true,
                                attributes: [.protectionKey: FileProtectionType.completeUntilFirstUserAuthentication])
        self.dir = dir
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        try? dir.setResourceValues(values)
        #if DEBUG
        if ProcessInfo.processInfo.environment["YCODE_VCACHE_WIPE"] != nil {   // (a cold open measured: the display cache emptied)
            try? fm.removeItem(at: dir.appendingPathComponent("viewcache", isDirectory: true))
        }
        #endif
        let build = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? ""
        let name = UIDevice.current.name   // (what the computer lists it as; the network's hostname was a DNS name on cellular)
        let wake: ycc_wake_fn = { _ in DispatchQueue.main.async { Client.shared.drain() } }
        dir.path.withCString { d in
            name.withCString { n in
                build.withCString { b in
                    var o = ycc_options(data_dir: d, name: n, build: b, wake: wake, user: nil,
                                        secret_put: Keychain.cPut, secret_get: Keychain.cGet)   // (direct keys in the Keychain)
                    c = ycc_open(&o)
                }
            }
        }
        // (a test host given at launch, debug builds only: YCODE_DIRECT=host:port:key; YCODE_ENV_DROP=1 takes the direct ones
        // a test added out again and goes back to the first other one)
        #if DEBUG
        envDrop = ProcessInfo.processInfo.environment["YCODE_ENV_DROP"] != nil
        if envDrop { use("envs") }
        // (tests: YCODE_SETTINGS={"key": value, ...} set on the computer once its settings came: the translation's agent
        // a mock, never a real CLI's account)
        if let s = ProcessInfo.processInfo.environment["YCODE_SETTINGS"], let d = s.data(using: .utf8),
           let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] { pendingSettings = o; use("settings") }
        if let direct = ProcessInfo.processInfo.environment["YCODE_DIRECT"] {
            let p = direct.split(separator: ":").map(String.init)
            if p.count == 3, let port = Int(p[1]) { cmd(["op": "env_add_direct", "host": p[0], "port": port, "key": p[2]]) }
            if direct.hasPrefix("ycode://pair/") { openLink(direct) }     // (through a platform)
        }
        #endif
    }

    /// The box of a key; it fills once the screen showing it uses it (`.uses(key)`).
    func doc(_ key: String) -> Doc {
        if let d = docs[key] { return d }
        let d = Doc()
        docs[key] = d
        return d
    }

    // ---- (debug builds, YCODE_PERF set: what the views cost, a line a second) ----
    #if DEBUG
    struct Perf { var uses = 0, drops = 0, loads = 0, bytes = 0; var ms = 0.0; var since = Date() }
    var perf = Perf()
    /// a thread opened: when (its page), when its first page's entries and first item's content came; skeletons drawn
    var openAt = Date(), entriesMs = -1.0, itemMs = -1.0, liveMs = -1.0, skeletons = 0
    func perfOpened() { openAt = Date(); entriesMs = -1; itemMs = -1; liveMs = -1; skeletons = 0 }
    func perfLive() { if liveMs < 0 { liveMs = Date().timeIntervalSince(openAt) * 1000 } }
    func perfMark(entries: Bool) {
        let ms = Date().timeIntervalSince(openAt) * 1000
        if entries { if entriesMs < 0 { entriesMs = ms } } else if itemMs < 0 { itemMs = ms }
    }
    private var perfOn = ProcessInfo.processInfo.environment["YCODE_PERF"] != nil
    private var perfTimer: Timer?
    private func perfTick() {
        guard perfOn, perfTimer == nil else { return }
        perfTimer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { _ in
            MainActor.assumeIsolated {
                let p = Client.shared.perf
                print(String(format: "ycc perf t=%.1fs uses=%d drops=%d held=%d loads=%d bytes=%d load_ms=%.1f",
                             Date().timeIntervalSince(p.since), p.uses, p.drops, Client.shared.refs.count, p.loads, p.bytes, p.ms))
                Client.shared.perf.uses = 0; Client.shared.perf.drops = 0; Client.shared.perf.loads = 0; Client.shared.perf.bytes = 0; Client.shared.perf.ms = 0
            }
        }
    }
    #endif

    func use(_ key: String) {
        #if DEBUG
        perf.uses += 1
        perfTick()
        #endif
        #if DEBUG
        if ProcessInfo.processInfo.environment["YCODE_DUMP"] != nil { print("ycc use \(key)") }
        #endif
        refs[key, default: 0] += 1
        if refs[key] == 1, let c { _ = ycc_use(c, key) }
        load(key)
    }

    func drop(_ key: String) {
        #if DEBUG
        perf.drops += 1
        #endif
        guard let n = refs[key] else { return }
        if n <= 1 { refs[key] = nil; if let c { ycc_drop(c, key) } } else { refs[key] = n - 1 }
    }

    /// A command (client/cmds.h), e.g. ["op": "prompt", "thread": 12, "text": "…"].
    func cmd(_ op: [String: Any]) {
        guard let c, let data = try? JSONSerialization.data(withJSONObject: op) else { return }
        data.withUnsafeBytes { raw in _ = ycc_cmd(c, raw.baseAddress?.assumingMemoryBound(to: CChar.self), data.count) }
    }

    /// A "ycode://pair/..." or "ycode://platform/..." link (scanned, pasted, opened). A pairing link on a platform this
    /// phone lacks names where its config is (?a=<host>, the computer adds it): fetched first and handed along; the
    /// library takes it only when its id is the link's, so a wrong address cannot pass another platform off.
    func openLink(_ link: String) {
        if link.hasPrefix("ycode://platform/") { cmd(["op": "platform_add", "config": link]); return }
        let parts = link.dropFirst("ycode://pair/".count).split(separator: "/")
        let known = doc("envs").root["platforms"].arr.contains { $0["id"].s == (parts.first.map(String.init) ?? "") }
        guard link.hasPrefix("ycode://pair/"), !known,
              let addr = URLComponents(string: link)?.queryItems?.first(where: { $0.name == "a" })?.value,
              !addr.isEmpty, addr.count < 256, addr.allSatisfy({ $0.isLetter || $0.isNumber || ".-:".contains($0) }),
              let url = URL(string: "https://\(addr)/.well-known/ycode-platform.json") else {
            cmd(["op": "pair", "link": link]); return
        }
        var req = URLRequest(url: url, timeoutInterval: 20)
        req.cachePolicy = .reloadIgnoringLocalCacheData
        URLSession.shared.dataTask(with: req) { data, resp, _ in
            // (at most 256 KB taken; anything else: paired without it, the library then says to import the platform)
            let ok = (resp as? HTTPURLResponse)?.statusCode == 200 && (data?.count ?? 0) < 256 << 10
            let config = ok ? data.flatMap { String(data: $0, encoding: .utf8) } : nil
            DispatchQueue.main.async {
                var op: [String: Any] = ["op": "pair", "link": link]
                if let config { op["config"] = config }
                Client.shared.cmd(op)
            }
        }.resume()
    }

    func attach(thread: Int64, project: Int64, seq: Int32, kind: Int32, name: String?, data: Data) -> Bool {
        guard let c else { return false }
        return data.withUnsafeBytes { raw in ycc_attach(c, thread, project, seq, kind, name, raw.baseAddress, data.count) }
    }

    // ---- a code block's colors (src/syntax, the window's): kept for the last ones asked ----
    private var colored: [String: J] = [:]
    private var coloredOrder: [String] = []
    func highlight(lang: String?, code: String) -> J {
        let key = (lang ?? "") + "\u{0}" + code
        if let j = colored[key] { return j }
        var len = 0
        let p: UnsafeMutablePointer<CChar>? = code.withCString { c in ycc_highlight(lang, c, strlen(c), &len) }
        guard let p else { return J(nil) }
        let j = J(try? JSONSerialization.jsonObject(with: Data(bytes: p, count: len)))
        ycc_free(p)
        colored[key] = j
        coloredOrder.append(key)
        if coloredOrder.count > 64 { colored[coloredOrder.removeFirst()] = nil }   // (the oldest go: at most 64 kept)
        return j
    }

    /// a view's bytes beside its document (image:'s pixels), copied
    func bytes(_ key: String) -> Data? {
        guard let c else { return nil }
        var n = 0
        guard let p = ycc_bytes(c, key, &n) else { return nil }
        defer { ycc_free(p) }
        return Data(bytes: p, count: n)
    }

    /// the same colors made off the main thread (ycc_highlight touches no state of the library): the editor's
    nonisolated static func highlightOff(lang: String?, code: String) -> J {
        var len = 0
        let p: UnsafeMutablePointer<CChar>? = code.withCString { c in ycc_highlight(lang, c, strlen(c), &len) }
        guard let p else { return J(nil) }
        defer { ycc_free(p) }
        return J(try? JSONSerialization.jsonObject(with: Data(bytes: p, count: len)))
    }

    /// The grant the "desk" view says is ready (client/desk.h), once: a secret, handed to the engine and not kept.
    func deskTake(_ seq: Int) -> RemoteGrant? {
        guard let c else { return nil }
        var n = 0
        guard let p = ycc_desk_take(c, Int32(seq), &n) else { return nil }
        defer { ycc_free(p) }
        let j = J(try? JSONSerialization.jsonObject(with: Data(bytes: p, count: n)))
        guard let give = j["give"].str else { return nil }
        return RemoteGrant(give: Data(give.utf8), platform: j["platform"].str.map { Data($0.utf8) }, host: j["host"].str)
    }

    // ---- terminals (client/term.h): the bytes are read, not kept here ----
    /// at: the root a new shell starts in instead of root (a project group's member), 0 root itself
    func termOpen(root: Int64, idx: Int32, at: Int64, cols: Int32, rows: Int32) -> Bool { c.map { ycc_term_open_at($0, root, idx, at, cols, rows) } ?? false }
    func termInput(root: Int64, idx: Int32, _ bytes: [UInt8]) {
        guard let c, !bytes.isEmpty else { return }
        bytes.withUnsafeBufferPointer { p in p.baseAddress!.withMemoryRebound(to: CChar.self, capacity: p.count) { _ = ycc_term_input(c, root, idx, $0, p.count) } }
    }
    func termResize(root: Int64, idx: Int32, cols: Int32, rows: Int32) { if let c { _ = ycc_term_resize(c, root, idx, cols, rows) } }
    func termClose(root: Int64, idx: Int32) { if let c { _ = ycc_term_close(c, root, idx) } }
    /// What has come since the last read (at most 64 KB a call); ended: the shell has.
    func termRead(root: Int64, idx: Int32) -> (bytes: [UInt8], ended: Bool, status: Int32) {
        guard let c else { return ([], true, -1) }
        var buf = [UInt8](repeating: 0, count: 64 << 10)
        var exited = false
        var status: Int32 = 0
        let n = buf.withUnsafeMutableBufferPointer { p in
            p.baseAddress!.withMemoryRebound(to: CChar.self, capacity: p.count) { ycc_term_read(c, root, idx, $0, p.count, &exited, &status) }
        }
        return (Array(buf[0..<n]), exited, status)
    }

    /// The library woke us: every changed key's document fetched, on the main thread -- at most every 80 ms (a streamed
    /// answer's 30 batches a second redraw ~12 times; what changed between comes in the next one, nothing is lost: the
    /// library keeps marking the keys changed until they are fetched).
    private var lastDrain = Date.distantPast
    private var drainDue = false
    func drain() {
        guard let c, !draining else { return }
        let since = Date().timeIntervalSince(lastDrain)
        if since < 0.08 {
            if !drainDue {
                drainDue = true
                DispatchQueue.main.asyncAfter(deadline: .now() + (0.08 - since)) { self.drainDue = false; self.drain() }
            }
            return
        }
        lastDrain = Date()
        draining = true
        defer { draining = false }
        var key = [CChar](repeating: 0, count: Int(YCC_KEY_MAX))
        while ycc_next_change(c, &key, key.count) {
            load(String(cString: key))
        }
    }

    private func load(_ key: String) {
        guard let c, refs[key] != nil else { return }
        #if DEBUG
        let t0 = Date()
        defer { perf.ms += Date().timeIntervalSince(t0) * 1000; perf.loads += 1 }
        #endif
        var len = 0
        var ver: UInt64 = 0
        guard let p = ycc_view(c, key, &len, &ver) else { return }
        let data = Data(bytes: p, count: len)
        #if DEBUG
        perf.bytes += len
        #endif
        ycc_free(p)
        let d = doc(key)
        if ver == d.ver { return }
        #if DEBUG
        if ProcessInfo.processInfo.environment["YCODE_DUMP"] != nil { print("ycc view \(key) v\(ver): \(String(decoding: data.prefix(600), as: UTF8.self))") }
        #endif
        d.root = J((try? JSONSerialization.jsonObject(with: data)) ?? nil)
        d.ver = ver
        #if DEBUG
        if !pendingSettings.isEmpty && key == "settings" && !d.root["cached"].bool && !d.root["settings"].isNull {
            for (k, v) in pendingSettings { cmd(["op": "setting_set", "key": k, "value": v]) }
            pendingSettings = [:]
        }
        if envDrop && key == "envs" && !d.root["envs"].arr.isEmpty {   // (YCODE_ENV_DROP: once the catalog has come)
            envDrop = false
            for e in d.root["envs"].arr where e["kind"].s == "direct" { cmd(["op": "env_remove", "id": e["id"].s]) }
            if let keep = d.root["envs"].arr.first(where: { $0["kind"].s != "direct" }) { cmd(["op": "env_connect", "id": keep["id"].s]) }
        }
        #endif
    }
}

/// A JSON value read loosely: a missing key or a wrong type is nil / 0 / empty, never a crash.
struct J {
    let v: Any?
    init(_ v: Any?) { self.v = v }
    subscript(_ k: String) -> J { J((v as? [String: Any])?[k]) }
    subscript(_ i: Int) -> J { let a = v as? [Any]; return J(a.flatMap { i >= 0 && i < $0.count ? $0[i] : nil }) }
    var str: String? { v as? String }
    var s: String { (v as? String) ?? "" }
    var int: Int { (v as? NSNumber)?.intValue ?? 0 }
    var i64: Int64 { (v as? NSNumber)?.int64Value ?? 0 }
    var bool: Bool { (v as? NSNumber)?.boolValue ?? false }
    var num: Double { (v as? NSNumber)?.doubleValue ?? 0 }
    var arr: [J] { ((v as? [Any]) ?? []).map(J.init) }
    var isNull: Bool { v == nil || v is NSNull }
    var dict: [String: Any]? { v as? [String: Any] }
}

import SwiftUI

/// The keys' documents stay current while the screen is shown; keys that change (a thread's agent known later) are
/// let go of and the new ones used.
struct Uses: ViewModifier {
    let keys: [String]
    @State private var held: [String] = []
    @State private var shown = false   // (between appearing and going: keys that change are used then, none at first too)
    func body(content: Content) -> some View {
        content
            .onAppear { shown = true; held = keys; keys.forEach { Client.shared.use($0) } }
            .onDisappear { shown = false; held.forEach { Client.shared.drop($0) }; held = [] }
            .onChange(of: keys) { _, now in
                guard shown else { return }
                now.filter { !held.contains($0) }.forEach { Client.shared.use($0) }
                held.filter { !now.contains($0) }.forEach { Client.shared.drop($0) }
                held = now
            }
    }
}

extension View {
    func uses(_ keys: String...) -> some View { modifier(Uses(keys: keys)) }
    func uses(_ keys: [String]) -> some View { modifier(Uses(keys: keys)) }
}
