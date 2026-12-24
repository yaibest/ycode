/* The remote desktop's client side (docs/design/remote/desktop.md, plan 19 D4b): libyremote's control page (yr_desk,
 * yremote/ui/desk.h) in ycode's window. The current environment's core says whether its machine can be viewed
 * (RK_DESK); the sidebar's row opens it; a grant comes from that core (CMD_DESK_OPEN -> EV_DESK, over the
 * environment's own link) and the viewer engine connects with it to the machine's desk agent; the page covers the main
 * content (a split: over it, the content fading) until the person goes back: the x at its bar's end, or anything of the
 * content picked (a thread, a file: ui_desk_leave). One environment's sessions at a time:
 * switching the environment ends them.
 *
 * What the page needs of ycode is yr_desk_host's hooks here: the tab's title (the environment's name), a new grant
 * for a reopen or another display (renew), the resolutions chosen for its displays (a setting of this computer's), the keys (ycode's key hook asks yr_desk_key first). The engine's threads
 * hand pictures to the page through its mailbox (yb_wake_ui): no CUI off the UI thread. */
#include <ykit/kit.h>
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "ui/env.h"
#include "ui/lang/tr.h"
#include "client/res.h"
#include "proto/envroute.h"
#include "proto/link.h"
#include "proto/route.h"
#include "base/util.h"
#include "os/daemon.h"
#include "yremote/ui/desk.h"
#include "yremote/proto/grant.h"
#include "yremote/os/net.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef small
#undef small
#endif

#define DESK_AGAIN_AFTER 8.0      /* a session that was live, not back by itself in this time: a new grant (its first is used up) */
#define DESK_AGAIN_MAX 6          /* tried this often (10, 20, 40, 60, 60, 60 s apart), then left refused, with why */
#define DESK_AGAIN_FRESH 30.0     /* live this long: the count from none again */
#define DESK_ASK_S 25.0           /* a grant asked and not answered in this time: given up (the core answers in 20 s) */

static struct {
    bool inited;
    yr_desk d;
    yr_keymap keymap;
    bool page;                    /* the page shown (over the main content) */
    cui_rect area;                /* where it was laid out last */
    char env[24];                 /* the environment its sessions are of */
    /* the grant asked for, waiting: for a new session (slot -1) or a slot's renew */
    struct { bool on; uint32_t seq; int slot, display; bool relay, again; double at; } ask;   /* again: a dropped session's, by itself (again_check): no toast */
    struct { double down, next, live; int n; } back[YR_DESK_CONNS];   /* a dropped session's way back (again_check) */
    uint32_t seq;
    char why[160];                /* the last refusal, said once (a toast) */
    /* RK_DESK as last read: by its version */
    uint64_t ver;
    bool can, allow, running;
    char data_why[96];
    int nviewers;
    struct { char name[64]; unsigned grant; } viewers[8];   /* who views this machine now (RK_DESK of this computer's core) */
} U;

/* ---- what the current environment's core says ---- */

static bool env_npf(void) {   /* the current environment reached directly or through a platform (not SSH, not this one) */
    const struct ui_env *e = ui_env_now();
    if (!e) return false;
    char h[64];
    int port;
    uint8_t psk[32];
    char pid[17];
    unsigned long long num;
    bool ok = yc_route_direct(e->route, h, sizeof h, &port, psk) || yc_route_npf(e->route, pid, &num);
    memset(psk, 0, sizeof psk);
    return ok;
}

static void read_res(void) {
    static char res_env[24];   /* (versions are each core's own: another environment's first may have the same number) */
    if (strcmp(res_env, M.env)) {
        yb_snprintf(res_env, sizeof res_env, "%s", M.env);
        U.ver = 0;
        U.can = U.allow = U.running = false;
        U.nviewers = 0;
        U.data_why[0] = 0;
    }
    const ui_res *r = ui_res_use((yc_rkey){ RK_DESK, 0, 0, NULL }, YC_PRIO_BACKGROUND);
    if (!r->blob || r->ver == U.ver) return;
    U.ver = r->ver;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    U.can = yyjson_get_bool(yyjson_obj_get(o, "can"));
    U.allow = yyjson_get_bool(yyjson_obj_get(o, "allow"));
    U.running = yyjson_get_bool(yyjson_obj_get(o, "running"));
    const char *w = yyjson_get_str(yyjson_obj_get(o, "why"));
    yb_snprintf(U.data_why, sizeof U.data_why, "%s", w ? w : "");
    yyjson_val *vs = yyjson_obj_get(o, "viewers"), *v;
    size_t i, n;
    U.nviewers = 0;
    if (yyjson_is_arr(vs)) yyjson_arr_foreach(vs, i, n, v) {
        if (U.nviewers == 8) break;
        const char *nm = yyjson_get_str(yyjson_obj_get(v, "name"));
        yb_snprintf(U.viewers[U.nviewers].name, sizeof U.viewers[0].name, "%s", nm ? nm : "");
        U.viewers[U.nviewers++].grant = (unsigned)yyjson_get_uint(yyjson_obj_get(v, "grant"));
    }
    yyjson_doc_free(d);
}

bool ui_desk_shown(void) { return U.inited && U.page && yr_desk_count(&U.d) > 0; }

/* the section shows (the environment is a remote one this computer reaches by libnpf, its core knows RK_DESK) */
static bool section_on(void) { return M.env[0] && env_npf() && U.ver > 0; }

/* why it cannot be opened now ("" it can) */
static const char *blocked(void) {
    if (!U.can) return TR(desk_os);
    if (!U.allow) return TR(desk_off);
    if (!U.running) return U.data_why[0] ? TR(desk_failed) : TR(desk_starting);
    return "";
}

/* ---- the grant ---- */

static void ask_grant(int slot, int display, bool relay) {
    if (U.ask.on) return;
    yc_msg *m = yc_msg_new(CMD_DESK_OPEN);
    m->seq = ++U.seq;
    m->s1 = yb_strdup("");   /* (any key: the token is handed over this environment's own encrypted link, once, 60 s) */
    m->i2 = M.core.scope == YC_SCOPE_VIEW ? 1 : 63;
    char me[128];
    yr_host_name(me, sizeof me);
    m->s2 = yb_strdup(me);
    yc_core_send(m);
    U.ask.on = true;
    U.ask.seq = m->seq;
    U.ask.slot = slot;
    U.ask.display = display;
    U.ask.relay = relay;
    U.ask.again = false;
    U.ask.at = yb_now();
}

/* A session that was live and dropped (a network change, the machine asleep, its agent started again): the engine's own
 * reconnecting cannot get in, its grant was taken once. While the environment's link is up a new one is asked for by
 * itself; the last picture stays meanwhile. Ended by that machine (CLOSED) or refused for another reason: left so */
static double again_check(void) {   /* -> the next look, seconds from now (0 none) */
    double now = yb_now(), soon = 0;
    for (int i = 0; i < YR_DESK_CONNS; i++) {
        yr_desk_conn *c = &U.d.conns[i];
        if (!c->used || !c->was_live || c->state == YR_VS_CLOSED) { memset(&U.back[i], 0, sizeof U.back[i]); continue; }
        if (c->state == YR_VS_LIVE) {
            U.back[i].down = 0;
            if (!U.back[i].live) U.back[i].live = now;
            if (now - U.back[i].live > DESK_AGAIN_FRESH) U.back[i].n = 0;
            continue;
        }
        U.back[i].live = 0;
        if (c->state == YR_VS_REFUSED) {
            if (strcmp(c->why, "grant")) continue;
            c->state = YR_VS_CONNECTING;   /* (its used-up grant: "reconnecting" on the page, the new one asked at once) */
            U.back[i].down = now - DESK_AGAIN_AFTER;
        }
        if (!U.back[i].down) U.back[i].down = now;
        double due = U.back[i].down + DESK_AGAIN_AFTER;
        if (due < U.back[i].next) due = U.back[i].next;
        if (U.back[i].n >= DESK_AGAIN_MAX) {
            if (due <= now) { c->state = YR_VS_REFUSED; yb_snprintf(c->why, sizeof c->why, "%s", TR(desk_no_way)); }
        } else if (due <= now && !U.ask.on && yc_link_state() == YC_LINK_UP) {
            ask_grant(i, -1, c->relayed);
            U.ask.again = true;
            double wait = 10.0 * (double)(1 << (U.back[i].n < 3 ? U.back[i].n : 3));
            U.back[i].next = now + (wait > 60 ? 60 : wait);
            U.back[i].n++;
            if (getenv("YCODE_TRACE_DESK")) fprintf(stderr, "trace: desk slot %d dropped: a new grant asked (%d)\n", i, U.back[i].n);
        }
        double left = due > now ? due - now : 1.0;
        if (!soon || left < soon) soon = left;
    }
    return soon;
}

/* EV_DESK (model.c): the grant, or why not */
void ui_desk_event(const yc_msg *m) {
    if (!U.inited || !U.ask.on || (uint32_t)m->seq != U.ask.seq) return;
    U.ask.on = false;
    int slot = U.ask.slot;
    if (U.ask.again && (m->i1 != 1 || !m->s1)) return;   /* (asked again later: again_check) */
    if (m->i1 != 1 || !m->s1) {
        yb_snprintf(U.why, sizeof U.why, "%s", m->s2 ? yc_tr_core_rot(m->s2) : TR(desk_no_way));
        if (slot >= 0 && U.d.conns[slot].used) { U.d.conns[slot].state = YR_VS_REFUSED; yb_snprintf(U.d.conns[slot].why, sizeof U.d.conns[slot].why, "%s", U.why); }
        return;
    }
    yr_ggive g;
    if (yr_gmsg_parse(m->s1, strlen(m->s1), NULL, &g, NULL) != YR_GMSG_GIVE || !g.ok) { yb_snprintf(U.why, sizeof U.why, "%s", TR(desk_no_way)); return; }
    const struct ui_env *e = ui_env_now();
    yr_viewer_cfg vc;
    memset(&vc, 0, sizeof vc);
    char token[65];
    for (int i = 0; i < 32; i++) yb_snprintf(token + 2 * i, 3, "%02x", g.token[i]);
    vc.grant = token;
    vc.want = g.perms;
    vc.play_audio = true;
    char me[128];
    yr_host_name(me, sizeof me);
    vc.name = me;
    char *data = yb_data_dir(), *dir = yb_printf("%s/desk/viewer-%s%s", data, e ? e->id : "x", slot >= 0 ? "-r" : "");
    vc.node.data_dir = dir;
    vc.node.app_name = "ycode";
    vc.node.relays_only = getenv("YREMOTE_RELAYS_ONLY") != NULL || U.ask.relay;
    char host[256] = "", pid[17] = "";
    int port = 0;
    uint8_t psk[32];
    unsigned long long num = 0;
    bool ok = false;
    if (e && g.number && g.code[0] && yc_route_npf(e->route, pid, &num)) {   /* through the platform this environment is on */
        for (int i = 0; i < M.nplatforms; i++)
            if (!strcmp(M.platforms[i].id, pid) && M.platforms[i].config) {
                vc.node.platform_json = M.platforms[i].config;
                vc.node.platform_len = strlen(M.platforms[i].config);
                vc.number = g.number;
                vc.password = g.code;
                ok = true;
            }
    }
    if (!ok && e && g.has_psk && g.port && yc_route_direct(e->route, host, sizeof host, &port, psk)) {   /* direct: the same address */
        vc.direct_host = host;
        vc.direct_port = g.port;
        vc.psk = g.psk;
        ok = true;
    }
    if (!ok && e && g.has_psk && g.port && e->direct[0]) {   /* a platform environment's offline direct addresses ("a,b|port|key") */
        yb_snprintf(host, sizeof host, "%.*s", (int)strcspn(e->direct, ",|"), e->direct);
        vc.direct_host = host;
        vc.direct_port = g.port;
        vc.psk = g.psk;
        ok = host[0] != 0;
    }
    if (getenv("YCODE_TRACE_DESK"))
        fprintf(stderr, "trace: desk grant slot=%d number=%llu code=%d direct=%s:%u ok=%d\n", slot, (unsigned long long)vc.number, vc.password != NULL,
                vc.direct_host ? vc.direct_host : "-", vc.direct_port, ok);
    if (!ok) yb_snprintf(U.why, sizeof U.why, "%s", TR(desk_no_way));
    else if (slot >= 0 && U.d.conns[slot].used) yr_desk_reopen_with(&U.d, slot, &vc, U.ask.display, U.ask.relay);
    else if (yr_desk_open(&U.d, &vc, e ? e->name : "", e ? e->id : "") >= 0) {
        yb_snprintf(U.env, sizeof U.env, "%s", M.env);
        U.page = true;
    }
    memset(token, 0, sizeof token);
    memset(psk, 0, sizeof psk);
    memset(&g, 0, sizeof g);
    free(dir);
    free(data);
}

/* ---- the desk's hooks ---- */

static void h_title(void *u, const yr_desk_conn *c, char *out, size_t cap) {
    (void)u;
    const struct ui_env *e = ui_env_find(c->target);
    yb_snprintf(out, cap, "%s", e && e->name[0] ? e->name : c->name);
}
static void h_renew(void *u, int slot, int display, bool relay) { (void)u; ask_grant(slot, display, relay); }
static void h_front(void *u, int slot) { (void)u; (void)slot; U.page = true; }
static void h_leave(void *u) { (void)u; U.page = false; }
static void h_dmodes_load(void *u, char *out, size_t cap) { (void)u; const char *s = ui_pref_desk_modes(); if (strlen(s) < cap) strcpy(out, s); }
static void h_dmodes_save(void *u, const char *json) { (void)u; ui_pref_set_desk_modes(json); }
static void h_closed(void *u, int slot) { (void)u; (void)slot; if (!yr_desk_count(&U.d)) U.page = false; }

void ui_desk_init(cui_app *app) {
    if (U.inited) return;
    yr_keymap_init(&U.keymap);
    U.keymap.preset = 1;   /* (YR_KM_AUTO: the Mac's Command and the PC's Control swapped as the two systems need) */
    yr_desk_host h;
    memset(&h, 0, sizeof h);
    h.version = YR_DESK_HOST_VERSION;
    h.app = app;
    h.features = YR_DESK_F_ALL;
    h.keymap = &U.keymap;
    h.sidebar = &M.sidebar_shown;
    h.title = h_title;
    h.renew = h_renew;
    h.front_changed = h_front;
    h.closed = h_closed;
    h.leave = h_leave;
    h.dmodes_load = h_dmodes_load;
    h.dmodes_save = h_dmodes_save;
    static char clip_dir[1100];
    char *data = yb_data_dir();
    yb_snprintf(clip_dir, sizeof clip_dir, "%s/desk", data);
    free(data);
    h.clip_dir = clip_dir;
    yr_desk_init(&U.d, &h);
    U.inited = true;
}

void ui_desk_quit(void) { if (U.inited) yr_desk_free(&U.d); U.inited = false; }

bool ui_desk_key(int code, bool down, int mods) { return U.inited && U.page && yr_desk_key(&U.d, code, down, mods); }

/* each frame, before the window is built: the environment changed (its sessions end), what the core says */
void ui_desk_frame_begin(void) {
    if (!U.inited) return;
    if (yr_desk_count(&U.d) && strcmp(U.env, M.env))
        for (int i = 0; i < YR_DESK_CONNS; i++) yr_desk_close(&U.d, i);
    if (U.ask.on && yb_now() - U.ask.at > DESK_ASK_S) { U.ask.on = false; if (!U.ask.again) yb_snprintf(U.why, sizeof U.why, "%s", TR(core_desk_timeout)); }
    read_res();
}

void ui_desk_frame_end(cui_ctx *ui) {
    if (!U.inited) return;
    yr_desk_frame(ui, &U.d);
    double look = again_check();
    if (look > 0) cui_request_wakeup(ui, look);
    if (U.why[0]) { kit_toast(ui, U.why, 2); U.why[0] = 0; }
}

void ui_desk_toggle(void) {   /* the shortcut and the command palette: the page and back, or open it */
    if (yr_desk_count(&U.d)) U.page = !U.page;
    else if (section_on() && !blocked()[0]) ask_grant(-1, -1, false);
}

void ui_desk_leave(void) { U.page = false; }   /* (its sessions kept; the split folds it away) */

bool ui_desk_can_toggle(void) { return yr_desk_count(&U.d) || (section_on() && !blocked()[0]); }

/* ---- the sidebar's row: opening it, or the session open (no title over them: the row says what it is) ---- */

static void rows(cui_ctx *ui) {
    if (yr_desk_count(&U.d)) {
        if (yr_desk_rows(ui, &U.d, "desk", U.page) && !U.page) U.page = true;
        return;
    }
    const char *why = blocked();
    const char *label = U.ask.on ? TR(desk_opening) : TR(desk_open);
    bool can = !why[0] && !U.ask.on;
    cui_push_id(ui, "desk-open-row");
    cui_box(ui, .width = CUI_FILL, .opacity = can ? 1.0f : 0.5f) {
        if (kit_nav_item(ui, "desk-open", label, CUI_ICON_MONITOR, false) && can) ask_grant(-1, -1, false);
    }
    if (why[0] && kit_hovering(ui, "desk-open")) kit_tooltip(ui, why, 0);
    cui_pop_id(ui);
}

void ui_desk_list(cui_ctx *ui) {
    const kit_stack_section s = { .shown_id = "desk-shown", .hidden = !section_on(), .gap_after = 6 };   /* (folds in and out with the environment) */
    if (!U.inited || !kit_stack_section_shown_begin(ui, &s)) return;
    cui_gap(ui, 6);
    cui_column(ui, .width = CUI_FILL, .pad_x = 8) rows(ui);   /* (in from the card's edges as the threads' rows are) */
    kit_stack_section_shown_end(ui, &s);
}

/* ---- the page: over the main content (ui/layout/presets.c: a split of it) ---- */

void ui_desk_split(cui_ctx *ui, kit_split_opts *o) {
    /* one above the other (a column, as the content's place was: a row let the content's own width push past the
     * card, C's panel cut at its right), the page coming down over the content as it fades; the column's height is the
     * main card's above the terminal (chrome.c) */
    float k = kit_fold_progress(ui, "desk-page-fold", ui_desk_shown());
    float total = ui_main_card_h > 0 ? ui_main_card_h : cui_viewport_size(ui).y;
    *o = (kit_split_opts){ .box = { .id = "desk-switch", .width = CUI_FILL, .height = CUI_FILL }, .vertical = true, .sized_first = true,
                          .total = total, .size = total, .k = k, .over = true, .side = { .id = "desk-page", .bg = kit_c(kit_pal()->editor_bg), .radius = KIT_RADIUS_CARD },
                          .other = { .id = "desk-content" }, .other_fill = true };
}

/* the card's corners over the page: what it draws to its edges (the bar's line, the dark stage, the picture itself) is
 * clipped to a rectangle, so the window's color is put back outside the rounded outline: a border around it, its inner
 * edge that outline, all but the corners clipped away */
static void paint_corners(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    const float w = KIT_RADIUS_CARD;
    cui_draw_rect_border(ui, (cui_rect){ r.x - w, r.y - w, r.w + 2 * w, r.h + 2 * w }, CUI_CORNERS(KIT_RADIUS_CARD + w), CUI_RGBA(0),
                         cui_token_color(ui, CUI_TOKEN_BACKGROUND), w);
}

void ui_desk_page(cui_ctx *ui) {
    if (!U.inited || !yr_desk_count(&U.d)) return;
    /* its own area, as last laid out (a FILL box here: the split's sized part, the column's height): the page is built
     * to that size, never past it (a picture taller than its place pushed the status bar out) */
    cui_id aid = cui_make_id(ui, "desk-area");
    cui_rect laid = cui_get_rect(ui, aid);
    U.area = laid;
    float w = laid.w > 0 ? laid.w : ui_main_width(ui);
    float h = ui_main_card_h > 0 ? ui_main_card_h : 400;   /* (the column's, not this box's: it would grow to its content) */
    if (getenv("YCODE_TRACE_DESK")) { static double t; if (yb_now() - t > 0.5) { t = yb_now(); fprintf(stderr, "trace: desk area %.0fx%.0f page %.0fx%.0f\n", laid.w, laid.h, w, h); } }
    cui_box(ui, .id = "desk-area", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(h), .clip = true) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) yr_desk_page(ui, &U.d, w, h, false);
        cui_canvas_ex(ui, "desk-corners", CUI_FILL, CUI_FILL, paint_corners, NULL, 0, &(cui_canvas_opts){ .no_input = true });
    }
    if (laid.w <= 0) cui_request_wakeup(ui, 0);   /* (the first frame: laid out once, the next one at its size) */
}

int ui_desk_count(void) { return U.inited ? yr_desk_count(&U.d) : 0; }

/* ---- this computer viewed (the status bar's item, its menu) ---- */

int ui_desk_viewers(void) { return U.inited && !M.env[0] ? U.nviewers : 0; }

void ui_desk_viewers_menu(cui_ctx *ui, const char *id, cui_rect anchor) {
    if (!kit_popover_begin_ex(ui, id, &(kit_popover_opts){ .placement = CUI_PLACE_TOP_END, .width = 300, .anchor = anchor })) return;
    kit_text(ui, TR(desk_viewed_title), .medium = true);
    for (int i = 0; i < U.nviewers; i++) {
        char line[160];
        yb_snprintf(line, sizeof line, "%s · %s", U.viewers[i].name[0] ? U.viewers[i].name : "?", U.viewers[i].grant & 2 ? TR(desk_viewer_control) : TR(desk_viewer_see));
        kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED);
    }
    if (kit_button(ui, "desk-drop-all", TR(desk_drop_all), KIT_BUTTON_DANGER, true)) {
        yc_msg *m = yc_msg_new(CMD_DESK);
        m->i1 = YC_DESK_DROP;
        yc_home_send(m);
        cui_popover_close(ui, id);
    }
    kit_popover_end(ui);
}
/* self tests: the section shows and the desk can be opened; the session in front live with a picture shown */
bool ui_desk_test_ready(void) { return section_on() && !blocked()[0]; }
cui_rect ui_desk_test_area(void) { return U.area; }
int ui_desk_test_live(void) {
    if (!U.inited || U.d.front < 0 || !U.d.conns[U.d.front].used) return 0;
    const yr_desk_conn *c = &U.d.conns[U.d.front];
    return c->state == YR_VS_LIVE && c->view.shown > 0 ? (int)c->view.shown : 0;
}
