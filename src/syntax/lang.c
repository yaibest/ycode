/* Finding a language: by id or name, by file name (whole names, name
 * prefixes such as Dockerfile.dev, extensions, rotated logs), by the
 * interpreter on a #! line, and by a Markdown fence's info string.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-syntax/src/lang.rs
 * (find, detect, detect_with_first_line, shebang, fence_language, embedded), Apache-2.0.
 * The tables themselves are generated into lang_table.c. */
#include "syntax/syntax.h"
#include "base/util.h"   /* yc_snprintf */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#ifdef _MSC_VER
#define strtok_r strtok_s   /* (the same, under MSVC's name) */
#endif

extern const yc_language *const YC_SYN_LANGUAGES[];
extern const int YC_SYN_LANGUAGE_COUNT;
extern const yc_language *const YC_SYN_PLAIN_LANGUAGE;

int yc_syn_language_count(void) { return YC_SYN_LANGUAGE_COUNT; }
const yc_language *yc_syn_language_at(int i) { return i >= 0 && i < YC_SYN_LANGUAGE_COUNT ? YC_SYN_LANGUAGES[i] : NULL; }
const yc_language *yc_syn_plain(void) { return YC_SYN_PLAIN_LANGUAGE; }

static bool eq_nocase(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return *a == *b;
}

static bool in_list(const char *const *list, const char *s) {
    for (; list && *list; list++) if (!strcmp(*list, s)) return true;
    return false;
}

const yc_language *yc_syn_find(const char *key) {
    if (!key) return NULL;
    for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++)
        if (eq_nocase(YC_SYN_LANGUAGES[i]->id, key) || eq_nocase(YC_SYN_LANGUAGES[i]->name, key)) return YC_SYN_LANGUAGES[i];
    return NULL;
}

const yc_language *yc_syn_embedded(bool script) { return yc_syn_find(script ? "typescript" : "scss"); }

const yc_language *yc_syn_detect(const char *file_name) {
    if (!file_name) return YC_SYN_PLAIN_LANGUAGE;
    for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++)
        if (in_list(YC_SYN_LANGUAGES[i]->file_names, file_name)) return YC_SYN_LANGUAGES[i];
    for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++)
        for (const char *const *p = YC_SYN_LANGUAGES[i]->name_prefixes; p && *p; p++)
            if (!strncmp(file_name, *p, strlen(*p))) return YC_SYN_LANGUAGES[i];
    const char *dot = strrchr(file_name, '.');
    if (dot) {
        char ext[64];
        size_t n = strlen(dot + 1);
        if (n < sizeof ext) {
            for (size_t i = 0; i <= n; i++) ext[i] = (char)tolower((unsigned char)dot[1 + i]);
            for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++)
                if (in_list(YC_SYN_LANGUAGES[i]->extensions, ext)) return YC_SYN_LANGUAGES[i];
            /* rotated logs carry a number or a date after the extension: app.log.1, app.log.2026-11-16 */
            bool rotated = n > 0;
            for (size_t i = 0; i < n; i++) rotated &= isdigit((unsigned char)ext[i]) || ext[i] == '-';
            if (rotated && dot - file_name >= 4) {
                const char *s = dot - 4;
                if (s[0] == '.' && tolower((unsigned char)s[1]) == 'l' && tolower((unsigned char)s[2]) == 'o' && tolower((unsigned char)s[3]) == 'g')
                    return yc_syn_find("log");
            }
        }
    }
    return YC_SYN_PLAIN_LANGUAGE;
}

/* #!/usr/bin/env -S python3 -u: the first argument of env that is no option names the interpreter */
static const yc_language *shebang(const char *line) {
    if (!line || line[0] != '#' || line[1] != '!') return NULL;
    char buf[256];
    yc_snprintf(buf, sizeof buf, "%s", line + 2);
    char *save = NULL, *w = strtok_r(buf, " \t\r\n", &save);
    if (!w) return NULL;
    char *slash = strrchr(w, '/');
    char *program = slash ? slash + 1 : w;
    if (!strcmp(program, "env")) {
        while ((program = strtok_r(NULL, " \t\r\n", &save)) && program[0] == '-') {}
        if (!program) return NULL;
    }
    size_t n = strlen(program);
    while (n && (isdigit((unsigned char)program[n - 1]) || program[n - 1] == '.')) program[--n] = 0;
    for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++)
        if (in_list(YC_SYN_LANGUAGES[i]->interpreters, program)) return YC_SYN_LANGUAGES[i];
    return NULL;
}

const yc_language *yc_syn_detect_first_line(const char *file_name, const char *first_line) {
    const yc_language *l = yc_syn_detect(file_name);
    if (l != YC_SYN_PLAIN_LANGUAGE) return l;
    const yc_language *s = shebang(first_line);
    return s ? s : l;
}

static const char *const FENCE_ALIASES[][2] = {
    { "make", "makefile" }, { "objc", "objective-c" }, { "golang", "go" }, { "docker", "dockerfile" },
    { "pwsh", "powershell" }, { "terraform", "hcl" }, { "console", "shell" },
};

static int index_of(const yc_language *l) {
    for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++) if (YC_SYN_LANGUAGES[i] == l) return i;
    return -1;
}

int yc_syn_fence_language(const uint32_t *info, size_t n) {
    /* the first word, cut at white space, commas and braces, without leading dots */
    size_t i = 0;
    while (i < n && (info[i] == ' ' || info[i] == '\t' || info[i] == ',' || info[i] == '{' || info[i] == '}')) i++;
    char word[64];
    size_t w = 0;
    for (; i < n && !(info[i] == ' ' || info[i] == '\t' || info[i] == ',' || info[i] == '{' || info[i] == '}'); i++) {
        if (info[i] >= 0x80) return -1;   /* not a language name */
        if (w + 1 < sizeof word) word[w++] = (char)info[i];
    }
    word[w] = 0;
    char *wp = word;
    while (*wp == '.') wp++;
    if (!*wp) return -1;
    const yc_language *l = yc_syn_find(wp);
    for (size_t k = 0; !l && k < sizeof FENCE_ALIASES / sizeof FENCE_ALIASES[0]; k++)
        if (eq_nocase(FENCE_ALIASES[k][0], wp)) l = yc_syn_find(FENCE_ALIASES[k][1]);
    if (!l) {
        char name[80];
        yc_snprintf(name, sizeof name, "x.%s", wp);
        l = yc_syn_detect(name);
        if (l == YC_SYN_PLAIN_LANGUAGE) return -1;
    }
    int at = index_of(l);
    return at >= 0 && at < 256 ? at : -1;
}

/* ---- names (Translated from Winc, crates/winc-syntax/src/lang.rs: RELATED, is_related,
 * is_name_char, is_name, name_range; Apache-2.0. Modified: C over bytes, every byte from 0x80
 * a letter.) ---- */

static const char *const RELATED[][10] = {
    { "c", "cpp", "objective-c", "objective-cpp", NULL },
    { "javascript", "typescript", "arkts", "html", "vue", "svelte", "wxml", "wxs", NULL },
    { "css", "scss", "sass", "less", "html", "vue", "svelte", "wxml", "wxss", NULL },
    { "java", "kotlin", "scala", "groovy", NULL },
    { "shell", "dockerfile", "makefile", NULL },
    { "elixir", "erlang", NULL },
    { "csharp", "fsharp", NULL },
};

static bool in_group(const char *const *g, const char *id) {
    for (int i = 0; g[i]; i++) if (!strcmp(g[i], id)) return true;
    return false;
}

bool yc_syn_is_related(const yc_language *a, const yc_language *b) {
    if (!a || !b) return false;
    if (!strcmp(a->id, b->id)) return true;
    for (size_t i = 0; i < sizeof RELATED / sizeof RELATED[0]; i++)
        if (in_group(RELATED[i], a->id) && in_group(RELATED[i], b->id)) return true;
    return false;
}

static bool in_chars(const uint32_t *list, uint32_t c) {
    for (const uint32_t *p = list; p && *p; p++) if (*p == c) return true;
    return false;
}

bool yc_syn_is_name_char(const yc_language *l, unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80 || in_chars(l->name_chars, c);
}

bool yc_syn_is_name(const yc_language *l, const char *w, size_t n) {
    size_t a = 0;
    while (a < n && in_chars(l->name_sigils, (unsigned char)w[a])) a++;
    if (n > a && in_chars(l->name_suffixes, (unsigned char)w[n - 1])) n--;
    if (a >= n) return false;
    unsigned char f = (unsigned char)w[a];
    if (!((f >= 'a' && f <= 'z') || (f >= 'A' && f <= 'Z') || f == '_' || f >= 0x80 || in_chars(l->name_chars, f))) return false;
    for (size_t i = a + 1; i < n; i++) if (!yc_syn_is_name_char(l, (unsigned char)w[i])) return false;
    return true;
}

bool yc_syn_name_range(const yc_language *l, const char *s, size_t n, size_t at, size_t *start, size_t *end) {
    size_t k;
    if (at < n && yc_syn_is_name_char(l, (unsigned char)s[at])) k = at;
    else if (at > 0 && at - 1 < n && yc_syn_is_name_char(l, (unsigned char)s[at - 1])) k = at - 1;
    else return false;
    size_t a = k, b = k + 1;
    while (a > 0 && yc_syn_is_name_char(l, (unsigned char)s[a - 1])) a--;
    while (a > 0 && in_chars(l->name_sigils, (unsigned char)s[a - 1])) a--;
    while (b < n && yc_syn_is_name_char(l, (unsigned char)s[b])) b++;
    if (b < n && in_chars(l->name_suffixes, (unsigned char)s[b])) b++;
    if (!yc_syn_is_name(l, s + a, b - a)) return false;
    *start = a;
    *end = b;
    return true;
}
