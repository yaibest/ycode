/* Pictures as textures (RK_IMAGE: the core reads and decodes them, R1): a texture per key, made from the
 * copy's pixels when a version comes, which are then taken from the registry (ui_res_take), so they are
 * held once, on the GPU. At most PICTURES of them and PICTURE_BYTES of pixels; past either the least
 * recently used one not drawn this frame goes (its key's copy says which version it was, and is asked
 * again when it is shown next). UI thread. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICTURES 64
#define PICTURE_BYTES (96u << 20)   /* the textures' pixels */
/* batch 14 D6: the projects' pictures (RK_PROJECT_ICON, 64 x 64 at most) in a pool of their own, so a Dock of many
 * projects does not push a document's pictures out, nor they the Dock's */
#define ICONS 128
#define ICON_BYTES (2u << 20)
enum { POOL_PICTURES, POOL_ICONS, POOLS };
static const int pool_count[POOLS] = { PICTURES, ICONS };
static const size_t pool_bytes[POOLS] = { PICTURE_BYTES, ICON_BYTES };

typedef struct {
    int64_t root;
    int side;
    char *path;
    uint64_t ver;
    cui_texture tex;
    int w, h, ow, oh;
    size_t bytes;
    unsigned long used;
} picture;

static picture P[PICTURES + ICONS];   /* the pictures' pool, then the icons' */
static unsigned long frame_no;
static size_t pool_held[POOLS];
static int pool;   /* the pool the next find, room and drop are in (set by each entry point) */
#define held pool_held[pool]
static picture *pool_first(void) { return pool == POOL_ICONS ? &P[PICTURES] : &P[0]; }

void ui_pictures_frame(void) { frame_no++; }

static void drop(cui_ctx *ui, picture *p) {
    if (p->tex) cui_image_destroy(ui, p->tex);
    held -= p->bytes;
    free(p->path);
    memset(p, 0, sizeof *p);
}

static picture *find(int64_t root, int side, const char *path) {
    picture *q = pool_first();
    for (int i = 0; i < pool_count[pool]; i++) if (q[i].path && q[i].root == root && q[i].side == side && !strcmp(q[i].path, path)) return &q[i];
    return NULL;
}

/* room for `bytes` more: the least recently used, not drawn this frame, go */
static picture *room(cui_ctx *ui, size_t bytes) {
    for (;;) {
        picture *free_slot = NULL, *oldest = NULL, *q = pool_first();
        for (int i = 0; i < pool_count[pool]; i++) {
            if (!q[i].path) { if (!free_slot) free_slot = &q[i]; continue; }
            if (q[i].used != frame_no && (!oldest || q[i].used < oldest->used)) oldest = &q[i];
        }
        if (free_slot && held + bytes <= pool_bytes[pool]) return free_slot;
        if (!oldest) return free_slot;   /* all on screen: over the budget for now */
        drop(ui, oldest);
    }
}

/* a picture as the core sends one ("w \t h \t width \t height", a newline, the pixels) into the pool set as a texture, in place of
 * `old` (NULL none); NULL: it is not one (the old one stays), or there is no place */
static picture *keep(cui_ctx *ui, picture *old, int64_t root, const char *path, int side, uint64_t ver, const char *b, size_t n) {
    const char *nl = memchr(b, '\n', n);
    unsigned w = 0, h = 0, ow = 0, oh = 0;
    const size_t head = nl ? (size_t)(nl + 1 - b) : 0;
    if (!nl || sscanf(b, "%u\t%u\t%u\t%u", &w, &h, &ow, &oh) != 4 || !w || !h || w > 4096 || h > 4096 || n - head < (size_t)w * h * 4) return NULL;
    const size_t bytes = (size_t)w * h * 4;
    if (old) drop(ui, old);
    picture *p = room(ui, bytes);
    if (!p) return NULL;
    *p = (picture){ .root = root, .side = side, .path = yb_strdup(path), .ver = ver, .tex = cui_image_create(ui, (int)w, (int)h, b + head),
                    .w = (int)w, .h = (int)h, .ow = (int)ow, .oh = (int)oh, .bytes = bytes };
    held += bytes;
    return p;
}

/* a key's picture as a texture, in the pool set: made when a version comes, its pixels then let go of */
static ui_picture use(cui_ctx *ui, yc_rkey key, int64_t root, const char *path, int side, int prio) {
    ui_picture out = { 0 };
    const ui_res *r = ui_res_use(key, prio);
    picture *p = find(root, side, path);
    if (r->blob && r->ver && (!p || p->ver != r->ver)) {   /* a version's pixels: a texture of them */
        keep(ui, p, root, path, side, r->ver, r->blob, r->n);
        p = find(root, side, path);
        free(ui_res_take(key, NULL));   /* on the GPU now: not held twice */
    }
    if (pool == POOL_ICONS && r->state == RS_ERROR && p) drop(ui, p), p = NULL;   /* a project's "none" (its initials chosen): gone */
    if (p && p->tex) {
        p->used = frame_no;
        out.state = UI_PIC_READY;
        out.tex = p->tex;
        out.w = p->ow; out.h = p->oh;
        return out;
    }
    if (r->state == RS_ERROR) { out.state = UI_PIC_ERROR; out.error = r->error; return out; }
    if (r->taken && r->ver) ui_res_refetch(key);   /* its texture went (the budget): the pixels again */
    out.state = UI_PIC_LOADING;
    out.since = r->loading_since;
    return out;
}

ui_picture ui_picture_use(cui_ctx *ui, int64_t root, const char *path, int side, int prio) {
    ui_picture out = { 0 };
    bool net = path && !strncmp(path, "https://", 8);   /* F10: a picture from the network (root 0) */
    bool att = !root && !net && path && yb_path_absolute(path);   /* root 0 and a whole path: an attachment's (RK_ATTACHIMAGE) */
    if ((!root && !net && !att) || !path || !*path) { out.state = UI_PIC_ERROR; return out; }
    pool = POOL_PICTURES;
    return use(ui, (yc_rkey){ net ? RK_NETIMAGE : att ? RK_ATTACHIMAGE : RK_IMAGE, root, side, path }, root, path, side, prio);
}

/* ---- a changed picture, before and after (RK_DIFFIMAGE) ---- */

/* The one pair shown last (one diff is shown at a time): what is not in the textures, which are the pool's as any other's. */
static struct { yc_rkey key; char *path, *name[2], *why[2]; uint64_t ver; int kind[2]; } D;

static void pair_forget(void) {
    free(D.path);
    for (int i = 0; i < 2; i++) { free(D.name[i]); free(D.why[i]); }
    memset(&D, 0, sizeof D);
}

/* one of the two: its own part of the answer, b[0..n). A picture that is not whole is none that can be shown */
static void pair_side(cui_ctx *ui, int i, int kind, const char *b, size_t n) {
    free(D.why[i]);
    D.why[i] = NULL;
    picture *p = find(D.key.id, i, D.name[i]);
    if (p) drop(ui, p);
    D.kind[i] = kind;
    if (kind == YC_DIFFIMAGE_WHY) D.why[i] = yb_strndup(b, n);
    if (kind != YC_DIFFIMAGE_PICTURE) return;
    D.kind[i] = YC_DIFFIMAGE_WHY;
    p = keep(ui, NULL, D.key.id, D.name[i], i, 0, b, n);
    if (p) { D.kind[i] = YC_DIFFIMAGE_PICTURE; p->used = frame_no; }
}

bool ui_diff_pictures(cui_ctx *ui, int64_t id, int n, const char *path, ui_picture out[2]) {
    memset(out, 0, 2 * sizeof *out);
    pool = POOL_PICTURES;
    if (!D.path || D.key.id != id || D.key.n != n || strcmp(D.path, path)) {
        pair_forget();
        D.path = yb_strdup(path);
        D.key = (yc_rkey){ RK_DIFFIMAGE, id, n, D.path };
        for (int i = 0; i < 2; i++) D.name[i] = yb_printf("\x01%d\x01%d\x01%s", i, n, path);   /* (no file's path: the pool is by path) */
    }
    const ui_res *r = ui_res_use(D.key, YC_PRIO_VISIBLE);
    if (r->blob && r->ver && r->ver != D.ver) {
        const char *b = r->blob, *nl = memchr(b, '\n', r->n);
        const size_t head = nl ? (size_t)(nl + 1 - b) : 0, rest = r->n - head;
        int k0 = 0, k1 = 0;
        unsigned long long n0 = 0, n1 = 0;
        if (nl && sscanf(b, "%d\t%llu\t%d\t%llu", &k0, &n0, &k1, &n1) == 4 && n0 <= rest && n1 <= rest - n0) {
            pair_side(ui, 0, k0, b + head, (size_t)n0);
            pair_side(ui, 1, k1, b + head + n0, (size_t)n1);
            D.ver = r->ver;
        }
        free(ui_res_take(D.key, NULL));   /* on the GPU now: not held twice */
    }
    if (!D.ver) {
        for (int i = 0; i < 2; i++) {
            out[i].state = r->state == RS_ERROR ? UI_PIC_ERROR : UI_PIC_LOADING;
            out[i].error = r->error;
            out[i].since = r->loading_since;
        }
        if (r->taken && r->ver) ui_res_refetch(D.key);   /* (shown before, another pair since) */
        return r->state == RS_ERROR;
    }
    bool whole = true;
    for (int i = 0; i < 2; i++) {
        if (D.kind[i] == YC_DIFFIMAGE_NONE) { out[i].state = UI_PIC_NONE; continue; }
        if (D.kind[i] == YC_DIFFIMAGE_WHY) { out[i].state = UI_PIC_ERROR; out[i].error = D.why[i]; continue; }
        picture *p = find(id, i, D.name[i]);
        if (!p) { whole = false; continue; }   /* its texture went (the budget) */
        p->used = frame_no;
        out[i] = (ui_picture){ .state = UI_PIC_READY, .tex = p->tex, .w = p->ow, .h = p->oh };
    }
    if (!whole) { D.ver = 0; ui_res_refetch(D.key); }
    return whole;
}

/* batch 14 D6: a project's picture (RK_PROJECT_ICON), for its Dock tile; UI_PIC_ERROR: none, its initials */
ui_picture ui_project_picture(cui_ctx *ui, int64_t project, int side, int prio) {
    pool = POOL_ICONS;
    return use(ui, (yc_rkey){ RK_PROJECT_ICON, project, side, "" }, project, "icon", side, prio);
}

size_t ui_pictures_bytes(int *count) {   /* a document's pictures */
    int n = 0;
    for (int i = 0; i < PICTURES; i++) n += P[i].path != NULL;
    if (count) *count = n;
    return pool_held[POOL_PICTURES];
}

size_t ui_project_pictures_bytes(int *count) {   /* the projects' (batch 14 D6) */
    int n = 0;
    for (int i = PICTURES; i < PICTURES + ICONS; i++) n += P[i].path != NULL;
    if (count) *count = n;
    return pool_held[POOL_ICONS];
}
