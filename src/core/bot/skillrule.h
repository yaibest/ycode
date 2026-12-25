/* A bot's own skills, the rules (docs/design/bot/reach.md BR2; skillrule.c: pure, no I/O, test_bot). The bot writes
 * <its folder>/skills/<name>/SKILL.md as any file; what its sessions load is the live copy the core keeps
 * (<data>/roles/bot_<id>/skills/<name>). After a turn each name is looked at once: yc_bsk_decide says what becomes of it. */
#ifndef YC_SKILLRULE_H
#define YC_SKILLRULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_BSK_MAX 32                 /* skills of its own a bot has (those waiting for its owner counted); past it refused, said */
#define YC_BSK_FILES 50               /* a skill's files, bytes, and its SKILL.md's; past them refused, said */
#define YC_BSK_BYTES (1u << 20)
#define YC_BSK_MD (64u << 10)
#define YC_BSK_DEPTH 8                /* folders in folders */
#define YC_BSK_NAME 64                /* a name's bytes (its folder's) */

/* why one is not taken (the bot is told in English, the owner in their words: core-bot-skill-why-<n>) */
enum { YC_BSKW_OK, YC_BSKW_NO_MD, YC_BSKW_NO_META, YC_BSKW_NAME, YC_BSKW_MD_BIG, YC_BSKW_FILES, YC_BSKW_BYTES, YC_BSKW_LINK, YC_BSKW_DEEP,
       YC_BSKW_TAKEN, YC_BSKW_FULL, YC_BSKW_UNREAD /* could not be read just now: nothing done about it */, YC_BSKW_KINDS };

typedef struct {
    bool there;            /* its folder in the bot's skills/ */
    uint64_t sig;          /* its files' names and bytes */
    int why;               /* YC_BSKW_*: what is wrong with it by itself */
    bool own, installed;   /* a live copy: the bot's own; one its owner installed */
    uint64_t live_sig;     /* (own) */
    bool waits;            /* a version waiting for the owner */
    uint64_t wait_sig;
    bool refused, refused_other;   /* said before why it is not taken; ... and a turn not the owner's had a hand in it */
    uint64_t refused_sig;
    bool full;             /* YC_BSK_MAX reached (this one not among them) */
    bool owner;            /* the turn that ended was the owner's, and no other ran beside it */
} yc_bsk_state;

enum { YC_BSKD_NOTHING, YC_BSKD_TAKE /* live now */, YC_BSKD_WAIT /* kept for the owner */, YC_BSKD_GONE /* the live copy put away */,
       YC_BSKD_PUT_BACK /* the bot's folder gets it again */, YC_BSKD_REFUSE /* why */ };
typedef struct {
    int act, why;
    bool unwait, unrefuse;   /* what waited, or was said before, is over */
    bool other;              /* REFUSE: refused_other from now on */
} yc_bsk_do;

yc_bsk_do yc_bsk_decide(const yc_bsk_state *s);

/* SKILL.md's start against its folder's name: YC_BSKW_OK, _NO_META, _NAME; desc its description (may be NULL) */
int yc_bsk_meta(const char *folder, const char *md, size_t n, char *desc, size_t cap);
const char *yc_bsk_why_words(int why);   /* for the bot, in English */

/* old against new as one text, every line, "+ ", "- " or two spaces before it (malloc'd; NULL out of memory) */
char *yc_bsk_diff(const char *old, size_t on, const char *now, size_t nn);

/* what a session is told of its skills: each view a line a skill, "name \x1f version \x1f SKILL.md's path \x1f description".
 * seen NULL: a session of which it is not known what it has: all of them. NULL nothing to tell */
char *yc_bsk_delta(const char *seen, const char *now);
char *yc_bsk_list(const char *view);   /* a line a skill, for a system prompt; NULL none */

#endif
