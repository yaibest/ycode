/* The environments in the window (docs/design/remote/remote.md "客户端"): the list to switch to (this computer, each one
 * this computer knows; the command palette's "Switch environment…"), connecting to a new one by SSH ("Connect to
 * remote…": a name and ssh's target, as the person's ssh config knows it), and a remote one that cannot be reached:
 * the step's own words, back to this computer at once, or try again. The connecting strip is view.c's link banner. */
#include "base/util.h"
#include "proto/link.h"
#include "ui/env.h"
#include "ui/kit/kit.h"
#include "ui/lang/tr.h"
#include "ui/model.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static struct {
    bool list, connect, failed_open;
    bool failed_dismissed;          /* "stay": the failure not asked again for this switch */
    unsigned long dismissed_switch;
    char name[128], target[256];
    bool focus;
} V;

void ui_env_open_list(void) { V.list = true; }
void ui_env_open_connect(void) { V.connect = true; V.name[0] = V.target[0] = 0; V.focus = true; }

/* a step's words as the person reads them (ssh's own are shown as they are) */
static const char *step_text(const char *s) {
    if (!strcmp(s, "starting") || !strcmp(s, "waiting")) return TR(env_step_waiting);
    if (!strcmp(s, "identity")) return TR(env_step_identity);
    if (!strcmp(s, "incompatible")) return TR(env_step_incompatible);
    if (!strcmp(s, "no bridge")) return TR(env_step_no_bridge);
    if (!strcmp(s, "no answer")) return TR(env_step_no_answer);
    return s;
}

void ui_env_banner_text(char *out, size_t cap) {
    const struct ui_env *e = ui_env_now();
    char st[256];
    bool failed = false;
    ui_env_status(st, sizeof st, &failed);
    TRF(out, cap, env_connecting, TS("name", e ? e->name : "?"), TS("step", step_text(st)));
}

static void list_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(env_list_title), &V.list, .width = 460, .description = TR(env_list_desc)) {
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, TR(env_this_computer), .fill = true, .nowrap = true);
                if (!M.env[0]) kit_text(ui, TR(env_current), .small = true, .tone = KIT_TONE_DIM);
                else if (kit_link(ui, "go-home", TR(env_switch))) { ui_env_switch(NULL); V.list = false; }
            }
            for (int i = 0; i < M.nenvs; i++) {
                const struct ui_env *e = &M.envs[i];
                cui_push_id_int(ui, i);
                char meta[256], when[32] = "";
                if (e->last_at) { struct tm tm; time_t t = (time_t)e->last_at; yc_localtime(t, &tm); strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm); }
                yc_snprintf(meta, sizeof meta, "%s%s%s", e->route, when[0] ? " \xc2\xb7 " : "", when);
                kit_separator(ui);
                cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 2) {
                    cui_column(ui, .width = CUI_FILL, .gap = 1) {
                        kit_text(ui, e->name, .nowrap = true, .fill = true);
                        kit_text(ui, meta, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
                    }
                    if (!strcmp(M.env, e->id)) kit_text(ui, TR(env_current), .small = true, .tone = KIT_TONE_DIM);
                    else if (kit_link(ui, "go", TR(env_switch))) { ui_env_switch(e->id); V.list = false; }
                    if (kit_link(ui, "remove", TR(env_remove))) ui_env_remove(e->id);
                }
                cui_pop_id(ui);
            }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "connect", TR(env_connect_new), KIT_BUTTON_NEUTRAL, true)) { V.list = false; ui_env_open_connect(); }
            if (kit_button(ui, "close", TR(env_done), KIT_BUTTON_PRIMARY, true)) V.list = false;
        }
    }
}

static void connect_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(env_connect_title), &V.connect, .width = 460, .description = TR(env_connect_desc)) {
        cui_column(ui, .width = CUI_FILL, .gap = 8) {
            kit_text(ui, TR(env_connect_target), .small = true, .tone = KIT_TONE_DIM);
            int ev = kit_input(ui, "env-target", V.target, sizeof V.target, .framed = true, .autofocus = V.focus, .placeholder = "user@host");
            kit_text(ui, TR(env_connect_name), .small = true, .tone = KIT_TONE_DIM);
            kit_input(ui, "env-name", V.name, sizeof V.name, .framed = true, .placeholder = V.target[0] ? V.target : TR(env_connect_name_hint));
            V.focus = false;
            if ((ev & CUI_SUBMITTED) && V.target[0]) { ui_env_add(V.name, V.target, true); V.connect = false; }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) V.connect = false;
            if (kit_button(ui, "go", TR(env_connect_go), KIT_BUTTON_PRIMARY, V.target[0] != 0)) { ui_env_add(V.name, V.target, true); V.connect = false; }
        }
    }
}

static void failed_dialog(cui_ctx *ui) {
    const struct ui_env *e = ui_env_now();
    char st[256];
    bool failed = false;
    ui_env_status(st, sizeof st, &failed);
    if (V.dismissed_switch != ui_env_switches()) V.failed_dismissed = false;
    if (!e || !failed || V.failed_dismissed) { V.failed_open = false; return; }
    V.failed_open = true;
    char title[256];
    TRF(title, sizeof title, env_failed_title, TS("name", e->name));
    bool open = true;
    kit_dialog(ui, title, &open, .width = 480) {
        kit_text(ui, step_text(st), .fill = true);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "stay", TR(env_failed_stay), KIT_BUTTON_NEUTRAL, true)) { V.failed_dismissed = true; V.dismissed_switch = ui_env_switches(); }
            if (!ui_env_identity_changed() && kit_button(ui, "again", TR(env_failed_again), KIT_BUTTON_NEUTRAL, true)) ui_env_retry();
            if (kit_button(ui, "home", TR(env_failed_home), KIT_BUTTON_PRIMARY, true)) ui_env_switch(NULL);
        }
    }
    if (!open) { V.failed_dismissed = true; V.dismissed_switch = ui_env_switches(); }
}

void ui_env_dialogs(cui_ctx *ui) {
    if (V.list) list_dialog(ui);
    if (V.connect) connect_dialog(ui);
    if (M.env[0]) failed_dialog(ui);
    if (M.env[0] && yc_link_state() != YC_LINK_UP) cui_request_wakeup(ui, 0.25f);   /* the link's step changes with no event */
}
