// What can be done to the computer looked at: in the lower half of a phone held upright (the picture stays in sight above
// it), at the right of a wide screen. After YRemote's phone app (apps/ios/YRemote/Panel.swift, ours, Apache-2.0).
import RemoteScreen
import SwiftUI
import YRemoteEngine

/// What the panel and the bar ask of the page.
@MainActor struct DeskDeeds {
    let name: String
    let tall: Bool
    var turns: Bool                       // a phone: it has two ways to be held
    var figures: Binding<Bool>
    let turn: () -> Void, files: () -> Void, end: () -> Void, close: () -> Void
}

struct DeskPanel: View {
    @ObservedObject var session: RemoteSession
    @ObservedObject var habits = DeskHabits.shared
    let deeds: DeskDeeds
    @State private var sent = false
    /// The engine does not take a Mac's sound yet (libyremote os/audio_mac.m): said, no button that does nothing.
    private var quiet: Bool { Int(session.hostOS) == YR_OS_MAC }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 10) {
                Text(deeds.name).font(.subheadline.weight(.semibold)).lineLimit(1)
                Spacer(minLength: 0)
                Button(D("disconnect"), systemImage: "xmark.circle.fill", role: .destructive, action: deeds.end)
                    .font(.subheadline.weight(.medium)).buttonStyle(.borderedProminent).buttonBorderShape(.capsule).controlSize(.small).tint(.red)
            }
            .padding(.horizontal, 14).padding(.vertical, 10)
            ScrollView {
                VStack(spacing: 12) {
                    tiles
                    if session.acts { if !deeds.tall || !habits.direct { touch }; keys }
                    picture
                }
                .padding(.horizontal, 12).padding(.bottom, 14)
            }
            .scrollBounceBehavior(.basedOnSize)
        }
        .foregroundStyle(.white)
        .background(Color(white: 0.11), in: .rect(cornerRadius: 18))
        .environment(\.colorScheme, .dark)
        .accessibilityElement(children: .contain).accessibilityIdentifier("desk-panel")
    }

    // MARK: the tiles

    private var tiles: some View {
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 72), spacing: 8)], spacing: 8) {
            if session.acts, !deeds.tall {
                tile(D("keyboard"), "keyboard", on: session.keyboard) { session.keyboard.toggle(); deeds.close() }
                tile(D("all-windows"), "rectangle.3.group") { session.windows(); deeds.close() }
                tile(D("show-desktop"), "menubar.dock.rectangle") { session.desktop(); deeds.close() }
            }
            if deeds.turns { tile(D("rotate"), "rectangle.landscape.rotate", act: deeds.turn) }
            tile(session.zoomed ? D("whole") : D("larger"), session.zoomed ? "arrow.down.right.and.arrow.up.left" : "arrow.up.left.and.arrow.down.right") { session.zoom(session.zoomed ? 1 : 2) }
            if !quiet { tile(D("sound"), session.muted ? "speaker.slash" : "speaker.wave.2", on: !session.muted) { session.muted.toggle() } }
            if session.canControl { tile(D("look-only"), "eye", on: session.lookOnly) { session.keyboard = false; session.lookOnly.toggle() } }
            if session.acts {
                tile(D("send-clip"), sent ? "checkmark" : "doc.on.clipboard") {
                    session.paste()
                    sent = true
                    Task { try? await Task.sleep(for: .seconds(1.2)); sent = false }
                }
                if session.sas { tile(D("sas"), "command.square") { session.sendSAS() } }
            }
            tile(D("files"), "folder") { deeds.files() }
            tile(D("figures"), "chart.xyaxis.line", on: deeds.figures.wrappedValue) { deeds.figures.wrappedValue.toggle() }
        }
    }
    private func tile(_ t: String, _ icon: String, on: Bool = false, act: @escaping () -> Void) -> some View {
        Button(action: act) {
            VStack(spacing: 4) {
                Image(systemName: icon).font(.system(size: 18)).frame(height: 24)
                Text(t).font(.system(size: 11)).multilineTextAlignment(.center).lineLimit(2).minimumScaleFactor(0.8)
            }
            .padding(.horizontal, 4).frame(maxWidth: .infinity, minHeight: 64)
            .foregroundStyle(.white).background(on ? Color.accentColor : Color(white: 0.2), in: .rect(cornerRadius: 12)).contentShape(.rect)
        }
        .buttonStyle(.plain).accessibilityAddTraits(on ? .isSelected : [])
    }

    // MARK: the rows

    private func group(@ViewBuilder _ of: () -> some View) -> some View {
        VStack(spacing: 10) { of() }.font(.subheadline).padding(12).background(Color(white: 0.16), in: .rect(cornerRadius: 12))
    }
    private func row(_ t: String, @ViewBuilder _ of: () -> some View) -> some View {
        HStack(spacing: 12) { Text(t); Spacer(minLength: 0); of() }.frame(minHeight: 30)
    }

    private var touch: some View {
        group {
            if !deeds.tall {      // (upright the bar has it: the pad there or put away)
                Picker(D("touch"), selection: $habits.direct) {
                    Text(D("touch-pad")).tag(false)
                    Text(D("touch-direct")).tag(true)
                }
                .pickerStyle(.segmented)
            }
            if !habits.direct {
                row(D("speed")) {
                    Image(systemName: "tortoise").foregroundStyle(.secondary)
                    Slider(value: $habits.speed, in: Double(YR_TOUCH_SPEED_MIN)...Double(YR_TOUCH_SPEED_MAX)).frame(maxWidth: 170).accessibilityLabel(D("speed"))
                    Image(systemName: "hare").foregroundStyle(.secondary)
                }
                Toggle(D("mouse-keys"), isOn: deeds.tall ? $habits.keysTall : $habits.keysWide)
            }
        }
    }

    private var keys: some View {
        group {
            row(D("key-map")) {
                Picker(D("key-map"), selection: $habits.keymap) {
                    Text(D("km-auto")).tag(Int(YR_KM_AUTO))
                    Text(D("km-ctrl-cmd")).tag(Int(YR_KM_CTRL_CMD))
                    Text(D("km-alt-cmd")).tag(Int(YR_KM_ALT_CMD))
                    Text(D("km-physical")).tag(Int(YR_KM_PHYSICAL))
                }
                .labelsHidden().pickerStyle(.menu)
            }
            Toggle(isOn: $habits.typing) {
                Text(D("typing"))
                Text(D("typing-d")).font(.caption).foregroundStyle(.secondary)
            }
        }
    }

    private var picture: some View {
        group {
            Picker(D("quality"), selection: $session.quality) {
                Text(D("q-smooth")).tag(Int32(YR_Q_SMOOTH))
                Text(D("q-sharp")).tag(Int32(YR_Q_SHARP))
                Text(D("q-original")).tag(Int32(YR_Q_ORIGINAL))
            }
            .pickerStyle(.segmented)
            if session.displays > 1 {
                row(D("display")) {
                    Picker(D("display"), selection: .init(get: { session.display }, set: { session.show(display: $0) })) {
                        ForEach(0..<session.displays, id: \.self) { Text(L("mobile-desk-display-n", ["n": "\($0 + 1)"])).tag($0) }
                    }
                    .labelsHidden().pickerStyle(.menu)
                }
            }
            if session.modes, session.acts, let z = session.sizes() {
                row(D("resolution")) {
                    Menu {
                        size(D("res-own"), z.now == z.own) { session.size(nil) }
                        if let f = z.fit { size(L("mobile-desk-res-fit", ["size": text(f)]), z.now == f) { session.size(f) } }
                        Divider()
                        ForEach(z.all, id: \.self) { s in size(text(s), z.now == s) { session.size(s) } }
                    } label: { HStack(spacing: 4) { Text(text(z.now)); Image(systemName: "chevron.up.chevron.down").font(.caption2) } }
                    .accessibilityIdentifier("desk-resolution")
                }
            }
            if quiet { Text(D("sound-mac")).font(.footnote).foregroundStyle(.secondary).frame(maxWidth: .infinity, alignment: .leading) }
            if session.seen, !session.canControl { Text(D("view-only")).font(.footnote).foregroundStyle(.secondary) }
        }
    }
    private func text(_ s: RemoteSizes.Size) -> String { "\(s.w) × \(s.h)" }
    @ViewBuilder private func size(_ t: String, _ on: Bool, _ act: @escaping () -> Void) -> some View {
        if on { Button(t, systemImage: "checkmark", action: act) } else { Button(t, action: act) }
    }
}

/// The five at the bottom of a phone held upright.
struct DeskBar: View {
    @ObservedObject var session: RemoteSession
    @ObservedObject var habits = DeskHabits.shared
    @Binding var panel: Bool

    var body: some View {
        HStack(spacing: 0) {
            if session.acts {
                item(D("all-windows"), "rectangle.3.group") { session.windows() }
                item(D("show-desktop"), "menubar.dock.rectangle") { session.desktop() }
                item(D("touch-pad"), habits.direct ? "rectangle.and.hand.point.up.left" : "rectangle.and.hand.point.up.left.filled", on: !habits.direct && !panel) {
                    // (the pad, or its room to the picture; from the panel first the pad again)
                    if panel, !habits.direct { panel = false } else { panel = false; habits.direct.toggle() }
                }
                .accessibilityIdentifier("desk-pad")
                item(D("keyboard"), "keyboard") { panel = false; session.keyboard = true }
            }
            item(D("menu"), panel ? "chevron.down.circle.fill" : "ellipsis.circle", on: panel) { panel.toggle() }.accessibilityIdentifier("desk-menu")
        }
        .frame(maxWidth: 560).frame(maxWidth: .infinity)
    }
    private func item(_ t: String, _ icon: String, on: Bool = false, act: @escaping () -> Void) -> some View {
        Button(action: act) {
            VStack(spacing: 3) {
                Image(systemName: icon).font(.system(size: 19)).frame(height: 24)
                Text(t).font(.system(size: 10.5)).lineLimit(1).minimumScaleFactor(0.8)
            }
            .foregroundStyle(on ? Color.accentColor : .white).frame(maxWidth: .infinity, maxHeight: .infinity).contentShape(.rect)
        }
        .buttonStyle(.plain)
    }
}

/// Turns the phone's picture without the phone (its lock on turning does not matter then).
@MainActor enum DeskTurn {
    static func to(_ m: UIInterfaceOrientationMask) {
        let s = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first { $0.activationState == .foregroundActive }
        s?.requestGeometryUpdate(.iOS(interfaceOrientations: m)) { e in print("turn: \(e.localizedDescription)") }
    }
}

/// How this person likes to work, kept on this device and given to every session.
@MainActor final class DeskHabits: ObservableObject {
    static let shared = DeskHabits()
    @AppStorage("desk-touch-direct") var direct = UIDevice.current.userInterfaceIdiom == .pad
    @AppStorage("desk-pointer-speed") var speed = 1.0
    @AppStorage("desk-mouse-keys-tall") var keysTall = true
    @AppStorage("desk-mouse-keys-wide") var keysWide = false
    @AppStorage("desk-key-map") var keymap = Int(YR_KM_AUTO)
    @AppStorage("desk-typing") var typing = false
    @AppStorage("desk-board") var board = BoardPage.typing     // the keyboard's page
    @AppStorage("desk-pad-seen-2") var padSeen = 0              // sessions with the pad: its hints go after the first ones

    struct Values: Equatable { var direct: Bool, speed: Double, keymap: Int, typing: Bool }
    var values: Values { Values(direct: direct, speed: speed, keymap: keymap, typing: typing) }
    func give(_ s: RemoteSession) {
        if s.direct != direct { s.direct = direct }
        s.speed = Float(speed)
        s.keymap = Int32(keymap)
        if s.typing != typing { s.typing = typing }
        if s.board != board { s.board = board }
    }
}
