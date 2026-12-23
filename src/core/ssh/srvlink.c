/* A window's link to a server of the list (plan 22 SV15; ui/link_ssh.c): an environment whose route is "srv:<server>".
 * The window runs the ssh, as for any SSH environment; before each connection it asks here (CMD_SRV_LINK BEGIN) for the
 * arguments and the askpass entries of that one (sshrun.c's guest), so a server's address, key and jump server are
 * always the list's, its questions come to this core, and a password never goes to the window. The window then says when
 * it is in (IN: the password is kept, the record begun) and how it ended (END). At most one a client: it has one remote
 * link (proto/link.c), and a new BEGIN takes the place of the one before. */
#include "core/ssh/ssh.h"
#include "proto/route.h"

static struct srv_link {
    yc_sshrun *run;             /* NULL: none */
    int seq;                    /* the window's number for it */
    char server[24];
    int64_t log; double since;
} links[YC_CLIENTS + 1];      /* by the client's id, from 1 */

static void over(int c, int status, const char *words) {
    struct srv_link *l = &links[c];
    if (!l->run) return;
    if (words && *words) yc_sshguest_out(l->run, words, strlen(words));   /* (ssh's last words: why) */
    yc_sshend e;
    yc_sshguest_end(l->run, status, &e);
    if (l->log) yc_srvlog_end(l->log, status == 0 || e.why == YC_SSH_OK ? YC_SRVLOG_DONE : YC_SRVLOG_FAILED, 0, (yb_now() - l->since) * 1000.0, 0, NULL, 0, NULL, 0, e.why == YC_SSH_OK ? NULL : e.line);
    memset(l, 0, sizeof *l);
}

/* seq's answer: the arguments and the environment's own entries, \x1f between; or why not (a YC_SSH_*, ssh's line or a message id) */
static void say_to(int c, int seq, char **argv, char **env, int why, const char *line) {
    yc_msg *m = yc_msg_new(EV_SRV_LINK);
    m->to = yc_client_bit((uint32_t)c);
    m->seq = seq;
    m->i1 = argv != NULL;
    m->i2 = why;
    if (argv) {
        yb_buf a = { 0 }, e = { 0 };
        for (int i = 0; argv[i]; i++) { if (i) yb_buf_append(&a, "\x1f", 1); yb_buf_append(&a, argv[i], strlen(argv[i])); }
        for (int i = 0; env[i]; i++) { if (i) yb_buf_append(&e, "\x1f", 1); yb_buf_append(&e, env[i], strlen(env[i])); }
        yb_buf_append(&a, "", 1);
        yb_buf_append(&e, "", 1);
        m->s1 = a.p;
        m->s2 = e.p;
    } else m->s1 = line && *line ? yb_strdup(line) : NULL;
    yc_emit(m);
}

static void ready(void *u, char **argv, char **env, const yc_sshend *no) {
    int c = (int)(intptr_t)u;
    struct srv_link *l = &links[c];   /* (one replaced is ended, and an ended guest is not called: it is this one's) */
    if (argv) say_to(c, l->seq, argv, env, 0, NULL);
    else {
        say_to(c, l->seq, NULL, NULL, no->why, no->line);
        memset(l, 0, sizeof *l);   /* (the guest is gone) */
    }
    yc_ssh_list_free(argv);
    yc_ssh_list_free(env);
}

void yc_srvlink_command(int client, int op, int seq, const char *s, int status) {
    if (client < 1 || client > YC_CLIENTS) return;
    struct srv_link *l = &links[client];
    if (op == YC_SRV_LINK_BEGIN) {
        over(client, 0, NULL);
        const char *why = NULL;
        yc_sshrun *r = yc_sshguest_start(s ? s : "", NULL, ready, (void *)(intptr_t)client, &why);   /* (ready: later, never from inside) */
        if (!r) { say_to(client, seq, NULL, NULL, YC_SSH_FAILED, why); return; }
        l->run = r;
        l->seq = seq;
        yb_snprintf(l->server, sizeof l->server, "%s", s);
    } else if (!l->run || l->seq != seq) {}   /* (an earlier one's) */
    else if (op == YC_SRV_LINK_IN && !l->log) {   /* only one that got in is a line: a machine away for a night is tried again hundreds of times */
        yc_sshguest_in(l->run);
        const yc_srv *srv = yc_srv_get(l->server);
        l->since = yb_now();
        if (srv) l->log = yc_srvlog_begin(&(yc_srvlog_row){ .srv = srv, .kind = YC_SRVLOG_LINK, .by = YC_SRVLOG_BY_PERSON, .text = "" }, YC_SRVLOG_RUNNING);
    } else if (op == YC_SRV_LINK_END) over(client, status, s);
}

void yc_srvlink_client_gone(int client) { if (client >= 1 && client <= YC_CLIENTS) over(client, 0, NULL); }
