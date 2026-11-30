/* Newline-delimited JSON over a child process's stdio, on libuv: JSON-RPC 2.0
 * helpers for ACP and codex app-server, raw objects for Claude's stream-json.
 *
 * This is the transport ACP uses (one UTF-8 JSON object per line, stderr is
 * logs). The core layers the ACP methods on top. Everything here runs on the
 * core thread's loop. */
#ifndef YC_ACP_H
#define YC_ACP_H

#include <stdbool.h>
#include <stdint.h>
#include <uv.h>
#include <yyjson.h>

typedef struct yc_rpc yc_rpc;

typedef struct {
    /* every incoming object: a response (has id, result/error), a request (id + method) or a notification */
    void (*on_message)(yc_rpc *r, yyjson_val *msg, void *u);
    /* the process ended (or could not start); the rpc is freed after this returns */
    void (*on_exit)(yc_rpc *r, int64_t status, const char *stderr_tail, void *u);
    /* optional: the bytes of stdout and stderr as they come, for a child that prints text (claude auth login) */
    void (*on_raw)(yc_rpc *r, const char *data, size_t n, void *u);
} yc_rpc_handlers;

/* argv[0] is the resolved executable. Returns NULL with *err set on failure. */
yc_rpc *yc_rpc_spawn(uv_loop_t *loop, char **argv, const char *cwd, char **env, const yc_rpc_handlers *h, void *u, char **err);

/* Sends a request; params may be NULL. The doc is consumed. Returns the id. */
int64_t yc_rpc_request(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params);
/* G5: the same, its answer owed within seconds: past it the agent is ended, the reason in its stderr's tail */
int64_t yc_rpc_request_by(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params, double seconds);
void yc_rpc_expect(yc_rpc *r, const char *what, double seconds);   /* some output owed within seconds (Claude's) */
void yc_rpc_notify(yc_rpc *r, const char *method, yyjson_mut_doc *doc, yyjson_mut_val *params);
/* id_json is the request id exactly as it came in (yyjson_val_write of the id). */
void yc_rpc_respond(yc_rpc *r, const char *id_json, yyjson_mut_doc *doc, yyjson_mut_val *result);
void yc_rpc_respond_error(yc_rpc *r, const char *id_json, int code, const char *message);
/* Writes the doc's root object as one line, for line protocols that are not JSON-RPC. The doc is consumed. */
void yc_rpc_send(yc_rpc *r, yyjson_mut_doc *doc);
/* Writes text as it is (a line typed for a child that reads stdin: a login's code). */
void yc_rpc_write_raw(yc_rpc *r, const char *text);
/* Ends the process group: SIGTERM now, SIGKILL after a grace period. */
void yc_rpc_kill(yc_rpc *r);
void yc_rpc_set_user(yc_rpc *r, void *u);
/* Leave out the "jsonrpc":"2.0" member (codex app-server's wire format). */
void yc_rpc_set_bare(yc_rpc *r, bool bare);

#endif
