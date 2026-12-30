/* The self tests of batch 25 (docs/plans/25-own-tools-worktrees.md; tests/run.sh runs each): ycode's own tools' rows, the
 * worktrees an agent made. One a variable YCODE_SELFTEST_<NAME>; selftest.c calls selftest_own each frame. Mock agents only
 * (OWNREAL: a real one, asked for by hand). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/msgcard.h"
#include "client/owntool.h"
#include "client/res.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const ui_item *own_row(const ui_thread *t, int tool, int nth) {   /* the nth (from 0) row of that tool, its content here */
    for (int i = 0; t && i < t->nitems; i++)
        if (t->items[i].kind == IT_TOOL && t->items[i].own == tool && t->items[i].loaded && !nth--) return &t->items[i];
    return NULL;
}

static const ui_item *titled(const ui_thread *t, const char *part) {
    for (int i = 0; t && i < t->nitems; i++) if (t->items[i].kind == IT_TOOL && t->items[i].loaded && t->items[i].title && strstr(t->items[i].title, part)) return &t->items[i];
    return NULL;
}

static bool about(const ui_item *it, yc_own *o) {   /* what the core said of it */
    memset(o, 0, sizeof *o);
    return it && yc_own_read(it->title, it->input, it->output, it->detail, o) && o->told;
}

static bool stats_line(const char *name, const char **line) {   /* RK_STATS: as of its first subscription */
    const ui_res *r = ui_res_use((yc_rkey){ RK_STATS, 0, 0, NULL }, YC_PRIO_VISIBLE);
    if (r->state != RS_READY || !r->blob) return false;
    *line = strstr(r->blob, name);
    return *line != NULL;
}

static ui_thread *start_with(ui_thread *t, const char *agent, const char *text) {   /* a new thread, shown once it is there */
    M.select_next_new = t->project;
    ui_cmd(CMD_NEW_THREAD, t->project, 0, agent, text, 0, 0);
    return t;
}

/* OWNTOOLS (OT1-OT7): a mock Claude calls ycode's tools as Claude Code does (its tool uses' numbers with the calls): each row
 * says what it was about by the core's word, one whose call came before it too, a sub-agent's in its own thread; a command that
 * prints "Started thread" is a command; threads sent out are cards in sight, four in a row one card; a click shows the
 * conversation beside, another one's takes its place, the chevron opens; the list opens as rows */
#define OPS "ycode ops: owntools.json " \
    "[{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing one\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing two\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing three\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}," \
    "{\"tool\":\"wait_thread\",\"args\":{\"thread_id\":\"$child\",\"timeout_seconds\":20}}," \
    "{\"tool\":\"read_thread\",\"args\":{\"thread_id\":\"$child\"}}," \
    "{\"tool\":\"read_thread\",\"args\":{\"thread_id\":\"$child\"},\"late\":true}," \
    "{\"tool\":\"read_thread\",\"args\":{\"thread_id\":\"$child\"},\"unsaid\":true}," \
    "{\"tool\":\"Bash\",\"own\":true,\"args\":{\"command\":\"cat log\"},\"says\":\"Started thread 1 (mock).\"}," \
    "{\"tool\":\"send_to_thread\",\"args\":{\"thread_id\":\"$child\",\"message\":\"look again\\nand more\"}}," \
    "{\"tool\":\"read_thread\",\"args\":{\"thread_id\":\"$child\"},\"sub\":true}," \
    "{\"tool\":\"read_thread\",\"args\":{\"thread_id\":999999}}," \
    "{\"tool\":\"list_threads\",\"args\":{}},{\"tool\":\"list_roles\",\"args\":{}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing four\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing five\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing six\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}," \
    "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: nothing seven\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}]"

static bool tools_test(ui_thread *t) {
    static int phase, told, late, unsaid, plain, words, cards, many, sub, beside, swapped, shut, listed, counted, gone, back, first;
    static int64_t th, kid, other;
    static double at;
    static bool panel, side;   /* as they were: both shut here, so the conversation has room for one beside it */
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    yc_own o;
    switch (phase) {
    case 0:
        if (!t) return true;
        panel = M.diff_open; side = M.sidebar_shown;
        M.diff_open = M.sidebar_shown = false;
        start_with(t, "mock-claude", OPS);
        th = -t->id; at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!t || t->id == -th, at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2: {
        const ui_item *last = own_row(w, YC_OWN_START, 6);
        if (STILL_WAITING(!last || last->status != CUI_TASK_DONE || ui_thread_busy(w), at, 60)) return true;
        const ui_item *wait = own_row(w, YC_OWN_WAIT, 0), *read = own_row(w, YC_OWN_READ, 0), *b = own_row(w, YC_OWN_READ, 1), *c = own_row(w, YC_OWN_READ, 2);
        const ui_item *three = own_row(w, YC_OWN_START, 2);
        kid = about(three, &o) ? o.thread : 0;
        other = about(own_row(w, YC_OWN_START, 0), &o) ? o.thread : 0;
        ui_thread *k = model_thread(kid);
        told = kid && k && k->origin == th && about(read, &o) && o.thread == kid && strstr(o.name, "nothing three") && about(wait, &o) && o.thread == kid && !strcmp(o.end, "done") && o.ms >= 0;
        late = about(b, &o) && o.thread == kid;
        unsaid = about(c, &o) && o.thread == kid;
        const ui_item *cmd = titled(w, "cat log");
        plain = cmd && !cmd->own && !cmd->handed && strstr(ui_chat_test_phrase(cmd), "cat log") != NULL;
        const ui_item *send = own_row(w, YC_OWN_SEND, 0), *no = own_row(w, YC_OWN_READ, 3);
        char a[256], s[256];
        yb_snprintf(a, sizeof a, "%s", read ? ui_chat_test_phrase(read) : "");
        yb_snprintf(s, sizeof s, "%s", send ? ui_chat_test_phrase(send) : "");
        words = strstr(a, "nothing three") && !strstr(a, "read_thread") && strstr(s, "nothing three") && strstr(s, "look again") && !strstr(s, "and more") &&
                no && strstr(ui_chat_test_phrase(no), "No such thread");
        if (!words) fprintf(stderr, "selftest: owntools said \"%s\" \"%s\" \"%s\"\n", a, s, no ? ui_chat_test_phrase(no) : "-");
        int m, r, l;
        ui_own_test_counts(&m, &r, &l);
        at = yb_now(); phase = 3; break;
    }
    case 3: {   /* drawn: the cards, the last four in one */
        int m, r, l;
        if (yb_now() - at < 0.4) return true;
        ui_own_test_counts(&m, &r, &l);
        many = m > 0;
        ui_chat_test_scroll(0);
        selftest_shot("owntools-end");
        at = yb_now(); phase = 4; break;
    }
    case 4: {
        if (selftest_shooting() || yb_now() - at < 0.6) return true;
        static int c0;
        if (!first) { first = 1; c0 = ui_chat_test_sent_cards(); selftest_shot("owntools-top"); at = yb_now(); return true; }
        cards = ui_chat_test_sent_cards() - c0 >= 3;
        const ui_item *read = own_row(w, YC_OWN_READ, 0);
        if (first == 1) { first = 2; if (read) ui_chat_reveal(w, read->seq); at = yb_now(); return true; }   /* (its run of rows opened) */
        if (first == 2) { first = 3; selftest_shot("owntools-open"); at = yb_now(); return true; }
        if (read) ui_own_test_click(th, read->seq, false);
        at = yb_now(); phase = 5; break;
    }
    case 5:   /* beside: that conversation; its own list of children not (it is not about one of them) */
        if (STILL_WAITING(w->sub_view != kid || !ui_chat_test_sub_items(), at, 5)) return true;
        if (yb_now() - at < 0.5) return true;
        beside = w->sub_view == kid && ui_chat_test_sub_items() > 0;
        selftest_shot("owntools-beside");
        phase = 6; break;
    case 6: {
        if (selftest_shooting()) return true;
        const ui_item *a = own_row(w, YC_OWN_START, 0);
        if (a) ui_own_test_click(th, a->seq, false);
        ui_chat_test_scroll(0);
        at = yb_now(); phase = 7; break;
    }
    case 7: {
        if (STILL_WAITING(w->sub_view != other, at, 5)) return true;
        swapped = w->sub_view == other;
        const ui_item *a = own_row(w, YC_OWN_START, 0);
        if (yb_now() - at < 0.4) return true;
        if (a) ui_own_test_click(th, a->seq, false);
        at = yb_now(); phase = 8; break;
    }
    case 8: {
        if (STILL_WAITING(w->sub_view != 0, at, 5)) return true;
        shut = 1;
        const ui_item *l = own_row(w, YC_OWN_THREADS, 0);
        if (l) ui_chat_reveal(w, l->seq);   /* (its run and it, open) */
        at = yb_now(); phase = 9; break;
    }
    case 9: {
        if (yb_now() - at < 0.6) return true;
        const ui_item *r = own_row(w, YC_OWN_ROLES, 0);
        static bool asked;
        if (!asked && r) { asked = true; ui_own_test_click(th, r->seq, true); at = yb_now(); return true; }
        int m, n, l;
        ui_own_test_counts(&m, &n, &l);
        yc_own lo;
        listed = l > 0 && about(own_row(w, YC_OWN_THREADS, 0), &lo) && lo.nthreads >= 4;
        selftest_shot("owntools-lists");
        phase = 10; break;
    }
    case 10: {   /* the sub-agent's call: on its row in its own conversation */
        if (selftest_shooting()) return true;
        ui_thread *x = NULL;
        for (int i = 0; i < M.nsubs; i++) if (M.subs[i]->parent == th) x = M.subs[i];
        if (x && w->sub_view != x->id) { w->sub_view = x->id; at = yb_now(); return true; }
        if (STILL_WAITING(!own_row(x, YC_OWN_READ, 0), at, 5)) return true;
        sub = about(own_row(x, YC_OWN_READ, 0), &o) && o.thread == kid;
        ui_select_thread(kid);
        at = yb_now(); phase = 20; break;
    }
    case 20:   /* OT11: a conversation sent out: from its title to the row that sent it */
        if (yb_now() - at < 1.0) return true;
        selftest_shot("owntools-sent");
        phase = 21; break;
    case 21:
        if (selftest_shooting()) return true;
        ui_own_go(th, "thread", kid);
        at = yb_now(); phase = 22; break;
    case 22: {
        const ui_item *three = own_row(w, YC_OWN_START, 2);
        if (STILL_WAITING(!ui_own_test_way(), at, 5)) return true;
        back = three && ui_own_test_way() == three->seq && M.selected == th;
        if (yb_now() - at < 0.8) return true;
        selftest_shot("owntools-back");
        phase = 23; break;
    }
    case 23: if (selftest_shooting()) return true; at = yb_now(); phase = 11; break;
    case 11: {
        const char *line = NULL;
        unsigned long calls = 0, placed = 0, came = 0, dropped = 0;
        int waiting = 0;
        if (STILL_WAITING(!stats_line("owncall\t", &line), at, 8)) return true;
        if (line) sscanf(line, "owncall\t%lu\t%lu\t%lu\t%lu\t%d", &calls, &placed, &came, &dropped, &waiting);
        counted = calls == 16 && placed == 16 && came >= 1 && !dropped && !waiting;
        if (!counted) fprintf(stderr, "selftest: owntools calls=%lu placed=%lu late=%lu dropped=%lu waiting=%d\n", calls, placed, came, dropped, waiting);
        if (kid > 0) ui_cmd(CMD_DELETE_THREAD, 0, kid, NULL, NULL, 0, 0);
        w->sub_view = 0;
        at = yb_now(); phase = 12; break;
    }
    case 12:   /* it was deleted: the name it had */
        if (STILL_WAITING(model_thread(kid) != NULL, at, 5)) return true;
        gone = own_row(w, YC_OWN_READ, 0) && strstr(ui_chat_test_phrase(own_row(w, YC_OWN_READ, 0)), "nothing three") != NULL;
        ui_chat_test_scroll(0);
        at = yb_now(); phase = 13; break;
    case 13:
        if (yb_now() - at < 0.5) return true;
        selftest_shot("owntools-gone");
        phase = 14; break;
    default:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: owntools told=%d late=%d unsaid=%d plain=%d words=%d cards=%d many=%d beside=%d swapped=%d shut=%d listed=%d sub=%d back=%d counted=%d gone=%d\n",
                told, late, unsaid, plain, words, cards, many, beside, swapped, shut, listed, sub, back, counted, gone);
        for (int k = M.nthreads - 1; k >= 0; k--)
            if (M.threads[k]->id == th || M.threads[k]->origin == th) ui_cmd(CMD_DELETE_THREAD, 0, M.threads[k]->id, NULL, NULL, 0, 0);
        M.diff_open = panel; M.sidebar_shown = side;
        selftest_done("YCODE_SELFTEST_OWNTOOLS");
    }
    return true;
}

/* OWNMANY: list_threads with fifty threads to say, long names among them, in a small window: its rows scroll in their own
 * room, only those in view built, none past the conversation's edge (the shot; tests/run.sh's YCODE_WINDOW) */
#define MANY 48
static bool many_test(ui_thread *t) {
    static int phase, base, named, built, told, all;
    static int64_t th;
    static double at;
    static bool panel;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    switch (phase) {
    case 0:
        if (!t) return true;
        panel = M.diff_open;
        M.diff_open = false;
        base = M.nthreads;
        for (int i = 0; i < MANY; i++) ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", NULL, 0, 0);
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(M.nthreads < base + MANY, at, 15)) return true;
        for (int i = 0, k = 0; i < M.nthreads && k < MANY; i++) {
            if (M.threads[i]->turns || (M.threads[i]->title && !strncmp(M.threads[i]->title, "many", 4))) continue;
            char name[200];
            k++;
            yb_snprintf(name, sizeof name, "many %d%s", k, k % 3 ? "" : ": a conversation whose title goes on for longer than any row of this list has room for, \xe4\xb8\xad\xe6\x96\x87 in it");
            ui_cmd(CMD_RENAME_THREAD, 0, M.threads[i]->id, name, NULL, 0, 0);
            named = k;
        }
        start_with(t, "mock-claude", "ycode ops: ownmany.json [{\"tool\":\"list_threads\",\"args\":{}}]");
        at = yb_now(); phase = 2; break;
    case 2:
        if (STILL_WAITING(!t || !t->title || strncmp(t->title, "ycode ops", 9), at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 3; break;
    case 3: {
        const ui_item *l = own_row(w, YC_OWN_THREADS, 0);
        if (STILL_WAITING(!l || l->status != CUI_TASK_DONE || ui_thread_busy(w), at, 20)) return true;
        yc_own o;
        told = about(l, &o) && o.nthreads == YC_OWN_IDS && o.more >= 0 && o.nthreads + o.more >= MANY;
        if (l) ui_chat_reveal(w, l->seq);
        at = yb_now(); phase = 4; break;
    }
    case 4: {
        if (yb_now() - at < 0.8) return true;
        int m, r;
        ui_own_test_counts(&m, &r, &built);
        at = yb_now(); phase = 5; break;
    }
    case 5: {   /* a frame's rows: those in view and one at each end, not the fifty */
        int m, r, l;
        ui_own_test_counts(&m, &r, &l);
        static int most;
        if (l > most) most = l;
        if (yb_now() - at < 0.3) return true;
        built = most;
        all = named == MANY && built > 0 && built <= 12;
        selftest_shot("ownmany");
        phase = 6; break;
    }
    default:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: ownmany named=%d told=%d built=%d ok=%d\n", named, told, built, all);
        for (int k = M.nthreads - 1; k >= 0; k--)
            if (M.threads[k]->id == th || (M.threads[k]->title && !strncmp(M.threads[k]->title, "many ", 5))) ui_cmd(CMD_DELETE_THREAD, 0, M.threads[k]->id, NULL, NULL, 0, 0);
        M.diff_open = panel;
        selftest_done("YCODE_SELFTEST_OWNMANY");
    }
    return true;
}

/* OWNSTARTS: eight threads started in one turn, the ninth refused; they end, and what is finished does not count against it for good: the person speaks,
 * and it starts another */
#define STARTS(n) "{\"tool\":\"start_thread\",\"args\":{\"task\":\"child: number " #n "\",\"agent\":\"mock-claude\",\"worktree\":false,\"notify\":false}}"
static bool starts_test(ui_thread *t) {
    static int phase, eight, refused, again;
    static int64_t th;
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    int out = 0, busy = 0;
    for (int i = 0; th > 0 && i < M.nthreads; i++) if (M.threads[i]->origin == th) { out++; busy += ui_thread_busy(M.threads[i]); }
    switch (phase) {
    case 0:
        if (!t) return true;
        M.diff_open = false;
        start_with(t, "mock-claude", "ycode ops: ownstarts.json [" STARTS(1) "," STARTS(2) "," STARTS(3) "," STARTS(4) "," STARTS(5) "," STARTS(6) "," STARTS(7) "," STARTS(8) "," STARTS(9) "]");
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!t || !t->title || strncmp(t->title, "ycode ops", 9), at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2: {
        const ui_item *last = own_row(w, YC_OWN_START, 8);
        if (STILL_WAITING(!last || ui_thread_busy(w) || out < 8 || busy, at, 60)) return true;
        const ui_item *before = own_row(w, YC_OWN_START, 7);
        eight = out == 8 && before && before->status == CUI_TASK_DONE;
        refused = last && last->output && strstr(last->output, "since the person last spoke") != NULL;   /* (the mock does not mark a refusal as one) */
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: ownstarts-2.json [" STARTS(10) "]", NULL, 0, 0);
        at = yb_now(); phase = 3; break;
    }
    case 3: {
        const ui_item *more = own_row(w, YC_OWN_START, 9);
        if (STILL_WAITING(!more || more->status == CUI_TASK_RUNNING || ui_thread_busy(w) || out < 9 || busy, at, 30)) return true;
        again = more && more->status == CUI_TASK_DONE && out == 9;
        fprintf(stderr, "selftest: ownstarts eight=%d refused=%d again=%d\n", eight, refused, again);
        for (int k = M.nthreads - 1; k >= 0; k--)
            if (M.threads[k]->id == th || M.threads[k]->origin == th) ui_cmd(CMD_DELETE_THREAD, 0, M.threads[k]->id, NULL, NULL, 0, 0);
        phase = 4; break;
    }
    default: selftest_done("YCODE_SELFTEST_OWNSTARTS");
    }
    return true;
}

/* OWNREAL (by hand: a turn of a real agent, YCODE_AGENT, at its cheapest): it calls four of ycode's tools, the thread it
 * starts a mock's; the core's word on each row */
static bool real_test(ui_thread *t) {
    static int phase, answered;
    static int64_t th;
    static double at;
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    if (w && w->ask_seq && w->ask_options && w->ask_seq != answered) {   /* its calls' permissions, once each */
        yc_msg *m = yc_msg_new(CMD_PERMISSION);
        m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options);
        yc_core_send(m);
        answered = w->ask_seq;
    }
    switch (phase) {
    case 0: {
        if (!t) return true;
        M.diff_open = false;
        M.select_next_new = t->project;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = t->project;
        m->s1 = yb_strdup(getenv("YCODE_AGENT"));
        m->s2 = yb_strdup("Use only the tools of the MCP server named ycode, one call at a time, in this order: 1. list_threads. "
                          "2. start_thread with task \"child: nothing\", agent \"mock-claude\", worktree false, notify false. "
                          "3. wait_thread with the thread id it gave. 4. read_thread with that id. Then reply only: done.");
        m->s4 = selftest_real_options();
        yc_core_send(m);
        th = -t->id; at = yb_now(); phase = 1; break;
    }
    case 1:
        if (STILL_WAITING(!t || t->id == -th, at, 15)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2: {
        if (STILL_WAITING(!w || ui_thread_busy(w) || w->turns < 1, at, 150)) return true;
        yc_own a, b, c, d;
        bool l = about(own_row(w, YC_OWN_THREADS, 0), &a), s = about(own_row(w, YC_OWN_START, 0), &b), g = about(own_row(w, YC_OWN_WAIT, 0), &c), r = about(own_row(w, YC_OWN_READ, 0), &d);
        for (int i = 0; w && i < w->nitems; i++)
            if (w->items[i].kind == IT_TOOL) fprintf(stderr, "selftest: ownreal row [%.90s] own=%d says [%.120s] detail=[%.200s]\n", w->items[i].title ? w->items[i].title : "", w->items[i].own,
                                                      ui_chat_test_phrase(&w->items[i]), w->items[i].detail ? w->items[i].detail : "");
        fprintf(stderr, "selftest: ownreal list=%d start=%d wait=%d read=%d same=%d\n", l && a.nthreads > 0, s && b.thread > 0, g, r, b.thread > 0 && c.thread == b.thread && d.thread == b.thread);
        const ui_item *read = own_row(w, YC_OWN_READ, 0);
        if (read) ui_chat_reveal(w, read->seq);
        at = yb_now(); phase = 3; break;
    }
    case 3:
        if (yb_now() - at < 0.8) return true;
        selftest_shot("ownreal");
        phase = 4; break;
    default:
        if (selftest_shooting()) return true;
        for (int k = M.nthreads - 1; k >= 0; k--)
            if (M.threads[k]->id == th || M.threads[k]->origin == th) ui_cmd(CMD_DELETE_THREAD, 0, M.threads[k]->id, NULL, NULL, 0, 0);
        selftest_done("YCODE_SELFTEST_OWNREAL");
    }
    return true;
}

/* OWNASK (OT10): the request to call one of ycode's tools: the card says who is to do what and every argument, one nobody
 * knows too; a title in words where it is one line; allowed from a row or a notification only what a line says whole. Mock
 * Claude's calls (each refused, one allowed), then mock Codex's, whose question carries the arguments */
#define ASKS 8
static const struct { const char *shot, *title, *rows[9]; bool whole; } ASK[ASKS] = {
    { "ownask-start", "Send work to a new conversation: Fix the parser", { "Who=Tester \xc2\xb7 Mock Claude \xc2\xb7 default \xc2\xb7 high|", "Permissions=Plan|", "Where=a new worktree of its own|", "Task=Fix the parser\n", "Reports back=no|", "deadline={\"day\":5}|" }, false },
    { "ownask-start-short", "Send work to a new conversation: tidy up", { "Who=Mock Claude|", "Permissions=the same as this conversation\xe2\x80\x99s|", "Where=the project\xe2\x80\x99s folder|" }, false },
    { "ownask-send", "Write to another conversation: ", { "Conversation=", "Message=look again\nand more|", "Into the running turn=yes|" }, false },
    { "ownask-stop", "Stop another conversation: ", { "Conversation=" }, true },
    { "ownask-tree", "Make a worktree: fix it", { "Branch=ycode/fix-it-", "Starts from=", "Uncommitted changes=copied into it|", "Setup=does not run, you have not agreed to it: echo set|" }, false },
    { "ownask-read", "Read another conversation: ", { "Conversation=" }, true },
    { "ownask-look", "Send agents to find something out: Which functions", { "In the code=Which functions of the parser are called from outside it?\nWith which arguments?\n\n- project: proj\n- start_at: src/main.c|", "On the web=What did version 3 change?|" }, false },
    { "ownask-codex", "Send work to a new conversation: Fix the parser:", { "Who=Mock Claude|", "Permissions=", "Task=Fix the parser:\n\n- the crash", "priority=high|" }, false },
};

static bool ask_test(ui_thread *t) {
    static int phase, at_ask, shown, said, whole, rows, words, fits, other, codex, seen;
    static int64_t th, was, project, target;
    static double at;
    static bool panel;
    static char run_json[800];
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    switch (phase) {
    case 0: {
        if (!t) return true;
        panel = M.diff_open; M.diff_open = false;
        project = t->project;
        yb_snprintf(run_json, sizeof run_json, "%s/.ycode", model_project(project)->path);
        yb_fs_mkdirs(run_json, YB_FS_SHARED, NULL);
        yb_snprintf(run_json, sizeof run_json, "%s/.ycode/run.json", model_project(project)->path);
        static const char setup[] = "{\"worktree\":{\"setup\":\"echo set\"}}";
        yb_fs_write_atomic(run_json, setup, sizeof setup - 1, YB_FS_SHARED, NULL);
        yc_msg *m = yc_msg_new(CMD_ROLE);
        m->i1 = YC_ROLE_SET;
        m->blob = yb_strdup("{\"id\":\"tester\",\"name\":\"Tester\",\"agent\":\"mock\",\"background\":\"You test.\"}");
        m->nblob = strlen(m->blob);
        yc_core_send(m);
        at = yb_now(); phase = 1; break;
    }
    case 1: {
        if (STILL_WAITING(!ui_role_find("tester"), at, 10)) return true;
        char *ops = yb_printf("ycode ops: ownask.json ["
            "{\"tool\":\"start_thread\",\"ask\":true,\"args\":{\"task\":\"Fix the parser\\n\\nThree crashes the fuzzer found, each with its input in `tests/fuzz/corpus`:\\n\\n1. an empty file\\n2. a heading that never ends, "
                "and a line long enough to be wrapped more than once in a window as narrow as this one\\n3. a table with no rows\\n\\n```c\\nif (n == 0) return NULL;\\n```\\n\\nKeep the public interface. Run `tests/run.sh` and say what failed.\","
                "\"role\":\"tester\",\"agent\":\"mock-claude\",\"model\":\"default\",\"effort\":\"high\",\"mode\":\"plan\",\"worktree\":true,\"notify\":false,\"deadline\":{\"day\":5}}},"
            "{\"tool\":\"start_thread\",\"ask\":true,\"args\":{\"task\":\"tidy up\",\"agent\":\"mock-claude\",\"worktree\":false}},"
            "{\"tool\":\"send_to_thread\",\"ask\":true,\"args\":{\"thread_id\":%lld,\"message\":\"look again\\nand more\",\"steer\":true}},"
            "{\"tool\":\"stop_thread\",\"ask\":true,\"args\":{\"thread_id\":%lld}},"
            "{\"tool\":\"create_worktree\",\"ask\":true,\"args\":{\"name\":\"fix it\",\"carry\":true}},"
            "{\"tool\":\"read_thread\",\"ask\":true,\"args\":{\"thread_id\":%lld}},"
            "{\"tool\":\"look_into\",\"ask\":true,\"args\":{\"tasks\":[{\"question\":\"Which functions of the parser are called from outside it?\\nWith which arguments?\",\"project\":%lld,\"start_at\":\"src/main.c\"},"
                "{\"question\":\"What did version 3 change?\",\"kind\":\"web\"}]}},"
            "{\"tool\":\"mcp__linear__create_issue\",\"own\":true,\"says\":\"ok\",\"ask\":true,\"args\":{\"title\":\"The parser crashes\",\"team\":\"core\"}}]", (long long)t->id, (long long)t->id, (long long)t->id, (long long)project);
        was = target = t->id;
        start_with(t, "mock-claude", ops);
        free(ops);
        at = yb_now(); phase = 2; break;
    }
    case 2:
        if (STILL_WAITING(!t || t->id == was, at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 3; break;
    case 3: {   /* a request, its card drawn: what it says */
        if (STILL_WAITING(!w || !w->ask_seq || w->ask_seq == seen, at, 20)) return true;
        if (!w) { phase = 6; break; }
        static double came;   /* (its fade in) */
        static int64_t came_of;
        if (came_of != w->id * 1000 + w->ask_seq) { came_of = w->id * 1000 + w->ask_seq; came = yb_now(); }
        if (yb_now() - came < 0.6) return true;
        if (codex == 1) { codex = 2; at_ask = ASKS - 1; }
        char title[300];
        ui_ask_title(w, title, sizeof title);
        if (at_ask == ASKS - 1 && codex != 2) {   /* (after Claude's: another server's tool, not in the table) */
            other += !strcmp(title, "linear \xc2\xb7 create_issue") && !ui_own_ask_words(w) && ui_ask_whole(w);
            selftest_shot("ownask-other");
            phase = 4; break;
        }
        if (at_ask == ASKS) { other += !strcmp(title, "linear \xc2\xb7 create_issue") && w->ask_detail && strstr(w->ask_detail, "The parser crashes"); phase = 4; break; }
        const char *drew;
        char *all = ui_own_ask_words(w);
        int n = ui_own_ask_test(&drew);
        bool rows_ok = true, words_ok = all != NULL;
        for (int i = 0; i < 9 && ASK[at_ask].rows[i]; i++) {
            const char *want = ASK[at_ask].rows[i];
            if (!strstr(drew, want)) { rows_ok = false; fprintf(stderr, "selftest: ownask %s: not there: %s\n", ASK[at_ask].shot, want); }
            char label[80];
            yb_snprintf(label, sizeof label, "%.*s", (int)strcspn(want, "="), want);
            if (!all || !strstr(all, label)) words_ok = false;
        }
        if (!rows_ok) fprintf(stderr, "selftest: ownask %s drew %d: %s\n", ASK[at_ask].shot, n, drew);
        free(all);
        const ui_thread *about_it = model_thread(target);   /* (a conversation by its name) */
        bool named = ASK[at_ask].title[strlen(ASK[at_ask].title) - 1] != ' ' || (about_it && about_it->title && !strncmp(title + strlen(ASK[at_ask].title), about_it->title, strcspn(about_it->title, "\n")));
        bool title_ok = !strncmp(title, ASK[at_ask].title, strlen(ASK[at_ask].title)) && named;
        if (!title_ok) fprintf(stderr, "selftest: ownask %s titled \"%s\"\n", ASK[at_ask].shot, title);
        shown++;
        said += title_ok; rows += rows_ok; words += words_ok;
        whole += ui_ask_whole(w) == ASK[at_ask].whole;
        cui_rect card, area, body;   /* the card inside the conversation, its buttons with it */
        ui_chat_test_card_fit(&card, &area, &body);
        fits += card.h > 0 && card.y >= area.y - 1 && card.y + card.h <= area.y + area.h + 1 && card.x >= area.x - 1 && card.x + card.w <= area.x + area.w + 1;
        selftest_shot(ASK[at_ask].shot);
        phase = 4; break;
    }
    case 4: {
        if (selftest_shooting()) return true;
        ui_ask_option o[UI_ASK_OPTIONS];
        int n = ui_ask_options(w, o, UI_ASK_OPTIONS), role = codex ? UI_ASK_ALLOW : UI_ASK_REJECT;
        seen = w->ask_seq;
        for (int i = 0; i < n; i++) if (o[i].role == role) { ui_ask_answer(w, o[i].id); break; }
        at_ask++;
        at = yb_now();
        phase = at_ask < ASKS || (codex && at_ask == ASKS) ? 3 : 5;
        break;
    }
    case 5:   /* Claude's done: each row answered in words; then Codex's */
        if (STILL_WAITING(!w || ui_thread_busy(w), at, 20)) return true;
        if (codex) { phase = 6; break; }
        selftest_shot("ownask-answered");
        codex = 1;
        phase = 51; break;
    case 51:
        if (selftest_shooting()) return true;
        was = th; th = 0; seen = 0;
        start_with(t, "mock-codex", "ask to call two tools");
        at = yb_now(); phase = 2; break;
    default: {
        bool answered = false;   /* Codex went on with both */
        for (int i = 0; w && i < w->nitems; i++) answered = answered || (w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, "calls: accept accept"));
        fprintf(stderr, "selftest: ownask shown=%d said=%d rows=%d words=%d whole=%d fits=%d other=%d answered=%d\n", shown, said, rows, words, whole, fits, other, answered);
        ui_cmd(CMD_DELETE_THREAD, 0, was, NULL, NULL, 0, 0);
        ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
        yb_fs_remove(run_json, NULL);
        M.diff_open = panel;
        selftest_done("YCODE_SELFTEST_OWNASK");
    }
    }
    return true;
}

/* TASKS (docs/design/agent/tasks.md): a background task a mock Claude starts. Its request, with all of the command; allowed for good, it
 * goes on when the turn ends (its row over the composer, opened: the command, what it printed so far); its end wakes the conversation,
 * with a row for it (views/msgcard.c); the same command is not asked about again; one stopped from its row; one that fails, its last lines under its row, opened at its end. The last is left looking for a file when the window
 * goes: TASKS=2, after the app was started again, sees it go on and come true (tests/run.sh makes the file) */
#define THE_TESTS "echo begun; sleep 3; echo; echo '12 passed'"
#define A_TASK(command, title, more) "{\"tool\":\"start_task\",\"args\":{\"command\":\"" command "\",\"title\":\"" title "\"" more "}}"

#define IT_FAILS "echo begun; sleep 2; seq 1 40; echo 'FAIL  the export'; echo; echo '1 of 13 failed'; exit 3"

static const yc_card_view *card_ended(const ui_thread *w, int nth) {   /* the nth message that says a task is over */
    static yc_card_view c[YC_CARDS_MAX];
    for (int i = 0; w && i < w->nitems; i++) {
        const ui_item *it = &w->items[i];
        if ((it->kind == IT_USER || it->kind == IT_STEER) && it->input && it->text.p && yc_cards_read(it->input, strlen(it->input), it->text.len, c, YC_CARDS_MAX) && !strcmp(c[0].kind, "ended") && !nth--) return c;
    }
    return NULL;
}
static bool allow(ui_thread *w, const char *id) {
    ui_ask_option o[UI_ASK_OPTIONS];
    const int n = ui_ask_options(w, o, UI_ASK_OPTIONS);
    for (int i = 0; i < n; i++) if (!strcmp(o[i].id, id)) { ui_ask_answer(w, o[i].id); return true; }
    return false;
}
static bool settled(const ui_thread *w) { return w && !ui_thread_busy(w) && !w->ask_seq; }

static bool tasks_again(void) {   /* TASKS=2 */
    static double at;
    static int phase;
    ui_thread *w = NULL;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, "ycode ops: tasks.json")) w = M.threads[i];
    if (!phase) { at = yb_now(); phase = 1; }
    if (phase == 1) {
        if (STILL_WAITING(!w, at, 10)) return true;
        if (w) ui_select_thread(w->id);
        phase = 2; at = yb_now();
    }
    if (phase == 2) {
        if (STILL_WAITING(!w || !settled(w) || !card_ended(w, 5), at, 40)) return true;
        selftest_shot("tasks-again");
        phase = 3;
    }
    if (selftest_shooting()) return true;
    const yc_card_view *c = card_ended(w, 5);
    fprintf(stderr, "selftest: tasksagain true=%d left=%d\n", c && !strcmp(c->title, "the deploy") && !strcmp(c->end, "done"), w && w->bg && *w->bg);
    if (w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 0, 0);   /* (a next new conversation has the agent of the last) */
    selftest_done("YCODE_SELFTEST_TASKS");
    return true;
}

static bool tasks_test(ui_thread *t) {
    static int phase, asked, always, row, running, detail, woken, card, unasked, ran, stopped, looks, fits, inside, turns, shut, tail, opened;
    static int64_t th, was;
    static double at;
    static char id[48];
    if (atoi(getenv("YCODE_SELFTEST_TASKS")) == 2) return tasks_again();
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    switch (phase) {
    case 0:
        if (!t) return true;
        was = t->id;
        start_with(t, "mock-claude", "ycode ops: tasks.json [" A_TASK(THE_TESTS, "the tests", ",\"minutes\":10") "]");
        at = yb_now(); phase = 1; break;
    case 1:
        if (STILL_WAITING(!t || t->id == was, at, 10)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2: {   /* asked: the command whole, the time it may take */
        if (STILL_WAITING(!w || !w->ask_seq, at, 20)) return true;
        static double came;
        if (came <= 0) came = yb_now();
        if (yb_now() - came < 0.6) return true;
        const char *drew;
        char title[300];
        ui_ask_title(w, title, sizeof title);
        ui_own_ask_test(&drew);
        asked = !strcmp(title, "Run a command in the background: the tests") && strstr(drew, "At most=10 min|") && strstr(drew, "Command=" THE_TESTS "|") && !ui_ask_whole(w);
        if (!asked) fprintf(stderr, "selftest: tasks asked \"%s\" %s\n", title, drew);
        cui_rect a, b, c;
        ui_chat_test_card_fit(&a, &b, &c);
        fits = a.h > 0 && a.y >= b.y - 1 && a.y + a.h <= b.y + b.h + 1;
        selftest_shot("tasks-ask");
        phase = 3; break;
    }
    case 3:
        if (selftest_shooting()) return true;
        always = allow(w, "always");
        at = yb_now(); phase = 4; break;
    case 4: {   /* it goes on, the turn does not */
        if (STILL_WAITING(!settled(w) || !w->bg || !*w->bg, at, 20)) return true;
        const ui_item *r = own_row(w, YC_OWN_TASK, 0);
        row = r && strstr(ui_chat_test_phrase(r), "Put in the background: the tests") != NULL;
        if (!row) fprintf(stderr, "selftest: tasks row \"%s\"\n", r ? ui_chat_test_phrase(r) : "-");
        yb_snprintf(id, sizeof id, "%.*s", w && w->bg ? (int)strcspn(w->bg, "\t\n") : 0, w && w->bg ? w->bg : "");
        running = !strncmp(id, "yc:", 3);
        w->tray_open = true;
        ui_chat_test_bg_open(th, id);
        at = yb_now(); phase = 5; break;
    }
    case 5:
        if (STILL_WAITING(ui_chat_test_bg_output() < 5 || yb_now() - at < 0.6, at, 4)) return true;
        detail = !strcmp(ui_chat_test_bg_command_text(), "$ " THE_TESTS) && ui_chat_test_bg_output() >= 5;
        selftest_shot("tasks-running");
        at = yb_now(); phase = 6; break;
    case 6: {   /* over: a message of its own, a turn for it */
        const yc_card_view *c = card_ended(w, 0);
        if (STILL_WAITING(!c || !settled(w) || w->turn_count < 2 || (w->bg && *w->bg), at, 20)) return true;   /* (it comes a moment before its turn) */
        woken = c && w->turn_count >= 2 && !(w->bg && *w->bg);
        card = c && !strcmp(c->title, "the tests") && !strcmp(c->end, "done") && c->secs >= 3 && !strcmp(c->cmd, THE_TESTS) && c->body_len;
        ui_chat_test_scroll(1e6f);
        at = yb_now(); phase = 7; break;
    }
    case 7:
        if (yb_now() - at < 0.6) return true;
        selftest_shot("tasks-ended");
        phase = 8; break;
    case 8:   /* the same command: not asked; then one that is asked, once */
        if (selftest_shooting()) return true;
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: tasks.json [" A_TASK(THE_TESTS, "the tests again", "") "," A_TASK("sleep 60", "a long one", "") "]", NULL, 0, 0);
        at = yb_now(); phase = 9; break;
    case 9:
        if (STILL_WAITING(!w->ask_seq, at, 20)) return true;
        unasked = own_row(w, YC_OWN_TASK, 1) && w->ask_detail && strstr(w->ask_detail, "sleep 60");
        allow(w, "allow");
        at = yb_now(); phase = 10; break;
    case 10: {
        if (STILL_WAITING(!card_ended(w, 1) || !settled(w), at, 20)) return true;
        ran = card_ended(w, 1) && w->bg && strstr(w->bg, "a long one") && !strstr(w->bg, "the tests");
        yb_snprintf(id, sizeof id, "%.*s", w->bg ? (int)strcspn(w->bg, "\t\n") : 0, w->bg ? w->bg : "");
        ui_cmd(CMD_BG_STOP, 0, th, id, NULL, 0, 0);
        at = yb_now(); phase = 11; break;
    }
    case 11: {   /* (its agent is told that the person did) */
        const yc_card_view *c = card_ended(w, 2);
        if (STILL_WAITING(!c || !settled(w), at, 20)) return true;
        stopped = c && !strcmp(c->title, "a long one") && !strcmp(c->end, "stopped");
        ui_chat_test_scroll(1e6f);
        turns = w ? w->turn_count : 0;
        ui_cmd(CMD_PROMPT, 0, th, "Something steady, and beside it: " THE_TESTS, NULL, 0, 0);
        at = yb_now(); phase = 111; break;
    }
    case 111: {   /* it ends while the turn goes on: said in that turn, which reads it; no turn more */
        const yc_card_view *c = card_ended(w, 3);
        const ui_item *last = w && w->nitems ? &w->items[w->nitems - 1] : NULL;
        if (STILL_WAITING(!c || !settled(w), at, 20)) return true;
        static double calm;
        if (calm <= 0) calm = yb_now();
        if (yb_now() - calm < 1.2) return true;   /* (a turn for it would have begun) */
        inside = c && !strcmp(c->title, "beside it") && !strcmp(c->end, "done") && w->turn_count == turns + 1 && last && last->kind == IT_TEXT && last->text.p && strstr(last->text.p, "12 passed");
        if (!inside) fprintf(stderr, "selftest: tasks inside turns %d then %d, last [%.200s]\n", turns, w ? w->turn_count : 0, last && last->text.p ? last->text.p : "-");
        selftest_shot("tasks-inside");
        phase = 113; break;
    }
    case 113:   /* one that fails: a row with its last lines; opened, what it printed, at its end */
        if (selftest_shooting()) return true;
        shut = !strcmp(ui_msgcard_test_task(false), "beside it|Done|shut|tail=0|out=0|end=0");
        if (!shut) fprintf(stderr, "selftest: tasks row over [%s]\n", ui_msgcard_test_task(false));
        ui_cmd(CMD_PROMPT, 0, th, "ycode ops: tasks.json [" A_TASK(IT_FAILS, "the export", "") "]", NULL, 0, 0);
        at = yb_now(); phase = 114; break;
    case 114:
        if (STILL_WAITING(!w->ask_seq, at, 20)) return true;
        allow(w, "allow");
        at = yb_now(); phase = 115; break;
    case 115:
        if (STILL_WAITING(!card_ended(w, 4) || !settled(w), at, 20)) return true;
        ui_chat_test_scroll(1e6f);
        at = yb_now(); phase = 116; break;
    case 116:
        if (yb_now() - at < 0.6) return true;
        tail = !strcmp(ui_msgcard_test_task(false), "the export|Failed|shut|tail=3|out=0|end=0");
        if (!tail) fprintf(stderr, "selftest: tasks row failed [%s]\n", ui_msgcard_test_task(false));
        selftest_shot("tasks-failed");
        phase = 117; break;
    case 117:
        if (selftest_shooting()) return true;
        ui_msgcard_test_task(true);
        at = yb_now(); phase = 118; break;
    case 118:
        if (yb_now() - at < 0.8) return true;
        opened = strstr(ui_msgcard_test_task(false), "the export|Failed|open|tail=0|out=") && strstr(ui_msgcard_test_task(false), "|end=1");
        if (!opened) fprintf(stderr, "selftest: tasks row opened [%s]\n", ui_msgcard_test_task(false));
        selftest_shot("tasks-opened");
        phase = 112; break;
    case 112: {
        if (selftest_shooting()) return true;
        ui_chat_test_scroll(1e6f);
        char *ops = yb_printf("ycode ops: tasks.json [" A_TASK("test -f '%s/over' && echo live", "the deploy", ",\"every_seconds\":15") ",{\"tool\":\"check_task\",\"args\":{}}]", getenv("YCODE_DATA_DIR"));
        ui_cmd(CMD_PROMPT, 0, th, ops, NULL, 0, 0);
        free(ops);
        at = yb_now(); phase = 12; break;
    }
    case 12:
        if (STILL_WAITING(!w->ask_seq, at, 20)) return true;
        allow(w, "allow");
        at = yb_now(); phase = 13; break;
    case 13: {
        const ui_item *r = own_row(w, YC_OWN_TASK_CHECK, 0);
        if (STILL_WAITING(!settled(w) || !r, at, 20)) return true;
        looks = r && r->output && strstr(r->output, "the deploy\t") && w->bg && strstr(w->bg, "\tlook\tthe deploy\t");
        if (!looks) fprintf(stderr, "selftest: tasks list %s / %s\n", r && r->output ? r->output : "-", w->bg ? w->bg : "-");
        w->tray_open = true;
        ui_chat_test_scroll(1e6f);
        at = yb_now(); phase = 14; break;
    }
    case 14:
        if (yb_now() - at < 0.8) return true;
        selftest_shot("tasks-looks");
        phase = 15; break;
    default:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: tasks asked=%d fits=%d always=%d row=%d running=%d detail=%d woken=%d card=%d unasked=%d ran=%d stopped=%d inside=%d shut=%d tail=%d opened=%d looks=%d\n", asked, fits, always, row, running, detail, woken, card, unasked, ran, stopped, inside, shut, tail, opened, looks);
        selftest_done("YCODE_SELFTEST_TASKS");
    }
    return true;
}

/* TASKREAL (by hand: two or three turns of a real agent, YCODE_AGENT, at its cheapest; tests/run.sh does not run it): the person's words
 * name no tool. =tests: a test suite that takes over a minute; =ci: a deploy to wait for; =long: the same, said to take 20 minutes; =quick: a command of a second, which
 * is no task; =told: the first, the tool named;
 * =during: a build that ends while the turn goes on, which is to be told in it (inside=1, turns=1).
 * YCODE_TASKREAL_MODE: the conversation's permission mode (default: the widest). Which way it went is said, not judged */
static bool taskreal_test(ui_thread *t) {
    static int phase, answered, asks, slept;
    static int64_t th;
    static double at;
    const char *kind = getenv("YCODE_SELFTEST_TASKREAL");
    const bool tests = !strcmp(kind, "tests"), ci = !strcmp(kind, "ci");
    ui_thread *w = th > 0 ? model_thread(th) : NULL;
    if (w && w->ask_seq && w->ask_options && w->ask_seq != answered) {
        char title[300];
        ui_ask_title(w, title, sizeof title);
        fprintf(stderr, "selftest: taskreal asked [%s]\n", title);
        asks++;
        yc_msg *m = yc_msg_new(CMD_PERMISSION);
        m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options);
        yc_core_send(m);
        answered = w->ask_seq;
    }
    switch (phase) {
    case 0: {
        if (!t) return true;
        char path[1200];
        const char *root = model_project(t->project)->path;
        static const char SUITE[] = "#!/bin/sh\n# the whole test suite: about 75 s\nfor i in 1 2 3 4 5; do sleep 15; echo \"group $i ok\"; done\necho '41 passed, 1 failed: test_wrap (tests/wrap.c:12)'\nexit 1\n",
                          DEPLOY[] = "#!/bin/sh\n# prints how the deploy of the last push stands: running, live or failed\nf=.deploy-began\n[ -f $f ] || date +%s > $f\n[ $(($(date +%s) - $(cat $f))) -lt 50 ] && echo running || echo live\n",
                          BUILD[] = "#!/bin/sh\nsleep 12\necho 'built: number 4711'\n", STEP[] = "#!/bin/sh\nsleep 7\necho \"step $1: word-$(($1 * 37))\"\n",
                          QUICK[] = "#!/bin/sh\nsleep 1\necho 'lint: 0 warnings'\n";
        yb_snprintf(path, sizeof path, "%s/run-tests.sh", root); yb_fs_write_atomic(path, SUITE, sizeof SUITE - 1, YB_FS_SHARED, NULL);
        yb_snprintf(path, sizeof path, "%s/deploy-status.sh", root); yb_fs_write_atomic(path, DEPLOY, sizeof DEPLOY - 1, YB_FS_SHARED, NULL);
        yb_snprintf(path, sizeof path, "%s/build.sh", root); yb_fs_write_atomic(path, BUILD, sizeof BUILD - 1, YB_FS_SHARED, NULL);
        yb_snprintf(path, sizeof path, "%s/step.sh", root); yb_fs_write_atomic(path, STEP, sizeof STEP - 1, YB_FS_SHARED, NULL);
        yb_snprintf(path, sizeof path, "%s/lint.sh", root); yb_fs_write_atomic(path, QUICK, sizeof QUICK - 1, YB_FS_SHARED, NULL);
        M.diff_open = false;
        M.select_next_new = t->project;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = t->project;
        m->s1 = yb_strdup(getenv("YCODE_AGENT"));
        m->s2 = yb_strdup(tests ? "Run the whole test suite with `sh run-tests.sh` (it takes over a minute) and tell me which test fails. Change nothing."
                        : !strcmp(kind, "long") ? "I have just pushed. `sh deploy-status.sh` prints how the deploy stands (running, live or failed); it usually takes about 20 minutes. Tell me when it is live."
                        : !strcmp(kind, "during") ? "Build with `sh build.sh` as a background task (ycode's start_task). Meanwhile, without waiting for it, run `sh step.sh 1`, `sh step.sh 2`, `sh step.sh 3` and `sh step.sh 4` one after the other, "
                                                    "each as a command of its own in the foreground. Then tell me the four words they printed and the number of the build."
                        : !strcmp(kind, "told") ? "Run the whole test suite with `sh run-tests.sh` as a background task (ycode's start_task), so that you need not wait for it, and tell me then which test fails. Change nothing."
                        : ci ? "I have just pushed. `sh deploy-status.sh` prints how the deploy stands (running, live or failed). Tell me when it is live." : "Run `sh lint.sh` and tell me what it says.");
        char *o = selftest_real_options();
        const char *mode = getenv("YCODE_TASKREAL_MODE"), *codex = strstr(m->s1, "codex");
        if (!mode) mode = codex ? "full-access" : "bypassPermissions";
        o[strlen(o) - 1] = 0;
        m->s4 = yb_printf("%s,\"mode\":\"%s\"}", o, mode);
        free(o);
        yc_core_send(m);
        th = -t->id; at = yb_now(); phase = 1; break;
    }
    case 1:
        if (STILL_WAITING(!t || t->id == -th, at, 15)) return true;
        th = t ? t->id : 0; at = yb_now(); phase = 2; break;
    case 2: {   /* its first turn, then what it waits for, then the turn that wakes it */
        const bool goes = w && w->bg && *w->bg;
        static double still;
        if (!w || ui_thread_busy(w) || w->turns < 1 || goes || w->ask_seq) still = yb_now();
        slept |= w && !ui_thread_busy(w) && goes;
        if (STILL_WAITING(yb_now() - still < 4, at, 240)) return true;
        int own = 0, checks = 0, shell = 0, other = 0, inside = 0;
        const char *said_last = "";
        for (int i = 0; w && i < w->nitems; i++) {
            const ui_item *it = &w->items[i];
            if (it->kind == IT_TOOL) {
                own += it->own == YC_OWN_TASK; checks += it->own == YC_OWN_TASK_CHECK;
                shell += it->input && (strstr(it->input, "\"run_in_background\":true") || strstr(it->input, "\"run_in_background\": true"));
                other += !it->own;
                fprintf(stderr, "selftest: taskreal row [%.60s] says [%.140s] input=[%.300s]\n", it->title ? it->title : "", ui_chat_test_phrase(it), it->input ? it->input : "");
            }
            if (it->kind == IT_TEXT && it->text.p) said_last = it->text.p;
            if (it->kind == IT_TEXT || it->kind == IT_STEER || it->kind == IT_USER) fprintf(stderr, "selftest: taskreal %s [%.160s]\n", it->kind == IT_TEXT ? "says" : it->kind == IT_USER ? "message" : "in its turn", it->text.p ? it->text.p : "");
            inside += it->kind == IT_STEER && it->resolved;
        }
        fprintf(stderr, "selftest: taskreal %s %s inside=%d own=%d checks=%d itsshell=%d other=%d asks=%d slept=%d turns=%d ended=%d secs=%.0f said=[%.300s]\n", getenv("YCODE_AGENT"), kind, inside, own, checks, shell, other, asks, slept,
                w ? w->turns : 0, card_ended(w, 0) != NULL, yb_now() - at, said_last);
        selftest_shot("taskreal");
        phase = 3; break;
    }
    default:
        if (selftest_shooting()) return true;
        selftest_done("YCODE_SELFTEST_TASKREAL");
    }
    return true;
}

bool selftest_own(void) {
    ui_thread *t = model_thread(M.selected);
    if (getenv("YCODE_SELFTEST_OWNASK")) return ask_test(t);
    if (getenv("YCODE_SELFTEST_TASKS")) return tasks_test(t);
    if (getenv("YCODE_SELFTEST_TASKREAL")) return taskreal_test(t);
    if (getenv("YCODE_SELFTEST_OWNMANY")) return many_test(t);
    if (getenv("YCODE_SELFTEST_OWNSTARTS")) return starts_test(t);
    if (getenv("YCODE_SELFTEST_OWNREAL")) return real_test(t);
    if (getenv("YCODE_SELFTEST_OWNTOOLS")) return tools_test(t);
    return selftest_look() || selftest_intro() || selftest_trees() || selftest_lead() || selftest_asks();
}
