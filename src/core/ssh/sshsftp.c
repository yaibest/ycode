/* A connection that speaks SFTP (ssh.h): `ssh -s <server> sftp` by sshrun.c, whose login and questions are as any other's.
 * Requests go out as they come (before the login: kept, sent once the server answered the greeting); an answer goes to
 * who asked, found by its number. An answer nobody asked for, or bytes that are not SFTP, end it. */
#include "core/ssh/ssh.h"
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t id; void (*got)(void *u, const yc_sftp_msg *m); void *u; } asked;

struct yc_sftp {
    yc_sshrun *run;
    yc_sftp_in in;
    yb_buf early;            /* asked for before it was up */
    asked v[YC_SFTP_ASKED];
    int n;
    uint32_t next;
    bool up, over_ok, ended, bad;
    void (*gone)(void *u, const yc_sferr *e);
    void *u;
};

void yc_sferr_of(yc_sferr *e, const yc_sftp_msg *m) {
    memset(e, 0, sizeof *e);
    e->code = m->type != YC_SFTP_STATUS ? YC_SF_SERVER : m->code == YC_SFTP_NO_FILE ? YC_SF_MISSING : m->code == YC_SFTP_DENIED ? YC_SF_DENIED : YC_SF_SERVER;
    if (m->type == YC_SFTP_STATUS) yb_clean_line(e->line, sizeof e->line, m->text.p, m->text.n, sizeof e->line - 1);
    if (e->line[0] && !yb_utf8_valid(e->line, strlen(e->line))) e->line[0] = 0;
}

char *yc_sferr_text(const yc_sferr *e) {
    const char *l = e->line[0] ? e->line : "?";
    switch (e->code) {
    case YC_SF_STOPPED: return yb_strdup(YB_T("core-srvf-stopped"));
    case YC_SF_LOGIN: switch (e->why) {
        case YC_SSH_DENIED: return yb_strdup(YB_T("core-srvf-login-denied"));
        case YC_SSH_HOSTKEY: return yb_strdup(YB_T("core-srvf-login-hostkey"));
        case YC_SSH_HOSTKEY_CHANGED: return yb_strdup(YB_T("core-srvf-login-changed"));
        case YC_SSH_NO_HOST: return yb_strdup(YB_T("core-srvf-login-no-host"));
        case YC_SSH_NO_ANSWER: return yb_strdup(YB_T("core-srvf-login-no-answer"));
        case YC_SSH_CANCELLED: return yb_strdup(YB_T("core-srvf-login-cancelled"));
        default: return e->line[0] == '\x01' ? yb_strdup(e->line) : yc_t("core-srvf-login", l, NULL);
    }
    case YC_SF_LOST: return yb_strdup(YB_T("core-srvf-lost"));
    case YC_SF_NO_SFTP: return e->line[0] ? yc_t("core-srvf-junk", l, NULL) : yb_strdup(YB_T("core-srvf-none"));
    case YC_SF_MISSING: return yb_strdup(YB_T("core-srvf-missing"));
    case YC_SF_DENIED: return yb_strdup(YB_T("core-srvf-denied"));
    case YC_SF_EXISTS: return yb_strdup(YB_T("core-srvf-exists"));
    case YC_SF_IS_DIR: return yb_strdup(YB_T("core-srvf-is-dir"));
    case YC_SF_NOT_DIR: return yb_strdup(YB_T("core-srvf-not-dir"));
    case YC_SF_NOT_FILE: return yb_strdup(YB_T("core-srvf-not-file"));
    case YC_SF_LARGE: return yb_strdup(YB_T("core-srvf-large"));
    case YC_SF_CHANGED: return yb_strdup(YB_T("core-srvf-changed"));
    case YC_SF_SIZE: return yb_strdup(YB_T("core-srvf-size"));
    case YC_SF_LOCAL: return e->line[0] == '\x01' ? yb_strdup(e->line) : yc_t("core-srvf-local", l, NULL);
    case YC_SF_STALLED: return yb_strdup(YB_T("core-srvf-stalled"));
    case YC_SF_BUSY: return yb_strdup(YB_T("core-srv-busy"));
    case YC_SF_NOT_EMPTY: return yb_strdup(YB_T("core-srvf-not-empty"));
    default: return yc_t("core-srvf-server", l, NULL);
    }
}

char *yc_sferr_agent(const yc_sferr *e) {
    const char *l = e->line[0] == '\x01' || e->line[0] == '\x0e' ? "" : e->line, *t = "It failed on the server";
    switch (e->code) {
    case YC_SF_STOPPED: return yb_strdup("Stopped.");
    case YC_SF_LOGIN:
        t = e->why == YC_SSH_DENIED ? "The login was not accepted" : e->why == YC_SSH_HOSTKEY ? "Its host key was not confirmed by the person"
          : e->why == YC_SSH_HOSTKEY_CHANGED ? "Its host key has changed: the person has to look at it in YCode's settings (Servers)"
          : e->why == YC_SSH_CANCELLED ? "The person did not answer what the connection asks (its password)" : "It could not be reached";
        break;
    case YC_SF_LOST: t = "The connection was lost"; break;
    case YC_SF_NO_SFTP: if (*l) return yb_printf("The login shell there prints text before the file transfer begins (\"%s\"), so files cannot be sent or fetched: its start-up files have to be silent when there is no terminal.", l);
        t = "That server offers no file transfer (SFTP)"; break;
    case YC_SF_MISSING: t = "There is no such file or folder there"; break;
    case YC_SF_DENIED: t = "No permission there (files are read and written as the login, never as root: send it to /tmp, then move it with ssh_exec and sudo)"; break;
    case YC_SF_EXISTS: t = "There is a file with that name already: say overwrite if it is to be replaced"; break;
    case YC_SF_IS_DIR: t = "That is a folder: give a file's path"; break;
    case YC_SF_NOT_DIR: t = "That is not a folder"; break;
    case YC_SF_NOT_FILE: t = "That is not a plain file"; break;
    case YC_SF_LARGE: t = "It is larger than 4 GB: not supported"; break;
    case YC_SF_CHANGED: t = "The file here changed after the person allowed it, or while it was sent: nothing was put in place. Try again"; break;
    case YC_SF_SIZE: t = "It did not arrive whole (its size differs), so nothing was put in place"; break;
    case YC_SF_LOCAL: t = "On this computer"; break;
    case YC_SF_STALLED: t = "Nothing moved for too long, so it was given up"; break;
    case YC_SF_BUSY: t = "Too many connections to servers are open: try again"; break;
    }
    return yb_printf("%s%s%s.", t, *l ? ": " : "", l);
}

static void sftp_free(yc_sftp *s) { yc_sftp_in_free(&s->in); yb_buf_free(&s->early); free(s); }

static void over(yc_sftp *s, int code, const char *line) {
    if (s->ended) return;
    s->ended = true;
    yc_sferr e = { .code = code };
    if (line) yb_snprintf(e.line, sizeof e.line, "%s", line);
    void (*gone)(void *, const yc_sferr *) = s->gone;
    if (s->run) yc_sshrun_stop(s->run);
    if (gone) gone(s->u, &e);
}

static bool packet(void *u, const char *p, size_t n) {
    yc_sftp *s = u;
    yc_sftp_msg m;
    if (!yc_sftp_read_msg(p, n, &m)) { s->bad = true; return false; }
    if (m.type == YC_SFTP_VERSION) {
        if (s->up) { s->bad = true; return false; }
        s->up = true;
        s->over_ok = yc_sftp_has_posix_rename(&m);
        if (s->early.len) yc_sshrun_write(s->run, s->early.p, s->early.len);
        yb_buf_free(&s->early);
        return true;
    }
    for (int i = 0; i < s->n; i++) {
        if (s->v[i].id != m.id) continue;
        asked a = s->v[i];
        s->v[i] = s->v[--s->n];
        a.got(a.u, &m);
        return !s->ended;
    }
    s->bad = true;
    return false;
}

static void on_out(void *u, const char *b, size_t n) {
    yc_sftp *s = u;
    if (s->ended) return;
    bool ok = yc_sftp_feed(&s->in, b, n, packet, s);
    if (!s->ended && (!ok || s->bad)) over(s, s->up ? YC_SF_SERVER : YC_SF_NO_SFTP, s->up ? NULL : s->in.junk);
}

static void on_err(void *u, const char *b, size_t n) { (void)u; (void)b; (void)n; }

static void on_done(void *u, const yc_sshend *e) {
    yc_sftp *s = u;
    s->run = NULL;
    if (!s->ended) {
        s->ended = true;
        yc_sferr x = { 0 };
        if (s->up) x.code = YC_SF_LOST;
        else if (e->why == YC_SSH_OK) x.code = YC_SF_NO_SFTP;   /* (logged in, and it ended: there is none) */
        else { x.code = YC_SF_LOGIN; x.why = e->why; yb_snprintf(x.line, sizeof x.line, "%s", e->line); }
        if (s->gone) s->gone(s->u, &x);
    }
    sftp_free(s);
}

yc_sftp *yc_sftp_start(const char *server, int64_t thread, const char *about, bool quiet, void (*gone)(void *, const yc_sferr *), void *u, const char **why) {
    static yb_buf hello;   /* (made once) */
    if (!hello.len) yc_sftp_put_init(&hello);
    yc_sftp *s = yb_calloc(1, sizeof *s);
    yc_sshrun_opts o = { .server = server, .subsystem = "sftp", .hello = hello.p, .nhello = hello.len, .seconds = 7 * 24 * 3600, .quiet = quiet, .thread = thread, .about = about, .out = on_out, .err = on_err, .done = on_done, .u = s };
    s->gone = gone;
    s->u = u;
    s->next = 1;
    s->run = yc_sshrun_start(&o, why);
    if (!s->run) { free(s); return NULL; }
    return s;
}

void yc_sftp_end(yc_sftp *s) {
    if (!s) return;
    s->gone = NULL;
    s->ended = true;
    if (s->run) yc_sshrun_stop(s->run);   /* (on_done frees it) */
}

uint32_t yc_sftp_next_id(yc_sftp *s) { return s->next++; }
bool yc_sftp_up(const yc_sftp *s) { return s->up; }
bool yc_sftp_renames_over(const yc_sftp *s) { return s->over_ok; }
bool yc_sftp_waits_person(const yc_sftp *s) { return s->run && yc_sshask_waiting(s->run); }
size_t yc_sftp_unsent(const yc_sftp *s) { return s->run ? yc_sshrun_unsent(s->run) : 0; }

void yc_sftp_ask(yc_sftp *s, yb_buf *b, uint32_t id, void (*got)(void *, const yc_sftp_msg *), void *u) {
    if (!s->ended) {
        if (s->n == YC_SFTP_ASKED) abort();
        s->v[s->n++] = (asked){ id, got, u };
        if (s->up) yc_sshrun_write(s->run, b->p, b->len);
        else yb_buf_append(&s->early, b->p, b->len);
    }
    yb_buf_free(b);
}
