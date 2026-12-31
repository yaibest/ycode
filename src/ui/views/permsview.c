/* The settings' Permissions page: what the system lets ycode and the programs it starts reach, and how to give
 * what is missing (os/perms.h). The core says whose permissions they are and whether it has Full Disk Access
 * (RK_PERMS); the window looks at its own signature and notifications. While the page shows, both are read again
 * every PERMS_POLL seconds, so a switch turned on in System Settings shows here when the person comes back.
 *
 * A folder (Desktop, Documents, another disk) is not listed: the system asks about it itself the first time it is
 * touched. Screen Recording and Accessibility the core reads (RK_PERMS). What the system keeps no state of that ycode
 * can read (App Management, Developer Tools, Local Network, Automation) is a row that says what it is for and opens
 * its pane. Elsewhere than macOS there is nothing to ask for. */
#include "os/notify.h"
#include "os/perms.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PERMS_POLL 2.0   /* seconds between two reads while the page shows */

typedef struct {
    bool ready, mac;
    char owner[256];
    int full, screen, access;
} perms_view;

static perms_view P;
static double last_poll;

static const yc_rkey KEY = { RK_PERMS, 0, 0, NULL };

/* RK_PERMS's lines into P */
static void decode(const char *blob) {
    memset(&P, 0, sizeof P);
    P.ready = true;
    for (const char *l = blob; l && *l;) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char line[1200];
        yb_snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), l);
        char *tab = strchr(line, '\t');
        if (tab) {
            *tab++ = 0;
            if (!strcmp(line, "system")) P.mac = !strcmp(tab, "mac");
            else if (!strcmp(line, "owner")) yb_snprintf(P.owner, sizeof P.owner, "%s", tab);
            else if (!strcmp(line, "full")) P.full = atoi(tab);
            else if (!strcmp(line, "screen")) P.screen = atoi(tab);
            else if (!strcmp(line, "access")) P.access = atoi(tab);
        }
        l = nl ? nl + 1 : NULL;
    }
}

static void poll(cui_ctx *ui) {
    double now = cui_time(ui);
    if (now - last_poll >= PERMS_POLL) {
        last_poll = now;
        ui_res_refresh(KEY);
        yb_notify_refresh();
    }
    cui_request_wakeup(ui, (float)PERMS_POLL);
    const ui_res *r = ui_res_use(KEY, YC_PRIO_VISIBLE);
    static uint64_t seen;
    if (r && r->state == RS_READY && r->blob && r->ver != seen) { seen = r->ver; decode(r->blob); }
}

/* the state as words, in its tone */
static void state_text(cui_ctx *ui, int state) {
    static const int tone[3] = { KIT_TONE_MUTED, KIT_TONE_ADDED, KIT_TONE_ERROR };
    const char *t = state == YB_PERM_GRANTED ? TR(perms_granted) : state == YB_PERM_DENIED ? TR(perms_denied) : TR(perms_unknown);
    kit_text(ui, t, .tone = tone[state >= 0 && state < 3 ? state : 0], .nowrap = true);
}

#ifdef __APPLE__
#define PANE(x) "x-apple.systempreferences:com.apple.preference.security?" x
static void open_pane(const char *url) { if (!ui_kept_back("the system's settings")) cui_app_open_url(url); }

static const char *owner_name(void) { return P.owner[0] ? P.owner : "YCode"; }

static void owner_section(cui_ctx *ui) {
    char desc[600];
    kit_section(ui, TR(perms_group_owner)) {
        if (P.owner[0]) TRF(desc, sizeof desc, perms_owner_other_desc, TS("app", P.owner));
        else yb_snprintf(desc, sizeof desc, "%s", TR(perms_owner_self_desc));
        kit_setting_begin_ex(ui, "perms-owner", owner_name(), &(kit_setting_opts){ .description = desc });
        kit_setting_end(ui);
        if (!P.owner[0]) {   /* its own: the signature decides whether they last */
            static char who[256];   /* U17: read once (it was each frame); the app's own signature does not change while it runs */
            static int sign = -1;
            static bool signed_read;
            char label[300];
            if (!signed_read) { sign = yb_perm_signature(who, sizeof who); signed_read = true; }
            if (sign == YB_SIGN_DEVID) yb_snprintf(label, sizeof label, "%s", TR(perms_sign_devid));
            else if (sign == YB_SIGN_CERT) TRF(label, sizeof label, perms_sign_cert, TS("who", who));
            else if (sign == YB_SIGN_ADHOC) yb_snprintf(label, sizeof label, "%s", TR(perms_sign_adhoc));
            else yb_snprintf(label, sizeof label, "%s", TR(perms_sign_none));
            bool stable = sign == YB_SIGN_DEVID || sign == YB_SIGN_CERT;
            kit_setting_begin_ex(ui, "perms-signature", TR(perms_signature),
                                 &(kit_setting_opts){ .description = stable ? TR(perms_sign_stable_desc) : TR(perms_sign_adhoc_desc) });
            kit_text(ui, label, .tone = stable ? KIT_TONE_ADDED : KIT_TONE_WARNING, .nowrap = true);
            kit_setting_end(ui);
        }
    }
    cui_gap(ui, 16);
}

static void files_section(cui_ctx *ui) {
    char desc[600];
    kit_section(ui, TR(perms_group_files)) {
        TRF(desc, sizeof desc, perms_full_disk_desc, TS("app", owner_name()));
        kit_setting_begin_ex(ui, "perms-full", TR(perms_full_disk), &(kit_setting_opts){ .description = desc });
        cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
            state_text(ui, P.full);
            if (P.full != YB_PERM_GRANTED && kit_button(ui, "full-open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true)) open_pane(PANE("Privacy_AllFiles"));
        }
        kit_setting_end(ui);
    }
    cui_gap(ui, 16);
}

/* what the agents' programs do with the screen and other apps: two the system tells the state of, one it does not */
static void control_section(cui_ctx *ui) {
    char desc[600];
    const struct { const char *id, *pane; int label, desc, state; } rows[3] = {
        { "perms-screen", PANE("Privacy_ScreenCapture"), TR_perms_screen, TR_perms_screen_desc, P.screen },
        { "perms-access", PANE("Privacy_Accessibility"), TR_perms_accessibility, TR_perms_accessibility_desc, P.access },
        { "perms-apps", PANE("Privacy_AppBundles"), TR_perms_app_management, TR_perms_app_management_desc, -1 },
    };
    kit_section(ui, TR(perms_group_control)) {
        for (int i = 0; i < 3; i++) {
            yc_tr_fmt(desc, sizeof desc, rows[i].desc, 1, (const yc_targ[]){ TS("app", owner_name()) });
            kit_setting_begin_ex(ui, rows[i].id, yc_tr(rows[i].label), &(kit_setting_opts){ .description = desc });
            cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
                if (rows[i].state < 0) kit_text(ui, TR(perms_cannot_tell), .tone = KIT_TONE_MUTED, .nowrap = true);
                else state_text(ui, rows[i].state);
                if (rows[i].state != YB_PERM_GRANTED && kit_button(ui, "open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true)) open_pane(rows[i].pane);
            }
            kit_setting_end(ui);
        }
    }
    cui_gap(ui, 16);
}

static void dev_section(cui_ctx *ui) {
    char desc[600];
    static const struct { const char *id, *pane; int label, desc; bool app; } rows[3] = {
        { "perms-devtools", PANE("Privacy_DevTools"), TR_perms_devtools, TR_perms_devtools_desc, true },
        { "perms-network", PANE("Privacy_LocalNetwork"), TR_perms_local_network, TR_perms_local_network_desc, false },
        { "perms-automation", PANE("Privacy_Automation"), TR_perms_automation, TR_perms_automation_desc, false },
    };
    kit_section(ui, TR(perms_group_dev)) {
        for (int i = 0; i < 3; i++) {
            if (rows[i].app) yc_tr_fmt(desc, sizeof desc, rows[i].desc, 1, (const yc_targ[]){ TS("app", owner_name()) });
            else yb_snprintf(desc, sizeof desc, "%s", yc_tr(rows[i].desc));
            kit_setting_begin_ex(ui, rows[i].id, yc_tr(rows[i].label), &(kit_setting_opts){ .description = desc });
            cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, TR(perms_cannot_tell), .tone = KIT_TONE_MUTED, .nowrap = true);
                if (kit_button(ui, "open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true)) open_pane(rows[i].pane);
            }
            kit_setting_end(ui);
        }
    }
    cui_gap(ui, 16);
}
#endif

static void notify_section(cui_ctx *ui) {
    int st = yb_notify_status();
    kit_section(ui, TR(perms_group_notify)) {
        kit_setting_begin_ex(ui, "perms-notify", TR(perms_notify),
                             &(kit_setting_opts){ .description = st == YB_NOTIFY_NONE ? TR(perms_notify_none) : TR(perms_notify_desc) });
        cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
            if (st == YB_NOTIFY_UNDECIDED) kit_text(ui, TR(perms_undecided), .tone = KIT_TONE_MUTED, .nowrap = true);
            else if (st != YB_NOTIFY_NONE) state_text(ui, st == YB_NOTIFY_ALLOWED ? YB_PERM_GRANTED : YB_PERM_DENIED);
            if (st == YB_NOTIFY_UNDECIDED && kit_button(ui, "notify-ask", TR(perms_request), KIT_BUTTON_NEUTRAL, true)) yb_notify_request();
#ifdef __APPLE__
            if (st == YB_NOTIFY_DENIED && kit_button(ui, "notify-open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true))
                open_pane("x-apple.systempreferences:com.apple.preference.notifications");
#endif
        }
        kit_setting_end(ui);
    }
    cui_gap(ui, 16);
}

void ui_permissions_page(cui_ctx *ui) {
    poll(ui);
    static double since;
    if (!P.ready) {   /* the core's answer: one file opened, in a frame or two */
        if (!since) since = cui_time(ui);
        kit_skeleton(ui, "perms-skeleton", 4, 56, 0, KIT_AT_ONCE(since));
        return;
    }
#ifdef __APPLE__
    if (P.mac) {
        owner_section(ui);
        files_section(ui);
        notify_section(ui);
        control_section(ui);
        dev_section(ui);
        return;
    }
#endif
    kit_text(ui, TR(perms_none_here), .tone = KIT_TONE_MUTED);
    cui_gap(ui, 16);
    notify_section(ui);
}

/* self test: what the page holds */
bool ui_permissions_test_state(int *full, int *screen, int *access, char *owner, size_t cap) {
    if (!P.ready) return false;
    *full = P.full;
    *screen = P.screen;
    *access = P.access;
    yb_snprintf(owner, cap, "%s", P.owner);
    return true;
}
