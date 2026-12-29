/* What one item asks of the person, answered in its card (lead_internal.h): in the list, in its own view. A button asks the core and waits for its word:
 * the card goes when the list says that nothing is asked any more. */
#include "ui/views/lead_internal.h"
#include "ui/views/threadlist_internal.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>

bool lead_asks(const ui_work *w) { return w->asked != 0; }

bool lead_sent(cui_ctx *ui, const lead_view *v, int64_t item) {
    const double left = ui_work_sent(v->project, item);
    if (left > 0) cui_request_wakeup(ui, (float)left);
    return left > 0;
}

/* a card's button; the self test presses one by its item (0: the list's own card) and its id, if it can be pressed */
static struct { int64_t item, at; const char *id; bool did; } test;   /* at: whose card is drawn */
void ui_lead_test_press(int64_t item, const char *id) { test.item = item; test.id = id; test.did = false; }
bool ui_lead_test_pressed(void) { return test.did; }

static bool button(cui_ctx *ui, const char *id, const char *label, int style, bool enabled) {
    const bool pressed = kit_button(ui, id, label, style, enabled);
    if (!test.id || test.item != test.at || strcmp(test.id, id) || !enabled) return pressed;
    test.id = NULL;
    return test.did = true;
}

/* ---- a few words about an item ---- */
#define SAYS 8   /* fields with something typed in them; past them the one used longest ago is forgotten */
static struct { int64_t item; unsigned used; int seq; char text[LEAD_SAY_CAP], sent[LEAD_SAY_CAP]; } S[SAYS];   /* sent: until the core has it */
void lead_cards_forget(void) { memset(S, 0, sizeof S); }

void lead_say(cui_ctx *ui, const lead_view *v, const ui_work *w, const char *hint, int how) {
    static unsigned clock;
    int k = -1, why = 0;
    int64_t made = 0;
    for (int i = 0; i < SAYS; i++) if (S[i].item == w->id) k = i;
    if (k < 0) {
        k = 0;
        for (int i = 1; i < SAYS; i++) if (S[i].used < S[k].used) k = i;
        S[k].item = w->id;
        S[k].text[0] = 0;
        S[k].seq = 0;
    }
    S[k].used = ++clock;
    if (S[k].seq && ui_lead_answered(S[k].seq, &why, &made)) {
        if (why && !S[k].text[0]) memcpy(S[k].text, S[k].sent, sizeof S[k].text);   /* (not taken: given back) */
        S[k].seq = 0;
        if (!why && how == LEAD_SAY_ADD) { lead_show(LEAD_LIST); lead_list_seek(made); return; }
    }
    if (S[k].seq) cui_request_wakeup(ui, 1);
    const bool wait = lead_sent(ui, v, w->id);
    bool go = false;
    cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_FILL) { go = (kit_input(ui, "say", S[k].text, sizeof S[k].text, .framed = true, .placeholder = hint, .height = 28) & CUI_SUBMITTED) != 0; }
        if (S[k].text[0]) go |= button(ui, "say-go", TR(lead_send), KIT_BUTTON_PRIMARY, !wait);
    }
    if (!go || wait || !S[k].text[strspn(S[k].text, " \t")]) return;
    memcpy(S[k].sent, S[k].text, sizeof S[k].sent);
    if (how == LEAD_SAY_ADD) {
        char about[400];   /* (for the one who does it: which one they mean) */
        lead_cut(w->title, 200, about, sizeof about);
        char *brief = yb_printf("It is about item #%lld, \"%s\", which is in the main branch already.", (long long)w->id, about);
        S[k].seq = ui_work_add(v->project, v->group ? w->project : 0, S[k].text, brief, 0, true);
        free(brief);
    } else S[k].seq = how == LEAD_SAY_RETURN ? ui_work_judge(v->project, w->id, false, S[k].text) : ui_work_send(v->project, YC_WORKCMD_SAY, w->id, S[k].text);
    S[k].text[0] = 0;
}

/* ---- the parts of a card ---- */

typedef struct { char text[400]; bool hovered; } from_paint;
static void paint_from(cui_ctx *ui, cui_rect r, void *user) {
    const from_paint *f = user;
    const kit_palette *p = kit_pal();
    ui_faded_text(ui, r.x, r.x + r.w, r, KIT_FONT_SMALL, f->hovered ? p->text : p->text_muted, p->group_bg, f->text);
}

static void from(cui_ctx *ui, const lead_view *v, const ui_work *w, const char *first) {   /* which one it is about, to its own view; first: said in its title's place, which is under it */
    from_paint f;
    memset(&f, 0, sizeof f);
    lead_join(f.text, sizeof f.text, first ? first : w->title, lead_repo(v, w->project));
    f.hovered = kit_hovering(ui, "from");
    if (kit_painted(ui, "from", CUI_FILL, CUI_PX(17), paint_from, &f, sizeof f).clicked) lead_show_item(w->id);
    if (f.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
}

static void asks(cui_ctx *ui, const char *text) { kit_text(ui, text, .medium = true, .fill = true, .anywhere = true); }
static void says(cui_ctx *ui, const char *text) { if (text && *text) kit_text(ui, text, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true); }

#define REPORT_SHOWN 280   /* bytes of its account in a card: its view has it whole */
static void report(cui_ctx *ui, const ui_work *w, bool own) {
    if (own || !*w->report) return;   /* (its own view has it under the card) */
    char s[REPORT_SHOWN + 8];
    lead_cut(yc_tr_core_rot(w->report), REPORT_SHOWN, s, sizeof s);
    says(ui, s);
}

static const char *held_up(const lead_view *v, int64_t item) {   /* the first that waits for it, "" none */
    for (int i = 0; v->list && i < v->list->n; i++)
        for (int k = 0; k < v->list->works[i].nafter; k++) if (v->list->works[i].after[k] == item) return v->list->works[i].title;
    return "";
}

#define BUTTONS(ui) cui_row((ui), .width = CUI_FILL, .gap = 8, .wrap = true)

static void drop(cui_ctx *ui, const lead_view *v, const ui_work *w, const char *label, bool wait) {
    if (button(ui, "drop", label, KIT_BUTTON_GHOST, !wait)) ui_work_drop(v->project, w->id);
}
static void swap(cui_ctx *ui, const lead_view *v, const ui_work *w, bool wait) { if (button(ui, "swap", TR(lead_swap), KIT_BUTTON_NEUTRAL, !wait)) lead_ask_swap(v, w); }
static void changes(cui_ctx *ui, const ui_work *w) { if (lead_can_open(w->thread) && button(ui, "changes", TR(lead_see_changes), KIT_BUTTON_NEUTRAL, true)) lead_show_changes(w->thread); }

void lead_card(cui_ctx *ui, const lead_view *v, const ui_work *w, bool own) {
    test.at = w->id;
    const int64_t p = v->project;
    const bool wait = lead_sent(ui, v, w->id), keeper = v->l && v->l->keeper;
    char s[400];
    ui_thread *t = model_thread(w->thread);
    LEAD_CARD(ui) {
        if (!own && w->why != YC_WAIT_JUDGE) from(ui, v, w, NULL);
        switch (w->why) {
        case YC_WAIT_PERMIT:
            if (t && t->pending > 0) ui_ask_body(ui, t, lead_show_thread);
            else {   /* (the request is on its way, or answered just now) */
                asks(ui, TR(lead_permit));
                if (t) BUTTONS(ui) { if (button(ui, "open", TR(lead_open_thread), KIT_BUTTON_NEUTRAL, true)) lead_show_thread(w->thread); }
            }
            break;
        case YC_WAIT_COMMAND:
            asks(ui, TR(lead_command));
            cui_box(ui, .width = CUI_FILL, .pad_x = 8, .pad_y = 6, .radius = 6, .bg = kit_c(kit_pal()->editor_bg)) { kit_text(ui, w->command, .small = true, .mono = true, .fill = true, .anywhere = true); }
            BUTTONS(ui) {
                if (button(ui, "allow", TR(lead_allow), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_AGREE, w->id, w->command);
                drop(ui, v, w, TR(lead_drop), wait);
            }
            break;
        case YC_WAIT_TAKEN:
            if (!own) asks(ui, TR(lead_taken));   /* (in its own view what it waits for is said over the card, here and below) */
            says(ui, TR(lead_taken_says));
            BUTTONS(ui) {
                if (button(ui, "back", TR(lead_give_back), KIT_BUTTON_PRIMARY, t != NULL)) ui_cmd(CMD_HANDBACK, 0, w->thread, NULL, NULL, 0, 0);
                if (t && button(ui, "open", TR(lead_open_thread), KIT_BUTTON_NEUTRAL, true)) lead_show_thread(w->thread);
            }
            break;
        case YC_WAIT_STOPPED:
            if (!own) asks(ui, TR(lead_halted));
            BUTTONS(ui) {
                if (button(ui, "resume", TR(lead_resume), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_SAY, w->id, TR(lead_resume_words));
                swap(ui, v, w, wait);
                drop(ui, v, w, TR(lead_drop), wait);
            }
            lead_say(ui, v, w, TR(lead_tell_how), LEAD_SAY_TELL);
            break;
        case YC_WAIT_HELD:
            if (!own) asks(ui, TR(lead_held));
            says(ui, TR(lead_held_says));
            BUTTONS(ui) {
                if (button(ui, "start", TR(lead_start), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_READY, w->id, NULL);
                if (button(ui, "later", TR(lead_put_off), KIT_BUTTON_NEUTRAL, !wait)) ui_work_send(p, YC_WORKCMD_LATER, w->id, NULL);
            }
            break;
        case YC_WAIT_STUCK:
            if (!own) asks(ui, TR(lead_stuck));
            report(ui, w, own);
            if (keeper && w->flags & (YC_WORKF_SILENT | YC_WORKF_NUDGED)) says(ui, TR(lead_silent));
            else if (keeper && w->fails > 1) says(ui, TR(lead_stuck_lead));
            BUTTONS(ui) {
                if (button(ui, "again", TR(lead_again), KIT_BUTTON_PRIMARY, !wait)) ui_work_start(p, w->id);
                swap(ui, v, w, wait);
                drop(ui, v, w, TR(lead_drop), wait);
            }
            lead_say(ui, v, w, TR(lead_tell_how), LEAD_SAY_TELL);
            break;
        case YC_WAIT_GONE:
            asks(ui, TR(lead_gone));
            if (*w->gone_title) { TRF(s, sizeof s, lead_gone_says, TS("title", w->gone_title)); says(ui, s); }
            else says(ui, TR(lead_gone_one));
            BUTTONS(ui) {
                if (button(ui, "anyway", TR(lead_anyway), KIT_BUTTON_PRIMARY, !wait)) ui_work_anyway(p, w->id);
                drop(ui, v, w, TR(lead_drop), wait);
            }
            break;
        case YC_WAIT_JUDGE:
            if (!own) { from(ui, v, w, TR(lead_done_look)); asks(ui, w->title); }
            report(ui, w, own);
            if (w->flags & YC_WORKF_LOOSE) kit_text(ui, TR(lead_loose), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
            else if (w->flags & YC_WORKF_SILENT) says(ui, TR(lead_silent));
            BUTTONS(ui) {
                if (!(w->flags & YC_WORKF_LOOSE) && button(ui, "fine", TR(lead_fine), KIT_BUTTON_PRIMARY, !wait)) ui_work_judge(p, w->id, true, NULL);
                changes(ui, w);
            }
            lead_say(ui, v, w, w->flags & YC_WORKF_LOOSE ? TR(lead_tell_how) : TR(lead_wrong), LEAD_SAY_RETURN);
            break;
        case YC_WAIT_YES:
            TRF(s, sizeof s, lead_idea_holds, TS("title", held_up(v, w->id)));
            asks(ui, s);
            BUTTONS(ui) {
                if (button(ui, "yes", TR(lead_yes), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_YES, w->id, NULL);
                drop(ui, v, w, TR(lead_no), wait);
            }
            break;
        case YC_WAIT_LOOK:
            TRF(s, sizeof s, lead_looked_holds, TS("title", held_up(v, w->id)));
            asks(ui, s);
            report(ui, w, own);
            BUTTONS(ui) {
                if (button(ui, "fine", TR(lead_fine), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_LOOKED, w->id, NULL);
                changes(ui, w);
            }
            lead_say(ui, v, w, TR(lead_wrong), LEAD_SAY_TELL);
            break;
        case YC_WAIT_MERGE:
            TRF(s, sizeof s, lead_holds, TS("title", held_up(v, w->id)));
            asks(ui, s);
            TRF(s, sizeof s, lead_merge, TN("n", 1));
            BUTTONS(ui) {
                if (keeper && button(ui, "merge", s, KIT_BUTTON_PRIMARY, !wait)) lead_ask_merge(v, &w->id, 1);
                if (button(ui, "merged", TR(lead_merged), KIT_BUTTON_NEUTRAL, !wait)) ui_work_send(p, YC_WORKCMD_MERGED, w->id, NULL);
            }
            break;
        default:
            lead_waits(v, w, s, sizeof s);
            asks(ui, s);
            break;
        }
    }
}

void lead_broken_card(cui_ctx *ui, const lead_view *v) {
    test.at = 0;
    cui_push_id(ui, "broken");
    LEAD_CARD(ui) {
        asks(ui, TR(lead_broken));
        says(ui, TR(lead_broken_says));
        BUTTONS(ui) { if (button(ui, "go-on", TR(lead_go_on), KIT_BUTTON_PRIMARY, !lead_sent(ui, v, 0))) ui_lead_send(v->project, YC_LEADCMD_PAUSE, 0, 0, NULL); }
    }
    cui_pop_id(ui);
}
