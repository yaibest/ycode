/* A bot's MEMORY.md as lines (docs/design/bot/memory.md M1): pure, fuzz_memlines, test_memlines.
 *
 * A fact is one bullet line: "- 2026-12-02 Rule(ycode): text · from: automation X". The date, the kind and its scope,
 * and the source mark are each optional; the kinds are Rule, Prefers, Decided (the owner's: protected), Lesson,
 * Fact. An untyped line opening with a standing word ("always", "never", "不要", "以后"…) is protected as well. Lines
 * in a code fence, headings, paragraphs and blank lines are not facts and are kept as they are. A fact's identity
 * (its key) is its kind, scope and text, without its date, its mark and extra spacing, ASCII letters in lower case.
 *
 * yc_mem_reconcile is a turn's end: what the file lost against the record put back, what a turn not the owner's
 * added marked with its source, the owner's kinds it added kept out (pending), its edits of protected lines undone. */
#ifndef YC_MEMLINES_H
#define YC_MEMLINES_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>

enum { YC_MEM_NONE, YC_MEM_RULE, YC_MEM_PREFERS, YC_MEM_DECIDED, YC_MEM_LESSON, YC_MEM_FACT, YC_MEM_KINDS };

#define YC_MEM_TEXT_MAX (256u << 10)   /* bytes of MEMORY.md read as facts; past them the lines are kept as they are */
#define YC_MEM_LINE_MAX 1000           /* a longer line is not a fact (kept as it is) */
#define YC_MEM_FACTS_MAX 2000          /* facts read; past them the lines are kept as they are (said in the dialog) */
#define YC_MEM_SCOPE_MAX 40

typedef struct {
    size_t at, len;     /* the line in its text, without its newline */
    int kind;           /* YC_MEM_* */
    bool prot;          /* the owner's (a protected line) */
    bool dated, marked; /* it has a date; a source mark (" · from: ") */
    size_t head;        /* just past its bullet and the spaces after it (where a date goes) */
    size_t body_at;     /* where its kind (or text, untyped) starts in the text */
    size_t text_at, text_len;   /* its words, without the kind, the mark and the spaces around */
    size_t scope_at, scope_len;   /* its scope's words, 0 length none */
    char *key;          /* its identity (malloc'd) */
} yc_mem_fact;

typedef struct { yc_mem_fact *f; int n; bool more; } yc_mem_facts;   /* more: facts past YC_MEM_FACTS_MAX or the bytes */

void yc_mem_parse(const char *text, size_t n, yc_mem_facts *out);
void yc_mem_facts_free(yc_mem_facts *fs);
const char *yc_mem_kind_word(int kind);       /* "Rule", ... ; "" none */
bool yc_mem_owner_kind(int kind);             /* Rule, Prefers, Decided */
char *yc_mem_key_of(const char *line, size_t n);   /* a line's (or a typed query's) identity, malloc'd; NULL not a fact */

typedef struct {
    bool owner;          /* the turn was the owner's: protected lines may change, the owner's kinds may be added */
    const char *from;    /* the source mark added to the lines of a turn not the owner's, NULL none */
    const char *date;    /* "YYYY-MM-DD", filled in on a new line with none */
    const char *guard;   /* M4: identities a tidy-up took out lately ("\nkey\n" each), NULL none: written back in a turn not
                            the owner's, such a line is kept out (archived) */
} yc_mem_turn;

typedef struct {
    char *file;                 /* MEMORY.md as it should be now (malloc'd); NULL: as it is (nothing to write) */
    yc_buf added, removed;      /* the change kept, a line each */
    yc_buf pending;             /* the lines kept out for the owner, a line each */
    yc_buf restored;            /* the lines put back, a line each */
    yc_buf archived;            /* the lines kept out by the guard, a line each */
    int nadded, nremoved, npending, nrestored, narchived;
} yc_mem_result;

/* record: MEMORY.md as last agreed (NULL: none yet, the file taken as it is) */
void yc_mem_reconcile(const char *record, size_t rn, const char *file, size_t fn, const yc_mem_turn *turn, yc_mem_result *out);
void yc_mem_result_free(yc_mem_result *r);
/* the facts b has that a has not (added) and the reverse (removed), a line each; their counts */
void yc_mem_diff(const char *a, size_t an, const char *b, size_t bn, yc_buf *added, yc_buf *removed, int *nadded, int *nremoved);

/* the edits made through the tools and the window, each the new text (malloc'd), NULL when nothing changed */
char *yc_mem_add(const char *text, size_t n, const char *line);           /* after the last fact (the end when none) */
char *yc_mem_forget(const char *text, size_t n, const char *query, bool may_protected, int *why);   /* why: 1 none, 2 protected, 3 more than one */
char *yc_mem_replace(const char *text, size_t n, const char *key, const char *line);   /* that fact's line; "" removes it */
/* a change undone: the lines `added` (a line each) taken out when still there, `removed` put back (at the end) when gone */
char *yc_mem_undo(const char *text, size_t n, const char *added, const char *removed);
/* M4, tidying up: the numbered lines shown to the bot (1-based, a line each: "3. Fact: …", "* " before the owner's) and
 * their identities (a line each, in the same order), from a text */
void yc_mem_tidy_list(const char *text, size_t n, yc_buf *shown, yc_buf *keys, int *count);
#define YC_MEM_TIDY_ADDS 6     /* new lines a tidy-up may write; past them left out */
#define YC_MEM_TIDY_DROPS 500  /* lines it may take out at once */
/* its answer: {"drop": [numbers], "add": ["Kind(scope): text", ...]} somewhere in it (the first object that parses).
 * drop: the numbers within 1..count; adds: lines made with date, only Fact or Lesson (or untyped and not reading as a
 * rule), at most YC_MEM_TIDY_ADDS; false when there is no such object */
bool yc_mem_tidy_ops(const char *answer, size_t n, int count, int *drop, int *ndrop, yc_buf *adds, int *nadd, const char *date);
/* a line made: "- <date> <Kind>(<scope>): <text>[ · from: <from>]"; kind YC_MEM_NONE: untyped; NULL a bad one */
char *yc_mem_line(int kind, const char *scope, const char *body, const char *date, const char *from);

#endif
