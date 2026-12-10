/* The terminal's input (os/pty.h, C2): a program that does not read never makes a write wait; what does
 * not fit in the queue (YC_PTY_INPUT_MAX) is refused whole. POSIX only. */
#include "unit.h"
#include "base/util.h"
#include "os/env.h"
#include "os/pty.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#ifndef _WIN32
static void on_data(yc_pty *p, const char *data, size_t len, void *u) { (void)p; (void)data; (void)len; (void)u; }
static void on_exit_cb(yc_pty *p, int status, void *u) { (void)p; (void)status; (void)u; }
static const yc_pty_handlers H = { on_data, on_exit_cb };
static void close_left(uv_handle_t *h, void *u) { (void)u; if (!uv_is_closing(h)) uv_close(h, NULL); }
#endif

void test_pty(void) {
#ifndef _WIN32
    uv_loop_t loop;
    uv_loop_init(&loop);
    char *env[] = { "PATH=/usr/bin:/bin", "TERM=xterm-256color", NULL };
    char *err = NULL;
    /* stty -icanon: no line limit; the program sleeps, reading nothing */
    yc_pty *p = yc_pty_open(&loop, "/", env, NULL, NULL, "stty raw -echo; sleep 5", 80, 24, &H, NULL, &err);
    CHECK(p != NULL);
    free(err);
    if (p) {
        uv_run(&loop, UV_RUN_NOWAIT);
        uv_sleep(300);   /* stty done: the terminal takes what its buffer holds, then no more */
        static char chunk[64 * 1024];
        memset(chunk, 'x', sizeof chunk);
        double t0 = yc_now();
        int taken = 0, refused = 0;
        for (int i = 0; i < 32; i++) {   /* 2 MB: about 1 MB waits, the rest is refused */
            if (yc_pty_write(p, chunk, sizeof chunk)) taken++; else refused++;
        }
        double took = yc_now() - t0;
        CHECK(took < 0.5);   /* never waited for the program */
        CHECK(taken >= 16 && taken < 32 && refused > 0);
        CHECK(yc_pty_write(p, "", 0));   /* nothing: always fine */
        yc_pty_close(p);
        uv_run(&loop, UV_RUN_NOWAIT);
    }
    /* the hung-up shell is reaped on a timer: up to 3 s, then whatever is left closed, so the loop can be */
    for (int i = 0; i < 300 && uv_loop_alive(&loop); i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(10); }
    uv_walk(&loop, close_left, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);
    CHECK(uv_loop_close(&loop) == 0);
#endif
}
