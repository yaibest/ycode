/* A bot's cards in its conversation (docs/design/bot/assistant.md BT5, BT7): an automation it made, changed or deleted, and
 * what it asks its owner (a question, or an automation it may not make by itself): on the row of the call that did it (plan 25,
 * ownbot.c), else a note titled "auto:<id>" or "ask:<id>". What they show is RK_BOT_HOME's (bothome.c reads it), so a card always says how the thing stands now; the note's own text is what is
 * read where there are no cards (the phone, an older build). It is only used by a card in view. The overview draws
 * what it asks with the same body (ui_bot_ask_body). */
#include "ui/ui_internal.h"
#include "proto/link.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define DRAFTS_KEPT 8        /* answers being written; past it the oldest is forgotten */
#define ACTED_SECONDS 2.0    /* after a click its buttons wait so long for the core's word */

static struct { int64_t id; char text[2048]; } drafts[DRAFTS_KEPT];
static int next_draft;
static struct { int64_t id; double at; } acted;
static int autos_drawn, asks_drawn, open_drawn;   /* self test: this frame's (a mark a frame: ui_bot_cards_test) */
static double drawn_at;

static yyjson_val *by_id(yyjson_val *arr, int64_t id) {
    size_t i, n;
    yyjson_val *x;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, x) if (yyjson_get_sint(yyjson_obj_get(x, "id")) == id) return x;
    return NULL;
}

static const char *str(yyjson_val *o, const char *key) { const char *s = yyjson_get_str(yyjson_obj_get(o, key)); return s ? s : ""; }
static int64_t num(yyjson_val *o, const char *key) { return yyjson_get_sint(yyjson_obj_get(o, key)); }

/* what and when, for a person: "Each minute, woken when it says something new · next Wed 18:00" */
void ui_bot_auto_when(yyjson_val *a, bool next, char *out, size_t cap) {
    char when[96], line[160] = "";
    bool watch = *str(a, "watch") != 0;   /* (plan 29: a command kept running) */
    bool hook = yyjson_get_bool(yyjson_obj_get(a, "hook"));
    if (hook) yb_snprintf(when, sizeof when, "%s", TR(bot_when_hook));
    else if (watch) yb_snprintf(when, sizeof when, "%s", yyjson_get_bool(yyjson_obj_get(a, "once")) ? TR(bot_when_watch_once) : TR(bot_when_watch));
    else ui_bot_when_words(str(a, "schedule"), num(a, "at"), when, sizeof when);
    const char *match = str(a, "match");
    if (watch && *match) TRF(line, sizeof line, bot_card_match, TS("match", match));
    const char *how = watch ? yyjson_get_bool(yyjson_obj_get(a, "once")) ? TR(bot_card_watch_once) : TR(bot_card_watch) : *str(a, "precheck") ? num(a, "check_when") == 1 ? TR(bot_card_changed) : TR(bot_card_success) : NULL;
    if (next && !watch && !hook && num(a, "next") > 0 && !num(a, "at") && yyjson_get_bool(yyjson_obj_get(a, "enabled"))) {
        char w[40];
        ui_bot_when_text(num(a, "next"), w, sizeof w);
        TRF(line, sizeof line, bot_card_next, TS("when", w));
    }
    yb_snprintf(out, cap, "%s%s%s%s%s", when, how ? " \xc2\xb7 " : "", how ? how : "", *line ? " \xc2\xb7 " : "", line);
}

static void act(int64_t id, double now) { acted.id = id; acted.at = now; }
static bool can_act(cui_ctx *ui, int64_t id) {
    double left = acted.id == id ? acted.at + ACTED_SECONDS - cui_time(ui) : 0;
    if (left > 0) cui_request_wakeup(ui, (float)left);
    return left <= 0;
}

static void auto_set(int64_t id, char *json) {   /* json taken */
    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
    m->ver = (uint64_t)id;
    m->s1 = json;
    yc_core_send(m);
}

static void answer(int64_t id, int how, int option, const char *text) {
    yc_msg *m = yc_msg_new(CMD_BOT_ANSWER);
    m->ver = (uint64_t)id;
    m->i1 = how;
    m->i2 = option;
    m->s1 = yb_strdup(text);
    yc_core_send(m);
}

/* what an automation does: its check as a command, else its prompt's first lines */
static void auto_facts(cui_ctx *ui, yyjson_val *a, bool next, bool prompt) {
    char line[320];
    ui_bot_auto_when(a, next, line, sizeof line);
    kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    const char *cmd = *str(a, "watch") ? str(a, "watch") : *str(a, "hook_cmd") ? str(a, "hook_cmd") : str(a, "precheck");
    if (*cmd) cui_selectable(ui, "check") { kit_text(ui, cmd, .small = true, .mono = true, .fill = true); }
    if (prompt && *str(a, "prompt")) cui_selectable(ui, "prompt") { kit_text(ui, str(a, "prompt"), .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
}

static void auto_body(cui_ctx *ui, const ui_bot *b, yyjson_val *a) {
    int64_t id = num(a, "id");
    bool on = yyjson_get_bool(yyjson_obj_get(a, "enabled")), over = !on && !num(a, "next") && (num(a, "at") || num(a, "until") || yyjson_get_bool(yyjson_obj_get(a, "once"))) && num(a, "fails") < YC_AUTO_FAILS;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, str(a, "name"), .medium = true, .fill = true, .nowrap = true);
        const char *is = on ? b->paused ? TR(bot_card_bot_paused) : NULL : over ? TR(bot_card_over) : num(a, "fails") >= YC_AUTO_FAILS ? *str(a, "watch") ? TR(bot_card_stopped_watch) : TR(bot_card_stopped) : TR(bot_off);
        if (is) kit_text(ui, is, .small = true, .tone = num(a, "fails") >= YC_AUTO_FAILS && !on ? KIT_TONE_WARNING : KIT_TONE_DIM, .nowrap = true);
    }
    auto_facts(ui, a, true, false);
    bool can = can_act(ui, id);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
        if (!over && kit_button(ui, "auto-pause", on ? TR(bot_card_pause) : TR(bot_card_resume), KIT_BUTTON_NEUTRAL, can)) { auto_set(id, yb_strdup(on ? "{\"enabled\":false}" : "{\"enabled\":true}")); act(id, cui_time(ui)); }
        if (kit_button(ui, "auto-edit", TR(bot_auto_edit), KIT_BUTTON_NEUTRAL, true)) ui_bot_automation_edit(b->id, id);
        if (kit_button(ui, "auto-delete", TR(common_remove), KIT_BUTTON_GHOST, can)) {
            yc_msg *m = yc_msg_new(CMD_AUTOMATION_DELETE);
            m->ver = (uint64_t)id;
            yc_core_send(m);
            act(id, cui_time(ui));
        }
    }
}

static char *draft_of(int64_t id) {
    for (int i = 0; i < DRAFTS_KEPT; i++) if (drafts[i].id == id) return drafts[i].text;
    int i = next_draft++ % DRAFTS_KEPT;
    drafts[i].id = id;
    drafts[i].text[0] = 0;
    return drafts[i].text;
}

static void how_it_ended(cui_ctx *ui, yyjson_val *q) {
    int state = (int)num(q, "state");
    bool own = num(q, "kind") != YC_ASK_QUESTION;
    char line[600];
    if (state == YC_ASKED_ANSWERED && !own) TRF(line, sizeof line, bot_ask_you_said, TS("answer", str(q, "answer")));
    else yb_snprintf(line, sizeof line, "%s", state == YC_ASKED_ANSWERED ? TR(bot_ask_agreed) : state == YC_ASKED_REFUSED ? own ? TR(bot_ask_refused) : TR(bot_ask_dismissed)
                                            : state == YC_ASKED_EXPIRED ? TR(bot_ask_expired) : TR(bot_ask_gone));
    kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
}

static void question_body(cui_ctx *ui, yyjson_val *q) {
    int64_t id = num(q, "id");
    cui_selectable(ui, "question") { kit_text(ui, str(q, "question"), .medium = true, .fill = true); }
    if (*str(q, "detail")) cui_selectable(ui, "detail") { kit_text(ui, str(q, "detail"), .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
    if (num(q, "state") != YC_ASKED_OPEN) { how_it_ended(ui, q); return; }
    bool can = can_act(ui, -id);
    yyjson_val *op = yyjson_obj_get(q, "options"), *x;
    size_t i, n;
    if (yyjson_arr_size(op)) cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
        yyjson_arr_foreach(op, i, n, x) {
            cui_push_id_int(ui, (int)i);
            if (kit_button(ui, "option", yyjson_get_str(x) ? yyjson_get_str(x) : "", i ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_PRIMARY, can)) { answer(id, YC_ANSWER_REPLY, (int)i, NULL); act(-id, cui_time(ui)); }
            cui_pop_id(ui);
        }
    }
    char *draft = draft_of(id);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        int f = kit_input(ui, "answer", draft, sizeof drafts[0].text, .framed = true, .placeholder = yyjson_arr_size(op) ? TR(bot_ask_or_write) : TR(bot_ask_write));
        if ((kit_button(ui, "send", TR(bot_ask_send), KIT_BUTTON_NEUTRAL, can && *draft) || (f & CUI_SUBMITTED)) && can && *draft) {
            answer(id, YC_ANSWER_REPLY, -1, draft);
            draft[0] = 0;
            act(-id, cui_time(ui));
        }
        if (kit_button_ex(ui, "dismiss", TR(bot_ask_dismiss), KIT_BUTTON_GHOST, can, TR(bot_ask_dismiss_tip))) { answer(id, YC_ANSWER_DISMISS, 0, NULL); act(-id, cui_time(ui)); }
    }
}

static void proposal_body(cui_ctx *ui, yyjson_val *root, yyjson_val *q) {   /* an automation it wants made, changed, deleted; who it is, in its own words */
    int64_t id = num(q, "id");
    yyjson_val *p = yyjson_obj_get(q, "payload"), *f = yyjson_obj_get(p, "fields"), *was = by_id(yyjson_obj_get(root, "automations"), num(p, "id"));
    const char *op = str(p, "op");
    char title[320];
    if (num(q, "kind") == YC_ASK_PURPOSE) yb_snprintf(title, sizeof title, "%s", TR(bot_ask_purpose));
    else if (!strcmp(op, "delete")) TRF(title, sizeof title, bot_ask_delete, TS("name", str(q, "question")));
    else if (!strcmp(op, "update")) TRF(title, sizeof title, bot_ask_change, TS("name", str(q, "question")));
    else TRF(title, sizeof title, bot_ask_new, TS("name", str(q, "question")));
    kit_text(ui, title, .medium = true, .fill = true);
    if (*str(q, "detail")) cui_selectable(ui, "detail") { kit_text(ui, str(q, "detail"), .small = true, .tone = KIT_TONE_MUTED, .fill = true); }   /* (who it is, in its words) */
    if (f) {
        if (*str(f, "schedule") || num(f, "at") || *str(f, "watch") || yyjson_get_bool(yyjson_obj_get(f, "hook")) || !was) auto_facts(ui, f, false, true);
        else {   /* (a change of something else: its new words) */
            if (*str(f, "precheck")) cui_selectable(ui, "check") { kit_text(ui, str(f, "precheck"), .small = true, .mono = true, .fill = true); }
            if (*str(f, "prompt")) cui_selectable(ui, "prompt") { kit_text(ui, str(f, "prompt"), .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
            if (yyjson_is_bool(yyjson_obj_get(f, "enabled"))) kit_text(ui, yyjson_get_bool(yyjson_obj_get(f, "enabled")) ? TR(bot_card_resume) : TR(bot_card_pause), .small = true, .tone = KIT_TONE_MUTED);
        }
    }
    if (num(q, "state") != YC_ASKED_OPEN) { how_it_ended(ui, q); return; }
    bool can = can_act(ui, -id);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
        if (kit_button(ui, "agree", TR(bot_ask_agree), KIT_BUTTON_PRIMARY, can)) { answer(id, YC_ANSWER_ACCEPT, 0, NULL); act(-id, cui_time(ui)); }
        if (kit_button(ui, "refuse", TR(bot_ask_refuse), KIT_BUTTON_GHOST, can)) { answer(id, YC_ANSWER_REFUSE, 0, NULL); act(-id, cui_time(ui)); }
    }
}

/* what it asks, in a box of the caller's (its card in the conversation, the overview's) */
void ui_bot_ask_body(cui_ctx *ui, yyjson_val *root, yyjson_val *q) {
    if (num(q, "kind") != YC_ASK_QUESTION) proposal_body(ui, root, q);
    else question_body(ui, q);
}

static yyjson_val *thing_of(yyjson_val *root, int64_t automation, int64_t ask) {
    return !root ? NULL : ask ? by_id(yyjson_obj_get(root, "asks"), ask) : by_id(yyjson_obj_get(root, "automations"), automation);
}

int ui_bot_card_there(const ui_bot *b, int64_t automation, int64_t ask) {
    yyjson_val *root = ui_bot_home(b->id);
    return !root ? 0 : thing_of(root, automation, ask) ? 1 : -1;
}

/* a card's inside: how the thing stands; not here yet: words and its place */
void ui_bot_card_body(cui_ctx *ui, const ui_bot *b, int64_t automation, int64_t ask, const char *words, double since) {
    yyjson_val *root = ui_bot_home(b->id), *x = thing_of(root, automation, ask);
    double now = cui_time(ui);
    if (now != drawn_at) { drawn_at = now; autos_drawn = asks_drawn = open_drawn = 0; }
    if (!x) {
        kit_text(ui, words, .small = true, .tone = KIT_TONE_DIM, .fill = true);
        if (!root) kit_skeleton(ui, "card-wait", 2, 22, 0, now - since);
    } else if (ask) { asks_drawn++; open_drawn += num(x, "state") == YC_ASKED_OPEN; ui_bot_ask_body(ui, root, x); }
    else { autos_drawn++; auto_body(ui, b, x); }
}

/* chat.c: a note with a card, drawn; false: an ordinary one (or one whose thing is not there any more: its words) */
bool ui_bot_card(cui_ctx *ui, const ui_thread *t, const ui_item *it, const char *text) {
    bool of_auto = it->title && !strncmp(it->title, "auto:", 5), of_ask = it->title && !strncmp(it->title, "ask:", 4);
    if (!of_auto && !of_ask) return false;
    const ui_bot *b = ui_bot_page_bot(t);
    if (!b) return false;
    int64_t id = strtoll(strchr(it->title, ':') + 1, NULL, 10), key = ((int64_t)1 << 61) | ((t->id & 0xffffffff) << 24) | (it->seq & 0xffffff);
    if (ui_bot_card_there(b, of_auto ? id : 0, of_ask ? id : 0) < 0) {   /* deleted since, or an old question: the note, and that it is gone */
        char line[600];
        yb_snprintf(line, sizeof line, "%s%s%s", yc_tr_core_rot(text), of_auto && !strstr(text, "core-auto-deleted") ? " \xc2\xb7 " : "", of_auto && !strstr(text, "core-auto-deleted") ? TR(bot_card_deleted) : "");
        kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .fill = true);
        return true;
    }
    double now = cui_time(ui), since = now - ui_chat_first_shown(key, now);
    float in = since >= 0.22 ? 1 : (float)(since / 0.22);
    if (in < 1) cui_request_wakeup(ui, 1.0f / 60);
    const kit_palette *p = kit_pal();
    cui_column(ui, .width = CUI_FILL, .pad = 12, .gap = 8, .bg = kit_c(p->group_bg), .border = 1, .border_color = kit_over(p->group_bg, p->popup_border), .radius = 8, .opacity = in < 0.02f ? 0.02f : in) {
        ui_bot_card_body(ui, b, of_auto ? id : 0, of_ask ? id : 0, yc_tr_core_rot(text), since);
    }
    return true;
}

void ui_bot_cards_test(int *autos, int *asks, int *open) { *autos = autos_drawn; *asks = asks_drawn; *open = open_drawn; }

/* self test: the id of the n-th open ask of a kind (RK_BOT_HOME here already), 0 none */
int64_t ui_bot_cards_test_open(int64_t bot, int kind, int n) {
    yyjson_val *root = ui_bot_home(bot), *x;
    size_t i, m;
    if (yyjson_is_arr(yyjson_obj_get(root, "asks"))) yyjson_arr_foreach(yyjson_obj_get(root, "asks"), i, m, x)
        if (num(x, "kind") == kind && num(x, "state") == YC_ASKED_OPEN && !n--) return num(x, "id");
    return 0;
}
