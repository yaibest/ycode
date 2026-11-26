/* The marks of the agents ycode drives and of the model makers its menus name (third_party/lobe-icons, MIT),
 * as polygons: brandicons_table.c is generated from the SVGs by tools/gen-brand-icons.py (do not edit it),
 * brandfill.c fills them into a coverage mask (no CUI there, so the unit tests use it), icons.c draws the mask
 * tinted, cached as a texture. They name the agent the person installed; ycode's own mark is not one of them. */
#ifndef YC_BRANDICONS_H
#define YC_BRANDICONS_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *name;            /* the SVG's file name: "claude", "openai", ... */
    const uint16_t *points;      /* x, y pairs, 0..65535 over the view box */
    const uint16_t *lengths;     /* points in each closed contour */
    int contours;
    bool evenodd;                /* the fill rule: even-odd, else nonzero */
} yc_brand_icon;

extern const yc_brand_icon YC_BRAND_ICONS[];
extern const int YC_BRAND_ICON_COUNT;

#define YC_BRAND_MAX_PX 256      /* a mark's size in pixels, at most */
#define YC_BRAND_MAX_EDGES 2048  /* a mark's edges; a larger one is not filled */

const yc_brand_icon *yc_brand_find(const char *name);   /* NULL: none of that name */
/* The mark filled over a px x px square (its view box), coverage 0..255 a pixel into cov (px * px bytes);
 * false when px is out of 1..YC_BRAND_MAX_PX or the mark has too many edges (cov is then all 0). */
bool yc_brand_mask(const yc_brand_icon *icon, int px, uint8_t *cov);
/* the mark for an agent (its catalog id or its command: "claude-code", "codex-cli") or a model's name
 * ("claude-opus-4", "gpt-5", "gemini-2.5"); NULL none */
const yc_brand_icon *yc_brand_for(const char *agent_or_model);

#endif
