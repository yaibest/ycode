/* Theme files: a theme's tokens from JSON (yc_theme_parse, declared in ui_internal.h). The derivation of the
 * palette and the built-in themes are ykit's (third_party/ykit: theme.c); the files' format is ycode's
 * (docs: the user's themes). Split out of theme.c on 2026-12-19 with the kit. */
#include "ui/look/themefile.h"
#include <string.h>
#include <yyjson.h>

/* ---- theme files ---- */

typedef struct { char *err; size_t errlen; bool failed; } yc__perr;

static void yc__fail(yc__perr *e, const char *what, const char *key) {
    if (e->failed) return;
    e->failed = true;
    if (e->err && e->errlen) {
        size_t n = 0;
        const char *parts[3] = { what, key ? ": " : "", key ? key : "" };
        for (int i = 0; i < 3; i++)
            for (const char *s = parts[i]; *s && n + 1 < e->errlen; s++) e->err[n++] = *s;
        e->err[n] = 0;
    }
}

static int yc__hexdig(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* "#RRGGBB" or "#RRGGBBAA" */
static bool yc__color(yyjson_val *v, kit_color *out) {
    if (!yyjson_is_str(v)) return false;
    const char *s = yyjson_get_str(v);
    size_t n = yyjson_get_len(v);
    if (n != 7 && n != 9) return false;
    if (s[0] != '#') return false;
    uint32_t x = 0;
    for (size_t i = 1; i < n; i++) {
        int d = yc__hexdig(s[i]);
        if (d < 0) return false;
        x = x << 4 | (uint32_t)d;
    }
    if (n == 9) { *out = kit_rgb_hex(x >> 8); out->a = (float)(x & 0xff) / 255.0f; }
    else *out = kit_rgb_hex(x);
    return true;
}

static void yc__one(yyjson_val *obj, const char *key, kit_color *dst, yc__perr *e) {
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (v && !yc__color(v, dst)) yc__fail(e, "not a color (#RRGGBB)", key);
}

/* An array of n colors, or an object with the given names. */
static void yc__list(yyjson_val *obj, const char *key, kit_color *dst, int n, const char *const *names, yc__perr *e) {
    yyjson_val *v = yyjson_obj_get(obj, key);
    if (!v) return;
    if (yyjson_is_arr(v)) {
        if ((int)yyjson_arr_size(v) != n) { yc__fail(e, "wrong number of colors", key); return; }
        for (int i = 0; i < n; i++)
            if (!yc__color(yyjson_arr_get(v, (size_t)i), &dst[i])) { yc__fail(e, "not a color (#RRGGBB)", key); return; }
    } else if (yyjson_is_obj(v) && names) {
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        for (yyjson_val *k; (k = yyjson_obj_iter_next(&it));) {
            int i = 0;
            while (i < n && strcmp(names[i], yyjson_get_str(k))) i++;
            if (i == n) { yc__fail(e, "unknown name in", key); return; }
            if (!yc__color(yyjson_obj_iter_get_val(k), &dst[i])) { yc__fail(e, "not a color (#RRGGBB)", key); return; }
        }
    } else yc__fail(e, "expected a list of colors", key);
}

static void yc__copy_str(char *dst, size_t cap, yyjson_val *v) {
    size_t n = yyjson_get_len(v);
    if (n >= cap) n = cap - 1;
    memcpy(dst, yyjson_get_str(v), n);
    dst[n] = 0;
}

bool yc_theme_parse(const char *json, size_t len, kit_theme_tokens *out, char *err, size_t errlen) {
    static const char *const syn[KIT_SC_COUNT] = { "text", "keyword", "builtin", "string", "number", "comment", "function", "decorator", "property" };
    static const char *const git[KIT_GIT_COUNT] = { "modified", "added", "deleted", "conflict" };
    static const char *const toks[KIT_TOKEN_COLORS] = { "text", "keyword", "builtin", "type", "string", "escape", "number", "comment",
        "function", "decorator", "property", "variable", "tag", "attribute", "heading", "emphasis", "strong", "link", "inserted",
        "deleted", "warning" };
    yc__perr e = { err, errlen, false };
    if (err && errlen) err[0] = 0;
    yyjson_doc *doc = yyjson_read(json, len, 0);
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
    if (!yyjson_is_obj(root)) { yc__fail(&e, "not a JSON object", NULL); yyjson_doc_free(doc); return false; }

    yyjson_val *id = yyjson_obj_get(root, "id"), *dark = yyjson_obj_get(root, "dark"), *base = yyjson_obj_get(root, "base");
    if (!yyjson_is_str(id) || !yyjson_get_len(id)) yc__fail(&e, "missing", "id");
    if (dark && !yyjson_is_bool(dark)) yc__fail(&e, "expected true or false", "dark");
    const kit_theme_tokens *from = NULL;
    if (base) {
        if (!yyjson_is_str(base) || !(from = kit_theme_find(yyjson_get_str(base)))) yc__fail(&e, "unknown base theme", yyjson_get_str(base));
    }
    if (e.failed) { yyjson_doc_free(doc); return false; }
    if (!from) from = kit_theme_default(dark ? yyjson_get_bool(dark) : true);

    kit_theme_tokens t = *from;
    yc__copy_str(t.id, sizeof t.id, id);
    yyjson_val *name = yyjson_obj_get(root, "name");
    if (yyjson_is_str(name)) yc__copy_str(t.name, sizeof t.name, name);
    else yc__copy_str(t.name, sizeof t.name, id);
    if (dark) t.dark = yyjson_get_bool(dark);
    yyjson_val *tint = yyjson_obj_get(root, "tinted_tab");
    if (tint) { if (yyjson_is_bool(tint)) t.tinted_tab = yyjson_get_bool(tint); else yc__fail(&e, "expected true or false", "tinted_tab"); }
    yc__one(root, "frame", &t.frame, &e);
    yc__one(root, "card", &t.card, &e);
    yc__one(root, "popup", &t.popup, &e);
    yc__one(root, "text", &t.text, &e);
    yc__one(root, "text_muted", &t.text_muted, &e);
    yc__one(root, "text_dim", &t.text_dim, &e);
    yc__one(root, "accent", &t.accent, &e);
    yc__one(root, "accent_fill", &t.accent_fill, &e);
    yc__one(root, "selection", &t.selection, &e);
    yc__one(root, "error", &t.error, &e);
    yc__one(root, "warning", &t.warning, &e);
    yc__list(root, "gutter", t.gutter, 2, NULL, &e);
    yc__list(root, "git", t.git, KIT_GIT_COUNT, git, &e);
    yc__list(root, "syntax", t.syntax, KIT_SC_COUNT, syn, &e);
    yyjson_val *tk = yyjson_obj_get(root, "tokens");
    if (tk && !yyjson_is_obj(tk)) yc__fail(&e, "expected an object of token colors", "tokens");
    else yc__list(root, "tokens", t.tok, KIT_TOKEN_COLORS, toks, &e);   /* names only: an array would have to list all 21 */
    yc__list(root, "ansi", t.ansi, 16, NULL, &e);
    yyjson_doc_free(doc);
    if (e.failed) return false;
    *out = t;
    return true;
}

