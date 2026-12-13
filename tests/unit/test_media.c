/* Pictures (media/image.c: Wuffs's PNG and JPEG, scaled down) and a Markdown file's links to them
 * (base/util.c yc_path_resolve). */
#include "unit.h"
#include "base/util.h"
#include "os/fs.h"
#include "media/image.h"
#include <stdlib.h>
#include <string.h>

static uint8_t *px_alloc(void *u, size_t n) { (void)u; return malloc(n); }
static void px_release(void *u, uint8_t *p, size_t n) { (void)u; (void)n; free(p); }

static bool resolves(const char *dir, const char *src, const char *want) {
    char out[256];
    bool ok = yc_path_resolve(dir, src, strlen(src), out, sizeof out);
    if (!want) return !ok;
    return ok && !strcmp(out, want);
}

void test_media(void) {
    printf("media: PNG and JPEG decoded, scaled down; links resolved\n");
    yc_png_alloc a = { px_alloc, px_release, NULL };
    {   /* F12: encoded as PNG and decoded back the same; a large one shrunk first */
        uint32_t w = 300, h = 200, bw = 0, bh = 0;
        uint8_t *px = malloc((size_t)w * h * 4);
        for (uint32_t i = 0; i < w * h; i++) { px[i * 4] = (uint8_t)i; px[i * 4 + 1] = (uint8_t)(i >> 3); px[i * 4 + 2] = 7; px[i * 4 + 3] = 255; }
        size_t n = 0, bn = 0;
        uint8_t *png = yc_png_encode(px, w, h, &n), *back = NULL;
        CHECK(png && n > 8 && yc_decode_png(png, n, &a, &bw, &bh, &back, &bn) && bw == w && bh == h && back && !memcmp(back, px, (size_t)w * h * 4));
        free(png); free(back);
        CHECK(!yc_png_encode(px, 0, h, &n) && !yc_png_encode(NULL, w, h, &n));
        free(px);
    }
    char *path = yc_printf("%s/tests/unit/data/images/t.png", YCODE_SOURCE_DIR);
    size_t n = 0;
    char *png = yc_fs_read(path, 1 << 20, &n);
    free(path);
    CHECK(png && yc_image_known((const uint8_t *)png, n));
    uint32_t w = 0, h = 0;
    uint8_t *px = NULL;
    size_t len = 0;
    CHECK(yc_decode_image((const uint8_t *)png, n, &a, &w, &h, &px, &len) && w == 3 && h == 2 && len == 24);
    CHECK(px && px[0] == 255 && px[1] == 0 && px[4 + 1] == 255 && px[8 + 2] == 255 && px[20 + 3] == 128);   /* red, green, blue; the last half clear */
    free(px);
    px = NULL;
    CHECK(!yc_decode_image((const uint8_t *)png, n / 2, &a, &w, &h, &px, &len) && !px);   /* cut in half: refused, nothing left over */
    free(png);
    path = yc_printf("%s/tests/unit/data/images/r16.jpg", YCODE_SOURCE_DIR);
    char *jpg = yc_fs_read(path, 1 << 20, &n);
    free(path);
    px = NULL;
    CHECK(jpg && yc_decode_image((const uint8_t *)jpg, n, &a, &w, &h, &px, &len) && w == 16 && h == 16);
    CHECK(px && abs(px[0] - 200) < 12 && abs(px[1] - 40) < 12 && px[3] == 255);   /* the red it was saved in, give or take JPEG */
    uint32_t sw = 0, sh = 0;
    uint8_t *small = yc_image_shrink(px, w, h, 4, &sw, &sh);
    CHECK(small && sw == 4 && sh == 4 && abs(small[0] - px[0]) < 4);
    CHECK(!yc_image_shrink(px, w, h, 64, &sw, &sh));   /* small enough already */
    free(small);
    free(px);
    CHECK(!yc_image_known((const uint8_t *)"GIF89a", 6));
    CHECK(!yc_decode_image((const uint8_t *)"GIF89a....", 10, &a, &w, &h, &px, &len));
    free(jpg);

    CHECK(resolves("docs", "img/a.png", "docs/img/a.png"));
    CHECK(resolves("docs/guide", "../shots/b%20c.png?raw=1#x", "docs/shots/b c.png"));
    CHECK(resolves("docs", "./a.png", "docs/a.png"));
    CHECK(resolves("docs", "/top.png", "top.png"));
    CHECK(resolves("", "a//b/./c.png", "a/b/c.png"));
    CHECK(resolves("docs", "../../out.png", NULL));   /* out of the folder */
    CHECK(resolves("", "../a.png", NULL));
    CHECK(resolves("docs", "https://x.example/a.png", NULL));
    CHECK(resolves("docs", "data:image/png;base64,AAAA", NULL));
    CHECK(resolves("docs", "//cdn.example/a.png", NULL));
    CHECK(resolves("docs", "#top", NULL));
    CHECK(resolves("docs", "a%00b.png", NULL));
}
