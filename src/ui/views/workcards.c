/* What one item asks of the person (lead_internal.h): over the message box of its conversation, in the panel for one that has none. What is not a button is said
 * in the message box. A button asks the core and waits for its word: the card goes when the list says that nothing is asked any more. */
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

/* ---- the parts of a card ---- */

static void asks(cui_ctx *ui, const char *text) { kit_text(ui, text, .medium = true, .fill = true, .anywhere = true); }
static void says(cui_ctx *ui, const char *text) { if (text && *text) kit_text(ui, text, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true); }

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

void lead_card(cui_ctx *ui, const lead_view *v, const ui_work *w) {
    test.at = w->id;
    const int64_t p = v->project;
    const bool wait = lead_sent(ui, v, w->id), keeper = v->l && v->l->keeper;
    char s[400];
    LEAD_CARD(ui) {
        switch (w->why) {
        case YC_WAIT_COMMAND:
            asks(ui, TR(lead_command));
            cui_box(ui, .width = CUI_FILL, .pad_x = 8, .pad_y = 6, .radius = 6, .bg = kit_c(kit_pal()->editor_bg)) { kit_text(ui, w->command, .small = true, .mono = true, .fill = true, .anywhere = true); }
            BUTTONS(ui) {
                if (button(ui, "allow", TR(lead_allow), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_AGREE, w->id, w->command);
                drop(ui, v, w, TR(lead_drop), wait);
            }
            break;
        case YC_WAIT_STOPPED:
            asks(ui, TR(lead_halted));
            BUTTONS(ui) {
                if (button(ui, "resume", TR(lead_resume), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_SAY, w->id, TR(lead_resume_words));
                swap(ui, v, w, wait);
                drop(ui, v, w, TR(lead_drop), wait);
            }
            break;
        case YC_WAIT_HELD:
            asks(ui, TR(lead_held));
            says(ui, TR(lead_held_says));
            BUTTONS(ui) {
                if (button(ui, "start", TR(lead_start), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_READY, w->id, NULL);
                if (button(ui, "later", TR(lead_put_off), KIT_BUTTON_NEUTRAL, !wait)) ui_work_send(p, YC_WORKCMD_LATER, w->id, NULL);
            }
            break;
        case YC_WAIT_STUCK:
            asks(ui, TR(lead_stuck));
            says(ui, w->thread ? NULL : yc_tr_core_rot(w->report));   /* (its conversation says it itself) */
            if (keeper && w->flags & (YC_WORKF_SILENT | YC_WORKF_NUDGED)) says(ui, TR(lead_silent));
            else if (keeper && w->fails > 1) says(ui, TR(lead_stuck_lead));
            BUTTONS(ui) {
                if (button(ui, "again", TR(lead_again), KIT_BUTTON_PRIMARY, !wait)) ui_work_start(p, w->id);
                swap(ui, v, w, wait);
                drop(ui, v, w, TR(lead_drop), wait);
            }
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
            asks(ui, TR(lead_done_look));
            if (w->flags & YC_WORKF_LOOSE) kit_text(ui, TR(lead_loose), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
            else if (w->flags & YC_WORKF_SILENT) says(ui, TR(lead_silent));
            BUTTONS(ui) {
                if (!(w->flags & YC_WORKF_LOOSE) && button(ui, "fine", TR(lead_fine), KIT_BUTTON_PRIMARY, !wait)) ui_work_judge(p, w->id, true, NULL);
                changes(ui, w);
            }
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
            BUTTONS(ui) {
                if (button(ui, "fine", TR(lead_fine), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_LOOKED, w->id, NULL);
                changes(ui, w);
            }
            break;
        case YC_WAIT_MERGE:
            TRF(s, sizeof s, lead_holds, TS("title", held_up(v, w->id)));
            asks(ui, s);
            BUTTONS(ui) {
                if (button(ui, "merge", TR(lead_merge), KIT_BUTTON_PRIMARY, !wait)) ui_work_merge(p, w->id, false);
                changes(ui, w);
                if (button(ui, "merged", TR(lead_merged), KIT_BUTTON_GHOST, !wait)) ui_work_send(p, YC_WORKCMD_MERGED, w->id, NULL);
            }
            break;
        case YC_WAIT_UNMERGED: {
            const bool branch = w->land == YC_LAND_BRANCH;
            asks(ui, TR(lead_w_unmerged));
            says(ui, yc_tr_core_rot(w->unmerged));
            if (w->land == YC_LAND_DIRTY || w->land == YC_LAND_STATE || branch) says(ui, TR(lead_unmerged_goes));
            BUTTONS(ui) {
                if (button(ui, "merge", branch ? TR(lead_merge_anyway) : TR(lead_again), KIT_BUTTON_PRIMARY, !wait)) ui_work_merge(p, w->id, branch);
                if (button(ui, "merged", TR(lead_merged), KIT_BUTTON_GHOST, !wait)) ui_work_send(p, YC_WORKCMD_MERGED, w->id, NULL);
            }
            break;
        }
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
