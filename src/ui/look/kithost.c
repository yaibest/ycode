/* What ycode gives cui-kit (third_party/cui-kit: kit_host): its words in the interface language, its shortcuts, the
 * agents' and makers' marks (a profile shows its base's), the code colors of the editor, and its built-in themes
 * after Night and Day. Installed once at the start (main.c), before the first frame. */
#include "ui/ui_internal.h"
#include "ui/look/brandicons.h"

static const char *reset_word(void) { return TR(settings_reset); }

static void elapsed(char *out, size_t cap, long m, long s) { TRF(out, cap, status_elapsed, TN("m", m), TN("s", s)); }

static void count(char *out, size_t cap, int kind, int n) {
    if (kind == 0) TRF(out, cap, threads_waiting_count, TN("n", n));
    else if (kind == 1) TRF(out, cap, threads_review_count, TN("n", n));
    else TRF(out, cap, sidebar_running, TN("n", n));
}

static bool has_brand(const char *name) { return yc_brand_for(model_agent_brand(name)) != NULL; }

static bool brand(cui_ctx *ui, const char *name, float x, float y, float size, cui_color c) {
    return ui_icon_brand(ui, model_agent_brand(name), x, y, size, c);
}

void ui_kit_host_install(void) {
    kit_host h = { 0 };
    h.reset = reset_word;
    h.elapsed = elapsed;
    h.count = count;
    h.keys = ui_keys;
    h.tip = ui_tip;
    h.brand = brand;
    h.has_brand = has_brand;
    h.syntax = ui_syntax_colors;
    kit_set_host(&h);
    yc_themes_more_set(yc_themes_more);
}
