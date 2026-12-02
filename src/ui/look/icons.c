/* Line icons and their rasterizer. See icons.h.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-render/src/draw/canvas.rs,
 * crates/winc-render/src/cache.rs, crates/winc-app/src/icons.rs and icons/settings.rs,
 * Apache-2.0. Modified: C, masks kept as CUI textures and tinted when drawn;
 * the sessions icon is ycode's own, in the same style. */
#include "ui/look/icons.h"
#include "ui/look/brandicons.h"
#include "ui/ui_internal.h"
#include <math.h>
#ifndef M_SQRT1_2
#define M_SQRT1_2 0.70710678118654752440   /* (MSVC defines it only with _USE_MATH_DEFINES) */
#endif
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define PI_F ((float)M_PI)
#define HALF_PI_F ((float)(M_PI / 2))
#define TAU_F ((float)(2 * M_PI))

/* ---- masks kept as textures ---- */

#define MASKS 256

typedef struct {
    uint64_t key;
    cui_texture tex;
    yc_irect area;
    uint64_t used;
} mask_entry;

static mask_entry masks[MASKS];
static uint64_t mask_clock;

static uint64_t hash_shapes(const yc_stroke *s, int n, float width, float scale) {
    uint64_t h = 1469598103934665603ull;
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < sizeof *s * (size_t)n; i++) h = (h ^ p[i]) * 1099511628211ull;
    p = (const unsigned char *)&width;
    for (size_t i = 0; i < sizeof width; i++) h = (h ^ p[i]) * 1099511628211ull;
    p = (const unsigned char *)&scale;
    for (size_t i = 0; i < sizeof scale; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h | 1;
}

void (*ui_icon_sink)(const yc_stroke *s, int n, float width, cui_color color);

void ui_stroke(cui_ctx *ui, const yc_stroke *s, int n, float width, cui_color color) {
    if (ui_icon_sink) { ui_icon_sink(s, n, width, color); return; }
    if (n <= 0 || color.a == 0) return;
    float scale = cui_dpi_scale(ui);
    if (scale <= 0) scale = 1;
    /* pad unused bytes so the hash sees only the shapes */
    yc_stroke *copy = cui_frame_alloc(ui, sizeof *copy * (size_t)n);
    memset(copy, 0, sizeof *copy * (size_t)n);
    for (int i = 0; i < n; i++) { copy[i].kind = s[i].kind; memcpy(copy[i].v, s[i].v, sizeof s[i].v); }
    uint64_t key = hash_shapes(copy, n, width, scale);
    mask_entry *e = NULL, *oldest = &masks[0];
    for (int i = 0; i < MASKS; i++) {
        if (masks[i].key == key) { e = &masks[i]; break; }
        if (masks[i].used < oldest->used) oldest = &masks[i];
    }
    if (!e) {
        yc_irect a;
        if (!yc_stroke_area(copy, n, width, scale, &a)) return;
        int w = a.x1 - a.x0, h = a.y1 - a.y0;
        if (w <= 0 || h <= 0 || w > 512 || h > 512) return;
        uint8_t *cov = malloc((size_t)w * (size_t)h);
        uint8_t *rgba = malloc((size_t)w * (size_t)h * 4);
        yc_stroke_mask(copy, n, width, scale, a, cov);
        for (int i = 0; i < w * h; i++) { rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255; rgba[i * 4 + 3] = cov[i]; }
        e = oldest;
        if (e->tex) cui_image_destroy(ui, e->tex);
        e->tex = cui_image_create(ui, w, h, rgba);
        e->area = a;
        e->key = key;
        free(cov);
        free(rgba);
        if (!e->tex) { e->key = 0; return; }
    }
    e->used = ++mask_clock;
    cui_rect r = { (float)e->area.x0 / scale, (float)e->area.y0 / scale, (float)(e->area.x1 - e->area.x0) / scale,
                   (float)(e->area.y1 - e->area.y0) / scale };
    cui_draw_image(ui, e->tex, r, (cui_rect){ 0, 0, 1, 1 }, CUI_CORNERS(0), color);
}

/* ---- the agents' and model makers' marks (look/brandicons.h): filled once a size, kept as textures ---- */

#define BRAND_MASKS 32   /* marks at a size kept; past them, the longest unused goes */
static struct { const yc_brand_icon *icon; int px; cui_texture tex; uint64_t used; } brands[BRAND_MASKS];


/* ---- ycode's own mark (packaging/icons/source/ycode-icon.svg): the Y, the prompt and the cursor on the dark tile.
 * The glyph's three shapes as the brand marks' polygons (brandfill.c), mapped onto the tile (its 412 units:
 * x * 1.373333, 12 + y * 1.373333); the tile is a rounded rect of radius 88/412. Keep in step with the SVG. */
static const uint16_t LOGO_POINTS[] = { 19879, 19822, 32331, 32273, 46967, 17637, 53520, 17637, 23156, 48002, 16602, 48002, 29054, 35550, 16602, 23098, 15947, 29215, 22937, 36205, 15947, 43196, 12670, 39919, 16384, 36205, 12670, 32492, 36044, 43633, 48933, 43633, 48933, 48002, 36044, 48002 };
static const uint16_t LOGO_LENGTHS[] = { 8, 6, 4 };
static const yc_brand_icon LOGO = { "ycode", LOGO_POINTS, LOGO_LENGTHS, 3, false };

static bool draw_mark(cui_ctx *ui, const yc_brand_icon *b, float x, float y, float size, cui_color c);

bool ui_icon_brand(cui_ctx *ui, const char *agent_or_model, float x, float y, float size, cui_color c) {
    return draw_mark(ui, yc_brand_for(agent_or_model), x, y, size, c);
}

/* the app's icon at (x, y), size points square: the tile's gradient (#27282b to #0c0d0f), its faint edge, the glyph in silver */
void ui_icon_logo(cui_ctx *ui, float x, float y, float size) {
    cui_rect r = { x, y, size, size };
    float radius = size * 88.0f / 412.0f;
    cui_draw_rect_gradient(ui, r, CUI_CORNERS(radius), (cui_color){ 0x27, 0x28, 0x2b, 255 }, (cui_color){ 0x0c, 0x0d, 0x0f, 255 });
    cui_draw_rect_border(ui, r, CUI_CORNERS(radius), (cui_color){ 0, 0, 0, 0 }, (cui_color){ 255, 255, 255, 18 }, 1);
    draw_mark(ui, &LOGO, x, y, size, (cui_color){ 0xe6, 0xe7, 0xea, 255 });   /* the silver gradient's middle (#fff to #c6c9ce) */
}

static bool draw_mark(cui_ctx *ui, const yc_brand_icon *b, float x, float y, float size, cui_color c) {
    if (!b || c.a == 0) return false;
    float scale = cui_dpi_scale(ui);
    if (scale <= 0) scale = 1;
    int px = (int)roundf(size * scale);
    if (px < 1 || px > YC_BRAND_MAX_PX) return false;
    int k = -1, oldest = 0;
    for (int i = 0; i < BRAND_MASKS && k < 0; i++) {
        if (brands[i].icon == b && brands[i].px == px) k = i;
        else if (brands[i].used < brands[oldest].used) oldest = i;
    }
    if (k < 0) {
        uint8_t *cov = malloc((size_t)px * (size_t)px), *rgba = malloc((size_t)px * (size_t)px * 4);
        if (!cov || !rgba) abort();
        bool ok = yc_brand_mask(b, px, cov);
        for (int i = 0; i < px * px; i++) { rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255; rgba[i * 4 + 3] = cov[i]; }
        k = oldest;
        if (brands[k].tex) cui_image_destroy(ui, brands[k].tex);
        brands[k].tex = ok ? cui_image_create(ui, px, px, rgba) : 0;
        brands[k].icon = brands[k].tex ? b : NULL;
        brands[k].px = px;
        free(cov);
        free(rgba);
        if (!brands[k].tex) return false;
    }
    brands[k].used = ++mask_clock;
    /* on whole pixels: a small mark stays sharp */
    cui_rect r = { roundf(x * scale) / scale, roundf(y * scale) / scale, (float)px / scale, (float)px / scale };
    cui_draw_image(ui, brands[k].tex, r, (cui_rect){ 0, 0, 1, 1 }, CUI_CORNERS(0), c);
    return true;
}

/* ---- shapes ---- */

#define LINE(a, b, c, d) ((yc_stroke){ YC_STROKE_LINE, { (a), (b), (c), (d), 0 } })
#define CIRCLE(x, y, r) ((yc_stroke){ YC_STROKE_CIRCLE, { (x), (y), (r), 0, 0 } })
#define ARC(x, y, r, f, t) ((yc_stroke){ YC_STROKE_ARC, { (x), (y), (r), (f), (t) } })

#define RING 5.5f          /* the circle of refresh and locate */

/* a rounded rectangle's outline: four sides and four corner arcs */
static int rounded_outline(yc_stroke *o, float x, float y, float w, float h, float r) {
    float right = x + w, bottom = y + h;
    o[0] = LINE(x + r, y, right - r, y);
    o[1] = ARC(right - r, y + r, r, -HALF_PI_F, 0);
    o[2] = LINE(right, y + r, right, bottom - r);
    o[3] = ARC(right - r, bottom - r, r, 0, HALF_PI_F);
    o[4] = LINE(right - r, bottom, x + r, bottom);
    o[5] = ARC(x + r, bottom - r, r, HALF_PI_F, PI_F);
    o[6] = LINE(x, bottom - r, x, y + r);
    o[7] = ARC(x + r, y + r, r, -PI_F, -HALF_PI_F);
    return 8;
}

/* the sidebar toggle, 16 x 14: a rounded frame with a bar for the sidebar,
 * through the frame when the sidebar shows, only its middle when hidden */
void ui_icon_sidebar(cui_ctx *ui, float cx, float cy, bool open, cui_color c) {
    yc_stroke s[9];
    float x = roundf(cx - 8.0f) + 0.75f, y = roundf(cy - 7.0f) + 1.0f, w = 16.0f - 1.5f, h = 12.0f, bar = x + 5.0f;
    int n = rounded_outline(s, x, y, w, h, 3.0f);
    s[n++] = open ? LINE(bar, y, bar, y + h) : LINE(bar - 1.0f, y + 3.5f, bar - 1.0f, y + h - 3.5f);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* the files view, about 13 x 14: two sheets, the back one showing its top and left edges */
void ui_icon_files(cui_ctx *ui, float cx, float cy, float k, cui_color c) {
    yc_stroke s[13];
    float x = cx - 6.25f * k, y = cy - 6.75f * k, r = 2.0f * k;
    float fx = x + 4.0f * k, fy = y + 3.5f * k, fw = 8.5f * k, fh = 10.0f * k;
    int n = rounded_outline(s, fx, fy, fw, fh, r);
    s[n++] = LINE(fx + 2.75f * k, fy + 3.75f * k, fx + fw - 2.75f * k, fy + 3.75f * k);
    s[n++] = LINE(fx + 2.75f * k, fy + 6.5f * k, fx + fw - 4.0f * k, fy + 6.5f * k);
    s[n++] = ARC(x + r, y + r, r, -PI_F, -HALF_PI_F);
    s[n++] = LINE(x + r, y, fx + fw - 3.5f * k, y);
    s[n++] = LINE(x, y + r, x, fy + fh - 3.5f * k);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* the magnifier, about 13 x 13 */
void ui_icon_search(cui_ctx *ui, float cx, float cy, float k, cui_color c) {
    float ox = cx - k, oy = cy - k, r = 4.75f * k, d = r * (float)M_SQRT1_2;
    yc_stroke s[2] = { CIRCLE(ox, oy, r), LINE(ox + d + 0.5f, oy + d + 0.5f, cx + 5.75f * k, cy + 5.75f * k) };
    ui_stroke(ui, s, 2, YC_STROKE_W, c);
}

/* git, about 14 x 14: a trunk, two commits and a quarter arc, on a 24 x 24 grid */
void ui_icon_git(cui_ctx *ui, float cx, float cy, float k, cui_color c) {
    float unit = 0.7f * k, r = 3.0f * unit;
#define AT(px, py) (cx + ((px) - 12.0f) * unit), (cy + ((py) - 12.0f) * unit)
    float tip[2] = { AT(18.0f, 6.0f) }, base[2] = { AT(6.0f, 18.0f) }, top[2] = { AT(6.0f, 3.0f) }, bend[2] = { AT(9.0f, 9.0f) };
#undef AT
    yc_stroke s[4] = { LINE(top[0], top[1], top[0], base[1] - r), CIRCLE(tip[0], tip[1], r), CIRCLE(base[0], base[1], r),
                       ARC(bend[0], bend[1], 9.0f * unit, 0, HALF_PI_F) };
    ui_stroke(ui, s, 4, YC_STROKE_W, c);
}

/* the sessions view (ycode's): a speech bubble with two lines of text, the size of the files icon */
void ui_icon_sessions(cui_ctx *ui, float cx, float cy, float k, cui_color c) {
    yc_stroke s[12];
    float x = cx - 6.5f * k, y = cy - 6.0f * k, w = 13.0f * k, h = 10.0f * k, r = 3.0f * k;
    float right = x + w, bottom = y + h, tail = x + 4.0f * k;
    int n = 0;
    s[n++] = LINE(x + r, y, right - r, y);
    s[n++] = ARC(right - r, y + r, r, -HALF_PI_F, 0);
    s[n++] = LINE(right, y + r, right, bottom - r);
    s[n++] = ARC(right - r, bottom - r, r, 0, HALF_PI_F);
    s[n++] = LINE(right - r, bottom, tail + 3.0f * k, bottom);
    s[n++] = LINE(tail + 3.0f * k, bottom, tail, bottom + 2.75f * k);   /* the tail */
    s[n++] = LINE(tail, bottom + 2.75f * k, tail, bottom);
    s[n++] = LINE(tail, bottom, x + r, bottom);
    s[n++] = ARC(x + r, bottom - r, r, HALF_PI_F, PI_F);
    s[n++] = LINE(x, bottom - r, x, y + r);
    s[n++] = ARC(x + r, y + r, r, -PI_F, -HALF_PI_F);
    s[n++] = LINE(x + 3.25f * k, y + 4.0f * k, right - 3.25f * k, y + 4.0f * k);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

void ui_icon_plus(cui_ctx *ui, float cx, float cy, float size, cui_color c) {
    float h = size / 2;
    yc_stroke s[2] = { LINE(cx - h, cy, cx + h, cy), LINE(cx, cy - h, cx, cy + h) };
    ui_stroke(ui, s, 2, YC_STROKE_W, c);
}

void ui_icon_close(cui_ctx *ui, float cx, float cy, float size, cui_color c) {
    float h = size / 2;
    yc_stroke s[2] = { LINE(cx - h, cy - h, cx + h, cy + h), LINE(cx - h, cy + h, cx + h, cy - h) };
    ui_stroke(ui, s, 2, YC_STROKE_W, c);
}

/* maximize: two arrows from the middle out to opposite corners (the terminal panel's); restore: the
 * same two lines with their heads at the middle, pointing in */
void ui_icon_maximize(cui_ctx *ui, float cx, float cy, bool restore, cui_color c) {
    float o = restore ? 1.0f : 5.5f, h = restore ? 3.5f : -3.5f;   /* where the heads are, and which way they open */
    yc_stroke s[6] = { LINE(cx + 1, cy - 1, cx + 5.5f, cy - 5.5f), LINE(cx + o, cy - o, cx + o + h, cy - o), LINE(cx + o, cy - o, cx + o, cy - o - h),
                       LINE(cx - 1, cy + 1, cx - 5.5f, cy + 5.5f), LINE(cx - o, cy + o, cx - o - h, cy + o), LINE(cx - o, cy + o, cx - o, cy + o + h) };
    ui_stroke(ui, s, 6, YC_STROKE_W, c);
}

/* a V pointing right, turned clockwise by angle; size is the span between the open ends */
void ui_icon_chevron(cui_ctx *ui, float cx, float cy, float size, float angle, cui_color c) {
    float a = size / 2, b = size / 4, sn = sinf(angle), cs = cosf(angle);
    float p[3][2] = { { -b, -a }, { b, 0 }, { -b, a } };
    for (int i = 0; i < 3; i++) {
        float x = p[i][0], y = p[i][1];
        p[i][0] = cx + x * cs - y * sn;
        p[i][1] = cy + x * sn + y * cs;
    }
    yc_stroke s[2] = { LINE(p[0][0], p[0][1], p[1][0], p[1][1]), LINE(p[1][0], p[1][1], p[2][0], p[2][1]) };
    ui_stroke(ui, s, 2, YC_CHEVRON_W, c);
}

/* three dots, 12 x 2: zero length lines stroked 2 wide */
void ui_icon_more(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[3] = { LINE(cx - 4.5f, cy, cx - 4.5f, cy), LINE(cx, cy, cx, cy), LINE(cx + 4.5f, cy, cx + 4.5f, cy) };
    ui_stroke(ui, s, 3, 2.0f, c);
}

/* a sheet with its top right corner folded, 10 x 12 */
static int page(yc_stroke *o, float cx, float cy) {
    float left = cx - 5, top = cy - 6, right = cx + 5, bottom = cy + 6, r = 1.5f, fold = 3.5f;
    o[0] = LINE(left + r, top, right - fold, top);
    o[1] = LINE(right - fold, top, right, top + fold);
    o[2] = LINE(right, top + fold, right, bottom - r);
    o[3] = ARC(right - r, bottom - r, r, 0, HALF_PI_F);
    o[4] = LINE(right - r, bottom, left + r, bottom);
    o[5] = ARC(left + r, bottom - r, r, HALF_PI_F, PI_F);
    o[6] = LINE(left, bottom - r, left, top + r);
    o[7] = ARC(left + r, top + r, r, -PI_F, -HALF_PI_F);
    return 8;
}

void ui_icon_add_file(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[10];
    int n = page(s, cx, cy);
    s[n++] = LINE(cx - 2.25f, cy + 1, cx + 2.25f, cy + 1);
    s[n++] = LINE(cx, cy + 1 - 2.25f, cx, cy + 1 + 2.25f);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

void ui_icon_add_folder(cui_ctx *ui, float cx, float cy, cui_color c) {
    float left = cx - 6.5f, top = cy - 5.5f, right = cx + 6.5f, bottom = cy + 5.5f, r = 1.5f, shoulder = top + 2;
    yc_stroke s[12] = {
        ARC(left + r, top + r, r, -PI_F, -HALF_PI_F),
        LINE(left + r, top, left + 4.5f, top),
        LINE(left + 4.5f, top, left + 6.5f, shoulder),
        LINE(left + 6.5f, shoulder, right - r, shoulder),
        ARC(right - r, shoulder + r, r, -HALF_PI_F, 0),
        LINE(right, shoulder + r, right, bottom - r),
        ARC(right - r, bottom - r, r, 0, HALF_PI_F),
        LINE(right - r, bottom, left + r, bottom),
        ARC(left + r, bottom - r, r, HALF_PI_F, PI_F),
        LINE(left, bottom - r, left, top + r),
        LINE(cx - 2.25f, cy + 1, cx + 2.25f, cy + 1),
        LINE(cx, cy + 1 - 2.25f, cx, cy + 1 + 2.25f),
    };
    ui_stroke(ui, s, 12, YC_STROKE_W, c);
}

/* 7/8 of a circle from 3 o'clock, ending in a square arrow; turn: whole turns for the spinning one */
void ui_icon_refresh(cui_ctx *ui, float cx, float cy, float turn, cui_color c) {
    float r = RING, t = turn - floorf(turn), angle = t * 2.0f * PI_F;
    if (angle >= PI_F) angle -= 2.0f * PI_F;
    float sn = sinf(angle), cs = cosf(angle);
#define AT(px, py, ox, oy) do { float _x = (px), _y = (py); ox = cx + _x * cs - _y * sn; oy = cy + _x * sn + _y * cs; } while (0)
    float ex, ey, tx, ty, ux, uy, lx, ly, tip_x = r, tip_y = -r * 0.45f, arm = 3.0f;
    AT(r * (float)M_SQRT1_2, -r * (float)M_SQRT1_2, ex, ey);
    AT(tip_x, tip_y, tx, ty);
    AT(tip_x, tip_y - arm, ux, uy);
    AT(tip_x - arm, tip_y, lx, ly);
#undef AT
    yc_stroke s[4] = { ARC(cx, cy, r, angle, angle + 1.75f * PI_F), LINE(ex, ey, tx, ty), LINE(tx, ty, ux, uy), LINE(tx, ty, lx, ly) };
    ui_stroke(ui, s, 4, YC_STROKE_W, c);
}

void ui_icon_collapse_all(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke card[8], marks[2] = { LINE(cx - 3.5f, cy - 6, cx + 3.5f, cy - 6), LINE(cx - 2.5f, cy + 1.5f, cx + 2.5f, cy + 1.5f) };
    rounded_outline(card, cx - 5.5f, cy - 3, 11, 9, 2);
    ui_stroke(ui, card, 8, YC_STROKE_W, c);
    ui_stroke(ui, marks, 2, YC_STROKE_W, c);
}

void ui_icon_locate(cui_ctx *ui, float cx, float cy, cui_color c) {
    float r = RING, in = RING - 3;
    yc_stroke s[5] = { CIRCLE(cx, cy, r), LINE(cx, cy - r, cx, cy - in), LINE(cx, cy + r, cx, cy + in),
                       LINE(cx - r, cy, cx - in, cy), LINE(cx + r, cy, cx + in, cy) };
    ui_stroke(ui, s, 5, YC_STROKE_W, c);
}

/* eight trapezoid teeth and a hub */
void ui_icon_gear(cui_ctx *ui, float cx, float cy, cui_color c) {
    float root = 4.6f, tip = 6.4f, hub = 1.9f, step = PI_F / 4.0f, base = step * 0.3f, top = step * 0.17f;
    float pts[32][2];
    for (int j = 0; j < 32; j++) {
        float a = (float)(j / 4) * step, ang, rr;
        switch (j % 4) {
        case 0: ang = a - base; rr = root; break;
        case 1: ang = a - top; rr = tip; break;
        case 2: ang = a + top; rr = tip; break;
        default: ang = a + base; rr = root; break;
        }
        pts[j][0] = cx + rr * cosf(ang);
        pts[j][1] = cy + rr * sinf(ang);
    }
    yc_stroke s[33];
    for (int i = 0; i < 32; i++) s[i] = LINE(pts[i][0], pts[i][1], pts[(i + 1) % 32][0], pts[(i + 1) % 32][1]);
    s[32] = CIRCLE(cx, cy, hub);
    ui_stroke(ui, s, 33, YC_STROKE_W, c);
}

void ui_icon_check(cui_ctx *ui, float cx, float cy, float size, cui_color c) {
    float h = size / 2;
    yc_stroke s[2] = { LINE(cx - h, cy, cx - h * 0.3f, cy + h * 0.65f), LINE(cx - h * 0.3f, cy + h * 0.65f, cx + h, cy - h * 0.7f) };
    ui_stroke(ui, s, 2, YC_STROKE_W, c);
}

/* Winc's icons for the source / split / preview switch (crates/winc-app/src/icons/settings.rs
 * code_scaled and eye, icons.rs split; Apache-2.0) */

/* code: < / >, 14 x 11 */
void ui_icon_code(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[5] = { LINE(cx - 3.5f, cy - 4, cx - 7, cy), LINE(cx - 7, cy, cx - 3.5f, cy + 4), LINE(cx + 3.5f, cy - 4, cx + 7, cy),
                       LINE(cx + 7, cy, cx + 3.5f, cy + 4), LINE(cx + 1.5f, cy - 5.5f, cx - 1.5f, cy + 5.5f) };
    ui_stroke(ui, s, 5, YC_STROKE_W, c);
}

/* split: the sidebar's rounded frame cut down the middle */
void ui_icon_split(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[9];
    float x = roundf(cx - 8.0f) + 0.75f, y = roundf(cy - 7.0f) + 1.0f, w = 16.0f - 1.5f, h = 12.0f, mid = roundf(x + w / 2) - 0.25f;
    int n = rounded_outline(s, x, y, w, h, 3.0f);
    s[n++] = LINE(mid, y, mid, y + h);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* eye, 15 x 9: two lids (arcs of radius 8.5, their centers 4 off the middle) and a round pupil */
void ui_icon_eye(cui_ctx *ui, float cx, float cy, cui_color c) {
    float corner = atan2f(4.0f, 7.5f);
    yc_stroke s[3] = { ARC(cx, cy + 4, 8.5f, -PI_F + corner, -corner), ARC(cx, cy - 4, 8.5f, corner, PI_F - corner), CIRCLE(cx, cy, 2) };
    ui_stroke(ui, s, 3, YC_STROKE_W, c);
}

/* ">_", 12 x 10: the terminal (ycode's own, in the strokes of the others) */
void ui_icon_terminal(cui_ctx *ui, float cx, float cy, cui_color c) {
    ui_icon_chevron(ui, cx - 3, cy - 1, 7, 0, c);
    cui_draw_rect(ui, (cui_rect){ cx + 0.5f, cy + 3, 5, 1.3f }, CUI_CORNERS(0.6f), c);
}

/* a funnel, 12 x 11 (ycode's own, in the strokes of the others): the session view's filter */
void ui_icon_filter(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[5] = { LINE(cx - 6, cy - 5, cx + 6, cy - 5), LINE(cx - 6, cy - 5, cx - 1.5f, cy), LINE(cx + 6, cy - 5, cx + 1.5f, cy),
                       LINE(cx - 1.5f, cy, cx - 1.5f, cy + 5.5f), LINE(cx + 1.5f, cy, cx + 1.5f, cy + 4) };
    ui_stroke(ui, s, 5, YC_STROKE_W, c);
}

/* the status bar's lock (Winc's status_lock and padlock, icons/settings.rs): a 9 x 12 padlock at 1.25,
 * its shackle's right end free when open */
void ui_icon_status_lock(cui_ctx *ui, float cx, float cy, bool open, cui_color c) {
    const float k = 1.25f, h = YC_STROKE_W / 2;
    cy -= 0.5f;
    float r = 2.25f * k, top = cy - 2.5f * k, seat = cy - 0.5f * k + h, free_end = open ? top + 0.5f * k : seat;
    yc_stroke s[12] = { ARC(cx, top, r, -PI_F, 0), LINE(cx - r, top, cx - r, seat), LINE(cx + r, top, cx + r, free_end),
                        LINE(cx, cy + 1.75f * k, cx, cy + 3 * k) };
    int n = 4;
    n += rounded_outline(s + n, cx - 4.5f * k + h, seat, 9 * k - 2 * h, 6 * k - 2 * h, 1.5f * k);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* ---- the search view's (Winc's icons/search.rs and icons.rs expand_all, Apache-2.0) ---- */

/* clear results, 12 x 12: three lines of text and a cross at the bottom right */
void ui_icon_clear_results(cui_ctx *ui, float cx, float cy, cui_color c) {
    float left = cx - 6, top = cy - 5, x = cx + 3, y = cy + 4, h = 2.25f;
    yc_stroke s[5] = { LINE(left, top, left + 11, top), LINE(left, top + 4, left + 7, top + 4), LINE(left, top + 8, left + 4, top + 8),
                       LINE(x - h, y - h, x + h, y + h), LINE(x - h, y + h, x + h, y - h) };
    ui_stroke(ui, s, 5, YC_STROKE_W, c);
}

/* expand all, the pair of collapse all: the same card, a plus in it */
void ui_icon_expand_all(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[11];
    int n = rounded_outline(s, cx - 5.5f, cy - 3, 11, 9, 2);
    s[n++] = LINE(cx - 3.5f, cy - 6, cx + 3.5f, cy - 6);
    s[n++] = LINE(cx - 2.5f, cy + 1.5f, cx + 2.5f, cy + 1.5f);
    s[n++] = LINE(cx, cy - 1, cx, cy + 4);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* files ignored: a file crossed by a slash */
void ui_icon_ignored_files(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[9];
    int n = rounded_outline(s, cx - 4.5f, cy - 6, 9, 12, 1.5f);
    s[n++] = LINE(cx - 6.5f, cy + 5.5f, cx + 6.5f, cy - 5.5f);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* replace (all: stacked), 12 x 12: a rounded box, an arrow coming from the top right, turning down
 * into it; stacked, the box lower and a line under it */
void ui_icon_replace(cui_ctx *ui, float cx, float cy, bool all, cui_color c) {
    float top = all ? cy - 2 : cy - 1, bottom = all ? cy + 4 : cy + 6, r = 2, arm = 2.25f, stem = cx, from = cy - 6, tip = top + 4;
    yc_stroke s[14] = { LINE(cx + 5.5f, from, stem + r, from), ARC(stem + r, from + r, r, -PI_F, -HALF_PI_F), LINE(stem, from + r, stem, tip),
                        LINE(stem - arm, tip - arm, stem, tip), LINE(stem + arm, tip - arm, stem, tip) };
    int n = 5 + rounded_outline(s + 5, cx - 6, top, 12, bottom - top, r);
    if (all) s[n++] = LINE(cx - 4, cy + 6.5f, cx + 4, cy + 6.5f);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* regular expression, about 12 x 12: a dot at the bottom left, a star at the top right (".*") */
void ui_icon_regex(cui_ctx *ui, float cx, float cy, cui_color c) {
    float sx = cx + 2, sy = cy - 2, r = 3.5f, dx = r * 0.866f, dy = r * 0.5f;
    yc_stroke s[3] = { LINE(sx, sy - r, sx, sy + r), LINE(sx - dx, sy - dy, sx + dx, sy + dy), LINE(sx - dx, sy + dy, sx + dx, sy - dy) };
    ui_stroke(ui, s, 3, YC_STROKE_W, c);
    cui_draw_rect(ui, (cui_rect){ cx - 3.5f - 1.375f, cy + 4 - 1.375f, 2.75f, 2.75f }, CUI_CORNERS(1.375f), c);
}

/* whole words: the bracket under the text, a line with both ends turned up, `width` wide */
void ui_icon_word_bracket(cui_ctx *ui, float cx, float y, float width, cui_color c) {
    float left = cx - width / 2, right = cx + width / 2;
    yc_stroke s[3] = { LINE(left, y - 2.5f, left, y), LINE(left, y, right, y), LINE(right, y, right, y - 2.5f) };
    ui_stroke(ui, s, 3, YC_STROKE_W, c);
}

/* ---- the Git view's (Winc's icons.rs and icons/search.rs, Apache-2.0) ---- */

/* a check box, 12 x 12 and corners of 3: on, an accent square with a white tick; some (a group
 * partly ticked), the square with a bar; off, a thin outline */
void ui_icon_checkbox(cui_ctx *ui, float cx, float cy, int state, cui_color accent, cui_color border, cui_color on_accent) {
    cui_rect r = { roundf(cx - 6), roundf(cy - 6), 12, 12 };
    if (state < 0) {
        yc_stroke s[8];
        rounded_outline(s, r.x + 0.5f, r.y + 0.5f, r.w - 1, r.h - 1, 3);
        ui_stroke(ui, s, 8, 1.0f, border);
        return;
    }
    cui_draw_rect(ui, r, CUI_CORNERS(3), accent);
    if (state > 0) {
        yc_stroke t[2] = { LINE(r.x + 3, r.y + 6.2f, r.x + 5.2f, r.y + 8.4f), LINE(r.x + 5.2f, r.y + 8.4f, r.x + 9.2f, r.y + 3.8f) };
        ui_stroke(ui, t, 2, 1.5f, on_accent);
    } else {
        yc_stroke t[1] = { LINE(r.x + 3, r.y + 6, r.x + 9, r.y + 6) };
        ui_stroke(ui, t, 1, 1.5f, on_accent);
    }
}

/* open the file: the page with an arrow to its top right */
void ui_icon_open_file(cui_ctx *ui, float cx, float cy, cui_color c) {
    float x = cx - 0.25f, y = cy + 1.25f, r = 2.25f;
    yc_stroke s[11];
    int n = page(s, cx, cy);
    s[n++] = LINE(x - r, y + r, x + r, y - r);
    s[n++] = LINE(x - 0.75f, y - r, x + r, y - r);
    s[n++] = LINE(x + r, y - r, x + r, y + 0.75f);
    ui_stroke(ui, s, n, YC_STROKE_W, c);
}

/* discard (Winc's rollback), 12 x 10: an arrow that turns back to the left */
void ui_icon_discard(cui_ctx *ui, float cx, float cy, cui_color c) {
    yc_stroke s[6] = { LINE(cx + 5, cy + 5, cx + 5, cy), LINE(cx + 5, cy, cx + 4, cy - 1.5f), LINE(cx + 4, cy - 1.5f, cx + 2.5f, cy - 2),
                       LINE(cx + 2.5f, cy - 2, cx - 5, cy - 2), LINE(cx - 5, cy - 2, cx - 2, cy - 5), LINE(cx - 5, cy - 2, cx - 2, cy + 1) };
    ui_stroke(ui, s, 6, YC_STROKE_W, c);
}

/* a branch, small (Winc's branch_small): the git shape at 0.56 */
void ui_icon_branch(cui_ctx *ui, float cx, float cy, cui_color c) { ui_icon_git(ui, cx, cy, 0.8f, c); }

void ui_icon_worktree(cui_ctx *ui, float cx, float cy, cui_color c) {   /* two linked boxes (the Git view's worktrees, the status bar) */
    cui_draw_rect_border(ui, (cui_rect){ cx - 6, cy - 6, 6.5f, 6.5f }, CUI_CORNERS(1.5f), (cui_color){ 0, 0, 0, 0 }, c, 1.2f);
    cui_draw_rect_border(ui, (cui_rect){ cx - 0.5f, cy - 0.5f, 6.5f, 6.5f }, CUI_CORNERS(1.5f), (cui_color){ 0, 0, 0, 0 }, c, 1.2f);
}

/* a folder's outline, 13 x 11 (the add-folder icon's folder, no plus) */
void ui_icon_folder_line(cui_ctx *ui, float cx, float cy, cui_color c) {
    float left = cx - 6.5f, top = cy - 5.5f, right = cx + 6.5f, bottom = cy + 5.5f, r = 1.5f, shoulder = top + 2.0f;
    yc_stroke s[10] = { LINE(left + r, top, cx - 1.5f, top), LINE(cx - 1.5f, top, cx, shoulder), LINE(cx, shoulder, right - r, shoulder),
                        ARC(right - r, shoulder + r, r, -HALF_PI_F, 0), LINE(right, shoulder + r, right, bottom - r), ARC(right - r, bottom - r, r, 0, HALF_PI_F),
                        LINE(right - r, bottom, left + r, bottom), ARC(left + r, bottom - r, r, HALF_PI_F, PI_F), LINE(left, bottom - r, left, top + r),
                        ARC(left + r, top + r, r, -PI_F, -HALF_PI_F) };
    ui_stroke(ui, s, 10, YC_STROKE_W, c);
}

/* history: refresh's circle turning the other way, with the hands of a clock */
void ui_icon_history(cui_ctx *ui, float cx, float cy, cui_color c) {
    float r = RING, ex = cx - r * 0.70710678f, ey = cy - r * 0.70710678f, tx = cx - r, ty = cy - r * 0.45f, arm = 3;
    yc_stroke s[6] = { ARC(cx, cy, r, -0.75f * PI_F, PI_F), LINE(ex, ey, tx, ty), LINE(tx, ty, tx, ty - arm), LINE(tx, ty, tx + arm, ty),
                       LINE(cx, cy - r * 0.55f, cx, cy), LINE(cx, cy, cx + r * 0.45f, cy + r * 0.3f) };
    ui_stroke(ui, s, 6, YC_STROKE_W, c);
}
