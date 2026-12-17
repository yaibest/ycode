// The simple editor (decided 12-18: the system's text view and src/syntax's colors, no completion, no lint): a text
// file of the folder opened from its preview, its text whole from the core (the C library's edit:<root>:<path>, at most
// YCC_EDIT_BYTES), saved through the core (save_file, CMD_SAVE_FILE: a temporary file beside it renamed over it; R1).
// Saved over a newer one only when asked: the version it was begun from is kept, and a change on the computer meanwhile
// is said before saving. Colors after each pause in typing, made off the main thread (ycc_highlight is pure), put on
// without touching the text or the caret; past YCC_SNIPPET_LINES lines the rest plain.
import SwiftUI
import UIKit

struct EditView: View {
    @Environment(\.dismiss) private var dismiss
    let root: Int64
    let path: String
    @State private var text = ""
    @State private var base: UInt64 = 0        // the file's version the text was begun from
    @State private var began = false
    @State private var dirty = false
    @State private var saving: UInt = 0        // the "saved" count when a save was sent (0 none)
    @State private var conflict = false
    @State private var leaving = false

    var body: some View {
        let key = "edit:\(root):\(path)"
        let d = Client.shared.doc(key).root
        Group {
            if d["too_big"].bool || (d["kind"].str.map { $0 != "text" } ?? false) {
                ContentUnavailableView(L("mobile-edit-cannot"), systemImage: "doc.text", description: Text(L("mobile-edit-too-big")))
            } else if !began {
                VStack(alignment: .leading, spacing: 10) { ForEach(0..<12, id: \.self) { _ in SkeletonLines(height: 14) } }
                    .padding(Space.side).frame(maxHeight: .infinity, alignment: .top)
            } else {
                CodeText(text: $text, language: d["language"].str)
                    .onChange(of: text) { _, _ in dirty = true }
                    .accessibilityIdentifier("editor")
            }
        }
        .background(Theme.bg)
        .navigationTitle((path as NSString).lastPathComponent + (dirty ? " •" : ""))
        .navigationBarTitleDisplayMode(.inline)
        .toolbar(.hidden, for: .tabBar)
        .navigationBarBackButtonHidden(dirty)
        .toolbar {
            if dirty {
                ToolbarItem(placement: .topBarLeading) {
                    Button { leaving = true } label: { Image(systemName: "chevron.backward") }
                        .accessibilityLabel(L("mobile-a11y-back"))
                }
            }
            ToolbarItem(placement: .topBarTrailing) {
                Button(L("mobile-save")) { save(d) }
                    .fontWeight(.semibold)
                    .disabled(!dirty || saving != 0 || !linked())
                    .accessibilityIdentifier("save")
            }
        }
        .onChange(of: Client.shared.doc(key).ver) { _, _ in arrived(Client.shared.doc(key).root) }
        .onAppear { arrived(d) }
        .onChange(of: Client.shared.doc("app").ver) { _, _ in savedBack() }
        .alert(L("mobile-edit-conflict-title"), isPresented: $conflict) {
            Button(L("mobile-edit-overwrite"), role: .destructive) { send() }
            Button(L("mobile-edit-reload")) { reload() }
            Button(L("mobile-cancel"), role: .cancel) {}
        } message: { Text(L("mobile-edit-conflict-desc")) }
        .confirmationDialog(L("mobile-edit-discard-title"), isPresented: $leaving, titleVisibility: .visible) {
            Button(L("mobile-edit-discard"), role: .destructive) { dirty = false; dismiss() }
            Button(L("mobile-edit-keep"), role: .cancel) {}
        }
        .uses(key, "app")
    }

    /// the file's text came (first, or newer): taken while nothing is changed here; a save of ours come back is the new base
    private func arrived(_ d: J) {
        guard d["kind"].s == "text", let t = d["text"].str else { return }
        let v = UInt64(d["ver"].int)
        if !began { text = t; base = v; began = true; DispatchQueue.main.async { dirty = false }; return }
        if saving != 0 || !dirty {
            if !dirty { text = t; DispatchQueue.main.async { dirty = false } }
            base = v
        }
    }

    private func save(_ d: J) {
        if UInt64(d["ver"].int) != base { conflict = true; return }   // (changed on the computer since it was begun)
        send()
    }

    private func send() {
        let before = Client.shared.doc("app").root["saved"].arr.map { UInt($0["n"].int) }.max() ?? 0
        saving = before + 1
        Client.shared.cmd(["op": "save_file", "root": root, "path": path, "text": text])
    }

    private func reload() {
        let d = Client.shared.doc("edit:\(root):\(path)").root
        text = d["text"].s
        base = UInt64(d["ver"].int)
        DispatchQueue.main.async { dirty = false }
    }

    /// our save's answer (EV_FILE_SAVED, in the app view's "saved")
    private func savedBack() {
        guard saving != 0 else { return }
        guard let s = Client.shared.doc("app").root["saved"].arr.last(where: { $0["root"].i64 == root && $0["path"].s == path && UInt($0["n"].int) >= saving })
        else { return }
        saving = 0
        if s["ok"].bool { dirty = false }   // (the library says it: a toast either way)
    }
}

/// The system's text view, monospaced, no autocorrection; its colors put on after each pause.
struct CodeText: UIViewRepresentable {
    @Binding var text: String
    let language: String?

    func makeCoordinator() -> Coord { Coord(self) }

    func makeUIView(context: Context) -> UITextView {
        let v = UITextView()
        v.delegate = context.coordinator
        v.font = .monospacedSystemFont(ofSize: 13, weight: .regular)
        v.backgroundColor = UIColor(Theme.bg)
        v.textColor = UIColor(Theme.ink)
        v.autocorrectionType = .no
        v.autocapitalizationType = .none
        v.smartQuotesType = .no
        v.smartDashesType = .no
        v.smartInsertDeleteType = .no
        v.spellCheckingType = .no
        v.keyboardDismissMode = .interactive
        v.alwaysBounceVertical = true
        v.textContainerInset = UIEdgeInsets(top: 12, left: 12, bottom: 24, right: 12)
        v.text = text
        let bar = UIToolbar(frame: CGRect(x: 0, y: 0, width: 320, height: 44))
        bar.items = [UIBarButtonItem(title: "⇥", style: .plain, target: context.coordinator, action: #selector(Coord.tab)),
                     UIBarButtonItem(systemItem: .flexibleSpace),
                     UIBarButtonItem(image: UIImage(systemName: "keyboard.chevron.compact.down"), style: .plain, target: v, action: #selector(UIResponder.resignFirstResponder))]
        v.inputAccessoryView = bar
        context.coordinator.view = v
        context.coordinator.color()
        return v
    }

    func updateUIView(_ v: UITextView, context: Context) {
        context.coordinator.parent = self
        if v.text != text {   // (a reload from the computer: the text replaced, the caret kept where it can be)
            let at = v.selectedRange
            v.text = text
            v.selectedRange = NSRange(location: min(at.location, (text as NSString).length), length: 0)
            context.coordinator.color()
        }
    }

    final class Coord: NSObject, UITextViewDelegate {
        var parent: CodeText
        weak var view: UITextView?
        private var gen = 0
        init(_ p: CodeText) { parent = p }

        func textViewDidChange(_ v: UITextView) {
            parent.text = v.text
            gen += 1
            let g = gen
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) { [weak self] in if self?.gen == g { self?.color() } }
        }

        @objc func tab() { view?.insertText("    ") }

        /// colors made off the main thread, put on when the text is still what they were made of
        func color() {
            guard let v = view else { return }
            let code = v.text ?? "", lang = parent.language, g = gen
            DispatchQueue.global(qos: .userInitiated).async {
                let j = Client.highlightOff(lang: lang, code: code)
                DispatchQueue.main.async { [weak self] in
                    guard let self, let v = self.view, self.gen == g, v.text == code else { return }
                    let kinds = j["kinds"].arr.map(\.s)
                    let ns = code as NSString
                    let st = v.textStorage
                    st.beginEditing()
                    st.addAttribute(.foregroundColor, value: UIColor(Theme.ink), range: NSRange(location: 0, length: ns.length))
                    var start = 0
                    for l in j["lines"].arr {
                        let k = l["k"].arr.map(\.int)
                        var i = 0
                        while i + 2 < k.count {
                            let a = start + k[i], b = start + k[i + 1], kind = k[i + 2]
                            if a >= 0, b > a, b <= ns.length, kind < kinds.count {
                                st.addAttribute(.foregroundColor, value: UIColor(Theme.token(kinds[kind])), range: NSRange(location: a, length: b - a))
                            }
                            i += 3
                        }
                        let nl = ns.range(of: "\n", options: [], range: NSRange(location: start, length: ns.length - start))
                        if nl.location == NSNotFound { break }
                        start = nl.location + 1
                    }
                    st.endEditing()
                }
            }
        }
    }
}
