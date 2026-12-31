/* A phone app's commands (plan 17; docs/mobile.md "命令"): JSON objects {"op": ..., ...} the app sends
 * (ycc_cmd), read into a command for the core (CMD_*) or an operation on the client itself (the environment catalog,
 * the link). The app never sees the CMD_* numbers. Pure: it reads what it is given and trusts none of it
 * (fuzz_client_cmd).
 *
 *   to the core     prompt {thread, text, files?}   new_thread {project, agent, text?, files?, options?, worktree?}
 *                   stop {thread}   force_stop {thread}   permission {thread, seq, option (null: cancelled)}
 *                   set_config {thread, id, value}   mark {thread, what: pin|archive|snooze|unread, value}
 *                   seen {thread, turn}   rename_thread {thread, title}   add_project {path}
 *                   queue {thread, action: remove|edit|send_now|resume, id?, text?}
 *   to the client   pair {link, name?}   platform_add {config}   platform_forget {id}
 *                   env_add_direct {name?, host, port, key (64 hex)}   env_connect {id}   env_disconnect {}
 *                   env_remove {id}   env_rename {id, name}   toast_done {id}
 *                   desk_open {seq, want: screen|files}   desk_cancel {}   (the answer: the "desk" view) */
#ifndef YC_CLIENT_CMDS_H
#define YC_CLIENT_CMDS_H
#include "proto/msg.h"
#include <stddef.h>

#define YCC_CMD_MAX (1u << 20)   /* a command's most bytes (a long prompt); a longer one is refused */

typedef enum {
    YCC_OP_CORE = 1,          /* msg: to the core */
    YCC_OP_PAIR,              /* a: the link, b: a name or NULL */
    YCC_OP_PLATFORM_ADD,      /* a: the config */
    YCC_OP_PLATFORM_FORGET,   /* a: its id */
    YCC_OP_ENV_ADD,           /* a: the route, b: a name or NULL */
    YCC_OP_ENV_CONNECT,       /* a: its id */
    YCC_OP_ENV_DISCONNECT,
    YCC_OP_ENV_REMOVE,        /* a: its id */
    YCC_OP_ENV_RENAME,        /* a: its id, b: the name */
    YCC_OP_TOAST_DONE,        /* n: its id */
    YCC_OP_RECONNECT,         /* the link tries now (docs/remote.md "重连") */
    YCC_OP_FOREGROUND,        /* n: 1 the app active, 0 not */
    YCC_OP_DESK,              /* n: the app's count, a: not NULL: for the files only (client/desk.h) */
    YCC_OP_DESK_CANCEL,
    YCC_OP_NETWORK,           /* the device's network changed (the app's path monitor) */
} ycc_op_kind;

typedef struct {
    ycc_op_kind kind;
    yc_msg *msg;              /* YCC_OP_CORE's, owned */
    char *a, *b, *c;          /* owned (pair: c the platform's config when the app fetched it) */
    long long n;
} ycc_op;

/* NULL and *out filled, or a message id ("ycc-cmd-...") saying why not (*out left empty) */
const char *ycc_cmd_parse(const char *json, size_t n, ycc_op *out);
void ycc_op_free(ycc_op *op);

#endif
