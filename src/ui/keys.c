/* The shortcut table (ui_internal.h UI_K_*): one place for every shortcut ycode shows, so a menu, the
 * command palette and a tooltip say the same keys. Each is a modifier set and a key; on macOS it reads
 * ⌃⌥⇧⌘ then the key (Apple's order), elsewhere Ctrl+Alt+Shift+ then the key (⌘ is Ctrl there).
 * The keys themselves are handled where they act (editor.c, actions.c); this only names them. */
#include "ui/ui_internal.h"
#include <stdio.h>
#include <string.h>

enum { K_CMD = 1, K_SHIFT = 2, K_ALT = 4, K_CTRL = 8 };

static const struct { int mods; const char *key; } table[UI_K_COUNT] = {
    [UI_K_NEW_THREAD] = { K_CMD, "N" },
    [UI_K_GO_TO_FILE] = { K_CMD, "P" },
    [UI_K_COMMANDS] = { K_CMD | K_SHIFT, "P" },
    [UI_K_FIND_IN_FILES] = { K_CMD | K_SHIFT, "F" },
    [UI_K_TERMINAL] = { K_CMD, "J" },
    [UI_K_SPLIT] = { K_CMD, "\\" },
    [UI_K_CLOSE_TAB] = { K_CMD, "W" },
    [UI_K_THREADS] = { K_CMD, "0" },
    [UI_K_VIEW_FILES] = { K_CMD, "1" },
    [UI_K_VIEW_SEARCH] = { K_CMD, "2" },
    [UI_K_VIEW_GIT] = { K_CMD, "3" },
    [UI_K_CHANGES] = { K_CMD, "D" },
    [UI_K_FILES_BESIDE] = { K_CMD, "E" },
    [UI_K_COMMIT] = { K_CMD, "\xe2\x86\xa9" },
    [UI_K_SAVE] = { K_CMD, "S" },
    [UI_K_FIND] = { K_CMD, "F" },
    [UI_K_REPLACE] = { K_CMD | K_ALT, "F" },
    [UI_K_COMMENT] = { K_CMD, "/" },
    [UI_K_FOLD] = { K_CMD | K_ALT, "[" },
    [UI_K_UNFOLD] = { K_CMD | K_ALT, "]" },
    [UI_K_DEFINITION] = { 0, "F12" },
    [UI_K_USAGES] = { K_SHIFT, "F12" },
    [UI_K_SELECT_NEXT] = { K_CMD, "D" },
    [UI_K_BOOKMARK] = { 0, "F3" },
    [UI_K_BOOKMARKS] = { K_CMD, "F3" },
    [UI_K_FORMAT] = { K_SHIFT | K_ALT, "F" },
    [UI_K_CUT] = { K_CMD, "X" },
    [UI_K_COPY] = { K_CMD, "C" },
    [UI_K_PASTE] = { K_CMD, "V" },
    [UI_K_COPY_REFERENCE] = { K_CMD | K_SHIFT | K_ALT, "C" },
    [UI_K_UNDO] = { K_CMD, "Z" },
    [UI_K_REDO] = { K_CMD | K_SHIFT, "Z" },
    [UI_K_SELECT_ALL] = { K_CMD, "A" },
    [UI_K_SETTINGS] = { K_CMD, "," },
    [UI_K_NEXT_PROBLEM] = { 0, "F8" },
    [UI_K_PREV_PROBLEM] = { K_SHIFT, "F8" },
#ifdef __APPLE__   /* Xcode's and VS Code's */
    [UI_K_BACK] = { K_CTRL, "-" },
    [UI_K_FORWARD] = { K_CTRL | K_SHIFT, "-" },
#else
    [UI_K_BACK] = { K_ALT, "\xe2\x86\x90" },
    [UI_K_FORWARD] = { K_ALT, "\xe2\x86\x92" },
#endif
};

/* what each does (the Shortcuts page of the settings) */
static const int names[UI_K_COUNT] = {
    [UI_K_NEW_THREAD] = TR_cmd_new_thread, [UI_K_GO_TO_FILE] = TR_cmd_go_to_file, [UI_K_COMMANDS] = TR_cmd_commands,
    [UI_K_FIND_IN_FILES] = TR_cmd_find_in_files, [UI_K_TERMINAL] = TR_cmd_terminal, [UI_K_SPLIT] = TR_cmd_split,
    [UI_K_CLOSE_TAB] = TR_cmd_close_tab, [UI_K_THREADS] = TR_cmd_threads, [UI_K_VIEW_FILES] = TR_cmd_view_files,
    [UI_K_VIEW_SEARCH] = TR_cmd_view_search, [UI_K_VIEW_GIT] = TR_cmd_view_git, [UI_K_CHANGES] = TR_cmd_changes,
    [UI_K_FILES_BESIDE] = TR_cmd_files_beside, [UI_K_COMMIT] = TR_cmd_commit, [UI_K_SAVE] = TR_cmd_save, [UI_K_FIND] = TR_cmd_find,
    [UI_K_REPLACE] = TR_cmd_replace, [UI_K_COMMENT] = TR_cmd_comment, [UI_K_FOLD] = TR_cmd_fold, [UI_K_UNFOLD] = TR_cmd_unfold,
    [UI_K_DEFINITION] = TR_cmd_definition, [UI_K_USAGES] = TR_cmd_usages, [UI_K_SELECT_NEXT] = TR_cmd_select_next,
    [UI_K_BOOKMARK] = TR_cmd_bookmark, [UI_K_BOOKMARKS] = TR_cmd_bookmarks, [UI_K_FORMAT] = TR_cmd_format, [UI_K_CUT] = TR_cmd_cut,
    [UI_K_COPY] = TR_cmd_copy, [UI_K_PASTE] = TR_cmd_paste, [UI_K_COPY_REFERENCE] = TR_cmd_copy_reference, [UI_K_UNDO] = TR_cmd_undo,
    [UI_K_REDO] = TR_cmd_redo, [UI_K_SELECT_ALL] = TR_cmd_select_all, [UI_K_SETTINGS] = TR_cmd_settings,
    [UI_K_BACK] = TR_cmd_back, [UI_K_FORWARD] = TR_cmd_forward, [UI_K_NEXT_PROBLEM] = TR_cmd_next_problem,
    [UI_K_PREV_PROBLEM] = TR_cmd_prev_problem,
};

const char *ui_key_name(int k) { return k > UI_K_NONE && k < UI_K_COUNT && table[k].key ? yc_tr(names[k]) : NULL; }

static char shown[UI_K_COUNT][40];

const char *ui_keys(int k) {
    if (k < 0 || k >= UI_K_COUNT || !table[k].key) return NULL;
    if (shown[k][0]) return shown[k];
    int m = table[k].mods;
#ifdef __APPLE__
    snprintf(shown[k], sizeof shown[k], "%s%s%s%s%s", m & K_CTRL ? "\xe2\x8c\x83" : "", m & K_ALT ? "\xe2\x8c\xa5" : "", m & K_SHIFT ? "\xe2\x87\xa7" : "",
             m & K_CMD ? "\xe2\x8c\x98" : "", table[k].key);
#else
    const char *key = strcmp(table[k].key, "\xe2\x86\xa9") ? table[k].key : "Enter";
    snprintf(shown[k], sizeof shown[k], "%s%s%s%s", m & (K_CMD | K_CTRL) ? "Ctrl+" : "", m & K_ALT ? "Alt+" : "", m & K_SHIFT ? "Shift+" : "", key);
#endif
    return shown[k];
}

/* "label  keys" for a tooltip, in one of a few rotating buffers (several tooltips a frame) */
const char *ui_tip(const char *label, int k) {
    static char bufs[8][160];
    static int next;
    char *b = bufs[next++ & 7];
    const char *keys = ui_keys(k);
    if (keys) snprintf(b, sizeof bufs[0], "%s  %s", label, keys);
    else snprintf(b, sizeof bufs[0], "%s", label);
    return b;
}
