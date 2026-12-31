/* (src/client/: the window's and the phone's) The client's copies of resources (research/ycode-异步资源设计.html 5): a view says, each frame it is
 * built, which keys it uses (ui_res_use); at the frame's end the registry subscribes to new ones,
 * tells the core of a changed priority, and lets go of keys unused for UI_RES_GRACE seconds. A key
 * let go of keeps its copy (a cache, within UI_RES_CACHE_BYTES), and a subscription again tells the
 * core which version it holds, so an unchanged one comes back as RES_SAME, nothing sent.
 *
 * "Unused" counts frames that were built: an idle window builds none, and keeps what it shows.
 * Not CUI: main.c gives the time and asks for a frame when the registry wants one. UI thread. */
#ifndef YC_UI_RES_H
#define YC_UI_RES_H

#include "base/hist.h"

#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>

#define UI_RES_GRACE 2.0                  /* seconds a key stays subscribed unused (the window's; ui_res_set_grace) */
#define UI_RES_CACHE_BYTES (32u << 20)    /* copies of keys let go of, at most */
#define UI_RES_CACHE_SECONDS 300.0
#define UI_RES_MAX 512                    /* keys known at once */

enum { RS_IDLE = 0, RS_LOADING, RS_READY, RS_ERROR };

typedef struct ui_res {
    yc_rkey key;            /* path owned */
    int state;              /* RS_* */
    bool refreshing;        /* ready, and asked again: shown as it is meanwhile */
    uint64_t ver;           /* of the data held; 0 none */
    const char *blob;       /* the data as it came, NUL ended; NULL none. The copy is its own: a kind's decode may cut it
                               in place (newlines into NULs) and point into it */
    size_t n;
    void *data;             /* the kind's decoded form (ui_res_kind), NULL none */
    const char *error;      /* RS_ERROR's reason */
    bool retrying;          /* RS_ERROR: a passing one, the core tries again (A5); what is held is old, not gone */
    double loading_since;   /* for kit_skeleton: placeholders after 150 ms */
    double asked_at;        /* V3: the data asked for (yb_now), its answer not here yet; 0 none */
    /* the registry's */
    int prio, sent_prio;
    bool subscribed;
    bool fresh_next;        /* ui_res_refresh while not subscribed: the next subscription asks for it computed again */
    bool taken;             /* its blob was handed over (ui_res_take): ver is still the version held, its data is not */
    bool refetch_next;      /* ui_res_refetch while not subscribed */
    unsigned long used_frame;
    double unused_since, let_go_at;
    struct ui_res *next;
} ui_res;

/* what a kind does with its data: decode once per version (into r->data, freed with free_data),
 * and update the read model from it (the agent catalog, a thread's branch) */
typedef struct {
    void *(*decode)(const ui_res *r);
    void (*free_data)(void *data);
    void (*changed)(const ui_res *r);
    void (*dropped)(const ui_res *r);   /* the copy is let go of for good (the cache, RES_GONE): what the model keeps of it goes */
    /* a streamed kind (RK_SEARCH): RES_DELTA's data was added to the blob from byte `from` on (the blob
     * may have moved): data takes it in. Without it, the whole is decoded again */
    void (*append)(const ui_res *r, void *data, size_t from);
} ui_res_kind;

void ui_res_kind_set(int kind, const ui_res_kind *k);

/* a key whose id is a root (or 0), no n, no path */
static inline yc_rkey ui_rkey(int kind, int64_t id) { yc_rkey k = { kind, id, 0, NULL }; return k; }
/* This frame uses key at prio (YC_PRIO_*): the copy, never NULL. Several uses in a frame: the best prio. */
const ui_res *ui_res_use(yc_rkey key, int prio);
const ui_res *ui_res_peek(yc_rkey key);   /* the copy without using it: NULL when none */
void ui_res_refresh(yc_rkey key);         /* ask the core to compute it again (the files behind it changed); not
                                             subscribed: when it is next */
/* how long a key stays subscribed unused: UI_RES_GRACE unless set (the phone's library keeps a thread it just left a
 * while: coming back is then no round trip over a slow link) */
void ui_res_set_grace(double seconds);
void ui_res_set_cache(size_t bytes, double seconds);   /* the copies let go of: their bytes and age at most (0: the defaults) */
/* let go of it now, not UI_RES_GRACE after its last use: a search replaced by another stops at once.
 * The copy stays cached; a use later subscribes again */
void ui_res_let_go(yc_rkey key);
/* Hands the copy's blob over (malloc'd, NUL ended, *n bytes): the editor takes a file's text, so it is
 * not held twice. The copy keeps its version and its decoded data (which must not point into the blob).
 * NULL when there is none (not in, or taken already). */
char *ui_res_take(yc_rkey key, size_t *n);
/* the data of the version held, sent again (after it was taken, and is needed again) */
void ui_res_refetch(yc_rkey key);
/* the copy does not fit what goes with it (a thread's pages and its index): its version forgotten and the data asked
 * for again from nothing, so even the same version comes again and replaces it; shown on meanwhile */
void ui_res_resync(yc_rkey key);
/* let go of it now and drop its copy: data used once (a backup looked at when a file opens). A use
 * later starts afresh. Pointers to it are no good after */
void ui_res_forget(yc_rkey key);
/* the copies of a kind go, their keys and what is to be asked of the core stay (after ui_res_reconnected(true): asked for
 * anew. A key forgotten there would lose that: the core, which has the subscription, would not answer it again) */
void ui_res_drop_copies(int kind);
void ui_res_frame_begin(void);
/* After the frame is built: subscribes, re-prioritizes, lets go. Returns the seconds until it needs a
 * frame built (a key's grace running out), or a negative number. */
double ui_res_frame_end(double now);
void ui_res_apply(const yc_msg *m);       /* EV_RES, EV_HELLO */
void ui_res_note_ver(yc_rkey key, uint64_t ver);   /* a change applied outside the snapshot (RK_ITEMS' EV_ITEM ...): the version held now */
void ui_res_hello(void);                  /* the first command to the core */
void ui_res_switch(void);                /* batch 9: another environment current: every copy dropped, the old core told */
void ui_res_reconnected(bool new_epoch);  /* the link back, or a new core: all in use subscribed again (versions dropped with a new core) */
uint64_t ui_res_epoch(void);              /* the core's, from EV_HELLO; 0 before */

typedef struct { int keys, keys_peak, subscribed; size_t cached_bytes; unsigned long subs, unsubs, snaps, sames, deltas, resyncs, takes, reconnects; double decode_max;
                 yb_hist first, refresh; unsigned long olds; } ui_res_stats;   /* olds: the core's kept results come old (V6) */   /* decode_max: the longest decode on the UI thread (s). V3: data asked for to its answer, with
                                                            * nothing shown meanwhile (first: placeholders) or the old copy shown (refresh) */
void ui_res_get_stats(ui_res_stats *out);
int ui_res_pending(bool tell);            /* keys the last frame used still waiting for data (a scene's shot waits for 0); tell: each to stderr */
/* where commands go: main.c gives yc_core_send, tests their own (the time comes with ui_res_frame_end) */
void ui_res_hooks(void (*send)(yc_msg *m));
void ui_res_home_hook(void (*send)(yc_msg *m), bool (*remote_on)(void));   /* this computer's kinds (proto/route.h
                                                                          * yc_res_home_kind): yc_home_send, yc_link_remote_on */
/* How a reason reads: core(raw) the core's ids ("core-...") in the window's language, too_many() the registry's own
 * "too many keys" (RS_ERROR of ui_res_use). Without them (NULL): as they come, "res-too-many" (a phone's client hands the
 * ids on to be translated there). main.c sets them before the first frame */
void ui_res_text_hook(const char *(*core)(const char *raw), const char *(*too_many)(void));
void ui_res_test_reset(void);

#endif
