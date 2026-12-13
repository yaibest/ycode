/* The interface's text (tr.h): looking a message up in the language in use and filling in its
 * variables. The patterns come from tools/gen-i18n.py: text as it is, and between control bytes
 * \x01name\x02 (a variable), \x03name\x02 (a select on a variable), \x04key\x02 ... \x05 (one of
 * its variants, the default's key starred), \x06 (the select's end). Plural rules after Winc's
 * locales (crates/winc-i18n, Apache-2.0): English has one and other, Chinese only other. */
#include "ui/lang/tr.h"
#include "base/util.h"   /* yc_snprintf */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#define TR_PLATFORM "macos"
#elif defined(_WIN32)
#define TR_PLATFORM "windows"
#else
#define TR_PLATFORM "linux"
#endif

static int current;   /* YC_TR_* */

void yc_tr_set_locale(int locale) {
    if (locale >= 0 && locale < YC_TR_LOCALES) current = locale;
}

int yc_tr_locale(void) { return current; }

const char *yc_tr_tag(int locale) { return locale == YC_TR_ZH_CN ? "zh-CN" : "en-US"; }
const char *yc_tr_native_name(int locale) { return locale == YC_TR_ZH_CN ? "\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87" : "English"; }

/* Only the language subtag counts: zh-Hans-CN and zh-TW are Chinese (Simplified is the nearest
 * there is), en-GB English. macOS may add _ or @ (zh_CN, en_US@rg=cnzzzz). */
int yc_tr_match(const char *tag) {
    if (!tag) return -1;
    char lang[8];
    size_t n = 0;
    while (tag[n] && tag[n] != '-' && tag[n] != '_' && tag[n] != '@' && tag[n] != '.' && n < sizeof lang - 1) {
        char c = tag[n];
        lang[n++] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    lang[n] = 0;
    if (!strcmp(lang, "zh")) return YC_TR_ZH_CN;
    if (!strcmp(lang, "en")) return YC_TR_EN_US;
    return -1;
}

int yc_tr_find(const char *name) {
    if (!name) return -1;
    int lo = 0, hi = TR_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(yc_tr_names[mid], name);
        if (!c) return mid;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

static const char *pattern(int locale, int id) {
    const char *p = yc_tr_tables[locale][id];
    return p ? p : yc_tr_tables[YC_TR_EN_US][id];
}

/* ---- formatting ---- */

typedef struct { char *out; size_t cap, n; const yc_targ *args; int nargs; int locale; bool cut; } fmt;   /* cut: full, nothing more goes in */

static void put(fmt *f, const char *s, size_t len) {
    if (f->cap == 0 || f->cut) return;
    size_t room = f->cap - 1 - f->n;   /* cut where it does not fit, but not inside a character */
    if (len > room) {
        f->cut = true;
        len = room;
        while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;
    }
    memcpy(f->out + f->n, s, len);
    f->n += len;
    f->out[f->n] = 0;
}

static const yc_targ *arg(const fmt *f, const char *name, size_t len) {
    for (int i = 0; i < f->nargs; i++)
        if (strlen(f->args[i].name) == len && !memcmp(f->args[i].name, name, len)) return &f->args[i];
    return NULL;
}

static const char *plural(int locale, long long n) {
    if (locale == YC_TR_EN_US) return n == 1 ? "one" : "other";
    return "other";
}

/* skips one variant body or a nested select from p (just past its \x02) to its \x05 */
static const char *skip_body(const char *p) {
    int depth = 0;
    for (; *p; p++) {
        if (*p == '\x03') depth++;
        else if (*p == '\x06') depth--;
        else if (*p == '\x05' && depth == 0) return p;
    }
    return p;
}

static const char *run(fmt *f, const char *p, char stop);

/* a select at p (just past \x03); returns past its \x06 */
static const char *select_at(fmt *f, const char *p) {
    const char *name = p;
    while (*p && *p != '\x02') p++;
    size_t nlen = (size_t)(p - name);
    if (*p) p++;
    const yc_targ *a = nlen == 8 && !memcmp(name, "platform", 8) ? NULL : arg(f, name, nlen);
    char value[32];
    const char *val = "", *cat = NULL;
    if (nlen == 8 && !memcmp(name, "platform", 8)) val = TR_PLATFORM;
    else if (a && a->s) val = a->s;
    else if (a) { yc_snprintf(value, sizeof value, "%lld", a->n); val = value; cat = plural(f->locale, a->n); }
    /* first pass: which variant (an exact key, then the plural category, then the default) */
    const char *chosen = NULL, *by_cat = NULL, *dflt = NULL;
    const char *q = p;
    while (*q == '\x04') {
        q++;
        bool star = *q == '*';
        if (star) q++;
        const char *key = q;
        while (*q && *q != '\x02') q++;
        size_t klen = (size_t)(q - key);
        if (*q) q++;
        if (!chosen && strlen(val) == klen && !memcmp(key, val, klen)) chosen = q;
        if (!by_cat && cat && strlen(cat) == klen && !memcmp(key, cat, klen)) by_cat = q;
        if (star) dflt = q;
        q = skip_body(q);
        if (*q) q++;   /* the \x05 */
    }
    const char *body = chosen ? chosen : by_cat ? by_cat : dflt;
    if (body) run(f, body, '\x05');
    return *q == '\x06' ? q + 1 : q;
}

/* writes text from p up to `stop` (0: the end), filling placeables; returns where it stopped */
static const char *run(fmt *f, const char *p, char stop) {
    while (*p && *p != stop) {
        const char *s = p;
        while (*p && *p != stop && *p != '\x01' && *p != '\x03') p++;
        put(f, s, (size_t)(p - s));
        if (*p == '\x01') {
            const char *name = ++p;
            while (*p && *p != '\x02') p++;
            size_t nlen = (size_t)(p - name);
            if (*p) p++;
            if (nlen == 8 && !memcmp(name, "platform", 8)) put(f, TR_PLATFORM, strlen(TR_PLATFORM));
            else {
                const yc_targ *a = arg(f, name, nlen);
                if (a && a->s) put(f, a->s, strlen(a->s));
                else if (a) { char num[32]; int k = yc_snprintf(num, sizeof num, "%lld", a->n); put(f, num, (size_t)k); }
                else { assert(!"a message's variable not given"); put(f, name, nlen); }
            }
        } else if (*p == '\x03') p = select_at(f, p + 1);
    }
    return p;
}

const char *yc_tr_fmt(char *out, size_t cap, int id, int nargs, const yc_targ *args) {
    if (cap) out[0] = 0;
    if (id < 0 || id >= TR_COUNT) return out;
    fmt f = { out, cap, 0, args, nargs, current, false };
    run(&f, pattern(current, id), 0);
    return out;
}

const char *yc_tr_rot(int id, int nargs, const yc_targ *args) {
    static char bufs[32][512];
    static unsigned next;
    char *b = bufs[next++ & 31];
    return yc_tr_fmt(b, sizeof bufs[0], id, nargs, args);
}

/* Messages with only $platform in them, formatted once per language: their number and the
 * languages' are fixed, so this stays bounded (at most TR_COUNT strings per language). */
static char *platform_text[YC_TR_LOCALES][TR_COUNT];

const char *yc_tr(int id) {
    if (id < 0 || id >= TR_COUNT) return "";
    if (yc_tr_kinds[id] == 0) return pattern(current, id);
    assert(yc_tr_kinds[id] == 1 && "a message with variables: use TRF or TRS");
    if (yc_tr_kinds[id] != 1) return yc_tr_rot(id, 0, NULL);
    char **slot = &platform_text[current][id];
    if (!*slot) {
        char buf[1024];
        yc_tr_fmt(buf, sizeof buf, id, 0, NULL);
        size_t n = strlen(buf) + 1;
        *slot = malloc(n);
        if (!*slot) abort();
        memcpy(*slot, buf, n);
    }
    return *slot;
}

static const char *arg_ref(const char *v, char *buf, size_t cap) {
    if (v[0] != YC_T_REF[0]) return v;
    int id = yc_tr_find(v + 1);
    if (id < 0) return v + 1;   /* one this client does not know: its name */
    return yc_tr_fmt(buf, cap, id, 0, NULL);
}

const char *yc_tr_core(const char *s, char *out, size_t cap) {
    if (!s || s[0] != '\x01') return s ? s : "";
    char name[96], a[512], b[512];
    const char *p = s + 1, *e = strchr(p, '\x1f');
    size_t n = e ? (size_t)(e - p) : strlen(p);
    if (n >= sizeof name) n = sizeof name - 1;
    memcpy(name, p, n);
    name[n] = 0;
    a[0] = b[0] = 0;
    if (e) {
        const char *e2 = strchr(e + 1, '\x1f');
        yc_snprintf(a, sizeof a, "%.*s", (int)(e2 ? (size_t)(e2 - e - 1) : strlen(e + 1)), e + 1);
        if (e2) yc_snprintf(b, sizeof b, "%s", e2 + 1);
    }
    int id = yc_tr_find(name);
    if (id < 0) { yc_snprintf(out, cap, "%s", name); return out; }   /* an id this client does not know: its name, not nothing */
    char ra[512], rb[512];   /* an argument that is an id itself (YC_T_REF: a file error's reason), translated too */
    const char *va = arg_ref(a, ra, sizeof ra), *vb = arg_ref(b, rb, sizeof rb);
    yc_targ args[2] = { TS("a", va), TS("b", vb) };
    return yc_tr_fmt(out, cap, id, 2, args);
}

const char *yc_tr_core_rot(const char *s) {
    static char bufs[8][1024];
    static unsigned next;
    return yc_tr_core(s, bufs[next++ & 7], sizeof bufs[0]);
}
