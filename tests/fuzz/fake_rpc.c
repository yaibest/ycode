#include "fake_rpc.h"
#include "core/agent/acp.h"
#include <stdlib.h>

#define FAKE_MAX 16

struct yc_rpc {
    yc_rpc_handlers h;
    void *u;
    int64_t next_id;
};

static yc_rpc *g_rpcs[FAKE_MAX];
static int g_n;

yc_rpc *yc_rpc_spawn(uv_loop_t *loop, char **argv, const char *cwd, char **env, const yc_rpc_handlers *h, void *u, char **err) {
    (void)loop; (void)argv; (void)cwd; (void)env;
    if (g_n == FAKE_MAX) { if (err) *err = NULL; return NULL; }
    yc_rpc *r = calloc(1, sizeof *r);
    r->h = *h;
    r->u = u;
    g_rpcs[g_n++] = r;
    return r;
}

int64_t yc_rpc_request(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params) {
    (void)method; (void)params;
    yyjson_mut_doc_free(doc);
    return ++r->next_id;
}

int64_t yc_rpc_request_by(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params, double seconds) {
    (void)seconds;
    return yc_rpc_request(r, method, doc, params);
}

void yc_rpc_expect(yc_rpc *r, const char *what, double seconds) { (void)r; (void)what; (void)seconds; }

void yc_rpc_notify(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params) { (void)r; (void)method; (void)params; yyjson_mut_doc_free(doc); }
void yc_rpc_respond(yc_rpc *r, const char *id_json, yyjson_mut_doc *doc, yyjson_mut_val *result) { (void)r; (void)id_json; (void)result; yyjson_mut_doc_free(doc); }
void yc_rpc_respond_error(yc_rpc *r, const char *id_json, int code, const char *message) { (void)r; (void)id_json; (void)code; (void)message; }
void yc_rpc_send(yc_rpc *r, yyjson_mut_doc *doc) { (void)r; yyjson_mut_doc_free(doc); }
void yc_rpc_kill(yc_rpc *r) { (void)r; }   /* the process "exits" in fake_rpc_exit_all */
void yc_rpc_write_raw(yc_rpc *r, const char *text) { (void)r; (void)text; }
void yc_rpc_set_user(yc_rpc *r, void *u) { r->u = u; }
void yc_rpc_set_bare(yc_rpc *r, bool bare) { (void)r; (void)bare; }

void fake_rpc_deliver(yyjson_val *obj) {
    if (!g_n) return;
    yc_rpc *r = g_rpcs[g_n - 1];
    if (r->h.on_message) r->h.on_message(r, obj, r->u);
}

void fake_rpc_exit_all(void) {
    /* newest first: exit handlers may start nothing new, but keep the order a real loop would likely have */
    while (g_n) {
        yc_rpc *r = g_rpcs[--g_n];
        if (r->h.on_exit) r->h.on_exit(r, 0, "", r->u);
        free(r);
    }
}
