/* The self test's servers (YCODE_SELFTEST_SERVERS; plan 22, docs/servers.md): "many": a list of 140 given by its data
 * folder, looked at in a small window (only the rows in view built), its details, the dialogs; "lab": from an empty list
 * against a real sshd (tests/ssh/lab.sh; YCODE_SELFTEST_SRV_PORT): imported, one added by hand, its fingerprint, a wrong
 * password, the right one, the activity, deleted; "term": a server's terminal there. Each step waits for what it needs, 20 s at most. */
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include "ui/test/selftest.h"
#include "client/res.h"
#include "ui/term/term.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static int ph;
static double at;
static char id[24];

static void go(int to) { ph = to; at = yb_now(); }
static bool after(double s) { return yb_now() - at > s && (ui_res_pending(false) == 0 || yb_now() - at > s + 3); }
static int fail(const char *what) {
    char q[400] = "";
    int k = ui_srv_test_ask(q, sizeof q);
    const ui_res *r = ui_res_peek((yc_rkey){ RK_SERVER, 0, 0, id });
    fprintf(stderr, "selftest: servers failed at %d: %s (asks %d: %s) %s: %.*s\n", ph, what, k, q, id, !r || !r->blob ? 0 : r->n > 1500 ? 1500 : (int)r->n, r && r->blob ? r->blob : "");
    return -1;
}

static const char *find(const char *name) {
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL);
    for (int i = 0; i < n; i++) if (!strcmp(s[i].name, name)) return s[i].id;
    return NULL;
}
static int state_of(const char *sid) {
    yyjson_val *o = ui_srv_detail(sid, NULL);
    return (int)yyjson_get_int(yyjson_obj_get(yyjson_obj_get(o, "test"), "state"));
}

static int many(bool busy) {
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL);
    if (busy) return 0;
    switch (ph) {
    case 0: if (!n) return 0; ui_settings_open(SET_PAGE_SERVERS); go(1); return 0;
    case 1:
        if (!after(0.8)) return 0;
        fprintf(stderr, "selftest: servers many=%d built=%d\n", n, ui_servers_test_rows());
        if (n < 100 || ui_servers_test_rows() < 3 || ui_servers_test_rows() > 30) return fail("rows built");
        selftest_shot("servers-list"); go(2); return 0;
    case 2: yb_snprintf(id, sizeof id, "%s", s[0].id); ui_servers_show(id); go(3); return 0;
    case 3: if (!after(0.6)) return 0; selftest_shot("servers-detail"); go(4); return 0;
    case 4: ui_servers_test_scroll(100000); go(5); return 0;
    case 5: if (!after(0.5)) return 0; selftest_shot("servers-detail-end"); go(6); return 0;
    case 6: ui_server_add_open(); ui_server_test_form("ssh -p 2222 -i ~/.ssh/deploy -L 80:x:80 root@192.0.2.77", "", "acme", 2, YC_SRV_TAG_PRODUCTION); go(7); return 0;
    case 7: if (!after(0.6)) return 0; selftest_shot("servers-add"); go(8); return 0;
    case 8: ui_server_test_close(); ui_server_import_open(); go(9); return 0;
    case 9: if (!after(1.0) || !ui_server_test_import(false)) return yb_now() - at > 20 ? fail("nothing to import") : 0; selftest_shot("servers-import"); go(10); return 0;
    case 10: ui_server_test_close(); ui_server_projects_open(id); go(11); return 0;
    case 11: if (!after(0.5)) return 0; selftest_shot("servers-projects"); go(12); return 0;
    case 12: ui_server_test_close(); ui_server_delete_open(id); go(13); return 0;
    case 13: if (!after(0.5)) return 0; selftest_shot("servers-delete"); go(14); return 0;
    case 14: ui_server_test_close(); ui_srvlog_show(NULL); go(15); return 0;
    case 15: if (!after(0.6)) return 0; selftest_shot("servers-log-empty"); go(16); return 0;
    case 16: ui_settings_close(); return 1;
    }
    return 0;
}

static int lab(bool busy) {
    const ui_srv *s;
    int state, n = ui_srv_list(&s, &state);
    if (busy) return 0;
    if (yb_now() - at > 25 && ph) return fail("too long");
    char q[600];
    switch (ph) {
    case 0: if (state != UI_SRV_READY) return 0; ui_settings_open(SET_PAGE_SERVERS); go(1); return 0;
    case 1: if (!after(0.8)) return 0; selftest_shot("servers-empty"); go(2); return 0;
    case 2: ui_server_import_open(); go(3); return 0;
    case 3: if (!after(0.8) || ui_server_test_import(false) < 9) return 0; ui_server_test_import(true); go(4); return 0;
    case 4: if (n < 9) return 0; fprintf(stderr, "selftest: servers imported=%d\n", n); ui_server_add_open(); go(5); return 0;
    case 5: {
        char addr[64];
        yb_snprintf(addr, sizeof addr, "dev@127.0.0.1:%s", getenv("YCODE_SELFTEST_SRV_PORT") ? getenv("YCODE_SELFTEST_SRV_PORT") : "22");
        ui_server_test_form(addr, "by hand", "lab", YC_SRV_AUTH_PASSWORD, YC_SRV_TAG_TEST);
        ui_server_test_save(true);
        go(6);
        return 0;
    }
    case 6: {
        static int again;   /* (the machine out of ports for a moment, other work on it: tried again, said) */
        const char *f = find("by hand");
        if (f) yb_snprintf(id, sizeof id, "%s", f);
        if (f && state_of(id) == YC_SRV_TEST_FAILED && again < 3 && after(2.0 * (again + 1))) { again++; fprintf(stderr, "selftest: servers the first connection again (%d)\n", again); ui_srv_send(YC_SRV_TEST, id, NULL); }
    }
        if (ui_srv_test_ask(q, sizeof q) != YC_SSH_ASK_HOSTKEY || !after(0.6)) return 0; selftest_shot("servers-ask-hostkey"); go(7); return 0;
    case 7: ui_srv_test_answer("yes", false); go(8); return 0;
    case 8: if (ui_srv_test_ask(q, sizeof q) != YC_SSH_ASK_PASSWORD) return 0; ui_srv_test_answer("not-this-one", true); go(9); return 0;
    case 9: if (ui_srv_test_ask(q, sizeof q) != YC_SSH_ASK_PASSWORD || !after(0.6)) return 0; selftest_shot("servers-ask-password"); go(10); return 0;
    case 10: ui_srv_test_answer("lab-pw-1", true); go(11); return 0;
    case 11: {
        const char *f = find("by hand");
        if (!f) return 0;
        yb_snprintf(id, sizeof id, "%s", f);
        if (state_of(id) != YC_SRV_TEST_OK || !after(0.6)) return 0;
        selftest_shot("servers-connected");
        ui_srv_set_int(id, "level", YC_SRV_LEVEL_READ);
        go(12);
        return 0;
    }
    case 12: { const ui_srv *x = ui_srv_find(id); if (!x || x->level != YC_SRV_LEVEL_READ || !x->password || !after(0.5)) return 0; selftest_shot("servers-level"); go(13); return 0; }
    case 13: ui_srv_send(YC_SRV_FORGET, id, NULL); go(14); return 0;
    case 14: { const ui_srv *x = ui_srv_find(id); if (x && x->password) return 0; ui_srvlog_show(id); go(15); return 0; }
    case 15: if (!after(0.6) || ui_srvlog_test_rows() < 1) return 0; ui_srvlog_test_open(0); go(16); return 0;
    case 16: if (!after(0.8)) return 0; selftest_shot("servers-log"); go(17); return 0;
    case 17: ui_srv_send(YC_SRV_DELETE, id, NULL); go(18); return 0;
    case 18: if (ui_srv_find(id)) return 0; fprintf(stderr, "selftest: servers connected=1 deleted=1 left=%d\n", n); ui_settings_close(); return 1;
    }
    return 0;
}

/* a server's terminal: the questions, a command, the window's size there, the connection cut (its sshd ended), connected
 * again with the password remembered, ended by `exit`; the record has both */
static void type(int64_t root, int slot, const char *s) {
    yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
    m->thread = root;
    m->i3 = slot;
    m->s1 = yb_strdup(s);
    m->i1 = (int)strlen(s);
    yc_core_send(m);
}

static bool at_prompt(const char *tail) { size_t n = strlen(tail); return n > 2 && !strcmp(tail + n - 2, "$ "); }

static int term(bool busy) {
    static int slot, cols, rows;
    static unsigned asked;
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL);
    int64_t root = ui_term_root();
    unsigned long claims;
    if (busy) return 0;
    if (yb_now() - at > 25 && ph) { fprintf(stderr, "selftest: servers terminal tail: %s\n", term_test_tail(root, slot)); return fail("too long"); }
    const char *tail = term_test_tail(root, slot);
    char q[600], want[40];
    switch (ph) {
    case 0: if (!n || !root) return 0; yb_snprintf(id, sizeof id, "%s", s[0].id); ui_server_connect_open(); go(1); return 0;
    case 1: if (!after(0.6)) return 0; selftest_shot("servers-connect"); go(2); return 0;
    case 2: ui_server_test_close(); ui_server_terminal(id); slot = ui_term_active_slot(root); go(3); return 0;
    case 3: if (ui_srv_test_ask(q, sizeof q) != YC_SSH_ASK_HOSTKEY) return 0; ui_srv_test_answer("yes", false); asked++; go(4); return 0;
    case 4: if (ui_srv_test_ask(q, sizeof q) != YC_SSH_ASK_PASSWORD) return 0; ui_srv_test_answer("not-this-one", true); asked++; go(5); return 0;
    case 5: if (ui_srv_test_ask(q, sizeof q) != YC_SSH_ASK_PASSWORD) return 0; ui_srv_test_answer("lab-pw-1", true); asked++; go(6); return 0;
    case 6: if (!at_prompt(tail) || !after(0.4)) return 0; type(root, slot, "echo here-''we-are; stty size\r"); go(7); return 0;
    case 7: {
        term_test_size(root, slot, &cols, &rows, &claims);
        yb_snprintf(want, sizeof want, "%d %d", rows, cols);
        const ui_srv *x = ui_srv_find(id);
        if (!strstr(tail, "here-we-are") || !strstr(tail, want) || !x || !x->password || !after(0.4)) return 0;
        selftest_shot("servers-term");
        go(8);
        return 0;
    }
    case 8: type(root, slot, "kill -9 $PPID\r"); go(9); return 0;
    case 9: if (!term_has_exited(root, slot) || !after(0.6)) return 0;
        fprintf(stderr, "selftest: servers terminal cut why=%d\n", term_test_ssh_why(root, slot));
        if (term_test_ssh_why(root, slot) != YC_SSH_LOST) return fail("the reason");
        selftest_shot("servers-term-lost"); go(10); return 0;
    case 10: term_test_restart(root, slot); go(11); return 0;
    case 11:
        if (ui_srv_test_ask(q, sizeof q)) return fail("asked again");
        if (!term_is_running(root, slot) || !after(0.5) || !at_prompt(tail)) return 0;
        type(root, slot, "echo back-''again\r");
        go(12);
        return 0;
    case 12: if (!strstr(tail, "back-again")) return 0; type(root, slot, "exit\r"); go(13); return 0;
    case 13: if (!term_has_exited(root, slot) || !after(0.4)) return 0;
        if (term_test_ssh_why(root, slot) != YC_SSH_OK) return fail("the end");
        ui_srvlog_show(id); ui_settings_open(SET_PAGE_SRVLOG); go(14); return 0;
    case 14: if (!after(0.6) || ui_srvlog_test_rows() < 2) return 0; selftest_shot("servers-term-log"); go(15); return 0;
    case 15: fprintf(stderr, "selftest: servers terminal asked=%u again=0 logged=%d\n", asked, ui_srvlog_test_rows()); ui_settings_close(); return 1;
    }
    return 0;
}

int ui_servers_selftest(bool busy) {
    const char *mode = getenv("YCODE_SELFTEST_SERVERS");
    return !strcmp(mode, "lab") ? lab(busy) : !strcmp(mode, "term") ? term(busy) : many(busy);
}
