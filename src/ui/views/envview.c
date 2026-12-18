/* The environments in the window (docs/design/remote/remote.md "客户端"): the list to switch to (this computer, each one
 * this computer knows; the command palette's "Switch environment…"), connecting to a new one by SSH ("Connect to
 * remote…": a name and ssh's target, as the person's ssh config knows it), and a remote one that cannot be reached:
 * the step's own words, back to this computer at once, or try again. The connecting strip is view.c's link banner. */
#include "base/util.h"
#include "proto/browse.h"
#include "proto/link.h"
#include "ui/env.h"
#include "ui/link_ssh.h"
#include "ui/kit/kit.h"
#include "ui/lang/tr.h"
#include "ui/model.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static struct {
    bool list, connect, failed_open;
    bool failed_dismissed;          /* "stay": the failure not asked again for this switch */
    unsigned long dismissed_switch;
    char name[128], target[256];
    char dhost[256], dport[8], dkey[80];   /* a direct environment: its host, port and key (ycode remote key there) */
    int how;                               /* 0 SSH, 1 direct, 2 a platform */
    char pair[256], plat[2048], ppass[128];   /* a platform: the pairing link (or the number), its link when new, a password */
    bool focus;
    bool pending;                          /* a platform environment waiting for its platform to be kept */
    double pending_at;
} V;

void ui_env_open_list(void) { V.list = true; }

/* ---- a remote environment's folders (RK_BROWSE): "Add a project folder" there, a window over the window ---- */
#define BROWSE_ROW 30.0f   /* (CUI's file browser's rows) */
#define BROWSE_KEY(p) ((yc_rkey){ RK_BROWSE, 0, 1, (p) })   /* n 1: with the modified times, the home with the places */
typedef struct { int kind; char path[1024], name[256]; } browse_place;
static struct {
    bool open, hidden;
    char path[4096];       /* the folder shown ("" until its home is known) */
    char home[4096];       /* that machine's home, as RK_BROWSE "" resolved it (listed under that key) */
    browse_place places[YC_BROWSE_PLACES];   /* that machine's, from the home's answer (copies: the answer may go) */
    int nplaces;
    /* the lister's: what it answered last, to tell a reload (F5) from a new folder or the hidden ones shown */
    char listed[4096];
    bool listed_hidden, reloading;
    int count, more;       /* folders it gave; past YC_BROWSE_MAX, how many more */
} B;

void ui_env_open_browse(void) {   /* (its home first) */
    B.open = true;
    B.path[0] = B.home[0] = B.listed[0] = 0;
    B.hidden = B.reloading = false;
    B.count = B.more = B.nplaces = 0;
}
void ui_env_browse_test(const char *path, bool open) {   /* self test */
    if (open && !B.open) ui_env_open_browse();
    B.open = open;
    if (!open) return;
    yc_snprintf(B.path, sizeof B.path, "%s", path ? path : "");
}
int ui_env_browse_listed(void) { return B.open ? B.count : -1; }    /* self test: folders listed */
int ui_env_browse_places(void) { return B.open ? B.nplaces : -1; }  /* self test: that machine's places */

/* the key a folder is listed under: its home's is "" (the first answer, the one that told the home) */
static const char *browse_key(const char *path) { return B.home[0] && !strcmp(path, B.home) ? "" : path; }

/* the answer's lines (proto/browse.h) into CUI's entries */
typedef struct { cui_file_entry *out; int cap, n, more; char *names; size_t names_cap, used; bool hidden; } browse_fill;
static void fill_folder(void *u, const char *name, size_t len, int64_t modified, bool hidden) {
    browse_fill *f = u;
    if (hidden && !f->hidden) return;
    if (f->n >= f->cap || f->used + len + 1 > f->names_cap) { f->more++; return; }   /* (counted, not shown) */
    memcpy(f->names + f->used, name, len);
    f->names[f->used + len] = 0;
    f->out[f->n++] = (cui_file_entry){ f->names + f->used, true, 0, modified };
    f->used += len + 1;
}
static void fill_more(void *u, int n) { ((browse_fill *)u)->more += n > 0 ? n : 0; }

static void home_dir(void *u, const char *path, size_t n) { (void)u; yc_snprintf(B.home, sizeof B.home, "%.*s", (int)yc_utf8_cut(path, n, sizeof B.home - 1), path); }
static void home_place(void *u, int kind, const char *path, size_t pn, const char *name, size_t nn) {
    (void)u;
    if (B.nplaces >= YC_BROWSE_PLACES || pn >= sizeof B.places[0].path) return;   /* (a path too long to go to: left out) */
    browse_place *p = &B.places[B.nplaces++];
    p->kind = kind;
    yc_snprintf(p->path, sizeof p->path, "%.*s", (int)pn, path);
    yc_snprintf(p->name, sizeof p->name, "%.*s", (int)yc_utf8_cut(name, nn, sizeof p->name - 1), name);
}

/* cui_file_list_fn over RK_BROWSE. Not here yet: CUI_FILE_LIST_PENDING (asked again next frame) */
static int browse_list(void *user, const char *path, cui_file_entry *out, int cap, char *names, size_t names_cap, bool hidden) {
    (void)user;
    yc_rkey key = BROWSE_KEY(browse_key(path));
    bool again = !B.reloading && !strcmp(B.listed, path) && B.listed_hidden == hidden;   /* asked for what it has: F5 */
    if (again) { ui_res_refresh(key); B.reloading = true; }
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    if (r->state == RS_ERROR && !r->retrying) { B.reloading = false; return -1; }
    if (!r->blob || r->refreshing || r->state == RS_ERROR) return CUI_FILE_LIST_PENDING;   /* (a passing error: tried again) */
    B.reloading = false;
    browse_fill f = { out, cap, 0, 0, names, names_cap, 0, hidden };
    yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .folder = fill_folder, .more = fill_more }, &f);
    yc_snprintf(B.listed, sizeof B.listed, "%s", path);
    B.listed_hidden = hidden;
    B.count = f.n;
    B.more = f.more;
    return f.n;
}

/* the sidebar: that machine's places, named in the interface language ("C:\\" as "Local disk (C:)"), this frame */
static int browse_sidebar(cui_file_place *out, char (*labels)[300]) {
    bool volumes = false;
    for (int i = 0; i < B.nplaces; i++) {
        const browse_place *p = &B.places[i];
        const char *icon = CUI_ICON_FOLDER, *label = NULL;
        bool vol = false;
        switch (p->kind) {
        case YC_PLACE_HOME: icon = CUI_ICON_HOUSE; label = TR(files_place_home); break;
        case YC_PLACE_DESKTOP: label = TR(files_place_desktop); break;
        case YC_PLACE_DOCUMENTS: label = TR(files_place_documents); break;
        case YC_PLACE_DOWNLOADS: icon = CUI_ICON_DOWNLOAD; label = TR(files_place_downloads); break;
        case YC_PLACE_ROOT: icon = CUI_ICON_MONITOR; label = TR(files_place_root); vol = true; break;
        default: icon = p->kind == YC_PLACE_NETWORK ? CUI_ICON_LINK : CUI_ICON_MONITOR; vol = true; break;
        }
        bool drive = vol && p->path[0] && p->path[1] == ':';   /* a drive letter: its name and the letter, "Data (D:)" */
        if (drive) {
            const char *what = p->name[0] ? p->name : p->kind == YC_PLACE_NETWORK ? TR(files_place_network)
                              : p->kind == YC_PLACE_REMOVABLE ? TR(files_place_removable) : TR(files_place_disk);
            yc_snprintf(labels[i], sizeof labels[i], "%s (%c:)", what, p->path[0]);
            label = labels[i];
        } else if (vol && p->kind != YC_PLACE_ROOT) label = p->name[0] ? p->name : NULL;   /* (NULL: the path's last part) */
        out[i] = (cui_file_place){ p->path, label, icon, i == 0 ? TR(files_places) : vol && !volumes ? TR(files_volumes) : NULL };
        if (vol) volumes = true;
    }
    return B.nplaces;
}

/* a window-level panel, as the settings window (kit_modal): one size whatever the folders, smaller in a small window,
 * the browser filling it between the title and the buttons, its list scrolling */
static void browse_window(cui_ctx *ui) {
    if (!B.home[0]) {   /* its home first: RK_BROWSE "" tells it, and that machine's places */
        const ui_res *r = ui_res_use(BROWSE_KEY(""), YC_PRIO_VISIBLE);
        if (r->blob && r->state != RS_ERROR) {
            B.nplaces = 0;
            yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .dir = home_dir, .place = home_place }, NULL);
            if (B.home[0] && !B.path[0]) yc_snprintf(B.path, sizeof B.path, "%s", B.home);
        }
    }
    const struct ui_env *e = ui_env_now();
    char title[256];
    TRF(title, sizeof title, env_browse_title, TS("name", e ? e->name : "?"));
    bool shut = false;
    kit_modal(ui, "env-browse", &B.open, .width = 720, .height = 540) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 16, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, title, .medium = true, .nowrap = true, .fill = true);
                kit_text(ui, TR(env_browse_hidden), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                if (kit_switch(ui, "hidden", B.hidden)) B.hidden = !B.hidden;
            }
            const char *chosen = NULL;
            if (!B.path[0]) {   /* (no browser before a folder to show) */
                const ui_res *r = ui_res_use(BROWSE_KEY(""), YC_PRIO_VISIBLE);
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                    if (r->state == RS_ERROR && !r->retrying) kit_alert(ui, TR(env_browse_failed), r->error ? yc_tr_core_rot(r->error) : NULL, KIT_TONE_ERROR);
                    else kit_skeleton(ui, "browse-wait", 6, BROWSE_ROW, 12, KIT_AT_ONCE(r->loading_since));
                }
            } else {
                (void)ui_res_use(BROWSE_KEY(browse_key(B.path)), YC_PRIO_VISIBLE);   /* (kept subscribed: F5 asks again) */
                cui_file_place places[YC_BROWSE_PLACES];
                static char labels[YC_BROWSE_PLACES][300];   /* (this frame's: a drive's name and letter) */
                int np = browse_sidebar(places, labels);
                cui_file_browser_result fr = kit_folder_browser(ui, "browse", B.path, sizeof B.path, .fill = true, .list = browse_list,
                                                                .hidden = B.hidden, .max_entries = YC_BROWSE_MAX, .dates = true,
                                                                .places = places, .place_count = np);
                chosen = fr.pending || fr.error ? NULL : fr.selected ? fr.selected : B.path;   /* a folder selected in it, else the one shown */
            }
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                char m[64] = "";
                if (B.more) TRF(m, sizeof m, env_browse_more, TN("n", B.more));
                kit_text(ui, m, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
                if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) shut = true;
                if (kit_button(ui, "add", TR(env_browse_add), KIT_BUTTON_PRIMARY, chosen != NULL)) { ui_add_project_path(chosen); shut = true; }
            }
        }
    }
    if (shut) B.open = false;
}
void ui_env_connect_test(int how, bool open) {   /* self test: the dialog open on SSH (0) or direct (1), filled */
    ui_env_open_connect();
    V.connect = open;
    V.how = how;
    yc_snprintf(V.dhost, sizeof V.dhost, "192.168.1.20");
    yc_snprintf(V.target, sizeof V.target, "me@devbox");
}

void ui_env_open_connect(void) { V.connect = true; V.name[0] = V.target[0] = V.dhost[0] = V.dkey[0] = 0; yc_snprintf(V.dport, sizeof V.dport, "47391"); V.focus = true; }

/* a step's words as the person reads them (ssh's own are shown as they are) */
static const char *step_text(const char *s) {
    if (!strcmp(s, "starting") || !strcmp(s, "waiting")) return TR(env_step_waiting);
    if (!strcmp(s, "identity")) return TR(env_step_identity);
    if (!strcmp(s, "incompatible")) return TR(env_step_incompatible);
    if (!strcmp(s, "revoked")) return TR(env_step_revoked);
    if (!strcmp(s, "no bridge")) return TR(env_step_no_bridge);
    if (!strcmp(s, "no answer")) return TR(env_step_no_answer);
    if (!strcmp(s, "hostbuild")) return TR(env_step_hostbuild);
    if (!strcmp(s, "uploading")) return TR(env_step_uploading);
    if (!strcmp(s, "installing")) return TR(env_step_installing);
    if (!strncmp(s, "hostbuild:", 10)) return TRS(env_step_hostbuild_failed, TS("why", yc_tr_core_rot(s + 10)));
    return s;
}

static void mb_text(char *out, size_t cap, size_t bytes) { yc_snprintf(out, cap, "%.1f", (double)bytes / (1024.0 * 1024.0)); }

/* the connecting card's words and where it is (view.c paints it): the host build on its way (ui_env_install) */
bool ui_env_install_card(ui_env_card *c) {
    ui_env_install_view iv;
    if (!ui_env_install(&iv)) return false;
    memset(c, 0, sizeof *c);
    const struct ui_env *e = ui_env_now();
    TRF(c->title, sizeof c->title, env_install_title, TS("name", e ? e->name : "?"), TS("machine", iv.machine));
    yc_snprintf(c->labels[0], sizeof c->labels[0], "%s", iv.fetched ? TR(env_install_download) : TR(env_install_local));
    yc_snprintf(c->labels[1], sizeof c->labels[1], "%s", TR(env_install_upload));
    yc_snprintf(c->labels[2], sizeof c->labels[2], "%s", TR(env_install_start));
    c->step = iv.step;
    c->frac = -1;
    char done[32], total[32];
    mb_text(done, sizeof done, iv.done);
    mb_text(total, sizeof total, iv.total);
    if (iv.step == 0 && iv.checking) yc_snprintf(c->detail, sizeof c->detail, "%s", TR(env_install_checking));
    else if (iv.step == 2) yc_snprintf(c->detail, sizeof c->detail, "%s", TR(env_install_starting));
    else if (iv.total) {
        char raw[32];
        mb_text(raw, sizeof raw, iv.raw_total);
        if (iv.step == 1 && !strcmp(iv.codec, "xz") && iv.raw_total > iv.total)
            TRF(c->detail, sizeof c->detail, env_install_bytes_xz, TS("done", done), TS("total", total), TS("raw", raw));
        else TRF(c->detail, sizeof c->detail, env_install_bytes, TS("done", done), TS("total", total));
        c->frac = (float)((double)iv.done / (double)iv.total);
        if (c->frac > 1) c->frac = 1;
    } else TRF(c->detail, sizeof c->detail, env_install_bytes_unknown, TS("done", done));
    return true;
}

void ui_env_banner_text(char *out, size_t cap) {
    const struct ui_env *e = ui_env_now();
    char st[256];
    bool failed = false;
    ui_env_status(st, sizeof st, &failed);
    TRF(out, cap, env_connecting, TS("name", e ? e->name : "?"), TS("step", step_text(st)));
    if (M.env_cached) { size_t l = strlen(out); yc_snprintf(out + l, cap - l, " \xc2\xb7 %s", TR(env_cached)); }
}

static void list_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(env_list_title), &V.list, .width = 460, .description = TR(env_list_desc)) {
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, TR(env_this_computer), .fill = true, .nowrap = true);
                if (!M.env[0]) kit_text(ui, TR(env_current), .small = true, .tone = KIT_TONE_DIM);
                else if (kit_link(ui, "go-home", TR(env_switch))) { ui_env_switch_soon(NULL); V.list = false; }
            }
            for (int i = 0; i < M.nenvs; i++) {
                const struct ui_env *e = &M.envs[i];
                cui_push_id_int(ui, i);
                char meta[256], when[32] = "";
                if (e->last_at) { struct tm tm; time_t t = (time_t)e->last_at; yc_localtime(t, &tm); strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm); }
                char kind[160], addr[300];
                ui_env_route_text(e, kind, sizeof kind, addr, sizeof addr);   /* (never the route itself: a direct one holds its key) */
                yc_snprintf(meta, sizeof meta, "%s \xc2\xb7 %s%s%s", kind, addr, when[0] ? " \xc2\xb7 " : "", when);
                kit_separator(ui);
                cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 2) {
                    cui_column(ui, .width = CUI_FILL, .gap = 1) {
                        kit_text(ui, e->name, .nowrap = true, .fill = true);
                        kit_text(ui, meta, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
                    }
                    if (!strcmp(M.env, e->id)) kit_text(ui, TR(env_current), .small = true, .tone = KIT_TONE_DIM);
                    else if (kit_link(ui, "go", TR(env_switch))) { ui_env_switch_soon(e->id); V.list = false; }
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

/* a direct environment's route (env.c): "direct:<host>:<port>:<key>", false when one of them is not usable */
static bool direct_route(char *out, size_t cap) {
    int port = atoi(V.dport);
    size_t kl = strlen(V.dkey);
    bool hex = kl == 64;
    for (size_t i = 0; hex && i < kl; i++) hex = (V.dkey[i] >= '0' && V.dkey[i] <= '9') || (V.dkey[i] >= 'a' && V.dkey[i] <= 'f') || (V.dkey[i] >= 'A' && V.dkey[i] <= 'F');
    if (!V.dhost[0] || strchr(V.dhost, ' ') || port <= 0 || port > 65535 || !hex) return false;
    yc_snprintf(out, cap, "direct:%s:%d:%s", V.dhost, port, V.dkey);
    return true;
}

static void connect_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(env_connect_title), &V.connect, .width = 460, .description = V.how ? TR(env_direct_desc) : TR(env_connect_desc)) {
#ifdef YCODE_NPF
        const char *hows[3] = { TR(env_how_ssh), TR(env_how_direct), TR(env_how_platform) };
        kit_segmented(ui, "env-how", hows, 3, &V.how);
#endif
        if (V.how == 2) {   /* on a platform: the host's pairing link (`ycode remote pair`), or its number and pairing password */
            char pid[17] = "", code[32] = "";
            unsigned long long number = 0;
            bool link = sscanf(V.pair, "ycode://pair/%16[0-9a-f]/%llu/%31[A-Za-z0-9-]", pid, &number, code) == 3;
            if (!link) number = strtoull(V.pair, NULL, 10);
            bool known = false;
            for (int i = 0; i < M.nplatforms; i++) if (link ? !strcmp(M.platforms[i].id, pid) : true) known = true;
            cui_column(ui, .width = CUI_FILL, .gap = 8) {
                kit_text(ui, TR(env_platform_pair), .small = true, .tone = KIT_TONE_DIM);
                kit_input(ui, "env-pair", V.pair, sizeof V.pair, .framed = true, .autofocus = V.focus, .placeholder = "ycode://pair/\xe2\x80\xa6");
                if (!link) {
                    kit_text(ui, TR(env_platform_password), .small = true, .tone = KIT_TONE_DIM);
                    kit_input(ui, "env-ppass", V.ppass, sizeof V.ppass, .framed = true, .password = true);
                }
                if (!known || !M.nplatforms) {
                    kit_text(ui, TR(env_platform_link), .small = true, .tone = KIT_TONE_DIM);
                    const char *use = ui_platform_field(ui, "env-plat", V.plat, sizeof V.plat, true);   /* (views/platfield.c) */
                    if (use) { ui_env_add_platform(use); V.plat[0] = 0; }   /* kept now: EV_ENVS brings it back, "known" then */
                }
                kit_text(ui, TR(env_connect_name), .small = true, .tone = KIT_TONE_DIM);
                kit_input(ui, "env-pname", V.name, sizeof V.name, .framed = true, .placeholder = TR(env_connect_name_hint));
                V.focus = false;
            }
            bool platok = !strncmp(V.plat, "ycode://platform/", 17) || V.plat[0] == '{';   /* (an address: looked up first, by the field) */
            bool can = number && (known || platok) && (link || V.ppass[0]);
            kit_dialog_footer(ui) {
                if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) V.connect = false;
                if (kit_button(ui, "go", TR(env_connect_go), KIT_BUTTON_PRIMARY, can)) {
                    if (platok) ui_env_add_platform(V.plat);   /* (kept first: the environment's link needs it) */
                    if (link && known) ui_env_pair_link(V.pair, V.name);
                    else V.pending = true;   /* its platform comes back with EV_ENVS: added then (ui_env_dialogs) */
                    if (!V.pending) { memset(V.ppass, 0, sizeof V.ppass); V.pair[0] = 0; }
                    V.connect = false;
                }
            }
            return;
        }
        if (V.how == 1) {   /* direct (libnpf, no platform): the host's address, its port and key (`ycode remote key` there) */
            char route[512] = "";
            bool ok = direct_route(route, sizeof route);
            cui_column(ui, .width = CUI_FILL, .gap = 8) {
                kit_text(ui, TR(env_direct_host), .small = true, .tone = KIT_TONE_DIM);
                kit_input(ui, "env-dhost", V.dhost, sizeof V.dhost, .framed = true, .autofocus = V.focus, .placeholder = "192.168.1.20");
                kit_text(ui, TR(env_direct_port), .small = true, .tone = KIT_TONE_DIM);
                kit_input(ui, "env-dport", V.dport, sizeof V.dport, .framed = true, .placeholder = "47391");
                kit_text(ui, TR(env_direct_key), .small = true, .tone = KIT_TONE_DIM);
                kit_input(ui, "env-dkey", V.dkey, sizeof V.dkey, .framed = true, .password = true);
                kit_text(ui, TR(env_connect_name), .small = true, .tone = KIT_TONE_DIM);
                kit_input(ui, "env-dname", V.name, sizeof V.name, .framed = true, .placeholder = V.dhost[0] ? V.dhost : TR(env_connect_name_hint));
                V.focus = false;
            }
            kit_dialog_footer(ui) {
                if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) V.connect = false;
                if (kit_button(ui, "go", TR(env_connect_go), KIT_BUTTON_PRIMARY, ok)) {
                    ui_env_add(V.name[0] ? V.name : V.dhost, route, true);
                    memset(V.dkey, 0, sizeof V.dkey);   /* (kept by this computer's core only) */
                    V.connect = false;
                }
            }
            memset(route, 0, sizeof route);
            return;
        }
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
            if (!ui_env_identity_changed() && kit_button(ui, "again", TR(env_failed_again), KIT_BUTTON_NEUTRAL, true)) ui_env_retry_soon();
            if (kit_button(ui, "home", TR(env_failed_home), KIT_BUTTON_PRIMARY, true)) ui_env_switch_soon(NULL);
        }
    }
    if (!open) { V.failed_dismissed = true; V.dismissed_switch = ui_env_switches(); }
}

/* ssh's question (a password, a passphrase, a host key to confirm), in its own words; the answer goes to ssh only */
static void askpass_dialog(cui_ctx *ui) {
    static char answer[1024];
    static int shown;
    if (shown != M.askpass_seq) { memset(answer, 0, sizeof answer); shown = M.askpass_seq; }
    const char *q = M.askpass_text ? M.askpass_text : "";
    bool secret = strstr(q, "assword") || strstr(q, "assphrase") || strstr(q, "PIN") || strstr(q, "Verification code");
    bool open = true, done = false, cancel = false;
    const struct ui_env *e = ui_env_now();
    char title[256];
    TRF(title, sizeof title, env_ask_title, TS("name", e ? e->name : "ssh"));
    kit_dialog(ui, title, &open, .width = 480) {
        kit_text(ui, q, .fill = true);
        int ev = kit_input(ui, "ask", answer, sizeof answer, .framed = true, .autofocus = true, .password = secret);
        if (ev & CUI_SUBMITTED) done = true;
        kit_dialog_footer(ui) {
            if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) cancel = true;
            if (kit_button(ui, "ok", TR(env_ask_answer), KIT_BUTTON_PRIMARY, true)) done = true;
        }
    }
    if (!open) cancel = true;
    if (done || cancel) {
        yc_link_ssh_answer(M.askpass_seq, done ? answer : NULL);
        memset(answer, 0, sizeof answer);
        M.askpass_seq = 0;
        free(M.askpass_text);
        M.askpass_text = NULL;
    }
}

/* a platform environment asked for before its platform was kept: added once this computer's core lists the platform */
static void pending_platform_env(void) {
    if (!V.pending) return;
    if (!V.pending_at) V.pending_at = yc_now();
    int r = ui_env_pair_link(V.pair, V.name);
    if (r < 0 && M.nplatforms) {   /* a number and a password, on the platform just kept (the last one listed) */
        unsigned long long number = strtoull(V.pair, NULL, 10);
        if (number) { ui_env_add_npf(V.name[0] ? V.name : V.pair, M.platforms[M.nplatforms - 1].id, number, V.ppass); r = 1; }
    }
    if (r == 1 || yc_now() - V.pending_at > 10) { V.pending = false; V.pending_at = 0; memset(V.ppass, 0, sizeof V.ppass); V.pair[0] = V.plat[0] = 0; }
}

void ui_env_dialogs(cui_ctx *ui) {
    pending_platform_env();   /* (ui_env_frame: main.c's ui_env_frame_begin, before the view) */
    if (M.askpass_seq && M.env[0]) askpass_dialog(ui);
    if (B.open && !M.core.remote) B.open = false;   /* (the environment changed meanwhile) */
    if (B.open) browse_window(ui);
    if (V.list) list_dialog(ui);
    if (V.connect) connect_dialog(ui);
    if (M.env[0]) failed_dialog(ui);
    if (M.env[0] && yc_link_state() != YC_LINK_UP) cui_request_wakeup(ui, 0.25f);   /* the link's step changes with no event */
}

/* the title bar's first thing (remote.md "窗口"): the current environment and a menu to go to another, or connect to a new
 * one; not there while this computer is the only one */
/* the status bar's first thing (chrome.c): the environment the window is on, "Local" on this computer; its menu
 * (opened by id over anchor, upward) lists this computer, each environment (the current one checked) and "Connect" */
const char *ui_env_label(char *out, size_t cap) {
    const struct ui_env *now = ui_env_now();
    const char *name = now ? now->name : TR(env_local);
    yc_snprintf(out, cap, "%.*s", (int)yc_utf8_cut(name, strlen(name), 40), name);
    return out;
}

static bool test_menu_home;   /* (self test: "This computer" as if clicked, while this frame is built) */
void ui_env_test_menu_home(void) { test_menu_home = true; }

void ui_env_menu(cui_ctx *ui, const char *id, cui_rect anchor) {
    if (test_menu_home) { test_menu_home = false; if (M.env[0]) ui_env_switch_soon(NULL); }
    kit_menu(ui, id, .placement = CUI_PLACE_TOP_START, .width = 260, .anchor = anchor) {
        if (kit_menu_item(ui, TR(env_this_computer), .checked = !M.env[0]) && M.env[0]) ui_env_switch_soon(NULL);
        for (int i = 0; i < M.nenvs; i++) {
            cui_push_id_int(ui, i);
            bool cur = !strcmp(M.envs[i].id, M.env);
            const char *rt = M.envs[i].route;
            const char *how = !strncmp(rt, "direct:", 7) ? TR(env_route_direct) : !strncmp(rt, "npf:", 4) ? TR(env_route_platform) : TR(env_route_ssh);
            if (kit_menu_item(ui, M.envs[i].name, .checked = cur, .shortcut = how) && !cur) ui_env_switch_soon(M.envs[i].id);
            cui_pop_id(ui);
        }
        kit_menu_separator(ui);
        if (kit_menu_item(ui, TR(env_connect_new))) ui_env_open_connect();
    }
}


/* ---- the settings page "Devices & remote" › "Connections" (its second tab): the environments this computer reaches
 * and the platforms it keeps, managed: switch, rename, remove; a platform no environment is on forgotten. Both are this
 * computer's (its core's environments.json and remote/platforms/), the same whichever environment is current. ---- */
static struct {
    char editing[24];          /* the environment being renamed, "" none */
    char name[128];
    bool focus;
    char removing[24];         /* the environment asked about, "" none */
    bool remove_open;
} MG;

void ui_envs_test(const char *rename_id, const char *name, const char *remove_id) {   /* (self test) */
    if (rename_id) { yc_snprintf(MG.editing, sizeof MG.editing, "%s", rename_id); yc_snprintf(MG.name, sizeof MG.name, "%s", name ? name : ""); }
    if (remove_id) { yc_snprintf(MG.removing, sizeof MG.removing, "%s", remove_id); MG.remove_open = true; }
}

static void env_row(cui_ctx *ui, const struct ui_env *e) {
    char kind[160], addr[300], when[32] = "", desc[600];
    ui_env_route_text(e, kind, sizeof kind, addr, sizeof addr);
    if (e->last_at) { struct tm tm; yc_localtime((time_t)e->last_at, &tm); strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm); }
    if (when[0]) TRF(desc, sizeof desc, env_manage_desc, TS("kind", kind), TS("addr", addr), TS("when", when));
    else TRF(desc, sizeof desc, env_manage_desc_never, TS("kind", kind), TS("addr", addr));
    bool current = !strcmp(M.env, e->id);
    if (!strcmp(MG.editing, e->id)) {
        kit_setting_begin_ex(ui, "env", e->name, &(kit_setting_opts){ .description = desc });
        int f = 0;
        cui_box(ui, .width = CUI_PX(220)) { f = kit_input(ui, "env-name", MG.name, sizeof MG.name, .framed = true, .autofocus = MG.focus, .placeholder = TR(env_manage_name_hint)); }
        MG.focus = false;
        if (kit_button(ui, "env-name-no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) MG.editing[0] = 0;
        if ((kit_button(ui, "env-name-ok", TR(env_manage_save), KIT_BUTTON_PRIMARY, MG.name[0] != 0) || ((f & CUI_SUBMITTED) && MG.name[0]))) {
            ui_env_rename(e->id, MG.name);
            MG.editing[0] = 0;
        }
        kit_setting_end(ui);
        return;
    }
    kit_setting_begin_ex(ui, "env", e->name, &(kit_setting_opts){ .description = desc });
    if (current) kit_text(ui, TR(env_current), .small = true, .tone = KIT_TONE_DIM);
    else if (kit_link(ui, "env-go", TR(env_switch))) ui_env_switch_soon(e->id);
    if (kit_link(ui, "env-rename", TR(env_manage_rename))) {
        yc_snprintf(MG.editing, sizeof MG.editing, "%s", e->id);
        yc_snprintf(MG.name, sizeof MG.name, "%s", e->name);
        MG.focus = true;
    }
    if (kit_link(ui, "env-remove", TR(env_remove))) { yc_snprintf(MG.removing, sizeof MG.removing, "%s", e->id); MG.remove_open = true; }
    kit_setting_end(ui);
}

void ui_envs_page(cui_ctx *ui) {
    kit_section(ui, TR(env_manage_title)) {
        kit_section_note(ui, TR(env_manage_note));
        kit_setting_begin_ex(ui, "env-here", TR(env_this_computer), &(kit_setting_opts){ .description = TR(env_manage_here_desc) });
        if (!M.env[0]) kit_text(ui, TR(env_current), .small = true, .tone = KIT_TONE_DIM);
        else if (kit_link(ui, "env-here-go", TR(env_switch))) ui_env_switch_soon(NULL);
        kit_setting_end(ui);
        if (!M.nenvs) kit_setting_empty(ui, TR(env_manage_none));
        for (int i = 0; i < M.nenvs; i++) {   /* (YC_ENVS 64 at most) */
            cui_push_id_int(ui, i);
            env_row(ui, &M.envs[i]);
            cui_pop_id(ui);
        }
        kit_setting_begin_ex(ui, "env-add", TR(env_manage_add), &(kit_setting_opts){ .description = TR(env_manage_add_desc) });
        if (kit_button(ui, "env-add-go", TR(env_connect_new), KIT_BUTTON_NEUTRAL, true)) { ui_settings_close(); ui_env_open_connect(); }   /* (its dialog is the window's) */
        kit_setting_end(ui);
    }
    kit_section(ui, TR(env_platforms_title)) {
        kit_section_note(ui, TR(env_platforms_note));
        if (!M.nplatforms) kit_setting_empty(ui, TR(env_platforms_none));
        for (int i = 0; i < M.nplatforms; i++) {   /* (YC_PLATFORMS 8 at most) */
            const struct ui_platform *p = &M.platforms[i];
            int users = ui_env_platform_users(p->id);
            char fp[24], desc[300];
            if (strlen(p->id) == 16) yc_snprintf(fp, sizeof fp, "%.4s-%.4s-%.4s-%.4s", p->id, p->id + 4, p->id + 8, p->id + 12);
            else yc_snprintf(fp, sizeof fp, "%s", p->id);
            TRF(desc, sizeof desc, env_platform_desc, TS("fp", fp), TN("n", users));
            cui_push_id_int(ui, i);
            kit_setting_begin_ex(ui, "plat", p->name[0] ? p->name : fp, &(kit_setting_opts){ .description = desc });
            if (users) kit_text(ui, TR(env_platform_in_use), .small = true, .tone = KIT_TONE_DIM);
            else if (kit_link(ui, "plat-forget", TR(env_platform_forget))) ui_env_platform_forget(p->id);
            kit_setting_end(ui);
            cui_pop_id(ui);
        }
    }
    const struct ui_env *rm = MG.removing[0] ? ui_env_find(MG.removing) : NULL;
    if (MG.remove_open && !rm) MG.remove_open = false;
    if (rm) {
        char title[300];
        TRF(title, sizeof title, env_remove_title, TS("name", rm->name));
        kit_dialog(ui, title, &MG.remove_open, .width = 420, .description = !strcmp(M.env, rm->id) ? TR(env_remove_desc_current) : TR(env_remove_desc)) {
            kit_dialog_footer(ui) {
                if (kit_button(ui, "env-remove-no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) MG.remove_open = false;
                if (kit_button(ui, "env-remove-yes", TR(env_remove), KIT_BUTTON_DANGER, true)) { ui_env_remove(rm->id); MG.remove_open = false; }
            }
        }
        if (!MG.remove_open) MG.removing[0] = 0;
    }
}
