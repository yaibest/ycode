/* What there is to know of an item (lead_internal.h): the person's own words, what counts as done, its steps, what was decided for them, what it changed; what it
 * waits for and what waits for it; what went on. In its conversation that is unfolded from the line at its top (workhead.c); one that has no
 * conversation (not begun, deleted since) has it in the panel, with what it asks, and at the foot what can be done with it. */
#include "ui/views/lead_internal.h"
#include "ui/views/threadlist_internal.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>

#define SAID_SHOWN 600     /* bytes of what they said there, of what is to be known for it: the rest a click away */
#define REPORT_SHOWN 1500
#define FILES_SHOWN 12
#define BEHIND_SHOWN 6
#define LINE_H 22.0f
#define TIME_W 40.0f

/* ---- how it is looked at: opened again, from the top ---- */
static struct { int64_t item; unsigned open; int files; bool behind; } SEE;   /* open: long texts shown whole, a bit each (WHOLE_*) */
enum { WHOLE_BRIEF = 1, WHOLE_REPORT = 2 };
void lead_item_forget(void) { memset(&SEE, 0, sizeof SEE); }

static void field_begin(cui_ctx *ui, const char *name) {
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 5 });
    LEAD_HEAD(ui, name);
}
#define FIELD(ui, name) for (int f__ = (field_begin((ui), (name)), 1); f__; f__ = 0, cui_box_end(ui))

static void words(cui_ctx *ui, const char *id, const char *text) {   /* (to be copied) */
    cui_selectable(ui, id) { kit_text(ui, text, .fill = true, .anywhere = true); }
}

/* ---- the state, under its title ---- */
void lead_mark_draw(cui_ctx *ui, cui_rect r, const lead_mark *m) {
    const kit_palette *p = kit_pal();
    if (!m->icon) { ui_state_icon(ui, TILE_RUNNING, (cui_vec2){ r.x + r.w / 2, r.y + r.h / 2 }, 14, 1); return; }
    cui_draw_icon(ui, m->icon, (cui_rect){ r.x, r.y + (r.h - 14) / 2, 14, 14 }, 14,
                  kit_c(m->tone == KIT_TONE_WARNING ? p->warning : m->tone == KIT_TONE_ADDED ? p->git[KIT_GIT_ADDED] : p->text_dim));
}

static void paint_mark(cui_ctx *ui, cui_rect r, void *user) { lead_mark_draw(ui, r, user); }

lead_mark lead_mark_of(const ui_work *w) {
    if (w->why == YC_WAIT_TAKEN) return (lead_mark){ CUI_ICON_USER, 0 };
    if (lead_asks(w)) return (lead_mark){ CUI_ICON_MESSAGE_SQUARE, KIT_TONE_WARNING };
    switch (w->state) {
    case YC_WORK_IDEA: return (lead_mark){ CUI_ICON_PLUS, 0 };
    case YC_WORK_QUEUED: return (lead_mark){ CUI_ICON_CLOCK, 0 };
    case YC_WORK_DOING: return (lead_mark){ w->why == YC_WAIT_CROWD ? CUI_ICON_CLOCK : NULL, 0 };
    case YC_WORK_DONE:
        if (w->why == YC_WAIT_LAND) return (lead_mark){ 0 };
        return (lead_mark){ w->why == YC_WAIT_LOOK ? CUI_ICON_EYE : w->why == YC_WAIT_MERGE ? CUI_ICON_CHECK : CUI_ICON_CLOCK, 0 };
    case YC_WORK_MERGED: return (lead_mark){ CUI_ICON_CHECK, KIT_TONE_ADDED };
    case YC_WORK_DROPPED: return (lead_mark){ CUI_ICON_X, 0 };
    case YC_WORK_UNDONE: return (lead_mark){ CUI_ICON_UNDO_2, 0 };
    default: return (lead_mark){ 0 };
    }
}

void lead_how(const lead_view *v, const ui_work *w, char *out, size_t cap) {
    char s[320] = "";
    const bool on = w->state == YC_WORK_DOING && w->why == YC_WAIT_WORK && *w->step;
    if (!on || w->fails || w->backs) lead_waits(v, w, s, sizeof s);
    lead_join(out, cap, s, on ? w->step : "");
}

static void top(cui_ctx *ui, const lead_view *v, const ui_work *w) {
    char s[320], more[200], when[40], hm[16];
    lead_waits(v, w, s, sizeof s);
    lead_join(more, sizeof more, s, lead_repo(v, w->project));
    if (yc_work_over(w->state) && w->ended) {
        lead_day(w->ended, when, sizeof when);
        lead_time(w->ended, hm, sizeof hm);
        yb_snprintf(s, sizeof s, "%s \xc2\xb7 %s %s", more, when, hm);
    } else yb_snprintf(s, sizeof s, "%s", more);
    lead_mark m = lead_mark_of(w);
    cui_column(ui, .width = CUI_FILL, .gap = 4) {
        cui_selectable(ui, "title") { kit_text(ui, w->title, .medium = true, .fill = true, .anywhere = true); }
        cui_row(ui, .width = CUI_FILL, .gap = 7) {
            kit_painted(ui, "mark", CUI_PX(14), CUI_PX(17), paint_mark, &m, sizeof m);
            if (!m.icon) kit_wake_anim(ui, UI_STATE_FPS);
            kit_text(ui, s, .small = true, .tone = lead_asks(w) ? KIT_TONE_WARNING : KIT_TONE_MUTED, .fill = true);
        }
    }
}

/* ---- the person's words ---- */
static void said(cui_ctx *ui, const ui_work_whole *w) {
    if (!w->nsaid || (w->nsaid == 1 && !w->said[0].thread && !strcmp(w->said[0].text, w->w.title))) return;   /* (written here: it is its title) */
    FIELD(ui, TR(lead_said)) {
        for (int i = 0; i < w->nsaid; i++) {
            const bool there = lead_can_open(w->said[i].thread);
            char *s = cui_frame_alloc(ui, SAID_SHOWN + 8);
            const size_t n = strlen(w->said[i].text), k = there && n > SAID_SHOWN ? yb_utf8_cut(w->said[i].text, n, SAID_SHOWN) : n;
            if (k < n) yb_snprintf(s, SAID_SHOWN + 8, "%.*s\xe2\x80\xa6", (int)k, w->said[i].text);
            cui_push_id_int(ui, i);
            cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL) {
                cui_box(ui, .width = CUI_PX(2), .height = CUI_FILL, .radius = 1, .bg = kit_c(kit_pal()->popup_border)) {}
                cui_column(ui, .width = CUI_FILL, .pad_left = 11, .gap = 1) {
                    words(ui, "said", k < n ? s : w->said[i].text);
                    if (there && lead_link(ui, "to-said", TR(lead_said_tip))) lead_show_said(w->said[i].thread, w->said[i].seq);
                }
            }
            cui_pop_id(ui);
        }
    }
}

/* a long text: its beginning, and the rest when it is asked for. md: as an agent writes, in Markdown */
static void long_text(cui_ctx *ui, const char *id, const char *text, size_t most, unsigned bit, bool md, int64_t root) {
    const size_t n = strlen(text);
    const bool cut = n > most + most / 4 && !(SEE.open & bit);
    char *s = NULL;
    if (cut) {
        size_t k = yb_utf8_cut(text, n, most);
        for (size_t i = k; i > most / 2; i--) if (text[i - 1] == '\n') { k = i; break; }   /* (at a line's end, where there is one near) */
        int fences = 0;
        for (const char *f = text; (f = strstr(f, "```")) && f < text + k; f += 3) fences++;
        s = cui_frame_alloc(ui, k + 8);
        yb_snprintf(s, k + 8, "%.*s%s", (int)k, text, md && fences % 2 ? "\n```" : "");
    }
    if (md) ui_markdown_text(ui, id, cut ? s : text, root, false);
    else words(ui, id, cut ? s : text);
    if (!cut) return;
    cui_push_id(ui, id);
    if (lead_link(ui, "whole", TR(lead_whole))) SEE.open |= bit;
    cui_pop_id(ui);
}

/* ---- the files it changed ---- */
typedef struct { char path[600], add[16], del[16]; float right; bool hovered; } file_paint;

static void paint_file(cui_ctx *ui, cui_rect r, void *user) {
    const file_paint *f = user;
    const kit_palette *p = kit_pal();
    const kit_color below = f->hovered ? kit_item_color(false, false, true) : p->editor_bg;
    if (f->hovered) cui_draw_rect(ui, (cui_rect){ r.x - 6, r.y, r.w + 12, r.h }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(below));
    float right = r.x + r.w;
    const struct { const char *s; kit_color c; } n[] = { { f->del, p->git[KIT_GIT_DELETED] }, { f->add, p->git[KIT_GIT_ADDED] } };
    for (int i = 0; i < 2; i++) {
        if (!n[i].s[0]) continue;
        right -= cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, n[i].s, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(n[i].c), n[i].s, -1);
        right -= 6;
    }
    const char *s = f->path;   /* its end is what tells it apart: the folders before it go first */
    while (cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s, -1).width > right - r.x - 14) {
        const char *next = strchr(s + 1, '/');
        if (!next) break;
        s = next;
    }
    float x = r.x;
    if (s != f->path) {
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), "\xe2\x80\xa6", -1);
        x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, "\xe2\x80\xa6", -1).width;
    }
    ui_faded_text(ui, x, right, r, KIT_FONT_SMALL, p->text, below, s);
}

/* a line of them, "path +12 -3" (the core's: at most 200 lines, 16K); false: no more */
static bool file_of(const char **at, const char **path, int *npath, int *add, int *del) {
    const char *s = *at, *end = strchr(s, '\n');
    if (!*s) return false;
    if (!end) end = s + strlen(s);
    const char *e = end;
    *add = *del = -1;
    for (int k = 0; k < 2; k++) {   /* from its end: a path may have a space in it */
        const char *b = e;
        while (b > s && b[-1] != ' ') b--;
        if (b <= s || (*b != '+' && *b != '-') || b[1] < '0' || b[1] > '9') break;
        *(*b == '+' ? add : del) = atoi(b + 1);
        e = b - 1;
    }
    *path = s;
    *npath = (int)(e - s);
    *at = *end ? end + 1 : end;
    return true;
}

static void files(cui_ctx *ui, const ui_work_whole *w) {
    if (!*w->files) return;
    const char *at = w->files, *path;
    int npath, add, del, n = 0, adds = 0, dels = 0;
    while (file_of(&at, &path, &npath, &add, &del)) { n++; adds += add > 0 ? add : 0; dels += del > 0 ? del : 0; }
    const bool there = lead_can_open(w->w.thread);
    char s[80];
    cui_column(ui, .width = CUI_FILL, .gap = 3) {
        cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
            TRF(s, sizeof s, lead_files, TN("n", n));
            LEAD_HEAD(ui, s);
            cui_box(ui, .width = CUI_FILL) {}
            if (adds) { yb_snprintf(s, sizeof s, "+%d", adds); kit_text(ui, s, .small = true, .tone = KIT_TONE_ADDED, .nowrap = true); }
            if (dels) { yb_snprintf(s, sizeof s, "\xe2\x88\x92%d", dels); kit_text(ui, s, .small = true, .tone = KIT_TONE_DELETED, .nowrap = true); }
        }
        at = w->files;
        for (int i = 0; i < SEE.files && file_of(&at, &path, &npath, &add, &del); i++) {
            file_paint f;
            memset(&f, 0, sizeof f);
            yb_snprintf(f.path, sizeof f.path, "%.*s", npath, path);
            if (add > 0) yb_snprintf(f.add, sizeof f.add, "+%d", add);
            if (del > 0) yb_snprintf(f.del, sizeof f.del, "\xe2\x88\x92%d", del);
            cui_push_id_int(ui, i);
            f.hovered = there && kit_hovering(ui, "file");
            const cui_canvas_result c = kit_painted(ui, "file", CUI_FILL, CUI_PX(LINE_H), paint_file, &f, sizeof f);
            if (c.clicked && there) lead_show_changes(w->w.thread);
            if (c.hovered) kit_tooltip(ui, f.path, UI_K_NONE);
            if (f.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
            cui_pop_id(ui);
        }
        if (n > SEE.files) {
            TRF(s, sizeof s, lead_files_more, TN("n", n - SEE.files));
            if (lead_link(ui, "files-more", s)) SEE.files += 100;
        }
    }
}

/* ---- others it waits for, that wait for it ---- */
typedef struct { char title[204]; lead_mark m; bool hovered; } other_paint;
static void paint_other(cui_ctx *ui, cui_rect r, void *user) {
    const other_paint *o = user;
    const kit_palette *p = kit_pal();
    const kit_color below = o->hovered ? kit_item_color(false, false, true) : p->editor_bg;
    if (o->hovered) cui_draw_rect(ui, (cui_rect){ r.x - 6, r.y, r.w + 12, r.h }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(below));
    lead_mark_draw(ui, (cui_rect){ r.x, r.y, 14, r.h }, &o->m);
    ui_faded_text(ui, r.x + 21, r.x + r.w, r, KIT_FONT, p->text, below, o->title);
}
static void other(cui_ctx *ui, const ui_work *w) {
    other_paint o;
    memset(&o, 0, sizeof o);
    lead_cut(w->title, sizeof o.title - 4, o.title, sizeof o.title);
    o.m = lead_mark_of(w);
    cui_push_id_int(ui, (int)w->id);
    o.hovered = kit_hovering(ui, "other");
    if (kit_painted(ui, "other", CUI_FILL, CUI_PX(LINE_H), paint_other, &o, sizeof o).clicked) lead_show_item(w->id);
    if (!o.m.icon) kit_wake_anim(ui, UI_STATE_FPS);
    if (o.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    cui_pop_id(ui);
}

static bool waits_for(const ui_work *w, int64_t item) { for (int i = 0; i < w->nafter; i++) if (w->after[i] == item) return true; return false; }

static void others(cui_ctx *ui, const lead_view *v, const ui_work *w) {
    if (!v->list) return;
    int n = 0, behind = 0;
    for (int i = 0; i < w->nafter; i++) n += ui_work_in(v->list, w->after[i]) != NULL;
    for (int i = 0; i < v->list->n; i++) behind += waits_for(&v->list->works[i], w->id);
    if (n) FIELD(ui, TR(lead_waits_for)) { for (int i = 0; i < w->nafter; i++) { const ui_work *x = ui_work_in(v->list, w->after[i]); if (x) other(ui, x); } }
    if (!behind) return;
    FIELD(ui, TR(lead_behind)) {
        int k = 0;
        for (int i = 0; i < v->list->n; i++) if (waits_for(&v->list->works[i], w->id) && (k++ < BEHIND_SHOWN || SEE.behind)) other(ui, &v->list->works[i]);
        if (behind > BEHIND_SHOWN && !SEE.behind) {
            char s[64];
            TRF(s, sizeof s, lead_more, TN("n", behind - BEHIND_SHOWN));
            if (lead_link(ui, "behind-more", s)) SEE.behind = true;
        }
    }
}

/* ---- what was decided for them; what went on ---- */

static void decided(cui_ctx *ui, const lead_view *v, const ui_work_whole *w) {
    int n = 0;
    for (int i = 0; i < w->nlog; i++) n += w->log[i].kind == YC_WL_DECIDED;
    if (!n) return;
    FIELD(ui, TR(lead_decided)) {
        for (int i = 0; i < w->nlog; i++) {
            const ui_lead_note *r = &w->log[i];
            if (r->kind != YC_WL_DECIDED) continue;
            char undo[600];
            cui_push_id_int(ui, (int)r->id);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_column(ui, .width = CUI_FILL, .gap = 1) {
                    kit_text(ui, r->what, .fill = true, .anywhere = true);
                    if (*r->reason) kit_text(ui, r->reason, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
                    if (*r->undo) { TRF(undo, sizeof undo, lead_undo_how, TS("how", r->undo)); kit_text(ui, undo, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true); }
                }
                if (kit_button(ui, "change", TR(lead_change), KIT_BUTTON_NEUTRAL, true)) lead_ask_change(v, w->w.id, w->w.project, w->w.title, r->what, r->undo);
            }
            cui_pop_id(ui);
        }
    }
}

static void went(cui_ctx *ui, const ui_work_whole *w) {
    int n = 0;
    for (int i = 0; i < w->nlog; i++) n += w->log[i].kind != YC_WL_DECIDED && yc_wl_shown(w->log[i].kind);
    if (!n) return;
    const int64_t today = ui_midnight(lead_now());
    int64_t day = today;   /* (said where it is another one) */
    FIELD(ui, TR(lead_went)) {
        for (int i = 0; i < w->nlog; i++) {
            const ui_lead_note *r = &w->log[i];
            if (r->kind == YC_WL_DECIDED || !yc_wl_shown(r->kind)) continue;
            char at[40], more[900], s[1000];
            const char *what = lead_note_says(r, more, sizeof more);
            if (ui_midnight(r->at) != day) {
                day = ui_midnight(r->at);
                lead_day(r->at, s, sizeof s);
                kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
            lead_time(r->at, at, sizeof at);
            if (*more) TRF(s, sizeof s, lead_l_says, TS("what", what), TS("more", more));
            else yb_snprintf(s, sizeof s, "%s", what);
            cui_row(ui, .width = CUI_FILL) {
                cui_box(ui, .width = CUI_PX(TIME_W)) { kit_text(ui, at, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
                kit_text(ui, s, .small = true, .fill = true, .anywhere = true);
            }
        }
    }
}

/* ---- at its foot ---- */

static void foot(cui_ctx *ui, const lead_view *v, const ui_work *w) {
    const int64_t p = v->project;
    const bool asks = lead_asks(w), later = w->flags & YC_WORKF_LATER, wait = lead_sent(ui, v, w->id), next = w->state == YC_WORK_QUEUED && !asks, idea = w->state == YC_WORK_IDEA && !asks;
    const bool look = w->state == YC_WORK_DONE && !asks && w->why == YC_WAIT_LOOK, over = w->state == YC_WORK_DROPPED || w->state == YC_WORK_UNDONE;
    if (!next && !idea && !look && !over) return;   /* (nothing to do with it from here) */
    kit_separator(ui);
    cui_row(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_y = 10, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (next) {
            if (later) { if (kit_button(ui, "ready", TR(lead_put_back), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_READY, w->id, NULL); }
            else {
                if (kit_button(ui, "start", v->hand ? TR(lead_start) : TR(lead_now), KIT_BUTTON_PRIMARY, !wait && !(v->hand && (w->flags & YC_WORKF_GO)))) ui_work_start(p, w->id);
                if (kit_button(ui, "later", TR(lead_not_now), KIT_BUTTON_NEUTRAL, !wait)) ui_work_send(p, YC_WORKCMD_LATER, w->id, NULL);
            }
            cui_box(ui, .width = CUI_FILL) {}
            if (kit_button(ui, "drop", TR(lead_drop), KIT_BUTTON_GHOST, !wait)) ui_work_drop(p, w->id);
        }
        if (idea) {
            if (kit_button(ui, "yes", TR(lead_yes), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_YES, w->id, NULL);
            if (kit_button(ui, "no", TR(lead_no), KIT_BUTTON_NEUTRAL, !wait)) ui_work_drop(p, w->id);
        }
        if (look && kit_button(ui, "fine", TR(lead_fine), KIT_BUTTON_PRIMARY, !wait)) ui_work_send(p, YC_WORKCMD_LOOKED, w->id, NULL);
        if (over && kit_button(ui, "again", TR(lead_want_again), KIT_BUTTON_NEUTRAL, ui_work_sent(p, -1) <= 0)) { ui_work_add(p, v->group ? w->project : 0, w->title, NULL, 0, false); lead_show(LEAD_LIST); }
    }
}

/* ---- its conversation's plan ---- */

#define PIP_W 13.0f
#define PIP_GAP 3.0f
#define PIPS 8               /* more steps than that: in numbers */
static void pips_text(char *s, size_t cap, int at, int of) { yb_snprintf(s, cap, "%d/%d", at, of); }
float lead_pips_w(cui_ctx *ui, int of) {
    char s[32];
    if (of <= PIPS) return of > 0 ? (float)of * (PIP_W + PIP_GAP) - PIP_GAP : 0;
    pips_text(s, sizeof s, of, of);
    return cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s, -1).width;
}
void lead_pips(cui_ctx *ui, cui_rect r, int at, int of) {
    const kit_palette *p = kit_pal();
    if (of > PIPS) {
        char s[32];
        pips_text(s, sizeof s, at, of);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s, -1).width, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), s, -1);
        return;
    }
    const float x = r.x + r.w - lead_pips_w(ui, of);
    for (int i = 0; i < of; i++)
        cui_draw_rect(ui, (cui_rect){ x + (float)i * (PIP_W + PIP_GAP), r.y + (r.h - 3) / 2, PIP_W, 3 }, CUI_CORNERS(1.5f), kit_c(i < at ? p->git[KIT_GIT_ADDED] : i == at ? p->accent : p->popup_border));
}

typedef struct { char text[204], mark; bool still; } step_paint;   /* still: it is not being done now */
static void paint_step(cui_ctx *ui, cui_rect r, void *user) {
    const step_paint *s = user;
    const kit_palette *p = kit_pal();
    const cui_vec2 c = { r.x + 7, r.y + r.h / 2 };
    if (s->mark == '+') kit_icon_check(ui, c.x, c.y, 10, kit_c(p->git[KIT_GIT_ADDED]));
    else if (s->mark == '>' && !s->still) ui_state_icon(ui, TILE_RUNNING, c, 14, 1);
    else cui_draw_circle(ui, c, 2.5f, kit_c(p->text_dim));
    ui_faded_text(ui, r.x + 21, r.x + r.w, r, KIT_FONT, s->mark == '+' ? p->text_muted : p->text, p->editor_bg, s->text);
}

static void steps(cui_ctx *ui, const ui_work_whole *w) {
    if (!*w->steps) return;
    const bool still = w->w.state != YC_WORK_DOING || w->w.why != YC_WAIT_WORK;
    FIELD(ui, TR(lead_steps)) {
        cui_column(ui, .width = CUI_FILL) {
            int i = 0;
            for (const char *s = w->steps; *s; i++) {
                const size_t n = strcspn(s, "\n");
                step_paint x;
                memset(&x, 0, sizeof x);
                x.mark = *s;
                x.still = still;
                yb_snprintf(x.text, sizeof x.text, "%.*s", n > 1 ? (int)yb_utf8_cut(s + 1, n - 1, sizeof x.text - 1) : 0, s + 1);
                cui_push_id_int(ui, i);
                const cui_canvas_result c = kit_painted(ui, "step", CUI_FILL, CUI_PX(LINE_H), paint_step, &x, sizeof x);
                if (c.hovered && cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, x.text, -1).width > c.rect.w - 21) kit_tooltip(ui, x.text, UI_K_NONE);
                if (x.mark == '>' && !still) kit_wake_anim(ui, UI_STATE_FPS);
                cui_pop_id(ui);
                s += n + (s[n] != 0);
            }
        }
    }
}

/* ---- all of it ---- */

static void begun(int64_t item) { if (SEE.item != item) { memset(&SEE, 0, sizeof SEE); SEE.item = item; SEE.files = FILES_SHOWN; } }

void lead_item_fields(cui_ctx *ui, const lead_view *v, const ui_work_whole *w, bool talk) {
    const ui_work *x = &w->w;
    const ui_project *p = model_project(x->project ? x->project : v->project);
    char s[300];
    begun(x->id);
    said(ui, w);
    const char *from = x->source == YC_WORK_ADDED ? TR(lead_from_agent) : x->source == YC_WORK_AGREED ? TR(lead_from_agreed) : x->source == YC_WORK_HANDED ? TR(lead_from_handed) : NULL;
    if (from) FIELD(ui, TR(lead_from)) { kit_text(ui, from, .fill = true); }
    if (*w->done) FIELD(ui, TR(lead_done_when)) { words(ui, "done", w->done); }
    if (*w->brief) FIELD(ui, TR(lead_brief)) { long_text(ui, "brief", w->brief, SAID_SHOWN, WHOLE_BRIEF, false, 0); }
    if (*x->report && !talk) FIELD(ui, TR(lead_report)) { long_text(ui, "report", yc_tr_core_rot(x->report), REPORT_SHOWN, WHOLE_REPORT, true, p ? p->root : 0); }
    steps(ui, w);
    if (*w->watch) FIELD(ui, TR(lead_watch)) { words(ui, "watch", w->watch); }
    decided(ui, v, w);
    files(ui, w);
    others(ui, v, x);
    went(ui, w);
    FIELD(ui, TR(lead_doer)) {
        char who[200], n[24], t[60];
        const ui_thread *does = model_thread(x->thread);
        const ui_work_who by = { true, does ? does->role : NULL, does ? does->agent : NULL, x->who.set ? x->who.model : "", "", "" };
        lead_who_name(does ? &by : &x->who, v->list ? &v->list->who : NULL, who, sizeof who);
        kit_count_text(n, sizeof n, (long long)x->tokens);
        TRF(t, sizeof t, lead_doer_tokens, TS("n", n));
        lead_join(s, sizeof s, who, x->tokens ? t : "");
        kit_text(ui, s, .tone = KIT_TONE_MUTED, .fill = true);
    }
}

static int test_end;         /* self test: its end, for so many frames */
void ui_lead_test_item_end(void) { test_end = 20; }

void lead_item(cui_ctx *ui, const lead_view *v, int64_t item) {
    const ui_res *r;
    const ui_work_whole *w = ui_work_use(item, &r);
    if (!w) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14) { ui_res_wait(ui, r, "li-wait", 7, 40, 0); }
        return;
    }
    if (!w->w.id) {
        cui_box(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14) { kit_text(ui, TR(lead_gone_item), .tone = KIT_TONE_MUTED, .fill = true); }
        return;
    }
    const ui_work *x = &w->w;
    cui_push_id_int(ui, (int)item);   /* (each its own scroll) */
    if (test_end > 0) { test_end--; cui_scroll_jump(ui, "li-scroll", 1e6f); }
    cui_scroll(ui, .id = "li-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 12, .pad_bottom = 18, .gap = 14) {
            top(ui, v, x);
            if (lead_asks(x)) lead_card(ui, v, x);
            lead_item_fields(ui, v, w, false);
        }
    }
    foot(ui, v, x);
    cui_pop_id(ui);
}
