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
 * srvlog.c    what was done on them (<data>/ssh/log.db), RK_SRVLOG
 * readonly.c  does a command only read (pure)
 * ownssh.c    the machines a command line reaches with ssh by itself (pure)
 * srvperm.c   may an agent do this on that server: seen, only reading, the server's level, asked of the person (SV7)
 * sshjob.c    an agent's commands: queued, run, their outputs kept, sudo's password, stopped (SV4, SV6)
 * sftp.c      SFTP's packets (pure)
 * sshsftp.c   a connection that speaks it (sshrun's subsystem): requests out, their answers to who asked
 * sshfile.c   files on a server: a folder listed (RK_SRVDIR), made, renamed, removed; one sent or fetched (RK_SRVXFERS)
 * srvtools.c  the tools an agent does it with (SV9; core/mcp/mcp.c offers them) */
#ifndef YC_SSH_H
#define YC_SSH_H

#include "core/core_internal.h"
#include "core/ssh/sftp.h"
#include "core/ssh/sshconf.h"
#include "core/ssh/sshwrap.h"
#include "proto/sshtext.h"

#define YC_SRV_MAX 512          /* servers; one more is refused, said so */
#define YC_SRV_RULES 64         /* "always allowed" commands of one; past it the oldest goes */
#define YC_SRV_PROJECTS 128     /* projects whose agents may use one; one more is refused */
#define YC_SRV_NOTE 2000        /* the note to the agent, bytes; longer is cut at a character */
#define YC_SRV_FIELD 200        /* a name's, a group's */
#define YC_SRV_OFF 1000         /* conversations one is turned off in; one more is only refused, not kept */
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
    int64_t *off; int noff;             /* the conversations it is turned off in (SV7) */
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
bool yc_srv_rule_add(yc_srv *s, const char *rule);    /* "always allow" this; false: not on this server */
bool yc_srv_off_add(yc_srv *s, int64_t thread);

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
    const char *hello; size_t nhello;   /* written to it as soon as it runs (a subsystem that waits to be spoken to); static data */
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
/* a question of our own about this run (sudo's password): answered (NULL: no) once, unless the run goes first */
bool yc_sshask_own(yc_sshrun *r, int kind, const char *text, bool again, void (*answered)(void *u, const char *answer, bool remember), void *u);

/* ---- sshsftp.c: one connection speaking SFTP ---- */

/* what went wrong with a file: a code, and words from outside for some (LOGIN: why is YC_SSH_*) */
enum { YC_SF_OK = 0, YC_SF_STOPPED, YC_SF_LOGIN, YC_SF_LOST, YC_SF_NO_SFTP, YC_SF_MISSING, YC_SF_DENIED, YC_SF_EXISTS, YC_SF_IS_DIR, YC_SF_NOT_DIR, YC_SF_NOT_FILE,
       YC_SF_LARGE, YC_SF_CHANGED, YC_SF_SIZE, YC_SF_SERVER, YC_SF_LOCAL, YC_SF_STALLED, YC_SF_BUSY, YC_SF_NOT_EMPTY };
typedef struct { int code, why; char line[300]; } yc_sferr;
char *yc_sferr_text(const yc_sferr *e);         /* for people: a core message (yc_t), malloc'd */
char *yc_sferr_agent(const yc_sferr *e);        /* for an agent: English, malloc'd */
void yc_sferr_of(yc_sferr *e, const yc_sftp_msg *status);   /* a STATUS that is not OK */

typedef struct yc_sftp yc_sftp;
#define YC_SFTP_ASKED 80      /* requests without an answer yet; a caller keeps to fewer (one more: the session is over, a bug) */
/* gone: it ended by itself (never after yc_sftp_end); what waited for an answer gets none. NULL: not started (*why) */
yc_sftp *yc_sftp_start(const char *server, int64_t thread, const char *about, bool quiet, void (*gone)(void *u, const yc_sferr *e), void *u, const char **why);
void yc_sftp_end(yc_sftp *s);                   /* nobody is told anything after it */
uint32_t yc_sftp_next_id(yc_sftp *s);
/* the packets in b (emptied), the last of them with this id: its answer to `got`. Before the login they wait */
void yc_sftp_ask(yc_sftp *s, yb_buf *b, uint32_t id, void (*got)(void *u, const yc_sftp_msg *m), void *u);
bool yc_sftp_up(const yc_sftp *s);
bool yc_sftp_renames_over(const yc_sftp *s);    /* it has posix-rename */
bool yc_sftp_waits_person(const yc_sftp *s);
size_t yc_sftp_unsent(const yc_sftp *s);

/* ---- sshfile.c ---- */

#define YC_SF_ENTRIES 10000               /* of a folder; how many more it has is said */
#define YC_SF_LINKS 256                   /* of its links, looked at whether they are folders; the rest shown as files */
#define YC_SF_BYTES ((uint64_t)4 << 30)   /* one file; a larger one is refused */
#define YC_SF_PATH 4096
#define YC_SF_SERVER_MAX 2                /* transfers running on one server, on all; the others wait */
#define YC_SF_ALL_MAX 6
#define YC_SF_QUEUE 256                   /* waiting; one more is refused */
#define YC_SF_KEPT 100                    /* ended ones in the list; the oldest goes */

typedef struct { char *name; int kind; uint64_t size; uint32_t mtime, mode; bool link; } yc_sfentry;   /* kind: YB_FS_* */
typedef struct {
    yc_sferr err;
    char *path;            /* as the server resolves it */
    yc_sfentry *e;         /* LIST: folders first, by name */
    int n, more;           /* more: past YC_SF_ENTRIES, or with a name that is not text */
} yc_sfanswer;             /* (the callback's only while it runs) */
typedef void (*yc_sfdone)(void *u, const yc_sfanswer *a);

/* one small thing on a server, over a connection kept a while for the next one (a person's: thread 0). `done` comes later,
 * once, unless _drop comes first */
enum { YC_SF_LIST = 1, YC_SF_MKDIR, YC_SF_RENAME, YC_SF_REMOVE };   /* REMOVE: a file, a link, an empty folder */
typedef struct yc_sfop yc_sfop;
yc_sfop *yc_sfop_start(int op, const char *server, int64_t thread, const char *path, const char *to, bool quiet, yc_sfdone done, void *u);
void yc_sfop_drop(yc_sfop *o);

typedef struct yc_xfer yc_xfer;
typedef struct {
    const char *server; int64_t thread;
    bool up, over;         /* over: replaces what is there */
    const char *remote, *local;
    const char *under;     /* an agent's: local stays inside this folder, links followed (checked again when it is opened); NULL any */
    uint64_t want_size; int64_t want_mtime;   /* an upload the person allowed: the file as it was then (want_mtime 0: any) */
    void (*done)(void *u, const yc_xfer *x);   /* once; NULL none */
    void *u;
} yc_xfer_opts;
int yc_xfer_new(const yc_xfer_opts *o, const char **why);   /* its number; 0: refused (*why a message id) */
void yc_xfer_stop(int id);
const yc_xfer *yc_xfer_get(int id);
bool yc_sf_inside(const char *path, const char *under, bool exists);   /* a pool task's: path (or, not there yet, its folder) in `under`, links followed */
typedef struct { int id, state; bool up; uint64_t size, bytes; double secs; const yc_sferr *err; const char *sum, *remote, *local, *left; } yc_xfer_info;
enum { YC_XFER_WAITING = 0, YC_XFER_RUNNING, YC_XFER_DONE, YC_XFER_FAILED, YC_XFER_STOPPED };
yc_xfer_info yc_xfer_tell(const yc_xfer *x);   /* sum: SHA-256 of what was sent or fetched, hex; left: a part of it still on the server, NULL none */
void yc_sshfile_open(void);                    /* at start: what a fetch cut off left on this disk goes */
void yc_sshfile_shutdown(void);

/* ---- sshjob.c ---- */

#define YC_JOB_SERVER_MAX 4                 /* running on one server; the next waits its turn (sshd's MaxStartups is 10) */
#define YC_JOB_MAX 16                       /* running on all of them; the next waits */
#define YC_JOB_OPEN 64                      /* asked, waiting or running; one more is refused */
#define YC_JOB_KEPT 64                      /* ended ones kept for ssh_output; the oldest goes */
#define YC_JOB_SECONDS 3600                 /* a job's life unless asked for longer (at most YC_JOB_SECONDS_MAX); past it stopped */
#define YC_JOB_SECONDS_MAX (6 * 3600)
#define YC_JOB_COMMAND (16u << 10)          /* a command's most bytes: longer cannot be shown whole to who allows it; refused */
#define YC_JOB_INPUT (8u << 10)             /* ssh_input's */
#define YC_JOB_HEAD (8u << 10)              /* of an output: its start and its end in memory, for the model */
#define YC_JOB_TAIL (24u << 10)
#define YC_JOB_FILE (8u << 20)              /* one output's file; the rest is not kept, said so */
#define YC_JOB_FILES (256u << 20)           /* all of them; the oldest go */
#define YC_JOB_PENDING (1u << 20)           /* not written yet: past it ssh is not read until it is */
#define YC_JOB_READ (32u << 10)             /* ssh_output's part */
#define YC_SUDO_KEEP 900.0                  /* a sudo password kept for one conversation and server, when the person says so */

enum { YC_JOB_NEW = 0, YC_JOB_ASKED, YC_JOB_QUEUED, YC_JOB_RUNNING, YC_JOB_DONE };
typedef struct yc_sshjob {
    struct yc_sshjob *next;
    int id, kind;                       /* YC_SRVLOG_EXEC, _INPUT; _LIST, _UPLOAD, _DOWNLOAD: text is the path there */
    int64_t thread; int turn;
    char server[24], *name;             /* its server, and what it was called then */
    char *text; size_t ntext;           /* the command, the input: what is shown to the person is what runs */
    char *cwd, *why;
    bool sudo, eof;
    int target;                         /* INPUT: the job it is for */
    char *local;                        /* UPLOAD, DOWNLOAD: the file here, inside the conversation's folder (under) */
    char *under;
    bool over, there;                   /* over: may replace; there: something would be (known for a DOWNLOAD only) */
    uint64_t fsize; int64_t fmtime;     /* UPLOAD: the file as it was when it was asked about */
    int xfer; yc_sfop *fop;             /* running: sshfile.c's */
    double seconds;
    int state, by, status, exit;        /* YC_JOB_*, YC_SRVLOG_BY_*, YC_SRVLOG_* once done */
    int item;                           /* its request in the conversation */
    int64_t log;
    char note[500];                     /* for the agent: why not, how it ended */
    double at, began, ended, awake;     /* awake: when it last had what it waits for from a person (its foreground time from there) */
    bool stopping, maybe_running;
    int entries;                        /* LIST: how many are there, those not listed too */
    bool asking;                        /* the person is asked for sudo's password now */
    int64_t bytes, given;               /* its output; as far as the agent was given it */
    char *head, *tail; size_t nhead, ntail;
    struct yc_jobio *io;
} yc_sshjob;

yc_sshjob *yc_sshjob_new(yc_thread *t, const yc_srv *s, int kind, const char *text, size_t n);   /* NULL: too many open */
yc_sshjob *yc_sshjob_get(int id);
void yc_sshjob_go(yc_sshjob *j, int by);              /* allowed: it runs when there is room */
void yc_sshjob_refuse(yc_sshjob *j, int status, int by, const char *note, const char *log_note);   /* over without having run */
void yc_sshjob_stop(yc_sshjob *j);                    /* running: also there; its end comes later */
void yc_sshjob_turn_ended(yc_thread *t, bool stopped);   /* what still asks is over; stopped by the person: what runs too */
void yc_sshjob_thread_gone(int64_t thread);
void yc_sshjob_server_changed(const char *id);        /* it is reached another way now, or gone: what was allowed for it is not any more */
void yc_sshjob_sudo_forget(const char *server);       /* NULL: every one */
void yc_sshjob_shutdown(void);
int yc_sshjob_running(void);
/* its output from byte `from` on, as text for the model: what is in memory of it, a line for what is left out; malloc'd */
char *yc_sshjob_text(const yc_sshjob *j, int64_t from);
/* the part at `at` (YC_JOB_READ at most), from its file if it has one: got later (never NULL), `end` where it stops */
void yc_sshjob_read(yc_sshjob *j, int64_t at, void (*got)(void *u, char *text, int64_t from, int64_t end), void *u);
char *yc_ssh_text(const char *b, size_t n);           /* any bytes as UTF-8 text without a NUL (what is not: "?"), malloc'd */

/* ---- srvperm.c: what an agent may do (SV7). The core asks, not the agent: its own permission mode, "YCode answers for me"
 * and a bot's automatic mode do not answer these ---- */

bool yc_srvperm_sees(const yc_thread *t, const yc_srv *s);
void yc_srvperm_withdraw(yc_thread *t, yc_sshjob *j);   /* its request goes (the agent stopped the job itself) */
bool yc_srvperm_token(const char *token);        /* an IT_PERMISSION's: one of these */
/* a file's (UPLOAD, DOWNLOAD): the one here looked at first, then as any (NEW until then) */
void yc_srvperm_begin(yc_thread *t, yc_sshjob *j);   /* the job runs, is refused, or its request is in the conversation */
void yc_srvperm_answer(yc_thread *t, const char *token, const char *option);   /* its answer (NULL: cancelled) */
char *yc_srv_rule_text(const char *command, const char *cwd);   /* as kept in the rules: "command" or "command \x1f folder"; NULL: it cannot be one */
/* a tool of ours in a conversation: "web-1 $ df -h" for its row, NULL not one (malloc'd) */
char *yc_srvtool_title(const char *title, const char *input);
/* an agent's own ssh, scp, sftp or rsync to a server here (SV11): the server it reaches, NULL none known */
yc_srv *yc_srvperm_own(const char *command);

/* ---- srvtools.c ---- */

typedef struct { int op, job, ticket; double began, until, limit; int64_t from; } yc_srvwait;   /* a call whose answer comes later */
bool yc_srvtools_offered(const yc_thread *t);         /* it sees a server: else the tools are not listed */
const char *yc_srvtools_list(void);                   /* ",{...},{...}": as tools/list has them */
bool yc_srvtool_is(const char *name);
/* a call by t: true: answered (*text malloc'd); false: held, asked again with _poll until that answers */
bool yc_srvtool_call(yc_thread *t, const char *name, yyjson_val *args, yc_srvwait *w, char **text, bool *error);
bool yc_srvtool_poll(yc_thread *t, yc_srvwait *w, char **text, bool *error);
/* plan 25 OT8: what a call is about onto its row (mcp/owncall.h): held, and again as it is answered; name NULL: held before */
void yc_srvtool_own(const yc_thread *t, const char *name, const yc_srvwait *w, unsigned own);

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
