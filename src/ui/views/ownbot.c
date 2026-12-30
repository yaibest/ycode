/* The rows of what a bot did with its own tools, in its own conversation (plan 25, docs/design/agent/own-tools.md OT9). An
 * automation it made or changed and what it asks its owner are the card that says how the thing stands now (botcards.c's), under
 * a line that says what was done; the note that used to come after with the same card is not added then (core/mcp/owncall.c
 * yc_owncall_card; an older conversation still has it, its row is the plain one). What it remembered goes to its memory. The
 * rows themselves are ownrow.c's, which asks here for these tools' words and ways. */
#include "ui/views/chat_internal.h"
#include <string.h>

/* ---- where they go ---- */

bool ui_ownbot_goes(const ui_thread *t, const yc_own *o, const char **tip) {
    *tip = NULL;
    if (!ui_bot_page_bot(t) || o->tool == YC_OWN_ASK || o->tool == YC_OWN_REPLY || o->tool == YC_OWN_INTRO) return false;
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
        cui_column(ui, .width = CUI_FILL, .pad_left = UI_UNDER_ROW, .pad_right = 6, .pad_bottom = 6, .gap = 8) {
            ui_bot_card_body(ui, b, o->ask ? 0 : o->automation, o->ask, o->name[0] ? o->name : o->line, cui_time(ui) - ui_chat_first_shown(-key - 3000000019LL, cui_time(ui)));
        }
    }
}
