/* The bot page (docs/design/bot/page.md P2, P3): what a thread of a bot's home shows (C's page, A's focused pane): its
 * conversation, the header naming the bot (chat.c asks ui_bot_page_drawing), and beside it the bot's panel: Chats (its
 * main conversation first, side ones, what they sent out under them; a new topic; a new main conversation, asked
 * first), Activity (RK_BOT_ACTIVITY: runs, memory changes, work sent out), Memory, Automations and Settings (the
 * dialogs' bodies: botmemory.c, bots.c, roles.c). Narrower than BOT_NARROW the open panel covers the conversation.
 * The sidebar's bot rows (threadlist.c) open it with ui_bot_page_open. The records are the core's (EV_BOT, threads). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include <ykit/split.h>
#include "proto/link.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define BOT_PANEL_W 340.0f   /* the panel beside the conversation */
#define BOT_CONV_MIN 440.0f  /* the conversation's least (the composer's row of pickers; threadpage.c's PAGE_MIN) */
#define BOT_NARROW (BOT_CONV_MIN + BOT_PANEL_W + 1)   /* narrower: the open panel covers the conversation */
#define LIST_ROW 40.0f       /* a chat's or an activity's row */
#define CHATS_SHOWN 512      /* a home's threads listed; past them the oldest are left out (said) */
#define ACTIVITY_SHOWN 100   /* RK_BOT_ACTIVITY's most */
enum { TAB_CHATS, TAB_ACTIVITY, TAB_MEMORY, TAB_AUTOS, TAB_SETTINGS, BOT_TABS };

static struct {
    bool shut;               /* the panel closed (it opens with the page, unless it would cover the conversation) */
    bool fresh;              /* the page just opened: its panel's first state from the width */
    bool covering;           /* the panel covers the conversation now (a chat picked in it: closed, to show it) */
    int64_t last_bot;        /* the bot whose page was drawn last: another one (or the same come back to) is fresh */
    int tab;
    int64_t ask_new;         /* "start a new main conversation?" asked for this bot, 0 none */
    char ask_home[33];       /* "give it a home?" asked for this bot (its role's id) from the sidebar, "" none */
    char wait_home[33];      /* its home asked for: its page opened when it is there */
    bool bench_was;          /* P5a: the workbench was open the last frame drawn (closed since: the place is left empty) */
} BP;

static const ui_bot *drawing;   /* the bot whose page draws its conversation now (chat.c's header names it) */
const ui_bot *ui_bot_page_drawing(void) { return drawing; }

const ui_bot *ui_bot_page_bot(const ui_thread *t) {   /* the bot whose home t (or its draft) is in, NULL none */
    const ui_project *p = t ? model_project(t->project) : NULL;
    const ui_bot *b = p && p->bot ? model_bot(p->bot) : NULL;
    return b && b->project > 0 && ui_bot_shown(b) ? b : NULL;   /* (12-10: bots off, or a plain role's home: a thread as any) */
}

void ui_bot_page_open(int64_t id) {
    const ui_bot *b = model_bot(id);
    if (!b || b->project <= 0 || !model_project(b->project)) return;
    BP.shut = false;
    BP.fresh = true;
    M.current_project = b->project;
    ui_thread *h = b->home_thread ? model_thread(b->home_thread) : NULL;
    if (h) ui_select_thread(h->id);
    else ui_new_thread(b->project, false);   /* its draft: the first message makes its main conversation */
}

/* P5a: C's panel (the workbench: files, tabs, changes, the terminal) and the bot's panel take the same place: the
 * workbench open (its state the home's root's, session.c), the bot's panel is not shown */
static bool bench(void) { return ui_lay()->thread_page && M.panel_open; }

bool ui_bot_page_panel_open(void) { return !BP.shut && !bench(); }

static void show_panel(void) {   /* the bot's panel shown: the workbench (this root's) closed for it */
    BP.shut = false;
    if (bench()) { M.panel_open = false; M.panel_max = false; }
    BP.bench_was = false;   /* (closed for it: not "closed", which leaves the place empty) */
}

void ui_bot_page_toggle(void) {
    if (ui_bot_page_panel_open()) BP.shut = true;
    else show_panel();
}

static void paint_avatar(cui_ctx *ui, cui_rect r, void *user) { ui_role_avatar(ui, user, r.x + r.w / 2, r.y + r.h / 2, r.w - 2); }

static void avatar(cui_ctx *ui, const char *id, const ui_bot *b, float d) {
    const ui_role *r = b->role ? ui_role_find(b->role) : NULL;
    ui_role fallback;
    if (!r) {   /* (its role not here yet: its name's first character) */
        memset(&fallback, 0, sizeof fallback);
        yb_snprintf(fallback.id, sizeof fallback.id, "%lld", (long long)b->id);
        yb_snprintf(fallback.name, sizeof fallback.name, "%s", b->name ? b->name : "?");
        r = &fallback;
    }
    cui_canvas(ui, id, CUI_PX(d), CUI_PX(d), paint_avatar, r, sizeof *r);
}

/* chat.c's header on the bot page: the bot, which conversation this is, its next run, what waits for the owner */
void ui_bot_page_header(cui_ctx *ui, ui_thread *t, const ui_bot *b) {
    avatar(ui, "bp-avatar", b, 22);
    kit_text(ui, b->name ? b->name : "", .medium = true, .nowrap = true);
    /* P5b: the agent it runs on (its role's: the same as in its settings); its threads on it follow, those switched on
     * their own stay */
    const ui_agent *da = b->agent ? model_agent(b->agent) : NULL;
    if (b->role)
        kit_dropdown(ui, "bp-agent", .label = da ? da->name : TR(common_no_agent), .tip = TR(botpage_agent_tip), .placement = CUI_PLACE_BOTTOM_START, .width = 240) {
            kit_menu_label(ui, TR(botpage_agent_default));
            for (int i = 0; i < M.nagents; i++) {
                if (!M.agents[i].available) continue;
                cui_push_id_int(ui, i);
                bool on = da == &M.agents[i];
                if (kit_menu_item(ui, M.agents[i].name, .brand = M.agents[i].id, .checked = on, .shortcut = M.agents[i].detail) && !on) {
                    yc_msg *m = yc_msg_new(CMD_ROLE);
                    m->i1 = YC_ROLE_BOT_AGENT;
                    m->s1 = yb_strdup(b->role);
                    m->s2 = yb_strdup(M.agents[i].id);
                    yc_core_send(m);
                }
                cui_pop_id(ui);
            }
        }
    bool home = t && !t->is_draft && t->id == b->home_thread;
    bool first = t && t->is_draft && !b->home_thread;   /* its draft, with no main conversation yet: it will be */
    if (home || first) kit_text(ui, TR(botpage_main), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    else {
        kit_text(ui, t && t->is_draft ? TR(botpage_new_topic) : TR(botpage_side), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        if (b->home_thread && model_thread(b->home_thread) && kit_link(ui, "bp-back", TR(botpage_back_main))) ui_select_thread(b->home_thread);
    }
    cui_box(ui, .width = CUI_FILL) {}
    if (ui_bot_auto(b)) kit_text(ui, TR(bot_auto_badge), .small = true, .tone = KIT_TONE_ACCENT, .nowrap = true);   /* J51 */
    if (b->paused) kit_text(ui, TR(botpage_paused), .small = true, .tone = KIT_TONE_WARNING, .nowrap = true);
    else if (b->next_min > 0) {
        char when[32], s[64];
        struct tm tm;
        yb_localtime(b->next_min * 60, &tm);
        strftime(when, sizeof when, "%H:%M", &tm);
        TRF(s, sizeof s, botpage_next, TS("time", when));
        kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    }
    int wait = b->waiting + b->mem_pending;
    if (wait) {
        char s[48];
        TRF(s, sizeof s, botpage_waiting_n, TN("n", wait));
        if (kit_link(ui, "bp-wait", s)) { show_panel(); BP.tab = b->mem_pending && !b->waiting ? TAB_MEMORY : TAB_CHATS; }
    }
}

/* ---- a list's row: a dot (working, waiting), its title faded at its end, a note at the right ---- */
typedef struct { char title[160], right[64]; bool selected, hovered, running, waiting, home; int indent; } row_paint;

static void paint_row(cui_ctx *ui, cui_rect row, void *user) {
    const row_paint *r = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, r->selected, false, r->hovered);
    kit_color under = r->selected || r->hovered ? kit_item_color(r->selected, false, r->hovered) : p->editor_bg;
    float x = row.x + 18 + (float)r->indent * KIT_CHILD_INDENT, cy = row.y + row.h / 2;
    if (r->running || r->waiting) cui_draw_circle(ui, (cui_vec2){ x, cy }, 3.5f, kit_c(r->waiting ? p->warning : p->accent));
    x += 12;
    float rw = r->right[0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->right, -1).width : 0;
    float right = row.x + row.w - 18 - (rw > 0 ? rw + 10 : 0);
    cui_font f = r->home ? CUI_FONT_MEDIUM : CUI_FONT_BODY;
    float tw = cui_measure_text(ui, f, KIT_FONT, r->title, -1).width;
    if (right > x) {
        cui_push_clip(ui, (cui_rect){ x, row.y, right - x, row.h });
        cui_draw_text(ui, f, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, f, KIT_FONT, row.y, row.h) }, kit_c(p->text), r->title, -1);
        cui_pop_clip(ui);
        if (tw > right - x) kit_paint_fade_edge(ui, row, right, 20, under);
    }
    if (rw > 0)
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ row.x + row.w - 18 - rw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) },
                      kit_c(p->text_dim), r->right, -1);
}

static bool list_row(cui_ctx *ui, row_paint *rp) {   /* true when clicked */
    rp->hovered = kit_hovering(ui, "row");
    return kit_painted(ui, "row", CUI_FILL, CUI_PX(LIST_ROW), paint_row, rp, sizeof *rp).clicked;
}

/* ---- Chats ---- */
static struct { ui_thread *t; int indent; } chats[CHATS_SHOWN];
static int nchats, chats_more;

static bool in_home(const ui_thread *t, const ui_bot *b) { return t->project == b->project && !t->parent; }

static void gather(const ui_bot *b) {   /* the main conversation, then the others newest first; what each sent out under it */
    nchats = chats_more = 0;
    ui_thread *home = b->home_thread ? model_thread(b->home_thread) : NULL;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < M.nthreads; i++) {
            ui_thread *t = M.threads[i];
            if (!in_home(t, b) || (pass == 0) != (t == home)) continue;
            ui_thread *up = t->driven ? model_thread(t->driven) : t->origin ? model_thread(t->origin) : NULL;
            if (up && in_home(up, b)) continue;   /* (under the one that sent it) */
            if (nchats == CHATS_SHOWN) { chats_more++; continue; }
            chats[nchats].t = t;
            chats[nchats++].indent = 0;
            for (int k = 0; k < M.nthreads; k++) {
                ui_thread *c = M.threads[k];
                if (c == t || !in_home(c, b) || (c->driven != t->id && c->origin != t->id)) continue;
                if (nchats == CHATS_SHOWN) { chats_more++; continue; }
                chats[nchats].t = c;
                chats[nchats++].indent = 1;
            }
        }
}

static void chats_tab(cui_ctx *ui, const ui_bot *b, float h) {
    cui_row(ui, .width = CUI_FILL, .pad_x = 12, .pad_y = 8, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* (outside the list: always in view) */
        if (kit_button(ui, "bp-topic", TR(botpage_new_topic), KIT_BUTTON_NEUTRAL, true)) ui_new_thread(b->project, false);
        ui_thread *home = b->home_thread ? model_thread(b->home_thread) : NULL;
        if (home && kit_button(ui, "bp-new-main", TR(botpage_new_main), KIT_BUTTON_GHOST, !ui_thread_busy(home))) BP.ask_new = b->id;
    }
    gather(b);
    if (!nchats) { cui_box(ui, .width = CUI_FILL, .pad_x = 18) { kit_text(ui, TR(botpage_no_chats), .small = true, .tone = KIT_TONE_DIM, .fill = true); } return; }
    time_t now = time(NULL);
    float lh = (float)nchats * LIST_ROW, room = h - 52 - (chats_more ? 24 : 0);
    if (lh > room) lh = room > LIST_ROW ? room : LIST_ROW;
    int first = 0, last = 0;
    cui_virtual_list(ui, "bp-chats", nchats, LIST_ROW, CUI_PX(lh), &first, &last) {
        for (int k = first; k < last; k++) {
            ui_thread *t = chats[k].t;
            cui_push_id_int(ui, (int)t->id);
            row_paint rp;
            memset(&rp, 0, sizeof rp);
            bool home = t->id == b->home_thread;
            if (home) yb_snprintf(rp.title, sizeof rp.title, "%s", TR(botpage_main));
            else yb_snprintf(rp.title, sizeof rp.title, "%s", t->title ? t->title : TR(common_thread));
            rp.home = home;
            rp.indent = chats[k].indent;
            rp.selected = M.selected == t->id;
            rp.waiting = t->pending > 0;
            rp.running = ui_thread_busy(t);
            ui_ago(t->updated, now, rp.right, sizeof rp.right);
            if (list_row(ui, &rp)) { ui_select_thread(t->id); if (BP.covering) BP.shut = true; }   /* (covering: put away, the conversation shown) */
            cui_pop_id(ui);
        }
    }
    if (chats_more) { char s[64]; TRF(s, sizeof s, botpage_more_chats, TN("n", chats_more)); cui_box(ui, .width = CUI_FILL, .pad_x = 18) { kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM); } }
}

/* ---- Activity: RK_BOT_ACTIVITY, decoded again when its version changes ---- */
typedef struct { int64_t at, thread; int kind, status, added, removed; char title[120]; } act_row;
static struct { int64_t bot; uint64_t ver; act_row a[ACTIVITY_SHOWN]; int n; } AC;

static void activity_decode(int64_t bot, const ui_res *r) {
    if (AC.bot != bot) { memset(&AC, 0, sizeof AC); AC.bot = bot; }
    if (!r->blob || r->ver == AC.ver) return;
    AC.ver = r->ver;
    AC.n = 0;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        if (AC.n == ACTIVITY_SHOWN) break;
        act_row *a = &AC.a[AC.n++];
        a->at = yyjson_get_sint(yyjson_obj_get(o, "at"));
        a->kind = (int)yyjson_get_int(yyjson_obj_get(o, "kind"));
        a->status = (int)yyjson_get_int(yyjson_obj_get(o, "status"));
        a->thread = yyjson_get_sint(yyjson_obj_get(o, "thread"));
        a->added = (int)yyjson_get_int(yyjson_obj_get(o, "added"));
        a->removed = (int)yyjson_get_int(yyjson_obj_get(o, "removed"));
        const char *t = yyjson_get_str(yyjson_obj_get(o, "title"));
        yb_snprintf(a->title, sizeof a->title, "%s", t ? t : "");
    }
    yyjson_doc_free(d);
}

static void activity_tab(cui_ctx *ui, const ui_bot *b, float h) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_ACTIVITY, b->id, 0, NULL }, YC_PRIO_VISIBLE);
    activity_decode(b->id, r);
    if (!r->blob && !AC.n) { cui_box(ui, .width = CUI_FILL, .pad = 12) { kit_skeleton(ui, "bp-act-wait", 5, LIST_ROW, 0, KIT_AT_ONCE(cui_time(ui))); } return; }
    if (!AC.n) { cui_box(ui, .width = CUI_FILL, .pad = 18) { kit_text(ui, TR(botpage_no_activity), .small = true, .tone = KIT_TONE_DIM, .fill = true); } return; }
    float lh = (float)AC.n * LIST_ROW;
    if (lh > h - 8) lh = h - 8 > LIST_ROW ? h - 8 : LIST_ROW;
    int first = 0, last = 0;
    cui_virtual_list(ui, "bp-activity", AC.n, LIST_ROW, CUI_PX(lh), &first, &last) {
        for (int k = first; k < last; k++) {
            act_row *a = &AC.a[k];
            cui_push_id_int(ui, k);
            row_paint rp;
            memset(&rp, 0, sizeof rp);
            char when[24];
            struct tm tm;
            yb_localtime(a->at, &tm);
            strftime(when, sizeof when, "%m-%d %H:%M", &tm);
            const char *what = a->kind == 0 ? ui_bot_run_status_text(a->status) : a->kind == 1 ? TR(botpage_act_memory) : TR(botpage_act_sent);
            yb_snprintf(rp.title, sizeof rp.title, "%s \xc2\xb7 %s", what, a->title[0] ? a->title : "\xe2\x80\x94");
            if (a->kind == 1) yb_snprintf(rp.right, sizeof rp.right, "+%d \xe2\x88\x92%d \xc2\xb7 %s", a->added, a->removed, when);
            else yb_snprintf(rp.right, sizeof rp.right, "%s", when);
            rp.running = a->kind == 0 && a->status == YC_BOTRUN_RUNNING;
            rp.selected = a->thread > 0 && M.selected == a->thread;
            if (list_row(ui, &rp)) {
                if (a->kind == 1) BP.tab = TAB_MEMORY;
                else if (a->thread > 0 && model_thread(a->thread)) { ui_select_thread(a->thread); if (BP.covering) BP.shut = true; }
            }
            cui_pop_id(ui);
        }
    }
}

/* ---- the panel ---- */
static int drawn_tab = -1;   /* self test: the tab drawn last */
static float test_scroll = -1;   /* self test: the tab's scroll moved there (a few frames: laid out first) */
static int test_scroll_frames;
void ui_bot_page_test_scroll(float y) { test_scroll = y; test_scroll_frames = 20; }
int ui_bot_page_test_tab(int set) { if (set >= 0) BP.tab = set; return drawn_tab; }

static void panel(cui_ctx *ui, const ui_bot *b) {
    const char *tabs[BOT_TABS] = { TR(botpage_tab_chats), TR(botpage_tab_activity), TR(botpage_tab_memory), TR(botpage_tab_autos), TR(botpage_tab_settings) };
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .pad_left = 10, .pad_right = 8, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_FILL) { kit_segmented_in(ui, "bp-tabs", tabs, BOT_TABS, &BP.tab, BOT_PANEL_W - 10 - 8 - 8 - KIT_BUTTON); }
        if (ui_icon_button(ui, "bp-close", ICON_CLOSE, KIT_BUTTON, TR(panel_close))) BP.shut = true;
    }
    kit_separator(ui);
    drawn_tab = BP.tab;
    float h = cui_get_rect(ui, cui_make_id(ui, "bp-body")).h;
    if (h <= 0) h = cui_viewport_size(ui).y - KIT_TOP_BAR * 2 - KIT_STATUS;
    /* a tab switched to fades in (the segments above slide): each its own ease, the shown one's opacity */
    float seen = 1;
    for (int i = 0; i < BOT_TABS; i++) {
        char id[16];
        yb_snprintf(id, sizeof id, "bp-tab-%d", i);
        float k = kit_ease_progress(ui, id, BP.tab == i);
        if (i == BP.tab) seen = k;
    }
    cui_column(ui, .id = "bp-body", .width = CUI_FILL, .height = CUI_FILL, .clip = true, .opacity = 0.35f + 0.65f * seen) {
        if (BP.tab == TAB_CHATS) chats_tab(ui, b, h);
        else if (BP.tab == TAB_ACTIVITY) activity_tab(ui, b, h);
        else cui_scroll(ui, .id = "bp-scroll", .width = CUI_FILL, .height = CUI_FILL) {
            if (test_scroll >= 0 && test_scroll_frames-- > 0) cui_scroll_jump(ui, "bp-scroll", test_scroll);
            cui_column(ui, .width = CUI_FILL, .pad = 14, .gap = 10) {
                if (BP.tab == TAB_MEMORY) ui_bot_memory_panel(ui, b->id);
                else if (BP.tab == TAB_AUTOS) ui_bot_automations_panel(ui, b->id);
                else if (b->role) ui_role_panel(ui, b->role);
            }
        }
    }
}

static void ask_home_new(const ui_bot *b) {
    yc_msg *m = yc_msg_new(CMD_BOT_HOME_NEW);
    m->ver = (uint64_t)b->id;
    yc_core_send(m);
}

static void new_main(const ui_bot *b) {
    ask_home_new(b);
    ui_new_thread(b->project, false);   /* its draft: the next main conversation once its pointer is cleared */
}

/* "/clear" typed in a bot's main conversation: a new main one, asked for in so many words so no "are you sure?" (the
 * button's). Running: asked all the same, the core refusing it says why (core-bot-home-busy), and it stays on this one.
 * False: t is not a main conversation */
bool ui_bot_page_clear(ui_thread *t) {
    const ui_bot *b = ui_bot_page_bot(t);
    if (!b || t->is_draft || b->home_thread != t->id) return false;
    if (t->status == TH_RUNNING || t->status == TH_STARTING) ask_home_new(b);
    else new_main(b);
    return true;
}

static void ask_new(cui_ctx *ui) {   /* "start a new main conversation?" */
    const ui_bot *b = BP.ask_new ? model_bot(BP.ask_new) : NULL;
    if (!b) { BP.ask_new = 0; return; }
    bool open = true;
    char title[160];
    TRF(title, sizeof title, botpage_new_main_title, TS("name", b->name ? b->name : ""));
    kit_dialog(ui, title, &open, .width = 460, .description = TR(botpage_new_main_desc)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) open = false;
            if (kit_button(ui, "New", TR(botpage_new_main), KIT_BUTTON_PRIMARY, true)) {
                new_main(b);
                open = false;
            }
        }
    }
    if (!open) BP.ask_new = 0;
}

/* a bot with no home yet, picked in the sidebar: "give it a home?" (its own conversations, memory, automations) */
void ui_bot_page_ask_home(const char *role_id) { yb_snprintf(BP.ask_home, sizeof BP.ask_home, "%s", role_id ? role_id : ""); }

void ui_bot_page_arrived(const ui_bot *b) {
    if (!BP.wait_home[0] || !b->role || strcmp(b->role, BP.wait_home) || b->project <= 0 || !model_project(b->project)) return;
    BP.wait_home[0] = 0;
    ui_bot_page_open(b->id);
}

static void ask_home(cui_ctx *ui) {
    const ui_role *r = ui_role_find(BP.ask_home);
    if (!r || ui_bot_of_role(r->id)) { BP.ask_home[0] = 0; return; }
    bool open = true;
    char title[160];
    TRF(title, sizeof title, botpage_home_title, TS("name", r->name));
    kit_dialog(ui, title, &open, .width = 460, .description = TR(botpage_home_desc)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) open = false;
            if (kit_button(ui, "Make", TR(botpage_start), KIT_BUTTON_PRIMARY, true)) {
                yc_msg *m = yc_msg_new(CMD_BOT_CREATE);
                m->s4 = yb_strdup(r->id);
                yc_core_send(m);
                yb_snprintf(BP.wait_home, sizeof BP.wait_home, "%s", r->id);
                open = false;
            }
        }
    }
    if (!open) BP.ask_home[0] = 0;
}

void ui_bot_page_dialogs(cui_ctx *ui) {
    if (BP.ask_new) ask_new(ui);
    if (BP.ask_home[0]) ask_home(ui);
}
bool ui_bot_page_test_home_asked(void) { return BP.ask_home[0] != 0; }
void ui_bot_page_test_make_home(void) {   /* self test: as if "Make its home" were clicked */
    yc_msg *m = yc_msg_new(CMD_BOT_CREATE);
    m->s4 = yb_strdup(BP.ask_home);
    yc_core_send(m);
    yb_snprintf(BP.wait_home, sizeof BP.wait_home, "%s", BP.ask_home);
    BP.ask_home[0] = 0;
}
void ui_bot_page_test_new_main(int64_t bot) { BP.ask_new = bot; }

static int moving_frames;   /* self test: frames the panel was on its way (opening or closing) */
int ui_bot_page_test_moving(void) { int n = moving_frames; moving_frames = 0; return n; }
static char page_drew;   /* self test: 'p' the conversation and the panel beside it, 'c' the panel covering, 'o' the conversation only */
char ui_bot_page_test_drew(void) { return page_drew; }

void ui_bot_page(cui_ctx *ui, ui_thread *t, const ui_bot *b) {
    /* its width from the card (a FILL row grows to what its children ask: the first frame's guess would stick); a
     * pane narrower than the card (A split): that pane's */
    float w = ui_main_width(ui);
    cui_rect was = cui_get_rect(ui, cui_make_id(ui, "bot-page"));
    if (was.w > 0 && was.w < w) w = was.w;
    static uint64_t drawn_frame;   /* (a frame without the page between: it is come to afresh) */
    uint64_t frame = cui_frame_count(ui);
    if (BP.last_bot != b->id || frame > drawn_frame + 1) { BP.fresh = true; BP.last_bot = b->id; }
    drawn_frame = frame;
    bool on_bench = bench();   /* P5a: the workbench closed here: the place is empty (closing is closing), not the bot's panel */
    if (BP.fresh) { BP.fresh = false; BP.shut = w < BOT_NARROW; BP.bench_was = on_bench; }   /* narrow: the conversation first, the panel on asking */
    if (BP.bench_was && !on_bench) BP.shut = true;
    BP.bench_was = on_bench;
    bool open = !BP.shut && !on_bench, narrow = w < BOT_NARROW, cover = open && narrow;
    BP.covering = cover;
    page_drew = cover ? 'c' : open ? 'p' : 'o';
    /* opening and closing: 160 ms, as C's panel (CLAUDE.md: every open, close and switch is animated): the panel laid
     * out at its full width and revealed as it grows; covering, the conversation under it fades out as it comes */
    float k = kit_fold_progress(ui, "bp-panel", open);
    if (k > 0.002f && k < 0.998f) moving_frames++;
    /* (ui/layout/split.c) wide: the conversation follows as the panel grows; narrow: the panel comes over it, the
     * conversation laid out at the window's width, squeezed and fading */
    kit_split_begin(ui, &(kit_split_opts){ .box = { .id = "bot-page" }, .total = w, .size = BOT_PANEL_W, .k = k, .over = narrow,
                                         .div = KIT_DIV_LINE, .other = { .clip = true } }, NULL);
    if (kit_split_part(ui, 0)) {
        drawing = b;
        ui_conversation_of(ui, t, true);
        drawing = NULL;
        kit_split_part_end(ui);
    }
    if (kit_split_part(ui, 1)) { panel(ui, b); kit_split_part_end(ui); }
    kit_split_end(ui);
}
