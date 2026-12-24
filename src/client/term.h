/* The phone apps' terminals (plan 17 step 4; docs/mobile.md "终端"): the bytes of the shells a core runs for a folder,
 * kept for the app to read, with the offsets the protocol counts in (EV_TERM_DATA's ver, CMD_TERM_ACK). The app's
 * terminal view (SwiftTerm, termlib) parses them; this only holds and orders them.
 *
 * Shared between the client's loop (which writes what the core sends) and the app's thread (which reads), under the
 * one lock of this file (term.c's T.lock): a queue of bytes per terminal, nothing else. The core stops reading a shell
 * that is a credit ahead of what was acked, and acks follow what the app has read, so a terminal nobody reads holds at
 * most the credit (YCC_TERM_KEEP), never more. */
#ifndef YC_CLIENT_TERM_H
#define YC_CLIENT_TERM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YCC_TERMS_MAX 16                 /* terminals open at once (all folders); opening past them is refused */
#define YCC_TERM_KEEP ((size_t)1 << 20)  /* a terminal's bytes not read yet, at most (the core's credit, YC_TERM_CREDIT);
                                            past it the oldest go, counted (dropped) -- the core's credit keeps it from happening */

void ycc_term_reset(void);   /* every terminal gone (another environment, closing) */

/* ---- the loop's ---- */
/* a slot for root's terminal idx (0..YC_TERMS-1): its generation for CMD_TERM_OPEN, and the offset it holds (what to
 * ask for when it is opened again); -1 when there is no room. at: the root its shell starts in instead (a project
 * group's member), 0 root's own folder */
int ycc_term_open_slot(int64_t root, int idx, int64_t at, uint64_t *holds);
/* EV_TERM_DATA: bytes at offset at; false when it is not one of ours (another generation, closed) */
bool ycc_term_data(int64_t root, int idx, int gen, uint64_t at, const char *data, size_t n);
void ycc_term_exit(int64_t root, int idx, int gen, int status, const char *why, bool closed);   /* closed: EV_TERM_EXIT i2 */
void ycc_term_close_slot(int64_t root, int idx);
/* the terminals open, for opening again after the link came back: each one's root, idx, where it started, generation
 * and offset held */
int ycc_term_list(int64_t *roots, int *idxs, int64_t *ats, int *gens, uint64_t *holds, int cap);

/* ---- the app's ---- */
/* the bytes not read yet, at most cap, from *from on (what was read before is not given again); *from moves past them.
 * *exited / *status: the shell ended. Returns how many; 0 none. ack: set to the offset to acknowledge now (0: not yet) */
size_t ycc_term_take(int64_t root, int idx, char *out, size_t cap, uint64_t *from, bool *exited, int *status, uint64_t *ack, int *gen);

/* ---- either ---- */
typedef struct { bool open, exited, closed; int status, gen; uint64_t received, taken; size_t buffered; char why[200]; unsigned long dropped; } ycc_term_info;
bool ycc_term_info_of(int64_t root, int idx, ycc_term_info *out);

/* bytes the app's terminal view sent that are, whole, replies its emulator made on its own (device attributes, the
 * cursor's position, colors, a mode's report, focus): no one typed them, so they do not take the shell's size
 * (CMD_TERM_INPUT seq 1; core/term/termhost.c). For a view that sends both the same way (SwiftTerm's send) */
bool ycc_term_looks_reply(const char *s, size_t n);

#endif
