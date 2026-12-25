/* Files with a channel's messages (plan 29 BR4; chanfiles.h), on the loop, the disk's part on the IO lane.
 *
 *   got: a message whose sender may ask (botchan.c) waits here -> each file of it fetched into <data>/bot-files/ (the
 *   adapter names a file by its ref, never a path) -> moved into the bot's inbox/ under a name of ours -> the message
 *   given, saying where they are, or why one is not. Later messages of that chat wait behind it. Pictures sent together
 *   come as several messages with one album: joined, ALBUM_WAIT after the last.
 *   sent: the reply tool's paths looked at (there, not too large; a tier lower: only from the bot's outbox/, by its real
 *   path) before anything goes; then each is a row of the outbox.
 *
 * inbox/ and outbox/ ignore themselves in git (a .gitignore of their own: the bots made before this too). */
#include "core/core_internal.h"
#include "core/bot/chanfiles.h"
#include "core/lanes.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define HELD_MAX 32                 /* messages waiting; past it one is given at once, its files left out (said) */
#define ALBUM_WAIT 1.5              /* seconds after an album's last message */
#define HELD_SECONDS 300            /* a message's files, all of them; past it given without the ones not here */
#define INBOX_MAX (200ll << 20)     /* a bot's inbox/, bytes; past it the oldest go */
#define INBOX_LOOK 20000            /* files looked at there; past it the rest are left as they are */
#define NAME_TRIES 1000

enum { F_NONE, F_GOING, F_HERE, F_NOT };

typedef struct held {
    int64_t no;
    yc_chan_msg m;
    struct { int64_t id; int state; char *temp; } f[YC_CH_FILES_MAX];
    double album_until, until;
    bool moving, ready;
    struct held *next;
} held;

static held *first;                 /* in the order they came */
static int nheld;
static int64_t next_no, next_fetch;
static uv_timer_t tick;
static bool tick_made;

static void look(void);
static void on_tick(uv_timer_t *t) { (void)t; look(); }

static void held_free(held *h) {
    yc_ch_event_free(&h->m.e);
    for (int i = 0; i < YC_CH_FILES_MAX; i++) { free(h->m.got[i].path); free(h->m.got[i].rel); free(h->m.got[i].why); free(h->f[i].temp); }
    free(h);
}

static bool same_place(const yc_chan_msg *a, const yc_chan_msg *b) { return a->chan == b->chan && !strcmp(a->e.place, b->e.place); }

static void file_not(held *h, int i, const char *why) {
    h->f[i].state = F_NOT;
    yb_replace(&h->m.got[i].why, why);
}

static void fetch(held *h, int i) {
    const yc_ch_file *x = &h->m.e.file[i];
    size_t max = yc_chan_take_max(h->m.chan);
    h->m.got[i].size = x->size;
    if (!max) { file_not(h, i, "files are not taken from this channel"); return; }
    if ((uint64_t)x->size > max) {
        char *why = yb_printf("over %d MB", (int)(max >> 20));
        file_not(h, i, why);
        free(why);
        return;
    }
    h->f[i].id = ++next_fetch;
    h->f[i].state = F_GOING;
    h->f[i].temp = yb_printf("%s/bot-files/in-%lld", CORE.data_dir, (long long)h->f[i].id);
    if (!yc_chan_fetch(h->m.chan, h->f[i].id, x->ref, h->f[i].temp)) file_not(h, i, "it could not be fetched");
}

/* ---- into inbox/, on the IO lane ---- */
typedef struct { char *temp, *name, *path, *rel; int64_t size; } moved;
typedef struct { int64_t no; char *dir; int n; moved f[YC_CH_FILES_MAX]; } move_job;

char *yc_chanfile_stat(const char *path, int64_t *size, int64_t *mtime) {
    uv_fs_t q;
    char *real = NULL;
    if (uv_fs_realpath(NULL, &q, path, NULL) == 0 && q.ptr) real = yb_strdup(q.ptr);
    uv_fs_req_cleanup(&q);
    if (!real) return NULL;
    bool file = uv_fs_stat(NULL, &q, real, NULL) == 0 && yb_fs_kind_of(real, false) == YB_FS_FILE;
    if (file) {
        *size = (int64_t)q.statbuf.st_size;
        *mtime = (int64_t)q.statbuf.st_mtim.tv_sec * 1000 + q.statbuf.st_mtim.tv_nsec / 1000000;
    }
    uv_fs_req_cleanup(&q);
    if (!file) { free(real); return NULL; }
    return real;
}

static bool own_folder(const char *dir, const char *name) {   /* inbox/ or outbox/, made, and left out of the bot's repository */
    char *d = yb_printf("%s/%s", dir, name), *ignore = yb_printf("%s/.gitignore", d);
    bool ok = yb_fs_mkdirs(d, YB_FS_SHARED, NULL);
    if (ok && !yb_fs_exists(ignore)) yb_fs_write_atomic(ignore, "*\n", 2, YB_FS_FILE_SHARED, NULL);
    free(d);
    free(ignore);
    return ok;
}

typedef struct { char *name; int64_t size, mtime; } entry;
static int by_age(const void *a, const void *b) {
    const entry *x = a, *y = b;
    return x->mtime < y->mtime ? -1 : x->mtime > y->mtime;
}

static void prune(const char *inbox, const move_job *j) {   /* the oldest gone until it is INBOX_MAX; what just came stays */
    uv_fs_t q;
    entry *all = NULL;
    int n = 0, cap = 0;
    int64_t sum = 0;
    if (uv_fs_scandir(NULL, &q, inbox, 0, NULL) >= 0) {
        uv_dirent_t d;
        while (n < INBOX_LOOK && uv_fs_scandir_next(&q, &d) != UV_EOF) {
            if (!strcmp(d.name, ".gitignore")) continue;
            char *path = yb_printf("%s/%s", inbox, d.name);
            uv_fs_t s;
            if (uv_fs_lstat(NULL, &s, path, NULL) == 0 && yb_fs_kind_of(path, false) == YB_FS_FILE) {
                if (n == cap) { cap = cap ? cap * 2 : 64; all = realloc(all, sizeof *all * (size_t)cap); if (!all) abort(); }
                all[n].name = path;
                path = NULL;
                all[n].size = (int64_t)s.statbuf.st_size;
                all[n].mtime = (int64_t)s.statbuf.st_mtim.tv_sec * 1000 + s.statbuf.st_mtim.tv_nsec / 1000000;
                sum += all[n++].size;
            }
            uv_fs_req_cleanup(&s);
            free(path);
        }
    }
    uv_fs_req_cleanup(&q);
    if (n) yb_qsort(all, (size_t)n, sizeof *all, by_age);
    for (int i = 0; i < n; i++) {
        bool fresh = false;
        for (int k = 0; k < j->n; k++) fresh |= j->f[k].path && !strcmp(j->f[k].path, all[i].name);
        if (sum > INBOX_MAX && !fresh && yb_fs_remove(all[i].name, NULL)) sum -= all[i].size;
        free(all[i].name);
    }
    free(all);
}

static void move_work(void *u) {
    move_job *j = u;
    char *inbox = yb_printf("%s/inbox", j->dir);
    bool ok = own_folder(j->dir, "inbox");
    for (int i = 0; i < j->n; i++) {
        moved *f = &j->f[i];
        int64_t mtime;
        const char *dot = strrchr(f->name, '.');
        int stem = dot && dot != f->name ? (int)(dot - f->name) : (int)strlen(f->name);
        for (int k = 1; ok && !f->path && k <= NAME_TRIES; k++) {
            char *name = k == 1 ? yb_strdup(f->name) : yb_printf("%.*s-%d%s", stem, f->name, k, f->name + stem);
            char *path = yb_printf("%s/%s", inbox, name);
            if (yb_fs_kind_of(path, false) == YB_FS_NONE) {
                if (yb_fs_rename(f->temp, path, NULL)) {
                    f->path = path;
                    path = NULL;
                    f->rel = yb_printf("inbox/%s", name);
                    free(yc_chanfile_stat(f->path, &f->size, &mtime));
                } else k = NAME_TRIES;
            }
            free(path);
            free(name);
        }
        if (!f->path) yb_fs_remove(f->temp, NULL);
    }
    if (ok) prune(inbox, j);
    free(inbox);
}

static void move_after(void *u, bool ran) {
    (void)ran;
    move_job *j = u;
    held *h = first;
    while (h && h->no != j->no) h = h->next;
    int at = 0;
    for (int i = 0; h && i < h->m.e.nfiles && at < j->n; i++) {   /* (the same ones, in the same order) */
        if (h->f[i].state != F_HERE) continue;
        moved *f = &j->f[at++];
        if (f->path) { h->m.got[i].path = f->path; h->m.got[i].rel = f->rel; h->m.got[i].size = f->size; f->path = f->rel = NULL; }
        else file_not(h, i, "it could not be saved");
    }
    if (h) h->ready = true;
    for (int i = 0; i < j->n; i++) { free(j->f[i].temp); free(j->f[i].name); free(j->f[i].path); free(j->f[i].rel); }
    free(j->dir);
    free(j);
    look();
}

static void drop_temp(void *u) { yb_fs_remove(u, NULL); }
static void drop_temp_after(void *u, bool ran) { (void)ran; free(u); }
static void drop_file(const char *temp) {
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YB_TASK_BACKGROUND, .flags = YB_TASK_KEEP }, drop_temp, drop_temp_after, yb_strdup(temp));
}

static void move(held *h) {
    char *dir = yc_bot_folder(h->m.bot);
    move_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    h->moving = true;
    j->no = h->no;
    for (int i = 0; i < h->m.e.nfiles; i++) {
        if (h->f[i].state != F_HERE) continue;
        j->f[j->n].temp = yb_strdup(h->f[i].temp);
        j->f[j->n++].name = yc_ch_file_name(h->m.e.file[i].name);
    }
    if (!dir || !j->n) {
        for (int i = 0; i < j->n; i++) { drop_file(j->f[i].temp); free(j->f[i].temp); free(j->f[i].name); }
        free(j);
        free(dir);
        h->ready = true;
        return;
    }
    j->dir = dir;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YB_TASK_VISIBLE, .flags = YB_TASK_KEEP, .serial = "bot-inbox" }, move_work, move_after, j);
}

/* ---- the ones waiting ---- */
static void look(void) {
    double now = yb_now();
    for (held *h = first; h; h = h->next) {
        if (h->moving || now < h->album_until) continue;
        bool going = false;
        for (int i = 0; i < h->m.e.nfiles; i++) {
            if (h->f[i].state != F_GOING) continue;
            if (now > h->until) file_not(h, i, "it did not come in time");   /* (it may still: yc_chanfile_fetched drops it) */
            else going = true;
        }
        if (!going) move(h);
    }
    for (held **pp = &first; *pp;) {   /* given in order, each chat's own */
        held *h = *pp;
        bool behind = false;
        for (held *b = first; b != h; b = b->next) behind |= same_place(&b->m, &h->m);
        if (!h->ready || behind) { pp = &h->next; continue; }
        *pp = h->next;
        nheld--;
        yc_botchan_deliver(&h->m);   /* (may bring one more in, at the end) */
        held_free(h);
        pp = &first;
    }
    if (!first && tick_made) uv_timer_stop(&tick);
}

int yc_chanfiles_hold(const yc_chan_msg *m) {
    const yc_ch_event *e = &m->e;
    held *last = NULL, *h;
    bool behind = false;
    for (h = first; h; last = h, h = h->next) {
        if (!same_place(&h->m, m)) continue;
        behind = true;
        if (!e->album || !h->m.e.album || strcmp(e->album, h->m.e.album) || strcmp(e->from_id, h->m.e.from_id) || h->moving) continue;
        for (int i = 0; i < e->nfiles; i++) {   /* one more of an album */
            yc_ch_event *to = &h->m.e;
            if (to->nfiles == YC_CH_FILES_MAX) { to->more_files++; continue; }
            int k = to->nfiles++;
            to->file[k] = (yc_ch_file){ .name = yb_strdup(e->file[i].name), .ref = yb_strdup(e->file[i].ref), .size = e->file[i].size };
            fetch(h, k);
        }
        h->m.e.more_files += e->more_files;
        if (!h->m.e.text[0] && e->text[0]) yb_replace(&h->m.e.text, e->text);
        h->album_until = yb_now() + ALBUM_WAIT;
        return YC_HOLD_JOINED;
    }
    if (!e->nfiles && !behind) return YC_HOLD_NOT;
    h = calloc(1, sizeof *h);
    if (!h) abort();
    h->no = ++next_no;
    h->m = *m;
    memset(h->m.got, 0, sizeof h->m.got);
    yc_ch_event_copy(&h->m.e, e);
    if (nheld >= HELD_MAX) {
        for (int i = 0; i < e->nfiles; i++) file_not(h, i, "too many files at once");
        yc_botchan_deliver(&h->m);
        held_free(h);
        return YC_HOLD_KEPT;
    }
    h->until = yb_now() + HELD_SECONDS;
    h->album_until = e->album ? yb_now() + ALBUM_WAIT : 0;
    if (last) last->next = h; else first = h;
    nheld++;
    for (int i = 0; i < e->nfiles; i++) fetch(h, i);
    if (!tick_made) { uv_timer_init(&CORE.loop, &tick); tick_made = true; }
    if (!uv_is_active((uv_handle_t *)&tick)) uv_timer_start(&tick, on_tick, 20, 100);
    return YC_HOLD_KEPT;
}

void yc_chanfile_fetched(int64_t chan, int64_t id, bool ok, const char *why) {
    for (held *h = first; h; h = h->next)
        for (int i = 0; i < h->m.e.nfiles; i++) {
            if (h->f[i].id != id || h->m.chan != chan || h->f[i].state != F_GOING) continue;
            if (ok) h->f[i].state = F_HERE;
            else {
                char *w = yb_printf("it could not be fetched%s%s", why ? ": " : "", why ? why : "");
                drop_file(h->f[i].temp);
                file_not(h, i, w);
                free(w);
            }
            return;   /* (given on the next tick: never from inside the channel's own input) */
        }
    char *late = yb_printf("%s/bot-files/in-%lld", CORE.data_dir, (long long)id);   /* its message went without it */
    drop_file(late);
    free(late);
}

void yc_chanfiles_shutdown(void) {
    while (first) { held *h = first; first = h->next; held_free(h); }
    nheld = 0;
    if (tick_made && !uv_is_closing((uv_handle_t *)&tick)) uv_close((uv_handle_t *)&tick, NULL);
}

void yc_chanfiles_fresh(const char *data_dir) {
    char *d = yb_printf("%s/bot-files", data_dir);
    yb_fs_rmtree(d, 2, NULL);
    yb_fs_mkdirs(d, YB_FS_PRIVATE, NULL);
    free(d);
}

/* ---- sent ---- */
bool yc_chanfile_picture(const char *name) {
    static const char *const ENDS[] = { ".jpg", ".jpeg", ".png", ".webp" };
    const char *dot = strrchr(name, '.');
    for (int i = 0; dot && i < 4; i++) {
        size_t k = 0;
        while (dot[k] && ENDS[i][k] && (dot[k] >= 'A' && dot[k] <= 'Z' ? dot[k] | 32 : dot[k]) == ENDS[i][k]) k++;
        if (!dot[k] && !ENDS[i][k]) return true;
    }
    return false;
}

typedef struct {
    int64_t thread, no, chan;
    char *ref, *text, *dir, *err;
    bool low;
    size_t max;
    int n;
    char *path[YC_CH_FILES_MAX];
    yc_out_file out[YC_CH_FILES_MAX];
} check_job;

static void check_work(void *u) {
    check_job *j = u;
    char *box = yb_printf("%s/outbox", j->dir), *under = NULL;
    if (yb_fs_kind_of(box, false) == YB_FS_DIR) {   /* (a link there is not it) */
        own_folder(j->dir, "outbox");
        uv_fs_t q;
        if (uv_fs_realpath(NULL, &q, box, NULL) == 0 && q.ptr) under = yb_strdup(q.ptr);
        uv_fs_req_cleanup(&q);
    }
    for (int i = 0; i < j->n && !j->err; i++) {
        char *full = yb_path_absolute(j->path[i]) ? yb_strdup(j->path[i]) : yb_printf("%s/%s", j->dir, j->path[i]);
        yc_out_file *f = &j->out[i];
        f->path = yc_chanfile_stat(full, &f->size, &f->mtime);
        size_t n = under ? strlen(under) : 0;
        bool inside = f->path && n && !strncmp(f->path, under, n) && (f->path[n] == '/' || f->path[n] == '\\');
        if (j->low && !inside)
            j->err = yb_printf("%s: in this conversation only files of your folder's outbox/ can be sent (their real place, no links out of it). Nothing was sent.", j->path[i]);
        else if (!f->path) j->err = yb_printf("%s: no such file. Nothing was sent.", j->path[i]);
        else if (!f->size) j->err = yb_printf("%s is empty. Nothing was sent.", j->path[i]);
        else if ((uint64_t)f->size > j->max) j->err = yb_printf("%s is %.1f MB: at most %d MB can be sent here. Nothing was sent.", j->path[i], (double)f->size / 1048576.0, (int)(j->max >> 20));
        free(full);
    }
    free(box);
    free(under);
}

static void check_after(void *u, bool ran) {
    check_job *j = u;
    yc_thread *t = yc_thread_get(j->thread);
    if (!ran && !j->err) j->err = yb_strdup("The files could not be looked at. Nothing was sent.");
    char *said = j->err ? NULL : t ? yc_botchan_reply_files(t, j->chan, j->ref, j->text, j->out, j->n) : yb_strdup("The conversation is gone. Nothing was sent.");
    char *ok = said ? NULL : yb_printf(j->n == 1 ? "Sent: the file is on its way. You are told if it does not arrive." : "Sent: %d files are on their way. You are told if one does not arrive.", j->n);
    yc_mcp_files_done(j->no, j->err ? j->err : said ? said : ok, j->err || said);
    free(said);
    free(ok);
    for (int i = 0; i < j->n; i++) { free(j->path[i]); free(j->out[i].path); }
    free(j->ref); free(j->text); free(j->dir); free(j->err);
    free(j);
}

char *yc_chanfiles_check(yc_thread *t, int64_t no, int64_t chan, const char *ref, const char *text, yyjson_val *files) {
    size_t i, n = yyjson_arr_size(files), max, pic;
    yyjson_val *x;
    yc_chan_file_max(chan, &max, &pic);
    if (!max) return yb_printf("Files cannot be sent on %s.", yc_ch_name(yc_chan_kind(chan)));
    if (n > YC_CH_FILES_MAX) return yb_printf("At most %d files a reply.", YC_CH_FILES_MAX);
    yyjson_arr_foreach(files, i, n, x)
        if (!yyjson_is_str(x) || !yyjson_get_len(x) || yyjson_get_len(x) > 4096 || strlen(yyjson_get_str(x)) != yyjson_get_len(x)) return yb_strdup("files is a list of paths.");
    int64_t bot = yc_bot_of_project(t->project);
    char *dir = bot ? yc_bot_folder(bot) : NULL;
    if (!dir) return yb_strdup("Only a bot can send files.");
    check_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->no = no;
    j->chan = chan;
    j->ref = yb_strdup(ref);
    j->text = yb_strdup(text);
    j->dir = dir;
    j->low = t->bot_low;
    j->max = max;
    yyjson_arr_foreach(files, i, n, x) j->path[j->n++] = yb_strdup(yyjson_get_str(x));
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YB_TASK_VISIBLE, .flags = YB_TASK_KEEP }, check_work, check_after, j);
    return NULL;
}
