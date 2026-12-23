/* What ycode gives ykit (third_party/ykit: kit_host): the words ycode says elsewhere too (a duration, the running
 * count: the same wording in its own views; the kit's other words are YKit's, in the language set by tr.c), its
 * shortcuts, the agents' and makers' marks (a profile shows its base's), the code colors of the editor, and its
 * built-in themes after Night and Day. Installed once at the start (main.c), before the first frame. */
#include "ui/ui_internal.h"
#include "ui/look/brandicons.h"

static void elapsed(char *out, size_t cap, long m, long s) { TRF(out, cap, status_elapsed, TN("m", m), TN("s", s)); }

static void count(char *out, size_t cap, int kind, int n) {
    if (kind == 2) TRF(out, cap, sidebar_running, TN("n", n));   /* (the sidebar's wording; waiting and to review: YKit's) */
}

bool ui_brand_known(const char *name) { return yc_brand_for(model_agent_brand(name)) != NULL; }

static bool brand(cui_ctx *ui, const char *name, float x, float y, float size, cui_color c) {
    return ui_icon_brand(ui, model_agent_brand(name), x, y, size, c);
}

void ui_kit_host_install(void) {
    kit_host h = { 0 };
    h.elapsed = elapsed;
    h.count = count;
    h.keys = ui_keys;
    h.tip = ui_tip;
    h.brand = brand;
    h.has_brand = ui_brand_known;
    h.syntax = ui_syntax_colors;
    kit_set_host(&h);
    kit_themes_more_set(yc_themes_more);
}
