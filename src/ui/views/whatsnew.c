/* "What's new" (docs/releasing.md "更新内容"): the changelog this build carries (changelog/<version>.<lang>.md, compiled in
 * by CMake: whatsnew_data.c; read by text/changelog.c). The first start of a newer version than the one run last
 * (ui.seenVersion, a setting of this computer's) says so once in a toast that stays a while, its button opening the
 * panel; the panel is also in the command palette and on the About page. A first run, a downgrade and the self tests
 * only remember the version. An update from a version before ui.seenVersion existed (the setting not there, but projects
 * are) is told as one too.
 *
 * The panel: the versions up to this one's, newest first (at most YB_CHANGELOG_SHOW; the website has the rest), in the
 * interface's language (else English), the ones newer than the version run before marked new, a preview's release
 * marked preview while it is not out. Window-level: kit_modal, the versions in a scroll area, the website's link
 * fixed under it. */
#include "ui/ui_internal.h"
#include "ui/settings.h"
#include "ui/lang/tr.h"
#include "ui/test/selftest.h"
#include "text/changelog.h"
#include "base/util.h"
#include "base/version.h"
#include <stdlib.h>
#include <string.h>

#ifndef YCODE_VERSION_TEXT   /* CMake sets it from the project's version */
#define YCODE_VERSION_TEXT "dev"
#endif

extern const yb_changelog_file yc_changelog_files[];   /* whatsnew_data.c */
extern const int yc_changelog_nfiles;

#define WN_SITE "https://code.yai.best"
#define WN_SETTLE 3.0            /* seconds after the settings came before deciding: the window settled, the projects there */
#define WN_TOAST_SECONDS 20.0f   /* the toast stays this long (the pointer on it holds it) */
#define WN_TOAST_TEXT 110        /* bytes of the summary in the toast (about three lines; CUI keeps 256): its first sentence,
                                  * cut at a character */
#define WN_VERSION 72

static struct {
    bool open;
    bool decided;                 /* this run's look at ui.seenVersion done */
    bool test_armed;              /* a self test: looked only once the scenario has set the version before */
    double settled_from;          /* when the settings were first here (yb_now), 0 not yet */
    int toast;                    /* the toast's handle, 0 none */
    char before[WN_VERSION];      /* the version run before this one, when this run told of an update ("" none) */
    bool before_unknown;          /* an update from a version that did not remember itself: only this one's marked new */
    bool picked;
    int lang;                     /* the language picked in */
    int n;
    yb_changelog_entry e[YB_CHANGELOG_SHOW];
} W;

static void pick(void) {
    int lang = yc_tr_locale();
    if (W.picked && W.lang == lang) return;
    W.picked = true;
    W.lang = lang;
    int idx[YB_CHANGELOG_SHOW];
    int n = yb_changelog_pick(yc_changelog_files, yc_changelog_nfiles, YCODE_VERSION_TEXT, lang == YC_TR_ZH_CN ? "zh" : "en", idx, YB_CHANGELOG_SHOW);
    W.n = 0;
    for (int k = 0; k < n; k++) {
        const yb_changelog_file *f = &yc_changelog_files[idx[k]];
        if (yb_changelog_parse(f->text, f->len, &W.e[W.n])) W.n++;
    }
}

static void version_of(const yb_changelog_entry *e, char *out, size_t cap) {
    size_t n = e->nversion < cap - 1 ? e->nversion : cap - 1;
    memcpy(out, e->version, n);
    out[n] = 0;
}

/* this version's release ("0.9.0" of "0.9.0-beta.1") is e's */
static bool is_current(const yb_changelog_entry *e) {
    char v[WN_VERSION], cur[WN_VERSION];
    version_of(e, v, sizeof v);
    yb_snprintf(cur, sizeof cur, "%s", YCODE_VERSION_TEXT);
    char *dash = strchr(cur, '-'), *plus = strchr(cur, '+');
    if (dash) *dash = 0;
    if (plus) *plus = 0;
    return yb_version_cmp_text(v, cur) == 0;
}

static bool is_new(const yb_changelog_entry *e) {
    if (W.before_unknown) return is_current(e);
    if (!W.before[0]) return false;
    char v[WN_VERSION];
    version_of(e, v, sizeof v);
    /* a preview's release (0.9.0) is newer than the preview run before (0.9.0-beta.1): new again, as it may have grown */
    return yb_version_cmp_text(v, W.before) > 0;
}

/* the summary's first sentence on one line, at most WN_TOAST_TEXT bytes */
static void toast_line(const yb_changelog_entry *e, char *out, size_t cap) {
    out[0] = 0;
    if (!e || !e->nsummary) return;
    size_t n = e->nsummary;
    for (size_t i = 0; i + 1 < n; i++) {
        if (i + 3 <= n && !memcmp(e->summary + i, "\xe3\x80\x82", 3)) { n = i + 3; break; }   /* 。 */
        if (e->summary[i] == '.' && (e->summary[i + 1] == ' ' || e->summary[i + 1] == '\n')) { n = i + 1; break; }
    }
    bool cut = false;
    size_t lim = cap - 4 < WN_TOAST_TEXT ? cap - 4 : WN_TOAST_TEXT;
    if (n > lim) { n = yb_utf8_cut(e->summary, n, lim); cut = true; }
    size_t k = 0;
    for (size_t i = 0; i < n; i++) out[k++] = e->summary[i] == '\n' || e->summary[i] == '\r' ? ' ' : e->summary[i];
    if (cut) { memcpy(out + k, "\xe2\x80\xa6", 3); k += 3; }   /* … */
    out[k] = 0;
}

static void tell(cui_ctx *ui) {
    pick();
    const yb_changelog_entry *e = W.n && is_current(&W.e[0]) ? &W.e[0] : NULL;
    char title[128], line[WN_TOAST_TEXT + 8];
    TRF(title, sizeof title, whatsnew_updated, TS("version", YCODE_VERSION_TEXT));
    toast_line(e, line, sizeof line);
    W.toast = kit_toast_action(ui, title, line[0] ? line : NULL, TR(whatsnew_see), WN_TOAST_SECONDS);
}

/* once a run, when the settings are here and the window has settled */
static void decide(cui_ctx *ui) {
    if (W.decided || !ui_settings_loaded()) return;
    if ((selftest_enabled() && !W.test_armed) || getenv("YCODE_BENCH") || getenv("YCODE_RECORD")) {
        if (!selftest_enabled()) W.decided = true;   /* not over a self test's, a benchmark's or a recording's frames; the
                                                      * version not remembered (a self test's: until its scenario arms it) */
        return;
    }
    double now = yb_now();
    if (!W.settled_from) W.settled_from = now;
    if (now - W.settled_from < WN_SETTLE) { cui_request_wakeup(ui, (float)(WN_SETTLE - (now - W.settled_from)) + 0.05f); return; }
    W.decided = true;
    const char *cur = YCODE_VERSION_TEXT;
    yb_version v;
    if (!yb_version_parse(cur, strlen(cur), &v)) return;   /* a build without a version */
    char seen[WN_VERSION];
    yb_snprintf(seen, sizeof seen, "%s", ui_pref_seen_version());
    if (!strcmp(seen, cur)) return;
    bool update = yb_changelog_is_update(seen, cur) != 0, unknown = !seen[0] && M.nprojects > 0;
    ui_pref_set_seen_version(cur);
    if (!update && !unknown) return;
    yb_snprintf(W.before, sizeof W.before, "%s", seen);
    W.before_unknown = unknown;
    tell(ui);
}

void ui_whatsnew_open(void) { W.open = true; }

static void entry(cui_ctx *ui, const yb_changelog_entry *e) {
    const kit_palette *p = kit_pal();
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
            char v[WN_VERSION], date[32];
            version_of(e, v, sizeof v);
            kit_text(ui, v, .medium = true, .nowrap = true);
            if (e->ndate) {
                size_t n = e->ndate < sizeof date - 1 ? e->ndate : sizeof date - 1;
                memcpy(date, e->date, n);
                date[n] = 0;
                kit_text(ui, date, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            }
            if (is_new(e)) kit_badge(ui, TR(whatsnew_new), NULL);
            if (!e->released) kit_badge(ui, TR(whatsnew_preview), NULL);
        }
        if (e->nbody) {
            cui_markdown_result r = cui_markdown(ui, "md", e->body, .length = (int)e->nbody, .size = KIT_FONT, .color = kit_c(p->text),
                                                 .compact = true, .code_block = ui_markdown_code);   /* its headings under the version's */
            if (r.link) ui_open_link(ui, 0, NULL, 0, true, r.link);
        }
    }
}

static void panel(cui_ctx *ui) {
    pick();
    kit_modal(ui, "whatsnew", &W.open, .width = 640, .height = 600) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 16, .gap = 10) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, TR(whatsnew_title), .medium = true, .fill = true);
                if (kit_tool(ui, "whatsnew-close", KIT_TOOL_CLOSE, false, true, 0, TR(settings_close), KIT_BUTTON, KIT_BUTTON)) W.open = false;
            }
            if (!W.n) kit_empty(ui, TR(whatsnew_none), NULL, NULL, NULL);
            else cui_scroll(ui, .id = "whatsnew-scroll", .width = CUI_FILL, .height = CUI_FILL, .gap = 22) {
                for (int i = 0; i < W.n; i++) {
                    cui_push_id_int(ui, i);
                    entry(ui, &W.e[i]);
                    cui_pop_id(ui);
                }
            }
            cui_row(ui, .width = CUI_FILL) {   /* outside the scroll area: always there */
                if (kit_link(ui, "whatsnew-all", TR(whatsnew_all)))
                    ui_open_link(ui, 0, NULL, 0, true, W.lang == YC_TR_ZH_CN ? WN_SITE "/zh/changelog/" : WN_SITE "/changelog/");
            }
        }
    }
}

/* view.c, each frame */
void ui_whatsnew_frame(cui_ctx *ui) {
    decide(ui);
    if (W.toast && kit_toast_clicked(ui, W.toast)) W.open = true;
    if (W.open && W.toast) { kit_toast_dismiss(ui, W.toast); W.toast = 0; }   /* the panel says it all now */
    if (W.open) panel(ui);
}

/* self test: start again as though the version run before were seen (with projects, "" is one from before the setting);
 * the panel closed */
void ui_whatsnew_test_seen(const char *seen) {
    ui_pref_set_seen_version(seen);
    W.test_armed = true;
    W.decided = false;
    W.settled_from = 0;
    W.toast = 0;
    W.before[0] = 0;
    W.before_unknown = false;
    W.open = false;
}

/* self test: the toast's handle (0 none), the panel open, the versions in it and how many marked new */
void ui_whatsnew_test_state(int *toast, bool *open, int *shown, int *marked) {
    pick();
    int m = 0;
    for (int i = 0; i < W.n; i++) m += is_new(&W.e[i]);
    if (toast) *toast = W.toast;
    if (open) *open = W.open;
    if (shown) *shown = W.n;
    if (marked) *marked = m;
}
