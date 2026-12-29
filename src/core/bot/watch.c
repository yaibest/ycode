/* Commands kept running for a bot's automations (watch.h). Each is a shell in its bot's folder (shrun.h), what it says read at
 * most YC_SHRUN_READ bytes a second (then the pipe fills and the command waits), its lines kept by wakebuf.c. One that ends is
 * started again after 1, 2, 4 ... 60 s; given up after YC_WATCH_SHORTS ends in a row that came within YC_WATCH_SHORT. It has no
 * deadline, being meant to stay: what bounds it is how many there are, what is kept of its output, and that it goes, its whole
 * group, as soon as its automation is off, deleted or paused, and with the core, even one that crashed (shrun.h). */
#include "core/core_internal.h"
#include "core/bot/wakebuf.h"
#include "core/bot/watch.h"
#include "core/shrun.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

#define TAIL 400                    /* its last words, for why it was given up */

typedef struct {
    int64_t id, bot;                /* 0: a free place */
    char *cmd, *match;
    bool once, wanted;
    yc_shrun *c;                    /* NULL: not running now */
    double started, again_at, wait; /* again_at: the next start, wait: the pause before it */
    int shorts;                     /* ends in a row that came too soon */
    char *gave_up;                  /* why */
    bool came;                      /* (once) ended, with status */
    int status;
    double look_at;                 /* told then how it stands, 0 nobody asked */
    yc_wake lines;
    char tail[TAIL + 1];
} watch;

static watch W[YC_WATCH_MAX];

static watch *get(int64_t id) { for (int i = 0; id && i < YC_WATCH_MAX; i++) if (W[i].id == id) return &W[i]; return NULL; }

/* its last words as text: valid UTF-8 (a store and a message want no less), without the blanks at its end */
static const char *tail_of(watch *w) {
    static char out[TAIL + 1];
    size_t i = 0, n = strlen(w->tail), k = 0;
    if (n == TAIL) while (i < n && ((unsigned char)w->tail[i] & 0xC0) == 0x80) i++;   /* (cut in a character) */
    while (i < n) {
        unsigned char c = (unsigned char)w->tail[i];
        size_t l = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (l > 1 && (i + l > n || !yb_utf8_valid(w->tail + i, l))) { out[k++] = '?'; i++; continue; }
        while (l--) out[k++] = w->tail[i++];
    }
    while (k && (out[k - 1] == '\n' || out[k - 1] == '\r' || out[k - 1] == ' ')) k--;
    out[k] = 0;
    return out;
}

static void looked(watch *w, bool running, int64_t status) {
    if (!w->look_at) return;
    w->look_at = 0;
    yc_auto_watch_looked(w->id, running, (int)status, tail_of(w));
}

static void ended(void *u, int64_t status) {   /* its command is over and all it said read */
    watch *w = u;
    double now = yb_now();
    w->c = NULL;
    yc_wake_end(&w->lines, now, w->match);
    looked(w, false, status);
    if (w->once) { w->came = true; w->status = (int)status; return; }
    if (now - w->started >= YC_WATCH_SHORT) { w->shorts = 0; w->wait = 0; }
    else if (++w->shorts >= YC_WATCH_SHORTS) {
        const char *last = tail_of(w);
        w->gave_up = yb_printf("exit %lld%s%s", (long long)status, *last ? ": " : "", last);
        return;
    }
    w->wait = w->wait ? (w->wait * 2 > 60 ? 60 : w->wait * 2) : 1;
    w->again_at = now + w->wait;
}

static void keep_tail(watch *w, const char *s, size_t n) {
    size_t have = strlen(w->tail), take = n > TAIL ? TAIL : n, keep = have + take > TAIL ? TAIL - take : have;
    memmove(w->tail, w->tail + have - keep, keep);
    for (size_t i = 0; i < take; i++) { char ch = s[n - take + i]; w->tail[keep + i] = ch ? ch : '?'; }
    w->tail[keep + take] = 0;
}

static void said(void *u, const char *s, size_t n) {
    watch *w = u;
    yc_wake_feed(&w->lines, yb_now(), s, n, w->match);
    keep_tail(w, s, n);
}

static void forget(watch *w) {
    if (w->c) yc_shrun_end(w->c);   /* (nobody hears what it still says) */
    yc_wake_free(&w->lines);
    free(w->cmd); free(w->match); free(w->gave_up);
    memset(w, 0, sizeof *w);
}

static void begin(watch *w) {
    if (!yc_shrun_room()) { w->again_at = yb_now() + 1; return; }
    w->started = yb_now();
    w->tail[0] = 0;
    w->lines.npart = 0;
    char *dir = yc_bot_folder(w->bot), *err = NULL;
    w->c = yc_shrun_start(&(yc_shrun_opts){ .cmd = w->cmd, .dir = dir, .said = said, .ended = ended, .u = w }, &err);
    free(dir);
    if (w->c) return;
    yb_snprintf(w->tail, sizeof w->tail, "%s", err);
    free(err);
    ended(w, -1);
}

static bool same(const char *a, const char *b) { return !strcmp(a ? a : "", b ? b : ""); }

void yc_watch_begin(void) { for (int i = 0; i < YC_WATCH_MAX; i++) W[i].wanted = false; }

void yc_watch_want(int64_t id, int64_t bot, const char *cmd, const char *match, bool once) {
    watch *w = get(id);
    if (w && (!same(w->cmd, cmd) || !same(w->match, match) || w->once != once)) { double look = w->look_at; forget(w); w->look_at = look; }
    if (!w || !w->id) {
        for (int i = 0; !w && i < YC_WATCH_MAX; i++) if (!W[i].id) w = &W[i];
        if (!w) return;   /* (YC_WATCH_MAX: yc_auto_put refused more; one from an older record waits for a place) */
        w->id = id;
        w->bot = bot;
        w->cmd = yb_strdup(cmd);
        w->match = yb_strdup(match);
        w->once = once;
    }
    w->wanted = true;
    if (!w->c && !w->gave_up && !w->came && yb_now() >= w->again_at) begin(w);
}

void yc_watch_end(void) {
    double now = yb_now();
    for (int i = 0; i < YC_WATCH_MAX; i++) {
        watch *w = &W[i];
        if (!w->id) continue;
        if (!w->wanted) { forget(w); continue; }
        if (w->look_at && now >= w->look_at) looked(w, w->c != NULL, 0);
        if (w->c) yc_shrun_more(w->c);
    }
}

char *yc_watch_take(int64_t id, bool now_) {
    watch *w = get(id);
    double now = yb_now();
    if (!w) return now_ ? yb_strdup("") : NULL;
    return now_ || yc_wake_due(&w->lines, now) ? yc_wake_take(&w->lines, now) : NULL;
}

bool yc_watch_came(int64_t id, int *status, char **said) {
    watch *w = get(id);
    if (!w || !w->came) return false;
    *status = w->status;
    *said = yc_wake_take_last(&w->lines, yb_now());
    if (!**said && w->match && *w->tail) { free(*said); *said = yb_strdup(tail_of(w)); }
    return true;
}

bool yc_watch_gave_up(int64_t id, char **why) {
    watch *w = get(id);
    if (!w || !w->gave_up) return false;
    *why = yb_strdup(w->gave_up);
    return true;
}

bool yc_watch_look(int64_t id) {
    watch *w = get(id);
    if (!w || !w->c) return false;
    w->look_at = yb_now() + YC_WATCH_FIRST;
    return true;
}

int yc_watch_running(void) {
    int n = 0;
    for (int i = 0; i < YC_WATCH_MAX; i++) n += W[i].c != NULL;
    return n;
}

void yc_watch_stop_all(void) { for (int i = 0; i < YC_WATCH_MAX; i++) if (W[i].id) forget(&W[i]); }   /* (then yc_shrun_kill_all) */
