/* The settings (settings.h): their table, the values in use, the core's copy and what a change
 * does. The keys are Winc's where it has the same setting (crates/winc-config, Apache-2.0). */
#include "ui/settings.h"
#include "proto/link.h"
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
static const char *const layouts[] = { "ide", "thread", "bench" };
static const char *const docks[] = { "off", "side", "bottom", "auto" };
static const char *const bench_docks[] = { "side", "bottom", "auto" };
static const char *const dock_tiles[] = { "solid", "plain", "gradient" };
static const char *const dock_ats[] = { "statusBar", "composer" };
static const char *const term_places[] = { "panel", "bottom" };
static const char *const followups[] = { "queue", "steer" };
static const char *const densities[] = { "all", "failed", "none" };
static const char *const wt_starts[] = { "head", "remote" };
static const char *const pickers[] = { "system", "builtin" };
static const char *const channels[] = { "stable", "preview" };
static const char *const md_modes[] = { "source", "split", "preview" };   /* (FILE_MODE_*'s order) */
static const char *const zooms[UI_ZOOMS] = { "80", "90", "100", "110", "120", "130", "140", "150" };   /* percent */

static ui_pref_def defs[PREF_COUNT] = {   /* const but for init: the self tests' layout */
    [PREF_LANGUAGE] = { "ui.language", PREF_CHOICE, 0, 0, 2, languages },
    [PREF_THEME] = { "ui.theme", PREF_CHOICE, 2, 0, 2, themes },
    [PREF_LAYOUT] = { "ui.layout", PREF_CHOICE, LAYOUT_THREAD, 0, 2, layouts },   /* C for a new install (research O1) */
    [PREF_ANIMATIONS] = { "ui.animations", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_CODE_SIZE] = { "editor.fontSize", PREF_NUMBER, 12, 9, 24, NULL },
    [PREF_CARET] = { "editor.smoothCaret", PREF_CHOICE, 0, 0, 2, carets },
    [PREF_STICKY] = { "editor.stickyScroll", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_SELECTION_SPACES] = { "editor.selectionWhitespace", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_PREVIEW_TABS] = { "files.previewTabs", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_MD_LIVE] = { "files.markdownLive", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_MD_TOOLBAR] = { "files.markdownToolbar", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_NET_IMAGES] = { "files.networkImages", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_DIFF_INLINE] = { "git.diffInline", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_TERM_SIZE] = { "terminal.fontSize", PREF_NUMBER, 13, 9, 24, NULL },
    [PREF_DOCK_IDE] = { "dock.ide", PREF_CHOICE, 0, 0, 3, docks },   /* batch 14: A's Dock is the person's to turn on */
    [PREF_DOCK_BENCH] = { "dock.workbench", PREF_CHOICE, 2, 0, 2, bench_docks },   /* the workbench always has one: auto */
    [PREF_DOCK_TILES] = { "dock.tiles", PREF_CHOICE, 0, 0, 2, dock_tiles },
    [PREF_DOCK_SPACES] = { "dock.spaces", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_DOCK_AT] = { "dock.handle", PREF_CHOICE, 0, 0, 1, dock_ats },
    [PREF_TERM_PLACE] = { "terminal.placeThreadPage", PREF_CHOICE, 1, 0, 1, term_places },   /* bottom (2026-12-10) */
    [PREF_FOLLOWUP] = { "chat.followUp", PREF_CHOICE, 0, 0, 1, followups },
    [PREF_NOTIFY] = { "chat.notifications", PREF_SWITCH, 1, 0, 1, NULL },   /* (F11: now "a turn finished") */
    [PREF_NOTIFY_FAILED] = { "chat.notifyFailed", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_NOTIFY_WAITING] = { "chat.notifyWaiting", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_AGENT_TOOLS] = { "agents.ycodeTools", PREF_SWITCH, 1, 0, 1, NULL },   /* the core reads it when it starts an agent */
    [PREF_AUTO_TOLD] = { "agents.autoApproveTold", PREF_SWITCH, 0, 0, 1, NULL },   /* (the confirmation's "don't ask again"; no row) */
    [PREF_NAMED_NO_ASK] = { "agents.namedNoAsk", PREF_SWITCH, 1, 0, 1, NULL },   /* the core reads it (J11) */
    [PREF_INTROS_AUTO] = { "intros.auto", PREF_SWITCH, 1, 0, 1, NULL },   /* the core reads it (agent/intro.c) */
    [PREF_STARTED_AT_ONCE] = { "agents.startedAtOnce", PREF_NUMBER, 6, 1, 32, NULL },   /* the core reads it (G46) */
    [PREF_UNATTENDED_ASK] = { "agents.unattendedAsk", PREF_NUMBER, 30, 1, 1440, NULL },   /* the core reads it (J52) */
    [PREF_RUN_TURNS] = { "agents.runTurns", PREF_NUMBER, 40, 1, 1000, NULL },             /* the core reads them (J51) */
    [PREF_RUN_MINUTES] = { "agents.runMinutes", PREF_NUMBER, 120, 1, 1440, NULL },
    [PREF_RUN_TOKENS_K] = { "agents.runTokensK", PREF_NUMBER, 20000, 0, 100000000, NULL },
    [PREF_BG_TOLD] = { "app.backgroundTold", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_TOOL_DENSITY] = { "chat.toolCalls", PREF_CHOICE, 0, 0, 2, densities },
    [PREF_CODE_FONT] = { "editor.fontFamily", PREF_FONT, 0, 0, 1, NULL },
    [PREF_TERM_FONT] = { "terminal.fontFamily", PREF_FONT, 0, 0, 1, NULL },
    [PREF_WT_START] = { "git.worktreeStart", PREF_CHOICE, 0, 0, 1, wt_starts },
    [PREF_WT_CLEAN_DAYS] = { "git.worktreeCleanDays", PREF_NUMBER, 0, 0, 365, NULL },   /* the core reads it (storage.c) */
    [PREF_PROBLEMS] = { "editor.problems", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_PROBLEM_TOOLS] = { "editor.problemTools", PREF_SWITCH, 1, 0, 1, NULL },   /* the core reads it */
    [PREF_WORD_COMPLETE] = { "editor.wordComplete", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_PROBLEM_HINTS] = { "editor.problemHints", PREF_SWITCH, 0, 0, 1, NULL },   /* the core reads it too */
    [PREF_SUGGEST] = { "editor.suggest", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_AUTO_CLOSE] = { "editor.autoClosePairs", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_CONTINUE_COMMENTS] = { "editor.continueComments", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_INLINE_BLAME] = { "git.inlineBlame", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_TRAY_ICON] = { "app.trayIcon", PREF_SWITCH, 1, 0, 1, NULL },   /* the tray reads it (EV_SETTINGS) */
    [PREF_TERM_TITLES] = { "terminal.programTitles", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_TERM_NOTIFY] = { "terminal.notifications", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_RUNNING_GLOW] = { "chat.runningGlow", PREF_SWITCH, 1, 0, 1, NULL },
    [PREF_MD_MODE] = { "files.markdownOpens", PREF_CHOICE, 0, 0, 2, md_modes },
    [PREF_UPDATE_CHECK] = { "update.check", PREF_SWITCH, 1, 0, 1, NULL },          /* the core reads them (update/update.c) */
    [PREF_UPDATE_AUTO] = { "update.autoDownload", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_UPDATE_CHANNEL] = { "update.channel", PREF_CHOICE, 0, 0, 1, channels },   /* a preview build's default: preview (init) */
    [PREF_TRANSLATE_SEND] = { "translation.send", PREF_SWITCH, 0, 0, 1, NULL },     /* the core reads it (agent/sendtr.c) */
    [PREF_UI_ZOOM] = { "ui.zoom", PREF_CHOICE, 2, 0, UI_ZOOMS - 1, zooms },
    [PREF_BOTS] = { "bots.enabled", PREF_SWITCH, 0, 0, 1, NULL },
    [PREF_THREADS_SHOWN] = { "threads.shown", PREF_NUMBER, 3, 1, 20 },
    [PREF_FILE_PICKER] = { "files.picker", PREF_CHOICE, 0, 0, 1, pickers },   /* the core reads it too (core/bot/bot.c yc_bots_on) */
};

static struct {
    int value[PREF_COUNT];
    bool loaded;            /* the core's copy came at least once */
    int sent;               /* CMD_SETTINGS_SET sent so far to this computer's core (their seq) */
    int sent_env;           /* batch 9: ... to the current remote environment's (0 again with each one) */
    int applied[PREF_COUNT];   /* what ui_settings_frame last applied; -1 never */
    ui_font_pref font[PREF_COUNT];   /* a PREF_FONT's value */
    int font_ver[PREF_COUNT], font_applied[PREF_COUNT];   /* changed, and applied, at these counts */
} S;

float ui_code_font = 12, ui_code_line = 18, ui_term_font = 13;

const ui_pref_def *ui_pref_info(int p) { return p >= 0 && p < PREF_COUNT ? &defs[p] : NULL; }

/* the environment's settings (settings.h); every other one is this computer's. The core reads most of these */
static const unsigned char env_scope[PREF_COUNT] = {
    [PREF_AGENT_TOOLS] = 1, [PREF_NAMED_NO_ASK] = 1, [PREF_STARTED_AT_ONCE] = 1, [PREF_UNATTENDED_ASK] = 1,
    [PREF_RUN_TURNS] = 1, [PREF_RUN_MINUTES] = 1, [PREF_RUN_TOKENS_K] = 1, [PREF_WT_START] = 1, [PREF_WT_CLEAN_DAYS] = 1,
    [PREF_PROBLEM_TOOLS] = 1, [PREF_PROBLEM_HINTS] = 1, [PREF_TRANSLATE_SEND] = 1, [PREF_BOTS] = 1, [PREF_INTROS_AUTO] = 1, [PREF_NET_IMAGES] = 1,
};

int ui_pref_scope(int p) { return p >= 0 && p < PREF_COUNT && env_scope[p] ? PREF_SCOPE_ENV : PREF_SCOPE_CLIENT; }
int ui_pref_text_scope(int t) { (void)t; return PREF_SCOPE_ENV; }

int ui_pref_key_scope(const char *key);
/* batch 9: a change to the core whose setting it is: this computer's to its own core, the environment's to the current
 * one's (the same core while the current environment is this computer) */
static void send_setting(const char *key, const char *json) {
    yc_msg *m = yc_msg_new(CMD_SETTINGS_SET);
    m->s1 = yb_strdup(key);
    m->s2 = json ? yb_strdup(json) : NULL;
    if (yc_link_remote_on() && ui_pref_key_scope(key) == PREF_SCOPE_ENV) { m->seq = ++S.sent_env; yc_core_send(m); }
    else { m->seq = ++S.sent; yc_home_send(m); }
}

/* a remote environment became current, or the home again: its settings' answers counted from nothing */
void ui_settings_env_switched(void) { S.sent_env = 0; }   /* worktrees, the shell, translation, what YCode still asks */

int ui_pref_key_scope(const char *key) {
    if (!key) return PREF_SCOPE_ENV;
    for (int p = 0; p < PREF_COUNT; p++) if (defs[p].key && !strcmp(defs[p].key, key)) return ui_pref_scope(p);
    if (!strncmp(key, "keys.", 5) || !strncmp(key, "ui.", 3)) return PREF_SCOPE_CLIENT;   /* (keys.bindings, the themes chosen) */
    return PREF_SCOPE_ENV;
}

static void init(void) {
    static bool done;
    if (done) return;
    done = true;
    /* the self tests and the benchmarks were written for A; the thread page's own switch to C */
    if (getenv("YCODE_SELFTEST") || getenv("YCODE_BENCH")) {
        defs[PREF_LAYOUT].dflt = LAYOUT_IDE;
        defs[PREF_TERM_PLACE].dflt = 0;   /* and C's scenes for the terminal as a tab of the panel */
        defs[PREF_BOTS].dflt = 1;         /* and the bots' scenes for bots on (as the core's default there) */
    }
#ifdef YCODE_VERSION_TEXT
    if (strchr(YCODE_VERSION_TEXT, '-')) defs[PREF_UPDATE_CHANNEL].dflt = 1;   /* a preview keeps getting previews (as the core does) */
#endif
    for (int i = 0; i < PREF_COUNT; i++) { S.value[i] = defs[i].dflt; S.applied[i] = -1; }
}

int ui_pref(int p) {
    init();
    return p >= 0 && p < PREF_COUNT ? S.value[p] : 0;
}

bool ui_pref_changed(int p) { return ui_pref(p) != defs[p].dflt; }

int ui_zoom_percent(int value) { return value >= 0 && value < UI_ZOOMS ? atoi(zooms[value]) : 100; }

void ui_zoom_step(int d) {
    ui_pref_set(PREF_UI_ZOOM, d ? ui_pref(PREF_UI_ZOOM) + d : defs[PREF_UI_ZOOM].dflt);   /* (kept in range by ui_pref_set) */
}

/* the language the setting means: the system's for auto (English in a self test, so its text does
 * not depend on the machine; YCODE_LANG overrides) */
static void apply_language(void) {
    int v = S.value[PREF_LANGUAGE], locale = YC_TR_EN_US;
    if (v > 0) locale = yc_tr_match(languages[v]);
    else if (getenv("YCODE_LANG")) locale = yc_tr_match(getenv("YCODE_LANG"));
    else if (!selftest_enabled()) {
        char tag[64];
        yb_os_language(tag, sizeof tag);
        locale = yc_tr_match(tag);
    }
    yc_tr_set_locale(locale < 0 ? YC_TR_EN_US : locale);
}

static void apply_values(void) {
    ui_code_font = (float)S.value[PREF_CODE_SIZE];
    ui_code_line = roundf(ui_code_font * 20 / 13);   /* Winc's: 12 -> 18 */
    ui_term_font = (float)S.value[PREF_TERM_SIZE];
    kit_editor_smooth_caret = S.value[PREF_CARET];
    apply_language();
}

static void send(int p) {
    char json[64];
    const ui_pref_def *d = &defs[p];
    int v = S.value[p];
    if (d->kind == PREF_FONT) {   /* {"family", "path", "face"}, escaped by yyjson */
        const ui_font_pref *f = &S.font[p];
        char *text = NULL;
        if (f->family[0]) {
            yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *o = yyjson_mut_obj(doc);
            yyjson_mut_doc_set_root(doc, o);
            yyjson_mut_obj_add_str(doc, o, "family", f->family);
            yyjson_mut_obj_add_str(doc, o, "path", f->path);
            yyjson_mut_obj_add_int(doc, o, "face", f->face);
            text = yyjson_mut_write(doc, 0, NULL);
            yyjson_mut_doc_free(doc);
        }
        send_setting(d->key, text);
        free(text);
        return;
    }
    if (d->kind == PREF_SWITCH) yb_snprintf(json, sizeof json, "%s", v ? "true" : "false");
    else if (d->kind == PREF_CHOICE) yb_snprintf(json, sizeof json, "\"%s\"", d->values[v]);
    else yb_snprintf(json, sizeof json, "%d", v);
    send_setting(d->key, v == d->dflt ? NULL : json);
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

void ui_pref_reset(int p) {
    if (p < 0 || p >= PREF_COUNT) return;
    if (defs[p].kind == PREF_FONT) ui_pref_set_font(p, NULL, NULL, 0);
    else ui_pref_set(p, defs[p].dflt);
}

const ui_font_pref *ui_pref_font(int p) {
    init();
    return &S.font[p >= 0 && p < PREF_COUNT ? p : 0];
}

void ui_pref_set_font(int p, const char *family, const char *path, int face) {
    init();
    if (p < 0 || p >= PREF_COUNT || defs[p].kind != PREF_FONT) return;
    ui_font_pref *f = &S.font[p];
    if (!family) family = "";
    if (!path) path = "";
    if (!strcmp(f->family, family) && !strcmp(f->path, path) && f->face == face) return;
    yb_snprintf(f->family, sizeof f->family, "%s", family);
    yb_snprintf(f->path, sizeof f->path, "%s", family[0] ? path : "");
    f->face = family[0] ? face : 0;
    S.value[p] = family[0] != 0;
    S.font_ver[p]++;
    send(p);
}

/* a font's value from the core: {"family", "path", "face"}; anything else is none */
static void read_font(int p, yyjson_val *v) {
    ui_font_pref f = { "", "", 0 };
    const char *family = yyjson_get_str(yyjson_obj_get(v, "family")), *path = yyjson_get_str(yyjson_obj_get(v, "path"));
    yyjson_val *face = yyjson_obj_get(v, "face");
    if (yyjson_is_obj(v) && family && strlen(family) < sizeof f.family) {
        yb_snprintf(f.family, sizeof f.family, "%s", family);
        if (path && strlen(path) < sizeof f.path) yb_snprintf(f.path, sizeof f.path, "%s", path);
        if (yyjson_is_int(face) && yyjson_get_sint(face) >= 0 && yyjson_get_sint(face) < 256) f.face = (int)yyjson_get_sint(face);
    }
    if (strcmp(f.family, S.font[p].family) || strcmp(f.path, S.font[p].path) || f.face != S.font[p].face) {
        S.font[p] = f;
        S.font_ver[p]++;
    }
    S.value[p] = f.family[0] != 0;
}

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

bool ui_settings_loaded(void) { return S.loaded; }

/* S6: the theme chosen for each look ("ui.themeLight", "ui.themeDark": a theme's id, "" the built-in one) */
static char theme_id[2][64];
const char *ui_pref_theme(bool dark) { return theme_id[dark]; }
void ui_pref_set_theme(bool dark, const char *id) {
    yb_snprintf(theme_id[dark], sizeof theme_id[dark], "%s", id ? id : "");
    char json[96];
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *v = yyjson_mut_strcpy(d, theme_id[dark]);
    yyjson_mut_doc_set_root(d, v);
    char *w = yyjson_mut_write(d, 0, NULL);
    yb_snprintf(json, sizeof json, "%s", w ? w : "\"\"");
    free(w);
    yyjson_mut_doc_free(d);
    ui_pref_set_json(dark ? "ui.themeDark" : "ui.themeLight", theme_id[dark][0] ? json : NULL);
}

/* a setting that is not in the table (F4's "keys.bindings": an object), its JSON as it is; "{}" or NULL back to none */
void ui_pref_set_json(const char *key, const char *json) {
    init();
    send_setting(key, json && strcmp(json, "{}") ? json : NULL);
}

static const char *const text_keys[PREF_TEXTS] = { "worktree.location", "worktree.branchPrefix", "terminal.shell", "translation.agent",
                                                    "translation.model", "translation.effort", "translation.language",
                                                    "translation.sendLanguage", "agents.stillAsk", "translation.selectionAllowed", "remote.name",
                                                    "errands.agent", "errands.model", "errands.effort" };
static char text_val[PREF_TEXTS][1024];

const char *ui_pref_text(int which) { return which >= 0 && which < PREF_TEXTS ? text_val[which] : ""; }

void ui_pref_set_text(int which, const char *value) {
    if (which < 0 || which >= PREF_TEXTS) return;
    yb_snprintf(text_val[which], sizeof text_val[which], "%s", value ? value : "");
    if (!text_val[which][0]) { ui_pref_set_json(text_keys[which], NULL); return; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(d, yyjson_mut_strcpy(d, text_val[which]));
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    ui_pref_set_json(text_keys[which], j);
    free(j);
}

/* ui.seenVersion (views/whatsnew.c): the version run last, this computer's ("ui." keys are the client's) */
static char seen_version[72];
const char *ui_pref_seen_version(void) { return seen_version; }

void ui_pref_set_seen_version(const char *v) {
    yb_snprintf(seen_version, sizeof seen_version, "%s", v ? v : "");
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(d, yyjson_mut_strcpy(d, seen_version));
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    ui_pref_set_json("ui.seenVersion", seen_version[0] ? j : NULL);
    free(j);
}

static char *desk_modes;
const char *ui_pref_desk_modes(void) { return desk_modes ? desk_modes : ""; }

void ui_pref_set_desk_modes(const char *json) {
    free(desk_modes);
    desk_modes = json && strcmp(json, "[]") ? yb_strdup(json) : NULL;
    ui_pref_set_json("ui.desktopResolutions", desk_modes);
}

static char *remote_ports;
const char *ui_pref_remote_ports(void) { return remote_ports ? remote_ports : ""; }

void ui_pref_set_remote_ports(const char *json) {
    free(remote_ports);
    remote_ports = json && strcmp(json, "[]") ? yb_strdup(json) : NULL;
    ui_pref_set_json("ui.remotePorts", remote_ports);
}

void ui_settings_received(const char *json, int seq, bool from_home) {
    init();
    /* batch 9: with a remote environment current, this computer's core says this computer's settings, that one's the
     * environment's; each leaves the others as they are (only = the scope taken, -1 all) */
    int only = !yc_link_remote_on() ? -1 : from_home ? PREF_SCOPE_CLIENT : PREF_SCOPE_ENV;
    /* an answer to a change of ours with a later one still on its way: what we have is newer */
    if (seq && seq < (only == PREF_SCOPE_ENV ? S.sent_env : S.sent)) return;
    yyjson_doc *doc = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(doc);
    for (int i = 0; i < PREF_COUNT; i++) {
        if (only >= 0 && ui_pref_scope(i) != only) continue;
        yyjson_val *v = yyjson_is_obj(root) ? yyjson_obj_get(root, defs[i].key) : NULL;
        if (defs[i].kind == PREF_FONT) read_font(i, v);
        else S.value[i] = read_value(&defs[i], v);
    }
    for (int dk = 0; dk < 2 && only != PREF_SCOPE_ENV; dk++) {   /* S6: the themes chosen */
        const char *id = yyjson_is_obj(root) ? yyjson_get_str(yyjson_obj_get(root, dk ? "ui.themeDark" : "ui.themeLight")) : NULL;
        yb_snprintf(theme_id[dk], sizeof theme_id[dk], "%s", id ? id : "");
    }
    for (int k = 0; k < PREF_TEXTS && only != PREF_SCOPE_CLIENT; k++) {   /* worktree step 3's texts, the terminal's shell */
        const char *v = yyjson_is_obj(root) ? yyjson_get_str(yyjson_obj_get(root, text_keys[k])) : NULL;
        yb_snprintf(text_val[k], sizeof text_val[k], "%s", v ? v : "");
    }
    if (only != PREF_SCOPE_ENV) {
        const char *sv = yyjson_is_obj(root) ? yyjson_get_str(yyjson_obj_get(root, "ui.seenVersion")) : NULL;
        yb_snprintf(seen_version, sizeof seen_version, "%s", sv ? sv : "");
        yyjson_val *dm = yyjson_is_obj(root) ? yyjson_obj_get(root, "ui.desktopResolutions") : NULL;
        free(desk_modes);
        desk_modes = dm ? yyjson_val_write(dm, 0, NULL) : NULL;
        yyjson_val *rp = yyjson_is_obj(root) ? yyjson_obj_get(root, "ui.remotePorts") : NULL;
        free(remote_ports);
        remote_ports = rp ? yyjson_val_write(rp, 0, NULL) : NULL;
        yyjson_val *kb = yyjson_is_obj(root) ? yyjson_obj_get(root, "keys.bindings") : NULL;   /* F4: the person's shortcuts */
        size_t kn = 0;
        char *kj = kb ? yyjson_val_write(kb, 0, &kn) : NULL;
        ui_keys_load(kj, kn);
        free(kj);
    }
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
    /* the fonts: on a change, and while the installed families are still being listed to find one */
    static const int font_prefs[2] = { PREF_CODE_FONT, PREF_TERM_FONT };
    for (int k = 0; k < 2; k++) {
        int p = font_prefs[k];
        if (S.font_applied[p] == S.font_ver[p] + 1 && ui_fonts_status(k) != UI_FONT_PENDING) continue;   /* +1: applied once */
        S.font_applied[p] = S.font_ver[p] + 1;
        const ui_font_pref *f = &S.font[p];
        char found[1024];
        int face = 0;
        int st = ui_fonts_use(ui, k == 0 ? UI_FONT_CODE : UI_FONT_TERM, f->family, f->path, f->face, found, sizeof found, &face);
        if (st == UI_FONT_PENDING) cui_request_wakeup(ui, 0.1f);
        if (st == UI_FONT_OK && found[0]) ui_pref_set_font(p, f->family, found, face);   /* moved: where it is now, kept */
    }
    /* the interface's size: from the next frame on (cui_set_zoom), the window's minimum with it */
    int zoom = S.value[PREF_UI_ZOOM];
    if (S.applied[PREF_UI_ZOOM] != zoom) {
        S.applied[PREF_UI_ZOOM] = zoom;
        cui_app_set_zoom(NULL, (float)ui_zoom_percent(zoom) / 100.0f);
    }
    int anim = S.value[PREF_ANIMATIONS];
    if (S.applied[PREF_ANIMATIONS] != anim) {
        S.applied[PREF_ANIMATIONS] = anim;
        kit_motion_enable(anim != 0);
        cui_set_reduced_motion(ui, anim == 0);
    }
}
