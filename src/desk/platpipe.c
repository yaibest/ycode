/* The session process's pipe for the platform's config (desk.h, YC_DESK_PLATFORM_PIPE in proto/msg.h): the core offers the
 * "yremote" config it fetched, this checks who asks and what it is (platcfg.h) and writes it into the service's folder.
 * It is in the session process, as the grants' pipe is: the service itself parses nothing a person's process says.
 *
 * Any local user can connect, so: who it is comes first, once four bytes were read (Windows names a pipe's client only
 * after a read), an administrator's or the system's program as for the grants; one connection at a time, each PIPE_MS at
 * most, so one that says nothing does not keep the others out; at most YC_PLATFORM_MAX bytes. What it gives nobody: a
 * way in (the host lets in grants only, whichever platform its node is on). */
#include "desk/desk.h"
#include "desk/platcfg.h"
#include "base/util.h"
#include "proto/platform.h"
#include "yremote/os/ipc.h"
#include <uv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIPE_MS 5000   /* a connection's whole life */

static struct {
    const char *dir, *used;
    size_t nused;
    yr_ipc_listener *l;
    uv_thread_t t;
    uv_mutex_t lock;             /* done, stop */
    uv_cond_t cv;
    bool done, stop;
} P;

static void serve(void *u) {   /* (one connection; its reads and writes end when it is shut down) */
    yr_ipc *p = u;
    uint8_t h[4], r = YC_DESK_PF_REFUSED;
    if (yr_ipc_read(p, h, sizeof h) == 0) {
        size_t n = (size_t)h[0] | (size_t)h[1] << 8 | (size_t)h[2] << 16 | (size_t)h[3] << 24;
        if (!yr_ipc_peer_is_admin(p) && !yr_ipc_peer_ok(p))
            fprintf(stderr, "ycode desk session: a platform's config refused: not an administrator's program (pid %lu)\n", yr_ipc_peer_pid(p));
        else if (n && n <= YC_PLATFORM_MAX) {
            char *text = yb_malloc(n + 1);
            text[n] = 0;
            if (yr_ipc_read(p, text, n) == 0) {
                r = (uint8_t)yc_desk_platform_take(P.dir, P.used, P.nused, text, n);
                fprintf(stderr, "ycode desk session: the platform's config offered: %s\n", r == YC_DESK_PF_SAME ? "the one in use" : r == YC_DESK_PF_TAKEN ? "taken" : r == YC_DESK_PF_REFUSED ? "refused" : "not written");
            }
            free(text);
        }
        uint8_t end;
        if (yr_ipc_write(p, &r, 1) == 0) (void)yr_ipc_read(p, &end, 1);   /* (until it has read it: Windows drops what was not) */
    }
    uv_mutex_lock(&P.lock);
    P.done = true;
    uv_cond_signal(&P.cv);
    uv_mutex_unlock(&P.lock);
}

static void run(void *u) {
    (void)u;
    for (;;) {
        yr_ipc *p = yr_ipc_accept(P.l);
        if (!p) break;
        uv_thread_t t;
        uv_mutex_lock(&P.lock);
        P.done = false;
        if (P.stop || uv_thread_create(&t, serve, p) != 0) { uv_mutex_unlock(&P.lock); yr_ipc_close(p); continue; }
        uint64_t end = uv_hrtime() + (uint64_t)PIPE_MS * 1000000u;
        while (!P.done) {
            uint64_t now = uv_hrtime();
            if (P.stop || now >= end) break;
            uv_cond_timedwait(&P.cv, &P.lock, end - now);
        }
        uv_mutex_unlock(&P.lock);
        yr_ipc_shutdown(p);
        uv_thread_join(&t);
        yr_ipc_close(p);
    }
}

void yc_desk_platform_pipe_start(const char *pipe, const char *dir, const char *used, size_t nused) {
    char err[200] = "";
    P.dir = dir;
    P.used = used;
    P.nused = nused;
    P.l = yr_ipc_listen_users(pipe, err, sizeof err);
    if (!P.l) { fprintf(stderr, "ycode desk session: no pipe for the platform's config: %s\n", err); return; }
    uv_mutex_init(&P.lock);
    uv_cond_init(&P.cv);
    if (uv_thread_create(&P.t, run, NULL) != 0) { yr_ipc_listener_free(P.l); P.l = NULL; }
}

void yc_desk_platform_pipe_stop(void) {
    if (!P.l) return;
    uv_mutex_lock(&P.lock);
    P.stop = true;
    uv_cond_signal(&P.cv);
    uv_mutex_unlock(&P.lock);
    yr_ipc_listener_stop(P.l);
    uv_thread_join(&P.t);
    yr_ipc_listener_free(P.l);
    P.l = NULL;
}
