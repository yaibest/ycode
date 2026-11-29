#include "core/agent/acp.h"
#include "core/agent/jsonl.h"
#include "base/util.h"
#include "proto/msg.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "os/win32.h"
#endif

#define YC_STDERR_TAIL 4096

struct yc_rpc {
    uv_loop_t *loop;
    uv_process_t proc;
    uv_pipe_t in, out, err;
    uv_timer_t kill_timer;
    yc_rpc_handlers h;
    void *u;
    int64_t next_id;
    yc_jsonl lines;              /* stdout, framed into objects */
    char err_tail[YC_STDERR_TAIL];
    size_t err_len;
    int open_handles;
    bool exited, killing, out_closed, err_closed, reported, in_closed, bare;
    int64_t status;
#ifdef _WIN32
    HANDLE job;   /* every process the agent starts; closing it kills them all */
#endif
};

typedef struct { uv_write_t req; char *data; } write_req;

static void on_close(uv_handle_t *h) {
    yc_rpc *r = h->data;
    if (--r->open_handles == 0) {
#ifdef _WIN32
        if (r->job) CloseHandle(r->job);
#endif
        yc_jsonl_free(&r->lines);
        free(r);
    }
}

static void maybe_finish(yc_rpc *r) {
    if (r->reported || !r->exited || !r->out_closed || !r->err_closed) return;
    r->reported = true;
    char tail[YC_STDERR_TAIL + 1];
    memcpy(tail, r->err_tail, r->err_len);
    tail[r->err_len] = 0;
    if (r->h.on_exit) r->h.on_exit(r, r->status, tail, r->u);
    if (!r->in_closed) { r->in_closed = true; uv_close((uv_handle_t *)&r->in, on_close); }
    uv_close((uv_handle_t *)&r->out, on_close);
    uv_close((uv_handle_t *)&r->err, on_close);
    uv_close((uv_handle_t *)&r->proc, on_close);
    uv_close((uv_handle_t *)&r->kill_timer, on_close);
}

static void on_exit_cb(uv_process_t *p, int64_t status, int sig) {
    yc_rpc *r = p->data;
    r->exited = true;
    r->status = sig ? -sig : status;
    uv_timer_stop(&r->kill_timer);
    maybe_finish(r);
}

static void alloc_cb(uv_handle_t *h, size_t suggested, uv_buf_t *buf) {
    (void)h;
    buf->base = malloc(suggested);
    buf->len = buf->base ? suggested : 0;
}

static void on_object(void *u, yyjson_val *obj) {
    yc_rpc *r = u;
    if (r->h.on_message) r->h.on_message(r, obj, r->u);
}

static void on_stdout(uv_stream_t *s, ssize_t nread, const uv_buf_t *buf) {
    yc_rpc *r = s->data;
    if (nread > 0) {
        if (r->h.on_raw) r->h.on_raw(r, buf->base, (size_t)nread, r->u);
        if (!yc_jsonl_feed(&r->lines, buf->base, (size_t)nread)) yc_rpc_kill(r);
    } else if (nread < 0) {
        uv_read_stop(s);
        r->out_closed = true;
        maybe_finish(r);
    }
    free(buf->base);
}

static void on_stderr(uv_stream_t *s, ssize_t nread, const uv_buf_t *buf) {
    yc_rpc *r = s->data;
    if (nread > 0) {
        size_t n = (size_t)nread;
        if (r->h.on_raw) r->h.on_raw(r, buf->base, n, r->u);
        if (n >= YC_STDERR_TAIL) { memcpy(r->err_tail, buf->base + n - (YC_STDERR_TAIL - 1), YC_STDERR_TAIL - 1); r->err_len = YC_STDERR_TAIL - 1; }
        else {
            if (r->err_len + n >= YC_STDERR_TAIL) {
                size_t drop = r->err_len + n - (YC_STDERR_TAIL - 1);
                memmove(r->err_tail, r->err_tail + drop, r->err_len - drop);
                r->err_len -= drop;
            }
            memcpy(r->err_tail + r->err_len, buf->base, n);
            r->err_len += n;
        }
    } else if (nread < 0) {
        uv_read_stop(s);
        r->err_closed = true;
        maybe_finish(r);
    }
    free(buf->base);
}

yc_rpc *yc_rpc_spawn(uv_loop_t *loop, char **argv, const char *cwd, char **env, const yc_rpc_handlers *h, void *u, char **err) {
    yc_rpc *r = calloc(1, sizeof *r);
    r->loop = loop;
    r->h = *h;
    r->u = u;
    r->lines.on_object = on_object;
    r->lines.u = r;
    r->next_id = 1;
    uv_pipe_init(loop, &r->in, 0);
    uv_pipe_init(loop, &r->out, 0);
    uv_pipe_init(loop, &r->err, 0);
    uv_timer_init(loop, &r->kill_timer);
    r->in.data = r->out.data = r->err.data = r->proc.data = r->kill_timer.data = r;

    uv_stdio_container_t stdio[3];
    stdio[0].flags = UV_CREATE_PIPE | UV_READABLE_PIPE;
    stdio[0].data.stream = (uv_stream_t *)&r->in;
    stdio[1].flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE;
    stdio[1].data.stream = (uv_stream_t *)&r->out;
    stdio[2].flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE;
    stdio[2].data.stream = (uv_stream_t *)&r->err;

    uv_process_options_t o;
    memset(&o, 0, sizeof o);
    o.file = argv[0];
    o.args = argv;
    o.cwd = cwd;
    o.env = env;
    o.exit_cb = on_exit_cb;
    o.stdio_count = 3;
    o.stdio = stdio;
    /* its own process group (setsid on POSIX) so the whole tree can be ended */
    o.flags = UV_PROCESS_DETACHED | UV_PROCESS_WINDOWS_HIDE;
    int rc = uv_spawn(loop, &r->proc, &o);
    if (rc != 0) {
        if (err) *err = yc_t("core-start-failed", argv[0], uv_strerror(rc));

        /* the process handle must still be closed */
        r->open_handles = 5;
        uv_close((uv_handle_t *)&r->in, on_close);
        uv_close((uv_handle_t *)&r->out, on_close);
        uv_close((uv_handle_t *)&r->err, on_close);
        uv_close((uv_handle_t *)&r->proc, on_close);
        uv_close((uv_handle_t *)&r->kill_timer, on_close);
        return NULL;
    }
    r->open_handles = 5;
#ifdef _WIN32
    r->job = yc_kill_job();
    HANDLE ph = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, (DWORD)r->proc.pid);
    if (r->job && ph) AssignProcessToJobObject(r->job, ph);
    if (ph) CloseHandle(ph);
#endif
    uv_read_start((uv_stream_t *)&r->out, alloc_cb, on_stdout);
    uv_read_start((uv_stream_t *)&r->err, alloc_cb, on_stderr);
    return r;
}

void yc_rpc_set_user(yc_rpc *r, void *u) { r->u = u; }
void yc_rpc_set_bare(yc_rpc *r, bool bare) { r->bare = bare; }

static void on_written(uv_write_t *w, int status) {
    write_req *wr = (write_req *)w;
    free(wr->data);
    free(wr);
}

static void write_doc(yc_rpc *r, yyjson_mut_doc *doc) {
    if (r->exited || r->killing || r->in_closed) { yyjson_mut_doc_free(doc); return; }
    size_t len = 0;
    char *json = yyjson_mut_write(doc, 0, &len);
    yyjson_mut_doc_free(doc);
    if (!json) return;
    write_req *wr = calloc(1, sizeof *wr);
    wr->data = realloc(json, len + 1);
    wr->data[len] = '\n';
    uv_buf_t b = uv_buf_init(wr->data, (unsigned)(len + 1));
    if (uv_write(&wr->req, (uv_stream_t *)&r->in, &b, 1, on_written) != 0) { free(wr->data); free(wr); }
}

void yc_rpc_send(yc_rpc *r, yyjson_mut_doc *doc) { write_doc(r, doc); }

void yc_rpc_write_raw(yc_rpc *r, const char *text) {
    if (r->exited || r->killing || r->in_closed || !text || !*text) return;
    size_t len = strlen(text);
    write_req *wr = calloc(1, sizeof *wr);
    if (!wr) abort();
    wr->data = yc_strndup(text, len);
    uv_buf_t b = uv_buf_init(wr->data, (unsigned)len);
    if (uv_write(&wr->req, (uv_stream_t *)&r->in, &b, 1, on_written) != 0) { free(wr->data); free(wr); }
}

int64_t yc_rpc_request(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params) {
    int64_t id = r->next_id++;
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    if (!r->bare) yyjson_mut_obj_add_str(doc, root, "jsonrpc", "2.0");
    yyjson_mut_obj_add_int(doc, root, "id", id);
    yyjson_mut_obj_add_strcpy(doc, root, "method", method);
    if (params) yyjson_mut_obj_add_val(doc, root, "params", params);
    yyjson_mut_doc_set_root(doc, root);
    write_doc(r, doc);
    return id;
}

void yc_rpc_notify(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params) {
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    if (!r->bare) yyjson_mut_obj_add_str(doc, root, "jsonrpc", "2.0");
    yyjson_mut_obj_add_strcpy(doc, root, "method", method);
    if (params) yyjson_mut_obj_add_val(doc, root, "params", params);
    yyjson_mut_doc_set_root(doc, root);
    write_doc(r, doc);
}

void yc_rpc_respond(yc_rpc *r, const char *id_json, yyjson_mut_doc *doc, yyjson_mut_val *result) {
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    if (!r->bare) yyjson_mut_obj_add_str(doc, root, "jsonrpc", "2.0");
    yyjson_mut_obj_add_val(doc, root, "id", yyjson_mut_rawcpy(doc, id_json));
    yyjson_mut_obj_add_val(doc, root, "result", result ? result : yyjson_mut_null(doc));
    yyjson_mut_doc_set_root(doc, root);
    write_doc(r, doc);
}

void yc_rpc_respond_error(yc_rpc *r, const char *id_json, int code, const char *message) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    if (!r->bare) yyjson_mut_obj_add_str(doc, root, "jsonrpc", "2.0");
    yyjson_mut_obj_add_val(doc, root, "id", yyjson_mut_rawcpy(doc, id_json));
    yyjson_mut_val *e = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_int(doc, e, "code", code);
    yyjson_mut_obj_add_strcpy(doc, e, "message", message);
    yyjson_mut_obj_add_val(doc, root, "error", e);
    yyjson_mut_doc_set_root(doc, root);
    write_doc(r, doc);
}

static void kill_group(yc_rpc *r, int sig) {
#ifdef _WIN32
    if (r->job) TerminateJobObject(r->job, 1);
#else
    if (r->proc.pid > 0) kill(-r->proc.pid, sig);
#endif
    uv_process_kill(&r->proc, sig);
}

static void on_kill_timer(uv_timer_t *t) {
    yc_rpc *r = t->data;
    if (!r->exited) kill_group(r, SIGKILL);
}

void yc_rpc_kill(yc_rpc *r) {
    if (r->exited || r->killing) return;
    r->killing = true;
    if (!r->in_closed) { r->in_closed = true; uv_close((uv_handle_t *)&r->in, on_close); }   /* EOF on the agent's stdin */
    kill_group(r, SIGTERM);
    uv_timer_start(&r->kill_timer, on_kill_timer, 3000, 0);
}
