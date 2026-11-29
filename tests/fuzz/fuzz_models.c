/* A provider's list of models (core/agent/providers.c), as its API answers, and where a base URL's list may be: any
 * bytes in. The list comes out as a JSON array of {value, name} strings, each value once and not too long; the URLs
 * are at most what was asked for, each ending in "/models" (or the one given). */
#include "core/core_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *models = yc_models_parse((const char *)data, size);
    if (models) {
        yyjson_doc *d = yyjson_read(models, strlen(models), 0);
        yyjson_val *arr = yyjson_doc_get_root(d), *x;
        if (!yyjson_is_arr(arr) || yyjson_arr_size(arr) > 2000) abort();
        size_t i, n;
        yyjson_arr_foreach(arr, i, n, x) {
            const char *v = yc_jstr(x, "value"), *nm = yc_jstr(x, "name");
            if (!v || !*v || strlen(v) > 256 || !nm || !*nm) abort();
        }
        yyjson_doc_free(d);
        free(models);
    }
    char *base = malloc(size + 1);   /* the same bytes as a base URL */
    memcpy(base, data, size);
    base[size] = 0;
    char *urls[5];
    int n = yc_models_urls(base, NULL, urls, 5);
    if (n < 0 || n > 5) abort();
    for (int i = 0; i < n; i++) {
        size_t l = strlen(urls[i]);
        if (l < 7 || strcmp(urls[i] + l - 7, "/models")) abort();
        free(urls[i]);
    }
    free(base);
    return 0;
}
