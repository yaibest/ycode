/* The agent's questions to the person (Claude's AskUserQuestion, Codex's request_user_input; proto/msg.h
 * YC_QUESTIONS_KEY), in the composer's place as the request card is (views/chat.c ask_card), as a form: a question
 * at a time ("1 of 3"), its header, its text, its options as rows (a number each, the label and its description;
 * one or any of them), a field for an answer of one's own when the agent takes one. A click on an option of a
 * one-answer question goes on to the next a moment later (the last: answers them all); Back and Next go between
 * them. The keys, while no field has them: 1-9 choose, Return goes on (or answers), Esc skips them all.
 * Long text scrolls in the card (at most half the pane, ui_ask_body_most); the head and the buttons stay seen.
 * The answer goes as "answers:" and {question id: [labels, or the typed text]} (core/state.c yc_question_answers). */
#include "ui/ui_internal.h"
#include <cui/cui_app.h>
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q_SLOTS 4          /* forms being filled at once (threads waiting, each its draft kept); past it the oldest is dropped */
#define Q_AUTO_NEXT 0.2    /* seconds between a click on a one-answer option and going on: the choice is seen */
#define Q_OTHER_CAP 1024   /* a typed answer, bytes (the core takes up to YC_ANSWER_TEXT) */

typedef struct {
    const char *id, *header, *text;
    bool multi, other, secret;
    int nopt;
    const char *label[YC_QUESTION_OPTIONS], *desc[YC_QUESTION_OPTIONS];
} q_question;

/* one request's form and what was chosen in it; the strings point into doc, which the slot owns */
typedef struct {
    int64_t thread;
    int seq;
    size_t len;                          /* its form's length: the same request (with the thread and seq) */
    yyjson_doc *doc;
    q_question q[YC_QUESTIONS];
    int nq, at;                          /* the questions, the one shown */
    uint32_t sel[YC_QUESTIONS];          /* the options chosen, a bit each */
    char other[YC_QUESTIONS][Q_OTHER_CAP];
    bool typed[YC_QUESTIONS];            /* a one-answer question: the typed text is its answer, not an option */
    double go_at;                        /* a click chose: going on at this time (0 not) */
    double turned;                       /* when `at` changed: the new question fades in */
    unsigned used;
} q_form;

static q_form forms[Q_SLOTS];
static unsigned clock_;
static int answered;
static char last_answer[512];

static cui_rect card_rect;   /* self test: the card as last laid out */
static int shown_at = -1;    /* self test: the question shown (-1 no card) */
int ui_question_test_answered(void) { return answered; }
const char *ui_question_test_last(void) { return last_answer; }
int ui_question_test_at(cui_rect *card) { if (card) *card = card_rect; return shown_at; }

static void form_free(q_form *f) {
    yyjson_doc_free(f->doc);
    memset(f, 0, sizeof *f);
}

/* the thread's request's form, parsed once (its slot; the least used one taken for a new request) */
static q_form *form_of(const ui_thread *t) {
    size_t len = strlen(t->ask_detail);
    q_form *f = NULL, *old = &forms[0];
    for (int i = 0; i < Q_SLOTS && !f; i++) {
        if (forms[i].doc && forms[i].thread == t->id && forms[i].seq == t->ask_seq && forms[i].len == len) f = &forms[i];
        else if (forms[i].used < old->used) old = &forms[i];
    }
    if (f) { f->used = ++clock_; return f; }
    for (int i = 0; i < Q_SLOTS; i++) if (forms[i].doc && forms[i].thread == t->id) { old = &forms[i]; break; }   /* its earlier request's */
    form_free(old);
    f = old;
    f->doc = yyjson_read(t->ask_detail, len, 0);
    if (!f->doc) return NULL;
    f->thread = t->id;
    f->seq = t->ask_seq;
    f->len = len;
    f->used = ++clock_;
    size_t i, n;
    yyjson_val *q;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(f->doc), YC_QUESTIONS_KEY), i, n, q) {
        if (f->nq == YC_QUESTIONS) break;
        q_question *x = &f->q[f->nq];
        x->id = yyjson_get_str(yyjson_obj_get(q, "id"));
        x->text = yyjson_get_str(yyjson_obj_get(q, "question"));
        if (!x->id || !x->text) continue;
        x->header = yyjson_get_str(yyjson_obj_get(q, "header"));
        x->multi = yyjson_get_bool(yyjson_obj_get(q, "multi"));
        x->other = yyjson_get_bool(yyjson_obj_get(q, "other"));
        x->secret = yyjson_get_bool(yyjson_obj_get(q, "secret"));
        size_t j, m;
        yyjson_val *o;
        yyjson_arr_foreach(yyjson_obj_get(q, "options"), j, m, o) {
            const char *label = yyjson_get_str(yyjson_obj_get(o, "label"));
            if (!label || x->nopt == YC_QUESTION_OPTIONS) continue;
            x->label[x->nopt] = label;
            x->desc[x->nopt++] = yyjson_get_str(yyjson_obj_get(o, "description"));
        }
        if (!x->nopt) x->other = true;   /* nothing to choose: it is typed */
        f->nq++;
    }
    if (!f->nq) { form_free(f); return NULL; }
    return f;
}

static bool blank(const char *s) {
    for (; *s; s++) if (*s != ' ' && *s != '\t' && *s != '\n') return false;
    return true;
}

static bool has_answer(const q_form *f, int k) {
    const q_question *q = &f->q[k];
    bool own = q->other && !blank(f->other[k]);
    if (!q->multi && f->typed[k]) return own;
    return f->sel[k] != 0 || own;
}

static bool all_answered(const q_form *f) {
    for (int k = 0; k < f->nq; k++) if (!has_answer(f, k)) return false;
    return true;
}

/* the answer the core takes: answers:{id: [labels chosen, or the text typed]} */
static void submit(ui_thread *t, q_form *f) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    for (int k = 0; k < f->nq; k++) {
        const q_question *q = &f->q[k];
        yyjson_mut_val *a = yyjson_mut_arr(d);
        bool own = q->other && !blank(f->other[k]);
        if (q->multi || !f->typed[k])
            for (int o = 0; o < q->nopt; o++) if (f->sel[k] & (1u << o)) yyjson_mut_arr_add_str(d, a, q->label[o]);
        if (own && (q->multi || f->typed[k] || !f->sel[k])) yyjson_mut_arr_add_strcpy(d, a, f->other[k]);
        yyjson_mut_obj_add_val(d, root, q->id, a);
    }
    yyjson_mut_doc_set_root(d, root);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    char *option = json ? yb_printf("answers:%s", json) : NULL;
    if (option) {
        ui_ask_answer(t, option);
        yb_snprintf(last_answer, sizeof last_answer, "%s", option);
        answered++;
    }
    free(option);
    free(json);
    form_free(f);
}

static void go_to(q_form *f, int at, double now) {
    if (at == f->at) return;
    f->at = at;
    f->turned = now;
    f->go_at = 0;
}

/* on: Return, Next, or a one-answer click's moment: the next question, or all answered */
static bool go_on(ui_thread *t, q_form *f, double now) {
    if (!has_answer(f, f->at)) return false;
    for (int k = f->at + 1; k < f->nq; k++) if (!has_answer(f, k)) { go_to(f, k, now); return false; }
    if (all_answered(f)) { submit(t, f); return true; }
    for (int k = 0; k < f->nq; k++) if (!has_answer(f, k)) { go_to(f, k, now); break; }
    return false;
}

static void choose(q_form *f, int o, double now) {
    const q_question *q = &f->q[f->at];
    if (o < 0 || o >= q->nopt) return;
    if (q->multi) { f->sel[f->at] ^= 1u << o; return; }
    f->sel[f->at] = 1u << o;
    f->typed[f->at] = false;
    f->go_at = now + Q_AUTO_NEXT;
}

typedef struct { int n; bool chosen, multi, hovered; float k; } option_paint;

static void paint_option(cui_ctx *ui, cui_rect r, void *user) {
    const option_paint *o = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, o->chosen, true, o->hovered);
    /* its number, the key that chooses it */
    char num[4];
    yb_snprintf(num, sizeof num, "%d", o->n);
    cui_rect b = { r.x + 8, r.y + 8, 18, 18 };
    cui_draw_rect(ui, b, CUI_CORNERS(4), kit_c(o->chosen ? p->accent_fill : p->hover));
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, num, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ b.x + (b.w - w) / 2, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b.y, b.h) },
                  kit_c(o->chosen ? p->text_on_accent : p->text_muted), num, -1);
    /* chosen: a tick at the right (a box around it when any may be chosen) */
    cui_rect m = { r.x + r.w - 26, r.y + 8, 18, 18 };
    if (o->multi) cui_draw_rect_border(ui, m, CUI_CORNERS(4), o->chosen ? kit_c(p->accent_fill) : (cui_color){ 0, 0, 0, 0 }, kit_c(o->chosen ? p->accent_fill : p->border), 1);
    if (o->chosen) cui_draw_icon(ui, CUI_ICON_CHECK, m, 13, kit_c(o->multi ? p->text_on_accent : p->accent));
}

static void option_row(cui_ctx *ui, q_form *f, int o, double now) {
    const q_question *q = &f->q[f->at];
    option_paint op = { o + 1, (f->sel[f->at] >> o) & 1u && (q->multi || !f->typed[f->at]), q->multi, false, 1 };
    cui_push_id_int(ui, o);
    op.hovered = kit_hovering(ui, "opt");
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL) {
        if (kit_painted(ui, "opt", CUI_FILL, CUI_FILL, paint_option, &op, sizeof op).clicked) choose(f, o, now);
        cui_column(ui, .width = CUI_FILL, .pad_left = 36, .pad_right = 34, .pad_y = 7, .gap = 2) {
            kit_text(ui, yc_tr_core_rot(q->label[o]), .fill = true, .anywhere = true);   /* (a driver's own labels: pi's Yes / No) */
            if (q->desc[o] && *q->desc[o]) kit_text(ui, q->desc[o], .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
        }
    }
    if (op.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    cui_pop_id(ui);
}

void ui_question_test_type(const ui_thread *t, const char *text) {   /* self test: one's own answer to the question shown */
    for (int i = 0; i < Q_SLOTS; i++)
        if (forms[i].doc && forms[i].thread == t->id) {
            q_form *f = &forms[i];
            yb_snprintf(f->other[f->at], sizeof f->other[f->at], "%s", text);
            if (!f->q[f->at].multi) f->typed[f->at] = !blank(text);
        }
}

void ui_question_card(cui_ctx *ui, ui_thread *t, bool focused) {
    const kit_palette *p = kit_pal();
    q_form *f = form_of(t);
    shown_at = f ? f->at : -1;
    if (!f) return;
    double now = cui_time(ui), since = now - ui_chat_first_shown(t->id * 1000003 + t->ask_seq, now);
    float in = since >= 0.18 ? 1 : (float)(since / 0.18);
    float turn_in = f->turned > 0 && now - f->turned < 0.16 ? (float)((now - f->turned) / 0.16) : 1;
    if (in < 1 || turn_in < 1) cui_request_wakeup(ui, 1.0f / 60);
    if (f->go_at > 0) {   /* a one-answer click a moment ago: on */
        if (now >= f->go_at) { f->go_at = 0; if (go_on(t, f, now)) return; }
        else cui_request_wakeup(ui, (float)(f->go_at - now));
    }
    q_question *q = &f->q[f->at];
    bool skip = false, back = false, next = false;
    cui_push_id_int(ui, t->ask_seq);
    cui_column(ui, .id = "ask-card", .width = CUI_FILL, .pad = 14, .gap = 10, .bg = kit_c(p->popup_bg), .border = 1,
               .border_color = kit_over(p->popup_bg, p->popup_border), .radius = 10, .elevation = CUI_ELEVATION_FLOATING,
               .opacity = in < 0.02f ? 0.02f : in) {
        /* the head: what it is about (the agent's short header), which of them, how many more wait */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            cui_box(ui, .pad_x = 7, .pad_y = 2, .radius = 5, .bg = kit_over(p->popup_bg, p->hover)) {
                kit_text(ui, q->header && *q->header ? q->header : TR(chat_question), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            }
            if (q->multi) kit_text(ui, TR(chat_question_many), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            cui_box(ui, .width = CUI_FILL) {}
            if (f->nq > 1) {
                char step[48];
                TRF(step, sizeof step, chat_question_step, TN("n", f->at + 1), TN("all", f->nq));
                kit_text(ui, step, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
            if (t->pending > 1) {
                char more[48];
                TRF(more, sizeof more, chat_asks_more, TN("n", t->pending - 1));
                kit_text(ui, more, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
        }
        /* the question, its options and the field for one's own, scrolling past the card's share of the pane */
        float most = ui_ask_body_most(t);
        float had = cui_scroll_get(ui, "ask-body").content_h;
        cui_scroll(ui, .id = "ask-body", .width = CUI_FILL, .height = CUI_PX(had > 0 && had < most ? had : most)) {
            cui_push_id_int(ui, f->at);
            cui_column(ui, .width = CUI_FILL, .gap = 4, .opacity = turn_in < 0.02f ? 0.02f : turn_in) {
                cui_box(ui, .width = CUI_FILL, .pad_bottom = 6) { kit_text(ui, q->text, .fill = true, .anywhere = true); }
                for (int o = 0; o < q->nopt; o++) option_row(ui, f, o, now);
                if (q->other) {
                    bool field_focused = false;
                    cui_box(ui, .width = CUI_FILL, .pad_top = q->nopt ? 4 : 0) {
                        kit_field_begin(ui, "q-own", false, 30);
                        int ev;
                        if (q->secret) ev = kit_input(ui, "q-own-text", f->other[f->at], sizeof f->other[f->at], .placeholder = TR(chat_question_secret),
                                                      .password = true, .autofocus = !q->nopt && focused, .height = 22);
                        else ev = kit_field_text(ui, "q-own-text", f->other[f->at], sizeof f->other[f->at], TR(chat_question_other), !q->nopt && focused, 22, &field_focused);
                        kit_field_end(ui);
                        if (ev & CUI_CHANGED) {   /* typing: one's own answer (a one-answer question's, instead of the option) */
                            if (!q->multi) f->typed[f->at] = !blank(f->other[f->at]);
                            f->go_at = 0;
                        }
                        if (ev & CUI_SUBMITTED) next = true;
                    }
                }
            }
            cui_pop_id(ui);
        }
        cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER) {
            if (ui_chat_button(ui, "q-skip", TR(chat_question_skip), "Esc", false)) skip = true;
            cui_box(ui, .width = CUI_FILL) {}
            if (f->at > 0 && ui_chat_button(ui, "q-back", TR(chat_question_back), NULL, false)) back = true;
            bool last = f->at == f->nq - 1;
            if (ui_chat_button(ui, "q-next", last ? TR(chat_question_submit) : TR(chat_question_next), "\xe2\x86\xb5", has_answer(f, f->at))) next = true;
        }
    }
    card_rect = cui_get_rect(ui, cui_make_id(ui, "ask-card"));
    cui_pop_id(ui);
    /* the keys, while the keyboard is nobody else's (no field, no editor has it) */
    if (focused && !cui_wants_keyboard(ui)) {
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) skip = true;
        else if (cui_key_pressed(ui, CUI_KEY_ENTER)) next = true;
        else for (int o = 0; o < q->nopt && o < 9; o++) if (cui_key_pressed(ui, (cui_key)(CUI_KEY_1 + o))) choose(f, o, now);
    }
    if (skip) { ui_ask_answer(t, YC_QUESTION_SKIP); yb_snprintf(last_answer, sizeof last_answer, "%s", YC_QUESTION_SKIP); answered++; form_free(f); return; }
    if (back && f->at > 0) go_to(f, f->at - 1, now);
    if (next) {
        if (f->at < f->nq - 1 && has_answer(f, f->at)) go_to(f, f->at + 1, now);
        else go_on(t, f, now);
    }
}
