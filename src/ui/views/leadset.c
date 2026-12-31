/* The settings of a project's list (lead_internal.h): how many at once, whether what passed is merged unasked, who does its items and with what access, its main conversation. Each change is
 * made at once. And the field that names who does it, which a dialog has too (leaddlg.c). */
#include "ui/views/lead_internal.h"
#include "ui/views/roleform.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* ---- who does it ---- */

lead_who lead_who_from(const ui_work_who *w) {
    lead_who o;
    memset(&o, 0, sizeof o);
    if (!w->set) return o;
    yb_snprintf(o.role, sizeof o.role, "%s", w->role);
    yb_snprintf(o.agent, sizeof o.agent, "%s", w->agent);
    yb_snprintf(o.model, sizeof o.model, "%s", w->model);
    yb_snprintf(o.level, sizeof o.level, "%s", w->level);
    yb_snprintf(o.mode, sizeof o.mode, "%s", w->mode);
    return o;
}

static void put_who(yyjson_mut_doc *d, yyjson_mut_val *o, const lead_who *w) {
    if (w->role[0]) { yyjson_mut_obj_add_str(d, o, "role", w->role); return; }   /* (it says the rest itself) */
    yyjson_mut_obj_add_str(d, o, "agent", w->agent);
    if (w->model[0]) yyjson_mut_obj_add_str(d, o, "model", w->model);
    if (w->level[0]) yyjson_mut_obj_add_str(d, o, "thought_level", w->level);
    if (w->mode[0]) yyjson_mut_obj_add_str(d, o, "mode", w->mode);
}

char *lead_who_json(const lead_who *w) {
    if (!w->role[0] && !w->agent[0]) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    put_who(d, o, w);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static const char *agent_name(const char *id) {
    const ui_agent *a = model_agent(id);
    return a && a->name ? a->name : id;
}

void lead_who_name(const ui_work_who *w, const ui_work_who *lists, char *out, size_t cap) {
    if ((!w->set || (!(w->role && *w->role) && !(w->agent && *w->agent))) && lists && lists->set) w = lists;
    const ui_role *r = w->set && w->role && *w->role ? ui_role_find(w->role) : NULL;
    if (w->set && w->role && *w->role) lead_join(out, cap, r ? r->name : w->role, "");
    else if (w->set && w->agent && *w->agent) lead_join(out, cap, agent_name(w->agent), w->model);
    else lead_join(out, cap, agent_name(ui_default_agent()), "");
}

bool lead_who_field(cui_ctx *ui, lead_who *w, const char *none) {
    bool changed = false;
    const ui_role *all, *r = w->role[0] ? ui_role_find(w->role) : NULL;
    const int n = ui_roles(&all);
    const char *shown = w->role[0] ? r ? r->name : w->role : w->agent[0] ? agent_name(w->agent) : none ? none : TR(lead_who_choose);
    cui_column(ui, .width = CUI_FILL, .gap = 8) {
        kit_select_field(ui, "who", shown) {
            const char *role = NULL, *agent = NULL;
            if (none && kit_menu_item(ui, none, .checked = !w->role[0] && !w->agent[0])) role = agent = "";
            if (n) kit_menu_label(ui, TR(lead_swap_agents));
            for (int i = 0, k = 0; i < M.nagents && k < RF_AGENTS; i++) {
                const ui_agent *a = &M.agents[i];
                if (a->disabled) continue;
                k++;
                cui_push_id_int(ui, i);
                if (kit_menu_item(ui, a->name ? a->name : a->id, .brand = a->id, .checked = !w->role[0] && !strcmp(a->id, w->agent))) { agent = a->id; role = ""; }
                cui_pop_id(ui);
            }
            if (n) kit_menu_label(ui, TR(lead_swap_roles));
            for (int i = 0; i < n; i++) {
                kit_avatar av;
                ui_role_kit_avatar(&all[i], &av);
                cui_push_id_int(ui, RF_AGENTS * 2 + i);
                if (kit_menu_item(ui, all[i].name, .avatar = &av, .checked = !strcmp(all[i].id, w->role))) { role = all[i].id; agent = ""; }
                cui_pop_id(ui);
            }
            if (role && (strcmp(role, w->role) || strcmp(agent, w->agent))) {
                memset(w, 0, sizeof *w);   /* (the model and the rest were that one's names) */
                yb_snprintf(w->role, sizeof w->role, "%s", role);
                yb_snprintf(w->agent, sizeof w->agent, "%s", agent);
                changed = true;
            }
        }
        if (w->agent[0]) changed |= ui_agent_start_pick(ui, w->agent, w->model, sizeof w->model, w->level, sizeof w->level);
    }
    return changed;
}

/* ---- the settings ---- */

static void send(const lead_view *v, int together, const lead_who *w, const bool *lands) {   /* 0, NULL: that stays */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (together) yyjson_mut_obj_add_int(d, o, "together", together);
    if (lands) yyjson_mut_obj_add_bool(d, o, "lands", *lands);
    if (w && (w->role[0] || w->agent[0])) put_who(d, yyjson_mut_obj_add_obj(d, o, "who"), w);
    else if (w) yyjson_mut_obj_add_null(d, o, "who");
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    ui_lead_send(v->project, YC_LEADCMD_SET, 0, 0, s);
    free(s);
}

/* a setting: its name, what it means, its field under them (the panel is narrow) or, short, at their right */
static void row_begin(cui_ctx *ui, const char *name, const char *says) {
    cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 6 });
    cui_column(ui, .width = CUI_FILL, .gap = 1) {
        kit_text(ui, name, .fill = true);
        if (says) kit_text(ui, says, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    }
}
#define ROW(ui, name, says) for (int r__ = (row_begin((ui), (name), (says)), 1); r__; r__ = 0, cui_box_end(ui))

/* How many at once: a number to be written, with one fewer and one more at its sides. It is taken with Enter or as the field is left: what is no number leaves it as it was, one too large
 * is the most there may be; both are said under it. The places of all projects' agents (agents.startedAtOnce) are raised with it (core/lead/lead.c), and that is said; fewer since: said, with
 * a button that raises them */
enum { TG_FINE, TG_BAD, TG_MOST, TG_RAISED, TG_SHORT };   /* (the last two for the self test) */
static struct { int64_t project; char text[12]; bool edited, raised; int note, sent, left; double at; cui_rect field; int said; } TG;   /* field, said: for the self test */
cui_rect ui_lead_test_number(int *note) { *note = TG.said; return TG.field; }

static int lead_number(const char *s, int most) {   /* 1..most, most + 1 more than that; 0 no such number. A full width digit is one */
    long n = 0;
    int digits = 0;
    while (*s == ' ') s++;
    for (; *s && *s != ' '; digits++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : -1, w = 1;
        if (d < 0 && !strncmp(s, "\xef\xbc", 2) && (unsigned char)s[2] >= 0x90 && (unsigned char)s[2] <= 0x99) { d = (unsigned char)s[2] - 0x90; w = 3; }
        if (d < 0) return 0;
        n = n * 10 + d > most ? most + 1 : n * 10 + d;
        s += w;
    }
    while (*s == ' ') s++;
    return digits && !*s ? (int)n : 0;
}

static void at_once_send(const lead_view *v, int n) {
    TG.raised = n > ui_pref(PREF_STARTED_AT_ONCE);
    TG.sent = n;
    TG.at = yb_now();
    yb_snprintf(TG.text, sizeof TG.text, "%d", n);
    send(v, n, NULL, NULL);
}

static void at_once(cui_ctx *ui, const lead_view *v, const ui_lead_list *l) {
    const int now = l->together < 1 ? 1 : l->together, all = ui_pref(PREF_STARTED_AT_ONCE);
    if (TG.project != v->project) { memset(&TG, 0, sizeof TG); TG.project = v->project; }
    if (TG.sent == now || (TG.sent && yb_now() - TG.at > 3)) TG.sent = 0;
    const bool focused = cui_focused_id(ui) == cui_make_id(ui, "ls-together");
    TG.left = focused ? 0 : TG.left < 9 ? TG.left + 1 : 9;
    if (TG.left > 3) TG.edited = false;   /* (it was closed in the middle of it: that it was left is said a frame or two later, or never) */
    if (!focused && !TG.edited && !TG.sent) yb_snprintf(TG.text, sizeof TG.text, "%d", now);   /* (what is written in it comes a frame later: left alone meanwhile) */
    char s[240];
    const bool fewer = !TG.sent && now > all;   /* (they lowered it since) */
    if (fewer && !TG.edited) TG.note = TG_FINE;
    TG.said = fewer ? TG_SHORT : TG.note ? TG.note : TG.raised && !TG.sent ? TG_RAISED : TG_FINE;
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
            cui_column(ui, .width = CUI_FILL, .gap = 1) {
                kit_text(ui, TR(lead_s_together), .fill = true);
                kit_text(ui, TR(lead_s_together_says), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            }
            cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
                const int shown = TG.sent ? TG.sent : now;
                if (kit_icon_button_on(ui, CUI_ICON_MINUS, TR(lead_s_together_less), shown > 1)) { TG.edited = false; TG.note = TG_FINE; at_once_send(v, shown - 1); }
                int r = 0;
                cui_box(ui, .width = CUI_PX(80)) { r = kit_input(ui, "ls-together", TG.text, sizeof TG.text, .framed = true, .height = 28); }
                TG.field = cui_get_rect(ui, cui_make_id(ui, "ls-together"));
                if (kit_icon_button_on(ui, CUI_ICON_PLUS, TR(lead_s_together_more), shown < YC_LEAD_TOGETHER)) { TG.edited = false; TG.note = TG_FINE; at_once_send(v, shown + 1); }
                else if ((r & (CUI_SUBMITTED | CUI_BLURRED)) && TG.edited) {
                    const int n = lead_number(TG.text, YC_LEAD_TOGETHER);
                    TG.edited = false;
                    TG.note = !n ? TG_BAD : n > YC_LEAD_TOGETHER ? TG_MOST : TG_FINE;
                    const int is = !n ? shown : n > YC_LEAD_TOGETHER ? YC_LEAD_TOGETHER : n;
                    yb_snprintf(TG.text, sizeof TG.text, "%d", is);
                    if (is != shown) at_once_send(v, is);
                } else if (r & CUI_CHANGED) {
                    const int n = lead_number(TG.text, YC_LEAD_TOGETHER);
                    TG.edited = true;
                    TG.note = TG.text[0] && !n ? TG_BAD : TG_FINE;
                    TG.raised = false;
                }
            }
        }
        if (TG.note == TG_BAD) kit_text(ui, TRF(s, sizeof s, lead_s_together_bad, TN("most", YC_LEAD_TOGETHER)), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        else if (TG.note == TG_MOST) kit_text(ui, TRF(s, sizeof s, lead_s_together_most, TN("most", YC_LEAD_TOGETHER)), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        if (fewer) {
            kit_text(ui, TRF(s, sizeof s, lead_s_together_short, TN("want", now), TN("n", all)), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
            cui_row(ui, .width = CUI_FILL) { if (kit_button(ui, "ls-raise", TRF(s, sizeof s, lead_s_together_raise, TN("want", now)), KIT_BUTTON_NEUTRAL, true)) at_once_send(v, now); }
        } else if (TG.raised && !TG.sent) kit_text(ui, TRF(s, sizeof s, lead_s_together_raised, TN("n", all)), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    }
}

void lead_settings(cui_ctx *ui, const lead_view *v) {
    const ui_res *r;
    const ui_lead_list *l = ui_lead_list_use(v->project, &r);
    if (!l) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14) { ui_res_wait(ui, r, "ls-wait", 5, 44, 0); }
        return;
    }
    const bool wait = lead_sent(ui, v, 0);
    lead_who w = lead_who_from(&l->who);
    cui_scroll(ui, .id = "ls-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_x = LEAD_PAD, .pad_top = 14, .pad_bottom = 18, .gap = 14) {
            cui_push_disabled(ui, wait);
            LEAD_HEAD(ui, TR(lead_s_how));
            at_once(ui, v, l);
            cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
                cui_column(ui, .width = CUI_FILL, .gap = 1) {
                    kit_text(ui, TR(lead_s_lands), .fill = true);
                    kit_text(ui, TR(lead_s_lands_says), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
                }
                if (kit_switch(ui, "ls-lands", l->lands)) send(v, 0, NULL, &(bool){ !l->lands });
            }
            ROW(ui, TR(lead_s_who), TR(lead_s_who_says)) {
                char none[200];
                TRF(none, sizeof none, lead_s_who_same, TS("agent", agent_name(ui_default_agent())));
                if (lead_who_field(ui, &w, none)) send(v, 0, &w, NULL);
            }
            if (!w.role[0]) {   /* (a role says it itself) */
                const char *agent = w.agent[0] ? w.agent : ui_default_agent();
                const int asks = rf_mode_asks(agent, w.mode);
                const char *means = asks < 0 ? NULL : asks ? TR(lead_s_access_asks) : TR(lead_s_access_full);
                if (w.agent[0])
                    ROW(ui, TR(lead_s_access), means) {
                        char was[sizeof w.mode];
                        memcpy(was, w.mode, sizeof was);
                        rf_mode(ui, "ls-mode", w.agent, w.mode, sizeof w.mode, TR(lead_s_access_same), false);
                        if (strcmp(was, w.mode)) send(v, 0, &w, NULL);
                    }
                else {   /* (nothing to pick here: which it is, then what that means) */
                    char own[200];
                    TRF(own, sizeof own, lead_s_access_own, TS("mode", rf_mode_name(agent, rf_mode_start(agent))));
                    ROW(ui, TR(lead_s_access), *rf_mode_start(agent) ? own : TR(lead_s_access_same)) { if (means) kit_text(ui, means, .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
                }
            }
            kit_separator(ui);
            LEAD_HEAD(ui, TR(lead_s_keeper));
            const ui_thread *k = v->l && v->l->keeper ? model_thread(v->l->keeper) : NULL;
            ROW(ui, k ? agent_name(k->agent ? k->agent : "") : TR(lead_s_keeper_none), k ? TR(lead_s_keeper_says) : TR(lead_s_keeper_none_says)) {
                cui_row(ui, .width = CUI_FILL) { if (kit_button(ui, "ls-keeper", k ? TR(lead_s_keeper_swap) : TR(lead_s_keeper_make), k ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_PRIMARY, true)) ui_lead_make_keeper(v->project); }
            }
            cui_pop_disabled(ui);
        }
    }
}
