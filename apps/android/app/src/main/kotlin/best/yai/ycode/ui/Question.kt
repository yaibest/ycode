// An agent's questions (docs/agents.md "agent 向人提问"; the window's views/question.c): the request's form, parsed by the
// C library (the thread's ask "questions"), in the composer's place: one question at a time ("1 / 2"), its header a
// tag, its options rows (one choice: chosen, on to the next; several: checked), a line to write one's own when it takes
// one (hidden for a secret), back / next / answer, and "no answer". The answer: "answers:" and each question's id to the
// labels chosen and what was written (core/state.c yc_question_answers).
package best.yai.ycode.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import best.yai.ycode.client.Client
import best.yai.ycode.client.J
import best.yai.ycode.client.L
import kotlinx.coroutines.delay
import org.json.JSONArray
import org.json.JSONObject

private const val SKIP = "deny"   // proto/msg.h YC_QUESTION_SKIP

@Composable
fun QuestionCard(thread: Long, ask: J) {
    val y = Y.c
    val qs = ask["questions"].arr
    val seq = ask["seq"].int
    var at by remember(seq) { mutableIntStateOf(0) }
    val chosen = remember(seq) { mutableStateMapOf<String, List<String>>() }   // question id -> labels chosen, in order
    val written = remember(seq) { mutableStateMapOf<String, String>() }        // question id -> its own answer
    var advance by remember(seq) { mutableIntStateOf(-1) }
    LaunchedEffect(advance) { if (advance >= 0) { delay(200); at = advance; advance = -1 } }
    val on = linked()
    fun qid(q: J, i: Int) = q["id"].str ?: "q${i + 1}"
    fun send(option: String) = Client.cmd("op" to "permission", "thread" to thread, "seq" to seq, "option" to option)
    fun answers(): String {
        val o = JSONObject()
        qs.forEachIndexed { i, q ->
            val id = qid(q, i)
            val a = (chosen[id] ?: emptyList()).toMutableList()
            written[id]?.trim()?.takeIf { it.isNotEmpty() }?.let { a.add(it) }
            o.put(id, JSONArray(a))
        }
        return o.toString()
    }
    val i = minOf(at, maxOf(0, qs.size - 1))
    val q = if (qs.isEmpty()) J.NULL else qs[i]
    val id = qid(q, i)
    Column(Modifier.padding(horizontal = Space.card).padding(bottom = 6.dp).fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(y.bubble)
        .border(1.dp, y.line.copy(alpha = 0.6f), RoundedCornerShape(26.dp)).padding(18.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            q["header"].str?.takeIf { it.isNotEmpty() }?.let {
                Text(it, style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.SemiBold, color = y.ink,
                    modifier = Modifier.clip(CircleShape).background(y.fill).padding(horizontal = 8.dp, vertical = 3.dp))
                Spacer(Modifier.width(8.dp))
            }
            if (qs.size > 1) Text(L("chat-question-step", "n" to i + 1, "all" to qs.size), style = MaterialTheme.typography.labelMedium, color = y.dim)
            Spacer(Modifier.weight(1f))
            if (q["multi"].bool) Text(L("chat-question-many"), style = MaterialTheme.typography.labelMedium, color = y.dim)
        }
        AnimatedContent(i, label = "question") { k ->
            val qq = if (qs.isEmpty()) J.NULL else qs[k]
            val qk = qid(qq, k)
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(qq["question"].s, style = MaterialTheme.typography.titleSmall, color = y.ink)
                Column(Modifier.heightIn(max = 300.dp).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    qq["options"].arr.forEachIndexed { n, o ->
                        val label = o["label"].s
                        val sel = chosen[qk]?.contains(label) == true
                        Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(if (sel) y.accent.copy(alpha = 0.12f) else y.fill)
                            .clickable(enabled = on) {
                                if (qq["multi"].bool) chosen[qk] = (chosen[qk] ?: emptyList()).let { if (label in it) it - label else it + label }
                                else { chosen[qk] = listOf(label); if (k < qs.size - 1) advance = k + 1 }
                            }.padding(horizontal = 4.dp, vertical = 2.dp).testTag("question-option-$n"), verticalAlignment = Alignment.CenterVertically) {
                            if (qq["multi"].bool) Checkbox(sel, null) else RadioButton(sel, null)
                            Column(Modifier.padding(vertical = 8.dp, horizontal = 4.dp)) {
                                Text(label, style = MaterialTheme.typography.bodyMedium, color = y.ink)
                                o["description"].str?.takeIf { it.isNotEmpty() }?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = y.dim) }
                            }
                        }
                    }
                    if (qq["other"].bool) OutlinedTextField(written[qk] ?: "", { written[qk] = it.take(4096) },   // (YC_ANSWER_TEXT)
                        placeholder = { Text(L(if (qq["secret"].bool) "chat-question-secret" else "chat-question-other")) },
                        visualTransformation = if (qq["secret"].bool) PasswordVisualTransformation() else VisualTransformation.None,
                        maxLines = 4, singleLine = qq["secret"].bool, modifier = Modifier.fillMaxWidth().testTag("question-other"))
                }
            }
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            TextButton(onClick = { send(SKIP) }, enabled = on, modifier = Modifier.testTag("question-skip")) { Text(L("chat-question-skip"), color = y.dim) }
            Spacer(Modifier.weight(1f))
            if (i > 0) TextButton(onClick = { at = i - 1 }) { Text(L("chat-question-back")) }
            if (i < qs.size - 1) TextButton(onClick = { at = i + 1 }, modifier = Modifier.testTag("question-next")) { Text(L("chat-question-next"), fontWeight = FontWeight.SemiBold) }
            else Button(onClick = { send("answers:" + answers()) }, enabled = on, modifier = Modifier.testTag("question-submit"),
                colors = ButtonDefaults.buttonColors(containerColor = y.ink, contentColor = y.bg)) { Text(L("chat-question-submit")) }
        }
    }
}
