// An agent's questions (docs/agents.md "agent 向人提问"; the window's views/question.c): the request's form, parsed by the
// C library (the thread's ask "questions"), in the composer's place: one question at a time ("1 / 2"), its header a
// tag, its options rows (one choice: chosen, on to the next; several: checked), a line to write one's own when it
// takes one (hidden for a secret), back / next / answer, and "no answer". The answer: "answers:" and each question's id
// to the labels chosen and what was written (core/state.c yc_question_answers).
import SwiftUI

struct QuestionCard: View {
    let thread: Int64
    let ask: J
    @State private var at = 0
    @State private var chosen: [String: [String]] = [:]   // question id -> labels chosen, in order
    @State private var written: [String: String] = [:]    // question id -> its own answer
    @FocusState private var writing: Bool

    var body: some View {
        let qs = ask["questions"].arr
        let i = min(at, max(0, qs.count - 1))
        let q = qs.isEmpty ? J(nil) : qs[i]
        let id = qid(q, i)
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                if let h = q["header"].str, !h.isEmpty {
                    Text(h).font(.caption.weight(.semibold)).padding(.horizontal, 8).padding(.vertical, 3)
                        .background(Theme.fill, in: Capsule()).foregroundStyle(Theme.ink)
                }
                if qs.count > 1 { Text(L("chat-question-step", ["n": i + 1, "all": qs.count])).font(.caption).foregroundStyle(Theme.dim) }
                Spacer()
                if q["multi"].bool { Text(L("chat-question-many")).font(.caption).foregroundStyle(Theme.dim) }
            }
            Text(q["question"].s).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.ink).fixedSize(horizontal: false, vertical: true)
            ScrollView {
                VStack(spacing: 8) {
                    ForEach(Array(q["options"].arr.enumerated()), id: \.offset) { k, o in
                        option(q, id: id, index: k, o, last: i == qs.count - 1)
                    }
                    if q["other"].bool {
                        Group {
                            if q["secret"].bool { SecureField(L("chat-question-secret"), text: binding(id)) }
                            else { TextField(L("chat-question-other"), text: binding(id), axis: .vertical).lineLimit(1...4) }
                        }
                        .font(.callout)
                        .focused($writing)
                        .padding(.horizontal, 12).padding(.vertical, 10)
                        .background(Theme.fill, in: RoundedRectangle(cornerRadius: 12))
                        .accessibilityIdentifier("question-other")
                    }
                }
            }
            .frame(maxHeight: 300)
            .fixedSize(horizontal: false, vertical: true)
            HStack(spacing: 10) {
                Button(L("chat-question-skip")) { send(YC.skip) }
                    .font(.footnote).foregroundStyle(Theme.dim)
                    .accessibilityIdentifier("question-skip")
                Spacer()
                if i > 0 {
                    Button(L("chat-question-back")) { withAnimation(.easeOut(duration: 0.16)) { at = i - 1 } }.font(.footnote)
                }
                if i < qs.count - 1 {
                    Button(L("chat-question-next")) { withAnimation(.easeOut(duration: 0.16)) { at = i + 1 } }
                        .font(.footnote.weight(.semibold))
                        .accessibilityIdentifier("question-next")
                } else {
                    Button { send("answers:" + answersJSON(qs)) } label: {
                        Text(L("chat-question-submit")).font(.footnote.weight(.semibold))
                            .padding(.horizontal, 16).padding(.vertical, 8)
                            .background(Theme.ink, in: Capsule()).foregroundStyle(Theme.bg)
                    }
                    .accessibilityIdentifier("question-submit")
                }
            }
        }
        .disabled(!linked())   // (answered with the link up only: the library would drop it)
        .opacity(linked() ? 1 : 0.5)
        .padding(18)
        .background(Theme.bubble, in: RoundedRectangle(cornerRadius: 26, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 26, style: .continuous).stroke(Theme.line.opacity(0.6)))
        .padding(.horizontal, Space.card).padding(.bottom, 6)
        .animation(.easeOut(duration: 0.16), value: at)
    }

    private func qid(_ q: J, _ i: Int) -> String { q["id"].str ?? "q\(i + 1)" }

    @ViewBuilder private func option(_ q: J, id: String, index: Int, _ o: J, last: Bool) -> some View {
        let label = o["label"].s
        let on = chosen[id]?.contains(label) == true
        Button {
            if q["multi"].bool {
                var now = chosen[id] ?? []
                if let k = now.firstIndex(of: label) { now.remove(at: k) } else { now.append(label) }
                chosen[id] = now
            } else {
                chosen[id] = [label]
                if !last { DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { withAnimation(.easeOut(duration: 0.16)) { at += 1 } } }
            }
        } label: {
            HStack(alignment: .top, spacing: 10) {
                Image(systemName: q["multi"].bool ? (on ? "checkmark.square.fill" : "square") : (on ? "largecircle.fill.circle" : "circle"))
                    .foregroundStyle(on ? Theme.accent : Theme.faint).font(.system(size: 17))
                VStack(alignment: .leading, spacing: 2) {
                    Text(label).font(.callout).foregroundStyle(Theme.ink).multilineTextAlignment(.leading)
                    if let dsc = o["description"].str, !dsc.isEmpty {
                        Text(dsc).font(.caption).foregroundStyle(Theme.dim).multilineTextAlignment(.leading)
                    }
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 12).padding(.vertical, 10)
            .background(on ? Theme.accent.opacity(0.12) : Theme.fill, in: RoundedRectangle(cornerRadius: 12))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("question-option-\(index)")
    }

    private func binding(_ id: String) -> Binding<String> {
        Binding(get: { written[id] ?? "" }, set: { written[id] = String($0.prefix(4096)) })   // (YC_ANSWER_TEXT)
    }

    /// {"<id>": [labels chosen..., what was written]} for every question
    private func answersJSON(_ qs: [J]) -> String {
        var out: [String: [String]] = [:]
        for (i, q) in qs.enumerated() {
            let id = qid(q, i)
            var a = chosen[id] ?? []
            if let w = written[id]?.trimmingCharacters(in: .whitespacesAndNewlines), !w.isEmpty { a.append(w) }
            out[id] = a
        }
        let data = (try? JSONSerialization.data(withJSONObject: out, options: [.sortedKeys])) ?? Data("{}".utf8)
        return String(decoding: data, as: UTF8.self)
    }

    private func send(_ option: String) {
        writing = false
        Client.shared.cmd(["op": "permission", "thread": thread, "seq": ask["seq"].int, "option": option])
    }
}

/// proto/msg.h's few words the app uses as they are
enum YC { static let skip = "deny" }   // YC_QUESTION_SKIP
