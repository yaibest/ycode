/* "Introduction..." of a project (plan 26 step 2, docs/design/group/intro.md IN7): the six lines ycode keeps of what it is
 * (RK_INTRO; core/agent/intro.c), written from the repository or by the person. A line edited here is the person's once
 * saved: it is not written over; what is written for it later is shown under it, to be taken instead. What comes while the
 * dialog is open goes into the lines that are not being edited. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define FIELD_W 456.0f         /* a field's text, in a dialog of 520 (KIT_DIALOG_FORM) */
#define FIELD_PAD 18.0f
#define ROW_H 20.0f
#define ROW_LOSS 0.08f
#define FROM_SHOWN 4           /* files named under the lines; past them how many more */

typedef struct { char text[YC_INTRO_LINE_MAX + 1], base[YC_INTRO_LINE_MAX + 1], fresh[YC_INTRO_LINE_MAX + 1]; bool mine; } line;   /* base: the core's */
static struct {
    bool open;
    int64_t project;
    uint64_t ver;              /* the resource's as taken in last */
    double since;
    bool have, stale;
    line l[YC_INTRO_LINES];
    char state[12], error[400], readme[YC_INTRO_WHAT_MAX + 1], from[400], by[120];
    int64_t written;
} V;

void ui_intro_open(int64_t project) {
    memset(&V, 0, sizeof V);
    V.open = true;
    V.project = project;
    ui_res_refresh((yc_rkey){ RK_INTRO, project, 0, NULL });   /* (looked at whether it is out of date) */
}
bool ui_intro_dialog_open(void) { return V.open; }

static const char *str(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }

static void take(const ui_res *r) {
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *o = yyjson_doc_get_root(d), *arr = yyjson_obj_get(o, "lines");
    for (int k = 0; k < YC_INTRO_LINES; k++) {
        yyjson_val *x = yyjson_arr_get(arr, (size_t)k);
        line *l = &V.l[k];
        bool edited = strcmp(l->text, l->base) != 0;
        yb_snprintf(l->base, sizeof l->base, "%s", str(x, "text"));
        yb_snprintf(l->fresh, sizeof l->fresh, "%s", str(x, "fresh"));
        l->mine = yyjson_is_true(yyjson_obj_get(x, "mine"));
        if (!edited) memcpy(l->text, l->base, sizeof l->text);
    }
    yb_snprintf(V.state, sizeof V.state, "%s", str(o, "state"));
    yb_snprintf(V.error, sizeof V.error, "%s", str(o, "error"));
    yb_snprintf(V.readme, sizeof V.readme, "%s", str(o, "readme"));
    V.stale = yyjson_is_true(yyjson_obj_get(o, "stale"));
    V.written = yyjson_get_sint(yyjson_obj_get(o, "written"));
    yb_snprintf(V.by, sizeof V.by, "%s%s%s", str(o, "agent"), *str(o, "model") ? " \xc2\xb7 " : "", str(o, "model"));
    const char *s = str(o, "sources");
    int n = 0;
    size_t at = 0;
    V.from[0] = 0;
    for (; *s; n++) {
        size_t len = strcspn(s, "\n");
        if (n < FROM_SHOWN && at < sizeof V.from) at += (size_t)yb_snprintf(V.from + at, sizeof V.from - at, "%s%.*s", n ? ", " : "", (int)len, s);
        s += len;
        if (*s) s++;
    }
    if (n > FROM_SHOWN && at < sizeof V.from) yb_snprintf(V.from + at, sizeof V.from - at, " +%d", n - FROM_SHOWN);
    yyjson_doc_free(d);
    V.have = true;
}

static bool edited(int k) { return strcmp(V.l[k].text, V.l[k].base) != 0; }

static void send(int what, int k, const char *text) {
    yc_msg *m = yc_msg_new(CMD_INTRO);
    m->project = V.project;
    m->i1 = what;
    m->i2 = k;
    m->s1 = text ? yb_strdup(text) : NULL;
    yc_core_send(m);
}

static void save(void) {
    for (int k = 0; k < YC_INTRO_LINES; k++) if (edited(k)) { send(YC_INTRO_SAY, k, V.l[k].text); memcpy(V.l[k].base, V.l[k].text, sizeof V.l[k].base); }
}

/* a line's field is as high as what is in it, 2 to 6 rows; past that it scrolls. By the width of the text and not by laying it
 * out: broken at words it can take a little more than its width says (ROW_LOSS of a row for each) */
static float field_height(cui_ctx *ui, const char *text) {
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, text, -1).width;
    int rows = 1 + (int)(w / (FIELD_W * (1 - ROW_LOSS)));
    for (const char *c = text; *c; c++) rows += *c == '\n';
    return FIELD_PAD + ROW_H * (float)(rows < 2 ? 2 : rows > 6 ? 6 : rows);
}

static void one_line(cui_ctx *ui, int k) {
    static const int NAMES[YC_INTRO_LINES] = { TR_intro_what, TR_intro_parts, TR_intro_offers, TR_intro_needs, TR_intro_run, TR_intro_not };
    static const int HINTS[YC_INTRO_LINES] = { TR_intro_what_hint, TR_intro_parts_hint, TR_intro_offers_hint, TR_intro_needs_hint, TR_intro_run_hint, TR_intro_not_hint };
    line *l = &V.l[k];
    cui_push_id_int(ui, k);
    cui_column(ui, .width = CUI_FILL, .gap = 4) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, yc_tr(NAMES[k]), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            if (l->mine) kit_badge(ui, TR(intro_mine), NULL);
            cui_box(ui, .width = CUI_FILL) {}
            if (l->mine && kit_link(ui, "intro-back", l->fresh[0] ? TR(intro_take_fresh) : TR(intro_give_back))) {
                memcpy(l->text, l->base, sizeof l->text);   /* (what is typed goes with it) */
                send(YC_INTRO_GIVE_BACK, k, NULL);
            }
        }
        const char *hint = k == YC_INTRO_WHAT && V.readme[0] ? V.readme : yc_tr(HINTS[k]);
        kit_textarea(ui, "intro-line", l->text, k == YC_INTRO_WHAT ? YC_INTRO_WHAT_MAX + 1 : sizeof l->text, .framed = true, .height = field_height(ui, l->text[0] ? l->text : hint), .placeholder = hint);
        if (l->mine && l->fresh[0]) {
            char say[YC_INTRO_LINE_MAX + 80];
            TRF(say, sizeof say, intro_fresh, TS("text", l->fresh));
            kit_text(ui, say, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
        }
    }
    cui_pop_id(ui);
}

static bool at_work(void) { return V.state[0] && strcmp(V.state, "idle") != 0; }

static void how_it_stands(cui_ctx *ui) {   /* a line under the title: being written, why it was not, out of date, where it is from */
    char say[900], ago[32];
    if (at_work()) { kit_shimmer(ui, !strcmp(V.state, "waiting") ? TR(intro_waiting) : !strcmp(V.state, "reading") ? TR(intro_reading) : TR(intro_asking)); return; }
    if (V.error[0]) { TRF(say, sizeof say, intro_failed, TS("why", yc_tr_core_rot(V.error))); kit_text(ui, say, .small = true, .tone = KIT_TONE_ERROR, .fill = true, .anywhere = true); }
    if (!V.written) { if (!V.error[0]) kit_text(ui, TR(intro_none), .small = true, .tone = KIT_TONE_MUTED, .fill = true); return; }
    ui_ago(V.written, (int64_t)time(NULL), ago, sizeof ago);
    TRF(say, sizeof say, intro_from, TS("files", V.from), TS("who", V.by), TS("when", ago));
    kit_text(ui, say, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
    if (V.stale) kit_text(ui, TR(intro_stale), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
}

void ui_intro_dialog(cui_ctx *ui) {
    const ui_project *p = V.open ? model_project(V.project) : NULL;
    if (V.open && !p) V.open = false;   /* (gone meanwhile) */
    char title[200];
    TRF(title, sizeof title, intro_title, TS("name", p && p->name ? p->name : ""));
    kit_dialog(ui, title, &V.open, .size = KIT_DIALOG_FORM, .description = TR(intro_desc)) {
        const ui_res *r = ui_res_use((yc_rkey){ RK_INTRO, V.project, 0, NULL }, YC_PRIO_VISIBLE);
        if (r->state == RS_READY && r->blob && (!V.have || r->ver != V.ver)) { V.ver = r->ver; take(r); }
        if (!V.since) V.since = cui_time(ui);
        bool any = false, changed = false;
        for (int k = 0; k < YC_INTRO_LINES; k++) { any |= V.l[k].base[0] != 0; changed |= edited(k); }
        if (V.have) {
            how_it_stands(ui);
            for (int k = 0; k < YC_INTRO_LINES; k++) one_line(ui, k);
        } else if (r->state == RS_ERROR) kit_text(ui, r->error ? yc_tr_core_rot(r->error) : TR(common_res_failed), .small = true, .tone = KIT_TONE_ERROR, .fill = true);
        else kit_skeleton(ui, "intro-wait", 8, 34, 0, KIT_AT_ONCE(V.since));
        kit_dialog_footer(ui) {
            if (at_work()) { if (kit_button(ui, "intro-stop", TR(intro_stop), KIT_BUTTON_NEUTRAL, true)) send(YC_INTRO_STOP, 0, NULL); }
            else if (kit_button(ui, "intro-write", any || V.written ? TR(intro_again) : TR(intro_write), any ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_TINTED, V.have)) send(YC_INTRO_WRITE, 0, yc_tr_tag(yc_tr_locale()));
            cui_box(ui, .width = CUI_FILL) {}
            if (kit_button(ui, "intro-close", changed ? TR(common_cancel) : TR(intro_close), KIT_BUTTON_GHOST, true)) V.open = false;
            if (kit_button(ui, "intro-save", TR(intro_save), KIT_BUTTON_PRIMARY, changed)) { save(); V.open = false; }
        }
    }
}

/* self test: how it stands (1 at work, 2 idle; 0 nothing here yet), a line's text and whose it is */
int ui_intro_test(int k, const char **text, bool *mine, const char **fresh, bool *stale, const char **error) {
    if (text) *text = V.l[k].text;
    if (mine) *mine = V.l[k].mine;
    if (fresh) *fresh = V.l[k].fresh;
    if (stale) *stale = V.stale;
    if (error) *error = V.error;
    return !V.have ? 0 : at_work() ? 1 : 2;
}
void ui_intro_test_type(int k, const char *text) { yb_snprintf(V.l[k].text, sizeof V.l[k].text, "%s", text); save(); }
void ui_intro_test_do(int what, int k) { send(what, k, what == YC_INTRO_WRITE ? yc_tr_tag(yc_tr_locale()) : NULL); }
void ui_intro_test_close(void) { V.open = false; }
