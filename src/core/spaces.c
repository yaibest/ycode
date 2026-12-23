/* Spaces (batch 23, docs/design/product/spaces.md): named groups of projects, in the person's order. A project is in one at
 * most (yc_project.space, 0 none); its place inside is its place among all the projects (sort_order). The core keeps them
 * (state.sqlite, schema 39) and tells every client the whole list when one changes (EV_SPACES), a project's own by its
 * EV_PROJECT. Nothing on the disk is touched. On the loop; each command one transaction. */
#include "core/core_internal.h"
#include "core/store.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

typedef struct { int64_t id; char *name; } space;
static space list[YC_SPACES_MAX];
static int n;

static int index_of(int64_t id) {
    for (int i = 0; i < n; i++) if (list[i].id == id) return i;
    return -1;
}

bool yc_space_known(int64_t id) { return id > 0 && index_of(id) >= 0; }

static void loaded(void *u, int64_t id, const char *name) {
    (void)u;
    if (n < YC_SPACES_MAX) list[n++] = (space){ id, yb_strdup(name ? name : "") };
}

void yc_spaces_load(void) {
    while (n) free(list[--n].name);
    yc_store_load_spaces(loaded, NULL);
}

void yc_spaces_emit(void) {
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++) {
        char id[32];
        int k = yb_snprintf(id, sizeof id, "%lld\t", (long long)list[i].id);
        yb_buf_append(&b, id, (size_t)k);
        yb_buf_append(&b, list[i].name, strlen(list[i].name));
        yb_buf_append(&b, "\n", 1);
    }
    yc_msg *m = yc_msg_new(EV_SPACES);
    m->nblob = b.len;
    m->blob = b.len ? yb_buf_take(&b) : NULL;
    if (!m->blob) yb_buf_free(&b);
    yc_emit(m);
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static bool same_name(const char *a, const char *b) {
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) { a++; b++; }
    return !*a && !*b;
}

char *yc_name_clean(const char *raw) {
    if (!raw) return NULL;
    while (*raw == ' ') raw++;
    size_t len = strlen(raw);
    while (len && raw[len - 1] == ' ') len--;
    if (!len || len > 4 * YC_SPACE_NAME || yb_utf8_trim(raw, len) != len) return NULL;
    int chars = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c < 0x20 || c == 0x7f) return NULL;
        chars += (c & 0xc0) != 0x80;
    }
    if (chars > YC_SPACE_NAME) return NULL;
    return yb_strndup(raw, len);
}

/* a name as it is kept (malloc'd), or NULL and why: not one, too long, another space's */
static char *name_for(const char *raw, int64_t but, int *why) {
    *why = YC_SPACE_BAD_NAME;
    char *s = yc_name_clean(raw);
    if (!s) return NULL;
    for (int i = 0; i < n; i++)
        if (list[i].id != but && same_name(list[i].name, s)) { free(s); *why = YC_SPACE_TAKEN; return NULL; }
    *why = YC_SPACE_OK;
    return s;
}

bool yc_project_into_space(yc_project *p, int64_t to) {
    if (p->space == to || yc_bot_of_project(p->id)) return false;   /* (a bot's folder is in none) */
    p->space = to;
    yc_store_project_space(p->id, to);
    return true;
}

static void place(int from, int64_t before) {   /* list[from] before that one (0, none such: last), numbered again */
    space s = list[from];
    memmove(&list[from], &list[from + 1], (size_t)(n - 1 - from) * sizeof *list);
    int to = n - 1;
    for (int i = 0; i < n - 1; i++) if (list[i].id == before) { to = i; break; }
    memmove(&list[to + 1], &list[to], (size_t)(n - 1 - to) * sizeof *list);
    list[to] = s;
    for (int i = 0; i < n; i++) yc_store_space_place(list[i].id, i + 1);
}

/* the projects s2 names go into the space; only: the ones in it now that it does not name go out. Each one moved is told */
static void projects_into(int64_t to, const char *ids, bool only) {
    yyjson_doc *d = ids ? yyjson_read(ids, strlen(ids), 0) : NULL;
    yyjson_val *arr = d ? yyjson_doc_get_root(d) : NULL;
    if (only && !yyjson_is_arr(arr)) { yyjson_doc_free(d); return; }   /* (not a list: nobody is thrown out for it) */
    yc_project *moved[YC_SPACE_IDS];
    int nmoved = 0;
    for (yc_project *p = CORE.projects; p && nmoved < YC_SPACE_IDS; p = p->next) {
        bool in = false;
        size_t i, max;
        yyjson_val *v;
        yyjson_arr_foreach(arr, i, max, v) {
            if (i == YC_SPACE_IDS) break;
            if (yyjson_is_int(v) && yyjson_get_sint(v) == p->id) { in = true; break; }
        }
        if (in ? yc_project_into_space(p, to) : only && p->space == to && yc_project_into_space(p, 0)) moved[nmoved++] = p;
    }
    yyjson_doc_free(d);
    for (int i = 0; i < nmoved; i++) yc_emit_project(moved[i]);
}

static void done(const yc_msg *m, int64_t id, int why) {
    yc_msg *r = yc_msg_new(EV_SPACE_DONE);
    r->seq = m->seq;
    r->ver = (uint64_t)id;
    r->i1 = why;
    yc_emit(r);
}

void yc_space_cmd(const yc_msg *m) {
    int why = YC_SPACE_OK;
    int64_t id = (int64_t)m->ver;
    int at = index_of(id);
    if (m->i1 != YC_SPACE_NEW && at < 0) { done(m, id, YC_SPACE_GONE); return; }
    yc_store_begin();
    switch (m->i1) {
    case YC_SPACE_NEW: {
        if (n == YC_SPACES_MAX) { why = YC_SPACE_FULL; break; }
        char *name = name_for(m->s1, 0, &why);
        if (!name) break;
        id = yc_store_add_space(name);
        if (!id) { free(name); why = YC_SPACE_GONE; break; }
        list[n++] = (space){ id, name };
        if (m->base) place(n - 1, (int64_t)m->base);
        yc_spaces_emit();   /* (first: its projects name it) */
        projects_into(id, m->s2, false);
        break;
    }
    case YC_SPACE_RENAME: {
        char *name = name_for(m->s1, id, &why);
        if (!name) break;
        free(list[at].name);
        list[at].name = name;
        yc_store_rename_space(id, name);
        yc_spaces_emit();
        break;
    }
    case YC_SPACE_MOVE:
        if ((int64_t)m->base != id) { place(at, (int64_t)m->base); yc_spaces_emit(); }
        break;
    case YC_SPACE_SET: projects_into(id, m->s2, true); break;
    case YC_SPACE_DISBAND: {
        for (yc_project *p = CORE.projects; p; p = p->next) if (p->space == id) { p->space = 0; yc_emit_project(p); }
        yc_store_delete_space(id);
        free(list[at].name);
        memmove(&list[at], &list[at + 1], (size_t)(n - at - 1) * sizeof *list);
        n--;
        yc_spaces_emit();
        break;
    }
    default: why = YC_SPACE_GONE;
    }
    yc_store_commit();
    done(m, id, why);
}

void yc_project_space_cmd(const yc_msg *m) {
    yc_project *p = yc_project_get(m->project);
    int64_t to = (int64_t)m->ver;
    if (!p || (to && !yc_space_known(to))) return;
    yc_store_begin();
    bool moved = yc_project_into_space(p, to);
    int order = p->sort_order;
    yc_project_place(p->id, (int64_t)m->base);
    yc_store_commit();
    if (moved && p->sort_order == order) yc_emit_project(p);   /* (its place changed too: told already, its space with it) */
}
