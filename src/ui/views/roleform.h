/* What a role's card (roles.c) and a bot's settings (botsettings.c) both edit (batch 21, docs/design/bot/assistant.md BT8, BT10):
 * one record of RK_ROLES (a role's, a bot's: "bot:<n>") as fields, and those fields drawn: the avatar with the name, the
 * agent with its model and effort on one line, the permission mode, the skills and MCP servers it is held to. */
#ifndef UI_ROLEFORM_H
#define UI_ROLEFORM_H

#include "ui/ui_internal.h"

#define RF_BG_CAP (16u << 10)   /* YC_ROLE_BG_MAX */
#define RF_LIST_MAX 64          /* YC_ROLE_LIST_MAX: past it no more are ticked */
#define RF_AGENTS 64            /* an agent menu's agents: past them not offered */

typedef struct { char name[RF_LIST_MAX][97]; int n; bool only; char query[64]; } rf_list;   /* only: held to those ticked (none: as the agent has them) */

typedef struct {
    char id[33], name[65], agent[129], model[200], effort[64], speed[64], mode[65], skill[600], bg[RF_BG_CAP];
    int color;                  /* 0 by its id */
    bool mark;                  /* its agent's mark as its avatar */
    bool worktree, callable, mcp_only;
    rf_list skills, mcp;
    char *raw;                  /* the record as the core has it: saved back with the fields over it (what this build does not know kept) */
} rf_form;

void rf_clear(rf_form *f);                          /* a new one's defaults */
bool rf_load(rf_form *f, const char *id);           /* RK_ROLES' record of that id into it; false not there (yet) */
char *rf_json(const rf_form *f, size_t *n);         /* the record's JSON (CMD_ROLE's blob) */
void rf_send(rf_form *f);                           /* saved: CMD_ROLE, an id made when it has none */
bool rf_name_ok(const char *name);

void rf_label(cui_ctx *ui, int tr);
int rf_name(cui_ctx *ui, rf_form *f, bool focus, const char *hint);   /* the avatar (its colors on a click) and the name; the field's events */
/* the agent, its model and effort: one line, or one under another in a narrow place; same: it may have none ("as the one sending
 * it work"). Another agent picked: what was the last one's (model, effort, speed, mode) goes */
void rf_runs_on(cui_ctx *ui, rf_form *f, bool same, bool narrow);
/* its permission mode: none, the first item (none_label); a mode that asks for nothing is left out when none means it (full_is_none);
 * agent "": three widths any agent's modes are measured by */
void rf_mode(cui_ctx *ui, const char *id, const char *agent, char *mode, size_t cap, const char *none_label, bool full_is_none);
const char *rf_mode_name(const char *agent, const char *mode);   /* as the agent names it, else its id */
bool rf_mode_any(const char *agent);                /* its agent has reported modes */
const char *rf_mode_start(const char *agent);       /* the one it starts with, "" not known */
int rf_mode_asks(const char *agent, const char *mode);   /* it stops to ask in that mode ("": in the one it starts with): 1, 0 it asks for nothing, -1 not known */
void rf_lists(cui_ctx *ui, rf_form *f, int64_t root);   /* skills, MCP servers */
/* "Advanced", folding: true while its content is to be built (then rf_more_end) */
bool rf_more(cui_ctx *ui, const char *id, bool *open);
void rf_more_end(cui_ctx *ui);
int rf_test_choices(void);                          /* self test: the models offered last */

#endif
