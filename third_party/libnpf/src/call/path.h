/* A session's paths (architecture.md 2.3, 2.4): the direct path
 * (path_direct.c), the UDP relay (path_udp.c), the WS relay (path_ws.c), and
 * the manager (path_mgr.c): where AnLiu's datagrams go (pm_send), the name
 * of the path in use, the health rules (pm_tick), the decisions (pm_decide). */
#ifndef NPF_PATH_H
#define NPF_PATH_H

#include "npf/sys.h"
#include <stddef.h>
#include <stdint.h>

#include "npf/loop.h"
#include "npf/siv.h"
#include "npf/wsrelay.h"
#include "../node/relay_bind.h"

enum { PK_DIRECT, PK_UDP_RELAY, PK_WS_RELAY, PK_N };     /* kinds, by rank: direct > UDP relay > WS relay */
/* health: NEW not proven yet (a UDP relay binding, a WS relay not paired, a
 * direct path not checked: probed as in doubt, carries nothing), UP, SUSPECT
 * (silent while relied on: probed), DEAD (the verdict) */
enum { PH_NEW, PH_UP, PH_SUSPECT, PH_DEAD };
enum { PR_IDLE, PR_PRIMARY, PR_SECOND, PR_STANDBY };     /* the role the manager gives a path */

typedef struct npf_path npf_path;

/* tx / health events: by kind (path_direct_*, path_udp_*, path_ws_*), not a
 * vtable; the three kinds are fixed. Windows' headers make send a macro. */
void path_direct_tx(npf_path *p, const uint8_t *dgram, size_t len);
void path_udp_tx(npf_path *p, const uint8_t *dgram, size_t len);
void path_ws_tx(npf_path *p, const uint8_t *dgram, size_t len);
void path_direct_suspect(npf_path *p, int64_t quiet);
void path_udp_suspect(npf_path *p, int64_t quiet);
void path_ws_suspect(npf_path *p, int64_t quiet);
void path_direct_probe(npf_path *p);
void path_direct_dead(npf_path *p);

struct npf_path {                   /* the times: monotonic ms */
    uint8_t  kind, health, role;
    uint8_t  idle_doubt;            /* SUSPECT from silence with nothing in flight (pm_decide waits on its probes) */
    int64_t  since;                 /* up since */
    int64_t  last_rx;               /* the peer last heard on it (the UDP relay: its answers too; the WS relay: any frame) */
    int64_t  busy_since;            /* relied on with data in flight since; 0 no */
    int64_t  rt_ok;                 /* the last round trip proven (an echo, a BIND_ACK, the pairing) */
    int64_t  suspect_at;            /* SUSPECT since */
    int64_t  probe_at;              /* the next probe: SUSPECT, or probed while UP */
    int64_t  probe_until;           /* UP, probed (pm_probe) until then; 0 not */
};

/* The health rules (architecture.md 2.4), their times per kind (ms,
 * pm_rules_of): UP and relied on (pm_relied), a path goes SUSPECT when
 * silent for max(t_busy, 2 RTO) with data in flight, for t_idle without, or
 * without a round trip for t_consent (probed from half that: RFC 7675's
 * consent); SUSPECT (or NEW), it is probed every t_probe, a round trip
 * (pm_rt) brings it UP, t_verdict after it is DEAD. 0: no such rule
 * (t_busy: t_idle with data in flight too; t_probe, t_verdict: the path
 * probes and decides on its own) */
typedef struct pm_rules {
    int t_busy, t_idle, t_probe, t_verdict, t_consent;
} pm_rules;

extern const pm_rules pm_rules_of[PK_N];

/* the direct path (path_direct.c) */
typedef struct path_direct {
    npf_path p;
    int      fd;                    /* the main socket, or an S3 one the punch handed over (owned); -1 none */
    int      owned;
    struct sockaddr_storage addr;   /* the peer */
    npf_siv_keys keys;              /* PATH_CHECK / PATH_ECHO, from the E2E keys (the call's keys_ready) */
    uint64_t nonce;                 /* of the checks in flight (a new one each time it is in doubt) */
} path_direct;

/* the UDP relay (path_udp.c): its health is its binder's state (relay_bind.h):
 * NEW binding, UP bound, SUSPECT probing, DEAD given up */
typedef struct path_udp {
    npf_path p;
    relay_c  r;
    int      bad;                   /* the bad signs' weight within PU_BAD_WINDOW_MS of the first (path_udp_bad_sign) */
    int      bad_why;               /* ... which (NPF_UDPBAD_* bits) */
    int64_t  good_since;            /* carrying the session without a bad sign since (PU_GOOD_MS: the doubling forgotten) */
    int64_t  bad_from;
    int      no_rtt_told;           /* the "no round trip at all" sign given (once a call) */
    int64_t  pend_since;            /* (patch 0008) the signs made this session leave for the WS relay then; the node's
                                     * UDP relay found unreliable once the peer is heard there (path_udp_bad_seen), 0 none */
    int      pend_why, pend_last;   /* ... the signs (NPF_UDPBAD_* bits), the last one */
    int64_t  q_from;                /* the loss window (path_udp_quality): its start, AnLiu's counts then */
    uint64_t q_tx;
    uint32_t q_re;
} path_udp;

/* A UDP relay that answers its binds but loses the data (a proxy or a VPN passing a little UDP, an ISP dropping much
 * of it) is never found DEAD: its binds keep bringing it back. Its bad signs, while it carries the session, add up:
 * silent while relied on (PU_W_SILENT), the peer silent with data in flight (PU_W_PEER), a loss window with more
 * than PU_LOSS_PCT of the datagrams sent again (PU_W_LOSS); PU_BAD_MAX of weight within PU_BAD_WINDOW_MS make the
 * node's UDP relay unreliable for PU_BAD_MS (doubled each time after, twice at most; another network clears it):
 * it reports no UDP, its sessions ask for the WS relay (ycode's patch 0003) */
#define PU_BAD_MAX        3
#define PU_BAD_WINDOW_MS  60000
#define PU_W_SILENT       1
#define PU_W_PEER         2          /* data waiting PM_PEER_BUSY_MS and nothing back (a busy peer can do that once) */
#define PU_W_PEER_LONG    1          /* ... still nothing at PU_PEER_LONG_MS: enough with the first */
#define PU_PEER_LONG_MS   10000
#define PU_W_LOSS         3          /* ... only while nothing is delivered (PU_STALL_MS): congestion, which delivers on
                                      * at 98 % sent again, is no reason to leave UDP (WS meets the same congestion) */
#define PU_STALL_MS       5000       /* no delivery measured this long (AnLiu's bw_estimate_age_ms; none measured yet
                                      * counts only with no round trip either: a relay's plan rate loses bursts too) */
#define PU_LOSS_WINDOW_MS 5000
#define PU_LOSS_MIN_TX    20         /* datagrams a loss window needs for a verdict */
#define PU_LOSS_PCT       30
#define PU_NO_RTT_MS      5000       /* the session up this long, data in flight, not one round trip measured: the small
                                      * packets of the handshake passed, the data does not (PU_W_NO_RTT: at once) */
#define PU_W_NO_RTT       3
#define PU_BAD_MS         600000
#define PU_GOOD_MS        600000     /* the UDP relay carrying a session this long without a bad sign: the node's count
                                      * of findings back to 0 (the next span 10 min again, not doubled) */
struct anl_stats;
int  path_udp_bad_sign(struct npf_call *c, int weight, int sign, const char *why);   /* 1: the UDP relay given up for now */
void path_udp_bad_seen(struct npf_call *c);    /* (patch 0008) the peer heard on the WS relay: the verdict the node's */
int  path_udp_pending(const struct npf_call *c);   /* ... a verdict waiting: this session off the UDP relay */
void path_udp_bad_drop(struct npf_call *c);    /* ... the session ends never having heard it: the verdict dropped */
void path_udp_quality(struct npf_call *c, const struct anl_stats *st, int64_t now);

/* the WS relay (path_ws.c): a connection to the allocation's relay; p.since: the allocation came */
typedef struct path_ws {
    npf_path p;
    npf_wsr *wsr;                   /* the relay connection, NULL none (lost: connected again) */
    char     url[256];              /* the allocation's relay, for a connection lost after pairing */
    uint8_t  id[8];                 /* the allocation's id */
    npf_siv_keys keys;              /* ... its alloc_key's (LABEL_RELAY): the binds */
    uint64_t kseq;                  /* ... the last bind's (one each connection) */
    npf_timer t_flush;              /* the datagrams queued this turn of the loop go out in one write */
    int64_t  re_at;                 /* connected again after a loss; a connection made again: paired by then */
    int      paired_once;           /* it worked at least once */
    int      fails;                 /* connections made again in a row that did not pair (5: DEAD) */
} path_ws;

/* The manager (architecture.md 2.4): the paths in use by kind and where
 * pm_send sends: the WS relay alone; else the direct path, the UDP relay
 * standing by, or second (each datagram on both) while the direct path is
 * in doubt; else the UDP relay, bound or not */
typedef struct npf_pm {
    npf_path *p[PK_N];              /* NULL: none of that kind */
    npf_path *primary, *second;     /* pm_route's choice */
    int       fixed;                /* a direct connection's fixed direct path: no health rules */
    int64_t   heard_at;             /* the peer first heard (the session UP); < 0 not yet: nothing relied on */
    int64_t   peer_rx;              /* the peer's last datagram AnLiu took, on any path */
    int       peer_silent;          /* the platform was told the peer is silent (call_peer_watch) */
    int       peer_long;            /* ... and that silence counted again as long (patch 0003) */
    int64_t   peer_silent_at;       /* ... when it was told (the long one: PU_PEER_LONG_MS - PM_PEER_BUSY_MS after) */
    int64_t   peer_busy_since;      /* data in flight since (pm_peer_quiet); 0 none in flight */
    int64_t   check_at;             /* pm_check again */
    /* pm_decide's: the steps this loss of the UDP relay has had (PM_IN_PORTS,
     * PM_IN_PUNCH, PM_T_RETRY), the wait act_at ends (PM_IN_PORTS,
     * PM_IN_PUNCH, PM_W_STANDBY, PM_W_PROBE; on the WS relay: UDP tried
     * again), UDP tried again this long after the WS relay came */
    unsigned  tried, wait;
    int       udp_up_once;          /* the UDP relay was UP in this session (patch 0007: lost later, bound once more) */
    int64_t   act_at, udp_again;
    int       need, asks;           /* call_need: asked of the platform, how many times, */
    int64_t   ask_at;               /* ... again then */
} npf_pm;

/* pm_decide (architecture.md 3.6): its inputs (the caller; before the
 * accept; established; a punching round may still come; a hard-side punch
 * holds the NAT's ports; UDP works; UDP came back since the WS relay did;
 * tests: no UDP), its answer: what to ask the platform for, or to do now */
enum { PM_IN_CALLER = 1, PM_IN_HOLD = 2, PM_IN_UP = 4, PM_IN_PUNCH = 8, PM_IN_PORTS = 16, PM_IN_UDP = 32,
       PM_IN_UDP_BACK = 64, PM_IN_NOUDP = 128, PM_T_RETRY = 256, PM_W_STANDBY = 512, PM_W_PROBE = 1024 };
enum { PM_NONE, PM_NEED_UDP, PM_NEED_WS, PM_NEED_WS_ELSEWHERE, PM_NEED_UDP_BACK, PM_NEED_PATH_LOST, PM_NEED_RELEASE,
       PM_WAIT_PORTS, PM_WAIT_PUNCH, PM_RETRY, PM_REBIND, PM_PROBE, PM_STANDBY_ON, PM_DROP };
#define PM_WAIT_MS      15000       /* the UDP relay unreachable: a wait (the punch, the ports) at most this */
#define PM_UDP_AGAIN_MS 300000      /* on the WS relay while UDP works: the UDP relay tried again after this */
#define PM_STANDBY_MS   30000       /* the relay standing by after the direct path came up, then released */
#define PM_PROBE_MS     10000       /* ... once the direct path's check had an echo within this */
#define PM_PEER_BUSY_MS 5000        /* the peer heard on no path this long with data in flight, */
#define PM_PEER_IDLE_MS 30000       /* ... or this long without (AnLiu's keepalive is 15 s): silent */
#define PM_IDLE_ASK_MS  3000        /* the direct path in doubt from idle silence, no relay: its probes first, a relay
                                     * asked for when none echoed in this (a lost keepalive is no reason for one) */
int pm_decide(npf_pm *m, unsigned in, int64_t now);

/* the peer's silence (call_peer_watch): from when it counts, *quiet the
 * limit. With data in flight PM_PEER_BUSY_MS from the later of the peer's
 * last datagram and the data going in flight, as a path's busy silence
 * (pm_tick): after an idle spell, a request sent a moment ago is not a peer
 * silent all along; else PM_PEER_IDLE_MS from the last datagram */
int64_t pm_peer_quiet(npf_pm *m, int64_t now, uint32_t inflight, int64_t *quiet);

/* a path in use from now on (one of each kind), or no longer, its health: each changes the roles */
void pm_add(npf_pm *m, npf_path *p);
void pm_del(npf_pm *m, npf_path *p);
void pm_health(npf_pm *m, npf_path *p, int health);

/* the health rules' transitions (a path's own verdict: pm_health DEAD):
 * SUSPECT from now (the rules, or a reason of the path's own); probed while
 * UP for window ms (no doubt: the standby's check); a round trip proven: 1
 * when it brought the path UP. pm_tick: the rules at now, the next time
 * anything is due (INT64_MAX none) */
void pm_suspect(npf_pm *m, npf_path *p, int64_t now);
void pm_probe(npf_path *p, int64_t now, int64_t window);
int  pm_rt(npf_pm *m, npf_path *p, int64_t now);
int64_t pm_tick(npf_pm *m, int64_t now, uint32_t inflight, int rto);

/* the session relies on p: the health rules apply to it. Not before the
 * peer was heard: a peer not there yet (the caller waiting for a late
 * call_accepted) is no path's silence */
static inline int pm_relied(const npf_pm *m, const npf_path *p)
{
    return !m->fixed && m->heard_at >= 0 && (p->role == PR_PRIMARY || p->role == PR_SECOND);
}

static inline void pm_send(const npf_pm *m, const uint8_t *dgram, size_t len)
{
    npf_path *p;
    if ((p = m->primary)) {
        switch (p->kind) {
        case PK_DIRECT:    path_direct_tx(p, dgram, len); break;
        case PK_UDP_RELAY: path_udp_tx(p, dgram, len); break;
        case PK_WS_RELAY:  path_ws_tx(p, dgram, len); break;
        }
    }
    if ((p = m->second))
        path_udp_tx(p, dgram, len);     /* second is only the UDP relay */
}

/* the path in use: precisely ("p2p", "relay", "relay (binding)", "ws
 * relay", "direct", "none"), as people see it ("P2P", "Relayed", "Direct",
 * "none"), as npf.h's NPF_PATH_* (0 none) */
const char *pm_name(const npf_pm *m);
const char *pm_label(const npf_pm *m);
int pm_code(const npf_pm *m);

#endif
