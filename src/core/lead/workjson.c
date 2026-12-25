/* What of an item is kept as JSON, in the columns of its row (lead.h, core/storelead.c): the person's words, what it waits
 * for, what came back, its worktree. Read back whatever is there: a row of another version, one cut short. Pure. */
#include "core/lead/lead.h"
#include <stdlib.h>
#include <string.h>

static void add(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const char *text) { if (text && *text) yyjson_mut_obj_add_str(d, o, key, text); }

char *yc_work_json(const yc_work *w, int part) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = part == YC_WJ_SAID ? yyjson_mut_arr(d) : yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    switch (part) {
    case YC_WJ_SAID:
        for (int i = 0; i < w->nsaid; i++) {
            yyjson_mut_val *s = yyjson_mut_arr_add_obj(d, o);
            yyjson_mut_obj_add_str(d, s, "text", w->said[i].text ? w->said[i].text : "");
            if (!w->said[i].thread) continue;
            yyjson_mut_obj_add_int(d, s, "thread", w->said[i].thread);
            yyjson_mut_obj_add_int(d, s, "seq", w->said[i].seq);
        }
        break;
    case YC_WJ_WAITS:
        if (w->nafter) {
            yyjson_mut_val *a = yyjson_mut_obj_add_arr(d, o, "after");
            for (int i = 0; i < w->nafter; i++) yyjson_mut_arr_add_int(d, a, w->after[i]);
        }
        if (w->gone) { yyjson_mut_obj_add_int(d, o, "gone", w->gone); add(d, o, "gone_title", w->gone_title); }
        break;
    case YC_WJ_RESULT: add(d, o, "report", w->report); add(d, o, "watch", w->watch); add(d, o, "files", w->files); break;
    case YC_WJ_GIT:
        add(d, o, "branch", w->branch); add(d, o, "tree", w->tree); add(d, o, "base", w->base);
        if (w->was) yyjson_mut_obj_add_int(d, o, "was", w->was);
        break;
    }
    const bool none = part == YC_WJ_SAID ? !yyjson_mut_arr_size(o) : !yyjson_mut_obj_size(o);
    char *json = none ? NULL : yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

static void take(char **to, yyjson_val *o, const char *key) { yb_replace(to, yyjson_get_str(yyjson_obj_get(o, key))); }
static int64_t above(yyjson_val *v) { const int64_t n = yyjson_is_int(v) ? yyjson_get_sint(v) : 0; return n > 0 ? n : 0; }

void yc_work_from_json(yc_work *w, int part, const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *x;
    size_t i, n;
    switch (part) {
    case YC_WJ_SAID:
        while (w->nsaid) free(w->said[--w->nsaid].text);
        yyjson_arr_foreach(o, i, n, x) {
            const char *text = yyjson_get_str(yyjson_obj_get(x, "text"));
            if (!text || w->nsaid == YC_WORK_SAIDS) continue;
            w->said[w->nsaid++] = (yc_said){ yb_strdup(text), above(yyjson_obj_get(x, "thread")), yyjson_get_int(yyjson_obj_get(x, "seq")) };
        }
        break;
    case YC_WJ_WAITS:
        w->nafter = 0;
        yyjson_arr_foreach(yyjson_obj_get(o, "after"), i, n, x) if (above(x) && above(x) != w->id && w->nafter < YC_WORK_AFTER) w->after[w->nafter++] = above(x);
        w->gone = above(yyjson_obj_get(o, "gone"));
        take(&w->gone_title, o, "gone_title");
        break;
    case YC_WJ_RESULT: take(&w->report, o, "report"); take(&w->watch, o, "watch"); take(&w->files, o, "files"); break;
    case YC_WJ_GIT:
        take(&w->branch, o, "branch"); take(&w->tree, o, "tree"); take(&w->base, o, "base");
        w->was = above(yyjson_obj_get(o, "was"));
        break;
    }
    yyjson_doc_free(d);
}
