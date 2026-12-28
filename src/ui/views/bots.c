/* Bots in the window (docs/design/bot/bot.md, step 1): the dialog that makes one (a person only: its name, what it
 * does, both optional; its agent), and, once the core has made its folder, its page, where it speaks first (BT9). The bot
 * projects are listed apart in the thread list (threadlist.c). The records are the core's (EV_BOT); this is a copy. */
#include "ui/ui_internal.h"
#include "proto/link.h"
#include "proto/cronsay.h"
#include "ui/views/roleform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define AGENT_CHOICES 256   /* the dialog's agents: past them not offered */

static struct {
    bool open, focus, test_go;
    char name[128], soul[4096], agent[129];
    char waiting[128];   /* made from here: its page opened when it is there */
    bool numbered;       /* ... its name nobody's choice: the core may have put a number after it */
    int64_t after;       /* ... newer than this one */
} B;

void ui_new_bot(void) {
    memset(&B, 0, sizeof B);
    B.open = B.focus = true;
}

void ui_new_bot_again(void) { B.open = B.focus = true; B.agent[0] = 0; }   /* (botmove.c: on another computer now, what was written kept) */

const ui_bot *model_bot(int64_t id) {
    for (int i = 0; i < M.nbots; i++) if (M.bots[i].id == id) return &M.bots[i];
    return NULL;
}

/* 12-10: bots off (the default): no Bots section, no bot page, no automation run; what there is stays as it is */
bool ui_bots_on(void) { return ui_pref(PREF_BOTS) != 0; }
bool ui_bot_shown(const ui_bot *b) { return b && ui_bots_on(); }

/* a new conversation with it, at its own place, `text` in its composer (the draft it was written in is the caller's to empty) */
void ui_bot_ask(int64_t bot, const char *text) {
    const ui_bot *b = model_bot(bot);
    if (!b || b->project <= 0 || !model_project(b->project)) return;
    ui_new_thread(b->project, false);
    ui_thread *d = model_draft(b->project, false);
    if (d && text && *text) { yb_snprintf(ui_draft(d), UI_DRAFT_CAP, "%s", text); d->caret_end = true; }
}

/* model.c: a bot as the core says; one made from here and now there: its page (its first conversation, or its draft) */
void ui_bot_arrived(const ui_bot *b) {
    size_t n = strlen(B.waiting);
    if (!n || (B.numbered ? b->id <= B.after || strncmp(B.waiting, b->name, n) : strcmp(B.waiting, b->name) != 0) || b->project <= 0 || !model_project(b->project)) return;
    B.waiting[0] = 0;
    ui_bot_page_open(b->id);
}

/* BT9: only what it is for, and a name; neither has to be given. Its agent, a small line at the foot */
static void create(const char *name, const char *agent, const char *soul, bool meet, bool number) {
    if (!ui_bots_on()) ui_pref_set(PREF_BOTS, 1);   /* (another computer's, where they were off: it is asked for there) */
    yc_msg *m = yc_msg_new(CMD_BOT_CREATE);
    m->s1 = yb_strdup(name);
    m->s2 = yb_strdup(agent);
    m->s3 = yb_strdup(soul);
    m->s4 = yb_strdup(yc_tr_tag(yc_tr_locale()));   /* (the language it speaks first in) */
    m->i1 = (meet ? YC_BOTNEW_MEET : 0) | (number ? YC_BOTNEW_NUMBER : 0);
    yc_core_send(m);
    yb_snprintf(B.waiting, sizeof B.waiting, "%s", name);
    B.numbered = number;
    B.after = 0;
    for (int i = 0; i < M.nbots; i++) if (M.bots[i].id > B.after) B.after = M.bots[i].id;
}

void ui_bot_dialog(cui_ctx *ui) {
    if (!B.open) return;
    const ui_agent *a = B.agent[0] ? model_agent(B.agent) : NULL;
    if (!a || !a->available || a->disabled) {
        const char *dflt = ui_default_agent();
        a = dflt ? model_agent(dflt) : NULL;
        for (int i = 0; i < M.nagents && (!a || !a->available || a->disabled); i++) a = &M.agents[i];
        if (a && (!a->available || a->disabled)) a = NULL;
        yb_snprintf(B.agent, sizeof B.agent, "%s", a ? a->id : "");
    }
    kit_dialog(ui, TR(bot_new_title), &B.open, .width = 480, .description = TR(bot_new_desc)) {
        kit_text(ui, TR(bot_name), .small = true, .tone = KIT_TONE_MUTED);
        int f = kit_input(ui, "bot-name", B.name, sizeof B.name, .framed = true, .autofocus = B.focus, .placeholder = TR(bot_name_hint));
        B.focus = false;
        kit_text(ui, TR(bot_does), .small = true, .tone = KIT_TONE_MUTED);
        kit_textarea(ui, "bot-soul", B.soul, sizeof B.soul, .framed = true, .height = 72, .placeholder = TR(bot_does_hint));
        if (a) cui_row(ui, .width = CUI_FILL, .gap = 2, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(bot_runs_on), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            kit_dropdown(ui, "bot-agent", .label = a->name ? a->name : a->id, .width = 240) {
                for (int i = 0; i < M.nagents && i < AGENT_CHOICES; i++) {
                    const ui_agent *o = &M.agents[i];
                    if (o->disabled || !o->available) continue;
                    cui_push_id_int(ui, i);
                    if (kit_menu_item(ui, o->name ? o->name : o->id, .brand = o->id, .checked = o == a)) yb_snprintf(B.agent, sizeof B.agent, "%s", o->id);
                    cui_pop_id(ui);
                }
            }
        }
        else kit_text(ui, TR(bot_no_agents), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        if (ui_bot_lives_row(ui)) B.open = false;
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) B.open = false;
            bool go = kit_button(ui, "Create", TR(bot_create), KIT_BUTTON_PRIMARY, a != NULL) || (f & CUI_SUBMITTED) || B.test_go;
            B.test_go = false;
            if (go && a) {
                bool named = B.name[strspn(B.name, " ")] != 0;
                create(named ? B.name : TR(bot_name_hint), B.agent, B.soul, true, !named);
                B.open = false;
            }
        }
    }
}

void ui_bot_test_go(void) { B.test_go = true; }   /* self test: as its Create pressed */
void ui_bot_test_close(void) { B.open = false; }
bool ui_bot_test_open(const char *name, const char *soul) { return B.open && !strcmp(B.name, name) && !strcmp(B.soul, soul); }   /* ... it is there, with that in it */

/* self test: the dialog's fields filled */
void ui_bot_test_fill(const char *name, const char *agent, const char *soul) {
    yb_snprintf(B.name, sizeof B.name, "%s", name);
    yb_snprintf(B.agent, sizeof B.agent, "%s", agent);
    yb_snprintf(B.soul, sizeof B.soul, "%s", soul);
}

/* self test: one made at once, without the dialog and without its speaking first */
void ui_bot_test_create(const char *name, const char *agent, const char *soul) {
    create(name, agent, soul, false, false);
}

/* ---- an automation's form (the bot page's view of one; the list is the overview's: bothome.c) ---- */
static struct {
    int64_t bot, edit_id;     /* whose; the one edited, 0 a new one */
    char name[96], prompt[4096], cron[64], check[1025], watch[1025], match[201], hook_cmd[1200];
    int time;                 /* the day's minute of a schedule; -1 what is typed is not one */
    unsigned days;            /* a week's: bit 0 Sunday ... 6 */
    struct { cui_date day; int time; bool wrong; } at, until;   /* batch 21: one time instead of a schedule; its end (no day: none) */
    bool changed_only, low, once, more;   /* its check says something new, not only exits 0; a tier under its bot's permission; "Advanced" open */
    bool wanted;              /* asked for: filled in once it is here (a new one: at once) */
    bool edited_here;         /* filled in */
    int preset, grace_h;
    int runs_in;   /* 0 a new thread each time, 1 the main conversation (docs/design/bot/page.md) */
    int auto_seg;  /* J51: 0 its bot's auto mode, 1 on, 2 off */
    char agent[129], model[200], effort[64];   /* P5b: its own ("" the bot's) */
    bool focus, bad_cron;     /* (bad_cron: the core says its schedule is not one) */
} A;

enum { PRESET_ONCE, PRESET_HOURLY, PRESET_DAILY, PRESET_WEEKDAYS, PRESET_WEEKLY, PRESET_CUSTOM, PRESET_WATCH, PRESET_HOOK, PRESETS };

void ui_bot_automation_edit(int64_t bot, int64_t id) {   /* id 0: a new one */
    memset(&A, 0, sizeof A);
    A.bot = bot;
    A.edit_id = id;
    A.wanted = true;
    ui_bot_page_show(bot, BOT_VIEW_AUTO);
}

/* a day and its minute as a time here, 0 not one */
static int64_t local_time_of(cui_date d, int minute) {
    if (d.year < 1970 || minute < 0) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = d.year - 1900; tm.tm_mon = d.month - 1; tm.tm_mday = d.day; tm.tm_hour = minute / 60; tm.tm_min = minute % 60; tm.tm_isdst = -1;
    int64_t t = (int64_t)mktime(&tm);
    return t > 0 ? t : 0;
}

static void day_of(int64_t t, cui_date *d, int *minute) {
    struct tm tm;
    yb_localtime(t, &tm);
    *d = (cui_date){ tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday };
    *minute = tm.tm_hour * 60 + tm.tm_min;
}
static int64_t at_time(void) { return local_time_of(A.at.day, A.at.time); }
static int64_t until_time(void) { return local_time_of(A.until.day, A.until.time); }   /* 0: none */

/* the form's schedule as cron, from its preset; false when something of it is missing or is not a time */
static bool form_cron(char *out, size_t cap) {
    if (A.preset != PRESET_ONCE && (A.until.wrong || (A.until.day.year && !until_time()))) return false;
    if (A.preset == PRESET_ONCE) { out[0] = 0; return at_time() > 0; }
    if (A.preset == PRESET_HOOK) { out[0] = 0; return true; }
    if (A.preset == PRESET_WATCH) { out[0] = 0; return A.watch[0] != 0; }   /* (plan 29 BR3: always running) */
    if (A.preset == PRESET_CUSTOM) { yb_snprintf(out, cap, "%s", A.cron); return A.cron[0] != 0; }
    if (A.preset == PRESET_HOURLY) { yb_snprintf(out, cap, "0 * * * *"); return true; }
    if (A.time < 0) return false;
    int h = A.time / 60, m = A.time % 60;
    if (A.preset == PRESET_DAILY) yb_snprintf(out, cap, "%d %d * * *", m, h);
    else if (A.preset == PRESET_WEEKDAYS) yb_snprintf(out, cap, "%d %d * * 1-5", m, h);
    else {
        if (!(A.days & 0x7f)) return false;
        int k = yb_snprintf(out, cap, "%d %d * * ", m, h);
        for (int d = 0, any = 0; d < 7; d++) if (A.days >> d & 1) k += yb_snprintf(out + k, cap - (size_t)k, "%s%d", any++ ? "," : "", d);
    }
    return true;
}

/* a cron text as the form's preset, when it is one of them */
static void form_from(const char *cron) {
    yc_cron_say w = yc_cron_words(cron);
    A.preset = PRESET_CUSTOM;
    yb_snprintf(A.cron, sizeof A.cron, "%s", cron);
    A.time = 9 * 60;
    A.days = 1u << 1;
    if (!strcmp(cron, "0 * * * *")) { A.preset = PRESET_HOURLY; return; }
    if (w.how != YC_SAY_AT) return;
    A.time = w.h * 60 + w.m;
    A.preset = w.day == YC_SAY_DAILY ? PRESET_DAILY : w.day == YC_SAY_WORKDAYS ? PRESET_WEEKDAYS : PRESET_WEEKLY;
    if (A.preset == PRESET_WEEKLY) A.days = w.days;
}

static const char *text_of(yyjson_val *a, const char *key) { const char *s = yyjson_get_str(yyjson_obj_get(a, key)); return s ? s : ""; }
static int64_t num_of(yyjson_val *a, const char *key) { return yyjson_get_sint(yyjson_obj_get(a, key)); }

static void fill(yyjson_val *a) {   /* a (RK_BOT_HOME's), NULL a new one */
    A.wanted = false;
    A.edited_here = A.focus = true;
    yb_snprintf(A.name, sizeof A.name, "%s", text_of(a, "name"));
    yb_snprintf(A.prompt, sizeof A.prompt, "%s", text_of(a, "prompt"));
    yb_snprintf(A.check, sizeof A.check, "%s", text_of(a, "precheck"));
    A.grace_h = a ? ((int)num_of(a, "grace") + 59) / 60 : 12;
    A.runs_in = (int)num_of(a, "runs_in");
    A.auto_seg = !a || num_of(a, "auto") < 0 ? 0 : num_of(a, "auto") ? 1 : 2;   /* J51: -1 its bot's, 0 off, 1 on */
    yb_snprintf(A.agent, sizeof A.agent, "%s", text_of(a, "agent"));
    yb_snprintf(A.model, sizeof A.model, "%s", text_of(a, "model"));
    yb_snprintf(A.effort, sizeof A.effort, "%s", text_of(a, "effort"));
    form_from(*text_of(a, "schedule") ? text_of(a, "schedule") : "0 9 * * 1-5");
    int64_t at = num_of(a, "at");
    day_of(at ? at : (int64_t)time(NULL) + 3600, &A.at.day, &A.at.time);
    A.until.time = 18 * 60;
    if (num_of(a, "until") > 0) day_of(num_of(a, "until"), &A.until.day, &A.until.time);
    if (at) A.preset = PRESET_ONCE;
    yb_snprintf(A.watch, sizeof A.watch, "%s", text_of(a, "watch"));
    yb_snprintf(A.match, sizeof A.match, "%s", text_of(a, "match"));
    if (A.watch[0]) A.preset = PRESET_WATCH;
    yb_snprintf(A.hook_cmd, sizeof A.hook_cmd, "%s", text_of(a, "hook_cmd"));
    if (A.hook_cmd[0]) A.preset = PRESET_HOOK;
    A.once = yyjson_get_bool(yyjson_obj_get(a, "once"));
    A.changed_only = num_of(a, "check_when") == 1;
    A.low = yyjson_equals_str(yyjson_obj_get(a, "permission"), "low");
    A.more = a && (A.runs_in || A.auto_seg || *A.agent || A.once || A.until.day.year || A.low || A.grace_h != 12);   /* (something of it said) */
}

static void save_form(void) {
    char cron[64];
    if (!form_cron(cron, sizeof cron)) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "bot", A.bot);
    yyjson_mut_obj_add_strcpy(d, o, "name", A.name);
    yyjson_mut_obj_add_strcpy(d, o, "prompt", A.prompt);
    if (A.preset == PRESET_HOOK) yyjson_mut_obj_add_bool(d, o, "hook", true);
    else if (A.preset == PRESET_WATCH) { yyjson_mut_obj_add_strcpy(d, o, "watch", A.watch); yyjson_mut_obj_add_strcpy(d, o, "match", A.match); }
    else if (A.preset == PRESET_ONCE) yyjson_mut_obj_add_int(d, o, "at", at_time());
    else yyjson_mut_obj_add_strcpy(d, o, "schedule", cron);
    yyjson_mut_obj_add_int(d, o, "until", A.preset == PRESET_ONCE ? 0 : until_time());
    yyjson_mut_obj_add_bool(d, o, "once", A.preset != PRESET_ONCE && A.once);
    yyjson_mut_obj_add_int(d, o, "check_when", A.check[0] && A.changed_only);
    yyjson_mut_obj_add_strcpy(d, o, "permission", A.low ? "low" : "");
    yyjson_mut_obj_add_int(d, o, "grace", A.grace_h * 60);
    yyjson_mut_obj_add_strcpy(d, o, "precheck", A.preset == PRESET_WATCH || A.preset == PRESET_HOOK ? "" : A.check);
    yyjson_mut_obj_add_int(d, o, "runs_in", A.runs_in);
    yyjson_mut_obj_add_int(d, o, "auto", A.auto_seg == 0 ? -1 : A.auto_seg == 1 ? 1 : 0);   /* J51 */
    yyjson_mut_obj_add_strcpy(d, o, "agent", A.runs_in == 0 ? A.agent : "");   /* P5b ("": the bot's; the main conversation keeps its own) */
    yyjson_mut_obj_add_strcpy(d, o, "model", A.runs_in == 0 && A.agent[0] ? A.model : "");
    yyjson_mut_obj_add_strcpy(d, o, "effort", A.runs_in == 0 && A.agent[0] ? A.effort : "");
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
    m->ver = (uint64_t)A.edit_id;
    m->s1 = json;
    yc_core_send(m);
    ui_bot_page_show(A.bot, BOT_VIEW_HOME);
}

static const char *short_day(int d) {   /* 0 Sunday */
    const char *names[7] = { TR(bot_sun_short), TR(bot_mon_short), TR(bot_tue_short), TR(bot_wed_short), TR(bot_thu_short), TR(bot_fri_short), TR(bot_sat_short) };
    return names[d % 7];
}

static void when_text(int64_t t, char *out, size_t cap) {   /* "Mon 18:00" this week, else the date */
    if (t <= 0) { yb_snprintf(out, cap, "—"); return; }
    struct tm tm;
    yb_localtime(t, &tm);
    if (t - (int64_t)time(NULL) < 6 * 86400 && t > (int64_t)time(NULL) - 6 * 86400) yb_snprintf(out, cap, "%s %02d:%02d", short_day(tm.tm_wday), tm.tm_hour, tm.tm_min);
    else strftime(out, cap, "%Y-%m-%d %H:%M", &tm);
}

void ui_bot_when_text(int64_t t, char *out, size_t cap) { when_text(t, out, cap); }

void ui_bot_when_words(const char *cron, int64_t at, char *out, size_t cap) {
    if (at > 0) {
        char w[40];
        when_text(at, w, sizeof w);
        TRF(out, cap, bot_when_once, TS("when", w));
        return;
    }
    yc_cron_say w = yc_cron_words(cron);
    if (w.how == YC_SAY_RAW) { yb_snprintf(out, cap, "%s", cron); return; }
    const char *names[7] = { TR(bot_sun), TR(bot_mon), TR(bot_tue), TR(bot_wed), TR(bot_thu), TR(bot_fri), TR(bot_sat) };
    char several[200] = "";
    if (w.day == YC_SAY_DAYS) for (int i = 1; i <= 7; i++) {   /* "Mon, Wed, Fri": Monday first */
        if (!(w.days >> (i % 7) & 1)) continue;
        char before[200];
        memcpy(before, several, sizeof before);
        if (before[0]) TRF(several, sizeof several, bot_days_more, TS("days", before), TS("day", short_day(i)));
        else yb_snprintf(several, sizeof several, "%s", short_day(i));
    }
    const char *day = w.day == YC_SAY_DAILY ? TR(bot_day_every) : w.day == YC_SAY_WORKDAYS ? TR(bot_day_work) : w.day == YC_SAY_DAYS ? several : names[w.day];
    if (w.how == YC_SAY_AT) { yb_snprintf(out, cap, "%s %02d:%02d", day, w.h, w.m); return; }
    char each[48], hours[24];
    if (w.every == 1 || w.every == 60) yb_snprintf(each, sizeof each, "%s", w.every == 1 ? TR(bot_when_minute) : TR(bot_every_hour));
    else TRF(each, sizeof each, bot_when_minutes, TN("n", w.every));
    if (w.h < 0) { yb_snprintf(out, cap, "%s%s%s", w.day == YC_SAY_DAILY ? "" : day, w.day == YC_SAY_DAILY ? "" : " \xc2\xb7 ", each); return; }
    yb_snprintf(hours, sizeof hours, "%d\xe2\x80\x93%d", w.h, w.h2);
    TRF(out, cap, bot_when_window, TS("days", day), TS("hours", hours), TS("each", each));
}

static const char *status_text(int s) {
    switch (s) {
    case YC_BOTRUN_RUNNING: return TR(bot_run_running);
    case YC_BOTRUN_DONE: return TR(bot_run_done);
    case YC_BOTRUN_FAILED: return TR(bot_run_failed);
    case YC_BOTRUN_MISSED: return TR(bot_run_missed);
    case YC_BOTRUN_SKIPPED: return TR(bot_run_skipped);
    case YC_BOTRUN_UNKNOWN: return TR(bot_run_unknown);
    case YC_BOTRUN_LIMITED: return TR(bot_run_limited);
    case YC_BOTRUN_INTERRUPTED: return TR(bot_run_interrupted);
    case YC_BOTRUN_CAPPED: return TR(bot_run_capped);
    case YC_BOTRUN_UNCHANGED: return TR(bot_run_unchanged);
    default: return "";
    }
}
const char *ui_bot_run_status_text(int s) { return status_text(s); }
/* J51: its auto mode is on (the core writes its settings compact: "auto":true as such) */
bool ui_bot_auto(const ui_bot *b) { return b && b->limits && strstr(b->limits, "\"auto\":true"); }
int ui_bot_run_tone(int s) {
    return s == YC_BOTRUN_DONE ? KIT_TONE_ADDED : s == YC_BOTRUN_FAILED || s == YC_BOTRUN_UNKNOWN ? KIT_TONE_ERROR
         : s == YC_BOTRUN_MISSED || s == YC_BOTRUN_LIMITED || s == YC_BOTRUN_INTERRUPTED || s == YC_BOTRUN_CAPPED ? KIT_TONE_WARNING : KIT_TONE_MUTED;
}

static char test_next[400];   /* self test: the line as shown, "" none */
/* under the schedule: what a cron text says, and when it runs next, by the core's clock */
static void next_runs(cui_ctx *ui) {
    char cron[64], line[400], when[3][40];
    test_next[0] = 0;
    if (A.preset == PRESET_ONCE || A.preset == PRESET_WATCH || A.preset == PRESET_HOOK) return;
    if (!form_cron(cron, sizeof cron)) { if (A.preset == PRESET_WEEKLY && !A.days) kit_text(ui, TR(bot_days_none), .small = true, .tone = KIT_TONE_WARNING, .fill = true); return; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_CRONNEXT, 0, 0, cron }, YC_PRIO_VISIBLE);
    A.bad_cron = r->state == RS_READY && r->blob && r->blob[0] == '-';
    if (A.bad_cron) kit_text(ui, TR(bot_cron_bad), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    if (A.bad_cron || r->state == RS_ERROR) return;   /* (an older core knows no such answer: nothing said) */
    if (r->state != RS_READY) { kit_text(ui, " ", .small = true); return; }   /* (a line's room: it is here in a moment) */
    int n = 0;
    int64_t until = until_time();
    for (const char *p = r->blob ? r->blob : ""; *p && n < 3;) {
        char *end;
        int64_t t = strtoll(p, &end, 10);
        if (end == p || (until && t > until)) break;
        when_text(t, when[n++], sizeof when[0]);
        p = end;
    }
    if (!n) yb_snprintf(line, sizeof line, "%s", TR(bot_next_never));
    else if (n == 1) TRF(line, sizeof line, bot_next_one, TS("a", when[0]));
    else if (n == 2) TRF(line, sizeof line, bot_next_two, TS("a", when[0]), TS("b", when[1]));
    else TRF(line, sizeof line, bot_next_three, TS("a", when[0]), TS("b", when[1]), TS("c", when[2]));
    if (A.preset == PRESET_CUSTOM && yc_cron_words(cron).how != YC_SAY_RAW) {
        char says[200];
        ui_bot_when_words(cron, 0, says, sizeof says);
        kit_text(ui, says, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    }
    yb_snprintf(test_next, sizeof test_next, "%s", line);
    kit_text(ui, line, .small = true, .tone = n ? KIT_TONE_DIM : KIT_TONE_WARNING, .fill = true);
}

static void form(cui_ctx *ui) {   /* what, when, its check; the rest under "Advanced", open when some of it is said */
    const char *presets[PRESETS] = { TR(bot_one_time), TR(bot_every_hour), TR(bot_every_day), TR(bot_weekdays), TR(bot_every_week), TR(bot_custom), TR(bot_when_watch), TR(bot_when_hook) };
    kit_text(ui, TR(bot_auto_name), .small = true, .tone = KIT_TONE_MUTED);
    kit_input(ui, "auto-name", A.name, sizeof A.name, .framed = true, .autofocus = A.focus, .placeholder = TR(bot_auto_name_hint));
    A.focus = false;
    kit_text(ui, TR(bot_auto_prompt), .small = true, .tone = KIT_TONE_MUTED);
    kit_textarea(ui, "auto-prompt", A.prompt, sizeof A.prompt, .framed = true, .height = 96, .placeholder = TR(bot_auto_prompt_hint));
    kit_text(ui, TR(bot_auto_when), .small = true, .tone = KIT_TONE_MUTED);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
        cui_box(ui, .width = A.preset == PRESET_WATCH || A.preset == PRESET_HOOK ? CUI_FILL : CUI_PX(150)) {   /* (its words are longer, and nothing stands beside it) */
            kit_select_field(ui, "auto-preset", presets[A.preset]) {
                for (int i = 0; i < PRESETS; i++) { cui_push_id_int(ui, i); if (kit_menu_item(ui, presets[i], .checked = i == A.preset)) { if (i == PRESET_HOOK && A.preset != i) A.low = A.more = true; A.preset = i; } cui_pop_id(ui); }
            }
        }
        if (A.preset == PRESET_WEEKLY) kit_weekdays(ui, "auto-days", &A.days);
        if (A.preset == PRESET_DAILY || A.preset == PRESET_WEEKDAYS || A.preset == PRESET_WEEKLY)
            cui_box(ui, .width = CUI_PX(KIT_TIME_FIELD_W)) { kit_time_field(ui, "auto-time", &A.time); }
        if (A.preset == PRESET_ONCE) {
            cui_box(ui, .width = CUI_PX(170)) { kit_date_field(ui, "auto-at", &A.at.day, .wrong = &A.at.wrong); }
            cui_box(ui, .width = CUI_PX(KIT_TIME_FIELD_W)) { kit_time_field(ui, "auto-at-time", &A.at.time); }
        }
        if (A.preset == PRESET_CUSTOM)
            cui_box(ui, .width = CUI_FILL) { kit_input(ui, "auto-cron", A.cron, sizeof A.cron, .framed = true, .placeholder = "0 9 * * 1-5"); }
    }
    if (A.preset == PRESET_CUSTOM) kit_text(ui, TR(bot_cron_help), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    next_runs(ui);
    if (A.preset == PRESET_WATCH) {
        kit_input(ui, "auto-watch", A.watch, sizeof A.watch, .framed = true, .placeholder = "tail -n 0 -F app.log");
        kit_text(ui, TR(bot_watch_help), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        kit_text(ui, TR(bot_watch_match), .small = true, .tone = KIT_TONE_MUTED);
        kit_input(ui, "auto-match", A.match, sizeof A.match, .framed = true, .placeholder = "ERROR");
    } else if (A.preset == PRESET_HOOK) {   /* its command, once it is made (its address is in a file only the command reads) */
        if (A.hook_cmd[0]) {
            cui_selectable(ui, "hook") { kit_text(ui, A.hook_cmd, .small = true, .mono = true, .fill = true); }
            cui_row(ui, .width = CUI_FILL, .gap = 12) {
                if (kit_link(ui, "hook-copy", TR(bot_hook_copy))) cui_set_clipboard_text(ui, A.hook_cmd);
                if (kit_link(ui, "hook-new", TR(bot_hook_renew))) {
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->ver = (uint64_t)A.edit_id;
                    m->s1 = yb_strdup("{\"hook\":\"new\"}");
                    yc_core_send(m);
                }
            }
        }
        kit_text(ui, A.hook_cmd[0] ? TR(bot_hook_help) : TR(bot_hook_first), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    } else {
        kit_text(ui, TR(bot_auto_check), .small = true, .tone = KIT_TONE_MUTED);
        kit_input(ui, "auto-check", A.check, sizeof A.check, .framed = true, .placeholder = TR(bot_auto_check_hint));
    }
    if (A.preset != PRESET_WATCH && A.preset != PRESET_HOOK && A.check[0]) kit_checkbox(ui, "auto-check-when", TR(bot_check_changed), &A.changed_only);   /* BT6 */
    if (!rf_more(ui, "auto-more", &A.more)) return;
    const char *where[2] = { TR(bot_runs_new), TR(bot_runs_home) };   /* where it runs (the bot page's main conversation) */
    kit_text(ui, TR(bot_runs_in), .small = true, .tone = KIT_TONE_MUTED);
    kit_segmented(ui, "auto-runs-in", where, 2, &A.runs_in);
    if (A.runs_in == 0) {   /* P5b: a new thread each time may run on another agent (the main conversation: its own) */
        const ui_bot *b = model_bot(A.bot);
        const ui_agent *ba = b && b->agent ? model_agent(b->agent) : NULL, *own = A.agent[0] ? model_agent(A.agent) : NULL;
        char follow[160];
        TRF(follow, sizeof follow, composer_bot_agent_follow, TS("agent", ba ? ba->name : "?"));
        kit_text(ui, TR(bot_auto_agent), .small = true, .tone = KIT_TONE_MUTED);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
            cui_box(ui, .width = CUI_FILL) {
                kit_select_field(ui, "auto-agent", own ? own->name : A.agent[0] ? A.agent : follow) {
                    if (kit_menu_item(ui, follow, .brand = b ? b->agent : NULL, .checked = !A.agent[0])) A.agent[0] = A.model[0] = A.effort[0] = 0;
                    for (int i = 0; i < M.nagents; i++) {
                        if (!M.agents[i].available || (b && b->agent && !strcmp(M.agents[i].id, b->agent))) continue;
                        cui_push_id_int(ui, i);
                        if (kit_menu_item(ui, M.agents[i].name, .brand = M.agents[i].id, .checked = !strcmp(A.agent, M.agents[i].id)) && strcmp(A.agent, M.agents[i].id)) {
                            yb_snprintf(A.agent, sizeof A.agent, "%s", M.agents[i].id);
                            A.model[0] = A.effort[0] = 0;   /* (another agent's models) */
                        }
                        cui_pop_id(ui);
                    }
                }
            }
            if (A.agent[0]) cui_box(ui, .width = CUI_FILL) { ui_agent_start_pick(ui, A.agent, A.model, sizeof A.model, A.effort, sizeof A.effort); }
        }
    }
    if (A.preset != PRESET_ONCE) {   /* BT5: waiting for something */
        kit_checkbox(ui, "auto-once", A.preset == PRESET_WATCH ? TR(bot_watch_once) : TR(bot_auto_once), &A.once);
        kit_text(ui, TR(bot_auto_until), .small = true, .tone = KIT_TONE_MUTED);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
            cui_box(ui, .width = CUI_PX(170)) { kit_date_field(ui, "auto-until", &A.until.day, .wrong = &A.until.wrong); }
            if (A.until.day.year) cui_box(ui, .width = CUI_PX(KIT_TIME_FIELD_W)) { kit_time_field(ui, "auto-until-time", &A.until.time); }
        }
    }
    if (A.preset != PRESET_WATCH && A.preset != PRESET_HOOK) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, TR(bot_auto_grace), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        kit_stepper(ui, "auto-grace", &A.grace_h, 0, 168, 1);
    }
    const ui_bot *of = model_bot(A.bot);
    if (of && of->limits && strstr(of->limits, "\"mode\":\"")) {   /* (full access: nothing is asked) */
        const char *modes[3] = { TR(bot_auto_mode_bot), TR(bot_auto_mode_on), TR(bot_auto_mode_off) };   /* J51: its auto mode */
        kit_text(ui, TR(bot_auto_mode), .small = true, .tone = KIT_TONE_MUTED);
        kit_segmented(ui, "auto-mode", modes, 3, &A.auto_seg);
    }
    kit_checkbox(ui, "auto-perm", TR(bot_perm_low), &A.low);   /* BT3 */
    rf_more_end(ui);
}

static void command(int cmd) {
    yc_msg *m = yc_msg_new(cmd);
    m->ver = (uint64_t)A.edit_id;
    yc_core_send(m);
}

/* the bot page's view of one automation: its form in the view's scroll, its buttons under it, always in view */
void ui_bot_automation_view(cui_ctx *ui, const ui_bot *b) {
    if (A.bot != b->id) { ui_bot_page_show(b->id, BOT_VIEW_HOME); return; }   /* (another bot's page come to: its overview) */
    yyjson_val *root = ui_bot_home(b->id), *autos = yyjson_obj_get(root, "automations"), *a = NULL, *x;
    size_t i, n;
    if (A.edit_id && yyjson_is_arr(autos)) yyjson_arr_foreach(autos, i, n, x) if (num_of(x, "id") == A.edit_id) a = x;
    if (A.wanted && (!A.edit_id || a)) fill(a);
    if (root && A.edit_id && !a) { ui_bot_page_show(b->id, BOT_VIEW_HOME); return; }   /* (deleted) */
    if (!A.edited_here) {
        cui_box(ui, .width = CUI_FILL, .pad = 14) { ui_bot_home_wait(ui, b->id, "auto-wait", 6, 40); }
        return;
    }
    cui_scroll(ui, .id = "auto-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        ui_bot_page_test_scrolled(ui, "auto-scroll");
        cui_column(ui, .width = CUI_FILL, .pad = 14, .gap = 10) {
            form(ui);
            if (A.edit_id) cui_row(ui, .width = CUI_FILL, .gap = 12) {
                if (kit_link(ui, "auto-run", TR(bot_run_now))) command(CMD_AUTOMATION_RUN);
                if (kit_link(ui, "auto-delete", TR(bot_auto_delete))) cui_popover_open(ui, "auto-ask");
                if (kit_confirm(ui, "auto-ask", .title = TRS(bot_auto_delete_title, TS("name", text_of(a, "name"))), .description = TR(bot_auto_delete_desc), .action = TR(role_delete))) {
                    command(CMD_AUTOMATION_DELETE);
                    ui_bot_page_show(b->id, BOT_VIEW_HOME);
                }
            }
        }
    }
    kit_separator(ui);
    cui_row(ui, .width = CUI_FILL, .pad_x = 14, .pad_y = 8, .gap = 8, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END) {
        char cron[64];
        bool ok = A.name[0] && A.prompt[0] && form_cron(cron, sizeof cron) && !(A.preset == PRESET_CUSTOM && A.bad_cron);
        if (kit_button(ui, "auto-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) ui_bot_page_show(b->id, BOT_VIEW_HOME);
        if (kit_button(ui, "auto-save", TR(bot_auto_save), KIT_BUTTON_PRIMARY, ok)) save_form();
    }
}

/* self test: the form filled: a name, its schedule as a person sets it (preset -1: as it is) */
void ui_bot_test_auto_fill(const char *name, int preset, unsigned days, int minute, const char *cron) {
    yb_snprintf(A.name, sizeof A.name, "%s", name);
    yb_snprintf(A.prompt, sizeof A.prompt, "quick look");
    if (preset < 0) return;
    A.preset = preset; A.days = days; A.time = minute;
    if (cron) yb_snprintf(A.cron, sizeof A.cron, "%s", cron);
}
bool ui_bot_test_auto_form(int *preset, unsigned *days, int *minute, const char **next, bool *bad) {   /* as it stands; false: not filled in yet */
    *preset = A.preset; *days = A.days; *minute = A.time; *next = test_next; *bad = A.bad_cron;
    return A.edited_here;
}
