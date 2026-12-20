/* A selection translated (docs/design/agent/translation-select.md SL1, SL2, SL6): text chosen in the conversation, the
 * editor or a terminal, translated in a popover by where the selection ends, streamed as it comes. Copy; close (Esc, a
 * click outside, the close button) ends it (CMD_TRANSLATE_TEXT's STOP when it still runs).
 *
 * The translation is the core's (RK_TEXT_TRANSLATION, its key's path made here as there: proto yc_seltr_path), in memory
 * only. What is open is the window's: one popover at a time, its text a copy (YC_SELTR_IN at most). Asked to go to a
 * direct endpoint (a third party's) for the first time, it asks first (translation.selectionAllowed keeps the one allowed).
 * UI thread. */
#include "base/util.h"
#include "proto/link.h"
#include "ui/ui_internal.h"
#include <ykit/kit.h>
#include "ui/settings.h"
#include "ui/lang/tr.h"
#include "client/res.h"
#include <stdlib.h>
#include <string.h>

#define SL_POP "seltr-pop"
#define SL_W_MIN 320.0f       /* the popover's width: the window's less a margin, between these */
#define SL_W_MAX 560.0f
#define SL_BODY_MAX 300.0f    /* its text's scroll area grows with it up to this, and 40 % of the window (the popover: the room by its anchor) */

static struct {
    bool open, confirm, asked;   /* confirm: asking first (SL6); asked: CMD_TRANSLATE_TEXT sent */
    bool to_open;                /* the popover opened next frame: asked from inside another popover (the conversation's bar),
                                  * opened now it would be that one's and close with it */
    bool cut;                    /* its text cut at YC_SELTR_IN */
    char *text;                  /* the selection's (a copy) */
    size_t n;
    char path[48], lang[24];
    cui_rect anchor;
    double since;                /* opened at (its skeleton's start) */
} S;

static void ask(void) {
    yc_msg *m = yc_msg_new(CMD_TRANSLATE_TEXT);
    m->s1 = yb_strdup(S.lang);
    m->s2 = yb_strndup(S.text, S.n);
    m->i1 = YC_TRANSLATE_START;
    m->i2 = S.cut;
    yc_core_send(m);
    S.asked = true;
}

static void close_now(void) {
    if (!S.open) return;
    /* a running one ended (the core keeps a done one: the cache); its path names which */
    if (S.asked) {
        yc_msg *m = yc_msg_new(CMD_TRANSLATE_TEXT);
        m->s1 = yb_strdup(S.lang);
        m->s3 = yb_strdup(S.path);
        m->i1 = YC_TRANSLATE_STOP;
        yc_core_send(m);
        S.asked = false;
    }
    free(S.text);
    S.text = NULL;
    S.open = false;
}

/* the direct endpoint the translation goes to ("api:<id>" chosen), NULL a CLI */
static const ui_agent *direct_of(const char *spec) {
    if (!spec || strncmp(spec, "api:", 4)) return NULL;
    for (int i = 0; i < M.ndirect; i++) if (!strcmp(M.direct[i].id, spec + 4)) return &M.direct[i];
    return model_agent(spec + 4);
}

static void url_host(const char *url, char *out, size_t cap) {
    const char *h = url ? strstr(url, "://") : NULL;
    h = h ? h + 3 : url ? url : "";
    size_t n = *h == '[' ? strcspn(h, "]") + (strchr(h, ']') ? 1 : 0) : strcspn(h, "/:?#");
    yb_snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), h);
}

/* "Sent to MiniMax (api.minimaxi.com)" / "Sent to Claude": where the text went (SL6, api-client.md AP10) */
static void where_text(const char *agent, char *out, size_t cap) {
    const ui_agent *d = direct_of(agent);
    const ui_agent *a = d ? d : agent && *agent ? model_agent(agent) : NULL;
    const char *name = a && a->name ? a->name : agent && *agent ? agent : "?";
    if (d && d->url) {
        char host[96];
        url_host(d->url, host, sizeof host);
        TRF(out, cap, seltr_sent_host, TS("name", name), TS("host", host));
    } else TRF(out, cap, seltr_sent, TS("name", name));
}

void ui_seltr_open(cui_ctx *ui, const char *text, size_t n, cui_rect anchor) {
    if (!text || !n) return;
    close_now();
    S.cut = n > YC_SELTR_IN;
    if (S.cut) n = yb_utf8_cut(text, n, YC_SELTR_IN);
    S.text = yb_strndup(text, n);
    S.n = n;
    yb_snprintf(S.lang, sizeof S.lang, "%s", ui_translate_lang());
    yc_seltr_path(S.path, sizeof S.path, S.lang, S.text, S.n);
    S.anchor = anchor.w > 0 || anchor.h > 0 ? anchor : (cui_rect){ anchor.x, anchor.y, 1, 1 };
    S.open = true;
    S.since = cui_time(ui);
    const char *spec = ui_pref_text(PREF_TEXT_TR_AGENT);
    S.confirm = direct_of(spec) && strcmp(ui_pref_text(PREF_TEXT_TR_SEL_OK), spec);   /* a third party's, not allowed yet */
    if (!S.confirm) ask();
    S.to_open = true;
}

bool ui_seltr_is_open(void) { return S.open; }

static void confirm_body(cui_ctx *ui) {
    const char *spec = ui_pref_text(PREF_TEXT_TR_AGENT);
    char where[300], line[400];
    const ui_agent *d = direct_of(spec);
    char host[96] = "";
    if (d) url_host(d->url, host, sizeof host);
    yb_snprintf(where, sizeof where, "%s", d && d->name ? d->name : spec);
    TRF(line, sizeof line, seltr_confirm, TS("name", where), TS("host", host));
    kit_text(ui, line, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END) {
        if (kit_button(ui, "seltr-no", TR(common_cancel), KIT_BUTTON_GHOST, true)) { close_now(); cui_popover_close(ui, SL_POP); }
        if (kit_button(ui, "seltr-yes", TR(seltr_confirm_yes), KIT_BUTTON_PRIMARY, true)) {
            ui_pref_set_text(PREF_TEXT_TR_SEL_OK, spec);
            S.confirm = false;
            ask();
        }
    }
}

static void body(cui_ctx *ui) {
    const kit_palette *p = kit_pal();
    const ui_res *r = ui_res_use((yc_rkey){ RK_TEXT_TRANSLATION, 0, 0, S.path }, YC_PRIO_VISIBLE);
    ui_translation d;
    bool have = ui_translation_fields(r, &d);
    bool running = have && (d.state == UI_TRS_WAITING || d.state == UI_TRS_RUNNING);
    char head[192];
    TRF(head, sizeof head, chat_translation_head, TS("lang", ui_translate_lang_label(S.lang)));
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
        if (have && d.model && *d.model) {
            char both[320];
            yb_snprintf(both, sizeof both, "%s · %s", head, d.model);
            kit_text(ui, both, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
        } else kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
        if (have && d.state == UI_TRS_DONE && d.text && kit_copy_button(ui, "seltr-copy", d.text)) kit_toast(ui, TR(common_copied), 1);
        if (kit_icon_button(ui, CUI_ICON_X, TR(win_close))) { close_now(); cui_popover_close(ui, SL_POP); return; }
    }
    if (have && d.state == UI_TRS_ERROR) {
        kit_alert(ui, TR(chat_translate_failed), d.error ? yc_tr_core_rot(d.error) : NULL, KIT_TONE_ERROR);
        if (kit_button(ui, "seltr-retry", TR(chat_translate_retry), KIT_BUTTON_NEUTRAL, true)) ask();
        return;
    }
    if (have && d.text && *d.text) {
        cui_scroll_info si = cui_scroll_get(ui, "seltr-body");
        float cap = cui_viewport_size(ui).y * 0.4f;   /* (a low window: its head and foot stay in the popover's room) */
        if (cap > SL_BODY_MAX) cap = SL_BODY_MAX;
        float h = si.content_h <= 0 ? 40 : si.content_h < cap ? si.content_h : cap;   /* as high as its text, at most */
        cui_scroll(ui, .id = "seltr-body", .width = CUI_FILL, .height = CUI_PX(h)) {
            cui_markdown(ui, "seltr-md", d.text, .size = KIT_FONT, .color = kit_c(p->text), .streaming = running,
                         .code_block = running ? NULL : ui_markdown_code);
        }
    } else {   /* nothing yet: its lines' place held from the first frame (it was empty) */
        kit_skeleton(ui, "seltr-skel", 3, 20.0f, 0, KIT_AT_ONCE(S.since));
    }
    if (S.cut || (have && d.cut)) kit_text(ui, TR(seltr_cut), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (have && d.agent && *d.agent) {
        char where[400];
        where_text(d.agent, where, sizeof where);
        kit_text(ui, where, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
    }
}

void ui_seltr_frame(cui_ctx *ui) {
    if (!S.open) return;
    ui_translate_kinds();
    if (S.to_open) { S.to_open = false; cui_popover_open(ui, SL_POP); }
    else if (!cui_popover_is_open(ui, SL_POP)) { close_now(); return; }   /* closed (Esc, a click outside) */
    cui_vec2 win = cui_viewport_size(ui);
    float w = win.x - 32;
    w = w < SL_W_MIN ? SL_W_MIN : w > SL_W_MAX ? SL_W_MAX : w;
    kit_popover(ui, SL_POP, .anchor = S.anchor, .placement = CUI_PLACE_BOTTOM, .width = w, .pad = 10, .gap = 8, .keep_open = true) {
        if (S.confirm) confirm_body(ui);
        else body(ui);
    }
    if (S.open && cui_key_pressed(ui, CUI_KEY_ESCAPE)) { close_now(); cui_popover_close(ui, SL_POP); }
}

/* ---- self tests ---- */

int ui_seltr_test_state(const char **text, bool *confirm) {
    if (text) *text = NULL;
    if (confirm) *confirm = S.confirm;
    if (!S.open) return -1;
    if (S.confirm) return UI_TRS_NONE;
    const ui_res *r = ui_res_peek((yc_rkey){ RK_TEXT_TRANSLATION, 0, 0, S.path });
    ui_translation d;
    if (!ui_translation_fields(r, &d)) return UI_TRS_WAITING;
    if (text) *text = d.text;
    return d.state;
}

void ui_seltr_test_confirm(bool yes) {
    if (!S.open || !S.confirm) return;
    if (!yes) { close_now(); return; }
    ui_pref_set_text(PREF_TEXT_TR_SEL_OK, ui_pref_text(PREF_TEXT_TR_AGENT));
    S.confirm = false;
    ask();
}

void ui_seltr_test_close(cui_ctx *ui) { close_now(); cui_popover_close(ui, SL_POP); }
