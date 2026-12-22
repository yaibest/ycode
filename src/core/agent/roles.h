/* Roles (batch 8, docs/design/roles/roles.md; batch 21, docs/design/bot/assistant.md BT2, BT10): who does a piece of work
 * and how: how it goes about it, when to call it, the agent (or profile) and model it runs on, its effort, its permission
 * mode, its skills and MCP servers. Kept in <data dir>/roles.json (roles_json.c parses and writes it: pure, fuzz_roles;
 * roles.c owns the file and the state). A bot has the same record (its persona the background), its own: bots.def, its id
 * "bot:<n>" (bot.c); yc_role_find gives either.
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
    char *agent;                   /* the agent or profile it runs on; NULL (a role): the caller's, the draft's */
    char *model, *effort, *speed;  /* its starting choices (want_config); set: the one sending it work may not change them */
    char *mode;                    /* the permission mode it starts in, and the most it may be allowed; NULL as the caller's. (A
                                    * bot's: none, its own in bots.limits) */
    char *background;              /* to the agent as its system prompt (J2) */
    char *skill;                   /* good at: one line, for the roster */
    char *skills[YC_ROLE_LIST_MAX], *mcp[YC_ROLE_LIST_MAX];   /* empty: inherited */
    int nskills, nmcp;
    bool mcp_only, worktree;
    bool callable;                 /* the agents may send it work of their own accord; off: only when the person names it (always so
                                    * for a bot). Read from the older files' enabled, sessions and callable: all three on */
} yc_role;

typedef struct { char *id, *skill, *model, *effort; bool callable; } yc_role_words;   /* an implicit role's words; model, effort: its
                                                                                       * starting ones when sent work (NULL: its own default) */

typedef struct {
    yc_role r[YC_ROLES_MAX];
    int n;
    yc_role_words agents[YC_ROLE_AGENTS_MAX];
    int nagents;
    int version;                   /* the file's: 1 before the bots kept their own (its entries with a home are taken out: bot.c), 2 */
} yc_roles;
#define YC_ROLES_VERSION 2

/* roles.json's text into out (zeroed first); false: not JSON (keep the last good one). Roles that break a rule are
 * left out, each named in *problems (lines of message ids; NULL none) */
bool yc_roles_parse(const char *json, size_t n, yc_roles *out, char **problems);   /* out: zeroed or held roles (cleared and
                                                                                     * replaced on success, untouched on false) */
char *yc_roles_write(const yc_roles *rs, size_t *n);   /* the file's text (malloc'd) */
char *yc_roles_write_with(const yc_roles *rs, const yc_role *const *bots, int nbots, size_t *n);   /* ...with "bots": RK_ROLES */
/* one record, a bot's (bots.def): read as `id` whatever its own says; false: *why a message id, out zeroed */
bool yc_role_parse_as(const char *json, size_t n, const char *id, yc_role *out, const char **why);
char *yc_role_write(const yc_role *r, size_t *n);
bool yc_role_id_ok(const char *id);
bool yc_role_name_ok(const char *name);
void yc_role_free(yc_role *r);
void yc_roles_clear(yc_roles *rs);
const yc_role *yc_role_find(const char *id);      /* roles.c: a role's, a bot's ("bot:<n>"); NULL none; good until they change */
const yc_role *yc_role_named(const char *name);   /* roles.c: the one of that name (case aside), a role or a bot; NULL none */
bool yc_role_is_bot(const char *id);              /* "bot:<n>" */
const yc_role *yc_bot_def(const char *id);        /* bot.c: "bot:<n>"'s, NULL none */
int yc_bot_defs(const yc_role **out, int cap);    /* bot.c: every bot's, good until they change */
/* the bots split off the roles (bot.c, once): */
bool yc_roles_unreadable(void);                   /* roles.json is there and is not JSON: nothing of it is known */
int yc_roles_version(void);
void yc_roles_split_done(const char *const *gone, int ngone, const char *const *kept, int nkept);   /* those entries taken out; those
                                                                                                     * stay, renamed (the bot keeps the name); the file written as version 2 */

#endif
