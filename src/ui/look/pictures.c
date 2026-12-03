/* Pictures as textures (RK_IMAGE: the core reads and decodes them, R1): a texture per key, made from the
 * copy's pixels when a version comes, which are then taken from the registry (ui_res_take), so they are
 * held once, on the GPU. At most PICTURES of them and PICTURE_BYTES of pixels; past either the least
 * recently used one not drawn this frame goes (its key's copy says which version it was, and is asked
 * again when it is shown next). UI thread. */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICTURES 64
#define PICTURE_BYTES (96u << 20)   /* the textures' pixels */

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

static picture P[PICTURES];
static unsigned long frame_no;
static size_t held;

void ui_pictures_frame(void) { frame_no++; }

static void drop(cui_ctx *ui, picture *p) {
    if (p->tex) cui_image_destroy(ui, p->tex);
    held -= p->bytes;
    free(p->path);
    memset(p, 0, sizeof *p);
}

static picture *find(int64_t root, int side, const char *path) {
    for (int i = 0; i < PICTURES; i++) if (P[i].path && P[i].root == root && P[i].side == side && !strcmp(P[i].path, path)) return &P[i];
    return NULL;
}

/* room for `bytes` more: the least recently used, not drawn this frame, go */
static picture *room(cui_ctx *ui, size_t bytes) {
    for (;;) {
        picture *free_slot = NULL, *oldest = NULL;
        for (int i = 0; i < PICTURES; i++) {
            if (!P[i].path) { if (!free_slot) free_slot = &P[i]; continue; }
            if (P[i].used != frame_no && (!oldest || P[i].used < oldest->used)) oldest = &P[i];
        }
        if (free_slot && held + bytes <= PICTURE_BYTES) return free_slot;
        if (!oldest) return free_slot;   /* all on screen: over the budget for now */
        drop(ui, oldest);
    }
}

ui_picture ui_picture_use(cui_ctx *ui, int64_t root, const char *path, int side, int prio) {
    ui_picture out = { 0 };
    bool net = path && !strncmp(path, "https://", 8);   /* F10: a picture from the network (root 0) */
    bool att = !root && !net && path && yc_path_absolute(path);   /* root 0 and a whole path: an attachment's (RK_ATTACHIMAGE) */
    if ((!root && !net && !att) || !path || !*path) { out.state = UI_PIC_ERROR; return out; }
    yc_rkey key = { net ? RK_NETIMAGE : att ? RK_ATTACHIMAGE : RK_IMAGE, root, side, path };
    const ui_res *r = ui_res_use(key, prio);
    picture *p = find(root, side, path);
    if (r->blob && r->ver && (!p || p->ver != r->ver)) {   /* a version's pixels: a texture of them */
        const char *b = r->blob, *nl = memchr(b, '\n', r->n);
        unsigned w = 0, h = 0, ow = 0, oh = 0;
        size_t head = nl ? (size_t)(nl + 1 - b) : 0;
        if (nl && sscanf(b, "%u\t%u\t%u\t%u", &w, &h, &ow, &oh) == 4 && w && h && w <= 4096 && h <= 4096 && r->n - head >= (size_t)w * h * 4) {
            size_t bytes = (size_t)w * h * 4;
            if (p) drop(ui, p);
            p = room(ui, bytes);
            if (p) {
                p->tex = cui_image_create(ui, (int)w, (int)h, b + head);
                p->root = root;
                p->side = side;
                p->path = yc_strdup(path);
                p->ver = r->ver;
                p->w = (int)w; p->h = (int)h; p->ow = (int)ow; p->oh = (int)oh;
                p->bytes = bytes;
                held += bytes;
            }
        }
        free(ui_res_take(key, NULL));   /* on the GPU now: not held twice */
    }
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

size_t ui_pictures_bytes(int *count) {
    int n = 0;
    for (int i = 0; i < PICTURES; i++) n += P[i].path != NULL;
    if (count) *count = n;
    return held;
}
