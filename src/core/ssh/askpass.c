/* This program (`ycode`, `ycoded`) as ssh's SSH_ASKPASS (docs/design/remote/remote.md "SSH", servers.md SV5): ssh runs it
 * with its question as the only argument (a password, a key's passphrase, "continue connecting (yes/no/[fingerprint])?")
 * and reads the answer from its standard output; an exit status not 0 is "cancelled". The question goes to whoever runs
 * that ssh, over the local endpoint named in YCODE_ASKPASS (a socket only its user can open): a window's link
 * (ui/link_ssh.c) or a core (core/ssh/sshask.c), which says in YCODE_ASKPASS_RUN which of its connections it is, as
 *
 *   question: its length (u32, little endian) and its bytes ("\x01<run>\n" before them for a core's);
 *   answer: a byte (1 answered, 0 cancelled), its length, its bytes
 *
 * Nothing of it is kept or logged.
 *
 * And as the program a server's terminal starts (termhost.c): the PTY takes a shell and no arguments of its own, so it
 * starts this one with ssh and its arguments in YCODE_SSH_PTY (\x1f between), which it becomes. (Windows: this program
 * has no console to give on; PowerShell reads them there, termhost.c.) */
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#define ASK_MAX 4096   /* a question's or an answer's most bytes; longer is cut (a question) or refused (an answer) */

static struct {
    uv_pipe_t pipe;
    uv_connect_t conn;
    uv_write_t w;
    char out[4 + ASK_MAX];
    char in[1 + 4 + ASK_MAX];
    size_t nin;
    int rc;
} A;

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    *b = uv_buf_init(A.in + A.nin, (unsigned)(sizeof A.in - A.nin));
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)b;
    if (n < 0 || (n == 0 && A.nin == sizeof A.in)) { uv_close((uv_handle_t *)s, NULL); return; }
    A.nin += (size_t)n;
    if (A.nin < 5) return;
    uint32_t len = (uint32_t)(unsigned char)A.in[1] | (uint32_t)(unsigned char)A.in[2] << 8 | (uint32_t)(unsigned char)A.in[3] << 16 | (uint32_t)(unsigned char)A.in[4] << 24;
    if (len > ASK_MAX) { uv_close((uv_handle_t *)s, NULL); return; }
    if (A.nin < 5 + len) return;
    if (A.in[0] == 1) {
        fwrite(A.in + 5, 1, len, stdout);
        fputc('\n', stdout);
        fflush(stdout);
        A.rc = 0;
    }
    memset(A.in, 0, sizeof A.in);   /* (the answer goes no further) */
    uv_close((uv_handle_t *)s, NULL);
}

static void on_written(uv_write_t *w, int status) {
    (void)w;
    if (status < 0) { uv_close((uv_handle_t *)&A.pipe, NULL); return; }
    uv_read_start((uv_stream_t *)&A.pipe, on_alloc, on_read);
}

static void on_connect(uv_connect_t *c, int status) {
    (void)c;
    if (status < 0) { uv_close((uv_handle_t *)&A.pipe, NULL); return; }
    uv_buf_t b = uv_buf_init(A.out, (unsigned)(4 + ((unsigned char)A.out[0] | (unsigned char)A.out[1] << 8)));
    uv_write(&A.w, (uv_stream_t *)&A.pipe, &b, 1, on_written);
}

int yc_askpass_main(const char *endpoint, const char *question) {
    A.rc = 1;   /* cancelled unless answered */
    const char *run = getenv("YCODE_ASKPASS_RUN");
    size_t n = question ? strlen(question) : 0, k = 0;
    if (run && *run && strlen(run) <= 64) { A.out[4] = 1; memcpy(A.out + 5, run, strlen(run)); k = strlen(run) + 2; A.out[4 + k - 1] = '\n'; }
    if (n > ASK_MAX - k) n = yb_utf8_cut(question, n, ASK_MAX - k);
    if (n) memcpy(A.out + 4 + k, question, n);
    n += k;
    A.out[0] = (char)(n & 0xff); A.out[1] = (char)((n >> 8) & 0xff); A.out[2] = 0; A.out[3] = 0;
    uv_loop_t *loop = uv_default_loop();
    uv_pipe_init(loop, &A.pipe, 0);
    uv_pipe_connect(&A.conn, &A.pipe, endpoint, on_connect);
    uv_run(loop, UV_RUN_DEFAULT);
    return A.rc;
}

bool yc_sshpty_wanted(void) { const char *a = getenv("YCODE_SSH_PTY"); return a && *a; }

int yc_sshpty_main(void) {
#ifndef _WIN32
    char *line = yb_strdup(getenv("YCODE_SSH_PTY")), *argv[128];
    int n = 0;
    unsetenv("YCODE_SSH_PTY");   /* (ssh runs this program for its questions) */
    for (char *p = line; p && n < 127;) { char *e = strchr(p, '\x1f'); if (e) *e = 0; argv[n++] = p; p = e ? e + 1 : NULL; }
    argv[n] = NULL;
    execvp(argv[0], argv);
    perror(argv[0]);
#endif
    return 127;
}
