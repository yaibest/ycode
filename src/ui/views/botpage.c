/* The bot page (docs/design/bot/assistant.md BT8, page.md P2): what a thread of a bot's home shows (C's page, A's focused
 * pane): its conversation, its header (chat.c asks ui_bot_page_drawing: the bot; which of its conversations, and the others
 * in that name's menu; its agent, its permission, its next run, what waits for its owner), and beside it the bot's panel: the
 * overview (bothome.c) and, from it, one automation's form (bots.c), the memory (botmemory.c) and the settings
 * (botsettings.c), each with a way back. Narrower than BOT_NARROW the open panel covers the conversation. The sidebar's
 * bot rows (threadlist.c) open it with ui_bot_page_open. The records are the core's (EV_BOT, threads, RK_BOT_HOME). */
#include "ui/ui_internal.h"
#include "ui/views/roleform.h"
#include <ykit/split.h>
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BOT_PANEL_W 340.0f   /* the panel beside the conversation */
#define BOT_CONV_MIN 440.0f  /* the conversation's least (the composer's row of pickers; threadpage.c's PAGE_MIN) */
#define BOT_NARROW (BOT_CONV_MIN + BOT_PANEL_W + 1)   /* narrower: the open panel covers the conversation */
#define CHATS_SHOWN 512      /* a home's conversations in the menu; past them the oldest are left out (said) */
#define CHAT_ROW 24.0f       /* a menu row */
#define CHAT_ROWS 14         /* rows of them seen at once: past it the menu's list scrolls */

static struct {
    bool shut;               /* the panel closed (it opens with the page, unless it would cover the conversation) */
    bool fresh;              /* the page just opened: its panel's first state from the width */
    bool covering;           /* the panel covers the conversation now (a chat picked in it: closed, to show it) */
    int64_t last_bot;        /* the bot whose page was drawn last: another one (or the same come back to) is fresh */
    int view;                /* BOT_VIEW_* */
    float conv_w;            /* the conversation's width this frame (its header leaves out what has no room) */
    int64_t ask_new;         /* "start a new main conversation?" asked for this bot, 0 none */
    bool want_panel;         /* its settings asked for: the panel shown whatever the width */
    bool bench_was;          /* P5a: the workbench was open the last frame drawn (closed since: the place is left empty) */
} BP;

static const ui_bot *drawing;   /* the bot whose page draws its conversation now (chat.c's header names it) */
const ui_bot *ui_bot_page_drawing(void) { return drawing; }
float ui_bot_page_room(void) { return drawing ? BP.conv_w : 0; }

const ui_bot *ui_bot_page_bot(const ui_thread *t) {   /* the bot whose home t (or its draft) is in, NULL none */
    const ui_project *p = t ? model_project(t->project) : NULL;
    const ui_bot *b = p && p->bot ? model_bot(p->bot) : NULL;
    return b && b->project > 0 && ui_bot_shown(b) ? b : NULL;   /* (bots off: a thread as any) */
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

/* its page, at a view of its panel: come to when another thing is shown, else only the panel */
void ui_bot_page_show(int64_t id, int view) {
    const ui_bot *b = model_bot(id);
    if (!b) return;
    ui_thread *t = M.selected ? model_thread(M.selected) : NULL;
    if (BP.last_bot == id && ((t && t->project == b->project) || (!t && M.current_project == b->project))) {
        show_panel();
        BP.view = view;
        return;
    }
    ui_bot_page_open(id);
    BP.view = view;
    BP.want_panel = true;
    M.panel_open = false;   /* (the workbench in its place) */
}
void ui_bot_settings_open(int64_t id) { ui_bot_page_show(id, BOT_VIEW_SETTINGS); }
void ui_bot_memory(int64_t id) { ui_bot_page_show(id, BOT_VIEW_MEMORY); }
void ui_bot_automations(int64_t id) { ui_bot_page_show(id, BOT_VIEW_HOME); }

void ui_bot_page_picked(void) { if (BP.covering) BP.shut = true; }   /* a conversation picked in the panel that covers it: put away */

/* ---- the header: which conversation, the others in its menu ---- */
static ui_thread *chats[CHATS_SHOWN];
static int nchats, chats_more;

static bool in_home(const ui_thread *t, const ui_bot *b) { return t->project == b->project && !t->parent; }

static void gather(const ui_bot *b) {   /* the main conversation, then the others newest first; not what those sent out (the overview has them) */
    nchats = chats_more = 0;
    ui_thread *home = b->home_thread ? model_thread(b->home_thread) : NULL;
    if (home) chats[nchats++] = home;
    for (int i = 0; i < M.nthreads; i++) {
        ui_thread *t = M.threads[i];
        if (t == home || !in_home(t, b) || t->archived) continue;
        int64_t up = t->driven > 0 ? t->driven : t->origin;
        const ui_thread *from = up > 0 ? model_thread(up) : NULL;
        if (from && in_home(from, b)) continue;
        if (nchats == CHATS_SHOWN) { chats_more++; continue; }
        chats[nchats++] = t;
    }
}

static bool test_menu, test_menu_was;   /* self test: its menu open */
void ui_bot_page_test_menu(bool open) { test_menu = open; }

static void chats_menu(cui_ctx *ui, const ui_bot *b, const char *label) {
    if (test_menu != test_menu_was) { if (test_menu) cui_popover_open(ui, "bp-chats-menu"); else cui_popover_close(ui, "bp-chats-menu"); test_menu_was = test_menu; }
    kit_dropdown(ui, "bp-chats", .label = label, .tip = TR(botpage_chats_tip), .placement = CUI_PLACE_BOTTOM_START, .width = 300) {
        kit_menu_keep_check_column(ui);
        if (kit_menu_item(ui, TR(botpage_new_topic), .icon = CUI_ICON_PLUS)) ui_new_thread(b->project, false);
        ui_thread *home = b->home_thread ? model_thread(b->home_thread) : NULL;
        if (home && kit_menu_item(ui, TR(botpage_new_main_item), .icon = CUI_ICON_MESSAGE_SQUARE, .disabled = ui_thread_busy(home))) BP.ask_new = b->id;
        gather(b);
        if (!nchats) continue;
        kit_menu_separator(ui);
        time_t now = time(NULL);
        int rows = nchats < CHAT_ROWS ? nchats : CHAT_ROWS, first = 0, last = 0;
        cui_virtual_list(ui, "bp-chat-list", nchats, CHAT_ROW, CUI_PX((float)rows * CHAT_ROW), &first, &last) {
            for (int k = first; k < last; k++) {
                ui_thread *t = chats[k];
                char ago[32], what[48];
                cui_push_id_int(ui, (int)t->id);
                ui_ago(t->updated, now, ago, sizeof ago);
                yb_snprintf(what, sizeof what, "%s", t->pending > 0 ? TR(botpage_waits) : ui_thread_busy(t) ? TR(bot_run_running) : ago);
                cui_box(ui, .width = CUI_FILL, .height = CUI_PX(CHAT_ROW)) {
                    if (kit_menu_item(ui, t->id == b->home_thread ? TR(botpage_main) : t->title ? t->title : TR(common_thread), .checked = M.selected == t->id, .shortcut = what)) ui_select_thread(t->id);
                }
                cui_pop_id(ui);
            }
        }
        if (chats_more) { char s[64]; TRF(s, sizeof s, botpage_more_chats, TN("n", chats_more)); kit_menu_label(ui, s); }
    }
}

static void agent_menu(cui_ctx *ui, const ui_bot *b) {   /* P5b: the agent it runs on (the same as in its settings); its conversations on it follow, those switched on their own stay */
    const ui_agent *da = b->agent ? model_agent(b->agent) : NULL;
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
}

/* its permission in a word: full access, or its mode's name (EV_BOT's limits, written compact by the core) */
static const char *permission(const ui_bot *b) {
    const char *p = b->limits ? strstr(b->limits, "\"mode\":\"") : NULL;
    static char mode[65];
    size_t n = p ? strcspn(p += 8, "\"") : 0;
    if (!n || n >= sizeof mode) return TR(bot_full_access);
    memcpy(mode, p, n);
    mode[n] = 0;
    return rf_mode_name(b->agent ? b->agent : "", mode);
}

/* chat.c's header on the bot page. Narrow, what has no room is left out: the next run first, then the permission, the agent
 * (all three are in the settings and the overview); the conversation and what waits stay */
#define ROOM_AGENT 620.0f
#define ROOM_PERMISSION 720.0f
#define ROOM_NEXT 820.0f
void ui_bot_page_header(cui_ctx *ui, ui_thread *t, const ui_bot *b) {
    float room = BP.conv_w;
    avatar(ui, "bp-avatar", b, 22);
    cui_box(ui, .max_width = room < ROOM_AGENT ? 120.0f : 200.0f) { kit_text(ui, b->name ? b->name : "", .medium = true, .nowrap = true); }
    bool home = t && !t->is_draft && t->id == b->home_thread;
    bool first = !t || (t->is_draft && !b->home_thread);   /* its draft, with no main conversation yet: it will be */
    char label[64];
    const char *title = home || first ? TR(botpage_main) : t->is_draft ? TR(botpage_new_topic) : t->title ? t->title : TR(common_thread);
    int most = room < ROOM_AGENT ? 18 : 26, len = 0;   /* characters: a long title cut (the menu has it whole) */
    size_t at = 0, n = strlen(title);
    while (at < n && len < most) { at = yb_utf8_ceil(title, n, at + 1); len++; }
    yb_snprintf(label, sizeof label, "%.*s%s", (int)at, title, at < n ? "\xe2\x80\xa6" : "");
    chats_menu(ui, b, label);
    if (b->role && room >= ROOM_AGENT) agent_menu(ui, b);
    if (room >= ROOM_PERMISSION && kit_link(ui, "bp-perm", permission(b))) ui_bot_settings_open(b->id);
    cui_box(ui, .width = CUI_FILL) {}
    if (b->paused) kit_text(ui, TR(botpage_paused), .small = true, .tone = KIT_TONE_WARNING, .nowrap = true);
    else if (b->next_min > 0 && room >= ROOM_NEXT) {
        char when[32], s[64];
        struct tm tm;
        yb_localtime(b->next_min * 60, &tm);
        strftime(when, sizeof when, "%H:%M", &tm);
        TRF(s, sizeof s, botpage_next, TS("time", when));
        kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    }
    int wait = b->waiting + b->mem_pending;
    if (wait && !ui_bot_page_panel_open()) {   /* (open: the overview has them) */
        char s[48];
        TRF(s, sizeof s, botpage_waiting_n, TN("n", wait));
        if (kit_link(ui, "bp-wait", s)) { show_panel(); BP.view = BOT_VIEW_HOME; }
    }
}

/* ---- the panel ---- */
static int drawn_view = -1;   /* self test: the view drawn last */
static float test_scroll = -1;   /* self test: the view's scroll moved there (a few frames: laid out first) */
static int test_scroll_frames;
void ui_bot_page_test_scroll(float y) { test_scroll = y; test_scroll_frames = 20; }
void ui_bot_page_test_scrolled(cui_ctx *ui, const char *id) { if (test_scroll >= 0 && test_scroll_frames > 0) { test_scroll_frames--; cui_scroll_jump(ui, id, test_scroll); } }
int ui_bot_page_test_view(int set) { if (set >= 0) BP.view = set; return drawn_view; }

static void panel(cui_ctx *ui, const ui_bot *b) {
    const char *titles[BOT_VIEWS] = { TR(botpage_overview), TR(botpage_automation), TR(botpage_memory), TR(botpage_settings) };
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .pad_left = BP.view == BOT_VIEW_HOME ? 14 : 8, .pad_right = 8, .gap = 6, .align = CUI_ALIGN_CENTER) {
        if (BP.view != BOT_VIEW_HOME && ui_icon_button(ui, "bp-back", ICON_BACK, KIT_BUTTON, TR(botpage_back))) BP.view = BOT_VIEW_HOME;
        kit_text(ui, titles[BP.view], .medium = true, .nowrap = true);
        if (ui_lay()->own_bars) ui_drag_area(ui, "drag-bot-panel", CUI_FILL);
        else cui_box(ui, .width = CUI_FILL) {}
        if (BP.view == BOT_VIEW_HOME)
            kit_dropdown(ui, "bp-more", .icon = CUI_ICON_SETTINGS, .tip = TR(botpage_settings), .placement = CUI_PLACE_BOTTOM_END, .width = 180) {
                if (kit_menu_item(ui, TR(bot_settings), .icon = CUI_ICON_SETTINGS)) BP.view = BOT_VIEW_SETTINGS;
                if (kit_menu_item(ui, TR(bot_memory), .icon = CUI_ICON_BOOKMARK)) BP.view = BOT_VIEW_MEMORY;
            }
        if (ui_icon_button(ui, "bp-close", ICON_CLOSE, KIT_BUTTON, TR(panel_close))) BP.shut = true;
    }
    kit_separator(ui);
    drawn_view = BP.view;
    /* a view switched to fades in: each its own ease, the shown one's opacity */
    float seen = 1;
    for (int i = 0; i < BOT_VIEWS; i++) {
        char id[16];
        yb_snprintf(id, sizeof id, "bp-view-%d", i);
        float k = kit_ease_progress(ui, id, BP.view == i);
        if (i == BP.view) seen = k;
    }
    cui_column(ui, .id = "bp-body", .width = CUI_FILL, .height = CUI_FILL, .clip = true, .opacity = 0.35f + 0.65f * seen) {
        if (BP.view == BOT_VIEW_HOME) ui_bot_overview(ui, b);
        else if (BP.view == BOT_VIEW_AUTO) ui_bot_automation_view(ui, b);
        else if (BP.view == BOT_VIEW_SETTINGS) ui_bot_settings(ui, b);
        else cui_scroll(ui, .id = "bp-scroll", .width = CUI_FILL, .height = CUI_FILL) {
            ui_bot_page_test_scrolled(ui, "bp-scroll");
            cui_column(ui, .width = CUI_FILL, .pad = 14, .gap = 10) { ui_bot_memory_panel(ui, b->id); }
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

void ui_bot_page_dialogs(cui_ctx *ui) {
    if (BP.ask_new) ask_new(ui);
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
    if (BP.last_bot != b->id || frame > drawn_frame + 1) {
        BP.fresh = true;
        if (BP.last_bot != b->id && !BP.want_panel) BP.view = BOT_VIEW_HOME;   /* (another bot's: its overview) */
        BP.last_bot = b->id;
    }
    drawn_frame = frame;
    bool on_bench = bench();   /* P5a: the workbench closed here: the place is empty (closing is closing), not the bot's panel */
    if (BP.fresh) { BP.fresh = false; BP.shut = w < BOT_NARROW && !BP.want_panel; BP.want_panel = false; BP.bench_was = on_bench; }   /* narrow: the conversation first, the panel on asking */
    if (BP.bench_was && !on_bench) BP.shut = true;
    BP.bench_was = on_bench;
    bool open = !BP.shut && !on_bench, narrow = w < BOT_NARROW, cover = open && narrow;
    BP.covering = cover;
    page_drew = cover ? 'c' : open ? 'p' : 'o';
    /* opening and closing: 160 ms, as C's panel (CLAUDE.md: every open, close and switch is animated): the panel laid
     * out at its full width and revealed as it grows; covering, the conversation under it fades out as it comes */
    float k = kit_fold_progress(ui, "bp-panel", open);
    if (k > 0.002f && k < 0.998f) moving_frames++;
    BP.conv_w = narrow ? w : w - BOT_PANEL_W * k;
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
