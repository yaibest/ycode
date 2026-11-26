/* pixdiff: compares a screenshot of ycode with Winc's reference shot of the
 * same state (research/ycode-ade-设计.html, section 8) at three levels:
 *
 *   L2 color      a pixel flat in both images (its 3x3 neighbourhood one
 *                 color) whose colors differ. 0 allowed.
 *   L1 geometry   a pixel of a pure color in both (5 or more of its 8
 *                 neighbours share it: inside a block, not on a blended edge)
 *                 whose colors differ: one image has a block where the other
 *                 has another, so an edge moved. 0 allowed.
 *   L3 edges      the other pixels whose largest channel differs by more than
 *                 16: text, icons and rounded edges, drawn by different
 *                 rasterizers (Winc: swash and zeno; CUI: stb_truetype and its
 *                 own coverage). Reported; with --strict-l3 they fail beyond
 *                 0.5 % or in a connected patch larger than 4 x 4.
 *
 *   pixdiff ref.png ours.png [-o diff.png] [-r name:x,y,w,h ...] [-q] [--strict-l3]
 *
 * Rects are in the images' pixels; each is judged on its own, then the whole
 * of them (or the whole image without -r). The diff image shows ours faded,
 * L1 in blue, L2 in red and L3 in yellow. Exit status 0 when every rect
 * passes, 1 when one does not, 2 on bad input. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define L3_DIFF 16
#define L3_SHARE 0.005
#define L3_PATCH 4
#define MAX_RECTS 64

typedef struct { char name[64]; int x, y, w, h; } rect;

typedef struct {
    long l1, l2, l3, flat, edge;   /* mismatches, and the pixels each level looked at */
    int patch_w, patch_h;          /* the largest L3 patch's bounding box */
} result;

static int W, H;
static const uint8_t *A, *B;       /* reference, ours: RGBA */

static uint32_t px(const uint8_t *img, int x, int y) {
    const uint8_t *p = img + ((size_t)y * (size_t)W + (size_t)x) * 4;
    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

static bool strict_l3;

/* 5 or more of the 8 neighbours inside r have the pixel's color */
static bool pure(const uint8_t *img, int x, int y, const rect *r) {
    uint32_t c = px(img, x, y);
    int same = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int xx = x + dx, yy = y + dy;
            if ((!dx && !dy) || xx < r->x || yy < r->y || xx >= r->x + r->w || yy >= r->y + r->h) continue;
            same += px(img, xx, yy) == c;
        }
    return same >= 5;
}

static bool flat(const uint8_t *img, int x, int y, const rect *r) {
    uint32_t c = px(img, x, y);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int xx = x + dx, yy = y + dy;
            if (xx < r->x || yy < r->y || xx >= r->x + r->w || yy >= r->y + r->h) continue;
            if (px(img, xx, yy) != c) return false;
        }
    return true;
}

static int channel_diff(int x, int y) {
    const uint8_t *p = A + ((size_t)y * (size_t)W + (size_t)x) * 4, *q = B + ((size_t)y * (size_t)W + (size_t)x) * 4;
    int d = 0;
    for (int k = 0; k < 3; k++) { int e = abs((int)p[k] - (int)q[k]); if (e > d) d = e; }
    return d;
}

/* kind of each pixel: 0 same, 1 L1, 2 L2, 3 L3 */
static uint8_t *kind;

static result judge(const rect *r) {
    result s;
    memset(&s, 0, sizeof s);
    for (int y = r->y; y < r->y + r->h; y++)
        for (int x = r->x; x < r->x + r->w; x++) {
            bool fa = flat(A, x, y, r), fb = flat(B, x, y, r), differ = px(A, x, y) != px(B, x, y);
            uint8_t k = 0;
            if (fa && fb) { s.flat++; if (differ) { s.l2++; k = 2; } }
            else if (differ && pure(A, x, y, r) && pure(B, x, y, r)) { s.l1++; k = 1; }
            else { s.edge++; if (channel_diff(x, y) > L3_DIFF) { s.l3++; k = 3; } }
            kind[(size_t)y * (size_t)W + (size_t)x] = k;
        }
    /* the largest connected patch of L3 pixels (8-connected), by its bounding box */
    int *stack = malloc(sizeof(int) * (size_t)r->w * (size_t)r->h * 2 + 16);
    uint8_t *seen = calloc((size_t)r->w * (size_t)r->h, 1);
    for (int y = r->y; y < r->y + r->h; y++)
        for (int x = r->x; x < r->x + r->w; x++) {
            size_t li = (size_t)(y - r->y) * (size_t)r->w + (size_t)(x - r->x);
            if (seen[li] || kind[(size_t)y * (size_t)W + (size_t)x] != 3) continue;
            int n = 0, x0 = x, x1 = x, y0 = y, y1 = y;
            stack[n++] = x; stack[n++] = y;
            seen[li] = 1;
            while (n) {
                int cy = stack[--n], cx = stack[--n];
                if (cx < x0) x0 = cx;
                if (cx > x1) x1 = cx;
                if (cy < y0) y0 = cy;
                if (cy > y1) y1 = cy;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = cx + dx, ny = cy + dy;
                        if (nx < r->x || ny < r->y || nx >= r->x + r->w || ny >= r->y + r->h) continue;
                        size_t ni = (size_t)(ny - r->y) * (size_t)r->w + (size_t)(nx - r->x);
                        if (seen[ni] || kind[(size_t)ny * (size_t)W + (size_t)nx] != 3) continue;
                        seen[ni] = 1;
                        stack[n++] = nx; stack[n++] = ny;
                    }
            }
            int pw = x1 - x0 + 1, ph = y1 - y0 + 1;
            if ((long)pw * ph > (long)s.patch_w * s.patch_h) { s.patch_w = pw; s.patch_h = ph; }
        }
    free(stack);
    free(seen);
    return s;
}

static bool passes(const result *s) {
    double share = s->edge ? (double)s->l3 / (double)s->edge : 0;
    bool l3 = share < L3_SHARE && s->patch_w <= L3_PATCH && s->patch_h <= L3_PATCH;
    return s->l1 == 0 && s->l2 == 0 && (l3 || !strict_l3);
}

static void report(const char *name, const result *s) {
    double share = s->edge ? 100.0 * (double)s->l3 / (double)s->edge : 0;
    printf("%-4s %-22s L1 %7ld  L2 %7ld / %-8ld  L3 %6.2f%% patch %dx%d\n", passes(s) ? "ok" : "FAIL", name, s->l1, s->l2, s->flat, share,
           s->patch_w, s->patch_h);
}

static bool parse_rect(const char *arg, rect *r) {
    const char *colon = strchr(arg, ':');
    const char *nums = colon ? colon + 1 : arg;
    size_t nl = colon ? (size_t)(colon - arg) : 0;
    if (nl >= sizeof r->name) nl = sizeof r->name - 1;
    memcpy(r->name, arg, nl);
    r->name[nl] = 0;
    if (!nl) snprintf(r->name, sizeof r->name, "%s", nums);
    return sscanf(nums, "%d,%d,%d,%d", &r->x, &r->y, &r->w, &r->h) == 4;
}

int main(int argc, char **argv) {
    const char *ref = NULL, *ours = NULL, *out = NULL;
    rect rects[MAX_RECTS];
    int nr = 0;
    bool quiet = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-r") && i + 1 < argc && nr < MAX_RECTS) {
            if (!parse_rect(argv[++i], &rects[nr])) { fprintf(stderr, "pixdiff: bad rect %s\n", argv[i]); return 2; }
            nr++;
        } else if (!strcmp(argv[i], "-q")) quiet = true;
        else if (!strcmp(argv[i], "--strict-l3")) strict_l3 = true;
        else if (!ref) ref = argv[i];
        else if (!ours) ours = argv[i];
        else { fprintf(stderr, "usage: pixdiff ref.png ours.png [-o diff.png] [-r name:x,y,w,h ...] [-q]\n"); return 2; }
    }
    if (!ref || !ours) { fprintf(stderr, "usage: pixdiff ref.png ours.png [-o diff.png] [-r name:x,y,w,h ...] [-q]\n"); return 2; }
    int wa, ha, wb, hb, n;
    uint8_t *a = stbi_load(ref, &wa, &ha, &n, 4), *b = stbi_load(ours, &wb, &hb, &n, 4);
    if (!a || !b) { fprintf(stderr, "pixdiff: cannot read %s\n", !a ? ref : ours); return 2; }
    if (wa != wb || ha != hb) { fprintf(stderr, "pixdiff: sizes differ: %dx%d and %dx%d\n", wa, ha, wb, hb); return 2; }
    W = wa; H = ha; A = a; B = b;
    kind = calloc((size_t)W * (size_t)H, 1);
    if (!nr) { rects[0] = (rect){ "whole", 0, 0, W, H }; nr = 1; }
    bool ok = true;
    result all;
    memset(&all, 0, sizeof all);
    for (int i = 0; i < nr; i++) {
        rect *r = &rects[i];
        if (r->x < 0) r->x = 0;
        if (r->y < 0) r->y = 0;
        if (r->x + r->w > W) r->w = W - r->x;
        if (r->y + r->h > H) r->h = H - r->y;
        if (r->w <= 0 || r->h <= 0) continue;
        result s = judge(r);
        if (!quiet || !passes(&s)) report(r->name, &s);
        ok = ok && passes(&s);
        all.l1 += s.l1; all.l2 += s.l2; all.l3 += s.l3; all.flat += s.flat; all.edge += s.edge;
        if ((long)s.patch_w * s.patch_h > (long)all.patch_w * all.patch_h) { all.patch_w = s.patch_w; all.patch_h = s.patch_h; }
    }
    if (nr > 1) report("(all)", &all);
    if (out) {
        uint8_t *d = malloc((size_t)W * (size_t)H * 4);
        for (size_t i = 0; i < (size_t)W * (size_t)H; i++) {
            uint8_t g = (uint8_t)((b[i * 4] * 30 + b[i * 4 + 1] * 59 + b[i * 4 + 2] * 11) / 100 / 3 + 20);
            uint8_t c[4] = { g, g, g, 255 };
            if (kind[i] == 1) { c[0] = 40; c[1] = 120; c[2] = 255; }
            else if (kind[i] == 2) { c[0] = 255; c[1] = 40; c[2] = 40; }
            else if (kind[i] == 3) { c[0] = 255; c[1] = 220; c[2] = 0; }
            memcpy(d + i * 4, c, 4);
        }
        stbi_write_png(out, W, H, 4, d, W * 4);
        free(d);
    }
    free(kind);
    stbi_image_free(a);
    stbi_image_free(b);
    return ok ? 0 : 1;
}
