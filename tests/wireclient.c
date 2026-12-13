/* A client that speaks frames (plan 09 step 0, "用帧说话的测试客户端"): what tests/run.sh drives a core with, as a
 * remote client would, with no window. Over a program's standard input and output (`--spawn cmd args...`: the SSH
 * bridge, or a fake ssh that runs it; the bridge's line found first, its token used) or a core's endpoint
 * (`--endpoint path --token t`, optionally `--bridge view|full` to say CMD_BRIDGE first, as the remote host's helper
 * will). Then the script on standard input, a step a line:
 *
 *   hello [name] [build] [lowest] [newest]   CMD_HELLO; waits for EV_HELLO, prints "hello <its s1>"
 *   send <KIND> [s1] [i1]                    a command (by its name, below)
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
    { "EV_ITEM", EV_ITEM }, { "EV_NOTIFIER", EV_NOTIFIER }, { "CMD_THREAD_SEEN", CMD_THREAD_SEEN }, { "EV_APPEND", EV_APPEND }, { "EV_STATUS", EV_STATUS }, { "EV_SUMMARY", EV_SUMMARY },
    { "CMD_PING", CMD_PING }, { "CMD_QUIT", CMD_QUIT }, { "CMD_PROMPT", CMD_PROMPT }, { "CMD_ADD_PROJECT", CMD_ADD_PROJECT },
    { "CMD_RAISE", CMD_RAISE }, { "CMD_BYE", CMD_BYE }, { "CMD_UPDATE", CMD_UPDATE }, { "CMD_NEW_THREAD", CMD_NEW_THREAD },
};

static int kind_of(const char *name) {
    for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) if (!strcmp(KINDS[i].name, name)) return KINDS[i].kind;
    return atoi(name);
}
static const char *name_of(int kind) {
    static char t[16];
    for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) if (KINDS[i].kind == kind) return KINDS[i].name;
    yc_snprintf(t, sizeof t, "%d", kind);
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

static yc_msg *next_event(double until) {
    for (;;) {
        yc_msg *m = NULL;
        size_t used = 0;
        int r = rlen ? yc_wire_decode(rbuf, rlen, &m, &used) : 0;
        if (r < 0) die("a malformed frame");
        if (r == 1) { memmove(rbuf, rbuf + used, rlen - used); rlen -= used; return m; }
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
            yc_snprintf(token, sizeof token, "%s", h.token);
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
    yc_snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a)) die("cannot connect to the endpoint");
    rfd = wfd = s;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    const char *endpoint = NULL, *bridge = NULL;
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--endpoint") && i + 1 < argc) endpoint = argv[++i];
        else if (!strcmp(argv[i], "--token") && i + 1 < argc) yc_snprintf(token, sizeof token, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--bridge") && i + 1 < argc) bridge = argv[++i];
        else if (!strcmp(argv[i], "--spawn") && i + 1 < argc) { i++; break; }
        else die("usage: wireclient (--spawn cmd args... | --endpoint path --token t [--bridge view|full]) < script");
    }
    if (endpoint) {
        connect_endpoint(endpoint);
        if (bridge) {
            yc_msg *b = yc_msg_new(CMD_BRIDGE);
            b->s1 = yc_strdup(token);
            b->s2 = yc_strdup("npf");
            b->s3 = yc_strdup("SHA256:test-device");
            b->i1 = !strcmp(bridge, "view") ? YC_SCOPE_VIEW : YC_SCOPE_FULL;
            put(b);
        }
    } else if (i < argc) spawn(argv + i);
    else die("nothing to talk to");

    char line[1024];
    int step = 0;
    while (fgets(line, sizeof line, stdin)) {
        step++;
        char *w[6] = { 0 };
        int nw = 0;
        for (char *t = strtok(line, " \t\r\n"); t && nw < 6; t = strtok(NULL, " \t\r\n")) w[nw++] = t;
        if (!nw || w[0][0] == '#') continue;
        if (!strcmp(w[0], "hello")) {
            yc_msg *h = yc_msg_new(CMD_HELLO);
            h->s1 = yc_strdup(token);
            h->s2 = yc_strdup(nw > 1 ? w[1] : "wireclient");
            h->s3 = nw > 2 ? yc_strdup(w[2]) : NULL;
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
            m->s1 = nw > 2 ? yc_strdup(w[2]) : NULL;
            m->i1 = nw > 3 ? atoi(w[3]) : 0;
            put(m);
        } else if (!strcmp(w[0], "expect") && nw > 1) {
            int kind = kind_of(w[1]);
            double until = now_ms() + (nw > 2 ? atof(w[2]) : 10000);
            const char *text = nw > 3 ? w[3] : NULL;
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == kind && (!text || (m->s1 && strstr(m->s1, text)))) {
                    printf("got %s s1=%.200s\n", name_of(kind), m->s1 ? m->s1 : "");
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
        } else if (!strcmp(w[0], "none") && nw > 2) {
            int kind = kind_of(w[1]);
            double until = now_ms() + atof(w[2]);
            for (yc_msg *m; (m = next_event(until)); yc_msg_free(m))
                if (m->kind == kind) { fprintf(stderr, "wireclient: step %d: %s came\n", step, w[1]); return 1; }
        } else if (!strcmp(w[0], "pause") && nw > 1) {
            usleep((useconds_t)(atof(w[1]) * 1000));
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
