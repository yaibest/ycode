#include "fake_rpc.h"
#include "rpc/acp.h"
#include <stdlib.h>

#define FAKE_MAX 16

struct ya_rpc {
    ya_rpc_handlers h;
    void *u;
    int64_t next_id;
};

static ya_rpc *g_rpcs[FAKE_MAX];
static int g_n;

ya_rpc *ya_rpc_spawn(uv_loop_t *loop, char **argv, const char *cwd, char **env, const ya_rpc_handlers *h, void *u, char **err) {
    (void)loop; (void)argv; (void)cwd; (void)env;
    if (g_n == FAKE_MAX) { if (err) *err = NULL; return NULL; }
    ya_rpc *r = calloc(1, sizeof *r);
    r->h = *h;
    r->u = u;
    g_rpcs[g_n++] = r;
    return r;
}

int64_t ya_rpc_request(ya_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params) {
    (void)method; (void)params;
    yyjson_mut_doc_free(doc);
    return ++r->next_id;
}

int64_t ya_rpc_request_by(ya_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params, double seconds) {
    (void)seconds;
    return ya_rpc_request(r, method, doc, params);
}

void ya_rpc_keep_rest(ya_rpc *r) { (void)r; }
void ya_rpc_expect(ya_rpc *r, const char *what, double seconds) { (void)r; (void)what; (void)seconds; }

void ya_rpc_notify(ya_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params) { (void)r; (void)method; (void)params; yyjson_mut_doc_free(doc); }
void ya_rpc_respond(ya_rpc *r, const char *id_json, yyjson_mut_doc *doc, yyjson_mut_val *result) { (void)r; (void)id_json; (void)result; yyjson_mut_doc_free(doc); }
void ya_rpc_respond_error(ya_rpc *r, const char *id_json, int code, const char *message) { (void)r; (void)id_json; (void)code; (void)message; }
void ya_rpc_send(ya_rpc *r, yyjson_mut_doc *doc) { (void)r; yyjson_mut_doc_free(doc); }
void ya_rpc_kill(ya_rpc *r) { (void)r; }   /* the process "exits" in fake_rpc_exit_all */
void ya_rpc_write_raw(ya_rpc *r, const char *text) { (void)r; (void)text; }
void ya_rpc_set_user(ya_rpc *r, void *u) { r->u = u; }
void ya_rpc_set_bare(ya_rpc *r, bool bare) { (void)r; (void)bare; }

void fake_rpc_deliver(yyjson_val *obj) {
    if (!g_n) return;
    ya_rpc *r = g_rpcs[g_n - 1];
    if (r->h.on_message) r->h.on_message(r, obj, r->u);
}

void fake_rpc_exit_all(void) {
    /* newest first: exit handlers may start nothing new, but keep the order a real loop would likely have */
    while (g_n) {
        ya_rpc *r = g_rpcs[--g_n];
        if (r->h.on_exit) r->h.on_exit(r, 0, "", r->u);
        free(r);
    }
}
