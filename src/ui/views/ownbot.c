/* The rows of what a bot did with its own tools, in its own conversation (plan 25, docs/design/agent/own-tools.md OT9). An
 * automation it made or changed and what it asks its owner are the card that says how the thing stands now (botcards.c's), under
 * a line that says what was done; the note that used to come after with the same card is not added then (core/mcp/owncall.c
 * yc_owncall_card; an older conversation still has it, its row is the plain one). What it remembered goes to its memory. The
 * rows themselves are ownrow.c's, which asks here for these tools' words and ways. */
#include "ui/views/chat_internal.h"
#include <string.h>

bool ui_ownbot_is(int tool) { return tool >= YC_OWN_AUTOS && tool <= YC_OWN_REPLY; }

typedef struct { int now, done, fail, asked; } words;   /* asked: its owner is to agree first ("waiting"), -1 not one that is */
static const words WORDS[] = {   /* from YC_OWN_AUTOS */
    { TR_chat_own_autos_now, TR_chat_own_autos_done, TR_chat_own_autos_fail, -1 },
    { TR_chat_own_auto_new_now, TR_chat_own_auto_new_done, TR_chat_own_auto_new_fail, TR_chat_own_auto_new_ask },
    { TR_chat_own_auto_change_now, TR_chat_own_auto_change_done, TR_chat_own_auto_change_fail, TR_chat_own_auto_change_ask },
    { TR_chat_own_auto_delete_now, TR_chat_own_auto_delete_done, TR_chat_own_auto_delete_fail, TR_chat_own_auto_delete_ask },
    { TR_chat_own_ask_now, TR_chat_own_ask_done, TR_chat_own_ask_fail, -1 },
    { TR_chat_own_purpose_now, TR_chat_own_purpose_done, TR_chat_own_purpose_fail, TR_chat_own_purpose_ask },
    { TR_chat_own_remember_now, TR_chat_own_remember_done, TR_chat_own_remember_fail, TR_chat_own_remember_ask },
    { TR_chat_own_forget_now, TR_chat_own_forget_done, TR_chat_own_forget_fail, -1 },
    { TR_chat_own_reply_now, TR_chat_own_reply_done, TR_chat_own_reply_fail, -1 },
};

static bool is_auto(int tool) { return tool == YC_OWN_AUTO_NEW || tool == YC_OWN_AUTO_CHANGE || tool == YC_OWN_AUTO_DELETE; }

static void first_line(char *out, size_t cap, const char *s) {
    s += strspn(s, " \n\r\t");
    size_t n = strcspn(s, "\r\n");
    if (n >= cap) n = yb_utf8_cut(s, n, cap - 1);
    memcpy(out, s, n);
    out[n] = 0;
}

void ui_ownbot_phrase(const ui_item *it, const yc_own *o, bool running, bool bad, kit_tool_row *rp) {
    const words *w = &WORDS[o->tool - YC_OWN_AUTOS];
    bool asked = !running && !bad && w->asked >= 0 && !strcmp(o->end, "waiting");
    rp->icon = o->tool == YC_OWN_AUTOS ? KIT_TK_LIST : KIT_TK_OTHER;
    rp->mark = running ? 1 : bad ? 3 : 2;
    rp->verb[0] = rp->arg[0] = rp->meta[0] = 0;
    char to[64];
    yb_snprintf(to, sizeof to, "%s", o->tool != YC_OWN_REPLY ? "" : o->name[0] ? o->name : TR(chat_own_reply_there));   /* (the channel's name comes with its end) */
    yc_tr_fmt(rp->verb, sizeof rp->verb, running ? w->now : bad ? w->fail : asked ? w->asked : w->done, 1, (const yc_targ[]){ TS("name", to) });
    if (bad) first_line(rp->arg, sizeof rp->arg, it->output ? it->output : "");
    else if (o->tool != YC_OWN_AUTOS) first_line(rp->arg, sizeof rp->arg, is_auto(o->tool) && o->name[0] ? o->name : o->line);
}

/* ---- where they go ---- */

bool ui_ownbot_goes(const ui_thread *t, const yc_own *o, const char **tip) {
    *tip = NULL;
    if (!ui_bot_page_bot(t) || o->tool == YC_OWN_ASK || o->tool == YC_OWN_REPLY) return false;
    *tip = o->tool == YC_OWN_REMEMBER || o->tool == YC_OWN_FORGET ? TR(chat_own_to_memory) : o->tool == YC_OWN_PURPOSE ? TR(chat_own_to_bot) : TR(chat_own_to_autos);
    return true;
}

static int went;   /* self test: the tool of the row last followed */
int ui_ownbot_test_went(void) { int w = went; went = 0; return w; }

void ui_ownbot_go(const ui_thread *t, const yc_own *o) {
    const ui_bot *b = ui_bot_page_bot(t);
    if (!b) return;
    if (o->tool == YC_OWN_REMEMBER || o->tool == YC_OWN_FORGET) ui_bot_memory(b->id);
    else if (o->tool == YC_OWN_PURPOSE) ui_bot_settings_open(b->id);
    else ui_bot_automations(b->id);
    went = o->tool;
}

/* ---- the cards ---- */

bool ui_ownbot_carded(const ui_thread *t, const yc_own *o) {
    const ui_bot *b = o->automation > 0 || o->ask > 0 ? ui_bot_page_bot(t) : NULL;
    return b && ui_bot_card_there(b, o->ask ? 0 : o->automation, o->ask) >= 0;   /* (gone since, or an old question: the row alone) */
}

void ui_ownbot_card(cui_ctx *ui, ui_thread *t, ui_item *it, const yc_own *o, kit_tool_row *rp) {
    const ui_bot *b = ui_bot_page_bot(t);
    int64_t key = ui_chat_item_key(t, it);
    bool open = ui_chat_item_open(key, false);
    rp->arg[0] = 0;   /* (the card says which) */
    rp->now = kit_anim_time(ui);
    rp->chevron = (it->input && *it->input) || (it->output && *it->output);
    rp->angle = ui_chat_chevron(ui, key, open);
    rp->hovered = kit_hovering(ui, "row");
    if (rp->mark == 1) kit_wake_anim(ui, 0);
    cui_column(ui, .width = CUI_FILL, .radius = 8, .pad_x = 6, .pad_y = 6, .gap = 2, .border = 1, .border_color = kit_c(kit_pal()->border)) {
        if (kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, rp, sizeof *rp).clicked && rp->chevron) ui_chat_item_toggle(key, open, cui_time(ui));
        if (open && rp->chevron) ui_chat_tool_body(ui, t, it);
        cui_column(ui, .width = CUI_FILL, .pad_left = 26, .pad_right = 6, .pad_bottom = 6, .gap = 8) {
            ui_bot_card_body(ui, b, o->ask ? 0 : o->automation, o->ask, o->name[0] ? o->name : o->line, cui_time(ui) - ui_chat_first_shown(-key - 3000000019LL, cui_time(ui)));
        }
    }
}
