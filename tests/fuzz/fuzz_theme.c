/* A theme file (ui/look/theme.c, S6: the user's data folder's themes folder's .json files): any bytes parse or are refused with a
 * reason; a parsed one has an id and builds a palette; adding it never overruns the registry. */
#include <ykit/theme.h>
#include <ykit/i18n.h>
#include "ui/look/themefile.h"   /* yc_theme_parse (ycode's, not the kit's) */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ykit/i18n.h"

/* theme.c names the built-in themes in the interface's language; YKit's i18n.c needs CUI, and no name is parsed here */
const kit_tr_catalog kit_tr_kit = { 0 };
const char *kit_tr(const kit_tr_catalog *c, int id) { (void)c; (void)id; return ""; }

/* theme.c names its built-in themes in YKit's words; i18n.c would bring CUI in: none here */
const kit_tr_catalog kit_tr_kit = { 0 };
const char *kit_tr(const kit_tr_catalog *c, int id) { (void)c; (void)id; return ""; }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    kit_theme_tokens t;
    char err[128];
    memset(&t, 0, sizeof t);
    if (!yc_theme_parse((const char *)data, size, &t, err, sizeof err)) { if (!memchr(err, 0, sizeof err)) abort(); return 0; }
    if (!t.id[0] || !memchr(t.id, 0, sizeof t.id) || !memchr(t.name, 0, sizeof t.name)) abort();
    kit_palette p;
    kit_palette_build(&t, &p);
    kit_theme_add(&t);
    if (kit_theme_count() > 64) abort();
    kit_theme_clear_added();
    return 0;
}
