/* The settings (settings.h): their table, the values in use, the core's copy and what a change
 * does. The keys are Winc's where it has the same setting (crates/winc-config, Apache-2.0). */
#include "ui/settings.h"
#include "ui/ui_internal.h"
#include "ui/lang/tr.h"
#include "os/locale.h"
#include "ui/test/selftest.h"
#include <cui/cui_app.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static const char *const languages[] = { "auto", "en-US", "zh-CN" };
static const char *const themes[] = { "light", "dark", "system" };
static const char *const carets[] = { "off", "snappy", "gliding" };
static const char *const layouts[] = { "ide", "thread" };
static const char *const term_places[] = { "panel", "bottom" };
static const char *const followups[] = { "queue", "steer" };
static const char *const densities[] = { "all", "failed", "none" };

static ui_pref_def defs[PREF_COUNT] = {   /* const but for init: the self tests' layout */
    [PREF_LANGUAGE] = { "ui.language", PREF_CHOICE, 0, 0, 2, languages },
    [PREF_THEME] = { "ui.theme", PREF_CHOICE, 2, 0, 2, themes },
    [PREF_LAYOUT] = { "ui.layout", PREF_CHOICE, LAYOUT_THREAD, 0, 1, layouts },   /* C for a new install (research O1) */
    [PREF_ANIMATIONS] = { "ui.animations", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_CODE_SIZE] = { "editor.fontSize", PREF_NUMBER, 12, 9, 24, NULL },
    [PREF_CARET] = { "editor.smoothCaret", PREF_CHOICE, 0, 0, 2, carets },
    [PREF_STICKY] = { "editor.stickyScroll", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_SELECTION_SPACES] = { "editor.selectionWhitespace", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_PREVIEW_TABS] = { "files.previewTabs", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_DIFF_INLINE] = { "git.diffInline", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_TERM_SIZE] = { "terminal.fontSize", PREF_NUMBER, 13, 9, 24, NULL },
    [PREF_TERM_PLACE] = { "terminal.placeThreadPage", PREF_CHOICE, 0, 0, 1, term_places },
    [PREF_FOLLOWUP] = { "chat.followUp", PREF_CHOICE, 0, 0, 1, followups },
    [PREF_NOTIFY] = { "chat.notifications", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_AGENT_TOOLS] = { "agents.ycodeTools", PREF_SWITCH, 1, 0, 1, NULL },   /* the core reads it when it starts an agent */
    [PREF_BG_TOLD] = { "app.backgroundTold", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_TOOL_DENSITY] = { "chat.toolCalls", PREF_CHOICE, 0, 0, 2, densities },
};

static struct {
    int value[PREF_COUNT];
    bool loaded;            /* the core's copy came at least once */
    int sent;               /* CMD_SETTINGS_SET sent so far (their seq) */
    int applied[PREF_COUNT];   /* what ui_settings_frame last applied; -1 never */
} S;

float ui_code_font = 12, ui_code_line = 18, ui_term_font = 13;

const ui_pref_def *ui_pref_info(int p) { return p >= 0 && p < PREF_COUNT ? &defs[p] : NULL; }

static void init(void) {
    static bool done;
    if (done) return;
    done = true;
    /* the self tests and the benchmarks were written for A; the thread page's own switch to C */
    if (getenv("YCODE_SELFTEST") || getenv("YCODE_BENCH")) defs[PREF_LAYOUT].dflt = LAYOUT_IDE;
    for (int i = 0; i < PREF_COUNT; i++) { S.value[i] = defs[i].dflt; S.applied[i] = -1; }
}

int ui_pref(int p) {
    init();
    return p >= 0 && p < PREF_COUNT ? S.value[p] : 0;
}

bool ui_pref_changed(int p) { return ui_pref(p) != defs[p].dflt; }

/* the language the setting means: the system's for auto (English in a self test, so its text does
 * not depend on the machine; YCODE_LANG overrides) */
static void apply_language(void) {
    int v = S.value[PREF_LANGUAGE], locale = YC_TR_EN_US;
    if (v > 0) locale = yc_tr_match(languages[v]);
    else if (getenv("YCODE_LANG")) locale = yc_tr_match(getenv("YCODE_LANG"));
    else if (!selftest_enabled()) {
        char tag[64];
        yc_os_language(tag, sizeof tag);
        locale = yc_tr_match(tag);
    }
    yc_tr_set_locale(locale < 0 ? YC_TR_EN_US : locale);
}

static void apply_values(void) {
    ui_code_font = (float)S.value[PREF_CODE_SIZE];
    ui_code_line = roundf(ui_code_font * 20 / 13);   /* Winc's: 12 -> 18 */
    ui_term_font = (float)S.value[PREF_TERM_SIZE];
    ui_smooth_caret = S.value[PREF_CARET];
    apply_language();
}

static void send(int p) {
    char json[64];
    const ui_pref_def *d = &defs[p];
    int v = S.value[p];
    if (d->kind == PREF_SWITCH) snprintf(json, sizeof json, "%s", v ? "true" : "false");
    else if (d->kind == PREF_CHOICE) snprintf(json, sizeof json, "\"%s\"", d->values[v]);
    else snprintf(json, sizeof json, "%d", v);
    ui_cmd(CMD_SETTINGS_SET, 0, 0, d->key, v == d->dflt ? NULL : json, 0, ++S.sent);
}

void ui_pref_set(int p, int value) {
    init();
    if (p < 0 || p >= PREF_COUNT) return;
    const ui_pref_def *d = &defs[p];
    if (value < d->min) value = d->min;
    if (value > d->max) value = d->max;
    if (S.value[p] == value) return;
    S.value[p] = value;
    apply_values();
    send(p);
}

void ui_pref_reset(int p) { if (p >= 0 && p < PREF_COUNT) ui_pref_set(p, defs[p].dflt); }

/* a value from the core: the default when it is missing, of the wrong kind or out of range */
static int read_value(const ui_pref_def *d, yyjson_val *v) {
    if (!v) return d->dflt;
    if (d->kind == PREF_SWITCH) return yyjson_is_bool(v) ? (int)yyjson_get_bool(v) : d->dflt;
    if (d->kind == PREF_NUMBER) {
        if (!yyjson_is_int(v)) return d->dflt;
        int64_t n = yyjson_get_sint(v);
        return n < d->min || n > d->max ? d->dflt : (int)n;
    }
    const char *s = yyjson_get_str(v);
    for (int i = 0; s && i <= d->max; i++)
        if (!strcmp(s, d->values[i])) return i;
    return d->dflt;
}

void ui_settings_received(const char *json, int seq) {
    init();
    /* an answer to a change of ours with a later one still on its way: what we have is newer */
    if (seq && seq < S.sent) return;
    yyjson_doc *doc = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(doc);
    for (int i = 0; i < PREF_COUNT; i++)
        S.value[i] = read_value(&defs[i], yyjson_is_obj(root) ? yyjson_obj_get(root, defs[i].key) : NULL);
    yyjson_doc_free(doc);
    S.loaded = true;
    apply_values();
}

/* ---- what a change does that needs the window ---- */

int ui_theme_mode = 2;   /* 0 light, 1 dark, 2 the system's */

void ui_set_theme_mode(cui_ctx *ui, int mode) {
    ui_theme_mode = mode;
    cui_app_follow_system_theme(NULL, mode == 2);
    if (mode == 0) cui_set_theme(ui, CUI_THEME_LIGHT);
    if (mode == 1) cui_set_theme(ui, CUI_THEME_DARK);
}

void ui_settings_frame(cui_ctx *ui) {
    init();
    /* The theme as set: a self test keeps the one it starts with (YCODE_DARK) until a step sets one,
     * and the system's at start is what the window opened with already. */
    int theme = S.value[PREF_THEME];
    if (S.applied[PREF_THEME] != theme) {
        bool first = S.applied[PREF_THEME] < 0;
        S.applied[PREF_THEME] = theme;
        if (!(first && (theme == 2 || selftest_enabled()))) ui_set_theme_mode(ui, theme);
        else ui_theme_mode = theme;
    }
    int anim = S.value[PREF_ANIMATIONS];
    if (S.applied[PREF_ANIMATIONS] != anim) {
        S.applied[PREF_ANIMATIONS] = anim;
        ui_motion_enable(anim != 0);
        cui_set_reduced_motion(ui, anim == 0);
    }
}
