/* The shortcut table (ui_internal.h UI_K_*): one place for every shortcut ycode shows and handles, so a menu, the command
 * palette, a tooltip and the key itself agree. Each command has its default (a modifier set and a CUI key) and, when the
 * person chose another in the settings (F4, Shortcuts page: record, reset), its own: the setting "keys.bindings", a JSON
 * object {"newThread": "cmd+shift+n", ...} ("" for none). ui_key (a view's shortcut) and ui_key_match (the editor's keys)
 * look up the binding in force. On macOS a binding reads ⌃⌥⇧⌘ then the key (Apple's order), elsewhere Ctrl+Alt+Shift+
 * then the key (cmd is Ctrl there). */
#include "ui/ui_internal.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

enum { K_CMD = CUI_MOD_PRIMARY, K_SHIFT = CUI_MOD_SHIFT, K_ALT = CUI_MOD_ALT, K_CTRL = CUI_MOD_CTRL };
enum { SCOPE_VIEW = 0, SCOPE_EDITOR };   /* where a binding acts: two in one scope with one combination conflict */

static const struct { int mods; cui_key key; const char *id; int scope; } defaults[UI_K_COUNT] = {
    [UI_K_NEW_THREAD] = { K_CMD, CUI_KEY_N, "newThread", SCOPE_VIEW },
    [UI_K_GO_TO_FILE] = { K_CMD, CUI_KEY_P, "goToFile", SCOPE_VIEW },
    [UI_K_COMMANDS] = { K_CMD | K_SHIFT, CUI_KEY_P, "commands", SCOPE_VIEW },
    [UI_K_FIND_IN_FILES] = { K_CMD | K_SHIFT, CUI_KEY_F, "findInFiles", SCOPE_VIEW },
    [UI_K_TERMINAL] = { K_CMD, CUI_KEY_J, "terminal", SCOPE_VIEW },
    [UI_K_SPLIT] = { K_CMD, CUI_KEY_BACKSLASH, "split", SCOPE_VIEW },
    [UI_K_CLOSE_TAB] = { K_CMD, CUI_KEY_W, "closeTab", SCOPE_VIEW },
    [UI_K_THREADS] = { K_CMD, CUI_KEY_0, "threads", SCOPE_VIEW },
    [UI_K_VIEW_FILES] = { K_CMD, CUI_KEY_1, "viewFiles", SCOPE_VIEW },
    [UI_K_VIEW_SEARCH] = { K_CMD, CUI_KEY_2, "viewSearch", SCOPE_VIEW },
    [UI_K_VIEW_GIT] = { K_CMD, CUI_KEY_3, "viewGit", SCOPE_VIEW },
    [UI_K_CHANGES] = { K_CMD, CUI_KEY_D, "changes", SCOPE_VIEW },
    [UI_K_DESK] = { K_CMD | K_SHIFT, CUI_KEY_D, "remoteDesktop", SCOPE_VIEW },
    [UI_K_FILES_BESIDE] = { K_CMD, CUI_KEY_E, "filesBeside", SCOPE_VIEW },
    [UI_K_COMMIT] = { K_CMD, CUI_KEY_ENTER, "commit", SCOPE_VIEW },
    [UI_K_SAVE] = { K_CMD, CUI_KEY_S, "save", SCOPE_EDITOR },
    [UI_K_FIND] = { K_CMD, CUI_KEY_F, "find", SCOPE_EDITOR },
    [UI_K_REPLACE] = { K_CMD | K_ALT, CUI_KEY_F, "replace", SCOPE_EDITOR },
    [UI_K_COMMENT] = { K_CMD, CUI_KEY_SLASH, "comment", SCOPE_EDITOR },
    [UI_K_FOLD] = { K_CMD | K_ALT, CUI_KEY_LEFT_BRACKET, "fold", SCOPE_EDITOR },
    [UI_K_UNFOLD] = { K_CMD | K_ALT, CUI_KEY_RIGHT_BRACKET, "unfold", SCOPE_EDITOR },
    [UI_K_DEFINITION] = { 0, CUI_KEY_F12, "definition", SCOPE_EDITOR },
    [UI_K_USAGES] = { K_SHIFT, CUI_KEY_F12, "usages", SCOPE_EDITOR },
    [UI_K_SELECT_NEXT] = { K_CMD, CUI_KEY_D, "selectNext", SCOPE_EDITOR },
    [UI_K_BOOKMARK] = { 0, CUI_KEY_F3, "bookmark", SCOPE_EDITOR },
    [UI_K_BOOKMARKS] = { K_CMD, CUI_KEY_F3, "bookmarks", SCOPE_EDITOR },
    [UI_K_FORMAT] = { K_SHIFT | K_ALT, CUI_KEY_F, "format", SCOPE_EDITOR },
    [UI_K_CUT] = { K_CMD, CUI_KEY_X, "cut", SCOPE_EDITOR },
    [UI_K_COPY] = { K_CMD, CUI_KEY_C, "copy", SCOPE_EDITOR },
    [UI_K_PASTE] = { K_CMD, CUI_KEY_V, "paste", SCOPE_EDITOR },
    [UI_K_COPY_REFERENCE] = { K_CMD | K_SHIFT | K_ALT, CUI_KEY_C, "copyReference", SCOPE_EDITOR },
    [UI_K_UNDO] = { K_CMD, CUI_KEY_Z, "undo", SCOPE_EDITOR },
    [UI_K_REDO] = { K_CMD | K_SHIFT, CUI_KEY_Z, "redo", SCOPE_EDITOR },
    [UI_K_SELECT_ALL] = { K_CMD, CUI_KEY_A, "selectAll", SCOPE_EDITOR },
    [UI_K_SETTINGS] = { K_CMD, CUI_KEY_COMMA, "settings", SCOPE_VIEW },
    [UI_K_NEXT_PROBLEM] = { 0, CUI_KEY_F8, "nextProblem", SCOPE_EDITOR },
    [UI_K_RENAME] = { 0, CUI_KEY_F2, "renameInBlock", SCOPE_EDITOR },
    [UI_K_SUGGEST] = { K_CTRL, CUI_KEY_SPACE, "suggest", SCOPE_EDITOR },
    [UI_K_BLOCK_COMMENT] = { K_SHIFT | K_ALT, CUI_KEY_A, "blockComment", SCOPE_EDITOR },   /* (VS Code's) */   /* (VS Code's, on macOS too) */
    [UI_K_PREV_PROBLEM] = { K_SHIFT, CUI_KEY_F8, "previousProblem", SCOPE_EDITOR },
#ifdef __APPLE__   /* batch 14, the project Dock: ⌘⌥ (⌘ and a digit are the views'); elsewhere Alt (Ctrl+Alt is AltGr on some keyboards) */
#define K_DOCK (K_CMD | K_ALT)
#else
#define K_DOCK K_ALT
#endif
    [UI_K_DOCK] = { K_DOCK, CUI_KEY_0, "dock", SCOPE_VIEW },
    [UI_K_NEXT_WAITING] = { K_DOCK, CUI_KEY_DOWN, "nextWaiting", SCOPE_VIEW },
    [UI_K_LAST_PROJECT] = { K_DOCK, CUI_KEY_UP, "lastProject", SCOPE_VIEW },   /* (in the editor that is a caret above) */
    [UI_K_PROJECT_1] = { K_DOCK, CUI_KEY_1, "project1", SCOPE_VIEW }, [UI_K_PROJECT_2] = { K_DOCK, CUI_KEY_2, "project2", SCOPE_VIEW },
    [UI_K_PROJECT_3] = { K_DOCK, CUI_KEY_3, "project3", SCOPE_VIEW }, [UI_K_PROJECT_4] = { K_DOCK, CUI_KEY_4, "project4", SCOPE_VIEW },
    [UI_K_PROJECT_5] = { K_DOCK, CUI_KEY_5, "project5", SCOPE_VIEW }, [UI_K_PROJECT_6] = { K_DOCK, CUI_KEY_6, "project6", SCOPE_VIEW },
    [UI_K_PROJECT_7] = { K_DOCK, CUI_KEY_7, "project7", SCOPE_VIEW }, [UI_K_PROJECT_8] = { K_DOCK, CUI_KEY_8, "project8", SCOPE_VIEW },
    [UI_K_PROJECT_9] = { K_DOCK, CUI_KEY_9, "project9", SCOPE_VIEW },
    /* the interface's size, as browsers have it; ⌘0 is the threads', so ⇧⌘0 */
    [UI_K_ZOOM_IN] = { K_CMD, CUI_KEY_EQUAL, "zoomIn", SCOPE_VIEW },
    [UI_K_ZOOM_OUT] = { K_CMD, CUI_KEY_MINUS, "zoomOut", SCOPE_VIEW },
    [UI_K_ZOOM_RESET] = { K_CMD | K_SHIFT, CUI_KEY_0, "zoomReset", SCOPE_VIEW },
    [UI_K_TRANSLATE_SEL] = { K_CMD | K_SHIFT, CUI_KEY_Y, "translateSelection", SCOPE_VIEW },
    /* the editable Markdown preview (editor/mdwrite.c); inline code: Cmd+E opens files beside, so with Shift */
    [UI_K_MD_BOLD] = { K_CMD, CUI_KEY_B, "markdownBold", SCOPE_EDITOR },
    [UI_K_MD_ITALIC] = { K_CMD, CUI_KEY_I, "markdownItalic", SCOPE_EDITOR },
    [UI_K_MD_CODE] = { K_CMD | K_SHIFT, CUI_KEY_E, "markdownCode", SCOPE_EDITOR },
    [UI_K_MD_STRIKE] = { K_CMD | K_SHIFT, CUI_KEY_X, "markdownStrikethrough", SCOPE_EDITOR },
    [UI_K_MD_LINK] = { K_CMD, CUI_KEY_K, "markdownLink", SCOPE_EDITOR },
#ifdef __APPLE__   /* Xcode's and VS Code's */
    [UI_K_BACK] = { K_CTRL, CUI_KEY_MINUS, "back", SCOPE_VIEW },
    [UI_K_FORWARD] = { K_CTRL | K_SHIFT, CUI_KEY_MINUS, "forward", SCOPE_VIEW },
#else
    [UI_K_BACK] = { K_ALT, CUI_KEY_LEFT, "back", SCOPE_VIEW },
    [UI_K_FORWARD] = { K_ALT, CUI_KEY_RIGHT, "forward", SCOPE_VIEW },
#endif
};

static cui_key_combo own[UI_K_COUNT];   /* the person's, where has_own */
static bool has_own[UI_K_COUNT];
static char shown[UI_K_COUNT][40];      /* ui_keys' text, made once a binding (emptied when one changes) */
static bool recording;                  /* the settings' recorder has the keyboard: no shortcut acts meanwhile */

cui_key_combo ui_key_combo(int k) {
    if (k <= UI_K_NONE || k >= UI_K_COUNT) return (cui_key_combo){ 0, CUI_KEY_NONE };
    return has_own[k] ? own[k] : (cui_key_combo){ defaults[k].mods, defaults[k].key };
}

bool ui_key_is_own(int k) { return k > UI_K_NONE && k < UI_K_COUNT && has_own[k]; }
void ui_keys_recording(bool on) { recording = on; }

bool ui_key(cui_ctx *ui, int k) {
    cui_key_combo c = ui_key_combo(k);
    return !recording && c.key != CUI_KEY_NONE && cui_shortcut(ui, c.mods, c.key);
}

int ui_key_match(int mods, cui_key key, const int *among, int n) {
    mods &= CUI_MOD_SHIFT | CUI_MOD_CTRL | CUI_MOD_ALT | CUI_MOD_SUPER;
    for (int i = 0; i < n && !recording; i++) {
        cui_key_combo c = ui_key_combo(among[i]);
        if (c.key != CUI_KEY_NONE && c.key == key && c.mods == mods) return among[i];
    }
    return UI_K_NONE;
}

/* another command of its scope bound to the same combination: the first such, UI_K_NONE none */
int ui_key_conflict(int k) {
    cui_key_combo c = ui_key_combo(k);
    if (c.key == CUI_KEY_NONE) return UI_K_NONE;
    for (int o = UI_K_NONE + 1; o < UI_K_COUNT; o++) {
        if (o == k || defaults[o].scope != defaults[k].scope) continue;
        cui_key_combo d = ui_key_combo(o);
        if (d.key == c.key && d.mods == c.mods) return o;
    }
    return UI_K_NONE;
}

/* ---- a combination as text: "cmd+shift+n" (the setting), and as shown ---- */
static const char *key_word(cui_key key) {   /* the setting's name of a key: lower case, no spaces */
    static char one[2];
    if (key >= CUI_KEY_A && key <= CUI_KEY_Z) { one[0] = (char)('a' + (key - CUI_KEY_A)); one[1] = 0; return one; }
    if (key >= CUI_KEY_0 && key <= CUI_KEY_9) { one[0] = (char)('0' + (key - CUI_KEY_0)); one[1] = 0; return one; }
    static char fk[4];
    if (key >= CUI_KEY_F1 && key <= CUI_KEY_F12) { yb_snprintf(fk, sizeof fk, "f%d", 1 + (int)(key - CUI_KEY_F1)); return fk; }
    switch (key) {
    case CUI_KEY_TAB: return "tab"; case CUI_KEY_ENTER: return "enter"; case CUI_KEY_ESCAPE: return "escape";
    case CUI_KEY_BACKSPACE: return "backspace"; case CUI_KEY_DELETE: return "delete"; case CUI_KEY_SPACE: return "space";
    case CUI_KEY_LEFT: return "left"; case CUI_KEY_RIGHT: return "right"; case CUI_KEY_UP: return "up"; case CUI_KEY_DOWN: return "down";
    case CUI_KEY_HOME: return "home"; case CUI_KEY_END: return "end"; case CUI_KEY_PAGE_UP: return "pageup"; case CUI_KEY_PAGE_DOWN: return "pagedown";
    case CUI_KEY_MINUS: return "-"; case CUI_KEY_EQUAL: return "="; case CUI_KEY_COMMA: return ","; case CUI_KEY_PERIOD: return ".";
    case CUI_KEY_SLASH: return "/"; case CUI_KEY_LEFT_BRACKET: return "["; case CUI_KEY_RIGHT_BRACKET: return "]"; case CUI_KEY_BACKSLASH: return "\\";
    default: return NULL;
    }
}

static const char *key_shown(cui_key key) {   /* as a keycap shows it */
    switch (key) {
#ifdef __APPLE__
    case CUI_KEY_ENTER: return "\xe2\x86\xa9";
    case CUI_KEY_BACKSPACE: return "\xe2\x8c\xab";
    case CUI_KEY_ESCAPE: return "\xe2\x8e\x8b";
    case CUI_KEY_TAB: return "\xe2\x87\xa5";
#else
    case CUI_KEY_ENTER: return "Enter";
    case CUI_KEY_BACKSPACE: return "Backspace";
    case CUI_KEY_ESCAPE: return "Esc";
    case CUI_KEY_TAB: return "Tab";
#endif
    case CUI_KEY_LEFT: return "\xe2\x86\x90"; case CUI_KEY_RIGHT: return "\xe2\x86\x92";
    case CUI_KEY_UP: return "\xe2\x86\x91"; case CUI_KEY_DOWN: return "\xe2\x86\x93";
    case CUI_KEY_SPACE: return "Space"; case CUI_KEY_DELETE: return "Del"; case CUI_KEY_HOME: return "Home"; case CUI_KEY_END: return "End";
    case CUI_KEY_PAGE_UP: return "PgUp"; case CUI_KEY_PAGE_DOWN: return "PgDn";
    default: break;
    }
    static char up[8];
    const char *w = key_word(key);
    if (!w) return "?";
    yb_snprintf(up, sizeof up, "%s", w);
    for (char *p = up; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    return up;
}

/* "cmd+alt+f" from a combination; "" none. cmd is the primary modifier (⌘ on macOS, Ctrl elsewhere); ctrl is Control
 * itself only where it is not the primary one */
void ui_key_text(cui_key_combo c, char *out, size_t cap) {
    const char *w = c.key != CUI_KEY_NONE ? key_word(c.key) : NULL;
    if (!w) { if (cap) out[0] = 0; return; }
    yb_snprintf(out, cap, "%s%s%s%s%s", c.mods & CUI_MOD_PRIMARY ? "cmd+" : "", (c.mods & CUI_MOD_CTRL) && CUI_MOD_CTRL != CUI_MOD_PRIMARY ? "ctrl+" : "",
             c.mods & CUI_MOD_ALT ? "alt+" : "", c.mods & CUI_MOD_SHIFT ? "shift+" : "", w);
}

/* back: false when it is not one (an unknown word, no key, two keys) */
bool ui_key_parse(const char *s, cui_key_combo *out) {
    *out = (cui_key_combo){ 0, CUI_KEY_NONE };
    if (!s || strlen(s) > 40) return false;
    char buf[48];
    yb_snprintf(buf, sizeof buf, "%s", s);
    char *part = buf;
    for (;;) {
        char *plus = strchr(part, '+');
        if (plus && plus == part) plus = NULL;   /* "+" itself is not a key we have; a leading one ends here */
        if (plus) *plus = 0;
        if (!strcmp(part, "cmd")) out->mods |= CUI_MOD_PRIMARY;
        else if (!strcmp(part, "ctrl")) out->mods |= CUI_MOD_CTRL;
        else if (!strcmp(part, "alt")) out->mods |= CUI_MOD_ALT;
        else if (!strcmp(part, "shift")) out->mods |= CUI_MOD_SHIFT;
        else {
            if (out->key != CUI_KEY_NONE || plus) return false;
            for (int k = CUI_KEY_NONE + 1; k < CUI_KEY_COUNT; k++) {
                const char *w = key_word((cui_key)k);
                if (w && !strcmp(w, part)) { out->key = (cui_key)k; break; }
            }
            if (out->key == CUI_KEY_NONE) return false;
        }
        if (!plus) break;
        part = plus + 1;
    }
    return out->key != CUI_KEY_NONE;
}

/* EV_SETTINGS' "keys.bindings" (ui/settings.c): the person's bindings, those not there back to their defaults */
void ui_keys_load(const char *json, size_t n) {
    yyjson_doc *d = json ? yyjson_read(json, n, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    for (int k = UI_K_NONE + 1; k < UI_K_COUNT; k++) {
        has_own[k] = false;
        const char *v = defaults[k].id ? yyjson_get_str(yyjson_obj_get(root, defaults[k].id)) : NULL;
        if (!v) continue;
        cui_key_combo c;
        if (!*v) { own[k] = (cui_key_combo){ 0, CUI_KEY_NONE }; has_own[k] = true; }   /* "": none */
        else if (ui_key_parse(v, &c)) { own[k] = c; has_own[k] = true; }
    }
    memset(shown, 0, sizeof shown);
    yyjson_doc_free(d);
}

/* a binding chosen (CUI_KEY_NONE: none), or (reset) back to its default: the whole object sent as the setting */
void ui_key_set(int k, cui_key_combo c, bool reset) {
    if (k <= UI_K_NONE || k >= UI_K_COUNT) return;
    has_own[k] = !reset && !(c.key == defaults[k].key && c.mods == defaults[k].mods);
    own[k] = c;
    memset(shown, 0, sizeof shown);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    for (int i = UI_K_NONE + 1; i < UI_K_COUNT; i++) {
        if (!has_own[i] || !defaults[i].id) continue;
        char t[48];
        ui_key_text(own[i], t, sizeof t);
        yyjson_mut_obj_add_strcpy(d, o, defaults[i].id, t);
    }
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    ui_pref_set_json("keys.bindings", json);
    free(json);
}

/* what each does (the Shortcuts page of the settings) */
static const int names[UI_K_COUNT] = {
    [UI_K_NEW_THREAD] = TR_cmd_new_thread, [UI_K_GO_TO_FILE] = TR_cmd_go_to_file, [UI_K_COMMANDS] = TR_cmd_commands,
    [UI_K_FIND_IN_FILES] = TR_cmd_find_in_files, [UI_K_TERMINAL] = TR_cmd_terminal, [UI_K_DESK] = TR_cmd_desk, [UI_K_SPLIT] = TR_cmd_split,
    [UI_K_CLOSE_TAB] = TR_cmd_close_tab, [UI_K_THREADS] = TR_cmd_threads, [UI_K_VIEW_FILES] = TR_cmd_view_files,
    [UI_K_VIEW_SEARCH] = TR_cmd_view_search, [UI_K_VIEW_GIT] = TR_cmd_view_git, [UI_K_CHANGES] = TR_cmd_changes,
    [UI_K_FILES_BESIDE] = TR_cmd_files_beside, [UI_K_COMMIT] = TR_cmd_commit, [UI_K_SAVE] = TR_cmd_save, [UI_K_FIND] = TR_cmd_find,
    [UI_K_REPLACE] = TR_cmd_replace, [UI_K_COMMENT] = TR_cmd_comment, [UI_K_FOLD] = TR_cmd_fold, [UI_K_UNFOLD] = TR_cmd_unfold,
    [UI_K_DEFINITION] = TR_cmd_definition, [UI_K_USAGES] = TR_cmd_usages, [UI_K_SELECT_NEXT] = TR_cmd_select_next,
    [UI_K_BOOKMARK] = TR_cmd_bookmark, [UI_K_BOOKMARKS] = TR_cmd_bookmarks, [UI_K_FORMAT] = TR_cmd_format, [UI_K_CUT] = TR_cmd_cut,
    [UI_K_COPY] = TR_cmd_copy, [UI_K_PASTE] = TR_cmd_paste, [UI_K_COPY_REFERENCE] = TR_cmd_copy_reference, [UI_K_UNDO] = TR_cmd_undo,
    [UI_K_REDO] = TR_cmd_redo, [UI_K_SELECT_ALL] = TR_cmd_select_all, [UI_K_SETTINGS] = TR_cmd_settings,
    [UI_K_BACK] = TR_cmd_back, [UI_K_FORWARD] = TR_cmd_forward, [UI_K_NEXT_PROBLEM] = TR_cmd_next_problem, [UI_K_RENAME] = TR_cmd_rename, [UI_K_SUGGEST] = TR_cmd_suggest, [UI_K_BLOCK_COMMENT] = TR_cmd_block_comment,
    [UI_K_PREV_PROBLEM] = TR_cmd_prev_problem,
    [UI_K_DOCK] = TR_cmd_dock, [UI_K_NEXT_WAITING] = TR_cmd_next_waiting, [UI_K_LAST_PROJECT] = TR_cmd_last_project, [UI_K_PROJECT_1] = TR_cmd_project_1, [UI_K_PROJECT_2] = TR_cmd_project_2,
    [UI_K_PROJECT_3] = TR_cmd_project_3, [UI_K_PROJECT_4] = TR_cmd_project_4, [UI_K_PROJECT_5] = TR_cmd_project_5, [UI_K_PROJECT_6] = TR_cmd_project_6,
    [UI_K_PROJECT_7] = TR_cmd_project_7, [UI_K_PROJECT_8] = TR_cmd_project_8, [UI_K_PROJECT_9] = TR_cmd_project_9,
    [UI_K_ZOOM_IN] = TR_cmd_zoom_in, [UI_K_ZOOM_OUT] = TR_cmd_zoom_out, [UI_K_ZOOM_RESET] = TR_cmd_zoom_reset,
    [UI_K_TRANSLATE_SEL] = TR_cmd_translate_selection,
    [UI_K_MD_BOLD] = TR_cmd_md_bold, [UI_K_MD_ITALIC] = TR_cmd_md_italic, [UI_K_MD_CODE] = TR_cmd_md_code, [UI_K_MD_STRIKE] = TR_cmd_md_strike, [UI_K_MD_LINK] = TR_cmd_md_link,
};

const char *ui_key_name(int k) { return k > UI_K_NONE && k < UI_K_COUNT && defaults[k].key ? yc_tr(names[k]) : NULL; }

const char *ui_keys(int k) {
    if (k <= UI_K_NONE || k >= UI_K_COUNT) return NULL;
    cui_key_combo c = ui_key_combo(k);
    if (c.key == CUI_KEY_NONE) return NULL;
    if (shown[k][0]) return shown[k];
    int m = c.mods;
#ifdef __APPLE__
    yb_snprintf(shown[k], sizeof shown[k], "%s%s%s%s%s", m & CUI_MOD_CTRL ? "\xe2\x8c\x83" : "", m & CUI_MOD_ALT ? "\xe2\x8c\xa5" : "",
             m & CUI_MOD_SHIFT ? "\xe2\x87\xa7" : "", m & CUI_MOD_SUPER ? "\xe2\x8c\x98" : "", key_shown(c.key));
#else
    yb_snprintf(shown[k], sizeof shown[k], "%s%s%s%s", m & CUI_MOD_CTRL ? "Ctrl+" : "", m & CUI_MOD_ALT ? "Alt+" : "", m & CUI_MOD_SHIFT ? "Shift+" : "", key_shown(c.key));
#endif
    return shown[k];
}
/* "label  keys" for a tooltip, in one of a few rotating buffers (several tooltips a frame) */
const char *ui_tip(const char *label, int k) {
    static char bufs[8][160];
    static int next;
    char *b = bufs[next++ & 7];
    const char *keys = ui_keys(k);
    if (keys) yb_snprintf(b, sizeof bufs[0], "%s  %s", label, keys);
    else yb_snprintf(b, sizeof bufs[0], "%s", label);
    return b;
}

/* the settings' recorder (F4): the combination pressed this frame, one with a key; Escape is not one (it cancels),
 * Backspace alone clears (*out none). Only while recording, so its 16 x 60 looks are not every frame's */
bool ui_key_capture(cui_ctx *ui, cui_key_combo *out, bool *cancel) {
    *cancel = false;
    if (cui_shortcut(ui, 0, CUI_KEY_ESCAPE)) { *cancel = true; return false; }
    if (cui_shortcut(ui, 0, CUI_KEY_BACKSPACE)) { *out = (cui_key_combo){ 0, CUI_KEY_NONE }; return true; }
    for (int key = CUI_KEY_NONE + 1; key < CUI_KEY_COUNT; key++) {
        if (!cui_key_pressed(ui, (cui_key)key)) continue;
        for (int m = 0; m < 16; m++)
            if (cui_shortcut(ui, m, (cui_key)key)) { *out = (cui_key_combo){ m, (cui_key)key }; return true; }
    }
    return false;
}
