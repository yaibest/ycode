/* The self test's servers (YCODE_SELFTEST_SERVERS; plan 22, docs/servers.md): "many": a list of 140 given by its data
 * folder, looked at in a small window (only the rows in view built), its details, the dialogs; "plain": 20 imported ones in no group; "lab": from an empty list
 * against a real sshd (tests/ssh/lab.sh; YCODE_SELFTEST_SRV_PORT): imported, one added by hand, its fingerprint, a wrong
 * password, the right one, the activity, deleted; "term": a server's terminal there; "env": an SSH environment on one of them; "exec": an agent's commands there; "files": its files. Each step waits for what it needs, 20 s at most. */
#include "ui/ui_internal.h"
#include "ui/env.h"
#include "ui/model.h"
#include "ui/servers.h"
#include "ui/test/selftest.h"
#include "client/res.h"
#include "client/owntool.h"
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
    case 16: ui_settings_close(); ui_env_connect_test(1, true); go(17); return 0;   /* the connect dialog, each way; then another: laid out as ever */
    case 17: if (!after(0.5)) return 0; selftest_shot("servers-connect-direct"); go(18); return 0;
    case 18: ui_env_connect_test(2, true); go(19); return 0;
    case 19: if (!after(0.5)) return 0; selftest_shot("servers-connect-platform"); go(20); return 0;
    case 20: ui_env_connect_test(0, false); ui_server_note_open(id); go(21); return 0;
    case 21: if (!after(0.5)) return 0; selftest_shot("servers-note"); go(22); return 0;
    case 22: ui_server_test_close(); return 1;
    }
    return 0;
}

/* a list as it is imported: aliases of the ssh config, none in a group: one box, no group's name over it */
static int plain(bool busy) {
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL);
    if (busy) return 0;
    switch (ph) {
    case 0: if (!n) return 0; ui_settings_open(SET_PAGE_SERVERS); go(1); return 0;
    case 1:
        if (!after(0.8)) return 0;
        if (ui_servers_test_rows() < 3) return fail("rows built");
        selftest_shot("servers-plain"); go(2); return 0;
    case 2: yb_snprintf(id, sizeof id, "%s", s[2].id); ui_servers_show(id); go(3); return 0;   /* (agents may use it) */
    case 3: if (!after(0.6)) return 0; selftest_shot("servers-plain-detail"); go(4); return 0;
    case 4: ui_servers_show(NULL); ui_settings_open(SET_PAGE_ENVS); go(5); return 0;   /* (a page of settings as the others are, to see beside it) */
    case 5: if (!after(0.6)) return 0; selftest_shot("servers-plain-envs"); ui_settings_close(); return 1;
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
    case 12: { const ui_srv *x = ui_srv_find(id); if (!x || x->level != YC_SRV_LEVEL_READ || !x->password || !after(0.5)) return 0; selftest_shot("servers-level"); ui_servers_test_scroll(100000); go(19); return 0; }
    case 19: if (!after(0.5)) return 0; selftest_shot("servers-recent"); go(13); return 0;   /* (its end: what was done there) */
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

/* an SSH environment on a server of the list (SV15): chosen in the dialog, its questions this computer's core's, there;
 * back and there again with nothing asked; its address changed in the list and followed; deleted: why it cannot */
static bool there(void) { return M.env[0] && yc_link_state() == YC_LINK_UP && M.core.remote && M.nprojects > 0; }

static void home_srv(int op, const char *s1) {   /* (this computer's list, while another environment is current) */
    yc_msg *m = yc_msg_new(CMD_SRV);
    m->i1 = op;
    m->s1 = yb_strdup(s1);
    yc_home_send(m);
}

static void env_go(void) { ui_env_connect_test_server(id, true); }
static void env_yes(void) { ui_srv_test_answer("yes", false); }
static void env_home(void) { ui_env_switch_soon(NULL); }
static void env_log(void) { ui_srvlog_show(NULL); ui_settings_open(SET_PAGE_SRVLOG); }

static int env(bool busy) {
    static char eid[24];
    static unsigned asked, again, moved;
    static void (*shot)(void);
    const ui_srv *s;
    int n = ui_srv_home_list(&s), kind;
    char q[600], st[400], j[120];
    bool failed = false;
    if (busy) return 0;
    if (yb_now() - at > 30 && ph) { ui_env_status(st, sizeof st, &failed); fprintf(stderr, "selftest: servers env=%s link=%d status=%s failed=%d projects=%d\n", M.env, yc_link_state(), st, failed, M.nprojects); return fail("too long"); }
    kind = ui_srv_test_ask(q, sizeof q);
    if (shot) {   /* (the picture is of the frame after it is asked for: what follows waits) */
        if (!after(0.3)) return 0;
        void (*then)(void) = shot;
        shot = NULL;
        then();
        at = yb_now();
        return 0;
    }
    switch (ph) {
    case 0: if (!n) return 0; yb_snprintf(id, sizeof id, "%s", s[0].id); ui_env_open_connect(); go(1); return 0;
    case 1: if (!after(0.4)) return 0; if (!ui_env_connect_test_server(id, false)) return fail("not in the dialog"); go(2); return 0;
    case 2: if (!after(0.6)) return 0; selftest_shot("servers-env-connect"); shot = env_go; go(3); return 0;
    case 3: if (kind != YC_SSH_ASK_HOSTKEY) return 0; go(4); return 0;
    case 4: if (!after(0.4)) return 0; selftest_shot("servers-env-ask"); shot = env_yes; asked++; go(5); return 0;
    case 5: if (kind != YC_SSH_ASK_PASSWORD) return 0; ui_srv_test_answer("lab-pw-1", true); asked++; go(6); return 0;
    case 6: if (!there() || !after(0.8)) return 0;
        yb_snprintf(eid, sizeof eid, "%s", M.env);
        if (strcmp(ui_env_now()->server, "lab dev") || strcmp(ui_env_now()->name, "lab dev")) return fail("its names");
        selftest_shot("servers-env-there"); shot = env_home; go(7); return 0;
    case 7: if (M.env[0] || !after(0.8)) return 0; ui_env_switch_soon(eid); go(8); return 0;
    case 8: again += kind != 0; if (kind) return fail("asked again"); if (!there() || !after(0.5)) return 0;
        yb_snprintf(j, sizeof j, "{\"id\":\"%s\",\"host\":\"localhost\",\"name\":\"lab moved\"}", id);
        home_srv(YC_SRV_SET, j); go(9); return 0;
    case 9: if (strcmp(ui_env_now()->server, "lab moved")) return 0; ui_env_switch_soon(NULL); go(10); return 0;
    case 10: if (M.env[0] || !after(0.8)) return 0; ui_env_switch_soon(eid); go(11); return 0;
    case 11:
        if (kind == YC_SSH_ASK_HOSTKEY) { moved = strstr(q, "localhost") != NULL; ui_srv_test_answer("yes", false); return 0; }
        if (kind == YC_SSH_ASK_PASSWORD) { ui_srv_test_answer("lab-pw-1", true); return 0; }
        if (!there() || !after(0.5)) return 0;
        if (!moved) return fail("the new address not used");
        home_srv(YC_SRV_DELETE, id); go(12); return 0;
    case 12: if (ui_env_now()->server[0]) return 0; ui_env_switch_soon(NULL); go(13); return 0;
    case 13: if (M.env[0] || !after(0.8)) return 0; ui_env_switch_soon(eid); go(14); return 0;
    case 14:
        ui_env_status(st, sizeof st, &failed);
        if (!failed || !after(0.6)) return 0;
        if (!strstr(st, "core-srv-gone")) return fail(st);
        selftest_shot("servers-env-gone"); shot = env_home; go(15); return 0;
    case 15: if (M.env[0] || !after(0.5)) return 0; ui_settings_open(SET_PAGE_ENVS); go(16); return 0;
    case 16: if (!after(0.6)) return 0; selftest_shot("servers-env-page"); shot = env_log; go(17); return 0;
    case 17: if (!after(0.6) || ui_srvlog_test_rows() < 3) return 0; selftest_shot("servers-env-log"); shot = ui_settings_close; go(18); return 0;
    case 18: fprintf(stderr, "selftest: servers env asked=%u again=%u moved=%u logged=%d\n", asked, again, moved, ui_srvlog_test_rows()); return 1;
    }
    return 0;
}

/* an agent on the servers (step 2): the mock Claude (tests/mock_claude.py "ycode ops:") asks for a script on a production
 * server, for something as root (its password asked, a wrong one, the right one), types into a running command; each
 * request in the card, refused by Esc's option, the rows and the activity after */
static void exec_allow(void) { ui_thread *t = ui_shown_thread(); if (t) ui_ask_answer(t, "allow"); }
static void exec_deny(void) {
    ui_thread *t = ui_shown_thread();
    ui_ask_option o[UI_ASK_OPTIONS];
    int n = t ? ui_ask_options(t, o, UI_ASK_OPTIONS) : 0;
    for (int i = 0; i < n; i++) if (o[i].role == UI_ASK_REJECT) { ui_ask_answer(t, o[i].id); return; }
}
static void exec_wrong(void) { ui_srv_test_answer("not-this-one", false); }
static void exec_right(void) { ui_srv_test_answer("lab-pw-1", true); }

/* plan 25 OT8, OT11: the rows of what it did, what their words are, where they go and back */
static ui_item *own_row(ui_thread *t, int tool, yc_own *o) {   /* the last of that tool's */
    for (int i = t ? t->nitems - 1 : -1; i >= 0; i--)
        if (t->items[i].own == tool && yc_own_read(t->items[i].title, t->items[i].input, t->items[i].output, t->items[i].detail, o)) return &t->items[i];
    return NULL;
}
static void own_says(ui_thread *t) {
    for (int i = 0; t && i < t->nitems; i++) {
        yc_own o;
        const ui_item *it = &t->items[i];
        if (!it->own || !yc_own_read(it->title, it->input, it->output, it->detail, &o)) continue;
        char m[200];
        fprintf(stderr, "selftest: servers own %s: %s | %s | srv=%s log=%d job=%d\n", yc_own_name(it->own), ui_chat_test_phrase(it), ui_own_test_meta(it, m, sizeof m), o.srv, o.log > 0, o.job > 0);
    }
}

static int exec(bool busy) {
    static void (*shot)(void);
    static int seen, sudos;
    static const char *const OPS =
        "ycode ops: ops-ui.json ["
        "{\"tool\":\"ssh_hosts\"},"
        "{\"tool\":\"ssh_exec\",\"args\":{\"host\":\"web-1\",\"command\":\"df -h /\",\"why\":\"See how full the disk is.\"}},"
        "{\"tool\":\"ssh_exec\",\"args\":{\"host\":\"db-1\",\"cwd\":\"/tmp\",\"command\":\"set -e\\nfor f in app-2026-01.log app-2026-02.log app-2026-03.log; do\\n  test -f \\\"$f\\\" || continue\\n  gzip -9 \\\"$f\\\"\\n"
        "  mv \\\"$f.gz\\\" /srv/archive/\\ndone\\nfind /srv/archive -name '*.gz' -mtime +90 -print\\nfind /srv/archive -name '*.gz' -mtime +90 -delete\\ndf -h /srv\\ndu -sh /srv/archive\\necho a-long-word-that-does-not-break-"
        "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789\\necho \\u001b[8mhidden\\necho the last line\",\"why\":\"Compress the old logs and delete the archives older than 90 days. This removes files.\"}},"
        "{\"tool\":\"ssh_exec\",\"args\":{\"host\":\"web-1\",\"command\":\"systemctl restart nginx; id -un\",\"sudo\":true,\"why\":\"nginx has to read its new configuration.\"}},"
        "{\"tool\":\"ssh_exec\",\"args\":{\"host\":\"web-1\",\"command\":\"printf 'Go on? [y/N] '; read x; echo said $x\",\"why\":\"Try it.\"}},"
        "{\"tool\":\"ssh_input\",\"args\":{\"job\":\"$job\",\"text\":\"y\\n\"}},"
        "{\"tool\":\"ssh_wait\",\"args\":{\"job\":\"$job\",\"timeout_seconds\":5}}]";
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL), kind;
    ui_thread *t = ui_shown_thread();
    char q[600];
    if (busy) return 0;
    if (yb_now() - at > 25 && ph) { fprintf(stderr, "selftest: servers exec ask=%d %s\n", t ? t->ask_seq : -1, t && t->ask_title ? t->ask_title : ""); return fail("too long"); }
    kind = ui_srv_test_ask(q, sizeof q);
    if (shot) {   /* (as env does: the picture is of the frame after) */
        if (!after(0.3)) return 0;
        void (*then)(void) = shot;
        shot = NULL;
        then();
        at = yb_now();
        return 0;
    }
    static int noted, nkind;
    bool asks = t && t->ask_seq && t->ask_seq != seen && ui_ask_is_srv(t);
    if ((asks && noted != t->ask_seq) || kind != nkind) { at = yb_now(); nkind = kind; }   /* (a card, a question just came: drawn a while first) */
    if (asks) noted = t->ask_seq;
    switch (ph) {
    case 0: {
        if (!n || !M.nprojects) return 0;
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = M.projects[0].id;
        m->s1 = yb_strdup("mock-claude");
        m->s2 = yb_strdup(OPS);
        yc_core_send(m);
        go(1);
        return 0;
    }
    case 1: if (!M.nthreads) return 0; ui_select_thread(M.threads[0]->id); go(2); return 0;
    case 2: if (!asks || !after(1.0)) return 0; seen = t->ask_seq;
        if (!strstr(t->ask_title, "db-1 $ set -e") || ui_ask_whole(t)) return fail("the first request");
        selftest_shot("servers-exec-ask"); shot = exec_deny; go(3); return 0;
    case 3: if (!asks || !after(0.8)) return 0; seen = t->ask_seq; selftest_shot("servers-exec-sudo"); shot = exec_allow; go(4); return 0;
    case 4: if (kind != YC_SSH_ASK_SUDO || !after(0.8)) return 0; sudos++; selftest_shot("servers-exec-password"); shot = exec_wrong; go(5); return 0;
    case 5: if (kind != YC_SSH_ASK_SUDO || !after(1.2)) return 0; sudos++; selftest_shot("servers-exec-again"); shot = exec_right; go(6); return 0;
    case 6: if (!asks || !after(0.8)) return 0; seen = t->ask_seq; exec_allow(); go(7); return 0;
    case 7: if (!asks || !after(0.8)) return 0; seen = t->ask_seq; selftest_shot("servers-exec-input"); shot = exec_allow; go(8); return 0;
    case 8: if (!t || ui_thread_busy(t) || !after(1.5)) return 0; selftest_shot("servers-exec-done"); shot = env_log; go(9); return 0;
    case 9: if (!after(0.8) || ui_srvlog_test_rows() < 4) return 0; selftest_shot("servers-exec-log"); shot = ui_settings_close; go(10); return 0;
    case 10: {   /* its rows: the list of servers opened, a command's buttons */
        static int logged;
        yc_own o;
        if (!after(0.5)) return 0;
        logged = ui_srvlog_test_rows();
        fprintf(stderr, "selftest: servers exec sudo=%d logged=%d\n", sudos, logged);
        own_says(t);
        ui_item *it = own_row(t, YC_OWN_SSH_HOSTS, &o);
        if (!it || o.nsrvs != 2) return fail("the row of the servers listed");
        ui_chat_reveal(t, it->seq);
        it = own_row(t, YC_OWN_SSH_EXEC, &o);
        if (it) ui_own_test_hover(t->id, it->seq);
        go(11);
        return 0;
    }
    case 11: {
        int many, rows, listed;
        yc_own o;
        if (!after(1.2)) return 0;
        ui_own_test_counts(&many, &rows, &listed);
        selftest_shot("servers-exec-rows");
        fprintf(stderr, "selftest: servers rows=%d listed=%d buttons=%d\n", rows > 0, listed > 0, ui_own_test_buttons());
        if (!listed || ui_own_test_buttons() != 2) return fail("the rows' lists and buttons");
        if (!own_row(t, YC_OWN_SSH_EXEC, &o) || !o.log) return fail("a command's own");
        go(12);
        return 0;
    }
    case 12: {   /* its activity entry, alone; from it back to the row */
        yc_own o;
        if (!after(0.4) || !own_row(t, YC_OWN_SSH_EXEC, &o)) return 0;
        ui_own_test_hover(0, 0);
        ui_srvlog_show_row(o.log);
        go(13);
        return 0;
    }
    case 13: if (!ui_srvlog_test_only() || !after(1.0)) return 0; selftest_shot("servers-exec-entry"); shot = ui_srvlog_test_back; go(14); return 0;
    case 14: {
        yc_own o;
        ui_item *it = own_row(t, YC_OWN_SSH_EXEC, &o);
        if (!it || ui_own_test_way() != it->seq || ui_settings_shown() || !after(0.8)) return 0;
        selftest_shot("servers-exec-back");
        fprintf(stderr, "selftest: servers way=1\n");
        go(15);
        return 0;
    }
    case 15: return after(0.4);
    }
    return 0;
}

/* a server's files (step 4): a folder of many, one selected, a folder made, a file deleted, some sent (one there already:
 * asked), the bar while it is closed, one refused; then an agent's file in the request card. The folder there and the
 * files here: tests/ssh/ui-check.sh */
#define FILES_THERE "/tmp/ycode-ui-files"
static void files_home(void) { ui_srvfiles_test_go(FILES_THERE); }
static void files_many(void) { ui_frame_slowest(true); ui_srvfiles_test_go("/tmp/ycode-ui-many"); }
static void files_etc(void) { ui_srvfiles_test_go("/etc"); }
static void files_new(void) { ui_srvfiles_test_dialog(1, "releases-2026"); }
static void files_delete(void) { ui_srvfiles_test_dialog(3, NULL); }
static void files_over_yes(void) { ui_srvfiles_test_confirm(); }
static void files_send(const char *name) { char p[1200]; yb_snprintf(p, sizeof p, "%s/%s", M.projects[0].path, name); ui_srvfiles_test_send(p); }
static void files_send_there(void) { files_send("app.env"); }
static void files_send_big(void) { files_send("release-2026-12-23.tar.gz"); files_send("notes with a rather long name, to be cut in the middle in a small window.txt"); }
static void files_reopen(void) { ui_srvfiles_open("webone01"); }

static int files(bool busy) {
    static void (*shot)(void);
    static int before;
    static double asked;
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL), nf = 0, going = 0, done = 0, there = ui_srvfiles_test(&nf, &going, &done);
    ui_thread *t = ui_shown_thread();
    if (busy) return 0;
    if (yb_now() - at > 40 && ph) { fprintf(stderr, "selftest: servers files there=%d files=%d going=%d over=%d\n", there, nf, going, done); return fail("too long"); }
    if (shot) {
        if (!after(0.3)) return 0;
        void (*then)(void) = shot;
        shot = NULL;
        then();
        at = yb_now();
        return 0;
    }
    switch (ph) {
    case 0: if (!n || !M.nprojects) return 0; ui_srvfiles_open("webone01"); go(1); return 0;
    case 1: if (there < 0 || !after(0.5)) return 0; shot = files_home; go(2); return 0;
    case 2: if (there < 100 || !after(0.8)) return 0; before = there; selftest_shot("servers-files"); ui_srvfiles_test_select("deploy.sh"); go(3); return 0;
    case 3: if (!after(0.6)) return 0; shot = files_new; go(4); return 0;
    case 4: if (!after(0.8)) return 0; selftest_shot("servers-files-new"); shot = files_over_yes; go(5); return 0;
    case 5: if (there != before + 1 || ui_srvfiles_test_dialog_open() || !after(0.6)) return 0; shot = files_delete; go(6); return 0;
    case 6: if (!after(0.8)) return 0; selftest_shot("servers-files-delete"); shot = files_over_yes; go(7); return 0;
    case 7: if (there != before || ui_srvfiles_test_dialog_open() || !after(0.4)) return 0; shot = files_send_there; go(8); return 0;
    case 8: if (!after(0.8)) return 0; if (!ui_srvfiles_test_dialog_open() || going + done) return fail("a file there already is not asked about"); selftest_shot("servers-files-over"); shot = files_over_yes; go(9); return 0;
    case 9: if (done != 1 || going) return 0; shot = files_send_big; go(10); return 0;
    case 10: if (going < 1 || !after(1.2)) return 0; selftest_shot("servers-files-going"); shot = ui_srvfiles_test_close; go(11); return 0;
    case 11: if (!after(0.8)) return 0; if (!going) return fail("the transfer was over before the bar was seen"); selftest_shot("servers-files-bar"); shot = files_reopen; go(12); return 0;
    case 12: if (going || there < 0) return 0; shot = files_etc; go(13); return 0;
    case 13: if (there < 20 || !after(0.5)) return 0; files_send("app.env"); go(14); return 0;
    case 14: if (done != 4 || !after(0.8)) return 0; selftest_shot("servers-files-done"); shot = ui_srvfiles_test_close; go(15); return 0;
    case 15: {
        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
        m->project = M.projects[0].id;
        m->s1 = yb_strdup("mock-claude");
        m->s2 = yb_strdup("ycode ops: files-ui.json [{\"tool\":\"ssh_list\",\"args\":{\"host\":\"web-1\",\"path\":\"" FILES_THERE "\"}},"
                          "{\"tool\":\"ssh_upload\",\"args\":{\"host\":\"web-1\",\"from\":\"app.env\",\"path\":\"" FILES_THERE "/app.env\",\"overwrite\":true,\"why\":\"The new settings of the app.\"}},"
                          "{\"tool\":\"ssh_download\",\"args\":{\"host\":\"web-1\",\"path\":\"" FILES_THERE "/app.env\",\"to\":\"fetched.env\"}}]");
        yc_core_send(m);
        go(16);
        return 0;
    }
    case 16: if (!M.nthreads) return 0; ui_select_thread(M.threads[0]->id); go(17); return 0;
    case 17: if (!t || !t->ask_seq || !ui_ask_is_srv(t)) { asked = 0; return 0; } if (!asked) asked = yb_now(); if (yb_now() - asked < 1.2) return 0; selftest_shot("servers-files-ask");   /* (the card is in) */
         shot = exec_allow; go(18); return 0;
    case 18:
        if (t && t->ask_seq && ui_ask_is_srv(t) && after(1.0)) { shot = exec_allow; return 0; }   /* (the fetch, when it asks) */
        if (!t || ui_thread_busy(t) || !after(1.5)) return 0;
        own_says(t);
        selftest_shot("servers-files-agent"); go(22); return 0;
    case 22: {   /* the rows: a folder listed and a file sent there to the files' window, a file fetched to its tab */
        yc_own o;
        static int k;
        static const int tools[] = { YC_OWN_SSH_LIST, YC_OWN_SSH_UPLOAD, YC_OWN_SSH_DOWNLOAD };
        int went_files, went_logs, went_terms, went_tabs;
        if (!after(0.6)) return 0;
        ui_ownsrv_test_went(&went_files, &went_logs, &went_terms, &went_tabs);
        if (k > 0 && k < 3 && (strcmp(ui_srvfiles_test_path(), FILES_THERE) || there < 100)) return 0;
        if (k == 1) { selftest_shot("servers-files-went"); }
        ui_srvfiles_test_close();
        if (k == 3) {
            if (went_files != 2 || went_tabs != 1) return fail("where the rows go");
            selftest_shot("servers-files-tab");
            fprintf(stderr, "selftest: servers went files=%d tabs=%d\n", went_files, went_tabs);
            go(19);
            return 0;
        }
        ui_item *it = own_row(M.threads[0], tools[k], &o);
        if (!it) return fail("a file's own");
        ui_chat_reveal(M.threads[0], it->seq);
        ui_own_test_click(M.threads[0]->id, it->seq, false);
        k++;
        go(22);
        return 0;
    }
    case 19:
        if (!after(0.4)) return 0;
        fprintf(stderr, "selftest: servers files there=%d over=%d\n", before, done);
        if (done != 6) return fail("the agent's are not among them");
        ui_srvfiles_open("webone01");
        shot = files_many;
        go(20);
        return 0;
    case 20: {   /* a folder of ten thousand: the frame that takes them in, and those that show them */
        static double took;
        if (there < 10000) return 0;
        if (!took) { took = ui_frame_slowest(true) * 1000; return 0; }
        if (!after(1.0)) return 0;
        fprintf(stderr, "selftest: servers files many=%d listed_ms=%.1f shown_ms=%.1f\n", there, took, ui_frame_slowest(true) * 1000);
        selftest_shot("servers-files-many");
        go(21);
        return 0;
    }
    case 21: return after(0.4);
    }
    return 0;
}

int ui_servers_selftest(bool busy) {
    const char *mode = getenv("YCODE_SELFTEST_SERVERS");
    return !strcmp(mode, "lab") ? lab(busy) : !strcmp(mode, "term") ? term(busy) : !strcmp(mode, "exec") ? exec(busy) : !strcmp(mode, "env") ? env(busy) : !strcmp(mode, "files") ? files(busy) : !strcmp(mode, "plain") ? plain(busy) : many(busy);
}
