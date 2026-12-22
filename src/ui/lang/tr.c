/* The interface's text (tr.h): ycode's languages and the core's marked text over YKit's runtime
 * (third_party/ykit: ykit/i18n.h, the catalog kit_tr_yc that tools/gen-i18n.py makes). Until
 * 2026-12-21 the runtime was here; it moved to YKit as it was (the way Winc does it: crates/winc-i18n,
 * Apache-2.0). */
#include "ui/lang/tr.h"
#include "base/util.h"   /* yb_snprintf, YB_T_REF */
#include <string.h>

/* ycode's languages, YC_TR_*'s order: the folders of src/ui/lang/locales */
static const char *const tags[YC_TR_LOCALES] = { "en-US", "zh-CN" };
static const char *const names[YC_TR_LOCALES] = { "English", "\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87" };
static int current;   /* YC_TR_* */

void yc_tr_set_locale(int locale) {
    if (locale < 0 || locale >= YC_TR_LOCALES) return;
    current = locale;
    kit_tr_set_locale(tags[locale]);   /* (YKit's words follow) */
}

int yc_tr_locale(void) { return current; }
const char *yc_tr_tag(int locale) { return locale >= 0 && locale < YC_TR_LOCALES ? tags[locale] : tags[0]; }
const char *yc_tr_native_name(int locale) { return locale >= 0 && locale < YC_TR_LOCALES ? names[locale] : names[0]; }

/* Only the language subtag counts: zh-Hans-CN and zh-TW are Chinese (Simplified is the nearest
 * there is), en-GB English. macOS may add _ or @ (zh_CN, en_US@rg=cnzzzz). */
int yc_tr_match(const char *tag) { return kit_tr_match(tag, tags, YC_TR_LOCALES); }

int yc_tr_find(const char *name) { return kit_tr_find(&kit_tr_yc, name); }
const char *yc_tr(int id) { return kit_tr(&kit_tr_yc, id); }
const char *yc_tr_fmt(char *out, size_t cap, int id, int nargs, const yc_targ *args) { return kit_tr_fmt(out, cap, &kit_tr_yc, id, nargs, args); }
const char *yc_tr_rot(int id, int nargs, const yc_targ *args) { return kit_tr_rot(&kit_tr_yc, id, nargs, args); }

static const char *arg_ref(const char *v, char *buf, size_t cap) {
    if (v[0] != YB_T_REF[0]) return v;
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
        yb_snprintf(a, sizeof a, "%.*s", (int)(e2 ? (size_t)(e2 - e - 1) : strlen(e + 1)), e + 1);
        if (e2) yb_snprintf(b, sizeof b, "%s", e2 + 1);
    }
    int id = yc_tr_find(name);
    if (id < 0) { yb_snprintf(out, cap, "%s", name); return out; }   /* an id this client does not know: its name, not nothing */
    char ra[512], rb[512];   /* an argument that is an id itself (YB_T_REF: a file error's reason), translated too */
    const char *va = arg_ref(a, ra, sizeof ra), *vb = arg_ref(b, rb, sizeof rb);
    yc_targ args[2] = { TS("a", va), TS("b", vb) };
    return yc_tr_fmt(out, cap, id, 2, args);
}

const char *yc_tr_core_rot(const char *s) {
    static char bufs[8][1024];
    static unsigned next;
    return yc_tr_core(s, bufs[next++ & 7], sizeof bufs[0]);
}
