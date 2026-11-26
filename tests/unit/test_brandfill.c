/* The agents' marks (look/brandicons.h): each fills, inside its square; sizes out of range are refused;
 * agents and models find their maker's mark. */
#include "unit.h"
#include "ui/look/brandicons.h"
#include <stdlib.h>
#include <string.h>

void test_brandfill(void) {
    static uint8_t cov[YC_BRAND_MAX_PX * YC_BRAND_MAX_PX];
    CHECK(YC_BRAND_ICON_COUNT >= 9);
    for (int i = 0; i < YC_BRAND_ICON_COUNT; i++) {
        const yc_brand_icon *b = &YC_BRAND_ICONS[i];
        CHECK(yc_brand_find(b->name) == b);
        CHECK(yc_brand_mask(b, 32, cov));
        long sum = 0;
        int full = 0;
        for (int k = 0; k < 32 * 32; k++) { sum += cov[k]; full += cov[k] == 255; }
        CHECK(sum > 32 * 32 * 255 / 20);    /* some of the square is the mark */
        CHECK(sum < 32 * 32 * 255 * 9 / 10);   /* not all of it */
        CHECK(full > 0);                    /* solid inside, not only edges */
    }
    const yc_brand_icon *claude = yc_brand_find("claude");
    CHECK(claude && yc_brand_mask(claude, 1, cov));
    CHECK(!yc_brand_mask(claude, 0, cov));
    CHECK(!yc_brand_mask(claude, YC_BRAND_MAX_PX + 1, cov));
    CHECK(!yc_brand_mask(NULL, 16, cov));
    CHECK(yc_brand_mask(claude, YC_BRAND_MAX_PX, cov));   /* the largest */
    /* an agent's id or a model's name, to its maker's mark */
    CHECK(yc_brand_for("claude-code") == claude);
    CHECK(yc_brand_for("claude-opus-5-5") == claude);
    CHECK(yc_brand_for("Haiku 5.5") == NULL || yc_brand_for("haiku") == claude);
    CHECK(yc_brand_for("codex-cli") == yc_brand_find("openai"));
    CHECK(yc_brand_for("gpt-6-luna") == yc_brand_find("openai"));
    CHECK(yc_brand_for("o3") == yc_brand_find("openai"));
    CHECK(yc_brand_for("gemini") == yc_brand_find("gemini"));
    CHECK(yc_brand_for("mock") == NULL);
    CHECK(yc_brand_for("") == NULL && yc_brand_for(NULL) == NULL);
}
