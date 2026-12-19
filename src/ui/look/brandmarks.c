/* The agents' and model makers' marks (brandicons.h, brandfill.c) and ycode's own mark, drawn as tinted textures; the
 * line icons are cui-kit's (third_party/cui-kit: icons.c). Split out of icons.c on 2026-12-19 with the kit. */
#include "ui/look/brandicons.h"
#include "ui/ui_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint64_t mask_clock;   /* (the marks' own: the line icons' masks are counted in cui-kit) */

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

