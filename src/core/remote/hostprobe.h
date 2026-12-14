/* The relay nodes probed from this host: the remote host's helper's (core/remote/hostprobe.c). */
#ifndef YC_HOSTPROBE_H
#define YC_HOSTPROBE_H
#include <stdbool.h>
#include <stddef.h>
#include <uv.h>

/* a round over: report the platform's probe_report data ({"results":[{id, rtt_ms, loss}]}); nodes.json written */
typedef void (*yc_probe_done)(void *user, const char *report);

void yc_probe_init(uv_loop_t *loop, const char *data_dir);
/* a round over the nodes of reply (the platform's relay_nodes answer: {"nodes":[...]}): false when one runs or the
 * reply has no list. done is called from the loop when it is over (about 2.5 s). */
bool yc_probe_run(const char *reply, size_t len, yc_probe_done done, void *user);
/* the list (and the account's relay node choice) again without probing: nodes.json with the last round's results;
 * false while a round runs (its end writes it) or with no list */
bool yc_probe_list(const char *reply, size_t len);
void yc_probe_close(void);

#endif
