/* The in-app update, the window's side (core/update/update.c does the work; research/ycode-发布与更新设计.html 5):
 * RK_UPDATE, used every frame at background priority (the indicator does not depend on a view being open), decoded
 * once a version. A new version found asks once in a dialog (download, later, skip this version); a download done asks
 * once whether to restart now (else it goes in when YCode quits). The settings' About page shows where it is, with a
 * button for what can be done next. What was answered "later" is this window's, for this run; "skip" is a setting
 * (update.skip) the core reads. A copy that is not updated by YCode (a package, Homebrew, a build) is told how instead. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include "ui/settings.h"
#include "ui/lang/tr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

typedef struct {
    char state[16], current[72], version[72], how[64], error[200];
    char summary[512], notes[512], page[512];
    int64_t checked_at, size;
    bool critical;
} upd;

static struct {
    char asked[72];       /* the version the "available" dialog was shown for (once a run) */
    char ready_asked[72]; /* the version the "ready" dialog was shown for */
    bool open, ready_open;
    char shown[72];       /* the dialog's version while open */
} U;

static void str_of(yyjson_val *o, const char *k, char *out, size_t cap) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, k));
    yc_snprintf(out, cap, "%s", s ? s : "");
}

static void *decode(const ui_res *r) {
    upd *u = calloc(1, sizeof *u);
    if (!u) abort();
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (yyjson_is_obj(o)) {
        bool zh = yc_tr_locale() == YC_TR_ZH_CN;
        str_of(o, "state", u->state, sizeof u->state);
        str_of(o, "current", u->current, sizeof u->current);
        str_of(o, "version", u->version, sizeof u->version);
        str_of(o, "how", u->how, sizeof u->how);
        str_of(o, "page", u->page, sizeof u->page);
        const char *e = yyjson_get_str(yyjson_obj_get(o, "error_id"));
        if (e) yc_snprintf(u->error, sizeof u->error, "%s", yc_tr_core_rot(e));
        yyjson_val *s = yyjson_obj_get(o, "summary"), *n = yyjson_obj_get(o, "notes");
        str_of(s, zh ? "zh" : "en", u->summary, sizeof u->summary);
        str_of(n, zh ? "zh" : "en", u->notes, sizeof u->notes);
        if (!u->summary[0]) str_of(s, "en", u->summary, sizeof u->summary);
        if (!u->notes[0]) str_of(n, "en", u->notes, sizeof u->notes);
        u->checked_at = yyjson_get_sint(yyjson_obj_get(o, "checked_at"));
        u->size = yyjson_get_sint(yyjson_obj_get(o, "size"));
        u->critical = yyjson_get_bool(yyjson_obj_get(o, "critical"));
    }
    yyjson_doc_free(d);
    return u;
}

static const upd *current(int prio) {
    static bool kind_set;
    if (!kind_set) { kind_set = true; ui_res_kind_set(RK_UPDATE, &(ui_res_kind){ .decode = decode, .free_data = free }); }
    const ui_res *r = ui_res_use((yc_rkey){ RK_UPDATE, 0, 0, NULL }, prio);
    return r && r->state == RS_READY && r->data ? r->data : NULL;
}

static bool is(const upd *u, const char *state) { return u && !strcmp(u->state, state); }

/* to this computer's core whichever environment is current: the update is this copy's (proto/route.h yc_res_home_kind) */
static void send(int op) {
    yc_msg *m = yc_msg_new(CMD_UPDATE);
    m->i1 = op;
    yc_home_send(m);
}

static void restart(void) {
    send(YC_UPDATE_APPLY);   /* the core puts it in place as it ends, then starts YCode again */
    ui_quit_all();           /* (asks first when agents are working) */
}

/* how this copy is updated, when not by YCode itself ("" none) */
static const char *managed_text(const upd *u) {
    if (!u->how[0]) return "";
    if (!strcmp(u->how, "package")) return TR(update_managed_package);
    if (!strcmp(u->how, "zip")) return TR(update_managed_zip);
    if (!strcmp(u->how, "source") || !strcmp(u->how, "unknown")) return TR(update_managed_source);
    return TRS(update_managed_desc, TS("how", u->how));
}

static void notes_link(cui_ctx *ui, const upd *u, const char *id) {
    if (u->notes[0] && kit_link(ui, id, TR(update_notes))) ui_open_link(ui, 0, NULL, 0, true, u->notes);
}

/* ---- the dialogs ---- */

static void available_dialog(cui_ctx *ui, const upd *u) {
    char title[160], desc[400];
    TRF(title, sizeof title, update_available, TS("version", u->version));
    const char *managed = managed_text(u);
    if (*managed) yc_snprintf(desc, sizeof desc, "%s", managed);
    else TRF(desc, sizeof desc, update_available_desc, TS("current", u->current));
    bool open = true;
    kit_dialog(ui, title, &open, .width = 460, .description = desc) {
        if (u->critical) kit_text(ui, TR(update_critical), .tone = KIT_TONE_ERROR);
        if (u->summary[0]) kit_text(ui, u->summary);
        notes_link(ui, u, "update-notes");
        kit_dialog_footer(ui) {
            if (kit_button(ui, "update-skip", TR(update_skip), KIT_BUTTON_GHOST, true)) {
                char json[96];
                yc_snprintf(json, sizeof json, "\"%s\"", u->version);
                ui_pref_set_json("update.skip", json);
                open = false;
            }
            if (kit_button(ui, "update-later", TR(update_later), KIT_BUTTON_NEUTRAL, true)) open = false;
            if (*managed) {
                if (u->page[0] && kit_button(ui, "update-page", TR(update_download_page), KIT_BUTTON_PRIMARY, true)) {
                    ui_open_link(ui, 0, NULL, 0, true, u->page);
                    open = false;
                }
            } else if (kit_button(ui, "update-download", TR(update_download), KIT_BUTTON_PRIMARY, true)) {
                send(YC_UPDATE_DOWNLOAD);
                open = false;
            }
        }
    }
    if (!open) U.open = false;
}

static void ready_dialog(cui_ctx *ui, const upd *u) {
    char title[160];
    TRF(title, sizeof title, update_ready, TS("version", u->version));
    bool open = true;
    kit_dialog(ui, title, &open, .width = 440, .description = TR(update_ready_desc)) {
        notes_link(ui, u, "update-ready-notes");
        kit_dialog_footer(ui) {
            if (kit_button(ui, "update-ready-later", TR(update_later), KIT_BUTTON_NEUTRAL, true)) open = false;
            if (kit_button(ui, "update-restart", TR(update_restart), KIT_BUTTON_PRIMARY, true)) {
                open = false;
                restart();
            }
        }
    }
    if (!open) U.ready_open = false;
}

/* view.c, each frame */
void ui_update_frame(cui_ctx *ui) {
    const upd *u = current(YC_PRIO_BACKGROUND);
    if (!u) return;
    if (is(u, "available") && u->version[0] && strcmp(U.asked, u->version)) {
        yc_snprintf(U.asked, sizeof U.asked, "%s", u->version);
        yc_snprintf(U.shown, sizeof U.shown, "%s", u->version);
        U.open = true;
    }
    if (is(u, "ready") && u->version[0] && strcmp(U.ready_asked, u->version)) {
        yc_snprintf(U.ready_asked, sizeof U.ready_asked, "%s", u->version);
        U.open = false;
        U.ready_open = true;
    }
    if (U.open && !(is(u, "available") && !strcmp(U.shown, u->version))) U.open = false;   /* it moved on (downloading, gone) */
    if (U.open) available_dialog(ui, u);
    if (U.ready_open && !is(u, "ready")) U.ready_open = false;
    if (U.ready_open) ready_dialog(ui, u);
}

/* self test: the state and the version RK_UPDATE says, "" while it has not come */
void ui_update_test_state(char *state, size_t ns, char *version, size_t nv) {
    const upd *u = current(YC_PRIO_BACKGROUND);
    yc_snprintf(state, ns, "%s", u ? u->state : "");
    yc_snprintf(version, nv, "%s", u ? u->version : "");
}
bool ui_update_test_dialog(void) { return U.open || U.ready_open; }

/* ---- the About page ---- */

void ui_update_about(cui_ctx *ui) {
    const upd *u = current(YC_PRIO_VISIBLE);
    kit_section(ui, TR(settings_group_updates)) {
        kit_setting_begin_ex(ui, "update-state", "", &(kit_setting_opts){ 0 });
        char line[400] = "";
        int action = 0;   /* YC_UPDATE_* the button does, 0 none */
        const char *label = NULL;
        if (!u || is(u, "idle")) { yc_snprintf(line, sizeof line, "%s", ""); action = YC_UPDATE_CHECK; label = TR(update_check_now); }
        else if (is(u, "checking")) yc_snprintf(line, sizeof line, "%s", TR(update_checking));
        else if (is(u, "latest")) {
            char ago[32] = "";
            if (u->checked_at) ui_ago(u->checked_at, (int64_t)yc_now(), ago, sizeof ago);
            yc_snprintf(line, sizeof line, "%s%s%s", TR(update_latest), ago[0] ? "  ·  " : "", ago[0] ? TRS(update_checked_at, TS("when", ago)) : "");
            action = YC_UPDATE_CHECK;
            label = TR(update_check_now);
        } else if (is(u, "available")) {
            TRF(line, sizeof line, update_available, TS("version", u->version));
            if (!u->how[0]) { action = YC_UPDATE_DOWNLOAD; label = TR(update_download); }
        } else if (is(u, "downloading")) {
            TRF(line, sizeof line, update_downloading, TS("version", u->version));
            action = YC_UPDATE_CANCEL;
            label = TR(update_cancel);
        } else if (is(u, "ready")) {
            TRF(line, sizeof line, update_ready, TS("version", u->version));
            action = YC_UPDATE_APPLY;
            label = TR(update_restart);
        } else if (is(u, "failed")) {
            yc_snprintf(line, sizeof line, "%s", TR(update_failed));
            action = YC_UPDATE_CHECK;
            label = TR(update_retry);
        }
        kit_text(ui, line, .small = true);
        if (u && u->error[0] && !is(u, "checking")) kit_text(ui, u->error, .small = true, .tone = KIT_TONE_MUTED);
        if (u && is(u, "available") && u->how[0]) kit_text(ui, managed_text(u), .small = true, .tone = KIT_TONE_MUTED);
        if (label && kit_button(ui, "update-action", label, action == YC_UPDATE_CHECK ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_PRIMARY, true)) {
            if (action == YC_UPDATE_APPLY) restart();
            else send(action);
        }
        kit_setting_end(ui);
    }
}
