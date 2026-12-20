/* Line icons: drawn with our rasterizer and blended the way Winc blends, they
 * must give the very pixels of Winc's own screenshot (tests/unit/data/winc).
 *
 * Where Winc puts them in that screenshot (logical points, 2x): the sidebar
 * toggle at (104, 26), 10 right of the window buttons' default end (80); the
 * view switch with two segments (files, search; the sample is no repository)
 * ends 8 from the sidebar card's right edge (297), so its segments start at
 * 229 and 259 and their icons are centered at 243 and 273, scaled 0.93. */
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include "ui/ui_internal.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

static kit_stroke shapes[64];
static int nshapes;
static float shape_width;

static void sink(const kit_stroke *s, int n, float width, cui_color color) {
    (void)color;
    memcpy(shapes, s, sizeof *s * (size_t)n);
    nshapes = n;
    shape_width = width;
}

/* pixels of the icon that differ from the screenshot; the icon is drawn over the flat color bg */
static int mismatches(const unsigned char *ref, int rw, int rh, kit_color color, uint32_t bg) {
    kit_irect a;
    if (!kit_stroke_area(shapes, nshapes, shape_width, 2.0f, &a)) return -1;
    int w = a.x1 - a.x0, h = a.y1 - a.y0, bad = 0, inked = 0;
    unsigned char *cov = malloc((size_t)w * (size_t)h);
    kit_stroke_mask(shapes, nshapes, shape_width, 2.0f, a, cov);
    for (int y = a.y0; y < a.y1; y++)
        for (int x = a.x0; x < a.x1; x++) {
            int c = cov[(y - a.y0) * w + (x - a.x0)];
            if (!c || x < 0 || y < 0 || x >= rw || y >= rh) continue;
            inked++;
            uint32_t want = kit_argb_over(bg, kit_alpha(color, (float)c / 255.0f));
            const unsigned char *p = ref + ((size_t)y * (size_t)rw + (size_t)x) * 3;
            if (p[0] != ((want >> 16) & 0xff) || p[1] != ((want >> 8) & 0xff) || p[2] != (want & 0xff)) bad++;
        }
    free(cov);
    return inked ? bad : -1;
}

static void icons_match(const char *theme, bool dark) {
    char path[1024];
    snprintf(path, sizeof path, "%s/tests/unit/data/winc/top-left-%s.png", YCODE_SOURCE_DIR, theme);
    int w, h, n;
    unsigned char *ref = stbi_load(path, &w, &h, &n, 3);
    CHECK(ref != NULL);
    if (!ref) return;
    /* the icons are checked, not the palette: a gray text keeps the hover over the card the pure white or black
     * Winc's pictures were taken with (the palette's ink takes the text's hue, Night's and Day's a little blue) */
    kit_theme_tokens t = *kit_theme_default(dark);
    t.text = dark ? kit_rgb_hex(0xD8D8D8) : kit_rgb_hex(0x272727);
    kit_palette p;
    kit_palette_build(&t, &p);
    uint32_t card = kit_argb(p.sidebar_bg), track = kit_argb_over(card, p.hover);
    uint32_t raised = dark ? kit_argb_over(track, kit_alpha(kit_rgb_hex(0xFFFFFF), 0.09f)) : 0xFFFFFFFFu;

    kit_icon_sidebar(NULL, 104, 26, true, kit_c(p.text_muted));
    int toggle = mismatches(ref, w, h, p.text_muted, card);
    kit_icon_files(NULL, 243, 26, 0.93f, kit_c(p.text_muted));
    int files = mismatches(ref, w, h, p.text_muted, raised);
    kit_icon_search(NULL, 273, 26, 0.93f, kit_c(p.text_muted));
    int search = mismatches(ref, w, h, p.text_muted, track);
    if (toggle || files || search) printf("  icons (%s): pixels off: toggle %d, files %d, search %d\n", theme, toggle, files, search);
    CHECK(toggle == 0);
    CHECK(files == 0);
    CHECK(search == 0);
    stbi_image_free(ref);
}

void test_icons(void) {
    kit_icon_sink = sink;
    icons_match("dark", true);
    icons_match("light", false);
    kit_icon_sink = NULL;
}
