/* The usage statistics' parsers (docs/design/product/usage.md Q2, Q4): one line of an agent CLI's own session file in,
 * the requests it records out, in one shape. Pure: no I/O, no threads (fuzz_usage feeds them directly).
 *
 * A parser keeps a little state across the lines of one file (Codex's model and last totals, omp's folder): yc_uparse,
 * saved with the file's cursor (yc_uparse_save / yc_uparse_load) so an appended file goes on where it stopped.
 * The tokens are normalized: in is the fresh input (no cache), out includes thinking, cache_read and the two cache
 * writes apart. A record's strings point into the line or the state: valid only during the callback. */
#ifndef YC_UPARSE_H
#define YC_UPARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { YC_USRC_NONE = 0, YC_USRC_CLAUDE, YC_USRC_CODEX, YC_USRC_OMP, YC_USRC_AGY, YC_USRC_OPENCODE, YC_USRC_YCODE, YC_USRC_N };
/* "", "claude", "codex", "omp", "agy", "opencode", "ycode" (api-client.md AP9: ycode's own direct requests, no file) */
extern const char *const YC_USRC_NAMES[YC_USRC_N];

#define YC_UPARSE_STR 192     /* a model, provider, session id kept in the state, bytes; a longer one is cut (at a character) */
#define YC_UPARSE_PATH 1024   /* a folder kept in the state, bytes; a longer one is not kept */
#define YC_UPARSE_TOKENS_MAX 100000000000LL   /* a count above this (100 B) in one request is not believed: the record is left out */

typedef struct {
    int64_t ts;              /* Unix seconds (UTC) */
    int64_t in, out, cache_read, cache_write5, cache_write1h;
    double usd;              /* the log's own price of it; < 0 not told */
    uint64_t key;            /* the same request written twice has the same key (0: none, counted every time) */
    uint64_t key_msg;        /* Claude: its message id alone; a sub-agent's replay of a message already counted is left out */
    bool sidechain;          /* Claude: a sub-agent's file's (its replays of the main thread's messages are left out) */
    const char *model, *provider, *project, *session;   /* NULL: not told */
} yc_urec;

typedef struct {
    int src;                 /* YC_USRC_* */
    /* Codex */
    char model[YC_UPARSE_STR], provider[YC_UPARSE_STR], session[YC_UPARSE_STR];
    char cwd[YC_UPARSE_PATH];
    int64_t total[5];        /* the last total_token_usage: input, cached, cache write, output, reasoning */
    bool have_total;
    bool forked;             /* a sub-agent's or a fork's file: only its own records count (Q4) */
    bool own_seen;           /* forked: its own token_usage_record seen, its token_count from here count */
    bool has_records;        /* the file has token_usage_record lines (the newer format) */
    /* omp */
    char omp_cwd[YC_UPARSE_PATH], omp_session[YC_UPARSE_STR];
    /* counts */
    unsigned long lines, records, refused;   /* lines looked at; records out; usage lines left out as nonsense */
    const struct yyjson_alc *alc;            /* the parses' memory (a reused one for a batch's many lines), NULL malloc's */
} yc_uparse;

typedef void (*yc_urec_fn)(void *u, const yc_urec *r);

void yc_uparse_init(yc_uparse *p, int src);
/* Whether a line may hold usage, without parsing it (a byte search): the rest are not handed to the JSON parser */
bool yc_uparse_wants(int src, const char *line, size_t n);
/* One line (no newline; any bytes): its records to fn */
void yc_uparse_line(yc_uparse *p, const char *line, size_t n, yc_urec_fn fn, void *u);
/* OpenCode keeps its messages in a database (opencode.db's message table): one row's data (JSON) with its id and session;
 * an assistant's finished message (time.completed: its tokens final) is a request, keyed by its id */
void yc_uparse_opencode(yc_uparse *p, const char *id, const char *session, const char *data, size_t n, yc_urec_fn fn, void *u);
/* Antigravity (agy) keeps a conversation in a database of its own, a generation a row of gen_metadata: its data
 * (protobuf) with the row's index and the conversation (the file's name). Each request in it (the generation's, and
 * its retries but the one mirroring it) is a record, keyed by its response id */
void yc_uparse_agy(yc_uparse *p, const unsigned char *data, size_t n, const char *session, int64_t idx, const int64_t *step_ts, int nsteps,
                   int64_t conv_ts, yc_urec_fn fn, void *u);
/* when it is dated: a generation by its own time, else its first step's (step_ts by step index, 0 not known), else the
 * conversation's start (conv_ts: yc_uparse_agy_conv_time of trajectory_metadata_blob). A step (the steps table's metadata)
 * has its time and may carry its request's usage too (the same response id: counted once) */
int64_t yc_uparse_agy_step_time(const unsigned char *data, size_t n);   /* 0 none */
int64_t yc_uparse_agy_conv_time(const unsigned char *data, size_t n);   /* 0 none */
void yc_uparse_agy_step(yc_uparse *p, const unsigned char *data, size_t n, const char *session, int64_t idx, int64_t conv_ts, yc_urec_fn fn, void *u);
/* The state, a line of text to keep with the file's cursor (malloc'd); loaded back, false when it is not one */
char *yc_uparse_save(const yc_uparse *p);
bool yc_uparse_load(yc_uparse *p, int src, const char *text);

int64_t yc_uparse_time(const char *s, size_t n);   /* ISO 8601 ("2026-12-07T10:06:12.942Z", "+08:00") to Unix seconds, -1 not one */
uint64_t yc_uparse_hash(uint64_t h, const char *s, size_t n);   /* FNV-1a 64 on, from h (0: its start) */

#endif
