/* The views a phone app reads (plan 17; docs/mobile.md "视图"): the client's read model and its catalog written out as
 * JSON, one document per view key. Keys go by screen, not by resource:
 *
 *   app                   the link, the host's hello, toasts, attached pictures
 *   envs                  the environment catalog (client/store.h) and the current one
 *   projects              the projects with their counts
 *   inbox                 every project's threads: waiting for the person, running, the rest by when updated
 *   threads:<project>     a project's threads (not the sub-agents' own conversations)
 *   thread:<id>           one thread: its state, the request waiting, its options, its queue, how many items (pages)
 *   page:<id>:<n>         the entries of items n*64 .. n*64+63: seq, kind, status (no text)
 *   item:<id>:<seq>       one item's content
 *   agents                the agent catalog (RK_AGENTS)
 *   dir:<root>:<path>     a folder's entries (RK_DIR; "" the root)
 *   file:<root>:<path>    a file's preview: its first lines with their colors from src/syntax (RK_FILE)
 *   changes:<thread>:<n>  the files turn n changed (RK_CHANGES); wchanges:<root> the folder's against HEAD
 *   diff:<thread>:<n>:<path>  one of them as hunks (RK_DIFFFILE); wdiff:<root>:<path> against HEAD
 *   files:<root>:<query>  the folder's files that match query best (RK_FILEINDEX, fuzzy), YCC_FILES_FOUND at most
 *   agentopts:<agent>     a draft's options for an agent (RK_AGENTOPTS); pick the agent picked last;
 *   topts:<thread>:<agent>  a thread's options when its agent is not running (no EV_CONFIG then)
 *   browse:<path>         the host's folders under path ("" its home), to add a project (RK_BROWSE)
 *   term:<root>:<idx>     a terminal: open, ended, how many bytes wait (client/term.h); the bytes are ycc_term_read's
 *   desk                  the computer's remote desktop and files (client/desk.h): {known, look (this phone may only look),
 *                         screen: {ok, why}, files: {ok, why}, ask: null | {seq, want: screen|files, state: waiting|ready|no,
 *                         why}}; when ready the grant is ycc_desk_take's, never here
 *
 * Each document is an object with "v": YCC_VIEW_FORMAT. Fields are only added; one taken away or changed in meaning
 * raises YCC_VIEW_FORMAT. The client's thread only. */
#ifndef YC_CLIENT_VIEWS_H
#define YC_CLIENT_VIEWS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YCC_VIEW_FORMAT 1
#define YCC_FOUND_LISTED 100      /* find:<query>'s threads at most; "more" says how many matched past them */
#define YCC_THREADS_LISTED 2000   /* threads:<project> lists the latest this many; "more" says how many were left out */
#define YCC_INBOX_GROUP 50        /* inbox: each of its four groups lists this many at most (the count is all of them) */
#define YCC_INBOX_RECENT 3        /* inbox: each project's newest threads shown; the rest by threads:<project> */
#define YCC_ROWS 16               /* rows:<thread>:<n>: the index's entries n*16 .. n*16+15, the app's pieces (a page's 64 built at
                                   * once on a phone were its scroll's hitches) */
#define YCC_PREVIEW_LINES 3000    /* file:'s lines at most; past them "truncated" */
#define YCC_PREVIEW_BYTES (512u << 10)   /* ... and its bytes */
#define YCC_EDIT_BYTES (512u << 10)      /* edit:'s text at most (the simple editor); past it "too_big" */
#define YCC_DIFF_LINES 4000       /* diff:'s lines (context and changes) at most; past them "truncated" */
#define YCC_DIFF_CONTEXT 3        /* unchanged lines around a change */
#define YCC_FILES_FOUND 50        /* files:'s matches */
#define YCC_INDEX_SCAN 200000     /* files: looks at this many paths of the index at most ("truncated" past them) */
#define YCC_DIR_ENTRIES 5000      /* dir:'s entries at most; past them "more" */
#define YCC_SNIPPET_LINES 1000    /* ycc_highlight's lines at most (a code block in a message); past them "truncated" */
#define YCC_SNIPPET_BYTES (128u << 10)

/* the key's document (malloc'd, NUL ended, *n bytes); an unknown key: {"v":1,"error":"ycc-view-unknown"} */
char *ycc_view_build(const char *key, size_t *n);
/* the last ycc_view_build's data was all there (false: a thread not indexed yet, an item's content not here, no projects
 * yet): what the display cache keeps, and stands in for (client/viewcache.h) */
bool ycc_view_ready(void);
/* the last ycc_view_build's bytes beside its document (image:'s pixels, RGBA8 w*h*4), taken: malloc'd, NULL none */
void *ycc_view_take_bytes(size_t *n);
#define YCC_IMAGE_SIDE 2048   /* image:'s longest side asked at most (the window's files preview's) */
/* worth keeping in the display cache: a thread opens at its end, so of its pages and items only the last YCC_KEEP_PAGES
 * pages' (64 items each: what is scrolled back to without the computer) */
#define YCC_KEEP_PAGES 4
bool ycc_view_keep(const char *key);
/* what a view key asks of the model and res while it is used (each tick, between res' frame begin and end). Returns
 * a signature of the resource behind it (its version, state, refreshing) for one that has one, 0 for the others:
 * a different one than when it was last written means it is written again */
uint64_t ycc_view_use(const char *key);
/* a piece of code colored as file:'s lines are ({language, kinds, lines, truncated}); lang a fence's word ("c", "python",
 * "ts"), NULL or unknown: plain. Pure: any thread (the app's, for a message's code block). malloc'd, *len bytes */
char *ycc_highlight_json(const char *lang, const char *code, size_t n, size_t *len);
/* the link's state for "app": the step and whether it gave up (client/link_npf.h's), the current environment */
void ycc_views_link(const char *status, bool failed, const char *env);
/* the link's quality for the "link" view (api.c, from client/link_npf.h): the path (NPF_PATH_*), on a platform, the
 * transport's round trip and the core's answer to a ping (ms, -1 not known) */
void ycc_views_quality(int path, bool platform, int net_ms, int app_ms);

#endif
