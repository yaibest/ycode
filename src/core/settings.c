/* The settings (the settings window, ui/views/settings.c): one JSON object of the keys changed
 * from their defaults, {"ui.language": "zh-CN", "editor.stickyScroll": false}. The core keeps them
 * for every client: read from the database at start (ui_state, key "settings"), changed by
 * CMD_SETTINGS_SET one key at a time, written back at once (a small SQLite write) and sent to the
 * clients as EV_SETTINGS. A value is any JSON the client sends, at most YC_SETTING_MAX bytes, and
 * there are at most YC_SETTINGS_KEYS keys (more are refused with a log line): the client knows what
 * the keys mean and checks the values it reads. The core reads only its own keys
 * (yc_setting_bool and friends) and never the client's. */
#include "core/core_internal.h"
#include "core/lead/leads.h"
#include "os/net.h"
#include "core/store.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YC_SETTING_MAX 4096     /* one value's JSON: larger is refused */
#define YC_SETTINGS_KEYS 256    /* keys kept: a new one past this is refused */

static yyjson_mut_doc *doc;     /* the object; core thread only */
static void apply_core_settings(void);

static yyjson_mut_val *root(void) {
    if (!doc) {
        doc = yyjson_mut_doc_new(NULL);
        if (!doc) abort();
        yyjson_mut_doc_set_root(doc, yyjson_mut_obj(doc));
    }
    return yyjson_mut_doc_get_root(doc);
}

void yc_settings_load(void) {
    char *text = yc_store_get_ui("settings");
    if (text) {
        yyjson_doc *d = yyjson_read(text, strlen(text), 0);
        yyjson_val *r = yyjson_doc_get_root(d);
        if (yyjson_is_obj(r)) {
            yyjson_mut_doc_free(doc);
            doc = yyjson_doc_mut_copy(d, NULL);
            if (!doc) abort();
        }
        yyjson_doc_free(d);
        free(text);
    }
    root();
    apply_core_settings();
}

/* EV_SETTINGS to the clients; seq: the change it answers (0 none) */
static void emit(int seq) {
    yc_msg *m = yc_msg_new(EV_SETTINGS);
    m->s1 = yyjson_mut_write(doc, 0, NULL);
    m->seq = seq;
    yc_emit(m);
}

void yc_settings_emit(void) {
    root();
    emit(0);
}

void yc_settings_set(const char *key, const char *value, int seq) {
    yyjson_mut_val *r = root();
    if (!key || !*key || strlen(key) > 128) return;
    if (!value) yyjson_mut_obj_remove_key(r, key);
    else {
        if (strlen(value) > YC_SETTING_MAX) { fprintf(stderr, "ycode: setting %s: value too long\n", key); return; }
        yyjson_doc *d = yyjson_read(value, strlen(value), 0);
        if (!d) { fprintf(stderr, "ycode: setting %s: not JSON\n", key); return; }
        bool known = yyjson_mut_obj_get(r, key) != NULL;
        if (!known && yyjson_mut_obj_size(r) >= YC_SETTINGS_KEYS) {
            fprintf(stderr, "ycode: setting %s: too many settings\n", key);
            yyjson_doc_free(d);
            return;
        }
        yyjson_mut_val *v = yyjson_val_mut_copy(doc, yyjson_doc_get_root(d));
        yyjson_doc_free(d);
        if (!v) abort();
        yyjson_mut_obj_put(r, yyjson_mut_strcpy(doc, key), v);
    }
    char *text = yyjson_mut_write(doc, 0, NULL);
    if (text) {
        yc_store_put_ui("settings", text);
        free(text);
    }
    apply_core_settings();
    emit(seq);
    if (!strcmp(key, "agents.startedAtOnce")) { yc_queue_room(); yc_leads_places(); }   /* (more may be at work now: those that wait go on) */
    if (!strcmp(key, "bots.enabled")) { yc_bots_emit(); yc_chans_bot_changed(0); }   /* (EV_BOT's "shown" bit follows it: the tray's Bots; its channels on or off) */
}

static yyjson_mut_val *get(const char *key) { return yyjson_mut_obj_get(root(), key); }

bool yc_setting_bool(const char *key, bool dflt) {
    yyjson_mut_val *v = get(key);
    return yyjson_mut_is_bool(v) ? yyjson_mut_get_bool(v) : dflt;
}

bool yc_setting_str(const char *key, char *out, size_t cap) {   /* false: not set (out "") */
    yyjson_mut_val *v = get(key);
    if (cap) out[0] = 0;
    if (!yyjson_mut_is_str(v) || !cap) return false;
    yb_snprintf(out, cap, "%s", yyjson_mut_get_str(v));
    return out[0] != 0;
}

void yc_computer_name(char *out, size_t cap, bool system) {
    if (!cap) return;
    if (!system && yc_setting_str("remote.name", out, cap)) return;
    char h[256];
    size_t n = sizeof h;
    if (uv_os_gethostname(h, &n) != 0) h[0] = 0, n = 0;
    if (n > 6 && !strcmp(h + n - 6, ".local")) h[n -= 6] = 0;
    yb_snprintf(out, cap, "%s", h);
}

/* worktree step 3: where new worktrees go, from the setting (an absolute path, ~ for the home), else the default */
static void apply_core_settings(void) {
    char px[512];   /* docs/design/os/network.md N6: a proxy of the person's own over the environment's and the system's */
    yc_setting_str("network.proxy", px, sizeof px);
    yb_net_set_proxy(px);
    char loc[1024];
    if (!yc_setting_str("worktree.location", loc, sizeof loc)) { yb_worktrees_dir_set(NULL); return; }
    char *full = yb_path_from_user(loc, NULL);
    yb_worktrees_dir_set(full);   /* (a relative one, "~name": the default) */
    free(full);
}

int yc_setting_int(const char *key, int dflt) {
    yyjson_mut_val *v = get(key);
    return yyjson_mut_is_int(v) ? (int)yyjson_mut_get_int(v) : dflt;
}

void yc_settings_free(void) {
    yyjson_mut_doc_free(doc);
    doc = NULL;
}
