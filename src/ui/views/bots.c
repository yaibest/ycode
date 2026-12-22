/* Bots in the window (docs/design/bot/bot.md, step 1): the dialog that makes one (a person only: its name, its agent,
 * who it is), and, once the core has made its folder, its project picked and a draft opened there: asking it. The bot
 * projects are listed apart in the thread list (threadlist.c). The records are the core's (EV_BOT); this is a copy. */
#include "ui/ui_internal.h"
#include "proto/link.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define AGENT_CHOICES 32   /* the dialog's agents: past them not offered */

static struct {
    bool open, focus;
    char name[128], soul[4096];
    int agent;
    char waiting[128];   /* made from here: its project picked when it is there */
} B;

void ui_new_bot(void) {
    memset(&B, 0, sizeof B);
    B.open = B.focus = true;
}

const ui_bot *model_bot(int64_t id) {
    for (int i = 0; i < M.nbots; i++) if (M.bots[i].id == id) return &M.bots[i];
    return NULL;
}

const ui_bot *ui_bot_of_role(const char *role) {
    for (int i = 0; role && *role && i < M.nbots; i++) if (M.bots[i].role && !strcmp(M.bots[i].role, role)) return &M.bots[i];
    return NULL;
}

/* 12-10: bots off (the default) or a plain role: no Bots section, no bot page, no home made, no automation run. Its
 * home, if it has one, stays as it is */
bool ui_bots_on(void) { return ui_pref(PREF_BOTS) != 0; }
bool ui_role_is_bot(const ui_role *r) { return ui_bots_on() && (!r || r->bot); }
bool ui_bot_shown(const ui_bot *b) { return b && ui_role_is_bot(b->role ? ui_role_find(b->role) : NULL); }

/* model.c: a bot as the core says; one made from here and now there opens its draft */
void ui_bot_arrived(const ui_bot *b) {
    ui_bot_page_arrived(b);   /* (its home asked for from the sidebar: its page) */
    if (!B.waiting[0] || strcmp(B.waiting, b->name) || b->project <= 0 || !model_project(b->project)) return;
    B.waiting[0] = 0;
    ui_bot_page_open(b->id);   /* made from here: its page, on its draft */
}

void ui_bot_dialog(cui_ctx *ui) {
    if (!B.open) return;
    const char *labels[AGENT_CHOICES];
    const char *ids[AGENT_CHOICES];
    int n = 0;
    for (int i = 0; i < M.nagents && n < AGENT_CHOICES; i++) {
        const ui_agent *a = &M.agents[i];
        if (a->disabled || !a->available) continue;
        labels[n] = a->name ? a->name : a->id;
        ids[n++] = a->id;
    }
    if (B.agent >= n) B.agent = 0;
    kit_dialog(ui, TR(bot_new_title), &B.open, .width = 520, .description = TR(bot_new_desc)) {
        kit_text(ui, TR(bot_name), .small = true, .tone = KIT_TONE_MUTED);
        int f = kit_input(ui, "bot-name", B.name, sizeof B.name, .framed = true, .autofocus = B.focus, .placeholder = TR(bot_name_hint));
        B.focus = false;
        kit_text(ui, TR(bot_agent), .small = true, .tone = KIT_TONE_MUTED);
        if (n) kit_select_field(ui, "bot-agent", labels[B.agent]) {
            for (int i = 0; i < n; i++) {
                cui_push_id_int(ui, i);
                if (kit_menu_item(ui, labels[i], .checked = i == B.agent)) B.agent = i;
                cui_pop_id(ui);
            }
        }
        else kit_text(ui, TR(bot_no_agents), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        kit_text(ui, TR(bot_soul), .small = true, .tone = KIT_TONE_MUTED);
        kit_textarea(ui, "bot-soul", B.soul, sizeof B.soul, .framed = true, .height = 120, .placeholder = TR(bot_soul_hint));
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) B.open = false;
            bool can = B.name[0] && n;
            if ((kit_button(ui, "Create", TR(bot_create), KIT_BUTTON_PRIMARY, can) || (f & CUI_SUBMITTED)) && can) {
                yc_msg *m = yc_msg_new(CMD_BOT_CREATE);
                m->s1 = yb_strdup(B.name);
                m->s2 = yb_strdup(ids[B.agent]);
                m->s3 = yb_strdup(B.soul);
                yc_core_send(m);
                yb_snprintf(B.waiting, sizeof B.waiting, "%s", B.name);
                B.open = false;
            }
        }
    }
}

void ui_bot_test_close(void) { B.open = false; }

/* self test: one made as if from the dialog */
void ui_bot_test_create(const char *name, const char *agent, const char *soul) {
    yc_msg *m = yc_msg_new(CMD_BOT_CREATE);
    m->s1 = yb_strdup(name);
    m->s2 = yb_strdup(agent);
    m->s3 = yb_strdup(soul);
    yc_core_send(m);
    yb_snprintf(B.waiting, sizeof B.waiting, "%s", name);
}

/* ---- a bot's automations (step 2): its schedules, what each does, its runs; paused or not ----
 * RK_BOT's JSON, decoded again only when its version changes. The automations and runs are bounded by the core
 * (its 256 automations in all, its newest 50 runs); the dialog's content is in its scroll area. */
#define AUTOS_SHOWN 64
#define RUNS_SHOWN 50

typedef struct { int64_t id, next, last_at, at, until; bool once, low; int check_when; char name[96], schedule[64], precheck[256], agent[129], model[200], effort[64]; char *prompt; int grace, last_status, runs_in, auto_mode; bool enabled; } auto_row;
typedef struct { int64_t id, automation, thread, due, started, ended; int status; char name[96], note[160]; } run_row;

static struct {
    bool open;
    int64_t bot;
    uint64_t ver;
    auto_row a[AUTOS_SHOWN];
    int na;
    run_row r[RUNS_SHOWN];
    int nr;
    /* the form: editing (id 0 a new one) */
    bool editing;
    int64_t edit_id;
    char name[96], prompt[4096], cron[64], time[8], check[256];
    char at[24], until[24];   /* batch 21: one time instead of a schedule, its end ("2026-12-24 18:00") */
    int check_when, perm;     /* 0 success, 1 changed; 0 as its bot, 1 a tier lower */
    bool once;
    int64_t want_edit;        /* opened on this one: edited once it is here */
    int preset, weekday, grace_h;
    int runs_in;   /* 0 a new thread each time, 1 the main conversation (docs/design/bot/page.md) */
    int auto_seg;  /* J51: 0 its bot's auto mode, 1 on, 2 off */
    char agent[129], model[200], effort[64];   /* P5b: its own ("" the bot's) */
    bool focus;
} A;

enum { PRESET_ONCE, PRESET_HOURLY, PRESET_DAILY, PRESET_WEEKDAYS, PRESET_WEEKLY, PRESET_CUSTOM, PRESETS };

void ui_bot_automations(int64_t bot) {
    for (int i = 0; i < A.na; i++) free(A.a[i].prompt);
    memset(&A, 0, sizeof A);
    A.open = true;
    A.bot = bot;
}

static void edit(const auto_row *a);

void ui_bot_automation_edit(int64_t bot, int64_t id) {
    ui_bot_automations(bot);
    A.want_edit = id;
}

static void decode(const ui_res *r) {
    if (!r->blob || r->ver == A.ver) return;
    A.ver = r->ver;
    for (int i = 0; i < A.na; i++) free(A.a[i].prompt);
    A.na = A.nr = 0;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(d), *x;
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(root, "automations"), i, n, x) {
        if (A.na >= AUTOS_SHOWN) break;
        auto_row *a = &A.a[A.na++];
        memset(a, 0, sizeof *a);
        a->id = yyjson_get_sint(yyjson_obj_get(x, "id"));
        yb_snprintf(a->name, sizeof a->name, "%s", yyjson_get_str(yyjson_obj_get(x, "name")) ? yyjson_get_str(yyjson_obj_get(x, "name")) : "");
        yb_snprintf(a->schedule, sizeof a->schedule, "%s", yyjson_get_str(yyjson_obj_get(x, "schedule")) ? yyjson_get_str(yyjson_obj_get(x, "schedule")) : "");
        yb_snprintf(a->precheck, sizeof a->precheck, "%s", yyjson_get_str(yyjson_obj_get(x, "precheck")) ? yyjson_get_str(yyjson_obj_get(x, "precheck")) : "");
        a->prompt = yb_strdup(yyjson_get_str(yyjson_obj_get(x, "prompt")));
        const char *own[3] = { yyjson_get_str(yyjson_obj_get(x, "agent")), yyjson_get_str(yyjson_obj_get(x, "model")), yyjson_get_str(yyjson_obj_get(x, "effort")) };
        yb_snprintf(a->agent, sizeof a->agent, "%s", own[0] ? own[0] : "");
        yb_snprintf(a->model, sizeof a->model, "%s", own[1] ? own[1] : "");
        yb_snprintf(a->effort, sizeof a->effort, "%s", own[2] ? own[2] : "");
        a->grace = (int)yyjson_get_sint(yyjson_obj_get(x, "grace"));
        a->runs_in = (int)yyjson_get_sint(yyjson_obj_get(x, "runs_in"));
        yyjson_val *am = yyjson_obj_get(x, "auto");   /* J51: -1 its bot's, 0 off, 1 on */
        a->auto_mode = yyjson_is_int(am) ? (int)yyjson_get_sint(am) : -1;
        a->enabled = yyjson_get_bool(yyjson_obj_get(x, "enabled"));
        a->next = yyjson_get_sint(yyjson_obj_get(x, "next"));
        a->at = yyjson_get_sint(yyjson_obj_get(x, "at"));
        a->until = yyjson_get_sint(yyjson_obj_get(x, "until"));
        a->once = yyjson_get_bool(yyjson_obj_get(x, "once"));
        a->check_when = (int)yyjson_get_sint(yyjson_obj_get(x, "check_when"));
        a->low = yyjson_equals_str(yyjson_obj_get(x, "permission"), "low");
        a->last_status = (int)yyjson_get_sint(yyjson_obj_get(x, "last_status"));
        a->last_at = yyjson_get_sint(yyjson_obj_get(x, "last_at"));
    }
    yyjson_arr_foreach(yyjson_obj_get(root, "runs"), i, n, x) {
        if (A.nr >= RUNS_SHOWN) break;
        run_row *r2 = &A.r[A.nr++];
        memset(r2, 0, sizeof *r2);
        r2->id = yyjson_get_sint(yyjson_obj_get(x, "id"));
        r2->automation = yyjson_get_sint(yyjson_obj_get(x, "automation"));
        r2->thread = yyjson_get_sint(yyjson_obj_get(x, "thread"));
        r2->due = yyjson_get_sint(yyjson_obj_get(x, "due"));
        r2->started = yyjson_get_sint(yyjson_obj_get(x, "started"));
        r2->ended = yyjson_get_sint(yyjson_obj_get(x, "ended"));
        r2->status = (int)yyjson_get_sint(yyjson_obj_get(x, "status"));
        yb_snprintf(r2->name, sizeof r2->name, "%s", yyjson_get_str(yyjson_obj_get(x, "name")) ? yyjson_get_str(yyjson_obj_get(x, "name")) : "");
        yb_snprintf(r2->note, sizeof r2->note, "%s", yyjson_get_str(yyjson_obj_get(x, "note")) ? yyjson_get_str(yyjson_obj_get(x, "note")) : "");
    }
    yyjson_doc_free(d);
    for (int i = 0; A.want_edit && i < A.na; i++) if (A.a[i].id == A.want_edit) edit(&A.a[i]);
    A.want_edit = 0;
}

/* "2026-12-24 18:00" as a time here, 0 not one */
static int64_t local_time_of(const char *s) {
    int y, mo, d, h, m;
    char past;
    if (sscanf(s, "%d-%d-%d %d:%d %c", &y, &mo, &d, &h, &m, &past) != 5 || y < 2000 || y > 9998 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || m < 0 || m > 59) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = m; tm.tm_isdst = -1;
    int64_t t = (int64_t)mktime(&tm);
    return t > 0 && tm.tm_mday == d ? t : 0;
}

static void time_field(int64_t t, char *out, size_t cap) {
    out[0] = 0;
    if (t <= 0) return;
    struct tm tm;
    yb_localtime(t, &tm);
    strftime(out, cap, "%Y-%m-%d %H:%M", &tm);
}

/* the form's schedule as cron, from its preset; false when the time is not HH:MM */
static bool form_cron(char *out, size_t cap) {
    if (A.until[0] && !local_time_of(A.until)) return false;
    if (A.preset == PRESET_ONCE) { out[0] = 0; return local_time_of(A.at) > 0; }
    if (A.preset == PRESET_CUSTOM) { yb_snprintf(out, cap, "%s", A.cron); return A.cron[0] != 0; }
    if (A.preset == PRESET_HOURLY) { yb_snprintf(out, cap, "0 * * * *"); return true; }
    int h = -1, m = -1;
    if (sscanf(A.time, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return false;
    if (A.preset == PRESET_DAILY) yb_snprintf(out, cap, "%d %d * * *", m, h);
    else if (A.preset == PRESET_WEEKDAYS) yb_snprintf(out, cap, "%d %d * * 1-5", m, h);
    else yb_snprintf(out, cap, "%d %d * * %d", m, h, A.weekday);
    return true;
}

/* a cron text as the form's preset, when it is one of them */
static void form_from(const char *cron) {
    int m, h, d;
    char rest[32];
    A.preset = PRESET_CUSTOM;
    yb_snprintf(A.cron, sizeof A.cron, "%s", cron);
    yb_snprintf(A.time, sizeof A.time, "09:00");
    if (!strcmp(cron, "0 * * * *")) { A.preset = PRESET_HOURLY; return; }
    if (sscanf(cron, "%d %d * * %31s", &m, &h, rest) == 3 && m >= 0 && m < 60 && h >= 0 && h < 24) {
        yb_snprintf(A.time, sizeof A.time, "%02d:%02d", h, m);
        if (!strcmp(rest, "*")) A.preset = PRESET_DAILY;
        else if (!strcmp(rest, "1-5")) A.preset = PRESET_WEEKDAYS;
        else if (sscanf(rest, "%d", &d) == 1 && d >= 0 && d <= 6 && strlen(rest) == 1) { A.preset = PRESET_WEEKLY; A.weekday = d; }
    }
}

static void edit(const auto_row *a) {
    A.editing = A.focus = true;
    A.edit_id = a ? a->id : 0;
    yb_snprintf(A.name, sizeof A.name, "%s", a ? a->name : "");
    yb_snprintf(A.prompt, sizeof A.prompt, "%s", a && a->prompt ? a->prompt : "");
    yb_snprintf(A.check, sizeof A.check, "%s", a ? a->precheck : "");
    A.grace_h = a ? (a->grace + 59) / 60 : 12;
    A.runs_in = a ? a->runs_in : 0;
    A.auto_seg = !a || a->auto_mode < 0 ? 0 : a->auto_mode ? 1 : 2;
    yb_snprintf(A.agent, sizeof A.agent, "%s", a ? a->agent : "");
    yb_snprintf(A.model, sizeof A.model, "%s", a ? a->model : "");
    yb_snprintf(A.effort, sizeof A.effort, "%s", a ? a->effort : "");
    A.weekday = 1;
    form_from(a && a->schedule[0] ? a->schedule : "0 9 * * 1-5");
    time_field(a && a->at ? a->at : (int64_t)time(NULL) + 3600, A.at, sizeof A.at);
    time_field(a ? a->until : 0, A.until, sizeof A.until);
    if (a && a->at) A.preset = PRESET_ONCE;
    A.once = a && a->once;
    A.check_when = a ? a->check_when : 0;
    A.perm = a && a->low;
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
    if (A.preset == PRESET_ONCE) yyjson_mut_obj_add_int(d, o, "at", local_time_of(A.at));
    else yyjson_mut_obj_add_strcpy(d, o, "schedule", cron);
    yyjson_mut_obj_add_int(d, o, "until", A.preset == PRESET_ONCE || !A.until[0] ? 0 : local_time_of(A.until));
    yyjson_mut_obj_add_bool(d, o, "once", A.preset != PRESET_ONCE && A.once);
    yyjson_mut_obj_add_int(d, o, "check_when", A.check[0] ? A.check_when : 0);
    yyjson_mut_obj_add_strcpy(d, o, "permission", A.perm ? "low" : "");
    yyjson_mut_obj_add_int(d, o, "grace", A.grace_h * 60);
    yyjson_mut_obj_add_strcpy(d, o, "precheck", A.check);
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
    A.editing = false;
}

static void when_text(int64_t t, char *out, size_t cap) {   /* "Mon 18:00" this week, else the date */
    if (t <= 0) { yb_snprintf(out, cap, "—"); return; }
    struct tm tm;
    yb_localtime(t, &tm);
    strftime(out, cap, t - (int64_t)time(NULL) < 6 * 86400 && t > (int64_t)time(NULL) - 6 * 86400 ? "%a %H:%M" : "%Y-%m-%d %H:%M", &tm);
}

void ui_bot_when_text(int64_t t, char *out, size_t cap) { when_text(t, out, cap); }

void ui_bot_when_words(const char *cron, int64_t at, char *out, size_t cap) {
    if (at > 0) {
        char w[40];
        when_text(at, w, sizeof w);
        TRF(out, cap, bot_when_once, TS("when", w));
        return;
    }
    int m, h, n;
    char rest[32], more;
    if (!strcmp(cron, "* * * * *") || !strcmp(cron, "*/1 * * * *")) { yb_snprintf(out, cap, "%s", TR(bot_when_minute)); return; }
    if (sscanf(cron, "*/%d * * * *%c", &n, &more) == 1 && n > 1 && n < 60) { TRF(out, cap, bot_when_minutes, TN("n", n)); return; }
    if (!strcmp(cron, "0 * * * *")) { yb_snprintf(out, cap, "%s", TR(bot_every_hour)); return; }
    if (sscanf(cron, "%d %d * * %31s", &m, &h, rest) == 3 && m >= 0 && m < 60 && h >= 0 && h < 24) {
        const char *days[7] = { TR(bot_sun), TR(bot_mon), TR(bot_tue), TR(bot_wed), TR(bot_thu), TR(bot_fri), TR(bot_sat) };
        const char *day = !strcmp(rest, "*") ? TR(bot_every_day) : !strcmp(rest, "1-5") ? TR(bot_weekdays) : rest[0] >= '0' && rest[0] <= '6' && !rest[1] ? days[rest[0] - '0'] : NULL;
        if (day) { yb_snprintf(out, cap, "%s %02d:%02d", day, h, m); return; }
    }
    yb_snprintf(out, cap, "%s", cron);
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
static int status_tone(int s) {
    return s == YC_BOTRUN_DONE ? KIT_TONE_ADDED : s == YC_BOTRUN_FAILED || s == YC_BOTRUN_UNKNOWN ? KIT_TONE_ERROR
         : s == YC_BOTRUN_MISSED || s == YC_BOTRUN_LIMITED || s == YC_BOTRUN_INTERRUPTED || s == YC_BOTRUN_CAPPED ? KIT_TONE_WARNING : KIT_TONE_MUTED;
}

static void form(cui_ctx *ui) {
    const char *presets[PRESETS] = { TR(bot_one_time), TR(bot_every_hour), TR(bot_every_day), TR(bot_weekdays), TR(bot_every_week), TR(bot_custom) };
    const char *days[7] = { TR(bot_sun), TR(bot_mon), TR(bot_tue), TR(bot_wed), TR(bot_thu), TR(bot_fri), TR(bot_sat) };
    kit_text(ui, TR(bot_auto_name), .small = true, .tone = KIT_TONE_MUTED);
    kit_input(ui, "auto-name", A.name, sizeof A.name, .framed = true, .autofocus = A.focus, .placeholder = TR(bot_auto_name_hint));
    A.focus = false;
    kit_text(ui, TR(bot_auto_prompt), .small = true, .tone = KIT_TONE_MUTED);
    kit_textarea(ui, "auto-prompt", A.prompt, sizeof A.prompt, .framed = true, .height = 96, .placeholder = TR(bot_auto_prompt_hint));
    kit_text(ui, TR(bot_auto_when), .small = true, .tone = KIT_TONE_MUTED);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_PX(200)) {
            kit_select_field(ui, "auto-preset", presets[A.preset]) {
                for (int i = 0; i < PRESETS; i++) { cui_push_id_int(ui, i); if (kit_menu_item(ui, presets[i], .checked = i == A.preset)) A.preset = i; cui_pop_id(ui); }
            }
        }
        if (A.preset == PRESET_WEEKLY)
            cui_box(ui, .width = CUI_PX(120)) {
                kit_select_field(ui, "auto-day", days[A.weekday]) {
                    for (int i = 0; i < 7; i++) { cui_push_id_int(ui, i); if (kit_menu_item(ui, days[i], .checked = i == A.weekday)) A.weekday = i; cui_pop_id(ui); }
                }
            }
        if (A.preset == PRESET_DAILY || A.preset == PRESET_WEEKDAYS || A.preset == PRESET_WEEKLY)
            cui_box(ui, .width = CUI_PX(80)) { kit_input(ui, "auto-time", A.time, sizeof A.time, .framed = true, .placeholder = "09:00"); }
        if (A.preset == PRESET_ONCE)
            cui_box(ui, .width = CUI_FILL) { kit_input(ui, "auto-at", A.at, sizeof A.at, .framed = true, .placeholder = "2026-12-24 18:00"); }
        if (A.preset == PRESET_CUSTOM)
            cui_box(ui, .width = CUI_FILL) { kit_input(ui, "auto-cron", A.cron, sizeof A.cron, .framed = true, .placeholder = "0 9 * * 1-5"); }
    }
    if (A.preset == PRESET_CUSTOM) kit_text(ui, TR(bot_cron_help), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, TR(bot_auto_grace), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        kit_stepper(ui, "auto-grace", &A.grace_h, 0, 168, 1);
    }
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
    const char *modes[3] = { TR(bot_auto_mode_bot), TR(bot_auto_mode_on), TR(bot_auto_mode_off) };   /* J51: its auto mode */
    kit_text(ui, TR(bot_auto_mode), .small = true, .tone = KIT_TONE_MUTED);
    kit_segmented(ui, "auto-mode", modes, 3, &A.auto_seg);
    kit_text(ui, TR(bot_auto_check), .small = true, .tone = KIT_TONE_MUTED);
    kit_input(ui, "auto-check", A.check, sizeof A.check, .framed = true, .placeholder = TR(bot_auto_check_hint));
    if (A.check[0]) {   /* BT6 */
        const char *wakes[2] = { TR(bot_check_success), TR(bot_check_changed) };
        kit_segmented(ui, "auto-check-when", wakes, 2, &A.check_when);
    }
    if (A.preset != PRESET_ONCE) {   /* BT5: waiting for something */
        kit_checkbox(ui, "auto-once", TR(bot_auto_once), &A.once);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(bot_auto_until), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            cui_box(ui, .width = CUI_PX(180)) { kit_input(ui, "auto-until", A.until, sizeof A.until, .framed = true, .placeholder = "2026-12-31 18:00"); }
        }
    }
    const char *perms[2] = { TR(bot_perm_same), TR(bot_perm_low) };   /* BT3 */
    kit_text(ui, TR(bot_auto_perm), .small = true, .tone = KIT_TONE_MUTED);
    kit_segmented(ui, "auto-perm", perms, 2, &A.perm);
}

/* its body: in its dialog (dialog: the buttons in the footer) or in the bot page's panel (docs/design/bot/page.md P3) */
static void autos_body(cui_ctx *ui, const ui_bot *bot, const ui_res *r, bool dialog) {
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, TR(bot_paused), .fill = true);
        if (kit_switch(ui, "bot-paused", bot->paused)) {
            yc_msg *m = yc_msg_new(CMD_BOT_PAUSE);
            m->ver = (uint64_t)A.bot;
            m->i1 = !bot->paused;
            yc_core_send(m);
        }
    }
    kit_separator(ui);
    if (A.editing) {   /* its buttons in the footer, outside the scroll area: always in view */
        form(ui);
        char cron[64];
        bool ok = A.name[0] && A.prompt[0] && form_cron(cron, sizeof cron);
        kit_actions(ui, dialog) {
            if (kit_button(ui, "auto-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) A.editing = false;
            if (kit_button(ui, "auto-save", TR(bot_auto_save), KIT_BUTTON_PRIMARY, ok)) save_form();
        }
        return;
    }
    static double wait_since;
    if (r->blob) wait_since = 0;
    else if (!wait_since) wait_since = KIT_AT_ONCE(cui_time(ui));
    if (!A.na && !r->blob) kit_skeleton(ui, "autos-wait", 2, 40, 0, wait_since);   /* (empty before: placeholders at once) */
    else if (!A.na) kit_text(ui, TR(bot_no_autos), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    for (int i = 0; i < A.na; i++) {
        auto_row *a = &A.a[i];
        cui_push_id_int(ui, (int)a->id);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_y = 4) {
            if (kit_switch(ui, "on", a->enabled)) {
                /* (the core wants the whole record: sent with its fields) */
                yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
                yyjson_mut_val *o = yyjson_mut_obj(d);
                yyjson_mut_doc_set_root(d, o);
                yyjson_mut_obj_add_int(d, o, "bot", A.bot);
                yyjson_mut_obj_add_strcpy(d, o, "name", a->name);
                yyjson_mut_obj_add_strcpy(d, o, "prompt", a->prompt ? a->prompt : "");
                yyjson_mut_obj_add_strcpy(d, o, "schedule", a->schedule);
                yyjson_mut_obj_add_int(d, o, "grace", a->grace);
                yyjson_mut_obj_add_strcpy(d, o, "precheck", a->precheck);
                yyjson_mut_obj_add_int(d, o, "runs_in", a->runs_in);
                yyjson_mut_obj_add_bool(d, o, "enabled", !a->enabled);
                yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                m->ver = (uint64_t)a->id;
                m->s1 = yyjson_mut_write(d, 0, NULL);
                yyjson_mut_doc_free(d);
                yc_core_send(m);
            }
            cui_column(ui, .width = CUI_FILL, .gap = 2) {
                kit_text(ui, a->name, .medium = true, .nowrap = true, .fill = true);
                char line[240], when[40], words[96];
                when_text(a->next, when, sizeof when);
                ui_bot_when_words(a->schedule, a->at, words, sizeof words);
                TRF(line, sizeof line, bot_auto_line, TS("schedule", words), TS("next", a->enabled && !bot->paused ? when : TR(bot_off)));
                kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
            }
            if (a->last_status >= 0) kit_text(ui, status_text(a->last_status), .small = true, .tone = status_tone(a->last_status), .nowrap = true);
            if (kit_icon_button(ui, CUI_ICON_PLAY, TR(bot_run_now))) { yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN); m->ver = (uint64_t)a->id; yc_core_send(m); }
            if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(bot_auto_edit))) edit(a);
            if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(common_remove))) { yc_msg *m = yc_msg_new(CMD_AUTOMATION_DELETE); m->ver = (uint64_t)a->id; yc_core_send(m); }
        }
        cui_pop_id(ui);
    }

    if (A.nr) {
        kit_separator(ui);
        kit_text(ui, TR(bot_runs), .small = true, .tone = KIT_TONE_MUTED);
        for (int i = 0; i < A.nr; i++) {
            run_row *rr = &A.r[i];
            cui_push_id_int(ui, (int)rr->id);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                char when[40];
                when_text(rr->started, when, sizeof when);
                kit_text(ui, when, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                kit_text(ui, rr->name, .small = true, .nowrap = true, .fill = true);
                kit_text(ui, status_text(rr->status), .small = true, .tone = status_tone(rr->status), .nowrap = true);
                cui_box(ui, .width = CUI_PX(56)) {   /* (the same column with no thread to open) */
                    if (rr->thread > 0 && model_thread(rr->thread) && kit_link(ui, "open", TR(bot_run_open))) { ui_select_thread(rr->thread); A.open = false; }
                }
            }
            cui_pop_id(ui);
        }
    }
    kit_actions(ui, dialog) {
        const ui_bot *ob = dialog ? model_bot(A.bot) : NULL;   /* step 6: who it is: its role (persona, agent, model); the panel has its own tabs */
        if (ob && ob->role && ui_role_find(ob->role) && kit_button(ui, "bot-role", TR(bot_edit_role), KIT_BUTTON_GHOST, true)) { A.open = false; ui_role_open(ob->role); }
        if (ob && kit_button(ui, "bot-memory", TR(role_home_memory), KIT_BUTTON_GHOST, true)) { int64_t id = ob->id; A.open = false; ui_bot_memory(id); }
        if (kit_button(ui, "auto-add", TR(bot_auto_add), KIT_BUTTON_PRIMARY, true)) edit(NULL);
    }
}

void ui_bot_automations_dialog(cui_ctx *ui) {
    if (!A.open) return;
    const ui_bot *bot = model_bot(A.bot);
    if (!bot) { A.open = false; return; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT, A.bot, 0, NULL }, YC_PRIO_VISIBLE);
    decode(r);
    char title[160];
    TRF(title, sizeof title, bot_autos_title, TS("name", bot->name));
    kit_dialog(ui, title, &A.open, .width = 640, .description = TR(bot_autos_desc)) { autos_body(ui, bot, r, true); }
}

void ui_bot_automations_panel(cui_ctx *ui, int64_t id) {   /* the bot page's "Automations" */
    if (A.open && A.bot != id) { kit_text(ui, TR(bot_autos_elsewhere), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }   /* (its dialog open for another bot: one state) */
    if (A.bot != id) {
        for (int i = 0; i < A.na; i++) free(A.a[i].prompt);
        memset(&A, 0, sizeof A);
        A.bot = id;
    }
    const ui_bot *bot = model_bot(id);
    if (!bot) return;
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT, id, 0, NULL }, YC_PRIO_VISIBLE);
    decode(r);
    autos_body(ui, bot, r, false);
}

void ui_bot_test_edit(void) { edit(NULL); }
void ui_bot_test_close_autos(void) { A.open = false; }
int64_t ui_bot_test_auto_id(int i) { return i >= 0 && i < A.na ? A.a[i].id : 0; }   /* self test */

bool ui_bot_test_auto_on(int i) { return i >= 0 && i < A.na && A.a[i].enabled; }   /* self test */

/* self test: the runs of the automation named so, of a status (-1 any) */
int ui_bot_test_runs(const char *name, int status) {
    int n = 0;
    for (int i = 0; i < A.nr; i++) if (!strcmp(A.r[i].name, name) && (status < 0 || A.r[i].status == status)) n++;
    return n;
}

/* self test */
bool ui_bot_test_automations(int64_t bot, int *n, int *runs, int *last_status) {
    if (!A.open || A.bot != bot) ui_bot_automations(bot);
    *n = A.na; *runs = A.nr; *last_status = A.nr ? A.r[0].status : -1;
    return A.ver != 0;
}

