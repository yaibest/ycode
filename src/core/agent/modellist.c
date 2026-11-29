/* A provider's list of models as its API answers, and where a base URL's list may be (providers.c fetches it). Pure:
 * the unit tests and fuzz_models call them alone. */
#include "core/core_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MODELS_MAX 2000   /* models kept of a list; past it, the rest left out */

static const char *str_of(yyjson_val *o, const char *key) { return yyjson_get_str(yyjson_obj_get(o, key)); }   /* NULL: not a string */

/* A list of models in any of the shapes APIs answer with: {data: [...]} (OpenAI, Anthropic), {models: [...]}, a bare
 * array; each entry a string or an object with id / slug / name / model / model_id ("models/x" of Google's: x),
 * named by display_name / name. As [{value, name}] (JSON, malloc'd), duplicates once; NULL when it is none of these */
char *yc_models_parse(const char *json, size_t len) {
    yyjson_doc *d = json ? yyjson_read(json, len, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d), *list = NULL;
    if (yyjson_is_arr(root)) list = root;
    else if (yyjson_is_arr(yyjson_obj_get(root, "data"))) list = yyjson_obj_get(root, "data");
    else if (yyjson_is_arr(yyjson_obj_get(root, "models"))) list = yyjson_obj_get(root, "models");
    if (!list) { yyjson_doc_free(d); return NULL; }
    yyjson_mut_doc *out = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(out);
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(list, i, n, x) {
        if (yyjson_mut_arr_size(arr) >= MODELS_MAX) break;
        const char *id = yyjson_get_str(x);
        static const char *const IDS[] = { "id", "slug", "model", "model_id", "model_name", "name" };
        for (size_t k = 0; !id && yyjson_is_obj(x) && k < sizeof IDS / sizeof IDS[0]; k++) id = str_of(x, IDS[k]);
        if (!id || !*id || strlen(id) > 256) continue;
        if (!strncmp(id, "models/", 7) && id[7]) id += 7;   /* Google's names */
        bool seen = false;
        size_t j, m;
        yyjson_mut_val *y;
        yyjson_mut_arr_foreach(arr, j, m, y) seen |= !strcmp(yyjson_mut_get_str(yyjson_mut_obj_get(y, "value")), id);
        if (seen) continue;
        const char *name = yyjson_is_obj(x) ? (str_of(x, "display_name") ? str_of(x, "display_name") : str_of(x, "displayName")) : NULL;
        if (!name && yyjson_is_obj(x) && str_of(x, "name") && strcmp(str_of(x, "name"), id) && strncmp(str_of(x, "name"), "models/", 7)) name = str_of(x, "name");
        yyjson_mut_val *o = yyjson_mut_obj(out);
        yyjson_mut_obj_add_strcpy(out, o, "value", id);
        yyjson_mut_obj_add_strcpy(out, o, "name", name && *name && strlen(name) <= 256 ? name : id);
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_doc_set_root(out, arr);
    char *s = yyjson_mut_write(out, 0, NULL);
    yyjson_mut_doc_free(out);
    yyjson_doc_free(d);
    return s;
}

/* Where a base URL's list may be, most likely first: …/v1 → …/v1/models; else …/v1/models and …/models; an Anthropic
 * face (…/anthropic, Alibaba's …/apps/anthropic) also its OpenAI one's. Returns how many (malloc'd each) */
int yc_models_urls(const char *base, const char *models_url, char **out, int max) {
    int n = 0;
    if (models_url && *models_url) { if (max > 0) out[n++] = yc_strdup(models_url); return n; }
    if (!base || !*base) return 0;
    size_t len = strlen(base);
    while (len && base[len - 1] == '/') len--;
    char *b = yc_strndup(base, len);
    const char *last = strrchr(b, '/');
    bool versioned = last && last[1] == 'v' && last[2] >= '0' && last[2] <= '9';   /* …/v1, …/v4, …/v3 */
    if (versioned && n < max) out[n++] = yc_printf("%s/models", b);
    else {
        if (n < max) out[n++] = yc_printf("%s/v1/models", b);
        if (n < max) out[n++] = yc_printf("%s/models", b);
    }
    char *apps = strstr(b, "/apps/anthropic");
    char *anth = !apps && len >= 10 && !strcmp(b + len - 10, "/anthropic") ? b + len - 10 : NULL;
    if (apps && n < max) out[n++] = yc_printf("%.*s/compatible-mode/v1/models", (int)(apps - b), b);
    if (anth && n < max) out[n++] = yc_printf("%.*s/v1/models", (int)(anth - b), b);
    free(b);
    return n;
}

