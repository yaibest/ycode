/* A request a conversation stopped on, answered where that is not in front: a card of the bot page's overview (bothome.c), of a project's list of
 * work (workcards.c). What it is about, its words cut to a few lines, its options as buttons; one that is a form, or too long to be
 * allowed from here, is answered in its conversation. */
#include "ui/ui_internal.h"
#include <stdlib.h>
#include <string.h>

static struct { int64_t thread; int ask; double at; } acted;   /* one answered: its buttons wait for the core's word */
#define ACTED_SECONDS 2.0
#define OWN_WORDS 800   /* bytes of such a request shown here */

void ui_ask_body(cui_ctx *ui, ui_thread *t, void (*open)(int64_t thread)) {
    ui_ask_option o[UI_ASK_OPTIONS];
    int n = ui_ask_is_form(t) ? 0 : ui_ask_options(t, o, UI_ASK_OPTIONS);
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
        kit_text(ui, line, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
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
        if (!n && kit_button(ui, "ask-open", TR(bothome_open), KIT_BUTTON_PRIMARY, true)) open(t->id);   /* (questions: a form, in the conversation) */
    }
}
