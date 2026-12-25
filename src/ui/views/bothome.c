/* The bot page's overview (docs/design/bot/assistant.md BT8), in its panel: what waits for the owner (requests, questions,
 * proposals, memory lines, automations stopped by failures: each answered here; the section away when there is nothing), what
 * works now (its conversations and what they sent out, in whatever project), what its looks suggest, its automations, and what
 * went on lately, by day.
 * All of it is RK_BOT_HOME, read once a version; the threads named by id are the window's own list's. The sections scroll as
 * one; the long two (automations, lately) have rows of one height and build only those in view. */
#include "ui/ui_internal.h"
#include "proto/link.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define DOCS_KEPT 3          /* bots whose RK_BOT_HOME is kept read (panes side by side); past it the least used is read again */
#define AUTOS_SHOWN 256      /* the core's most in all */
#define LATELY_ROWS 200      /* the core's 100 and a day's heading over each at most */
#define WAIT_STEP 12         /* what waits: so many shown, "N more" shows as many again */
#define AUTO_ROW 46.0f
#define LATE_ROW 34.0f
#define PAD 14.0f

typedef struct { yyjson_val *v; int64_t day; } late_row;   /* v NULL: the day's heading (day: its midnight here) */
typedef struct {
    int64_t bot;
    uint64_t ver;
    yyjson_doc *doc;         /* the rows below point into it */
    unsigned used;
    yyjson_val *autos[AUTOS_SHOWN];
    int nautos;
    late_row late[LATELY_ROWS];
    int nlate;
} home_doc;
static home_doc docs[DOCS_KEPT];

static const char *str(yyjson_val *o, const char *key) { const char *s = yyjson_get_str(yyjson_obj_get(o, key)); return s ? s : ""; }
static int64_t num(yyjson_val *o, const char *key) { return yyjson_get_sint(yyjson_obj_get(o, key)); }

static int64_t day_of(int64_t at) {
    struct tm tm;
    yb_localtime(at, &tm);
    return at - tm.tm_hour * 3600 - tm.tm_min * 60 - tm.tm_sec;
}

static void lay_rows(home_doc *h) {
    yyjson_val *root = yyjson_doc_get_root(h->doc), *autos = yyjson_obj_get(root, "automations"), *late = yyjson_obj_get(root, "recent"), *x;
    size_t i, n;
    h->nautos = h->nlate = 0;
    if (yyjson_is_arr(autos)) yyjson_arr_foreach(autos, i, n, x) if (h->nautos < AUTOS_SHOWN) h->autos[h->nautos++] = x;
    int64_t last = -1;
    if (yyjson_is_arr(late)) yyjson_arr_foreach(late, i, n, x) {
        int64_t day = day_of(num(x, "at"));
        if (h->nlate + 2 > LATELY_ROWS) break;
        if (day != last) h->late[h->nlate++] = (late_row){ NULL, last = day };
        h->late[h->nlate++] = (late_row){ x, day };
    }
}

static home_doc *doc_of(int64_t bot) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_HOME, bot, 0, NULL }, YC_PRIO_VISIBLE);
    if (!r || !r->blob) return NULL;
    static unsigned clock;
    int at = 0;
    for (int i = 0; i < DOCS_KEPT; i++) {
        if (docs[i].bot == bot) { at = i; break; }
        if (docs[i].used < docs[at].used) at = i;
    }
    home_doc *h = &docs[at];
    if (h->bot != bot || h->ver != r->ver || !h->doc) {
        yyjson_doc_free(h->doc);
        h->doc = yyjson_read(r->blob, r->n, 0);
        h->bot = bot;
        h->ver = r->ver;
        lay_rows(h);
    }
    h->used = ++clock;
    return h->doc ? h : NULL;
}

yyjson_val *ui_bot_home(int64_t bot) { home_doc *h = doc_of(bot); return h ? yyjson_doc_get_root(h->doc) : NULL; }

/* its data's first look (reswait.c): placeholders, or why it cannot be had and "try again"; false: it is here */
bool ui_bot_home_wait(cui_ctx *ui, int64_t bot, const char *id, int rows, float row_h) {
    return ui_res_wait(ui, ui_res_use((yc_rkey){ RK_BOT_HOME, bot, 0, NULL }, YC_PRIO_VISIBLE), id, rows, row_h, 0);
}

/* ---- the rows of one height in the overview's one scroll: which are in view, by where the list was last frame ---- */
static int built;   /* self test: rows built this frame, both lists */
static void in_view(cui_ctx *ui, const char *id, int n, float row_h, int *first, int *last) {
    cui_rect r = cui_get_rect(ui, cui_make_id(ui, id)), v = cui_get_rect(ui, cui_make_id(ui, "bh-scroll"));
    *first = 0;
    *last = n < 24 ? n : 24;
    if (r.h > 0 && v.h > 0) {
        int a = (int)((v.y - r.y) / row_h) - 3, b = (int)((v.y + v.h - r.y) / row_h) + 4;
        *first = a < 0 ? 0 : a > n ? n : a;
        *last = b < *first ? *first : b > n ? n : b;
    }
    built += *last - *first;
}
static void space(cui_ctx *ui, float h) { if (h > 0) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h)) {} }

static void head(cui_ctx *ui, const char *text, int n, int tone) {
    char s[96];
    if (n > 0) yb_snprintf(s, sizeof s, "%s \xc2\xb7 %d", text, n);
    else yb_snprintf(s, sizeof s, "%s", text);
    kit_text(ui, s, .small = true, .medium = true, .tone = tone, .nowrap = true);
}

/* a row: a dot, its title faded at its end, a small line under it or a note at the right */
typedef struct { char title[200], right[48]; int dot, tone; bool hovered, selected, heading; } late_paint;   /* dot: 0 none, 1 working, 2 waiting; tone: the right's */
static void paint_late(cui_ctx *ui, cui_rect row, void *user) {
    const late_paint *r = user;
    const kit_palette *p = kit_pal();
    if (r->heading) {
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ row.x + PAD, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y + 6, row.h - 6) }, kit_c(p->text_dim), r->title, -1);
        return;
    }
    kit_row_band(ui, row, r->selected, false, r->hovered);
    kit_color under = r->selected || r->hovered ? kit_item_color(r->selected, false, r->hovered) : p->editor_bg;
    float x = row.x + PAD;
    if (r->dot) { cui_draw_circle(ui, (cui_vec2){ x + 4, row.y + row.h / 2 }, 3.5f, kit_c(r->dot == 2 ? p->warning : p->accent)); x += 16; }
    float rw = r->right[0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->right, -1).width : 0, right = row.x + row.w - PAD - (rw > 0 ? rw + 10 : 0);
    if (right > x) {
        cui_push_clip(ui, (cui_rect){ x, row.y, right - x, row.h });
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, row.y, row.h) }, kit_c(p->text), r->title, -1);
        cui_pop_clip(ui);
        if (cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, r->title, -1).width > right - x) kit_paint_fade_edge(ui, row, right, 20, under);
    }
    if (rw > 0)
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ row.x + row.w - PAD - rw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) },
                      kit_c(r->tone == KIT_TONE_ERROR ? p->error : r->tone == KIT_TONE_WARNING ? p->warning : p->text_dim), r->right, -1);
}
static bool late_line(cui_ctx *ui, late_paint *lp) {   /* true when clicked */
    lp->hovered = !lp->heading && kit_hovering(ui, "row");
    return kit_painted(ui, "row", CUI_FILL, CUI_PX(LATE_ROW), paint_late, lp, sizeof *lp).clicked && !lp->heading;
}

static void open_thread(int64_t id) {   /* (the panel put away when it covers the conversation) */
    if (id > 0 && model_thread(id)) { ui_select_thread(id); ui_bot_page_picked(); }
}

static const char *where_of(const ui_bot *b, const ui_thread *t) {   /* the project's name, when it is not the bot's own place; "" there */
    const ui_project *p = t->project == b->project ? NULL : model_project(t->project);
    return p && p->name ? p->name : "";
}

static const char *title_of(const ui_bot *b, const ui_thread *t) {
    return t->id == b->home_thread ? TR(botpage_main) : t->title ? t->title : TR(common_thread);
}

/* ---- what waits for the owner ---- */
static struct { int64_t bot; int shown; } W;
static struct { int64_t thread; int ask; double at; } acted;   /* a request answered: its buttons wait for the core's word */
#define ACTED_SECONDS 2.0
#define OWN_WORDS 800   /* bytes of such a request shown here */

/* a thing that waits, in a box of its own (as its card in the conversation) */
#define CARD(ui) cui_column((ui), .width = CUI_FILL, .pad = 12, .gap = 8, .bg = kit_c(kit_pal()->group_bg), .border = 1, .border_color = kit_over(kit_pal()->group_bg, kit_pal()->popup_border), .radius = 8)

static void request_card(cui_ctx *ui, const ui_bot *b, ui_thread *t) {   /* a thread stopped on a request */
    ui_ask_option o[UI_ASK_OPTIONS];
    int n = ui_ask_is_form(t) ? 0 : ui_ask_options(t, o, UI_ASK_OPTIONS);
    CARD(ui) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            char from[240];
            yb_snprintf(from, sizeof from, "%s%s%s", title_of(b, t), *where_of(b, t) ? " \xc2\xb7 " : "", where_of(b, t));
            kit_text(ui, from, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
            if (n && kit_link(ui, "open", TR(bothome_open))) open_thread(t->id);
        }
        char what[300];
        ui_ask_title(t, what, sizeof what);
        kit_text(ui, *what ? what : TR(bothome_wants), .medium = true, .fill = true);
        char *own = ui_own_ask_words(t);   /* plan 25: ycode's own tools: each argument in words; longer than fits, allowed where it is whole */
        if (own) {
            size_t len = strlen(own);
            for (int i = n - 1; len > OWN_WORDS && i >= 0; i--) if (o[i].role == UI_ASK_ALLOW) { memmove(&o[i], &o[i + 1], sizeof o[0] * (size_t)(n - i - 1)); n--; }
            char *shown = cui_frame_alloc(ui, OWN_WORDS + 8);
            yb_snprintf(shown, OWN_WORDS + 8, "%.*s%s", (int)(len > OWN_WORDS ? yb_utf8_cut(own, len, OWN_WORDS) : len), own, len > OWN_WORDS ? "\xe2\x80\xa6" : "");
            if (len) kit_text(ui, shown, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
            free(own);
        } else if (t->ask_detail && *t->ask_detail && !ui_ask_is_form(t)) {   /* its start: the whole is in the conversation */
            char line[240];
            yb_snprintf(line, sizeof line, "%.*s", (int)yb_utf8_cut(t->ask_detail, strlen(t->ask_detail), 200), t->ask_detail);
            kit_text(ui, line, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true);
        }
        double left = acted.thread == t->id && acted.ask == t->ask_seq ? acted.at + ACTED_SECONDS - cui_time(ui) : 0;
        if (left > 0) cui_request_wakeup(ui, (float)left);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
            for (int i = 0; i < n; i++) {
                cui_push_id_int(ui, i);
                if (kit_button(ui, "ask", o[i].name, o[i].role == UI_ASK_ALLOW ? KIT_BUTTON_PRIMARY : KIT_BUTTON_NEUTRAL, left <= 0)) {
                    ui_ask_answer(t, o[i].id);
                    acted.thread = t->id; acted.ask = t->ask_seq; acted.at = cui_time(ui);
                }
                cui_pop_id(ui);
            }
            if (!n && kit_button(ui, "ask-open", TR(bothome_open), KIT_BUTTON_PRIMARY, true)) open_thread(t->id);   /* (questions: a form, in the conversation) */
        }
    }
}

static void memory_card(cui_ctx *ui, const ui_bot *b, yyjson_val *m) {
    CARD(ui) {
        char from[200];
        if (*str(m, "label")) TRF(from, sizeof from, bothome_memory_from, TS("from", str(m, "label")));
        else yb_snprintf(from, sizeof from, "%s", TR(bothome_memory));
        kit_text(ui, from, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        kit_text(ui, *str(m, "text") ? str(m, "text") : str(m, "line"), .fill = true);
        cui_row(ui, .width = CUI_FILL, .gap = 8) {
            bool take = kit_button(ui, "take", TR(botmem_take), KIT_BUTTON_NEUTRAL, true), drop = kit_button(ui, "drop", TR(botmem_drop), KIT_BUTTON_GHOST, true);
            if (take || drop) {
                yc_msg *c = yc_msg_new(CMD_BOT_MEMORY);
                c->ver = (uint64_t)b->id;
                c->i1 = take ? YC_MEMCMD_ACCEPT : YC_MEMCMD_DROP;
                c->i2 = (int)num(m, "id");
                yc_core_send(c);
            }
        }
    }
}

static void enable(int64_t id, bool on) {
    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
    m->ver = (uint64_t)id;
    m->s1 = yb_strdup(on ? "{\"enabled\":true}" : "{\"enabled\":false}");
    yc_core_send(m);
}

static bool stopped(yyjson_val *a) { return !yyjson_get_bool(yyjson_obj_get(a, "enabled")) && num(a, "fails") >= YC_AUTO_FAILS; }

static void stopped_card(cui_ctx *ui, const ui_bot *b, yyjson_val *a) {
    CARD(ui) {
        kit_text(ui, str(a, "name"), .medium = true, .fill = true, .nowrap = true);
        kit_text(ui, *str(a, "watch") ? TR(bot_card_stopped_watch) : TR(bot_card_stopped), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        if (*str(a, "last_note")) kit_text(ui, yc_tr_core_rot(str(a, "last_note")), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        cui_row(ui, .width = CUI_FILL, .gap = 8) {
            if (kit_button(ui, "again", TR(bot_card_resume), KIT_BUTTON_NEUTRAL, true)) enable(num(a, "id"), true);
            if (kit_button(ui, "edit", TR(bot_auto_edit), KIT_BUTTON_GHOST, true)) ui_bot_automation_edit(b->id, num(a, "id"));
        }
    }
}

static int waiting_count(home_doc *h, yyjson_val *root) {
    int n = (int)yyjson_arr_size(yyjson_obj_get(root, "memory")) + (int)yyjson_arr_size(yyjson_obj_get(root, "skills"));
    yyjson_val *asks = yyjson_obj_get(root, "asks"), *waits = yyjson_obj_get(root, "waits"), *x;
    size_t i, m;
    if (yyjson_is_arr(waits)) yyjson_arr_foreach(waits, i, m, x) { const ui_thread *t = model_thread(yyjson_get_sint(x)); n += t && t->pending > 0; }
    if (yyjson_is_arr(asks)) yyjson_arr_foreach(asks, i, m, x) n += num(x, "state") == YC_ASKED_OPEN;
    for (int k = 0; k < h->nautos; k++) n += stopped(h->autos[k]);
    return n;
}

static void waiting(cui_ctx *ui, const ui_bot *b, home_doc *h, yyjson_val *root, int n) {
    if (W.bot != b->id) { W.bot = b->id; W.shown = WAIT_STEP; }
    int k = 0;
    size_t i, m;
    yyjson_val *x, *waits = yyjson_obj_get(root, "waits"), *asks = yyjson_obj_get(root, "asks"), *mem = yyjson_obj_get(root, "memory"), *skills = yyjson_obj_get(root, "skills");
    cui_column(ui, .width = CUI_FILL, .pad_x = PAD, .pad_top = PAD, .gap = 8) {
        head(ui, TR(bothome_waiting), n, KIT_TONE_WARNING);
        /* what stops its work first: requests, then questions and proposals, automations stopped, skills, memory */
        cui_push_id(ui, "requests");
        if (yyjson_is_arr(waits)) yyjson_arr_foreach(waits, i, m, x) {
            ui_thread *t = model_thread(yyjson_get_sint(x));
            if (!t || t->pending <= 0 || k++ >= W.shown) continue;
            cui_push_id_int(ui, (int)t->id);
            request_card(ui, b, t);
            cui_pop_id(ui);
        }
        cui_pop_id(ui);
        cui_push_id(ui, "asks");
        if (yyjson_is_arr(asks)) yyjson_arr_foreach(asks, i, m, x) {
            if (num(x, "state") != YC_ASKED_OPEN || k++ >= W.shown) continue;
            cui_push_id_int(ui, (int)num(x, "id"));
            CARD(ui) { ui_bot_ask_body(ui, root, x); }
            cui_pop_id(ui);
        }
        cui_pop_id(ui);
        cui_push_id(ui, "stopped");
        for (int a = 0; a < h->nautos; a++) {
            if (!stopped(h->autos[a]) || k++ >= W.shown) continue;
            cui_push_id_int(ui, (int)num(h->autos[a], "id"));
            stopped_card(ui, b, h->autos[a]);
            cui_pop_id(ui);
        }
        cui_pop_id(ui);
        cui_push_id(ui, "skills");
        if (yyjson_is_arr(skills)) yyjson_arr_foreach(skills, i, m, x) {
            if (k++ >= W.shown) continue;
            cui_push_id(ui, str(x, "name"));
            CARD(ui) { ui_bot_skill_card(ui, b, x); }
            cui_pop_id(ui);
        }
        cui_pop_id(ui);
        cui_push_id(ui, "memory");
        if (yyjson_is_arr(mem)) yyjson_arr_foreach(mem, i, m, x) {
            if (k++ >= W.shown) continue;
            cui_push_id_int(ui, (int)num(x, "id"));
            memory_card(ui, b, x);
            cui_pop_id(ui);
        }
        cui_pop_id(ui);
        if (n > W.shown) {
            char s[64];
            TRF(s, sizeof s, bothome_more, TN("n", n - W.shown));
            if (kit_link(ui, "wait-more", s)) W.shown += WAIT_STEP;
        }
    }
}

/* ---- what works now ---- */
static int doing_drawn;
static void doing(cui_ctx *ui, const ui_bot *b, yyjson_val *root) {
    yyjson_val *ids = yyjson_obj_get(root, "doing"), *x;
    size_t i, n;
    cui_column(ui, .width = CUI_FILL, .pad_x = PAD, .pad_top = PAD, .pad_bottom = 4) { head(ui, TR(bothome_doing), 0, KIT_TONE_MUTED); }
    doing_drawn = 0;
    cui_push_id(ui, "doing");
    if (yyjson_is_arr(ids)) yyjson_arr_foreach(ids, i, n, x) {
        ui_thread *t = model_thread(yyjson_get_sint(x));
        if (!t || !ui_thread_busy(t)) continue;
        cui_push_id_int(ui, (int)t->id);
        late_paint lp = { .dot = 1, .selected = M.selected == t->id };
        yb_snprintf(lp.title, sizeof lp.title, "%s", title_of(b, t));
        yb_snprintf(lp.right, sizeof lp.right, "%s", where_of(b, t));
        if (late_line(ui, &lp)) open_thread(t->id);
        doing_drawn++;
        cui_pop_id(ui);
    }
    cui_pop_id(ui);
    if (!doing_drawn) cui_box(ui, .width = CUI_FILL, .pad_x = PAD) { kit_text(ui, TR(bothome_idle), .small = true, .tone = KIT_TONE_DIM, .fill = true); }
}

/* ---- what it would do (BR7, core/bot/look.c): a look's suggestions, each done or not wanted; nothing of it waits for the owner ---- */
static struct { int64_t id; double at; } decided;   /* one answered: its buttons wait for the core's word */

static void look_send(int64_t bot, int op, int64_t id) {
    yc_msg *m = yc_msg_new(CMD_BOT_LOOK);
    m->ver = (uint64_t)bot;
    m->i1 = op;
    m->thread = id;
    yc_core_send(m);
}

static void look_said(yyjson_val *look, bool some, char *out, size_t cap) {   /* how the last one went */
    if (!look) { yb_snprintf(out, cap, "%s", TR(botlook_never)); return; }
    char when[24];
    struct tm tm;
    int64_t at = num(look, "at");
    yb_localtime(at, &tm);
    strftime(when, sizeof when, day_of(at) == day_of((int64_t)time(NULL)) ? "%H:%M" : "%m-%d %H:%M", &tm);
    switch (num(look, "state")) {
    case YC_LOOKED_DONE: if (some) TRF(out, cap, botlook_done, TS("when", when)); else TRF(out, cap, botlook_nothing, TS("when", when)); break;
    case YC_LOOKED_SAME: TRF(out, cap, botlook_same, TS("when", when)); break;
    case YC_LOOKED_LATE: TRF(out, cap, botlook_late, TS("when", when)); break;
    case YC_LOOKED_STOPPED: TRF(out, cap, botlook_stopped, TS("when", when)); break;
    case YC_LOOKED_NO_HOME: yb_snprintf(out, cap, "%s", TR(botlook_no_home)); break;
    case YC_LOOKED_NO_AGENT: yb_snprintf(out, cap, "%s", TR(botlook_no_agent)); break;
    default: TRF(out, cap, botlook_failed, TS("when", when), TS("why", yc_tr_core_rot(str(look, "note")))); break;
    }
}

static void suggestions(cui_ctx *ui, const ui_bot *b, yyjson_val *root) {
    yyjson_val *list = yyjson_obj_get(root, "suggestions"), *look = yyjson_obj_get(root, "look"), *x;
    bool looking = yyjson_get_bool(yyjson_obj_get(root, "looking"));
    size_t i, n = yyjson_arr_size(list);
    if (!n && !looking && !yyjson_get_bool(yyjson_obj_get(root, "looks"))) return;
    ui_thread *home = model_thread(b->home_thread);
    cui_column(ui, .id = "bh-look", .width = CUI_FILL, .pad_x = PAD, .pad_top = PAD, .gap = 8) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(24), .gap = 8, .align = CUI_ALIGN_CENTER) {   /* (one height, the link there or not) */
            head(ui, TR(botlook_title), (int)n, KIT_TONE_MUTED);
            cui_box(ui, .width = CUI_FILL) {}
            if (looking) kit_text(ui, TR(botlook_looking), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            else if (kit_link(ui, "look-now", TR(botlook_now))) look_send(b->id, YC_LOOK_NOW, 0);
        }
        char s[480];
        look_said(look, n > 0, s, sizeof s);
        kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .fill = true);
        cui_push_id(ui, "suggested");
        if (yyjson_is_arr(list)) yyjson_arr_foreach(list, i, n, x) {
            int64_t id = num(x, "id");
            double left = decided.id == id ? decided.at + ACTED_SECONDS - cui_time(ui) : 0;
            if (left > 0) cui_request_wakeup(ui, (float)left);
            cui_push_id_int(ui, (int)id);
            CARD(ui) {
                kit_text(ui, str(x, "what"), .fill = true, .anywhere = true);   /* whole: it goes to the bot as the owner's words, these and the why */
                if (*str(x, "why")) kit_text(ui, str(x, "why"), .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
                cui_row(ui, .width = CUI_FILL, .gap = 8) {
                    bool go = kit_button(ui, "go", TR(botlook_go), KIT_BUTTON_NEUTRAL, left <= 0 && home), no = kit_button(ui, "no", TR(botlook_no), KIT_BUTTON_GHOST, left <= 0);
                    if (go || no) {
                        look_send(b->id, go ? YC_LOOK_GO : YC_LOOK_NO, id);
                        decided.id = id; decided.at = cui_time(ui);
                        if (go) open_thread(b->home_thread);
                    }
                }
            }
            cui_pop_id(ui);
        }
        cui_pop_id(ui);
        ui_thread *seen = look ? model_thread(num(look, "thread")) : NULL;   /* (it may have been deleted) */
        if (seen && home) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (kit_link(ui, "look-at", TR(botlook_at))) { home->sub_view = seen->id; open_thread(home->id); }
            if (num(look, "tokens") > 0) {
                char k[24];
                kit_count_text(k, sizeof k, (long long)num(look, "tokens"));
                TRF(s, sizeof s, botlook_tokens, TS("n", k));
                kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
        }
    }
}

/* ---- its automations ---- */
static void auto_line(cui_ctx *ui, const ui_bot *b, yyjson_val *a) {
    int64_t id = num(a, "id");
    bool on = yyjson_get_bool(yyjson_obj_get(a, "enabled"));
    int last = (int)num(a, "last_status");
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(AUTO_ROW), .pad_x = PAD, .gap = 10, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "on", on)) enable(id, !on);
        cui_column(ui, .width = CUI_FILL, .gap = 1) {
            char line[320];
            cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, str(a, "name"), .nowrap = true, .fill = true);
                if (last >= 0 && ui_bot_run_tone(last) != KIT_TONE_ADDED && ui_bot_run_tone(last) != KIT_TONE_MUTED)
                    kit_text(ui, ui_bot_run_status_text(last), .small = true, .tone = ui_bot_run_tone(last), .nowrap = true);
            }
            ui_bot_auto_when(a, !b->paused, line, sizeof line);
            kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
        }
        if (kit_icon_button(ui, CUI_ICON_PLAY, TR(bot_run_now))) { yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN); m->ver = (uint64_t)id; yc_core_send(m); }
        if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(bot_auto_edit))) ui_bot_automation_edit(b->id, id);
    }
}

static void automations(cui_ctx *ui, const ui_bot *b, home_doc *h) {
    cui_row(ui, .width = CUI_FILL, .pad_x = PAD, .pad_top = PAD, .gap = 8, .align = CUI_ALIGN_CENTER) {
        head(ui, TR(bothome_autos), 0, KIT_TONE_MUTED);
        if (b->paused) kit_text(ui, TR(bot_card_bot_paused), .small = true, .tone = KIT_TONE_WARNING, .nowrap = true);
        cui_box(ui, .width = CUI_FILL) {}
        if (h->nautos && kit_link(ui, "pause-all", b->paused ? TR(bothome_resume_all) : TR(bothome_pause_all))) {
            yc_msg *m = yc_msg_new(CMD_BOT_PAUSE);
            m->ver = (uint64_t)b->id;
            m->i1 = !b->paused;
            yc_core_send(m);
        }
    }
    if (!h->nautos) cui_box(ui, .width = CUI_FILL, .pad_x = PAD, .pad_top = 4) { kit_text(ui, TR(bothome_no_autos), .small = true, .tone = KIT_TONE_DIM, .fill = true); }
    int first, last;
    in_view(ui, "bh-autos", h->nautos, AUTO_ROW, &first, &last);
    cui_column(ui, .id = "bh-autos", .width = CUI_FILL, .height = CUI_PX((float)h->nautos * AUTO_ROW)) {
        space(ui, (float)first * AUTO_ROW);
        for (int i = first; i < last; i++) { cui_push_id_int(ui, (int)num(h->autos[i], "id")); auto_line(ui, b, h->autos[i]); cui_pop_id(ui); }
    }
    cui_box(ui, .width = CUI_FILL, .pad_x = PAD - 6, .pad_top = 2) { if (kit_link(ui, "auto-add", TR(bothome_new_auto))) ui_bot_automation_edit(b->id, 0); }
}

/* ---- what went on lately ---- */
static void day_name(int64_t day, char *out, size_t cap) {
    int64_t today = day_of((int64_t)time(NULL));
    if (day >= today) { yb_snprintf(out, cap, "%s", TR(bothome_today)); return; }
    if (day >= today - 86400) { yb_snprintf(out, cap, "%s", TR(bothome_yesterday)); return; }
    struct tm tm;
    yb_localtime(day, &tm);
    strftime(out, cap, "%Y-%m-%d", &tm);
}

static void lately(cui_ctx *ui, const ui_bot *b, home_doc *h) {
    cui_column(ui, .width = CUI_FILL, .pad_x = PAD, .pad_top = PAD) { head(ui, TR(bothome_lately), 0, KIT_TONE_MUTED); }
    if (!h->nlate) { cui_box(ui, .width = CUI_FILL, .pad_x = PAD, .pad_top = 4) { kit_text(ui, TR(bothome_nothing), .small = true, .tone = KIT_TONE_DIM, .fill = true); } return; }
    int first, last;
    in_view(ui, "bh-late", h->nlate, LATE_ROW, &first, &last);
    cui_column(ui, .id = "bh-late", .width = CUI_FILL, .height = CUI_PX((float)h->nlate * LATE_ROW)) {
        space(ui, (float)first * LATE_ROW);
        for (int i = first; i < last; i++) {
            yyjson_val *v = h->late[i].v;
            cui_push_id_int(ui, i);
            late_paint lp = { .heading = !v };
            if (!v) { day_name(h->late[i].day, lp.title, sizeof lp.title); late_line(ui, &lp); cui_pop_id(ui); continue; }
            int kind = (int)num(v, "kind"), status = (int)num(v, "status"), times = (int)num(v, "times");
            int64_t thread = num(v, "thread");
            char at[8], n[32] = "";
            struct tm tm;
            yb_localtime(num(v, "at"), &tm);
            strftime(at, sizeof at, "%H:%M", &tm);
            const char *what = str(v, "title");
            if (kind == 1) {
                yb_snprintf(n, sizeof n, " +%d \xe2\x88\x92%d", (int)num(v, "added"), (int)num(v, "removed"));
                yb_snprintf(lp.title, sizeof lp.title, "%s  %s%s%s%s", at, TR(bothome_memory), n, *what ? " \xc2\xb7 " : "", what);
            } else yb_snprintf(lp.title, sizeof lp.title, "%s  %s", at, *what ? what : kind == 0 ? TR(bothome_checks) : TR(common_thread));
            if (kind == 0) {
                if (times > 1) yb_snprintf(n, sizeof n, " \xc3\x97%d", times);
                yb_snprintf(lp.right, sizeof lp.right, "%s%s", ui_bot_run_status_text(status), n);
                lp.tone = ui_bot_run_tone(status);
            } else if (kind == 2) yb_snprintf(lp.right, sizeof lp.right, "%s", TR(bothome_sent));
            lp.selected = thread > 0 && kind != 1 && M.selected == thread;
            if (late_line(ui, &lp)) { if (kind == 1) ui_bot_memory(b->id); else open_thread(thread); }
            if (*str(v, "note")) kit_tooltip(ui, yc_tr_core_rot(str(v, "note")), 0);
            cui_pop_id(ui);
        }
    }
}

static double spent;   /* self test, bench: what building it took last frame (ms) */
static int waits_drawn;
void ui_bot_overview(cui_ctx *ui, const ui_bot *b) {
    double from = yb_now();
    home_doc *h = doc_of(b->id);
    built = 0;
    waits_drawn = 0;
    if (!h) { cui_box(ui, .width = CUI_FILL, .pad = PAD) { ui_bot_home_wait(ui, b->id, "bh-wait", 7, 40); } return; }
    yyjson_val *root = yyjson_doc_get_root(h->doc);
    waits_drawn = waiting_count(h, root);
    cui_scroll(ui, .id = "bh-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        ui_bot_page_test_scrolled(ui, "bh-scroll");
        cui_column(ui, .width = CUI_FILL, .pad_bottom = PAD) {
            if (waits_drawn) waiting(ui, b, h, root, waits_drawn);
            doing(ui, b, root);
            suggestions(ui, b, root);
            automations(ui, b, h);
            lately(ui, b, h);
        }
    }
    spent = (yb_now() - from) * 1000;
}

/* self test: what waits, works, the automations and the rows of what went on; the rows built and the milliseconds it took last frame */
void ui_bot_overview_test(int *waits, int *works, int *rows, double *ms) { *waits = waits_drawn; *works = doing_drawn; *rows = built; *ms = spent; }

/* ---- self test: what the resource has, with nothing of it open ---- */
int ui_bot_look_test(int64_t bot, int *state, bool *looking, int64_t ids[5], const char *what[5], int64_t *thread) {   /* its suggestions; state -1: no look yet */
    home_doc *h = doc_of(bot);
    yyjson_val *root = h ? yyjson_doc_get_root(h->doc) : NULL, *look = yyjson_obj_get(root, "look"), *list = yyjson_obj_get(root, "suggestions"), *x;
    *state = look ? (int)num(look, "state") : -1;
    *looking = yyjson_get_bool(yyjson_obj_get(root, "looking"));
    *thread = look ? num(look, "thread") : 0;
    size_t i, m;
    int n = 0;
    if (yyjson_is_arr(list)) yyjson_arr_foreach(list, i, m, x) if (n < 5) { ids[n] = num(x, "id"); what[n++] = str(x, "what"); }
    return n;
}
void ui_bot_look_test_do(int64_t bot, int op, int64_t id) { look_send(bot, op, id); }
bool ui_bot_test_automations(int64_t bot, int *n, int *runs, int *last_status) {
    home_doc *h = doc_of(bot);
    *n = *runs = 0;
    *last_status = -1;
    if (!h) return false;
    *n = h->nautos;
    for (int i = h->nlate - 1; i >= 0; i--) {
        yyjson_val *v = h->late[i].v;
        if (!v || num(v, "kind") != 0) continue;
        *runs += num(v, "times") > 1 ? (int)num(v, "times") : 1;
        *last_status = (int)num(v, "status");
    }
    return true;
}
int64_t ui_bot_test_auto_id(int64_t bot, int i) { home_doc *h = doc_of(bot); return h && i >= 0 && i < h->nautos ? num(h->autos[i], "id") : 0; }
bool ui_bot_test_auto_on(int64_t bot, int i) { home_doc *h = doc_of(bot); return h && i >= 0 && i < h->nautos && yyjson_get_bool(yyjson_obj_get(h->autos[i], "enabled")); }
int ui_bot_test_runs(int64_t bot, const char *name, int status) {   /* the runs of the automation named so, of a status (-1 any) */
    home_doc *h = doc_of(bot);
    int n = 0;
    for (int i = 0; h && i < h->nlate; i++) {
        yyjson_val *v = h->late[i].v;
        if (v && num(v, "kind") == 0 && !strcmp(str(v, "title"), name) && (status < 0 || num(v, "status") == status)) n += num(v, "times") > 1 ? (int)num(v, "times") : 1;
    }
    return n;
}
int ui_bot_test_recent(int64_t bot, int kind) {   /* the rows of a kind (0 a run, 1 a memory change, 2 work sent out) */
    home_doc *h = doc_of(bot);
    int n = 0;
    for (int i = 0; h && i < h->nlate; i++) n += h->late[i].v && num(h->late[i].v, "kind") == kind;
    return n;
}
