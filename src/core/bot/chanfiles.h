/* Files with a channel's messages (plan 29 BR4, docs/design/bot/reach.md), both ways; the loop's. */
#ifndef YC_CHANFILES_H
#define YC_CHANFILES_H

#include "core/bot/channel.h"

struct ya_conv;
struct yyjson_val;

/* a message its sender may have answered (botchan.c judged it): given to the bot's thread once its files are here */
typedef struct yc_chan_msg {
    int64_t chan, bot, ev;
    bool owner, mine, low;            /* from the owner; in their private chat; a tier lower */
    yc_ch_event e;                    /* its own strings */
    struct { char *path, *rel, *why; int64_t size; } got[YC_CH_FILES_MAX];   /* as e.file: where it is (absolute; as the bot says it), or why it is not */
} yc_chan_msg;

/* it has files, or one before it from that chat still waits for its own: YC_HOLD_KEPT (its strings copied), given later to
 * yc_botchan_deliver; YC_HOLD_JOINED: one more of an album, part of that message now; YC_HOLD_NOT: give it now */
enum { YC_HOLD_NOT, YC_HOLD_KEPT, YC_HOLD_JOINED };
int yc_chanfiles_hold(const yc_chan_msg *m);
void yc_chanfiles_shutdown(void);
void yc_chanfiles_fresh(const char *data_dir);   /* IO lane, at start: the folder files are on their way in, emptied */

typedef struct yc_out_file { char *path; int64_t size, mtime; } yc_out_file;   /* one to send: its real path, as it was when it was given */

bool yc_chanfile_picture(const char *name);      /* by its ending: one a chat shows as a picture */

/* the reply tool's files: looked at on the IO lane, then sent (yc_botchan_reply_files) and the call no answered
 * (yc_mcp_files_done). NULL: that; else why not (malloc'd) */
char *yc_chanfiles_check(struct ya_conv *t, int64_t no, int64_t chan, const char *ref, const char *text, struct yyjson_val *files);

#endif
