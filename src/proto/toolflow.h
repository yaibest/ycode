/* How much of a tools channel (CMD_TOOLS, EV_TOOLS) may be on its way: the sender counts what it sent, the other side says
 * what it has taken, and no more than a window lies between. So a side that is behind (a slow disk, a slow way) holds the
 * sender, and no queue builds up in front of everything else of the connection.
 *
 * The files' window follows the way: what it carried lately in a round trip and a little over it, at least
 * YC_TFLOW_MIN, at most YC_TFLOW_MAX. Without that a slow way would have megabytes of a file before a key pressed in a
 * terminal. The ports' and the requests' are fixed (the ports' engine holds itself: libyremote's session/fwd.h). Pure;
 * each side has one a channel it sends on, on the thread or under the lock it sends with. */
#ifndef YC_TOOLFLOW_H
#define YC_TOOLFLOW_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_TFLOW_MIN (256u << 10)
#define YC_TFLOW_MAX (4u << 20)
#define YC_TFLOW_FWD (2u << 20)
#define YC_TFLOW_FS (256u << 10)
#define YC_TFLOW_SAY (32u << 10)     /* the taker says how far it is each this many bytes */
#define YC_TOOLS_CHUNK (66u << 10)   /* a BYTES' most (libyremote's longest message and its head fit) */

typedef struct {
    uint64_t sent, taken;
    uint32_t win;
    bool grows;                      /* the files' */
    int rtt;                         /* ms, 0 not known */
    double at;                       /* the speed's quarter of a second began (0: none yet) */
    uint64_t at_taken;
    double bw[4];                    /* bytes a second in the last ones with something to send */
    int nbw;
    bool full;                       /* the window held it back since then */
} yc_tflow;

void yc_tflow_init(yc_tflow *f, int channel);        /* YC_TOOLCH_*: an opening's start */
bool yc_tflow_room(yc_tflow *f, size_t n);           /* n more may go (one always may when nothing is on its way) */
void yc_tflow_sent(yc_tflow *f, size_t n);
bool yc_tflow_taken(yc_tflow *f, uint64_t all, double now);   /* false: nonsense (more than was sent, or less than before) */
void yc_tflow_rtt(yc_tflow *f, int ms);

#endif
