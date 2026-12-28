/* The list of work's dialogs (lead_internal.h): someone else does an item; what was decided for the person changed; and a conversation handed over to the
 * main one, which the core first asks about when something of it would be left behind, or when they had told it to wait (docs/design/lead/lead.md LD9). */
#include "ui/views/lead_internal.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>

/* ---- someone else does it ---- */
static struct { bool open; int64_t project, item; char title[204]; lead_who w; } SW;

void lead_ask_swap(const lead_view *v, const ui_work *w) {
    memset(&SW, 0, sizeof SW);
    SW.open = true;
    SW.project = v->project;
    SW.item = w->id;
    lead_cut(w->title, sizeof SW.title - 4, SW.title, sizeof SW.title);
    const ui_thread *t = model_thread(w->thread);   /* begins at the one it has now: the same again, from the start, is a choice too */
    if (w->who.set) SW.w = lead_who_from(&w->who);
    else if (t && t->role) yb_snprintf(SW.w.role, sizeof SW.w.role, "%s", t->role);
    else yb_snprintf(SW.w.agent, sizeof SW.w.agent, "%s", t && t->agent ? t->agent : ui_default_agent());
}

static void swap_dialog(cui_ctx *ui) {
    char says[400];
    TRF(says, sizeof says, lead_swap_says, TS("title", SW.title));
    kit_dialog(ui, TR(lead_swap_title), &SW.open, .width = 420, .description = says) {
        lead_who_field(ui, &SW.w, NULL);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "swap-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) SW.open = false;
            if (kit_button(ui, "swap-go", TR(lead_swap_ok), KIT_BUTTON_PRIMARY, SW.w.role[0] || SW.w.agent[0])) {
                char *who = lead_who_json(&SW.w);
                ui_work_who_set(SW.project, SW.item, who);
                free(who);
                SW.open = false;
            }
        }
    }
}

/* ---- what was decided for them changed: an item before all others ---- */
#define WHAT_CAP 600
static struct { bool open; int64_t project, item, in; char title[204], what[WHAT_CAP], undo[WHAT_CAP], want[LEAD_SAY_CAP]; } CH;

void lead_ask_change(const lead_view *v, int64_t item, int64_t in, const char *title, const char *what, const char *undo) {
    memset(&CH, 0, sizeof CH);
    CH.open = true;
    CH.project = v->project;
    CH.item = item;
    CH.in = v->group ? in : 0;
    lead_cut(title, sizeof CH.title - 4, CH.title, sizeof CH.title);
    lead_cut(what, WHAT_CAP - 4, CH.what, WHAT_CAP);
    lead_cut(undo, WHAT_CAP - 4, CH.undo, WHAT_CAP);
}

static void change_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(lead_change_title), &CH.open, .width = 460, .description = CH.title[0] ? CH.title : NULL) {
        cui_column(ui, .width = CUI_FILL, .gap = 12) {
            cui_column(ui, .width = CUI_FILL, .gap = 2) {
                kit_text(ui, CH.what, .fill = true, .anywhere = true);
                if (CH.undo[0]) {
                    char s[WHAT_CAP + 40];
                    TRF(s, sizeof s, lead_undo_how, TS("how", CH.undo));
                    kit_text(ui, s, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
                }
            }
            cui_column(ui, .width = CUI_FILL, .gap = 5) {
                LEAD_HEAD(ui, TR(lead_change_want));
                kit_textarea(ui, "change-want", CH.want, sizeof CH.want, .framed = true, .autofocus = true, .placeholder = TR(lead_change_hint), .height = 64);
                kit_text(ui, TR(lead_change_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
            }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "change-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) CH.open = false;
            if (kit_button(ui, "change-go", TR(lead_change_ok), KIT_BUTTON_PRIMARY, true)) {
                char *text = cui_frame_alloc(ui, WHAT_CAP + LEAD_SAY_CAP + 80);
                if (CH.want[strspn(CH.want, " \n\t")]) TRF(text, WHAT_CAP + LEAD_SAY_CAP + 80, lead_change_to, TS("what", CH.what), TS("want", CH.want));
                else TRF(text, WHAT_CAP + LEAD_SAY_CAP + 80, lead_change_back, TS("what", CH.what));
                yb_buf b = { 0 };   /* (for the one who does it: where it was decided, how it is undone) */
                char at[80];
                if (CH.item) { yb_snprintf(at, sizeof at, "It was decided for the person in item #%lld", (long long)CH.item); yb_buf_puts(&b, at); }
                if (CH.item && CH.title[0]) { yb_buf_puts(&b, ", \""); yb_buf_puts(&b, CH.title); yb_buf_puts(&b, "\""); }
                if (CH.item) yb_buf_puts(&b, ". ");
                if (CH.undo[0]) { yb_buf_puts(&b, "To undo it: "); yb_buf_puts(&b, CH.undo); }
                char *brief = yb_buf_take(&b);
                ui_work_add(CH.project, CH.in, text, brief, 0, true);
                free(brief);
                CH.open = false;
            }
        }
    }
}

/* ---- a conversation handed over ---- */
#define FILES_ROW 22.0f
#define FILES_HIGH 176.0f
static struct { bool open; int ask, seq, sure, more; int64_t project, thread; char title[204]; char *files; char held[600]; } HD;   /* ask: YC_LEADNO_DIRTY, _MAYBE, _HELD; more: files not named */

static void hand(void) { HD.open = false; HD.seq = ui_work_hand(HD.project, HD.thread, HD.sure); }

void ui_lead_hand(int64_t thread, int64_t project) {
    const ui_thread *t = model_thread(thread);
    if (!t) return;
    free(HD.files);
    memset(&HD, 0, sizeof HD);
    HD.project = project;
    HD.thread = thread;
    lead_cut(t->title, sizeof HD.title - 4, HD.title, sizeof HD.title);
    hand();
}

bool ui_lead_hand_answer(const yc_msg *m) {   /* EV_LEAD_DONE; true: asked here, not said as a refusal */
    if (!HD.seq || m->seq != HD.seq) return false;
    HD.seq = 0;
    if (m->i1 == YC_LEADNO_OK) {
        char s[400];
        TRF(s, sizeof s, lead_hand_ok, TS("title", HD.title));
        yb_replace(&M.toast_text, s);
        M.toast_tone = 0;
        return true;
    }
    if (m->i1 != YC_LEADNO_DIRTY && m->i1 != YC_LEADNO_MAYBE && m->i1 != YC_LEADNO_HELD) return false;
    HD.ask = m->i1;
    HD.open = true;
    free(HD.files);
    HD.files = NULL;
    HD.more = 0;
    if (m->i1 == YC_LEADNO_HELD) { lead_cut(m->s1, sizeof HD.held - 4, HD.held, sizeof HD.held); return true; }
    HD.files = yb_strdup(m->s1 ? m->s1 : "");
    int n = 0;
    for (const char *p = HD.files; *p; p += strcspn(p, "\n"), p += *p == '\n') n++;
    HD.more = m->i2 > n ? m->i2 - n : 0;
    return true;
}

static void hand_dialog(cui_ctx *ui) {
    char title[300], s[80];
    TRF(title, sizeof title, lead_hand_title, TS("title", HD.title));
    const bool held = HD.ask == YC_LEADNO_HELD, dirty = HD.ask == YC_LEADNO_DIRTY;
    kit_dialog(ui, title, &HD.open, .width = 460, .description = held ? TR(lead_hand_held) : dirty ? TR(lead_hand_dirty) : TR(lead_hand_maybe)) {
        if (held) {
            cui_column(ui, .width = CUI_FILL, .gap = 10) {
                cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL) {
                    cui_box(ui, .width = CUI_PX(2), .height = CUI_FILL, .radius = 1, .bg = kit_c(kit_pal()->popup_border)) {}
                    cui_box(ui, .width = CUI_FILL, .pad_left = 11) { kit_text(ui, HD.held, .fill = true, .anywhere = true); }
                }
                kit_text(ui, TR(lead_hand_held_says), .tone = KIT_TONE_MUTED, .fill = true);
            }
        } else if (HD.files) {
            int n = 0;
            for (const char *p = HD.files; *p; p += strcspn(p, "\n"), p += *p == '\n') n++;
            const float h = (float)(n + (HD.more > 0)) * FILES_ROW;
            cui_scroll(ui, .id = "hand-files", .width = CUI_FILL, .height = CUI_PX(h > FILES_HIGH ? FILES_HIGH : h)) {
                cui_column(ui, .width = CUI_FILL) {
                    for (const char *p = HD.files; *p;) {
                        const size_t k = strcspn(p, "\n");
                        char *path = cui_frame_alloc(ui, k + 1);
                        memcpy(path, p, k);
                        path[k] = 0;
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(FILES_ROW), .align = CUI_ALIGN_CENTER) { kit_text(ui, path, .small = true, .mono = true, .nowrap = true, .fill = true); }
                        p += k;
                        p += *p == '\n';
                    }
                    if (HD.more) {
                        TRF(s, sizeof s, lead_hand_files_more, TN("n", HD.more));
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(FILES_ROW), .align = CUI_ALIGN_CENTER) { kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
                    }
                }
            }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "hand-cancel", dirty ? TR(lead_hand_close) : TR(common_cancel), dirty ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_GHOST, true)) HD.open = false;
            if (held && kit_button(ui, "hand-later", TR(lead_hand_wait), KIT_BUTTON_NEUTRAL, true)) { HD.sure |= YC_HAND_LATER; hand(); }
            if (held && kit_button(ui, "hand-now", TR(lead_hand_now), KIT_BUTTON_PRIMARY, true)) { HD.sure |= YC_HAND_NOW; hand(); }
            if (!held && !dirty && kit_button(ui, "hand-sure", TR(lead_hand_anyway), KIT_BUTTON_PRIMARY, true)) { HD.sure |= YC_HAND_SURE; hand(); }
        }
    }
}

void ui_lead_dialogs(cui_ctx *ui) {
    if (SW.open) swap_dialog(ui);
    if (CH.open) change_dialog(ui);
    if (HD.open) hand_dialog(ui);
}

void lead_dialogs_forget(void) {
    SW.open = CH.open = HD.open = false;
    HD.seq = 0;
}

/* ---- self test ---- */
int ui_lead_test_asks(void) { return HD.open ? HD.ask : 0; }
void ui_lead_test_hand(int sure) { if (!sure) { HD.open = false; return; } HD.sure |= sure; hand(); }
void ui_lead_test_ask(int what, int64_t item) {   /* one opened as from its button: 1 another for that item, 2 what was decided undone; 0 they are closed */
    const ui_lead *l = ui_lead_at(0);
    SW.open = CH.open = HD.open = false;
    if (!what || !l) return;
    const lead_view v = { .project = l->project, .p = model_project(l->project), .l = l, .list = ui_lead_list_use(l->project, NULL), .hand = ui_lead_by_hand(l) };
    const ui_work *w = ui_work_in(v.list, item);
    if (what == 1 && w) lead_ask_swap(&v, w);
    if (what == 2) lead_ask_change(&v, 1, 0, "Fix the time zone in the export", "Dates are shown in the reader's own time zone", "Say so, and it is one line to change back");
}
bool ui_lead_test_swap(int64_t item, const char *agent) {   /* as if picked in the dialog, and pressed; false: it is not open for that one */
    if (!SW.open || SW.item != item) return false;
    memset(&SW.w, 0, sizeof SW.w);
    yb_snprintf(SW.w.agent, sizeof SW.w.agent, "%s", agent);
    char *who = lead_who_json(&SW.w);
    ui_work_who_set(SW.project, SW.item, who);
    free(who);
    SW.open = false;
    return true;
}
