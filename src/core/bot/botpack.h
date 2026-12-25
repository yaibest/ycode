/* A bot as one piece of data (docs/design/bot/reach.md BR6, moved to another computer): JSON, written by the core it leaves, read
 * by the one it goes to. botpack.c: pure, no I/O, fuzz_botpack, test_botpack. What is in it: its name, its record (roles.h's), who
 * it is as last agreed, its limits, its memory and the notes beside it, its skills, its automations. Not its conversations, its
 * channels and their secrets, its inbox/ nor any other file of its folder. */
#ifndef YC_BOTPACK_H
#define YC_BOTPACK_H

#include <stdbool.h>
#include <stddef.h>

#define YC_PACK_MAX (8u << 20)          /* its bytes; past it neither written nor read, said so */
#define YC_PACK_MEMORY (1u << 20)       /* MEMORY.md's (memory.c reads no more of it) */
#define YC_PACK_FILES 2000              /* files in all; past them neither written nor read */
#define YC_PACK_SKILLS 128
#define YC_PACK_AUTOS 64
#define YC_PACK_DEPTH 10                /* folders in folders */

typedef struct { char *rel, *data; size_t n; bool run; } yc_pack_file;   /* rel: below its folder, "/" between; data has a NUL after it; run: a program */
typedef struct {
    char *name;                         /* its folder's */
    bool own, off;                      /* the bot wrote it (else its owner installed it); turned off */
    yc_pack_file *f;
    int nf;
} yc_pack_skill;
typedef struct yc_botpack {
    char *name, *def, *purpose, *limits;   /* def, limits: JSON objects; purpose, limits NULL none */
    char *base;                         /* the agent its own is a profile of (that computer may not know the profile), NULL none */
    char *autos;                        /* a JSON array, each as CMD_AUTOMATION_SET's; NULL none */
    bool every_project;                 /* it might work in all of them there; else in those its owner named, which are not taken along */
    char *memory;                       /* MEMORY.md */
    size_t nmemory;
    yc_pack_file *notes;                /* memory/'s */
    int nnotes;
    yc_pack_skill *skills;
    int nskills;
} yc_botpack;

enum { YC_PACKW_OK, YC_PACKW_BIG, YC_PACKW_NOT };   /* why not: too large; not one (or one of a later kind) */

/* a file's place in it: each part a name every system takes (yb_path_name_ok), none beginning with "." (.git and the agents'
 * settings with their hooks among them), at most YC_PACK_DEPTH */
bool yc_pack_path_ok(const char *rel);
void yc_pack_add(yc_pack_file **f, int *n, const char *rel, const char *data, size_t len, bool run);   /* copied */
char *yc_botpack_write(const yc_botpack *p, size_t *n, int *why);          /* malloc'd; NULL: *why */
bool yc_botpack_read(const char *json, size_t n, yc_botpack *out, int *why);   /* false: *why, out zeroed */
void yc_botpack_free(yc_botpack *p);   /* its fields, zeroed */

#endif
