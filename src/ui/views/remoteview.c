/* The settings page "Devices & remote" (docs/design/remote/remote.md "主机": 设置页"设备与远程"): this computer as a
 * remote host -- on or off (its helper, libnpf's, started by the core), its direct listener, the key a device needs
 * (copied, never shown), the remote clients now -- and the devices that came to it remotely: their grade at most, revoke,
 * forget. Both are this computer's: they ask its own core (yc_home_send; RK_REMOTE, RK_DEVICES), shown only while this
 * computer is the current environment (another one's devices are that machine's to manage). Pairing through the
 * platform comes with plan 09 step 3. */
#include "base/util.h"
#include "proto/link.h"
#include "proto/route.h"
#include <ykit/kit.h>
#include "ui/lang/tr.h"
#include "ui/model.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>
#include <qrcodegen.h>

/* the share code's pairing link as a QR code (plan 09 "待做": a phone scans it): encoded once a link, the modules kept
 * here (the link is a secret: it goes when the next one comes or the page drops it); drawn black on white with the
 * standard quiet zone of 4 modules, dark runs as one rectangle each, whatever the theme (a scanner wants contrast) */
static struct { char text[512]; uint8_t code[qrcodegen_BUFFER_LEN_MAX]; bool ok; } QR;

static bool qr_for(const char *text) {
    if (!text || !*text || strlen(text) >= sizeof QR.text) return false;
    if (strcmp(QR.text, text)) {
        static uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
        yb_snprintf(QR.text, sizeof QR.text, "%s", text);
        QR.ok = qrcodegen_encodeText(text, tmp, QR.code, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true);
        memset(tmp, 0, sizeof tmp);
    }
    return QR.ok;
}

static void paint_qr(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    if (!QR.ok) return;
    int n = qrcodegen_getSize(QR.code), all = n + 8;
    float m = r.w < r.h ? r.w : r.h, cell = (float)(int)(m / (float)all);
    if (cell < 1) cell = m / (float)all;
    float x0 = r.x + (r.w - cell * (float)all) / 2, y0 = r.y + (r.h - cell * (float)all) / 2;
    cui_draw_rect(ui, (cui_rect){ x0, y0, cell * (float)all, cell * (float)all }, CUI_CORNERS(4), (cui_color){ 255, 255, 255, 255 });
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n;) {
            if (!qrcodegen_getModule(QR.code, x, y)) { x++; continue; }
            int e = x;
            while (e < n && qrcodegen_getModule(QR.code, e, y)) e++;
            cui_draw_rect(ui, (cui_rect){ x0 + cell * (float)(x + 4), y0 + cell * (float)(y + 4), cell * (float)(e - x), cell }, CUI_CORNERS(0), (cui_color){ 0, 0, 0, 255 });
            x = e;
        }
}

bool ui_remote_test_qr(const char *text, int *size) {   /* (self test, unit) */
    if (!qr_for(text)) return false;
    if (size) *size = qrcodegen_getSize(QR.code);
    return true;
}

static void home_cmd(int kind, int i1, int i2, const char *s1) {
    yc_msg *m = yc_msg_new(kind);
    m->i1 = i1;
    m->i2 = i2;
    m->s1 = s1 ? yb_strdup(s1) : NULL;
    yc_home_send(m);
}

/* plan 19 (docs/design/remote/desktop.md "被控端的界面"): this computer's remote desktop -- allowed or not (here only:
 * CMD_DESK is this machine's windows'), its agent's state, the system's permissions it needs, who views it now */
/* the State row's words: its node on the platform, and whose relays it uses (NULL: direct only) */
static const char *desk_way(yyjson_val *o) {
    const char *num = yyjson_get_str(yyjson_obj_get(o, "number")), *why = yyjson_get_str(yyjson_obj_get(o, "claim_why"));
    if (!num || !strcmp(num, "0")) return NULL;
    if (!yyjson_get_bool(yyjson_obj_get(o, "online"))) return TR(desk_way_offline);
    if (yyjson_get_bool(yyjson_obj_get(o, "in_account"))) return TR(desk_way_account);
    if (!yyjson_get_bool(yyjson_obj_get(o, "owned"))) return TR(desk_way_none);
    if (why && !strcmp(why, "unsupported_type")) return TR(desk_way_old);
    return why && *why ? TR(desk_way_failed) : TR(desk_way_joining);
}

static void desk_section(cui_ctx *ui) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_DESK, 0, 0, NULL }, YC_PRIO_VISIBLE);
    if (r->state == RS_ERROR && !r->blob) return;   /* (a build without the remote desktop: its core does not know it) */
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    bool allow = yyjson_get_bool(yyjson_obj_get(o, "allow")), can = yyjson_get_bool(yyjson_obj_get(o, "can"));
    bool running = yyjson_get_bool(yyjson_obj_get(o, "running")), host = yyjson_get_bool(yyjson_obj_get(o, "host"));
    bool service = yyjson_get_bool(yyjson_obj_get(o, "service")), service_can = yyjson_get_bool(yyjson_obj_get(o, "service_can"));
    bool admin_busy = yyjson_get_bool(yyjson_obj_get(o, "admin_busy"));
    const char *why = yyjson_get_str(yyjson_obj_get(o, "why"));
    yyjson_val *vs = yyjson_obj_get(o, "viewers");
    kit_section(ui, TR(desk_settings_title)) {
        if (!r->blob) kit_skeleton(ui, "desk-wait", 2, 34, 0, KIT_AT_ONCE(cui_time(ui)));
        else if (!can) kit_section_note(ui, TR(desk_os));
        else {
            kit_setting_begin_ex(ui, "desk-allow", TR(desk_allow), &(kit_setting_opts){ .description = TR(desk_allow_desc) });
            if (kit_switch(ui, "desk-allow-switch", allow)) home_cmd(CMD_DESK, YC_DESK_ALLOW, allow ? 0 : 1, NULL);
            kit_setting_end(ui);
            if (allow && !host) kit_section_note(ui, TR(desk_needs_host));
            else if (allow) {
                const char *st = running ? TR(desk_state_running) : why && *why ? TR(desk_failed) : TR(desk_starting);
                kit_setting_begin_ex(ui, "desk-state", TR(desk_state), &(kit_setting_opts){ .description = why && *why ? why : running ? desk_way(o) : NULL });
                kit_text(ui, st, .small = true, .tone = running ? KIT_TONE_MUTED : KIT_TONE_WARNING);
                kit_setting_end(ui);
#ifdef __APPLE__
                kit_setting_begin_ex(ui, "desk-perms", TR(desk_perms), &(kit_setting_opts){ .description = TR(desk_perms_desc) });
                if (kit_button(ui, "desk-perms-open", TR(desk_perms_open), KIT_BUTTON_NEUTRAL, true)) ui_settings_open(SET_PAGE_PERMISSIONS);
                kit_setting_end(ui);
#endif
            }
            if (service_can) {   /* Windows: the service mode (D6): the lock screen, UAC, an administrator's windows too */
                kit_setting_begin_ex(ui, "desk-service", TR(desk_service), &(kit_setting_opts){ .description = service ? TR(desk_service_on_desc) : TR(desk_service_desc) });
                if (kit_button(ui, "desk-service-btn", service ? TR(desk_service_uninstall) : TR(desk_service_install), service ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_PRIMARY, !admin_busy))
                    home_cmd(CMD_DESK, service ? YC_DESK_UNINSTALL : YC_DESK_INSTALL, 0, NULL);
                kit_setting_end(ui);
            }
            size_t i, n;
            yyjson_val *v;
            if (yyjson_arr_size(vs)) {
                kit_setting_begin_ex(ui, "desk-viewers", TR(desk_viewed_title), &(kit_setting_opts){ 0 });
                if (kit_button(ui, "desk-drop", TR(desk_drop_all), KIT_BUTTON_DANGER, true)) home_cmd(CMD_DESK, YC_DESK_DROP, 0, NULL);
                kit_setting_end(ui);
                yyjson_arr_foreach(vs, i, n, v) {
                    const char *nm = yyjson_get_str(yyjson_obj_get(v, "name"));
                    unsigned g = (unsigned)yyjson_get_uint(yyjson_obj_get(v, "grant"));
                    char line[160];
                    yb_snprintf(line, sizeof line, "%s · %s", nm && *nm ? nm : "?", g & 2 ? TR(desk_viewer_control) : TR(desk_viewer_see));
                    kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED);
                }
            }
        }
    }
    yyjson_doc_free(d);
}

void ui_remote_page(cui_ctx *ui) {
    if (M.env[0]) {   /* (the resources would be the remote core's: its devices are its own to manage) */
        kit_section(ui, TR(remote_host_title)) { kit_section_note(ui, TR(remote_only_here)); }
        return;
    }
    if (M.remote_key) {   /* CMD_REMOTE KEY answered (model.c): copied, not kept */
        cui_set_clipboard_text(ui, M.remote_key);
        memset(M.remote_key, 0, strlen(M.remote_key));
        free(M.remote_key);
        M.remote_key = NULL;
        kit_toast(ui, TR(remote_key_copied), 1);
    }
    const ui_res *r = ui_res_use((yc_rkey){ RK_REMOTE, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    bool on = yyjson_get_bool(yyjson_obj_get(o, "enabled")), running = yyjson_get_bool(yyjson_obj_get(o, "running"));
    bool process = yyjson_get_bool(yyjson_obj_get(o, "process"));
    int port = (int)yyjson_get_int(yyjson_obj_get(o, "port")), remotes = (int)yyjson_get_int(yyjson_obj_get(o, "remote"));
    const char *why = yyjson_get_str(yyjson_obj_get(o, "why"));
    kit_section(ui, TR(remote_host_title)) {
        kit_setting_begin_ex(ui, "remote-on", TR(remote_host_on), &(kit_setting_opts){ .description = TR(remote_host_on_desc) });
        if (r->blob && kit_switch(ui, "remote-on-switch", on)) home_cmd(CMD_REMOTE, on ? YC_REMOTE_DISABLE : YC_REMOTE_ENABLE, 0, NULL);
        kit_setting_end(ui);
        if (!r->blob) kit_skeleton(ui, "remote-wait", 2, 34, 0, KIT_AT_ONCE(cui_time(ui)));
        else {
            /* what devices call this computer (remote.name; "" the system's name, the placeholder): they take it when they
             * connect (EV_HELLO's name) unless the person named it there */
            static char name[256], sys[256];   /* (sys copied: the field paints it after this frame's JSON is freed) */
            static bool editing;
            const char *cur = ui_pref_text(PREF_TEXT_COMPUTER_NAME), *sn = yyjson_get_str(yyjson_obj_get(o, "system_name"));
            yb_snprintf(sys, sizeof sys, "%s", sn ? sn : "");
            if (!editing) yb_snprintf(name, sizeof name, "%s", cur);
            kit_setting_begin_ex(ui, "remote-name", TR(remote_name), &(kit_setting_opts){ .description = TR(remote_name_desc), .reset = cur[0] != 0 });
            cui_column(ui, .width = CUI_PX(260)) {
                int f = kit_input(ui, "remote-name-field", name, sizeof name, .framed = true, .placeholder = *sys ? sys : NULL);
                if (f & CUI_FOCUSED) editing = true;
                if ((f & CUI_SUBMITTED) || (f & CUI_BLURRED)) { editing = false; if (strcmp(name, cur)) ui_pref_set_text(PREF_TEXT_COMPUTER_NAME, name); }
            }
            if (kit_setting_end(ui)) { ui_pref_set_text(PREF_TEXT_COMPUTER_NAME, NULL); editing = false; }
            char st[200], p[16];
            if (!on) yb_snprintf(st, sizeof st, "%s", TR(remote_state_off));
            else if (why && *why) TRF(st, sizeof st, remote_state_gave_up, TS("why", why));
            else if (!process) yb_snprintf(st, sizeof st, "%s", TR(remote_state_inproc));
            else yb_snprintf(st, sizeof st, "%s", running ? TR(remote_state_running) : TR(remote_state_starting));
            kit_setting_begin_ex(ui, "remote-state", TR(remote_state), &(kit_setting_opts){ 0 });
            kit_text(ui, st, .small = true, .tone = KIT_TONE_MUTED);
            kit_setting_end(ui);
            yb_snprintf(p, sizeof p, "%d", port);
            kit_setting_begin_ex(ui, "remote-port", TR(remote_direct_port), &(kit_setting_opts){ .description = TR(remote_direct_port_desc) });
            kit_text(ui, p, .small = true, .tone = KIT_TONE_MUTED);
            kit_setting_end(ui);
            kit_setting_begin_ex(ui, "remote-key", TR(remote_direct_key), &(kit_setting_opts){ .description = TR(remote_direct_key_desc) });
            if (kit_button(ui, "remote-key-copy", TR(remote_key_copy), KIT_BUTTON_NEUTRAL, on)) home_cmd(CMD_REMOTE, YC_REMOTE_KEY, 0, NULL);
            kit_setting_end(ui);
            yyjson_val *pl = yyjson_obj_get(o, "platform");   /* the helper's status on its platform */
            static char plink[2048];
            static bool asked;
            if (yyjson_is_obj(pl)) {
                const char *pname = yyjson_get_str(yyjson_obj_get(pl, "name")), *num = yyjson_get_str(yyjson_obj_get(pl, "number"));
                const char *owner = yyjson_get_str(yyjson_obj_get(pl, "owner")), *err = yyjson_get_str(yyjson_obj_get(pl, "error"));
                bool online = yyjson_get_bool(yyjson_obj_get(pl, "online"));
                char desc[300];
                TRF(desc, sizeof desc, remote_platform_desc, TS("number", num && strcmp(num, "0") ? num : "\xe2\x80\xa6"),
                    TS("state", online ? TR(remote_platform_online) : TR(remote_platform_offline)),
                    TS("owner", owner && strcmp(owner, "0") ? TR(remote_platform_owned) : TR(remote_platform_no_owner)));
                kit_setting_begin_ex(ui, "remote-platform", pname ? pname : TR(remote_platform), &(kit_setting_opts){ .description = err && *err ? err : desc });
                if (kit_link(ui, "remote-platform-clear", TR(remote_platform_leave))) home_cmd(CMD_REMOTE, YC_REMOTE_PLATFORM, 0, NULL);
                kit_setting_end(ui);
                static char claim[64];
                if (!(owner && strcmp(owner, "0"))) {   /* in no account yet: the browser, or a claim code from the platform's page */
                    char wait[200];
                    if (M.remote_link_code) TRF(wait, sizeof wait, remote_link_waiting, TS("code", M.remote_link_code));
                    kit_setting_begin_ex(ui, "remote-link", TR(remote_claim), &(kit_setting_opts){ .description = M.remote_link_code ? wait : TR(remote_link_desc) });
                    if (kit_button(ui, "remote-link-go", TR(remote_link), KIT_BUTTON_PRIMARY, online)) home_cmd(CMD_REMOTE, YC_REMOTE_LINK, 0, NULL);
                    kit_setting_end(ui);
                    kit_setting_begin_ex(ui, "remote-claim", TR(remote_claim_code), &(kit_setting_opts){ 0 });
                    kit_input(ui, "remote-claim-code", claim, sizeof claim, .framed = true, .placeholder = "XXXX-XXXX-XXXX");
                    if (kit_button(ui, "remote-claim-use", TR(remote_claim_use), KIT_BUTTON_NEUTRAL, claim[0] != 0 && online)) { home_cmd(CMD_REMOTE, YC_REMOTE_CLAIM, 0, claim); claim[0] = 0; }
                    kit_setting_end(ui);
                }
                kit_setting_begin_ex(ui, "remote-share", TR(remote_share), &(kit_setting_opts){ .description = M.remote_share ? M.remote_share : M.remote_share_error ? M.remote_share_error : TR(remote_share_desc) });
                if (M.remote_share && kit_button(ui, "remote-share-copy", TR(remote_share_copy), KIT_BUTTON_NEUTRAL, true)) { cui_set_clipboard_text(ui, M.remote_share); kit_toast(ui, TR(remote_key_copied), 1); }
                if (kit_button(ui, "remote-share-new", asked && !M.remote_share && !M.remote_share_error ? TR(remote_share_waiting) : TR(remote_share_new), KIT_BUTTON_NEUTRAL, online)) {
                    yb_replace(&M.remote_share, NULL); yb_replace(&M.remote_share_error, NULL); asked = true;
                    home_cmd(CMD_REMOTE, YC_REMOTE_SHARE, 0, NULL);
                }
                kit_setting_end(ui);
                if (M.remote_share && qr_for(M.remote_share)) {   /* the same link, for a phone's camera */
                    kit_setting_begin_ex(ui, "remote-share-qr", TR(remote_share_qr), &(kit_setting_opts){ .description = TR(remote_share_qr_desc) });
                    cui_canvas(ui, "remote-share-qr-code", CUI_PX(176), CUI_PX(176), paint_qr, NULL, 0);
                    kit_setting_end(ui);
                }
            } else {
                kit_setting_begin_ex(ui, "remote-platform-add", TR(remote_platform), &(kit_setting_opts){ .description = TR(remote_platform_add_desc) });
                kit_text(ui, TR(remote_platform_none), .small = true, .tone = KIT_TONE_MUTED);
                kit_setting_end(ui);
                /* its address, link or config (views/platfield.c); the official one offered when the build has it */
                const char *use = NULL;
                cui_box(ui, .width = CUI_FILL, .pad_left = KIT_SETTING_INSET, .pad_right = KIT_SETTING_INSET - 6, .pad_bottom = 10) { use = ui_platform_field(ui, "remote-platform-link", plink, sizeof plink, true); }   /* (inset as a setting's row) */
                if (use) { home_cmd(CMD_REMOTE, YC_REMOTE_PLATFORM, 0, use); plink[0] = 0; }
            }
            char n[16];
            yb_snprintf(n, sizeof n, "%d", remotes);
            kit_setting_begin_ex(ui, "remote-now", TR(remote_clients_now), &(kit_setting_opts){ 0 });
            kit_text(ui, n, .small = true, .tone = KIT_TONE_MUTED);
            kit_setting_end(ui);
        }
    }
    /* the relay nodes as this host measured them (core/remote/hostprobe.c, each 10 minutes): on a platform only */
    yyjson_val *nodes = yyjson_obj_get(yyjson_obj_get(o, "nodes"), "nodes");
    if (r->blob && on && yyjson_is_obj(yyjson_obj_get(o, "platform"))) kit_section(ui, TR(remote_nodes)) {
        kit_setting_begin_ex(ui, "nodes-head", TR(remote_nodes_measured), &(kit_setting_opts){ .description = TR(remote_nodes_desc) });
        if (kit_button(ui, "nodes-again", TR(remote_nodes_again), KIT_BUTTON_NEUTRAL, true)) home_cmd(CMD_REMOTE, YC_REMOTE_PROBE, 0, NULL);
        kit_setting_end(ui);
        yyjson_val *nobj = yyjson_obj_get(o, "nodes");
        const char *pref = yyjson_get_str(yyjson_obj_get(nobj, "pref")), *pref_name = yyjson_get_str(yyjson_obj_get(nobj, "pref_name"));
        const char *pref_prev = yyjson_get_str(yyjson_obj_get(nobj, "pref_prev")), *pref_by = yyjson_get_str(yyjson_obj_get(nobj, "pref_by"));
        const char *pref_state = yyjson_get_str(yyjson_obj_get(nobj, "pref_state"));
        int64_t pref_at = yyjson_get_sint(yyjson_obj_get(nobj, "pref_at"));
        if (!pref) pref = "";
        if (yyjson_is_arr(nodes)) {   /* the account's choice: kept on the platform, every computer of it follows */
            kit_setting_begin_ex(ui, "nodes-pref", TR(remote_nodes_pref), &(kit_setting_opts){ .description = TR(remote_nodes_pref_desc) });
            kit_select_field(ui, "nodes-pref-pick", *pref ? (pref_name && *pref_name ? pref_name : pref) : TR(remote_nodes_auto)) {
                if (kit_menu_item(ui, TR(remote_nodes_auto), .checked = !*pref)) home_cmd(CMD_REMOTE, YC_REMOTE_RELAY, 0, "");
                size_t q, qmax;
                yyjson_val *qx;
                yyjson_arr_foreach(nodes, q, qmax, qx) {
                    const char *qid = yyjson_get_str(yyjson_obj_get(qx, "id")), *qn = yyjson_get_str(yyjson_obj_get(qx, "name"));
                    if (!qid || !yyjson_get_bool(yyjson_obj_get(qx, "in_plan"))) continue;
                    cui_push_id_int(ui, (int)q);
                    if (kit_menu_item(ui, qn && *qn ? qn : qid, .checked = !strcmp(pref, qid))) home_cmd(CMD_REMOTE, YC_REMOTE_RELAY, 0, qid);
                    cui_pop_id(ui);
                }
            }
            kit_setting_end(ui);
            if (*pref && pref_state && !strcmp(pref_state, "fallback")) {
                char w[200];
                TRF(w, sizeof w, remote_nodes_fallback, TS("name", pref_name && *pref_name ? pref_name : pref));
                kit_alert(ui, w, TR(remote_nodes_fallback_desc), KIT_TONE_WARNING);
            }
            /* changed by another computer or the web page in the last week: who, when, and back */
            const char *me = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(o, "platform"), "number"));
            char mine[48];
            yb_snprintf(mine, sizeof mine, "computer %s", me ? me : "");
            if (pref_at && pref_by && *pref_by && strcmp(pref_by, mine) && yb_now() - (double)pref_at < 7 * 86400) {
                char who[96], when[32], desc[300];
                if (!strcmp(pref_by, "web")) yb_snprintf(who, sizeof who, "%s", TR(remote_nodes_by_web));
                else TRF(who, sizeof who, remote_nodes_by_computer, TS("number", pref_by + (strncmp(pref_by, "computer ", 9) ? 0 : 9)));
                struct tm tm;
                yb_localtime((int64_t)pref_at, &tm);
                strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
                TRF(desc, sizeof desc, remote_nodes_changed, TS("who", who), TS("when", when), TS("name", *pref ? (pref_name && *pref_name ? pref_name : pref) : TR(remote_nodes_auto)));
                kit_setting_begin_ex(ui, "nodes-changed", TR(remote_nodes_changed_title), &(kit_setting_opts){ .description = desc });
                if (kit_link(ui, "nodes-undo", TR(remote_nodes_undo))) home_cmd(CMD_REMOTE, YC_REMOTE_RELAY, 0, pref_prev ? pref_prev : "");
                kit_setting_end(ui);
            }
        }
        if (!yyjson_is_arr(nodes)) kit_setting_empty(ui, TR(remote_nodes_waiting));
        else if (!yyjson_arr_size(nodes)) kit_setting_empty(ui, TR(remote_nodes_none));
        size_t k, kmax;
        yyjson_val *nx;
        yyjson_arr_foreach(nodes, k, kmax, nx) {   /* (64 at most: hostprobe.c YC_PROBE_NODES) */
            const char *nm = yyjson_get_str(yyjson_obj_get(nx, "name")), *rg = yyjson_get_str(yyjson_obj_get(nx, "region"));
            {   /* the region's name in the window's language (the platform's library), else the other, else its code */
                const char *en = yyjson_get_str(yyjson_obj_get(nx, "region_en")), *zh = yyjson_get_str(yyjson_obj_get(nx, "region_zh"));
                bool chinese = !strncmp(yc_tr_tag(yc_tr_locale()), "zh", 2);
                const char *first = chinese ? zh : en, *second = chinese ? en : zh;
                if (first && *first) rg = first; else if (second && *second) rg = second;
            }
            bool in_plan = yyjson_get_bool(yyjson_obj_get(nx, "in_plan")), online = yyjson_get_bool(yyjson_obj_get(nx, "online"));
            int rtt = (int)yyjson_get_int(yyjson_obj_get(nx, "rtt_ms")), loss = (int)yyjson_get_int(yyjson_obj_get(nx, "loss"));
            char desc[200], val[64], ms[16], ls[16];
            if (rg && *rg) TRF(desc, sizeof desc, remote_node_desc, TS("where", rg), TS("plan", in_plan ? TR(remote_node_in_plan) : TR(remote_node_not_in_plan)));
            else TRF(desc, sizeof desc, remote_node_desc_plain, TS("plan", in_plan ? TR(remote_node_in_plan) : TR(remote_node_not_in_plan)));
            yb_snprintf(ms, sizeof ms, rtt == 0 ? "<1" : "%d", rtt);
            yb_snprintf(ls, sizeof ls, "%d", loss);
            if (!online) yb_snprintf(val, sizeof val, "%s", TR(remote_node_offline));
            else if (rtt < 0) yb_snprintf(val, sizeof val, "%s", TR(remote_node_noanswer));
            else if (loss > 0) TRF(val, sizeof val, remote_node_loss, TS("ms", ms), TS("loss", ls));
            else TRF(val, sizeof val, remote_node_ms, TS("ms", ms));
            cui_push_id_int(ui, (int)k);
            kit_setting_begin_ex(ui, "node", nm && *nm ? nm : "?", &(kit_setting_opts){ .description = desc });
            kit_text(ui, val, .small = true, .tone = online && rtt >= 0 && in_plan ? KIT_TONE_TEXT : KIT_TONE_MUTED);
            kit_setting_end(ui);
            cui_pop_id(ui);
        }
    }
    yyjson_doc_free(d);

    desk_section(ui);
    const ui_res *dv = ui_res_use((yc_rkey){ RK_DEVICES, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *dd = dv->blob ? yyjson_read(dv->blob, dv->n, 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(dd), *x;
    size_t i, max;
    kit_section(ui, TR(remote_devices_title)) {
        if (!dv->blob) kit_skeleton(ui, "devices-wait", 3, 34, 0, KIT_AT_ONCE(cui_time(ui)));
        else if (!yyjson_arr_size(arr)) kit_setting_empty(ui, TR(remote_devices_none));
        yyjson_arr_foreach(arr, i, max, x) {
            const char *key = yyjson_get_str(yyjson_obj_get(x, "key")), *name = yyjson_get_str(yyjson_obj_get(x, "name")), *route = yyjson_get_str(yyjson_obj_get(x, "route"));
            int scope = (int)yyjson_get_int(yyjson_obj_get(x, "scope"));
            bool revoked = yyjson_get_bool(yyjson_obj_get(x, "revoked")), connected = yyjson_get_bool(yyjson_obj_get(x, "connected"));
            int64_t seen = yyjson_get_sint(yyjson_obj_get(x, "last_seen"));
            if (!key) continue;
            char when[32] = "", desc[200];
            if (seen) { struct tm tm; yb_localtime(seen, &tm); strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm); }
            TRF(desc, sizeof desc, remote_device_desc, TS("route", route ? route : "?"), TS("when", when), TS("state", revoked ? TR(remote_device_revoked) : connected ? TR(remote_device_connected) : ""));
            cui_push_id_int(ui, (int)i);
            kit_setting_begin_ex(ui, "device", name && *name ? name : key, &(kit_setting_opts){ .description = desc });
            if (!revoked) {
                const char *grade = scope == YC_SCOPE_VIEW ? TR(remote_grade_view) : TR(remote_grade_full);
                kit_select_field(ui, "grade", grade) {
                    if (kit_menu_item(ui, TR(remote_grade_full), .checked = scope != YC_SCOPE_VIEW)) home_cmd(CMD_DEVICE, YC_DEVICE_SCOPE, 0, key);
                    if (kit_menu_item(ui, TR(remote_grade_view), .checked = scope == YC_SCOPE_VIEW)) home_cmd(CMD_DEVICE, YC_DEVICE_SCOPE, YC_SCOPE_VIEW, key);
                }
                if (kit_link(ui, "revoke", TR(remote_device_revoke))) home_cmd(CMD_DEVICE, YC_DEVICE_REVOKE, 0, key);
            } else if (kit_link(ui, "forget", TR(remote_device_forget))) home_cmd(CMD_DEVICE, YC_DEVICE_FORGET, 0, key);
            kit_setting_end(ui);
            cui_pop_id(ui);
        }
    }
    yyjson_doc_free(dd);
}
