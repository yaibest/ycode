/* roles.json (core/agent/roles_json.c, batch 8): any bytes parse or are refused; what parses keeps the rules (ids and
 * names valid, at most YC_ROLES_MAX, backgrounds within YC_ROLE_BG_MAX), and writing it out then reading that back
 * gives the same roles. */
#include "core/agent/roles.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_roles *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b);
    if (!a || !b) abort();
    char *problems = NULL;
    if (yc_roles_parse((const char *)data, size, a, &problems)) {
        if (a->n > YC_ROLES_MAX || a->nagents > YC_ROLE_AGENTS_MAX) abort();
        for (int i = 0; i < a->n; i++) {
            if (!yc_role_id_ok(a->r[i].id) || !yc_role_name_ok(a->r[i].name)) abort();
            if (a->r[i].background && strlen(a->r[i].background) > YC_ROLE_BG_MAX) abort();
        }
        size_t n = 0;
        char *out = yc_roles_write(a, &n);
        if (!out || !yc_roles_parse(out, n, b, NULL) || b->n != a->n) abort();
        for (int i = 0; i < a->n; i++)
            if (strcmp(a->r[i].id, b->r[i].id) || strcmp(a->r[i].name, b->r[i].name) ||
                (a->r[i].background ? !b->r[i].background || strcmp(a->r[i].background, b->r[i].background) : b->r[i].background != NULL) ||
                a->r[i].model_free != b->r[i].model_free)
                abort();
        if (b->nagents != a->nagents) abort();
        for (int i = 0; i < a->nagents; i++)   /* (an agent's starting model and effort kept) */
            if ((a->agents[i].model ? !b->agents[i].model || strcmp(a->agents[i].model, b->agents[i].model) : b->agents[i].model != NULL) ||
                (a->agents[i].effort ? !b->agents[i].effort || strcmp(a->agents[i].effort, b->agents[i].effort) : b->agents[i].effort != NULL))
                abort();
        free(out);
    }
    free(problems);
    yc_roles_clear(a);
    yc_roles_clear(b);
    free(a);
    free(b);
    return 0;
}
