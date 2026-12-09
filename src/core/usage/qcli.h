/* qcli.c (usage.h's quota part, batch 13 step 4): needs the agent catalog's type, so apart from usage.h */
#ifndef YC_QCLI_H
#define YC_QCLI_H

#include "core/core_internal.h"

/* qcli.c: a CLI's own account asked its own way (step 4). done(agent, body, err_kind, err_text) once: body the shape (owned),
 * or err_kind "api" (no plan's windows), "spent" (it cost something: not asked this way again), "unsupported", "shape",
 * "transient" and err_text (owned). yc_qcli_ask false: not now (none to ask, or QCLI_RUNNING already) */
typedef void (*yc_qcli_done)(const char *agent, char *body, const char *err_kind, char *err_text);
int yc_qcli_kind(const yc_agent *a);       /* YC_QCLI_* (qparse.h), NONE: not a CLI ycode can ask */
bool yc_qcli_ask(const yc_agent *a, yc_qcli_done done);
void yc_qcli_stop(void);

#endif
