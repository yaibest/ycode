/* Lint step 4 (docs/design/editor/lint.md): configuration files.
 *   JSON  a key twice in one object (warning, on the second); only when the file parses
 *   TOML  a key twice in one table, a [table] twice (warnings); [[arrays]] may repeat; multi-line strings and arrays
 *         skipped
 *   YAML  a key twice in one mapping (warning); a tab in a line's indentation (error). Block scalars, quoted strings
 *         over lines and flow collections are skipped; a templated file ({{ or {%: Helm, Jinja) is not judged for keys
 *         (its branches repeat keys on purpose)
 * Not INI: repeated keys and sections are the format's way there (git config, systemd, php.ini). Keys compare as
 * written (an escape and its character differ); past the caps below a rule stops (no problem, not a wrong one). */
#include "syntax/lint_internal.h"
#include <stdlib.h>
#include <string.h>

#define KEYS_MAX 4096          /* keys kept at once over all open objects / mappings; past it the rule stops */
#define KEY_BYTES (256u << 10) /* their text */
#define OBJ_COMPARE 1024       /* an object's keys compared; later keys in a bigger object are not */
#define LEVELS_MAX 128

typedef struct { uint32_t off, len, hash; } key_ref;

typedef struct {
    key_ref keys[KEYS_MAX];
    int nkeys;
    char *bytes;               /* (YAML, TOML: normalized copies) */
    size_t nbytes;
    int start[LEVELS_MAX];     /* each open level's first key */
    int depth;
    bool stop;
} key_set;

static uint32_t hash_of(const char *s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

/* adds a key to the innermost level (its text at base+off): true when that level had it already */
static bool key_add(key_set *k, const char *base, uint32_t off, uint32_t len) {
    if (k->stop || !k->depth) return false;
    if (k->nkeys == KEYS_MAX) { k->stop = true; return false; }
    uint32_t h = hash_of(base + off, len);
    int from = k->start[k->depth - 1];
    bool dup = false;
    if (k->nkeys - from < OBJ_COMPARE)
        for (int i = from; i < k->nkeys && !dup; i++)
            dup = k->keys[i].hash == h && k->keys[i].len == len && !memcmp(base + k->keys[i].off, base + off, len);
    if (!dup) k->keys[k->nkeys++] = (key_ref){ off, len, h };
    return dup;
}

static void level_push(key_set *k) {
    if (k->depth == LEVELS_MAX) { k->stop = true; return; }
    k->start[k->depth++] = k->nkeys;
}

static void level_pop(key_set *k) {
    if (!k->depth) return;
    k->nkeys = k->start[--k->depth];
}

static void where(const char *text, size_t pos, uint32_t *line, uint32_t *col) {   /* (counted once per problem: few) */
    uint32_t l = 0;
    size_t ls = 0;
    for (size_t i = 0; i < pos; i++) if (text[i] == '\n') { l++; ls = i + 1; }
    *line = l;
    *col = (uint32_t)(pos - ls);
}

/* ---- JSON ---- */
static void json_keys(const char *t, size_t n, yc_lint_sink *s, key_set *k) {
    /* per level: 1 an object expecting a key, 2 an object past its key, 3 an array */
    unsigned char kind[LEVELS_MAX];
    int depth = 0;
    for (size_t i = 0; i < n && !k->stop; i++) {
        char c = t[i];
        if (c == '/' && i + 1 < n && t[i + 1] == '/') { while (i < n && t[i] != '\n') i++; continue; }
        if (c == '/' && i + 1 < n && t[i + 1] == '*') { i += 2; while (i + 1 < n && !(t[i] == '*' && t[i + 1] == '/')) i++; i++; continue; }
        if (c == '"') {
            size_t b = i + 1, e = b;
            while (e < n && t[e] != '"') e += t[e] == '\\' ? 2 : 1;
            if (e > n) e = n;
            if (depth && kind[depth - 1] == 1) {
                if (key_add(k, t, (uint32_t)b, (uint32_t)(e - b))) {
                    uint32_t line, col;
                    where(t, i, &line, &col);
                    yc_lint_add(s, line, col, (uint32_t)(e - i + 1), YC_PROB_WARNING, YC_RULE_DUP_KEY, t + b, e - b);
                }
                kind[depth - 1] = 2;
            }
            i = e;
            continue;
        }
        if (c == '{' || c == '[') {
            if (depth == LEVELS_MAX) return;
            kind[depth++] = c == '{' ? 1 : 3;
            level_push(k);
        } else if (c == '}' || c == ']') {
            if (depth) depth--;
            level_pop(k);
        } else if (c == ',' && depth && kind[depth - 1] == 2) kind[depth - 1] = 1;
    }
}

/* ---- shared by TOML and YAML: normalized key text kept in k->bytes ---- */
static bool keep_text(key_set *k, const char *src, size_t n, uint32_t *off) {
    if (k->nbytes + n > KEY_BYTES) { k->stop = true; return false; }
    memcpy(k->bytes + k->nbytes, src, n);
    *off = (uint32_t)k->nbytes;
    k->nbytes += n;
    return true;
}

static size_t line_end(const char *t, size_t n, size_t at) {
    const char *nl = memchr(t + at, '\n', n - at);
    return nl ? (size_t)(nl - t) : n;
}

/* ---- TOML ---- */
/* a key or table name without the blanks around its dots (quoted parts kept as they are) */
static size_t toml_norm(const char *s, size_t n, char *out, size_t cap) {
    size_t o = 0;
    char q = 0;
    for (size_t i = 0; i < n && o + 1 < cap; i++) {
        char c = s[i];
        if (q) { out[o++] = c; if (c == q) q = 0; continue; }
        if (c == '"' || c == '\'') { q = c; out[o++] = c; continue; }
        if (c == ' ' || c == '\t') continue;
        out[o++] = c;
    }
    return o;
}

/* what a value part of a line opens or closes: brackets (arrays, inline tables) and multi-line strings (*ml: 0 none,
 * '"' or '\'' the one open) */
static int toml_scan(const char *s, size_t n, char *ml) {
    int d = 0;
    for (size_t i = 0; i < n; i++) {
        if (*ml) {
            if (i + 2 < n && s[i] == *ml && s[i + 1] == *ml && s[i + 2] == *ml) { *ml = 0; i += 2; }
            else if (*ml == '"' && s[i] == '\\') i++;
            continue;
        }
        char c = s[i];
        if (c == '#') break;
        if ((c == '"' || c == '\'') && i + 2 < n && s[i + 1] == c && s[i + 2] == c) { *ml = c; i += 2; continue; }
        if (c == '"' || c == '\'') {
            for (i++; i < n && s[i] != c; i++) if (c == '"' && s[i] == '\\') i++;
            continue;
        }
        if (c == '[' || c == '{') d++;
        else if (c == ']' || c == '}') d--;
    }
    return d;
}

static void toml_rules(const char *t, size_t n, yc_lint_sink *s, key_set *k) {
    key_set *tables = calloc(1, sizeof *tables);   /* the [tables] seen (one level) */
    if (!tables) abort();
    if (!(tables->bytes = malloc(KEY_BYTES))) abort();
    k->nbytes = 0;
    level_push(tables);
    level_push(k);
    char ml = 0;
    int depth = 0;
    uint32_t line = 0;
    char norm[512];
    for (size_t at = 0; at < n && !k->stop; line++) {
        size_t e = line_end(t, n, at);
        const char *ls = t + at;
        size_t len = e - at;
        if (len && ls[len - 1] == '\r') len--;
        if (ml || depth > 0) { depth += toml_scan(ls, len, &ml); goto next; }
        size_t i = 0;
        while (i < len && (ls[i] == ' ' || ls[i] == '\t')) i++;
        if (i == len || ls[i] == '#') goto next;
        if (ls[i] == '[') {
            bool arr = i + 1 < len && ls[i + 1] == '[';
            size_t b = i + (arr ? 2 : 1), c = b;
            char q = 0;
            while (c < len && (q || ls[c] != ']')) { if (q) { if (ls[c] == q) q = 0; } else if (ls[c] == '"' || ls[c] == '\'') q = ls[c]; c++; }
            size_t nn = toml_norm(ls + b, c - b, norm, sizeof norm);
            level_pop(k);
            level_push(k);   /* a new table: its keys start again */
            uint32_t off;
            if (!arr && nn && keep_text(tables, norm, nn, &off)) {
                if (key_add(tables, tables->bytes, off, (uint32_t)nn)) yc_lint_add(s, line, (uint32_t)i, (uint32_t)(c - i + 1), YC_PROB_WARNING, YC_RULE_DUP_TABLE, norm, nn);
            }
            goto next;
        }
        {   /* key = value */
            size_t c = i;
            char q = 0;
            while (c < len && (q || ls[c] != '=')) { if (q) { if (ls[c] == q) q = 0; } else if (ls[c] == '"' || ls[c] == '\'') q = ls[c]; c++; }
            if (c == len) goto next;   /* not a key line */
            size_t ke = c;
            while (ke > i && (ls[ke - 1] == ' ' || ls[ke - 1] == '\t')) ke--;
            size_t nn = toml_norm(ls + i, ke - i, norm, sizeof norm);
            uint32_t off;
            if (nn && keep_text(k, norm, nn, &off) && key_add(k, k->bytes, off, (uint32_t)nn))
                yc_lint_add(s, line, (uint32_t)i, (uint32_t)(ke - i), YC_PROB_WARNING, YC_RULE_DUP_KEY, norm, nn);
            depth += toml_scan(ls + c + 1, len - c - 1, &ml);
            if (depth < 0) depth = 0;
        }
    next:
        if (e >= n) break;
        at = e + 1;
    }
    free(tables->bytes);
    free(tables);
}

/* ---- YAML ---- */
static bool yaml_templated(const char *t, size_t n) {
    for (size_t i = 0; i + 1 < n; i++) if (t[i] == '{' && (t[i + 1] == '{' || t[i + 1] == '%')) return true;
    return false;
}

/* a quoted scalar from s[i] (its quote): where it ends on this line, or len when it goes on (*open set) */
static size_t yaml_quoted(const char *s, size_t len, size_t i, char *open) {
    char q = s[i];
    for (size_t j = i + 1; j < len; j++) {
        if (q == '"' && s[j] == '\\') { j++; continue; }
        if (s[j] == q) {
            if (q == '\'' && j + 1 < len && s[j + 1] == '\'') { j++; continue; }
            return j;
        }
    }
    *open = q;
    return len;
}

static int flow_scan(const char *s, size_t len, char *open) {   /* brackets of a flow collection, outside quotes */
    int d = 0;
    for (size_t i = 0; i < len; i++) {
        if (*open) {
            if (*open == '"' && s[i] == '\\') { i++; continue; }
            if (s[i] == *open) { if (*open == '\'' && i + 1 < len && s[i + 1] == '\'') i++; else *open = 0; }
            continue;
        }
        char c = s[i];
        if (c == '#' && (i == 0 || s[i - 1] == ' ')) break;
        if (c == '"' || c == '\'') { *open = c; continue; }
        if (c == '[' || c == '{') d++;
        else if (c == ']' || c == '}') d--;
    }
    return d;
}

/* a line's text that is surely a key or an item (not a scalar's continuation, where a tab may be in-line space) */
static bool yaml_structural(const char *s, size_t n) {
    if (n >= 2 && s[0] == '-' && s[1] == ' ') return true;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '#' && i && s[i - 1] == ' ') return false;
        if (s[i] == '"' || s[i] == '\'') return false;
        if (s[i] == ':' && (i + 1 == n || s[i + 1] == ' ')) return i > 0;
    }
    return false;
}

static void yaml_rules(const char *t, size_t n, yc_lint_sink *s, key_set *k) {
    bool keys = !yaml_templated(t, n);
    int cols[LEVELS_MAX];   /* each open mapping's column */
    k->nbytes = 0;
    int block = -1;         /* in a block scalar: its parent's indentation; -1 not */
    char quote = 0;         /* in a quoted scalar going over lines */
    int flow = 0;           /* in a flow collection going over lines */
    uint32_t line = 0;
    for (size_t at = 0; at < n && !k->stop; line++) {
        size_t e = line_end(t, n, at);
        const char *ls = t + at;
        size_t len = e - at;
        if (len && ls[len - 1] == '\r') len--;
        size_t ind = 0;
        while (ind < len && ls[ind] == ' ') ind++;
        size_t ws = ind;
        while (ws < len && (ls[ws] == ' ' || ls[ws] == '\t')) ws++;
        bool blank = ws == len;
        if (block >= 0) {
            if (blank || ws > ind || (int)ind > block) goto next;   /* its content (a tab after spaces: content too) */
            block = -1;
        }
        if (quote) { size_t j = 0; for (; j < len; j++) { if (quote == '"' && ls[j] == '\\') { j++; continue; } if (ls[j] == quote) { quote = 0; break; } } goto next; }
        if (flow > 0) { char q = 0; flow += flow_scan(ls, len, &q); if (flow < 0) flow = 0; goto next; }
        if (blank || ls[ws] == '#') goto next;
        if (ws > ind && yaml_structural(ls + ws, len - ws)) {   /* a tab in a key's or an item's indentation */
            size_t tab = ind;
            while (ls[tab] != '\t') tab++;
            yc_lint_add(s, line, (uint32_t)tab, 1, YC_PROB_ERROR, YC_RULE_YAML_TAB, NULL, 0);
            goto next;
        }
        if (!ind && len >= 3 && (!strncmp(ls, "---", 3) || !strncmp(ls, "...", 3)) && (len == 3 || ls[3] == ' ')) {   /* a new document */
            while (k->depth) level_pop(k);
            goto next;
        }
        size_t i = ind;
        int dash_col = -1;
        while (i + 1 < len && ls[i] == '-' && (ls[i + 1] == ' ' || ls[i + 1] == '\t')) { dash_col = (int)i; i += 2; while (i < len && ls[i] == ' ') i++; }
        if (i + 1 == len && ls[i] == '-') dash_col = (int)i, i = len;
        if (dash_col >= 0) while (k->depth && cols[k->depth - 1] > dash_col) level_pop(k);   /* a new item: its keys start again */
        if (i >= len) goto next;
        /* the key: quoted, or plain up to ": " */
        size_t kb = i, ke = i, vi;
        char c = ls[i];
        if (c == '"' || c == '\'') {
            char open = 0;
            size_t q = yaml_quoted(ls, len, i, &open);
            if (open) { quote = open; goto next; }
            ke = q + 1;
            vi = ke;
            while (vi < len && ls[vi] == ' ') vi++;
            if (vi >= len || ls[vi] != ':' || (vi + 1 < len && ls[vi + 1] != ' ' && ls[vi + 1] != '\t')) {   /* a scalar, not a key */
                goto value;
            }
        } else {
            if (strchr("[{|>&*!%@`?", c)) { vi = i; goto value; }
            size_t j = i;
            while (j < len && !(ls[j] == ':' && (j + 1 == len || ls[j + 1] == ' ' || ls[j + 1] == '\t')) && !(ls[j] == '#' && j > i && ls[j - 1] == ' ')) j++;
            if (j >= len || ls[j] != ':') { vi = i; goto value; }
            ke = j;
            while (ke > kb && ls[ke - 1] == ' ') ke--;
            vi = j;
        }
        {
            int col = (int)kb;
            while (k->depth && cols[k->depth - 1] > col) level_pop(k);
            if (!k->depth || cols[k->depth - 1] != col) {
                if (k->depth == LEVELS_MAX) return;
                cols[k->depth] = col;
                level_push(k);
            }
            uint32_t off;
            bool merge = ke - kb == 2 && !strncmp(ls + kb, "<<", 2);
            if (keys && !merge && keep_text(k, ls + kb, ke - kb, &off) && key_add(k, k->bytes, off, (uint32_t)(ke - kb)))
                yc_lint_add(s, line, (uint32_t)kb, (uint32_t)(ke - kb), YC_PROB_WARNING, YC_RULE_DUP_KEY, ls + kb, ke - kb);
            vi++;   /* past the ':' */
        }
    value:
        while (vi < len && ls[vi] == ' ') vi++;
        while (vi < len && (ls[vi] == '&' || ls[vi] == '!')) { while (vi < len && ls[vi] != ' ') vi++; while (vi < len && ls[vi] == ' ') vi++; }   /* an anchor, a tag */
        if (vi < len) {
            char v = ls[vi];
            if (v == '|' || v == '>') block = (int)ind;   /* (parent: this line's indentation) */
            else if (v == '"' || v == '\'') { char open = 0; yaml_quoted(ls, len, vi, &open); quote = open; }
            else if (v == '[' || v == '{') { char q = 0; flow = flow_scan(ls + vi, len - vi, &q); if (flow < 0) flow = 0; }
        }
    next:
        if (e >= n) break;
        at = e + 1;
    }
}

void yc_lint_config_rules(const char *text, size_t n, const yc_language *lang, yc_lint_sink *s) {
    if (!lang || !lang->id || !n) return;
    bool json = !strcmp(lang->id, "json"), toml = !strcmp(lang->id, "toml"), yaml = !strcmp(lang->id, "yaml");
    if (!json && !toml && !yaml) return;
    if (json) for (int i = 0; i < s->n; i++) if (s->out[i].rule == YC_RULE_JSON) return;   /* does not parse: its keys do not tell */
    key_set *k = calloc(1, sizeof *k);
    if (!k) abort();
    if (!json && !(k->bytes = malloc(KEY_BYTES))) abort();
    if (json) json_keys(text, n, s, k);
    else if (toml) toml_rules(text, n, s, k);
    else yaml_rules(text, n, s, k);
    free(k->bytes);
    free(k);
}
