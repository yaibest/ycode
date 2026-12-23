/* The self tests of batch 25 (docs/plans/25-own-tools-worktrees.md; tests/run.sh runs each): ycode's own tools' rows, the
 * worktrees an agent made. One a variable YCODE_SELFTEST_<NAME>; selftest.c calls selftest_own each frame. Mock agents only
 * (OWNREAL: a real one, asked for by hand). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "client/owntool.h"
#include "client/res.h"
#include "base/util.h"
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
    static int phase, told, late, unsaid, plain, words, cards, many, sub, beside, swapped, shut, listed, counted, gone, first;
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
        phase = 11; break;
    }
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
        fprintf(stderr, "selftest: owntools told=%d late=%d unsaid=%d plain=%d words=%d cards=%d many=%d beside=%d swapped=%d shut=%d listed=%d sub=%d counted=%d gone=%d\n",
                told, late, unsaid, plain, words, cards, many, beside, swapped, shut, listed, sub, counted, gone);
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

bool selftest_own(void) {
    ui_thread *t = model_thread(M.selected);
    if (getenv("YCODE_SELFTEST_OWNMANY")) return many_test(t);
    if (getenv("YCODE_SELFTEST_OWNREAL")) return real_test(t);
    if (getenv("YCODE_SELFTEST_OWNTOOLS")) return tools_test(t);
    return selftest_trees();
}
