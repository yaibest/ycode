/* S6: the user's own themes (docs/design/product/custom-themes.md). RK_THEMES (the core reads <data>/themes, watched)
 * subscribed always, at the background's priority; each new version parsed here (theme.c's yc_theme_parse: the UI's,
 * the core does not depend on it), the parsed ones added to the registry (those of before forgotten), the others kept
 * with the reason for the settings page. The themes chosen (settings.c "ui.themeLight" / "ui.themeDark") applied again
 * when the files or the choice change: an id not found falls back to the built-in theme of that look (kept chosen:
 * the file back, the theme back). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BAD_MAX 32

static struct {
    uint64_t ver;
    char applied[2][64];
    bool applied_once;
    struct { char name[128], why[160]; } bad[BAD_MAX];
    int nbad, more;
} U;

static void parse_all(const ui_res *r) {
    kit_theme_clear_added();
    U.nbad = U.more = 0;
    const char *p = r->blob, *end = r->blob + r->n;
    while (p && p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) break;
        char head[600];
        yc_snprintf(head, sizeof head, "%.*s", (int)(nl - p), p);
        p = nl + 1;
        char *tab = strchr(head, '\t');
        if (!tab) break;
        *tab = 0;
        long long len = atoll(tab + 1);
        if (!strcmp(head, "more")) { U.more = (int)len; continue; }
        if (len < 0 || len > end - p) {   /* too large (or a blob cut short) */
            if (U.nbad < BAD_MAX) { yc_snprintf(U.bad[U.nbad].name, sizeof U.bad[0].name, "%s", head); yc_snprintf(U.bad[U.nbad].why, sizeof U.bad[0].why, "%s", TR(themes_too_large)); U.nbad++; }
            if (len > 0) break;
            continue;
        }
        kit_theme_tokens t;
        char why[160] = "";
        memset(&t, 0, sizeof t);
        if (!yc_theme_parse(p, (size_t)len, &t, why, sizeof why) || !kit_theme_add(&t)) {
            if (U.nbad < BAD_MAX) { yc_snprintf(U.bad[U.nbad].name, sizeof U.bad[0].name, "%s", head); yc_snprintf(U.bad[U.nbad].why, sizeof U.bad[0].why, "%s", why[0] ? why : TR(themes_full)); U.nbad++; }
        }
        p += len;
    }
}

void ui_themes_frame(cui_ctx *ui) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_THEMES, 0, 0, NULL }, YC_PRIO_BACKGROUND);
    bool files = r->blob && r->ver != U.ver;
    if (files) { U.ver = r->ver; parse_all(r); }
    const char *dark = ui_pref_theme(true), *light = ui_pref_theme(false);
    if (files || !U.applied_once || strcmp(U.applied[1], dark) || strcmp(U.applied[0], light)) {
        U.applied_once = true;
        yc_snprintf(U.applied[1], sizeof U.applied[1], "%s", dark);
        yc_snprintf(U.applied[0], sizeof U.applied[0], "%s", light);
        kit_look_choose(ui, dark[0] ? dark : NULL, light[0] ? light : NULL);
    }
}

/* the settings page's: the files that did not load and why, how many were left out */
int ui_themes_bad(int i, const char **name, const char **why) {
    if (i < 0 || i >= U.nbad) return U.nbad;
    *name = U.bad[i].name;
    *why = U.bad[i].why;
    return U.nbad;
}
int ui_themes_more(void) { return U.more; }
