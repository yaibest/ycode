/* A project's intro as text (plan 26 step 2, docs/design/group/intro.md): what is taken from a repository to write one, what
 * was answered read back, the paths in it looked for in the repository, and how it is kept. Pure: no disk, no loop
 * (tests/unit/test_intro.c, tests/fuzz/fuzz_intro.c). The keeping, the asking: intro.c.
 *
 * An intro is six lines, each with its key in what is asked and answered (WHAT, PARTS ...) and in what is kept. */
#ifndef YC_INTROTEXT_H
#define YC_INTROTEXT_H
#include "base/util.h"
#include "proto/msg.h"   /* YC_INTRO_*: the lines */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_INTRO_SOURCES 24            /* files read for one; past it the rest are left out */
#define YC_INTRO_READ (40u << 10)      /* their bytes together; past it cut there */
#define YC_INTRO_FOLDERS (6u << 10)    /* bytes of the folders' list; past it the deeper and smaller are left out */
#define YC_INTRO_README (64u << 10)    /* bytes of a README looked through for its first sentence */

typedef struct {
    char *text[YC_INTRO_LINES];        /* NULL or "": nothing known */
    bool mine[YC_INTRO_LINES];         /* the person's words (or a bot's for its owner): never written over */
    char *fresh[YC_INTRO_LINES];       /* what was written for such a line since, NULL none */
    char *sources;                     /* the files it was written from, one a line */
    uint64_t hash;                     /* of what they said (yc_intro_hash) */
    int64_t written;                   /* seconds since 1970, 0 never written by an agent */
    char *agent, *model;
    char lang[24];
} yc_intro_card;

const char *yc_intro_key(int line);    /* "WHAT" */
void yc_intro_card_free(yc_intro_card *c);
char *yc_intro_card_json(const yc_intro_card *c);                       /* as it is kept */
bool yc_intro_card_read(const char *json, size_t n, yc_intro_card *c);  /* false: not one (c zeroed) */
bool yc_intro_card_any(const yc_intro_card *c);                         /* a line of it says something */
/* for an agent that is to work in the project; name its name; NULL: it says nothing */
char *yc_intro_card_text(const yc_intro_card *c, const char *name);

/* one line's words as they are kept: on one line, no control characters, cut at its limit. malloc'd, NULL nothing left */
char *yc_intro_line_clean(const char *s, size_t n, int line);
/* what was answered: out[i] malloc'd or NULL; how many lines said something */
int yc_intro_answer(const char *s, size_t n, char *out[YC_INTRO_LINES]);
/* the paths a line names (at least one '/', not from the root): how many, and how many of them no file or folder of the
 * list (one path a line) ends in */
int yc_intro_paths(const char *line, const char *files, size_t nfiles, int *missing);
/* a README's first sentence, its Markdown taken off; malloc'd, NULL none found */
char *yc_intro_first_sentence(const char *md, size_t n);

/* the files to read, of a repository's list (one path a line): its documents, then its manifests, then (more: for one
 * that says little about itself) the manifests below and the files programs begin in */
typedef struct { const char *path; size_t n; int cap; bool doc, more; } yc_intro_src;   /* path: inside the list, not ended */
int yc_intro_pick(const char *files, size_t n, yc_intro_src out[YC_INTRO_SOURCES]);
char *yc_intro_folders(const char *files, size_t n);                    /* "src/core/ 120" a line, and the files at the top */

uint64_t yc_intro_hash(uint64_t h, const char *s, size_t n);            /* h 0 to begin */
const char *yc_intro_system(void);
char *yc_intro_prompt(const char *lang, const char *gathered);          /* what is asked, with what was gathered */
#endif
