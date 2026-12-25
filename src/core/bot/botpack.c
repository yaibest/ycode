/* botpack.h. A file that is text goes as it is, any other as base64. Read strictly: what the writer never writes (a path that
 * leaves its folder, two files at one place are its last, a kind not known) is refused whole or left out as said there. */
#include "core/bot/botpack.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define KIND "ycode-bot"
#define KIND_VERSION 1

static char *dup_n(const char *s, size_t n) {
    char *p = malloc(n + 1);
    if (!p) abort();
    if (n) memcpy(p, s, n);
    p[n] = 0;
    return p;
}

bool yc_pack_path_ok(const char *rel) {
    size_t n = rel ? strlen(rel) : 0;
    if (!n || n > 1024 || !yb_utf8_valid(rel, n)) return false;
    int depth = 0;
    for (const char *p = rel;; ) {
        size_t k = strcspn(p, "/");
        if (*p == '.' || !yb_path_name_ok(p, k) || ++depth > YC_PACK_DEPTH) return false;
        if (!p[k]) return true;
        p += k + 1;
    }
}

void yc_pack_add(yc_pack_file **f, int *n, const char *rel, const char *data, size_t len, bool run) {
    if (!(*n & (*n - 1))) {   /* (0, and each power of two: twice the room) */
        yc_pack_file *g = realloc(*f, (size_t)(*n ? *n * 2 : 1) * sizeof **f);
        if (!g) abort();
        *f = g;
    }
    (*f)[(*n)++] = (yc_pack_file){ yb_strdup(rel), dup_n(data, len), len, run };
}

static void files_free(yc_pack_file *f, int n) { for (int i = 0; i < n; i++) { free(f[i].rel); free(f[i].data); } free(f); }

void yc_botpack_free(yc_botpack *p) {
    free(p->name); free(p->def); free(p->purpose); free(p->limits); free(p->base); free(p->autos); free(p->memory);
    files_free(p->notes, p->nnotes);
    for (int i = 0; i < p->nskills; i++) { free(p->skills[i].name); files_free(p->skills[i].f, p->skills[i].nf); }
    free(p->skills);
    memset(p, 0, sizeof *p);
}

/* ---- written ---- */
typedef struct { yyjson_mut_doc *d; char **own; int nown, cap; size_t bytes; } writer;   /* own: the base64 texts, freed once it is written */

static bool is_text(const char *s, size_t n) { return !memchr(s, 0, n) && yb_utf8_valid(s, n); }

static bool put_files(writer *w, yyjson_mut_val *o, const char *key, const yc_pack_file *f, int n) {
    yyjson_mut_val *arr = yyjson_mut_obj_add_arr(w->d, o, key);
    for (int i = 0; i < n; i++) {
        if (!yc_pack_path_ok(f[i].rel)) continue;   /* (not taken along) */
        yyjson_mut_val *x = yyjson_mut_arr_add_obj(w->d, arr);
        yyjson_mut_obj_add_str(w->d, x, "path", f[i].rel);
        if (f[i].run) yyjson_mut_obj_add_bool(w->d, x, "run", true);
        if (is_text(f[i].data, f[i].n)) { w->bytes += f[i].n; yyjson_mut_obj_add_strn(w->d, x, "text", f[i].data, f[i].n); }
        else {
            w->bytes += f[i].n / 3 * 4;
            if (w->bytes > YC_PACK_MAX || w->nown == w->cap) return false;
            char *b = yb_base64((const unsigned char *)f[i].data, f[i].n);
            w->own[w->nown++] = b;
            yyjson_mut_obj_add_str(w->d, x, "b64", b);
        }
        if (w->bytes > YC_PACK_MAX) return false;
    }
    return true;
}

static void put_json(writer *w, yyjson_mut_val *o, const char *key, const char *json) {   /* a value as JSON text; not one: left out */
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    if (d) yyjson_mut_obj_add_val(w->d, o, key, yyjson_val_mut_copy(w->d, yyjson_doc_get_root(d)));
    yyjson_doc_free(d);
}

char *yc_botpack_write(const yc_botpack *p, size_t *n, int *why) {
    int files = p->nnotes;
    for (int i = 0; i < p->nskills; i++) files += p->skills[i].nf;
    *why = YC_PACKW_BIG;
    *n = 0;
    if (files > YC_PACK_FILES || p->nskills > YC_PACK_SKILLS || p->nmemory > YC_PACK_MEMORY) return NULL;
    writer w = { .d = yyjson_mut_doc_new(NULL), .own = calloc((size_t)files + 1, sizeof(char *)), .cap = files, .bytes = p->nmemory };
    if (!w.d || !w.own) abort();
    yyjson_mut_val *o = yyjson_mut_obj(w.d);
    yyjson_mut_doc_set_root(w.d, o);
    yyjson_mut_obj_add_str(w.d, o, "kind", KIND);
    yyjson_mut_obj_add_int(w.d, o, "version", KIND_VERSION);
    yyjson_mut_obj_add_str(w.d, o, "name", p->name ? p->name : "");
    put_json(&w, o, "record", p->def);
    if (p->base) yyjson_mut_obj_add_str(w.d, o, "agent_base", p->base);
    if (p->purpose) yyjson_mut_obj_add_str(w.d, o, "purpose", p->purpose);
    put_json(&w, o, "limits", p->limits);
    yyjson_mut_obj_add_bool(w.d, o, "every_project", p->every_project);
    put_json(&w, o, "automations", p->autos);
    yc_pack_file mem = { "MEMORY.md", p->memory ? p->memory : "", p->nmemory, false };
    bool ok = put_files(&w, o, "memory", &mem, 1) && put_files(&w, o, "notes", p->notes, p->nnotes);
    yyjson_mut_val *arr = yyjson_mut_obj_add_arr(w.d, o, "skills");
    for (int i = 0; ok && i < p->nskills; i++) {
        const yc_pack_skill *s = &p->skills[i];
        if (!yc_pack_path_ok(s->name) || strchr(s->name, '/')) continue;
        yyjson_mut_val *x = yyjson_mut_arr_add_obj(w.d, arr);
        yyjson_mut_obj_add_str(w.d, x, "name", s->name);
        yyjson_mut_obj_add_bool(w.d, x, "own", s->own);
        yyjson_mut_obj_add_bool(w.d, x, "off", s->off);
        ok = put_files(&w, x, "files", s->f, s->nf);
    }
    char *out = ok ? yyjson_mut_write(w.d, 0, n) : NULL;
    yyjson_mut_doc_free(w.d);
    for (int i = 0; i < w.nown; i++) free(w.own[i]);
    free(w.own);
    if (out && *n > YC_PACK_MAX) { free(out); out = NULL; *n = 0; }   /* (what JSON writes longer than it is) */
    if (out) *why = YC_PACKW_OK;
    return out;
}

/* ---- read ---- */
static char *unbase64(const char *s, size_t n, size_t *out) {   /* malloc'd; NULL: not base64 as the writer writes it */
    if (n % 4) return NULL;
    char *p = malloc(n / 4 * 3 + 1);
    if (!p) abort();
    size_t k = 0;
    for (size_t i = 0; i < n; i += 4) {
        unsigned v = 0;
        int pad = 0;
        for (int j = 0; j < 4; j++) {
            char c = s[i + (size_t)j];
            int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
            if (c == '=' && i + 4 == n && j >= 2) { pad++; d = 0; }
            else if (d < 0 || pad) { free(p); return NULL; }
            v = v << 6 | (unsigned)d;
        }
        p[k++] = (char)(v >> 16);
        if (pad < 2) p[k++] = (char)(v >> 8);
        if (pad < 1) p[k++] = (char)v;
    }
    p[k] = 0;
    *out = k;
    return p;
}

static bool take_files(yyjson_val *arr, yc_pack_file **f, int *n, int *all) {
    size_t i, max;
    yyjson_val *x;
    if (arr && !yyjson_is_arr(arr)) return false;
    yyjson_arr_foreach(arr, i, max, x) {
        yyjson_val *path = yyjson_obj_get(x, "path"), *text = yyjson_obj_get(x, "text"), *b = yyjson_obj_get(x, "b64");
        const char *rel = yyjson_get_str(path);
        bool run = yyjson_is_true(yyjson_obj_get(x, "run"));
        if (++*all > YC_PACK_FILES || !rel || strlen(rel) != yyjson_get_len(path) || !yc_pack_path_ok(rel)) return false;
        if (yyjson_is_str(text)) yc_pack_add(f, n, rel, yyjson_get_str(text), yyjson_get_len(text), run);
        else {
            size_t len = 0;
            char *data = yyjson_is_str(b) ? unbase64(yyjson_get_str(b), yyjson_get_len(b), &len) : NULL;
            if (!data) return false;
            yc_pack_add(f, n, rel, data, len, run);
            free(data);
        }
    }
    return true;
}

static char *text_at(yyjson_val *o, const char *key) {   /* NULL: none, or a NUL in it */
    yyjson_val *v = yyjson_obj_get(o, key);
    const char *s = yyjson_get_str(v);
    return s && strlen(s) == yyjson_get_len(v) ? yb_strdup(s) : NULL;
}

static char *json_at(yyjson_val *o, const char *key, bool arr) {
    yyjson_val *v = yyjson_obj_get(o, key);
    return (arr ? yyjson_is_arr(v) : yyjson_is_obj(v)) ? yyjson_val_write(v, 0, NULL) : NULL;
}

static bool take(yyjson_val *o, yc_botpack *p) {
    if (!yyjson_equals_str(yyjson_obj_get(o, "kind"), KIND) || yyjson_get_int(yyjson_obj_get(o, "version")) != KIND_VERSION) return false;
    p->name = text_at(o, "name");
    p->def = json_at(o, "record", false);
    if (!p->name || !p->def) return false;
    p->base = text_at(o, "agent_base");
    p->purpose = text_at(o, "purpose");
    p->limits = json_at(o, "limits", false);
    p->every_project = yyjson_is_true(yyjson_obj_get(o, "every_project"));
    if (yyjson_arr_size(yyjson_obj_get(o, "automations")) > YC_PACK_AUTOS) return false;
    p->autos = json_at(o, "automations", true);
    int all = 0, nmem = 0;
    yc_pack_file *mem = NULL;
    bool ok = take_files(yyjson_obj_get(o, "memory"), &mem, &nmem, &all) && nmem <= 1 && (!nmem || (!strcmp(mem[0].rel, "MEMORY.md") && mem[0].n <= YC_PACK_MEMORY));
    if (ok && nmem) { p->memory = mem[0].data; p->nmemory = mem[0].n; mem[0].data = NULL; }
    files_free(mem, nmem);
    if (!ok || !take_files(yyjson_obj_get(o, "notes"), &p->notes, &p->nnotes, &all)) return false;
    yyjson_val *arr = yyjson_obj_get(o, "skills"), *x;
    size_t i, max;
    if (arr && (!yyjson_is_arr(arr) || yyjson_arr_size(arr) > YC_PACK_SKILLS)) return false;
    if (yyjson_arr_size(arr) && !(p->skills = calloc(yyjson_arr_size(arr), sizeof *p->skills))) abort();
    yyjson_arr_foreach(arr, i, max, x) {
        yc_pack_skill *s = &p->skills[p->nskills++];
        s->name = text_at(x, "name");
        if (!yc_pack_path_ok(s->name) || strchr(s->name, '/')) return false;
        s->own = yyjson_is_true(yyjson_obj_get(x, "own"));
        s->off = yyjson_is_true(yyjson_obj_get(x, "off"));
        if (!take_files(yyjson_obj_get(x, "files"), &s->f, &s->nf, &all)) return false;
    }
    return true;
}

bool yc_botpack_read(const char *json, size_t n, yc_botpack *out, int *why) {
    memset(out, 0, sizeof *out);
    *why = YC_PACKW_BIG;
    if (n > YC_PACK_MAX) return false;
    yyjson_doc *d = json && n ? yyjson_read(json, n, 0) : NULL;
    bool ok = d && take(yyjson_doc_get_root(d), out);
    yyjson_doc_free(d);
    *why = ok ? YC_PACKW_OK : YC_PACKW_NOT;
    if (!ok) yc_botpack_free(out);
    return ok;
}
