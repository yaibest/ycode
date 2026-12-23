/* The self tests of batch 26's errands (docs/design/group/errand.md; tests/run.sh runs each): agents sent to find something out
 * with look_into. YCODE_SELFTEST_LOOK: three at once, then eight with each way one can end, what is refused, one opened beside,
 * stopped with the turn, gone with the conversation; YCODE_SELFTEST_LOOKLATER (YCODE_ERRANDS_WAIT_SECS=1: a caller that cannot
 * wait): what they found comes as a message, on Codex, chosen in the settings. YCODE_SELFTEST_LOOKREAL: by hand, a real agent.
 * What the CLIs were started with is checked by tests/run.sh, from what the mocks wrote down (mock-errands). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/owntool.h"
#include "client/res.h"
#include "base/util.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const ui_item *look(const ui_thread *t, int nth) {   /* its nth call, its content here */
    for (int i = 0; t && i < t->nitems; i++)
        if (t->items[i].kind == IT_TOOL && t->items[i].own == YC_OWN_LOOK && t->items[i].loaded && !nth--) return &t->items[i];
    return NULL;
}
static bool sent(const ui_item *it, yc_own *o) { memset(o, 0, sizeof *o); return it && yc_own_read(it->title, it->input, it->output, it->detail, o) && o->told; }
static bool said(const ui_item *it, const char *what) {
    bool yes = it && it->output && strstr(it->output, what);
    if (!yes) fprintf(stderr, "selftest: look: not in the answer: %s\n--- %.1500s\n", what, it && it->output ? it->output : "(none)");
    return yes;
}

typedef struct { unsigned long sent, done, failed, late, stopped, refused, cut, batches, later; int running, peak, waiting, open; } counts;
static bool counts_now(counts *c, bool again) {   /* RK_STATS, asked again: false until it is here */
    static bool asked;
    yc_rkey key = { RK_STATS, 0, 0, NULL };
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    if (again) { asked = false; return false; }
    if (r->state != RS_READY || !r->blob) return false;
    if (!asked) { asked = true; ui_res_refresh(key); return false; }
    if (r->refreshing) return false;
    const char *l = strstr(r->blob, "errand\t");
    return l && sscanf(l, "errand\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%lu\t%d\t%d\t%d\t%d", &c->sent, &c->done, &c->failed, &c->late, &c->stopped, &c->refused, &c->cut,
                       &c->batches, &c->later, &c->running, &c->peak, &c->waiting, &c->open) == 13;
}

static int children(int64_t of) { int n = 0; for (int i = 0; i < M.nsubs; i++) n += M.subs[i]->parent == of; return n; }
static bool listed(int64_t of) { for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->parent == of) return true; return false; }

#define ONE(q) "{\"question\":\"" q "\"}"
#define OPS "ycode ops: look.json " \
    "[{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("Where is main? MOCK-WAIT 2.5") "," ONE("Does it build? MOCK-WAIT 2 MOCK-ASK") "," \
        "{\"question\":\"What does the documentation say about it? MOCK-WAIT 1.5\",\"kind\":\"web\"}]}}," \
    "{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("One that never ends. MOCK-WAIT 90") "," ONE("One that fails. MOCK-WAIT 0.5 MOCK-FAIL") "," ONE("One with much to say. MOCK-WAIT 0.5 MOCK-LONG") "," \
        ONE("Which functions of the parser are called from outside it, with which arguments, and which of them may be given nothing at all? MOCK-WAIT 2") "," \
        ONE("\xe6\x8e\xa5\xe5\x8f\xa3\xe7\x9a\x84\xe5\xa4\x96\xe5\xb1\x82\xe6\xa0\xbc\xe5\xbc\x8f\xe6\x98\xaf\xe4\xbb\x80\xe4\xb9\x88\xef\xbc\x9f MOCK-WAIT 1") "," ONE("Six MOCK-WAIT 1") "," ONE("Seven") "," ONE("Eight") "]}}," \
    "{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("a") "," ONE("b") "," ONE("c") "," ONE("d") "," ONE("e") "," ONE("f") "]}}," \
    "{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("1") "," ONE("2") "," ONE("3") "," ONE("4") "," ONE("5") "," ONE("6") "," ONE("7") "," ONE("8") "," ONE("9") "]}}," \
    "{\"tool\":\"look_into\",\"args\":{\"tasks\":[{\"question\":\"x\",\"project\":999999}]}}," \
    "{\"tool\":\"look_into\",\"args\":{\"tasks\":[{\"question\":\" \"}]}}]"

static bool look_test(ui_thread *t) {
    static int phase, went, unlisted, quiet, queued, back, ways, no, beside, counted, stopped, one, gone;
    static int64_t th, was, kid;
    static double at;
    static bool panel, side;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    yc_own o;
    counts c;
    switch (phase) {
    case 0:
        if (!t) return true;
        panel = M.diff_open; side = M.sidebar_shown;
        M.diff_open = false;
        was = t->id;
        M.select_next_new = t->project;
        ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", OPS, 0, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!t || t->id == was, at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2:   /* three out at once: on its card, on the bar over the composer; not in the list, nothing waits for the person */
        if (STILL_WAITING(!sent(look(w, 0), &o) || o.nthreads != 3 || w->nagents != 3 || children(th) < 3, at, 15)) return true;
        went = o.nasks == 3 && o.web == 4 && !strncmp(o.asks[0], "Where is main?", 14) && w->agents_running == 3 && w->agents[0].thread == o.threads[0];
        unlisted = !listed(th);
        quiet = !w->pending;
        w->tray_open = true;
        at = yb_now(); phase = 3; break;
    case 3: {
        if (yb_now() - at < 0.8) return true;
        int n, bad;
        ui_own_test_looks(&n, &bad);
        went = went && n >= 3;
        selftest_shot("look-running");
        phase = 4; break;
    }
    case 4: {   /* eight: four at once, the others wait */
        if (selftest_shooting()) return true;
        if (STILL_WAITING(!sent(look(w, 1), &o) || o.nthreads != 8 || w->nagents < 5, at, 15)) return true;
        int waits = 0;
        for (int i = 0; i < w->nagents; i++) waits += w->agents[i].status == CUI_TASK_PENDING;
        queued = waits >= 1 && !w->pending;
        at = yb_now(); phase = 5; break;
    }
    case 5:
        if (yb_now() - at < 0.6) return true;
        queued = queued && ui_chat_test_agents_waiting() >= 1;   /* (on the bar: in line, not a time) */
        selftest_shot("look-queue");
        at = yb_now(); phase = 6; break;
    case 6: {
        if (selftest_shooting() || STILL_WAITING(ui_thread_busy(w) || !look(w, 5), at, 40)) return true;
        const ui_item *a = look(w, 0), *b = look(w, 1);
        back = said(a, "What those you sent found.") && said(a, "## 1. Where is main?") && said(a, "src/main.c:1 has main") && said(a, "Asked: deny (You were sent to look only") &&
               said(a, "## 3. What does") && said(a, "https://example.com/doc") && !strstr(a->output, "So far:");
        ways = said(b, "Not finished: it was ended after 6 seconds.") && said(b, "So far: it is in src.") && said(b, "It failed: the mock ran out of words") && said(b, "Half an answer.") &&
               said(b, "Only 8 KB of it are here; read_thread with thread_id");
        no = said(look(w, 2), "This turn has sent 11 questions out already") && said(look(w, 3), "At most 8 questions") && said(look(w, 4), "project") && said(look(w, 5), "has no question");
        w->tray_open = false;
        at = yb_now(); phase = 7; break;
    }
    case 7: {
        if (yb_now() - at < 0.8) return true;
        int n, bad;
        ui_own_test_looks(&n, &bad);
        ways = ways && bad >= 2;
        selftest_shot("look-done");
        phase = 8; break;
    }
    case 8: {   /* the card itself in view, then one of its rows */
        if (selftest_shooting()) return true;
        const ui_item *b = look(w, 1);
        kid = sent(b, &o) ? o.threads[1] : 0;
        if (b) ui_chat_reveal(w, b->seq);
        at = yb_now(); phase = 9; break;
    }
    case 9:
        if (yb_now() - at < 0.8) return true;
        selftest_shot("look-card");
        phase = 10; break;
    case 10:
        if (selftest_shooting()) return true;
        ui_own_test_look(th, 1);
        at = yb_now(); phase = 11; break;
    case 11:
        if (STILL_WAITING(!w->sub_view || !ui_chat_test_sub_items(), at, 6)) return true;
        if (yb_now() - at < 0.8) return true;
        beside = (w->sub_view == kid || model_thread(w->sub_view)) && ui_chat_test_sub_items() >= 3;   /* (its question, a call, its answer) */
        selftest_shot("look-beside");
        counts_now(&c, true);
        at = yb_now(); phase = 12; break;
    case 12:
        if (selftest_shooting() || STILL_WAITING(!counts_now(&c, false), at, 8)) return true;
        counted = c.sent == 11 && c.done == 9 && c.failed == 1 && c.late == 1 && !c.stopped && c.refused == 6 && c.cut == 1 && c.batches == 2 && !c.later &&
                  c.peak == 4 && !c.running && !c.waiting && !c.open;
        if (!counted) fprintf(stderr, "selftest: look sent=%lu done=%lu failed=%lu late=%lu stopped=%lu refused=%lu cut=%lu batches=%lu later=%lu peak=%d running=%d waiting=%d open=%d\n",
                              c.sent, c.done, c.failed, c.late, c.stopped, c.refused, c.cut, c.batches, c.later, c.peak, c.running, c.waiting, c.open);
        w->sub_view = 0;
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: look2.json [{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("Never one MOCK-WAIT 90") "," ONE("Never two MOCK-WAIT 90") "]}}]", NULL, 0, 0);
        at = yb_now(); phase = 13; break;
    case 13:   /* the turn stopped: those it sent with it */
        if (STILL_WAITING(w->agents_running != 2 || !sent(look(w, 6), &o), at, 15)) return true;
        if (yb_now() - at < 1.5) return true;
        ui_stop_thread(w);
        at = yb_now(); phase = 14; break;
    case 14:
        if (STILL_WAITING(ui_thread_busy(w) || w->nagents, at, 15)) return true;
        if (yb_now() - at < 1) return true;
        counts_now(&c, true);
        at = yb_now(); phase = 15; break;
    case 15:
        if (STILL_WAITING(!counts_now(&c, false), at, 8)) return true;
        stopped = c.stopped == 2 && !c.running && !c.waiting && !c.open;
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: look3.json [{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("Where is main, and who calls it?") "]}}]", NULL, 0, 0);
        at = yb_now(); phase = 16; break;
    case 16: {   /* one alone: a row, not a card */
        if (STILL_WAITING(!look(w, 7) || ui_thread_busy(w) || w->nagents, at, 15)) return true;
        if (yb_now() - at < 1.2) return true;
        const char *p = look(w, 7) ? ui_chat_test_phrase(look(w, 7)) : "";
        one = sent(look(w, 7), &o) && o.nthreads == 1 && strstr(p, "Where is main, and who calls it?") && said(look(w, 7), "What the one you sent found.");
        if (!one) fprintf(stderr, "selftest: look one \"%s\"\n", p);
        ui_chat_test_scroll(0);
        selftest_shot("look-one");
        phase = 17; break;
    }
    case 17:
        if (selftest_shooting()) return true;
        ui_select_thread(was);
        ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        at = yb_now(); phase = 18; break;
    case 18:
        if (STILL_WAITING(model_thread(th) || children(th), at, 6)) return true;
        gone = !children(th);
        phase = 19; break;
    default:
        fprintf(stderr, "selftest: look went=%d unlisted=%d quiet=%d queued=%d back=%d ways=%d no=%d beside=%d counted=%d stopped=%d one=%d gone=%d\n", went, unlisted, quiet, queued, back, ways, no,
                beside, counted, stopped, one, gone);
        M.diff_open = panel; M.sidebar_shown = side;
        selftest_done("YCODE_SELFTEST_LOOK");
    }
    return true;
}

static const ui_item *last_of(const ui_thread *t, int kind) {
    for (int i = t ? t->nitems - 1 : -1; i >= 0; i--) if (t->items[i].kind == kind && t->items[i].loaded) return &t->items[i];
    return NULL;
}

static bool later_test(ui_thread *t) {
    static int phase, told, went_on, card, counted, chosen;
    static int64_t th, was;
    static double at;
    static bool panel;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    counts c;
    switch (phase) {
    case 0:   /* the setting: Codex looks, its cheapest model */
        if (!t) return true;
        panel = M.diff_open; M.diff_open = false;
        was = t->id;
        ui_pref_set_text(PREF_TEXT_ER_AGENT, "mock-codex");
        ui_settings_open(SET_PAGE_AGENTS);
        at = yb_now(); phase = 1; break;
    case 1:
        at = yb_now(); phase = 2; break;
    case 2:
        if (yb_now() - at < 1.2) return true;
        chosen = !strcmp(ui_pref_text(PREF_TEXT_ER_AGENT), "mock-codex") && !ui_pref_text(PREF_TEXT_TR_AGENT)[0];
        selftest_shot("look-settings");
        phase = 3; break;
    case 3:
        if (selftest_shooting()) return true;
        ui_settings_test_close();
        M.select_next_new = t->project;
        ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "ycode ops: later.json [{\"tool\":\"look_into\",\"args\":{\"tasks\":[" ONE("Where is main? MOCK-WAIT 5") "," ONE("Who calls it? MOCK-WAIT 4") "]}}]", 0, 0);
        at = yb_now(); phase = 4; break;
    case 4:
        if (STILL_WAITING(!t || t->id == was, at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 5; break;
    case 5:   /* the call is answered before they are back; its turn ends; they are still out */
        if (STILL_WAITING(!look(w, 0) || !look(w, 0)->output || ui_thread_busy(w), at, 15)) return true;
        told = said(look(w, 0), "They are still looking.") && w->agents_running == 2;
        w->tray_open = true;
        at = yb_now(); phase = 6; break;
    case 6:
        if (yb_now() - at < 0.4) return true;
        selftest_shot("look-later-out");
        at = yb_now(); phase = 7; break;
    case 7: {   /* then what they found, as a message that wakes it */
        if (selftest_shooting() || STILL_WAITING(w->turn_count < 2 || ui_thread_busy(w) || w->agents_running, at, 20)) return true;
        const ui_item *u = last_of(w, IT_USER);
        went_on = u && u->text.p && strstr(u->text.p, "What those you sent found.") && strstr(u->text.p, "src/main.c:1 has main") && strstr(u->text.p, "decline");
        card = u && u->input && strstr(u->input, "\"look\"");
        if (!went_on || !card) fprintf(stderr, "selftest: looklater got \"%.400s\" %s\n", u && u->text.p ? u->text.p : "", u && u->input ? u->input : "-");
        counts_now(&c, true);
        at = yb_now(); phase = 8; break;
    }
    case 8:
        if (STILL_WAITING(!counts_now(&c, false), at, 8)) return true;
        counted = c.sent == 2 && c.done == 2 && c.later == 1 && !c.open && !c.running;
        if (yb_now() - at < 1) return true;
        selftest_shot("look-later");
        phase = 9; break;
    default:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: looklater chosen=%d told=%d went_on=%d card=%d counted=%d\n", chosen, told, went_on, card, counted);
        ui_pref_set_text(PREF_TEXT_ER_AGENT, NULL);
        ui_select_thread(was);
        ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        M.diff_open = panel;
        selftest_done("YCODE_SELFTEST_LOOKLATER");
    }
    return true;
}

/* LOOKREAL (by hand: a turn of a real agent, YCODE_AGENT, at its cheapest): it sends two of its own kind, one into the code,
 * one to the web; how they were started, what each did and what came back is printed */
static bool real_test(ui_thread *t) {
    static int phase, answered;
    static int64_t th;
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    if (w && w->ask_seq && w->ask_options && w->ask_seq != answered) {   /* its call's permission */
        yc_msg *m = yc_msg_new(CMD_PERMISSION);
        m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options);
        yc_core_send(m);
        answered = w->ask_seq;
    }
    switch (phase) {
    case 0: {
        if (!t) return true;
        M.diff_open = false;
        ui_pref_set_text(PREF_TEXT_ER_AGENT, getenv("YCODE_AGENT"));
        M.select_next_new = t->project;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = t->project;
        m->s1 = yb_strdup(getenv("YCODE_AGENT"));
        m->s2 = yb_strdup("Call the tool look_into of the MCP server named ycode once, with these two tasks: 1. question \"In which file and on which line is main defined, and what "
                          "does it return?\", kind code. 2. question \"Which license is the C library yyjson under? Give the address of a page that says so.\", kind web. "
                          "Use no other tool. Then say in two lines what they found.");
        m->s4 = selftest_real_options();
        yc_core_send(m);
        th = -t->id; at = yb_now(); phase = 1; break;
    }
    case 1:
        if (STILL_WAITING(!t || t->id == -th, at, 15)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2: {
        yc_own o;
        if (STILL_WAITING(!sent(look(w, 0), &o) || !o.nthreads, at, 90)) return true;
        w->tray_open = true;
        at = yb_now(); phase = 3; break;
    }
    case 3:
        if (yb_now() - at < 5) return true;
        selftest_shot("lookreal-out");
        phase = 4; break;
    case 4: {
        if (selftest_shooting() || STILL_WAITING(ui_thread_busy(w) || w->agents_running || w->turns < 1, at, 170)) return true;
        const ui_item *it = look(w, 0);
        yc_own o;
        bool ok = sent(it, &o) && o.nthreads == 2;
        fprintf(stderr, "selftest: lookreal took %.0f s, says [%s]\nselftest: lookreal answer:\n%s\nselftest: lookreal end\n", yb_now() - at, it ? ui_chat_test_phrase(it) : "", it && it->output ? it->output : "(none)");
        const ui_item *a = last_of(w, IT_TEXT);
        fprintf(stderr, "selftest: lookreal reply: %.600s\n", a && a->text.p ? a->text.p : "(none)");
        for (int i = 0; ok && i < o.nthreads; i++) {
            const ui_thread *x = model_thread(o.threads[i]);
            fprintf(stderr, "selftest: lookreal errand %d tokens=%lld status=%d items=%d\n", i + 1, x ? (long long)x->spent_tokens : -1, x ? (int)x->status : -1, x ? x->nitems : -1);
        }
        fprintf(stderr, "selftest: lookreal ok=%d\n", ok && said(it, "main.c") && said(it, "http") && !strstr(it->output, "It failed") && !strstr(it->output, "Not finished"));
        ui_own_test_look(th, 1);
        at = yb_now(); phase = 5; break;
    }
    case 5:
        if (yb_now() - at < 1.2) return true;
        selftest_shot("lookreal");
        phase = 6; break;
    default:
        if (selftest_shooting()) return true;
        w->sub_view = 0;
        ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        ui_pref_set_text(PREF_TEXT_ER_AGENT, NULL);
        selftest_done("YCODE_SELFTEST_LOOKREAL");
    }
    return true;
}

bool selftest_look(void) {
    ui_thread *t = model_thread(M.selected);
    if (getenv("YCODE_SELFTEST_LOOK")) return look_test(t);
    if (getenv("YCODE_SELFTEST_LOOKLATER")) return later_test(t);
    if (getenv("YCODE_SELFTEST_LOOKREAL")) return real_test(t);
    return false;
}
