/* A skill's SKILL.md frontmatter (batch 8 step 4, docs/design/roles/skills.md J30): the block between a first line
 * "---" and the next "---", YAML read loosely: name, description (one line, quoted or not; a folded "|" / ">" block
 * joined), disable-model-invocation, user-invocable. Pure (fuzz_skillmd): at most YC_SKILLMD_READ bytes looked at,
 * any bytes taken; a value too long is cut, not inside a character. */
#include "core/agent/skills.h"
#include <string.h>

static size_t cut_utf8(const char *s, size_t n, size_t cap) {   /* the bytes of s (n) that fit cap-1, whole characters */
    if (n < cap) return n;
    n = cap - 1;
    while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

static void put(char *out, size_t cap, const char *s, size_t n) {
    while (n && (s[0] == ' ' || s[0] == '\t')) { s++; n--; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) n--;
    if (n >= 2 && (s[0] == '"' || s[0] == '\'') && s[n - 1] == s[0]) { s++; n -= 2; }   /* quoted */
    n = cut_utf8(s, n, cap);
    memcpy(out, s, n);
    out[n] = 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)out[i] < 0x20) out[i] = ' ';   /* (one line; no control bytes) */
}

static bool truthy(const char *s, size_t n) {
    while (n && (*s == ' ' || *s == '"' || *s == '\'')) { s++; n--; }
    return n >= 4 && (!strncmp(s, "true", 4) || !strncmp(s, "True", 4) || !strncmp(s, "yes", 3));
}

bool yc_skillmd_parse(const char *text, size_t n, yc_skill_meta *out) {
    memset(out, 0, sizeof *out);
    out->user_invocable = true;
    if (!text) return false;
    if (n > YC_SKILLMD_READ) n = YC_SKILLMD_READ;
    size_t at = 0;
    if (n >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) at = 3;   /* a BOM */
    if (n - at < 3 || strncmp(text + at, "---", 3)) return false;
    const char *nl = memchr(text + at, '\n', n - at);
    if (!nl) return false;
    at = (size_t)(nl - text) + 1;
    bool in_desc_block = false;
    size_t desc_len = 0;
    while (at < n) {
        const char *ls = text + at;
        const char *e = memchr(ls, '\n', n - at);
        size_t len = e ? (size_t)(e - ls) : n - at;
        size_t l = len && ls[len - 1] == '\r' ? len - 1 : len;
        if (l >= 3 && !strncmp(ls, "---", 3)) { out->found = true; break; }   /* its end */
        if (in_desc_block) {   /* a folded description's lines: indented */
            if (l && (ls[0] == ' ' || ls[0] == '\t')) {
                size_t k = 0;
                while (k < l && (ls[k] == ' ' || ls[k] == '\t')) k++;
                if (desc_len && desc_len + 1 < sizeof out->description) out->description[desc_len++] = ' ';
                size_t take = cut_utf8(ls + k, l - k, sizeof out->description - desc_len);
                memcpy(out->description + desc_len, ls + k, take);
                for (size_t c = desc_len; c < desc_len + take; c++) if ((unsigned char)out->description[c] < 0x20) out->description[c] = ' ';
                desc_len += take;
                out->description[desc_len] = 0;
                goto next;
            }
            in_desc_block = false;
        }
        {
            const char *colon = memchr(ls, ':', l);
            if (!colon || ls[0] == ' ' || ls[0] == '#') goto next;
            size_t kl = (size_t)(colon - ls), vl = l - kl - 1;
            const char *v = colon + 1;
            if (kl == 4 && !strncmp(ls, "name", 4)) put(out->name, sizeof out->name, v, vl);
            else if (kl == 11 && !strncmp(ls, "description", 11)) {
                size_t k = 0;
                while (k < vl && v[k] == ' ') k++;
                if (k < vl && (v[k] == '|' || v[k] == '>')) { in_desc_block = true; desc_len = 0; out->description[0] = 0; }
                else { put(out->description, sizeof out->description, v, vl); desc_len = strlen(out->description); }
            } else if (kl == 24 && !strncmp(ls, "disable-model-invocation", 24)) out->no_model = truthy(v, vl);
            else if (kl == 14 && !strncmp(ls, "user-invocable", 14)) out->user_invocable = !(vl && !truthy(v, vl) && memchr(v, 'f', vl));
        }
    next:
        if (!e) break;
        at += len + 1;
    }
    return out->found;
}
