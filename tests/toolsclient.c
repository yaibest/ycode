/* The files and the ports of a remote environment with no window (docs/remote.md "文件和端口"): client/rtools.c, the window's
 * own part, over a connection as tests/wireclient.c makes one. `--spawn cmd args...` (the SSH bridge, or a fake ssh that
 * runs it) or `--endpoint path --token t --bridge view|full`. Then the script on standard input, a step a line (a
 * word's "%20" a space):
 *
 *   ls <folder>                   prints "ls <status>: name|name|..."
 *   put <what> <folder there>     starts a task; get <what there> <folder here>: the other way
 *   done [ms]                     waits for the last task's end, prints "task <state> why=<n> files=<n> bytes=<n>"
 *   part <bytes>                  waits until that much of the last task is moved
 *   port <i> <local> <there>      a rule; port <i> off: none
 *   wait <i> <state> [why] [ms]   waits until rule i is in that state, its last failed connection that why
 *   again [ms]                    the connection broken off, another one made after that long
 *   stats                         prints what was counted; sleep <ms>
 *
 * Exit 0 when every step passed. POSIX only. */
#include "base/util.h"
#include "client/rtools.h"
#include "proto/bridgeline.h"
#include "proto/route.h"
#include "proto/wire.h"
#include "yremote/base/ident.h"
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <uv.h>

extern char **environ;

static struct {
    char **spawn;
    const char *endpoint, *token;
    int scope;
    uv_mutex_t lock;             /* wfd, up, the last answer */
    int rfd, wfd;
    pid_t pid;
    bool up;
    uv_thread_t th;
    uv_sem_t greeted;
    yc_rtools *t;
    struct { uint32_t req; bool any; uint8_t status; char items[1u << 16]; } last;
} C;

static void die(const char *what) { fprintf(stderr, "toolsclient: %s\n", what); exit(1); }

static bool put(yc_msg *m) {   /* (C.lock held) */
    size_t n = 0;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    bool ok = f && C.wfd >= 0;
    for (size_t at = 0; ok && at < n;) {
        ssize_t k = write(C.wfd, f + at, n - at);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) ok = false; else at += (size_t)k;
    }
    free(f);
    return ok;
}

static bool c_send(void *u, yc_msg *m) {
    (void)u;
    uv_mutex_lock(&C.lock);
    bool ok = C.up ? put(m) : (yc_msg_free(m), false);
    uv_mutex_unlock(&C.lock);
    return ok;
}

static void c_fs(void *u, const yr_fs_reply *r) {
    (void)u;
    uv_mutex_lock(&C.lock);
    if (C.last.req != r->req) { C.last.req = r->req; C.last.items[0] = 0; }
    size_t at = 0, n = strlen(C.last.items);
    yr_fs_entry e;
    while (r->op == YR_FS_LIST && yr_fs_entry_next(r, &at, &e)) n += (size_t)yb_snprintf(C.last.items + n, sizeof C.last.items - n, "%.*s|", (int)e.name_len, e.name);
    C.last.status = r->status;
    C.last.any = !r->more && r->status != YR_FS_SLOW;
    uv_mutex_unlock(&C.lock);
}

static void on_frame(void *u, yc_msg *m) {
    (void)u;
    if (m->kind == EV_HELLO) {
        printf("hello can=%d %s\n", (m->seq & YC_CAP_TOOLS) != 0, m->s1 ? m->s1 : "");
        uv_mutex_lock(&C.lock);
        C.up = true;
        uv_mutex_unlock(&C.lock);
        yc_rtools_link(C.t, true, (m->seq & YC_CAP_TOOLS) != 0, m->s1 && strstr(m->s1, "\"scope\":1") ? (getenv("TOOLS_ASK_ANYWAY") ? YC_SCOPE_FULL : YC_SCOPE_VIEW) : YC_SCOPE_FULL);
        uv_sem_post(&C.greeted);
    } else if (m->kind == EV_TOOLS) yc_rtools_event(C.t, m);
    yc_msg_free(m);
}

static void hello(void) {
    yc_msg *m = yc_msg_new(CMD_HELLO);
    m->i1 = YC_PROTO_VERSION;
    m->s1 = yb_strdup(C.token ? C.token : "");
    m->s2 = yb_strdup("toolsclient");
    m->ver = YC_CAP_TOOLS;
    uv_mutex_lock(&C.lock);
    put(m);
    uv_mutex_unlock(&C.lock);
}

static void reader(void *u) {
    (void)u;
    static char buf[1u << 16];
    yc_wire_reader rd;
    memset(&rd, 0, sizeof rd);
    if (C.spawn) {   /* the bridge's line first, after whatever a shell says */
        static char head[YC_BRIDGE_JUNK_MAX];
        static yc_bridge_hello b;
        size_t n = 0, junk, used;
        while (yc_bridge_find(head, n, &b, &junk, &used) != 1) {   /* (a byte at a time: what follows it are frames) */
            ssize_t k = n < sizeof head ? read(C.rfd, head + n, 1) : 0;
            if (k <= 0) die("no bridge line");
            n++;
        }
        C.token = b.token;
        hello();
    }
    for (;;) {
        ssize_t k = read(C.rfd, buf, sizeof buf);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0 || !yc_wire_read(&rd, buf, (size_t)k, on_frame, NULL)) break;
    }
    free(rd.p);
    uv_mutex_lock(&C.lock);
    C.up = false;
    uv_mutex_unlock(&C.lock);
    yc_rtools_link(C.t, false, false, 0);
}

static void connect_(void) {
    if (C.spawn) {
        int in[2], out[2];
        if (pipe(in) || pipe(out)) die("pipe");
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, in[0], 0);
        posix_spawn_file_actions_adddup2(&fa, out[1], 1);
        for (int i = 0; i < 2; i++) { posix_spawn_file_actions_addclose(&fa, in[i]); posix_spawn_file_actions_addclose(&fa, out[i]); }
        if (posix_spawnp(&C.pid, C.spawn[0], &fa, NULL, C.spawn, environ)) die("cannot run it");
        posix_spawn_file_actions_destroy(&fa);
        close(in[0]); close(out[1]);
        C.wfd = in[1]; C.rfd = out[0];
    } else {
        struct sockaddr_un a;
        memset(&a, 0, sizeof a);
        a.sun_family = AF_UNIX;
        yb_snprintf(a.sun_path, sizeof a.sun_path, "%s", C.endpoint);
        C.wfd = C.rfd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (C.rfd < 0 || connect(C.rfd, (struct sockaddr *)&a, sizeof a)) die("no core there");
        yc_msg *m = yc_msg_new(CMD_BRIDGE);
        m->s1 = yb_strdup(C.token);
        m->i1 = C.scope;
        m->s2 = yb_strdup("npf");
        m->s3 = yb_strdup("key:toolsclient");
        put(m);
        hello();
    }
    if (uv_thread_create(&C.th, reader, NULL)) abort();
    uv_sem_wait(&C.greeted);
}

static void drop(void) {
    if (C.pid > 0) kill(C.pid, SIGKILL);
    shutdown(C.rfd, SHUT_RDWR);
    uv_thread_join(&C.th);
    if (C.pid > 0) waitpid(C.pid, NULL, 0);
    uv_mutex_lock(&C.lock);
    close(C.rfd);
    if (C.wfd != C.rfd) close(C.wfd);
    C.rfd = C.wfd = -1;
    C.pid = 0;
    uv_mutex_unlock(&C.lock);
}

static yr_task_info task_of(uint32_t id) {
    static yr_task_info l[YR_TASKS_KEEP];
    int n = yr_tasks_list(yr_tools_tasks(yc_rtools_engine(C.t)), l, YR_TASKS_KEEP);
    for (int i = 0; i < n; i++) if (l[i].id == id) return l[i];
    memset(&l[0], 0, sizeof l[0]);
    return l[0];
}

static void unspace(char *s) {
    char *o = s;
    for (; *s; s++) if (!strncmp(s, "%20", 3)) { *o++ = ' '; s += 2; } else *o++ = *s;
    *o = 0;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    static const yr_ident me = { "ycode-desk", "YCode", "dev.ycode.desk", "ycode", 1 };
    yr_ident_set(&me);
    C.rfd = C.wfd = -1;
    C.scope = YC_SCOPE_FULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--spawn") && i + 1 < argc) { C.spawn = argv + i + 1; break; }
        if (!strcmp(argv[i], "--endpoint") && i + 1 < argc) C.endpoint = argv[++i];
        else if (!strcmp(argv[i], "--token") && i + 1 < argc) C.token = argv[++i];
        else if (!strcmp(argv[i], "--bridge") && i + 1 < argc) C.scope = !strcmp(argv[++i], "view") ? YC_SCOPE_VIEW : YC_SCOPE_FULL;
    }
    if (!C.spawn && (!C.endpoint || !C.token)) die("--spawn cmd... or --endpoint path --token t");
    if (uv_mutex_init(&C.lock) || uv_sem_init(&C.greeted, 0)) abort();
    yc_rtools_cfg cfg = { .send = c_send, .fs = c_fs };
    C.t = yc_rtools_open(&cfg);
    yr_tools *t = yc_rtools_engine(C.t);
    connect_();
    char line[8192];
    uint32_t id = 0;
    int step = 0, rc = 0;
    while (!rc && fgets(line, sizeof line, stdin)) {
        char *w[6] = { "", "", "", "", "", "" };
        int nw = 0;
        for (char *p = strtok(line, " \r\n"); p && nw < 6; p = strtok(NULL, " \r\n")) { unspace(p); w[nw++] = p; }
        if (!nw || w[0][0] == '#') continue;
        step++;
        bool ok = true;
        if (!strcmp(w[0], "ls")) {
            uint32_t r = yr_tools_fs(t, YR_FS_LIST, w[1], NULL);
            ok = false;
            for (int i = 0; i < 2000 && !ok; i++) {
                uv_mutex_lock(&C.lock);
                if (C.last.req == r && C.last.any) { ok = true; printf("ls %d: %s\n", C.last.status, C.last.items); }
                uv_mutex_unlock(&C.lock);
                if (!ok) uv_sleep(5);
            }
        } else if (!strcmp(w[0], "put") || !strcmp(w[0], "get")) {
            const char *v[1] = { w[1] };
            id = w[0][0] == 'p' ? yr_tools_put(t, v, 1, w[2]) : yr_tools_get(t, v, 1, w[2]);
            ok = id != 0;
        } else if (!strcmp(w[0], "done")) {
            int ms = atoi(w[1]) ? atoi(w[1]) : 30000;
            yr_task_info k;
            for (int i = 0; (k = task_of(id)).state < YR_TK_DONE && i < ms; i += 5) uv_sleep(5);
            printf("task %s why=%d files=%u bytes=%llu\n", k.state == YR_TK_DONE ? "done" : k.state == YR_TK_FAILED ? "failed" : k.state == YR_TK_STOPPED ? "stopped" : "going", k.why, k.files, (unsigned long long)k.bytes);
            ok = k.state >= YR_TK_DONE;
        } else if (!strcmp(w[0], "part")) {
            for (int i = 0; task_of(id).bytes < strtoull(w[1], NULL, 10) && i < 30000; i += 2) uv_sleep(2);
            ok = task_of(id).state < YR_TK_DONE && task_of(id).bytes >= strtoull(w[1], NULL, 10);
        } else if (!strcmp(w[0], "port")) {
            yr_fwd_rule r = { .on = true, .local = (uint16_t)atoi(w[2]), .port = (uint16_t)atoi(w[3]), .host = "localhost" };
            ok = yr_tools_fwd_set(t, atoi(w[1]), strcmp(w[2], "off") ? &r : NULL);
        } else if (!strcmp(w[0], "wait")) {
            int i = atoi(w[1]), ms = atoi(w[4]) ? atoi(w[4]) : 10000;
            yr_fwd_looks l;
            ok = false;
            for (int k = 0; k < ms && !ok; k += 5) { ok = yr_tools_fwd_look(t, &l) && l.r[i].state == atoi(w[2]) && (!w[3][0] || l.r[i].why == atoi(w[3])); if (!ok) uv_sleep(5); }
            printf("port %d state=%d why=%d refused=%d bytes=%llu\n", i, l.r[i].state, l.r[i].why, l.refused, (unsigned long long)l.r[i].bytes);
        } else if (!strcmp(w[0], "again")) {
            drop();
            uv_sleep((unsigned)atoi(w[1]));
            connect_();
        } else if (!strcmp(w[0], "sleep")) uv_sleep((unsigned)atoi(w[1]));
        else if (!strcmp(w[0], "stats")) {
            yc_rtools_stats s;
            yc_rtools_get_stats(C.t, &s);
            printf("stats opened=%lu refused=%lu in=%llu out=%llu pings=%lu rtt=%d window=%u\n", s.opened, s.refused, (unsigned long long)s.in, (unsigned long long)s.out, s.pings, s.rtt, s.win);
        } else die("no such step");
        fflush(stdout);
        if (!ok) { fprintf(stderr, "toolsclient: step %d (%s) failed\n", step, w[0]); rc = 1; }
    }
    yc_rtools_close(C.t);
    if (C.pid > 0) kill(C.pid, SIGTERM);
    _exit(rc);
}
