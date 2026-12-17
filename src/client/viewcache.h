/* The phone's display cache (docs/mobile.md "显示缓存"): the last document of a view whose data was all there, kept on
 * disk per computer, so that a thread, its pages and items, the home page show at once on the next open (or with the
 * link down) and are replaced when the live ones come -- marked {"cached": true} meanwhile. Only some keys (thread:,
 * page:, item:, inbox, projects, threads:, agents, agentopts:, topts:); a document at most YCC_VCACHE_DOC bytes.
 *
 *   <data>/viewcache/<env>-<16 hex of the key's FNV-1a>.json    the key on its first line, the document after
 *
 * Bounded: YCC_VCACHE_BYTES and YCC_VCACHE_FILES in all, the least recently used out first. A key is written at most
 * every YCC_VCACHE_EVERY seconds while it changes, and once more when its view is let go of (its last state). The
 * library's loop thread only (small files: a few KB each). */
#ifndef YC_CLIENT_VIEWCACHE_H
#define YC_CLIENT_VIEWCACHE_H
#include <stdbool.h>
#include <stddef.h>

#define YCC_VCACHE_BYTES (24u << 20)   /* on disk in all; past it the least recently used go */
#define YCC_VCACHE_FILES 4000          /* likewise */
#define YCC_VCACHE_DOC (256u << 10)    /* a document longer is not kept */
#define YCC_VCACHE_EVERY 3.0           /* seconds between two writes of a key that keeps changing */

void ycc_vcache_open(const char *data_dir);   /* its folder made, what is there counted */
void ycc_vcache_close(void);
bool ycc_vcache_wanted(const char *key);       /* a key it keeps */
/* the document of a key whose data is all there (env the current computer's id); now in seconds. last: the view is let
 * go of, written whatever the throttle */
void ycc_vcache_put(const char *env, const char *key, const char *json, size_t n, double now, bool last);
/* the kept document marked {"cached": true, ...}, malloc'd (*n its bytes); NULL none */
char *ycc_vcache_get(const char *env, const char *key, size_t *n);
void ycc_vcache_forget_env(const char *env);   /* a computer removed: its documents go */
typedef struct { unsigned long files, bytes, writes, reads, hits, evicted; } ycc_vcache_stats;
void ycc_vcache_get_stats(ycc_vcache_stats *s);
#endif
