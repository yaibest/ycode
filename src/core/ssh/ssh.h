/* Servers over SSH (docs/design/remote/servers.md): what the files of core/ssh/ share. The loop's thread only, unless said.
 *
 * servers.c   the servers this machine knows (<data>/servers.json), RK_SERVERS, RK_SERVER, RK_SSHCONF, RK_SSHADDR, CMD_SRV;
 *             the passwords, in memory only; the "test the connection" of the settings page
 * sshconf.c   the names in ~/.ssh/config, what `ssh -G` says (pure, and the walk over the files: the pool)
 * sshwrap.c   a command as it is sent (pure)
 * sshrun.c    one ssh: its arguments, its process, its ends, its cancelling. The only way to a server: another ssh (a
 *             library) would take this file's place
 * sshask.c    ssh's questions (SSH_ASKPASS) and sudo's: answered from memory, or by the person (EV_SRV_ASK, CMD_SRV_ANSWER)
 * askpass.c   this program as the SSH_ASKPASS (the app's and ycoded's), and as what a terminal starts to become its ssh
 * srvlink.c   a window's link to a server (an environment "srv:<id>"): the arguments for its ssh, its questions here
 * srvlog.c    what was done on them (<data>/ssh/log.db), RK_SRVLOG */
#ifndef YC_SSH_H
#define YC_SSH_H

#include "core/core_internal.h"
#include "core/ssh/sshconf.h"
#include "core/ssh/sshwrap.h"
#include "proto/sshtext.h"

#define YC_SRV_MAX 512          /* servers; one more is refused, said so */
#define YC_SRV_RULES 64         /* "always allowed" commands of one; past it the oldest goes */
#define YC_SRV_PROJECTS 128     /* projects whose agents may use one; one more is refused */
#define YC_SRV_NOTE 2000        /* the note to the agent, bytes; longer is cut at a character */
#define YC_SRV_FIELD 200        /* a name's, a group's */
#define YC_SRV_PHRASES 32       /* keys whose passphrase is remembered; past it the oldest is forgotten */

/* ---- servers.c ---- */

typedef struct yc_srv {
    char id[24];
    char *name, *alias;                 /* alias: a Host of the ssh configuration ("": by hand, the fields below) */
    char *user, *host, *key, *jump;     /* jump: another server's id, "" none */
    char *group, *note;
    int port;                           /* 0: ssh's default */
    int auth, tag, level, own_ssh;      /* YC_SRV_AUTH_*, YC_SRV_TAG_*, YC_SRV_LEVEL_*, YC_SRV_OWN_* */
    bool sudo_ask, write_ask;
    char **rules; int nrules;
    int64_t *projects; int nprojects;
    int64_t last_at;                    /* last reached, Unix s */
    /* in memory only */
    char *password;                     /* zeroed when freed; never in a message, a log, a file */
    yc_ssh_g g; bool g_known;           /* what it resolves to, as of the last connection or look */
    char keyprint[160];                 /* its host key in known_hosts: "ED25519 SHA256:..."; "" none there */
    struct yc_srv_test {
        int state;                      /* YC_SRV_TEST_* */
        int why;                        /* YC_SSH_* */
        char line[300], print[128], os[160], who[YC_SSH_USER];
        int sudo;                       /* 0 not known, 1 none, 2 asks for a password, 3 free */
        int64_t at; int ms;
        struct yc_sshrun *run;
    } test;
} yc_srv;

void yc_srv_load(void);                 /* at start (a small file) */
void yc_srv_free(void);
yc_srv *yc_srv_get(const char *id);     /* NULL: not one (any more). Not kept: a change may free it */
int yc_srv_count(void);
yc_srv *yc_srv_at(int i);
void yc_srv_login(const yc_srv *s, char *out, size_t cap);   /* "deploy@10.0.3.12:2222", an alias as resolved when known */
void yc_srv_changed(const yc_srv *s);   /* its resources told again; NULL: only the list */
void yc_srv_save(void);
char *yc_srv_aliases(void);             /* RK_SSHCONF's extra: the configuration's names there, a line each */
void yc_srv_reached(yc_srv *s, const yc_ssh_g *g);   /* a login succeeded */
void yc_secret_set(char **dst, const char *s);       /* the old one zeroed; NULL: none */
void yc_srv_phrase_set(const char *path, const char *phrase);
const char *yc_srv_phrase(const char *path);

/* ---- sshrun.c ---- */

typedef struct yc_sshrun yc_sshrun;

typedef struct {
    int why;                /* YC_SSH_* (OK: the command's own exit below) */
    int exit;
    char line[300];         /* ssh's words for it (not translated), "" none */
    char print[128];        /* HOSTKEY_CHANGED: the new key's */
    bool maybe_running;     /* stopped, and the command there could not be shown to have ended */
    double ms;
} yc_sshend;

typedef struct {
    const char *server;             /* its id */
    const char *command;            /* wrapped here; NULL with a subsystem */
    size_t ncommand;
    const char *cwd;
    const char *subsystem;          /* "sftp" */
    double seconds;                 /* its deadline; 0: YC_SSH_SECONDS */
    bool quiet;                     /* never asks a person: a question memory cannot answer is refused */
    int64_t thread;                 /* for whom it asks, 0 the person */
    const char *about;              /* what the question's dialog says it is for (the command), NULL none */
    void (*out)(void *u, const char *b, size_t n);
    void (*err)(void *u, const char *b, size_t n);
    void (*up)(void *u);            /* logged in */
    void (*done)(void *u, const yc_sshend *e);   /* once, last; the run is gone after it */
    void *u;
} yc_sshrun_opts;

#define YC_SSH_SECONDS 60.0
#define YC_SSH_RUNS 32              /* at once, all servers (the jobs keep to fewer: SV4); one more is refused */

/* NULL: not started (*why a message id); else done comes later, never from inside this call */
yc_sshrun *yc_sshrun_start(const yc_sshrun_opts *o, const char **why);
bool yc_sshrun_write(yc_sshrun *r, const char *b, size_t n);   /* its standard input (copied); false: not running */
size_t yc_sshrun_unsent(const yc_sshrun *r);                   /* bytes written here and not taken by ssh yet */
void yc_sshrun_eof(yc_sshrun *r);
void yc_sshrun_read(yc_sshrun *r, bool on);                    /* back pressure: its output read or not */
void yc_sshrun_stop(yc_sshrun *r);                             /* the command there too (a second connection), then done */
void yc_sshrun_stop_server(const char *id);                    /* every one of it (removed, changed) */
void yc_sshrun_shutdown(void);                                 /* quitting: the processes ended, nothing waited for */
int yc_sshrun_count(void);
const char *yc_ssh_program(void);
/* the arguments that reach a server, before "--": options, then its target last (each malloc'd; free_list). NULL and *why
 * when it cannot be reached as it is set (its jump server gone). plain: a person's own terminal (SV13): their
 * configuration's forwarding stands */
char **yc_ssh_args(const yc_srv *s, bool plain, const char **why);
char **yc_ssh_env(const char *token);   /* the environment for ssh: the login shell's, and SSH_ASKPASS to this core */
char **yc_ssh_env_own(const char *token);   /* only what is ours of it (yc_ssh_list_free) */
void yc_ssh_list_free(char **a);

/* ---- a login whose ssh runs elsewhere (a terminal's PTY, a window's link), its questions answered here all the same ----
 * Resolved first, as any; then `ready` gets the arguments (yc_ssh_args', plain: options, the target last) and the
 * environment's own entries (yc_ssh_env_own's), both its own to free (yc_ssh_list_free). Not reached: argv NULL, `no` says why, and the
 * guest is gone. Its output given on (_out) is how a login is known to have been taken: then the password is kept. */
typedef void (*yc_guest_ready)(void *u, char **argv, char **env, const yc_sshend *no);
yc_sshrun *yc_sshguest_start(const char *server, const char *about, yc_guest_ready ready, void *u, const char **why);
void yc_sshguest_out(yc_sshrun *r, const char *b, size_t n);
void yc_sshguest_in(yc_sshrun *r);                               /* logged in (said by whoever sees it) */
void yc_sshguest_end(yc_sshrun *r, int status, yc_sshend *e);    /* its ssh ended (e: how, may be NULL); ready is not called any more */

/* sshask.c asks: the answer from memory for this run (NULL: a person's), and what a person answered */
yc_sshrun *yc_sshrun_of_token(const char *token);
const char *yc_sshrun_auto(yc_sshrun *r, const yc_ssh_ask *a);
void yc_sshrun_answered(yc_sshrun *r, const yc_ssh_ask *a, const char *answer, bool remember);
bool yc_sshrun_quiet(const yc_sshrun *r);
const char *yc_sshrun_server(const yc_sshrun *r);
int64_t yc_sshrun_thread(const yc_sshrun *r);
const char *yc_sshrun_about(const yc_sshrun *r);
bool yc_sshrun_again(const yc_sshrun *r, const yc_ssh_ask *a);   /* its answer before was not taken */

/* ---- sshask.c ---- */

#define YC_SRV_ASKS 16            /* questions open at once; one more is refused (its ssh fails) */
#define YC_SRV_ASK_SECONDS 100.0  /* a person's time to answer (sshd's own is 120 s from the connection) */

const char *yc_sshask_endpoint(void);    /* made on first use; NULL: it could not be */
void yc_sshask_run_gone(yc_sshrun *r);   /* its questions closed */
void yc_sshask_answer(int seq, bool ok, const char *answer, bool remember);   /* CMD_SRV_ANSWER */
void yc_sshask_greet(uint32_t client);   /* the open ones, to a window that just came */
void yc_sshask_shutdown(void);
int yc_sshask_open(void);
bool yc_sshask_waiting(const yc_sshrun *r);   /* a question of it is open: its deadline waits */

/* ---- srvlog.c ---- */

#define YC_SRVLOG_ROWS 100000         /* kept; the oldest go */
#define YC_SRVLOG_OUT_BYTES (256u << 20)   /* their outputs together; the oldest outputs go first, the rows stay */
#define YC_SRVLOG_HEAD (4u << 10)
#define YC_SRVLOG_TAIL (12u << 10)
#define YC_SRVLOG_TEXT (8u << 10)

typedef struct {
    const yc_srv *srv;
    int64_t thread;
    const char *thread_title;
    int turn, kind, by;
    bool sudo;
    const char *text, *cwd;
} yc_srvlog_row;
bool yc_srvlog_open(void);
void yc_srvlog_close(void);
int64_t yc_srvlog_begin(const yc_srvlog_row *r, int status);   /* 0: not written (then nothing is to be done either) */
void yc_srvlog_end(int64_t id, int status, int exit_status, double ms, int64_t bytes, const char *head, size_t nhead, const char *tail, size_t ntail, const char *note);

#endif
