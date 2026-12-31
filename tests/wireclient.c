/* A client that speaks frames (plan 09 step 0, "用帧说话的测试客户端"): what tests/run.sh drives a core with, as a
 * remote client would, with no window. Over a program's standard input and output (`--spawn cmd args...`: the SSH
 * bridge, or a fake ssh that runs it; the bridge's line found first, its token used) or a core's endpoint
 * (`--endpoint path --token t`, optionally `--bridge view|full` to say CMD_BRIDGE first, as the remote host's helper
 * will). Then the script on standard input, a step a line:
 *
 *   hello [name] [build] [lowest] [newest]   CMD_HELLO; waits for EV_HELLO, prints "hello <its s1>"
 *   send <KIND> [s1] [i1]                    a command (by its name, below)
 *   sendf <KIND> field=value ...             a command with its fields: project, thread, seq, i1..i3, s1..s4 (a value's
 *                                            "%20" a space; ver=@ the last bot's; project=@ the last EV_PROJECT's id, thread=@ the last EV_THREAD's,
 *                                            seq=@ the request the last EV_SUMMARY said waits)
 *   expect <KIND> [ms] [text]                waits for an event of that kind (s1 containing text); prints "got ..."
 *   expecti <KIND> <i1> [ms]                 waits for an event of that kind whose i1 is that
 *   none <KIND> <ms>                         fails if one comes within ms
 *   pause <ms>                               reads nothing for ms (a slow client)
 *   drain <ms>                               reads and drops for ms, printing how many of each kind came
 *
 * Exit 0 when every step passed, 1 at the first that did not (said on stderr). POSIX only (the self tests' hosts). */
#include "proto/bridgeline.h"
#include "proto/msg.h"
#include "proto/route.h"
#include "proto/wire.h"
#include "base/util.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static const struct { const char *name; int kind; } KINDS[] = {
    { "EV_HELLO", EV_HELLO }, { "EV_PONG", EV_PONG }, { "EV_TOAST", EV_TOAST }, { "EV_PROJECT", EV_PROJECT },
    { "EV_SETTINGS", EV_SETTINGS }, { "EV_THREAD", EV_THREAD }, { "EV_BYE", EV_BYE }, { "EV_RES", EV_RES },
    { "EV_ITEM", EV_ITEM }, { "EV_NOTIFIER", EV_NOTIFIER }, { "CMD_THREAD_SEEN", CMD_THREAD_SEEN }, { "CMD_PERMISSION", CMD_PERMISSION }, { "CMD_ENV", CMD_ENV }, { "CMD_DEVICE", CMD_DEVICE }, { "CMD_REMOTE", CMD_REMOTE }, { "EV_REMOTE_KEY", EV_REMOTE_KEY }, { "EV_ENVS", EV_ENVS }, { "CMD_UI_STATE_GET", CMD_UI_STATE_GET }, { "CMD_UI_STATE_SAVE", CMD_UI_STATE_SAVE }, { "EV_UI_STATE", EV_UI_STATE }, { "EV_APPEND", EV_APPEND }, { "EV_STATUS", EV_STATUS }, { "EV_SUMMARY", EV_SUMMARY },
    { "CMD_PING", CMD_PING }, { "CMD_QUIT", CMD_QUIT }, { "CMD_PROMPT", CMD_PROMPT }, { "CMD_ADD_PROJECT", CMD_ADD_PROJECT },
    { "CMD_RAISE", CMD_RAISE }, { "CMD_BYE", CMD_BYE }, { "CMD_UPDATE", CMD_UPDATE }, { "CMD_NEW_THREAD", CMD_NEW_THREAD },
    { "CMD_SETTINGS_SET", CMD_SETTINGS_SET }, { "CMD_BOT_CREATE", CMD_BOT_CREATE }, { "CMD_BOT_CHANNEL", CMD_BOT_CHANNEL }, { "EV_BOT", EV_BOT }, { "CMD_DESK_OPEN", CMD_DESK_OPEN },
    { "CMD_DESK", CMD_DESK }, { "EV_DESK", EV_DESK }, { "CMD_CANCEL", CMD_CANCEL }, { "CMD_DELETE_THREAD", CMD_DELETE_THREAD },
    { "CMD_SET_CONFIG", CMD_SET_CONFIG }, { "EV_THREAD_GONE", EV_THREAD_GONE }, { "CMD_SRV", CMD_SRV }, { "CMD_SRV_ANSWER", CMD_SRV_ANSWER },
    { "CMD_SRV_FILE", CMD_SRV_FILE }, { "EV_SRV_ASK", EV_SRV_ASK },
    { "CMD_GROUP", CMD_GROUP }, { "EV_GROUP_DONE", EV_GROUP_DONE },
};

static int kind_of(const char *name) {
    for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) if (!strcmp(KINDS[i].name, name)) return KINDS[i].kind;
    if (name[0] < '0' || name[0] > '9') { fprintf(stderr, "wireclient: no kind %s\n", name); exit(1); }
    return atoi(name);
}
static const char *name_of(int kind) {
    static char t[16];
    for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) if (KINDS[i].kind == kind) return KINDS[i].name;
    yb_snprintf(t, sizeof t, "%d", kind);
    return t;
}

static int rfd = -1, wfd = -1;
static char *rbuf;
static size_t rlen, rcap;
static char token[YC_BRIDGE_FIELD];

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void die(const char *what) { fprintf(stderr, "wireclient: %s\n", what); exit(1); }

static void put(yc_msg *m) {
    size_t n = 0;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    for (size_t at = 0; at < n; ) {
        ssize_t k = write(wfd, f + at, n - at);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) die("the core went (write)");
        at += (size_t)k;
    }
    free(f);
}

/* more bytes, up to ms; false at the end of the stream */
static bool fill(int ms) {
    struct pollfd p = { rfd, POLLIN, 0 };
    int r = poll(&p, 1, ms < 0 ? 0 : ms);
    if (r <= 0) return true;
    if (rcap - rlen < 65536) { rcap = rcap * 2 + 65536; rbuf = realloc(rbuf, rcap); if (!rbuf) abort(); }
    ssize_t k = read(rfd, rbuf + rlen, 65536);
    if (k <= 0) return false;
    rlen += (size_t)k;
    return true;
}

static uint64_t last_bot;                     /* the last EV_BOT's with its folder there (ver=@) */
static int64_t last_project, last_thread;   /* the ids the last EV_PROJECT and EV_THREAD named (sendf's "@") */
static int last_srv_ask;                      /* EV_SRV_ASK's number (seq=ask) */
static const struct { const char *name; int kind; } RKS[] = {   /* `sub`'s */
    { "desk", RK_DESK }, { "wtsummary", RK_WTSUMMARY }, { "servers", RK_SERVERS }, { "server", RK_SERVER }, { "sshconf", RK_SSHCONF }, { "sshaddr", RK_SSHADDR }, { "srvlog", RK_SRVLOG }, { "srvdir", RK_SRVDIR }, { "srvxfers", RK_SRVXFERS },
};
static int last_ask;                          /* the item of the last request an EV_SUMMARY said waits (seq=@) */

static int perm_answered = -1;                  /* the request `perm` took: not taken again */

static char *unescape(const char *v) {   /* "%20" a space, "%09" a tab, "%1f" a key's separator */
    char *o = malloc(strlen(v) + 1);
    if (!o) abort();
    size_t k = 0;
    for (const char *p = v; *p; p++) {
        if (p[0] == '%' && p[1] == '2' && p[2] == '0') { o[k++] = ' '; p += 2; }
        else if (p[0] == '%' && p[1] == '0' && p[2] == '9') { o[k++] = '\t'; p += 2; }
        else if (p[0] == '%' && p[1] == '1' && p[2] == 'f') { o[k++] = '\x1f'; p += 2; }
        else o[k++] = *p;
    }
    o[k] = 0;
    return o;
}

static yc_msg *next_event(double until) {
    for (;;) {
        yc_msg *m = NULL;
        size_t used = 0;
        int r = rlen ? yc_wire_decode(rbuf, rlen, &m, &used) : 0;
        if (r < 0) die("a malformed frame");
        if (r == 1) {
            memmove(rbuf, rbuf + used, rlen - used);
            rlen -= used;
            if (m->kind == EV_PROJECT) last_project = m->project;
            if (m->kind == EV_THREAD) last_thread = m->thread;
            if (m->kind == EV_BOT && m->project > 0) last_bot = m->ver;
            if (m->kind == EV_SUMMARY && m->i1 > 0) last_ask = m->seq;
            if (m->kind == EV_SRV_ASK && m->i2) { last_srv_ask = m->seq; printf("asked %d\n", m->i1); }
            return m;
        }
        double left = until - now_ms();
        if (left <= 0) return NULL;
        if (!fill((int)left)) die("the core went (end of stream)");
    }
}

static void spawn(char **argv) {
    int in[2], out[2];
    if (pipe(in) || pipe(out)) die("pipe");
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addclose(&fa, in[1]);
    posix_spawn_file_actions_addclose(&fa, out[0]);
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ)) die("cannot run the program");
    close(in[0]); close(out[1]);
    wfd = in[1];
    rfd = out[0];
    /* the bridge's line, after whatever came before it */
    double until = now_ms() + 20000;
    for (;;) {
        yc_bridge_hello h;
        size_t junk = 0, used = 0;
        int r = yc_bridge_find(rbuf ? rbuf : "", rlen, &h, &junk, &used);
        if (r < 0) die("no bridge line");
        if (r == 1) {
            printf("bridge build=%s machine=%s proto=%d..%d junk=%zu\n", h.build, h.machine, h.proto_min, h.proto_max, junk);
            yb_snprintf(token, sizeof token, "%s", h.token);
            memmove(rbuf, rbuf + used, rlen - used);
            rlen -= used;
            return;
        }
        if (now_ms() > until) die("no bridge line in time");
        if (!fill(200)) die("the program ended before its line");
    }
}

static void connect_endpoint(const char *path) {
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    yb_snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a)) die("cannot connect to the endpoint");
    rfd = wfd = s;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    const char *endpoint = NULL, *bridge = NULL;
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--endpoint") && i + 1 < argc) endpoint = argv[++i];
        else if (!strcmp(argv[i], "--token") && i + 1 < argc) yb_snprintf(token, sizeof token, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--bridge") && i + 1 < argc) bridge = argv[++i];
        else if (!strcmp(argv[i], "--spawn") && i + 1 < argc) { i++; break; }
        else die("usage: wireclient (--spawn cmd args... | --endpoint path --token t [--bridge view|full]) < script");
    }
    if (endpoint) {
        connect_endpoint(endpoint);
        if (bridge) {
            yc_msg *b = yc_msg_new(CMD_BRIDGE);
            b->s1 = yb_strdup(token);
            b->s2 = yb_strdup("npf");
            b->s3 = yb_strdup("SHA256:test-device");
            b->i1 = !strcmp(bridge, "view") ? YC_SCOPE_VIEW : YC_SCOPE_FULL;
            put(b);
        }
    } else if (i < argc) spawn(argv + i);
    else die("nothing to talk to");

    static char line[70000];
    int step = 0;
    while (fgets(line, sizeof line, stdin)) {
        step++;
        char *w[12] = { 0 };
        int nw = 0;
        for (char *t = strtok(line, " \t\r\n"); t && nw < 12; t = strtok(NULL, " \t\r\n")) w[nw++] = t;
        if (!nw || w[0][0] == '#') continue;
        if (!strcmp(w[0], "hello")) {
            yc_msg *h = yc_msg_new(CMD_HELLO);
            h->s1 = yb_strdup(token);
            h->s2 = yb_strdup(nw > 1 ? w[1] : "wireclient");
            h->s3 = nw > 2 ? yb_strdup(w[2]) : NULL;
            h->i3 = nw > 3 ? atoi(w[3]) : YC_PROTO_MIN;
            h->i1 = nw > 4 ? atoi(w[4]) : YC_PROTO_VERSION;
            h->i2 = (int)getpid();
            put(h);
            for (yc_msg *m; (m = next_event(now_ms() + 20000)); yc_msg_free(m))
                if (m->kind == EV_HELLO) { printf("hello i1=%d s1=%s\n", m->i1, m->s1 ? m->s1 : ""); fflush(stdout); yc_msg_free(m); goto next; }
            fprintf(stderr, "wireclient: step %d: no EV_HELLO\n", step);
            return 1;
        } else if (!strcmp(w[0], "send") && nw > 1) {
            yc_msg *m = yc_msg_new(kind_of(w[1]));
            m->s1 = nw > 2 ? yb_strdup(w[2]) : NULL;
            m->i1 = nw > 3 ? atoi(w[3]) : 0;
            put(m);
        } else if (!strcmp(w[0], "sendf") && nw > 1) {
            yc_msg *m = yc_msg_new(kind_of(w[1]));
            for (int k = 2; k < nw; k++) {
                char *eq = strchr(w[k], '=');
                if (!eq) continue;
                *eq = 0;
                char *v = unescape(eq + 1);
                const char *f = w[k];
                if (!strcmp(f, "project")) m->project = !strcmp(v, "@") ? last_project : atoll(v);
                else if (!strcmp(f, "thread")) m->thread = !strcmp(v, "@") ? last_thread : atoll(v);
                else if (!strcmp(f, "ver")) m->ver = !strcmp(v, "@") ? last_bot : (uint64_t)atoll(v);
                else if (!strcmp(f, "seq")) m->seq = !strcmp(v, "@") ? last_ask : !strcmp(v, "ask") ? last_srv_ask : atoi(v);
                else if (!strcmp(f, "i1")) m->i1 = atoi(v);
                else if (!strcmp(f, "i2")) m->i2 = atoi(v);
                else if (!strcmp(f, "i3")) m->i3 = atoi(v);
                else if (f[0] == 's' && f[1] >= '1' && f[1] <= '4' && !f[2]) { char **sl[4] = { &m->s1, &m->s2, &m->s3, &m->s4 }; free(*sl[f[1] - '1']); *sl[f[1] - '1'] = yb_strdup(v); }
                free(v);
            }
            put(m);
        } else if (!strcmp(w[0], "expect") && nw > 1) {
            int kind = kind_of(w[1]);
            double until = now_ms() + (nw > 2 ? atof(w[2]) : 10000);
            const char *text = nw > 3 ? w[3] : NULL;
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == kind && (!text || (m->s1 && strstr(m->s1, text)))) {
                    if (m->s1 || !m->s2) printf("got %s s1=%.2000s\n", name_of(kind), m->s1 ? m->s1 : "");
                    else printf("got %s s1= s2=%.2000s\n", name_of(kind), m->s2);   /* (a refusal: why) */
                    fflush(stdout);
                    yc_msg_free(m);
                    goto next;
                }
            fprintf(stderr, "wireclient: step %d: no %s%s%s\n", step, w[1], text ? " with " : "", text ? text : "");
            return 1;
        } else if (!strcmp(w[0], "expecti") && nw > 2) {
            int kind = kind_of(w[1]), want = atoi(w[2]);
            double until = now_ms() + (nw > 3 ? atof(w[3]) : 10000);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == kind && m->i1 == want) { printf("got %s i1=%d\n", name_of(kind), want); fflush(stdout); yc_msg_free(m); goto next; }
            fprintf(stderr, "wireclient: step %d: no %s with i1 %d\n", step, w[1], want);
            return 1;
        } else if (!strcmp(w[0], "sub") && nw > 1) {   /* a resource: sub <name> [path or -] [n] [id, @ the last EV_THREAD's] */
            yc_msg *m = yc_msg_new(CMD_SUB);
            for (size_t k = 0; k < sizeof RKS / sizeof *RKS; k++) if (!strcmp(RKS[k].name, w[1])) m->i1 = RKS[k].kind;
            if (nw > 2 && strcmp(w[2], "-")) m->s1 = unescape(w[2]);
            m->i2 = nw > 3 ? atoi(w[3]) : 0;
            if (nw > 4) m->thread = !strcmp(w[4], "@") ? last_thread : atoll(w[4]);
            put(m);
        } else if (!strcmp(w[0], "expectres") && nw > 3) {   /* expectres <name> <ms> <text in it>: a version of it that has the text */
            int rk = 0;
            for (size_t k = 0; k < sizeof RKS / sizeof *RKS; k++) if (!strcmp(RKS[k].name, w[1])) rk = RKS[k].kind;
            double until = now_ms() + atof(w[2]);
            char *text = unescape(w[3]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == EV_RES && m->i1 == rk && m->blob && strstr(m->blob, text)) {
                    printf("res %s %s\n", w[1], m->blob);
                    fflush(stdout);
                    yc_msg_free(m);
                    free(text);
                    goto next;
                }
            fprintf(stderr, "wireclient: step %d: no %s with %s\n", step, w[1], text);
            return 1;
        } else if (!strcmp(w[0], "ask") && nw > 2) {   /* ask <ms> <YC_SSH_ASK_*>: a server's question of that kind */
            double until = now_ms() + atof(w[1]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == EV_SRV_ASK && m->i2 && m->i1 == atoi(w[2])) {
                    printf("ask %d s2=%s s3=%s\n", m->i1, m->s2 ? m->s2 : "", m->s3 ? m->s3 : "");
                    fflush(stdout);
                    yc_msg_free(m);
                    goto next;
                }
            fprintf(stderr, "wireclient: step %d: no question of kind %s\n", step, w[2]);
            return 1;
        } else if (!strcmp(w[0], "perm") && nw > 1) {   /* perm <ms> [text]: a request that waits (EV_SUMMARY), its title or detail with the text */
            double until = now_ms() + atof(w[1]);
            char *text = nw > 2 ? unescape(w[2]) : NULL;
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == EV_SUMMARY && m->i1 > 0 && m->seq != perm_answered && (!text || (m->s1 && strstr(m->s1, text)) || (m->s3 && strstr(m->s3, text)))) {
                    last_thread = m->thread;
                    perm_answered = last_ask = m->seq;
                    printf("perm thread=%lld seq=%d s1=%s s2=%s s3=%s\n", (long long)m->thread, m->seq, m->s1 ? m->s1 : "", m->s2 ? m->s2 : "", m->s3 ? m->s3 : "");
                    fflush(stdout);
                    yc_msg_free(m);
                    free(text);
                    goto next;
                }
            fprintf(stderr, "wireclient: step %d: no request %s\n", step, text ? text : "");
            return 1;
        } else if (!strcmp(w[0], "noperm") && nw > 1) {   /* noperm <ms>: none new waits, or comes, in that time */
            double until = now_ms() + atof(w[1]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == EV_SUMMARY && m->i1 > 0 && m->seq != perm_answered) { fprintf(stderr, "wireclient: step %d: asked: %s\n", step, m->s1 ? m->s1 : ""); return 1; }
        } else if (!strcmp(w[0], "none") && nw > 2) {
            int kind = kind_of(w[1]);
            double until = now_ms() + atof(w[2]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == kind) { fprintf(stderr, "wireclient: step %d: %s came\n", step, w[1]); return 1; }
        } else if (!strcmp(w[0], "pause") && nw > 1) {
            usleep((useconds_t)(atof(w[1]) * 1000));
        } else if (!strcmp(w[0], "show") && nw > 1) {   /* (debugging a script) every event for ms, a line each */
            double until = now_ms() + atof(w[1]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                printf("ev %s thread=%lld seq=%d i1=%d i2=%d i3=%d s1=%.80s\n", name_of(m->kind), (long long)m->thread, m->seq, m->i1, m->i2, m->i3, m->s1 ? m->s1 : "");
            fflush(stdout);
        } else if (!strcmp(w[0], "drain") && nw > 1) {
            int counts[400] = { 0 };
            double until = now_ms() + atof(w[1]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m)) if (m->kind >= 0 && m->kind < 400) counts[m->kind]++;
            printf("drained");
            for (int k = 0; k < 400; k++) if (counts[k]) printf(" %s=%d", name_of(k), counts[k]);
            printf("\n");
            fflush(stdout);
        } else {
            fprintf(stderr, "wireclient: step %d: not a step: %s\n", step, w[0]);
            return 1;
        }
    next:;
    }
    return 0;
}
