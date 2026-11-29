/* The settings' Permissions page: what the system lets ycode and the programs it starts reach, and how to give
 * what is missing (os/perms.h). The core looks at the folders (RK_PERMS: Full Disk Access, whose permissions they
 * are, each folder's last probe; CMD_PERMS_PROBE checks them, which may show the system's question), the window at
 * its own signature and notifications. While the page shows, both are read again every PERMS_POLL seconds, so a
 * switch turned on in System Settings shows here when the person comes back.
 *
 * What the system keeps no state of that ycode can read (Developer Tools, Local Network, Automation) is a row that
 * says what it is for and opens its pane. Elsewhere than macOS there is nothing to ask for. */
#include "os/notify.h"
#include "os/perms.h"
#include "ui/res.h"
#include "ui/ui_internal.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PERMS_POLL 2.0   /* seconds between two reads while the page shows */

typedef struct { int kind, state; char path[1024]; } perm_dir;
typedef struct {
    bool ready, mac;
    char owner[256];
    int full;
    perm_dir dir[YC_PERM_FOLDERS];
    int ndir;
} perms_view;

static perms_view P;
static double last_poll;
static bool test_probe;   /* self test: "Check All" pressed */

static const yc_rkey KEY = { RK_PERMS, 0, 0, NULL };

/* RK_PERMS's lines into P */
static void decode(const char *blob) {
    memset(&P, 0, sizeof P);
    P.ready = true;
    for (const char *l = blob; l && *l;) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char line[1200];
        snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), l);
        char *tab = strchr(line, '\t');
        if (tab) {
            *tab++ = 0;
            if (!strcmp(line, "system")) P.mac = !strcmp(tab, "mac");
            else if (!strcmp(line, "owner")) snprintf(P.owner, sizeof P.owner, "%s", tab);
            else if (!strcmp(line, "full")) P.full = atoi(tab);
            else if (!strcmp(line, "dir") && P.ndir < YC_PERM_FOLDERS) {
                char *t2 = strchr(tab, '\t'), *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
                if (t3) {
                    perm_dir *d = &P.dir[P.ndir++];
                    d->kind = atoi(tab);
                    d->state = atoi(t2 + 1);
                    snprintf(d->path, sizeof d->path, "%s", t3 + 1);
                }
            }
        }
        l = nl ? nl + 1 : NULL;
    }
}

static void poll(cui_ctx *ui) {
    double now = cui_time(ui);
    if (now - last_poll >= PERMS_POLL) {
        last_poll = now;
        ui_res_refresh(KEY);
        yc_notify_refresh();
    }
    cui_request_wakeup(ui, (float)PERMS_POLL);
    const ui_res *r = ui_res_use(KEY, YC_PRIO_VISIBLE);
    static uint64_t seen;
    if (r && r->state == RS_READY && r->blob && r->ver != seen) { seen = r->ver; decode(r->blob); }
}

/* the state as words, in its tone */
static void state_text(cui_ctx *ui, int state) {
    static const int tone[4] = { KIT_TONE_MUTED, KIT_TONE_ADDED, KIT_TONE_ERROR, KIT_TONE_MUTED };
    const char *t = state == YC_PERM_GRANTED ? TR(perms_granted) : state == YC_PERM_DENIED ? TR(perms_denied)
                  : state == YC_PERM_ABSENT ? TR(perms_absent) : TR(perms_unknown);
    kit_text(ui, t, .tone = tone[state >= 0 && state < 4 ? state : 0], .nowrap = true);
}

#ifdef __APPLE__
#define PANE(x) "x-apple.systempreferences:com.apple.preference.security?" x
static void open_pane(const char *url) { cui_app_open_url(url); }

static const char *owner_name(void) { return P.owner[0] ? P.owner : "ycode"; }

static void folder_label(const perm_dir *d, char *out, size_t cap) {
    const char *slash = strrchr(d->path, '/');
    const char *name = slash ? slash + 1 : d->path;
    switch (d->kind) {
    case YC_PERM_DESKTOP: snprintf(out, cap, "%s", TR(perms_desktop)); break;
    case YC_PERM_DOCUMENTS: snprintf(out, cap, "%s", TR(perms_documents)); break;
    case YC_PERM_DOWNLOADS: snprintf(out, cap, "%s", TR(perms_downloads)); break;
    case YC_PERM_NETWORK: TRF(out, cap, perms_network_volume, TS("name", name)); break;
    default: TRF(out, cap, perms_volume, TS("name", name));
    }
}

static void owner_section(cui_ctx *ui) {
    char desc[600];
    kit_section(ui, TR(perms_group_owner)) {
        if (P.owner[0]) TRF(desc, sizeof desc, perms_owner_other_desc, TS("app", P.owner));
        else snprintf(desc, sizeof desc, "%s", TR(perms_owner_self_desc));
        kit_setting_begin_ex(ui, "perms-owner", owner_name(), &(kit_setting_opts){ .description = desc });
        kit_setting_end(ui);
        if (!P.owner[0]) {   /* its own: the signature decides whether they last */
            char who[256], label[300];
            int sign = yc_perm_signature(who, sizeof who);
            if (sign == YC_SIGN_DEVID) snprintf(label, sizeof label, "%s", TR(perms_sign_devid));
            else if (sign == YC_SIGN_CERT) TRF(label, sizeof label, perms_sign_cert, TS("who", who));
            else if (sign == YC_SIGN_ADHOC) snprintf(label, sizeof label, "%s", TR(perms_sign_adhoc));
            else snprintf(label, sizeof label, "%s", TR(perms_sign_none));
            bool stable = sign == YC_SIGN_DEVID || sign == YC_SIGN_CERT;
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
            if (P.full != YC_PERM_GRANTED && kit_button(ui, "full-open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true)) open_pane(PANE("Privacy_AllFiles"));
        }
        kit_setting_end(ui);
        bool unchecked = false;
        for (int i = 0; i < P.ndir; i++) unchecked |= P.dir[i].state == YC_PERM_UNKNOWN;
        if (P.ndir) {
            kit_setting_begin_ex(ui, "perms-check-all", TR(perms_folders_check), &(kit_setting_opts){ .description = TR(perms_folders_check_desc) });
            if (kit_button(ui, "check-all", TR(perms_check_all), unchecked ? KIT_BUTTON_PRIMARY : KIT_BUTTON_NEUTRAL, true) || test_probe) {
                ui_cmd(CMD_PERMS_PROBE, 0, 0, "", NULL, 0, 0);
                test_probe = false;
            }
            kit_setting_end(ui);
        }
        for (int i = 0; i < P.ndir; i++) {
            const perm_dir *d = &P.dir[i];
            char label[300], id[24];
            folder_label(d, label, sizeof label);
            snprintf(id, sizeof id, "perms-dir-%d", i);
            char shown[1100];   /* the home folder as ~ */
            const char *home = getenv("HOME");
            size_t hn = home ? strlen(home) : 0;
            if (hn && !strncmp(d->path, home, hn) && (d->path[hn] == '/' || !d->path[hn])) snprintf(shown, sizeof shown, "~%s", d->path + hn);
            else snprintf(shown, sizeof shown, "%s", d->path);
            kit_setting_begin_ex(ui, id, label, &(kit_setting_opts){ .description = shown });
            cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
                state_text(ui, d->state);
                if (d->state == YC_PERM_UNKNOWN && kit_button(ui, "check", TR(perms_check), KIT_BUTTON_NEUTRAL, true))
                    ui_cmd(CMD_PERMS_PROBE, 0, 0, d->path, NULL, 0, 0);
                if (d->state == YC_PERM_DENIED && kit_button(ui, "open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true))
                    open_pane(PANE("Privacy_FilesAndFolders"));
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
            else snprintf(desc, sizeof desc, "%s", yc_tr(rows[i].desc));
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
    int st = yc_notify_status();
    kit_section(ui, TR(perms_group_notify)) {
        kit_setting_begin_ex(ui, "perms-notify", TR(perms_notify),
                             &(kit_setting_opts){ .description = st == YC_NOTIFY_NONE ? TR(perms_notify_none) : TR(perms_notify_desc) });
        cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
            if (st != YC_NOTIFY_NONE) state_text(ui, st == YC_NOTIFY_ALLOWED ? YC_PERM_GRANTED : st == YC_NOTIFY_DENIED ? YC_PERM_DENIED : YC_PERM_UNKNOWN);
            if (st == YC_NOTIFY_UNDECIDED && kit_button(ui, "notify-ask", TR(perms_request), KIT_BUTTON_NEUTRAL, true)) yc_notify_request();
#ifdef __APPLE__
            if (st == YC_NOTIFY_DENIED && kit_button(ui, "notify-open", TR(perms_open_settings), KIT_BUTTON_NEUTRAL, true))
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
        dev_section(ui);
        return;
    }
#endif
    kit_text(ui, TR(perms_none_here), .tone = KIT_TONE_MUTED);
    cui_gap(ui, 16);
    notify_section(ui);
}

/* self test: "Check All" pressed; what the page holds */
void ui_permissions_test_check_all(void) { test_probe = true; }
bool ui_permissions_test_state(int *full, int *granted, int *denied, int *absent, int *unknown, char *owner, size_t cap) {
    if (!P.ready) return false;
    *full = P.full;
    *granted = *denied = *absent = *unknown = 0;
    for (int i = 0; i < P.ndir; i++) {
        int s = P.dir[i].state;
        if (s == YC_PERM_GRANTED) (*granted)++;
        else if (s == YC_PERM_DENIED) (*denied)++;
        else if (s == YC_PERM_ABSENT) (*absent)++;
        else (*unknown)++;
    }
    snprintf(owner, cap, "%s", P.owner);
    return true;
}
