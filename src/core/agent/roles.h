/* Roles (batch 8, docs/design/roles/roles.md): who does the work and how: a background, what it is good at, the agent
 * (or profile) and model it runs on, its effort, the most it may be allowed, its skills and MCP servers. Kept in
 * <data dir>/roles.json (roles_json.c parses and writes it: pure, fuzz_roles; roles.c owns the file and the state).
 * Each agent is an implicit role too (agent:<id>): its "good at" and "may be called" are in the same file. */
#ifndef YC_ROLES_H
#define YC_ROLES_H

#include <stdbool.h>
#include <stddef.h>

#define YC_ROLES_MAX 64            /* roles kept; past it a new one is refused */
#define YC_ROLE_ID_MAX 32
#define YC_ROLE_NAME_MAX 64
#define YC_ROLE_BG_MAX (16u << 10) /* a background's bytes; longer: refused (said why) */
#define YC_ROLE_SKILL_MAX 600      /* "good at": 200 characters (UTF-8: up to 3 bytes each) */
#define YC_ROLE_LIST_MAX 64        /* a role's skills or MCP servers named */
#define YC_ROLE_AGENTS_MAX 64      /* agents with words of their own */

typedef struct {
    char id[YC_ROLE_ID_MAX + 1];
    char *name, *icon;             /* icon: a brand mark's id, or NULL (the name's first character) */
    int color;                     /* kit's item colors, 0 the default */
    bool enabled;
    char *agent;                   /* the agent or profile it runs on */
    char *model, *effort, *speed;  /* its starting choices (want_config) */
    char *mode;                    /* the most a session of it may be allowed (permission mode's rank) */
    char *background;              /* to the agent as its system prompt (J2) */
    char *skill;                   /* good at: one line, for the roster */
    char *skills[YC_ROLE_LIST_MAX], *mcp[YC_ROLE_LIST_MAX];   /* empty: inherited */
    int nskills, nmcp;
    bool mcp_only, worktree, callable, dispatch;
    bool model_free;               /* its model and effort, when set, may be changed by the one sending it work (start_thread) */
    bool sessions;                 /* J7 (12-02): used in other threads (executor, @, sent work); off: only in its own home */
    bool bot;                      /* (12-10) shown as a bot: the Bots section, its home made, its automations run; off: a plain role
                                    * (a home it has stays, unshown and its automations still). Written only when off */
} yc_role;

typedef struct { char *id, *skill, *model, *effort; bool callable; } yc_role_words;   /* an implicit role's words; model, effort: its
                                                                                       * starting ones when sent work (NULL: its own default) */

typedef struct {
    yc_role r[YC_ROLES_MAX];
    int n;
    yc_role_words agents[YC_ROLE_AGENTS_MAX];
    int nagents;
} yc_roles;

/* roles.json's text into out (zeroed first); false: not JSON (keep the last good one). Roles that break a rule are
 * left out, each named in *problems (lines of message ids; NULL none) */
bool yc_roles_parse(const char *json, size_t n, yc_roles *out, char **problems);   /* out: zeroed or held roles (cleared and
                                                                                     * replaced on success, untouched on false) */
char *yc_roles_write(const yc_roles *rs, size_t *n);   /* the file's text (malloc'd) */
bool yc_role_id_ok(const char *id);
bool yc_role_name_ok(const char *name);
void yc_role_free(yc_role *r);
void yc_roles_clear(yc_roles *rs);
const yc_role *yc_role_find(const char *id);      /* roles.c: NULL none; good until the roles change */
const yc_role *yc_role_named(const char *name);   /* roles.c: the one of that name (case aside), NULL none */

#endif
