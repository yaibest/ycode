/* A bot's own skills in the window (docs/design/bot/reach.md BR2; the core's are bot/botskill.c, RK_BOT_SKILLS): the settings'
 * section (what it has: it wrote it or its owner installed it; off, deleted, opened), the card of one that waits for its
 * owner (the overview, the section), the note in the conversation that learned one (undone from there), and the dialog
 * with one's whole text: for one that waits, what it would change, agreed to or not. The owner's word goes as
 * CMD_BOT_SKILL with the version they looked at: written again meanwhile, the core refuses it. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define LISTS_KEPT 3          /* bots whose list is kept decoded (their conversations beside each other) */
#define ACTED_SECONDS 2.0     /* after a click its buttons wait so long for the core's word */
#define TEXT_HIGH 380.0f      /* the dialog's text at most (its own scroll) */
#define FILES_SHOWN 12        /* its files named; past them counted */

static struct { int64_t bot; uint64_t ver; yyjson_doc *doc; unsigned used; } lists[LISTS_KEPT];
static struct { char key[96]; double at; } acted;
static struct {               /* the dialog: the skill shown */
    int64_t bot;
    char name[96];
    uint64_t ver;
    yyjson_doc *doc;
} D;
static struct { int64_t bot; char name[96]; } del;   /* "delete it?" */
static int notes_drawn, undo_drawn, cards_drawn;      /* self test: so far */

static const char *str(yyjson_val *o, const char *key) { const char *s = yyjson_get_str(yyjson_obj_get(o, key)); return s ? s : ""; }
static int64_t num(yyjson_val *o, const char *key) { return yyjson_get_sint(yyjson_obj_get(o, key)); }
static bool yes(yyjson_val *o, const char *key) { return yyjson_is_true(yyjson_obj_get(o, key)); }

static yyjson_val *list_of(int64_t bot, const ui_res **res) {   /* used at once: the next call may free it */
    static unsigned clock;
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_SKILLS, bot, 0, NULL }, YC_PRIO_VISIBLE);
    if (res) *res = r;
    if (!r || !r->blob) return NULL;
    int at = 0;
    for (int i = 0; i < LISTS_KEPT; i++) {
        if (lists[i].bot == bot) { at = i; break; }
        if (lists[i].used < lists[at].used) at = i;
    }
    if (lists[at].bot != bot || lists[at].ver != r->ver || !lists[at].doc) {
        yyjson_doc_free(lists[at].doc);
        lists[at].doc = yyjson_read(r->blob, r->n, 0);
        lists[at].bot = bot;
        lists[at].ver = r->ver;
    }
    lists[at].used = ++clock;
    return yyjson_doc_get_root(lists[at].doc);
}

static yyjson_val *named(yyjson_val *list, const char *which, const char *name) {
    yyjson_val *arr = yyjson_obj_get(list, which), *o;
    size_t i, n;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, o) if (!strcmp(str(o, "name"), name)) return o;
    return NULL;
}

static void act_key(char *out, size_t cap, int64_t bot, const char *name) { yb_snprintf(out, cap, "%lld:%s", (long long)bot, name); }

static bool can_act(cui_ctx *ui, int64_t bot, const char *name) {
    char k[96];
    act_key(k, sizeof k, bot, name);
    double left = strcmp(k, acted.key) ? 0 : acted.at + ACTED_SECONDS - cui_time(ui);
    if (left > 0) cui_request_wakeup(ui, (float)left);
    return left <= 0;
}

static void send(cui_ctx *ui, int64_t bot, int op, const char *name, int64_t at) {
    yc_msg *m = yc_msg_new(CMD_BOT_SKILL);
    m->ver = (uint64_t)bot;
    m->i1 = op;
    m->s1 = yb_strdup(name);
    m->thread = at;
    yc_core_send(m);
    if (ui) { act_key(acted.key, sizeof acted.key, bot, name); acted.at = cui_time(ui); }
}

static void show(int64_t bot, const char *name) {
    yyjson_doc_free(D.doc);
    memset(&D, 0, sizeof D);
    D.bot = bot;
    yb_snprintf(D.name, sizeof D.name, "%s", name);
}

static void hide(void) { yyjson_doc_free(D.doc); memset(&D, 0, sizeof D); }

static void day(int64_t at, char *out, size_t cap) {
    struct tm tm;
    yb_localtime(at, &tm);
    strftime(out, cap, "%Y-%m-%d", &tm);
}

/* ---- one that waits: what it is, where it came from; read whole before it is agreed to ---- */
void ui_bot_skill_card(cui_ctx *ui, const ui_bot *b, yyjson_val *w) {
    const char *name = str(w, "name");
    char line[300];
    cards_drawn++;
    if (*str(w, "from")) TRF(line, sizeof line, botskill_from, TS("from", yc_tr_core_rot(str(w, "from"))));
    else yb_snprintf(line, sizeof line, "%s", TR(botskill_title));
    kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    if (yes(w, "change")) TRF(line, sizeof line, botskill_would_change, TS("name", name));
    else TRF(line, sizeof line, botskill_would_learn, TS("name", name));
    kit_text(ui, line, .medium = true, .fill = true);
    if (*str(w, "desc")) kit_text(ui, str(w, "desc"), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    bool can = can_act(ui, b->id, name);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
        if (kit_button(ui, "skill-read", TR(botskill_read), KIT_BUTTON_PRIMARY, true)) show(b->id, name);
        if (kit_button(ui, "skill-yes", TR(botskill_agree), KIT_BUTTON_NEUTRAL, can)) send(ui, b->id, YC_BSKCMD_ACCEPT, name, num(w, "at"));
        if (kit_button(ui, "skill-no", TR(botskill_refuse), KIT_BUTTON_GHOST, can)) send(ui, b->id, YC_BSKCMD_REFUSE, name, num(w, "at"));
    }
}

/* ---- the settings' section ---- */
static void open_file(const ui_bot *b, yyjson_val *s) {   /* its SKILL.md: in the bot's own folder an editor tab, one installed in the file manager */
    const char *path = str(s, "path");
    const ui_project *p = model_project(b->project);
    size_t fn = b->folder ? strlen(b->folder) : 0;
    if (yes(s, "own") && p && fn && !strncmp(path, b->folder, fn) && path[fn] == '/') { ui_tab_open_file(p->root, path + fn + 1, false); return; }
    yc_msg *m = yc_msg_new(CMD_REVEAL);
    m->s1 = yb_strdup(path);
    yc_core_send(m);
}

static void row(cui_ctx *ui, const ui_bot *b, yyjson_val *s) {
    const char *name = str(s, "name");
    bool own = yes(s, "own"), off = yes(s, "off"), can = can_act(ui, b->id, name);
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "on", !off) && can) send(ui, b->id, off ? YC_BSKCMD_ON : YC_BSKCMD_OFF, name, 0);
        cui_column(ui, .width = CUI_FILL, .gap = 1) {
            char when[16], line[96];
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, name, .nowrap = true, .fill = true, .tone = off ? KIT_TONE_DIM : 0);
                day(num(s, "at"), when, sizeof when);
                yb_snprintf(line, sizeof line, "%s \xc2\xb7 %s", own ? TR(botskill_own) : TR(botskill_installed), when);
                kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
            kit_text(ui, str(s, "desc"), .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
            if (*str(s, "desc")) kit_tooltip(ui, str(s, "desc"), 0);
        }
        kit_dropdown(ui, "more", .icon = CUI_ICON_SETTINGS, .tip = TR(botskill_more), .placement = CUI_PLACE_BOTTOM_END, .width = 180) {
            if (kit_menu_item(ui, TR(botskill_read))) show(b->id, name);
            if ((own || !M.core.remote) && kit_menu_item(ui, own ? TR(botskill_open) : TR(bot_reveal))) open_file(b, s);
            if (yes(s, "undo") && kit_menu_item(ui, TR(botskill_undo))) send(ui, b->id, YC_BSKCMD_UNDO, name, num(s, "at"));
            if (kit_menu_item(ui, TR(botskill_delete))) { del.bot = b->id; yb_snprintf(del.name, sizeof del.name, "%s", name); }
        }
    }
}

static const char *why_text(int why) {
    static const int W[] = { 0, TR_core_bot_skill_why_no_md, TR_core_bot_skill_why_no_meta, TR_core_bot_skill_why_name, TR_core_bot_skill_why_md_big, TR_core_bot_skill_why_files,
                             TR_core_bot_skill_why_bytes, TR_core_bot_skill_why_link, TR_core_bot_skill_why_deep, TR_core_bot_skill_why_taken, TR_core_bot_skill_why_full };
    return why > 0 && why < (int)(sizeof W / sizeof W[0]) ? yc_tr(W[why]) : "";
}

void ui_bot_skills_section(cui_ctx *ui, const ui_bot *b) {
    const ui_res *r;
    yyjson_val *l = list_of(b->id, &r), *o;
    kit_text(ui, TR(botskill_title), .small = true, .tone = KIT_TONE_MUTED);
    kit_text(ui, TR(botskill_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (!l) { ui_res_wait(ui, r, "bsk-wait", 2, 40, 0); return; }
    yyjson_val *live = yyjson_obj_get(l, "skills"), *waits = yyjson_obj_get(l, "waiting"), *no = yyjson_obj_get(l, "refused");
    size_t i, n;
    const kit_palette *p = kit_pal();
    cui_push_id(ui, "bsk-waits");
    if (yyjson_is_arr(waits)) yyjson_arr_foreach(waits, i, n, o) {
        cui_push_id(ui, str(o, "name"));
        cui_column(ui, .width = CUI_FILL, .pad = 12, .gap = 8, .bg = kit_c(p->group_bg), .border = 1, .border_color = kit_over(p->group_bg, p->popup_border), .radius = 8) { ui_bot_skill_card(ui, b, o); }
        cui_pop_id(ui);
    }
    cui_pop_id(ui);
    if (!yyjson_arr_size(live)) kit_text(ui, TR(botskill_none), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_push_id(ui, "bsk-live");
    if (yyjson_is_arr(live)) yyjson_arr_foreach(live, i, n, o) { cui_push_id(ui, str(o, "name")); row(ui, b, o); cui_pop_id(ui); }
    cui_pop_id(ui);
    if (yyjson_is_arr(no)) yyjson_arr_foreach(no, i, n, o) {   /* written, not taken: it was told why */
        char s[300];
        TRF(s, sizeof s, botskill_not_taken, TS("name", str(o, "name")), TS("why", why_text((int)num(o, "why"))));
        kit_text(ui, s, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    }
}

/* ---- the note in its conversation (titled "skill:<its change's time>:<name>"; 0: it waits) ---- */
bool ui_bot_skill_note(cui_ctx *ui, const ui_thread *t, const ui_item *it, const char *text) {
    if (!it->title || strncmp(it->title, "skill:", 6)) return false;
    const ui_bot *b = ui_bot_page_bot(t);
    char *end;
    int64_t at = strtoll(it->title + 6, &end, 10);
    if (!b || *end != ':') return false;
    const char *name = end + 1;
    yyjson_val *l = list_of(b->id, NULL), *o;
    notes_drawn++;
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .wrap = true) {
        kit_text(ui, yc_tr_core_rot(text), .small = true, .tone = KIT_TONE_DIM);
        if (!at) {
            if ((o = named(l, "waiting", name)) && kit_link(ui, "skill-look", TR(botskill_look))) show(b->id, name);
        } else {   /* while nothing changed it since */
            bool live = (o = named(l, "skills", name)) && num(o, "at") == at, gone = !live && (o = named(l, "gone", name)) && num(o, "at") == at;
            if (live && kit_link(ui, "skill-read", TR(botskill_look))) show(b->id, name);
            if (((live && yes(o, "undo")) || gone)) { undo_drawn++; if (can_act(ui, b->id, name) && kit_link(ui, "skill-undo", TR(botskill_undo))) send(ui, b->id, YC_BSKCMD_UNDO, name, at); }
        }
    }
    return true;
}

/* ---- one whole ---- */
static void files_line(cui_ctx *ui, yyjson_val *files) {
    yyjson_val *f;
    size_t i, n;
    int more = 0;
    if (yyjson_arr_size(files) < 2 && !yes(yyjson_arr_get(files, 0), "script")) return;   /* (SKILL.md alone) */
    cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
        yyjson_arr_foreach(files, i, n, f) {
            if (i >= FILES_SHOWN) { more++; continue; }
            bool script = yes(f, "script");
            int state = (int)num(f, "state");
            char s[300];
            yb_snprintf(s, sizeof s, "%s%s%s%s", str(f, "path"), script ? " \xc2\xb7 " : "", script ? TR(skills_script) : "", state == 3 ? " \xe2\x88\x92" : state == 1 ? " +" : "");
            kit_text(ui, s, .small = true, .mono = true, .tone = script && state && state != 3 ? KIT_TONE_WARNING : KIT_TONE_DIM, .nowrap = true);
        }
        if (more) { char s[48]; TRF(s, sizeof s, bothome_more, TN("n", more)); kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM); }
    }
}

static void whole(cui_ctx *ui) {
    const ui_bot *b = D.bot ? model_bot(D.bot) : NULL;
    if (!b) { hide(); return; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_SKILLS, D.bot, 0, D.name }, YC_PRIO_VISIBLE);
    if (r && r->blob && (!D.doc || D.ver != r->ver)) { yyjson_doc_free(D.doc); D.doc = yyjson_read(r->blob, r->n, 0); D.ver = r->ver; }
    yyjson_val *o = yyjson_doc_get_root(D.doc);
    bool waits = yes(o, "waits"), open = true, over = false;
    if (o && !yes(o, "there")) { hide(); return; }   /* (refused, deleted meanwhile) */
    char title[200], from[300] = "";
    if (waits && yes(o, "change")) TRF(title, sizeof title, botskill_would_change, TS("name", D.name));
    else if (waits) TRF(title, sizeof title, botskill_would_learn, TS("name", D.name));
    else yb_snprintf(title, sizeof title, "%s", D.name);
    if (waits && *str(o, "from")) TRF(from, sizeof from, botskill_from, TS("from", yc_tr_core_rot(str(o, "from"))));
    kit_dialog(ui, title, &open, .width = 660, .description = waits ? TR(botskill_dialog_desc) : NULL) {
        if (*from) kit_text(ui, from, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        if (!o) ui_res_wait(ui, r, "skill-wait", 8, 20, 0);
        else {
            files_line(ui, yyjson_obj_get(o, "files"));
            yyjson_val *text = yyjson_obj_get(o, "text");
            cui_scroll_info si = cui_scroll_get(ui, "skill-text");
            float h = si.content_h > 0 && si.content_h < TEXT_HIGH ? si.content_h : TEXT_HIGH;
            cui_scroll(ui, .id = "skill-text", .width = CUI_FILL, .height = CUI_PX(h)) {
                ui_code_view(ui, "skill-code", yes(o, "change") ? "diff" : "text", yyjson_get_str(text), (int)yyjson_get_len(text), 0);
            }
            if (yes(o, "cut")) kit_text(ui, TR(botskill_cut), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        }
        kit_dialog_footer(ui) {
            if (waits) {
                bool can = can_act(ui, D.bot, D.name);
                if (kit_button(ui, "skill-later", TR(botskill_later), KIT_BUTTON_GHOST, true)) over = true;
                if (kit_button(ui, "skill-no", TR(botskill_refuse), KIT_BUTTON_NEUTRAL, can)) { send(ui, D.bot, YC_BSKCMD_REFUSE, D.name, num(o, "at")); over = true; }
                if (kit_button(ui, "skill-yes", TR(botskill_agree), KIT_BUTTON_PRIMARY, can)) { send(ui, D.bot, YC_BSKCMD_ACCEPT, D.name, num(o, "at")); over = true; }
            } else if (kit_button(ui, "skill-close", TR(win_close), KIT_BUTTON_NEUTRAL, true)) over = true;
        }
    }
    if (over || !open) hide();
}

void ui_bot_skill_dialogs(cui_ctx *ui) {
    if (D.bot) whole(ui);
    const ui_bot *b = del.bot ? model_bot(del.bot) : NULL;
    if (!b) { del.bot = 0; return; }
    yyjson_val *s = named(list_of(b->id, NULL), "skills", del.name);
    bool own = !s || yes(s, "own"), open = true;
    char title[200];
    TRF(title, sizeof title, botskill_delete_title, TS("name", del.name));
    kit_dialog(ui, title, &open, .width = 460, .description = own ? TR(botskill_delete_own) : TR(botskill_delete_installed)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "del-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) open = false;
            if (kit_button(ui, "del-go", TR(role_delete), KIT_BUTTON_DANGER, true)) { send(ui, b->id, YC_BSKCMD_DELETE, del.name, 0); open = false; }
        }
    }
    if (!open) del.bot = 0;
}

/* self test: how many are live, wait, were not taken; what was drawn since asked; a command as its button sends it; the dialog */
bool ui_bot_skills_test(int64_t bot, int *live, int *waits, int *refused) {
    yyjson_val *l = list_of(bot, NULL);
    if (!l) return false;
    *live = (int)yyjson_arr_size(yyjson_obj_get(l, "skills"));
    *waits = (int)yyjson_arr_size(yyjson_obj_get(l, "waiting"));
    *refused = (int)yyjson_arr_size(yyjson_obj_get(l, "refused"));
    return true;
}
bool ui_bot_skills_test_send(int64_t bot, int op, const char *name) {   /* false: it is not there */
    yyjson_val *l = list_of(bot, NULL), *o = named(l, op == YC_BSKCMD_ACCEPT || op == YC_BSKCMD_REFUSE ? "waiting" : "skills", name);
    if (!o && op == YC_BSKCMD_UNDO) o = named(l, "gone", name);
    if (!o) return false;
    send(NULL, bot, op, name, op == YC_BSKCMD_ACCEPT || op == YC_BSKCMD_REFUSE || op == YC_BSKCMD_UNDO ? num(o, "at") : 0);
    return true;
}
void ui_bot_skills_test_show(int64_t bot, const char *name) { if (name) show(bot, name); else hide(); }
const char *ui_bot_skills_test_text(void) { return D.doc ? str(yyjson_doc_get_root(D.doc), "text") : NULL; }
void ui_bot_skills_test_drawn(int *notes, int *undos, int *cards) { *notes = notes_drawn; *undos = undo_drawn; *cards = cards_drawn; notes_drawn = undo_drawn = cards_drawn = 0; }
