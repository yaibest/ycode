/* A bot moved to another computer (docs/design/bot/reach.md BR6; core/bot/botmove.c is each core's side). The window reaches both:
 * this computer's core always, a remote environment's while it is the current one. So: from here to an environment (the window goes
 * there, as it would by hand, its login and its build with it), or from the current environment to here.
 *
 *   asked (the dialog) -> the bot taken out (CMD_BOT_PACK OUT) -> [the environment current and greeted] -> made there (IN) -> the one
 *   it was paused -> what is left to do said (the dialog again)
 *
 * The first bot is paused only once the other is there; anything that goes wrong before leaves it as it was, said so. The pack is
 * kept here in between, and nowhere else. Also "where it lives" of the new bot's dialog (bots.c). UI thread. */
#include "ui/ui_internal.h"
#include "ui/env.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PACK_WAIT 60.0     /* s for a core's answer; past it given up, said so */
#define GO_WAIT 600.0      /* s for the environment (a password asked for, a build sent); past it given up */
#define OPEN_WAIT 30.0     /* s for the moved bot to be listed there after "open it" */

enum { MV_NONE, MV_ASK, MV_PACK, MV_GO, MV_MAKE, MV_DONE };
static struct {
    int step, seq;
    bool open;                       /* the dialog (MV_ASK, MV_PACK; MV_DONE) */
    int64_t bot, made;               /* there it was, here it is */
    char from[24], to[24];           /* environments, "" this computer */
    char name[128], to_name[128], made_name[128], agent[128];
    char *pack;
    size_t npack;
    int left, autos;
    bool paused;                     /* the first one is */
    bool linux_there;                /* where `ycoded service` works */
    double at;                       /* yb_now() this step began */
} MV;
static struct { int64_t bot; char env[24]; double at; } OPEN;   /* "open it": its page, once it is listed there; bot 0 none */

static void over(void) {
    free(MV.pack);
    MV.pack = NULL;
    MV.npack = 0;
    MV.step = MV_NONE;
    MV.open = false;
}

static void toast(const char *s, int tone) { yb_replace(&M.toast_text, s); M.toast_tone = tone; }

static void step(int s) { MV.step = s; MV.at = yb_now(); }

static void failed(const char *why) {   /* the first one as it was */
    char s[512];
    TRF(s, sizeof s, bot_move_failed, TS("name", MV.name), TS("why", why));
    toast(s, 2);
    over();
}

const char *ui_env_name(const char *id) {   /* "" this computer */
    const struct ui_env *e = id && *id ? ui_env_find(id) : NULL;
    return e ? e->name : TR(env_this_computer);
}

/* ... within a sentence ("this computer") */
static const char *where(const char *id) { return id && *id ? ui_env_name(id) : TR(bot_move_here); }

/* the current environment has greeted the window: what is asked goes to its core */
bool ui_env_ready(void) { return !ui_env_switch_due() && (!M.env[0] || (M.core.remote && yc_link_state() == YC_LINK_UP && !ui_env_identity_changed())); }

void ui_bot_move_ask(int64_t bot) {
    const ui_bot *b = model_bot(bot);
    if (!b) return;
    if (MV.step == MV_PACK || MV.step == MV_GO || MV.step == MV_MAKE) { toast(TR(bot_move_going), 0); return; }
    over();
    MV.bot = bot;
    MV.open = true;
    MV.to[0] = 0;
    if (!M.env[0] && M.nenvs) yb_snprintf(MV.to, sizeof MV.to, "%s", M.envs[0].id);
    yb_snprintf(MV.from, sizeof MV.from, "%s", M.env);
    yb_snprintf(MV.name, sizeof MV.name, "%s", b->name ? b->name : "");
    step(MV_ASK);
}

static void send_pack(void) {
    yc_msg *m = yc_msg_new(CMD_BOT_PACK);
    m->i1 = YC_BOTPACK_IN;
    m->seq = ++MV.seq;
    m->blob = MV.pack;   /* (handed over) */
    m->nblob = MV.npack;
    MV.pack = NULL;
    if (MV.to[0]) yc_core_send(m);
    else yc_home_send(m);
    step(MV_MAKE);
}

static void go(void) {
    yb_snprintf(MV.to_name, sizeof MV.to_name, "%s", where(MV.to));
    yc_msg *m = yc_msg_new(CMD_BOT_PACK);
    m->i1 = YC_BOTPACK_OUT;
    m->ver = (uint64_t)MV.bot;
    m->seq = ++MV.seq;
    yc_core_send(m);
    step(MV_PACK);
}

/* model.c: EV_BOT_PACK */
void ui_bot_move_answer(yc_msg *m) {
    bool home = m->from == YC_FROM_HOME || !M.env[0];
    if (m->seq != MV.seq || (MV.step != MV_PACK && MV.step != MV_MAKE)) return;
    if (home != !(MV.step == MV_PACK ? MV.from : MV.to)[0]) return;   /* (the other core's: not this one's answer) */
    if (m->i1 == YC_BOTPACK_FAILED) { failed(m->s1 ? yc_tr_core_rot(m->s1) : "?"); return; }
    if (MV.step == MV_PACK && m->i1 == YC_BOTPACK_OUT && m->blob) {
        MV.pack = m->blob;
        MV.npack = m->nblob;
        m->blob = NULL;
        MV.left = m->i3;
        if (!MV.to[0]) { send_pack(); return; }
        MV.open = false;   /* (the environment's own card, its questions) */
        ui_env_switch_soon(MV.to);
        step(MV_GO);
    } else if (MV.step == MV_MAKE && m->i1 == YC_BOTPACK_IN) {
        MV.made = (int64_t)m->ver;
        yb_snprintf(MV.made_name, sizeof MV.made_name, "%s", m->s1 ? m->s1 : MV.name);
        yb_snprintf(MV.agent, sizeof MV.agent, "%s", m->s2 ? m->s2 : "");
        MV.autos = m->i2;
        MV.left += m->i3;
        yc_msg *p = yc_msg_new(CMD_BOT_PAUSE);
        p->ver = (uint64_t)MV.bot;
        p->i1 = 1;
        MV.paused = !MV.from[0] || !strcmp(M.env, MV.from);   /* (left that environment meanwhile: its core is not reached) */
        if (!MV.paused) yc_msg_free(p);
        else if (MV.from[0]) yc_core_send(p);
        else yc_home_send(p);
        MV.linux_there = MV.to[0] && !strcmp(M.core.os, "linux");
        MV.open = true;
        step(MV_DONE);
    }
}

static void lives_frame(void);

void ui_bot_move_frame(void) {   /* each frame, before the dialogs */
    double now = yb_now();
    lives_frame();
    if (OPEN.bot) {
        /* (after that environment's window state came back: before, the page it had would be put over this one) */
        const ui_bot *b = !strcmp(M.env, OPEN.env) && ui_env_ready() && !ui_session_held() ? model_bot(OPEN.bot) : NULL;
        if (b && b->project > 0 && model_project(b->project)) { ui_bot_automations(b->id); OPEN.bot = 0; }
        else if (now - OPEN.at > OPEN_WAIT) OPEN.bot = 0;
    }
    if (MV.step == MV_PACK || MV.step == MV_MAKE) {
        if (MV.step == MV_PACK && strcmp(M.env, MV.from)) failed(TR(bot_move_left));
        else if (MV.step == MV_MAKE && MV.to[0] && strcmp(M.env, MV.to)) failed(TR(bot_move_unsure));
        else if (now - MV.at > PACK_WAIT) failed(MV.step == MV_MAKE ? TR(bot_move_unsure) : TR(bot_move_silent));
    } else if (MV.step == MV_GO && !ui_env_switch_due()) {
        if (strcmp(M.env, MV.to)) failed(TR(bot_move_left));   /* (it could not be reached, or the person went elsewhere) */
        else if (ui_env_ready()) send_pack();
        else if (now - MV.at > GO_WAIT) failed(TR(bot_move_left));
    }
}

/* which computer, a menu: the environments this one knows; *id changed: true */
static bool pick(cui_ctx *ui, const char *key, char *id, size_t cap, bool here) {
    bool changed = false;
    kit_dropdown(ui, key, .label = ui_env_name(id), .width = 260) {
        if (here && kit_menu_item(ui, TR(env_this_computer), .checked = !id[0])) { changed = id[0] != 0; id[0] = 0; }
        for (int i = 0; i < M.nenvs; i++) {
            cui_push_id_int(ui, i);
            if (kit_menu_item(ui, M.envs[i].name, .checked = !strcmp(id, M.envs[i].id))) { changed = strcmp(id, M.envs[i].id) != 0; yb_snprintf(id, cap, "%s", M.envs[i].id); }
            cui_pop_id(ui);
        }
    }
    return changed;
}

static void line(cui_ctx *ui, const char *s) { kit_text(ui, s, .small = true, .tone = KIT_TONE_MUTED, .fill = true); }

static void ask_dialog(cui_ctx *ui) {
    char title[256];
    TRF(title, sizeof title, bot_move_title, TS("name", MV.name));
    bool none = !MV.from[0] && !M.nenvs, busy = MV.step == MV_PACK, can = !none && !busy && (MV.from[0] || ui_env_find(MV.to));
    kit_dialog(ui, title, &MV.open, .width = 480, .description = none ? TR(bot_move_nowhere) : NULL) {
        if (!none) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, TR(bot_move_to), .nowrap = true);
                if (MV.from[0]) kit_text(ui, TR(env_this_computer), .fill = true, .nowrap = true);
                else pick(ui, "mv-to", MV.to, sizeof MV.to, false);
            }
            line(ui, TR(bot_move_goes));
            line(ui, TR(bot_move_stays));
            line(ui, TR(bot_move_after));
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "mv-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) MV.open = false;
            if (none) { if (kit_button(ui, "mv-connect", TR(env_connect_new), KIT_BUTTON_PRIMARY, true)) { MV.open = false; ui_env_open_connect(); } }
            else if (kit_button(ui, "mv-go", busy ? TR(bot_move_packing) : TR(bot_move_go), KIT_BUTTON_PRIMARY, can)) go();
        }
    }
    if (!MV.open && MV.step != MV_GO) over();   /* (put away while its pack was asked for: nothing has happened) */
}

static void done_dialog(cui_ctx *ui) {
    char s[400];
    TRF(s, sizeof s, bot_move_done, TS("name", MV.made_name), TS("where", MV.to_name));
    kit_dialog(ui, s, &MV.open, .width = 480) {
        TRF(s, sizeof s, bot_move_paused, TS("name", MV.name), TS("where", where(MV.from)));
        if (!MV.paused) TRF(s, sizeof s, bot_move_not_paused, TS("name", MV.name), TS("where", where(MV.from)));
        line(ui, s);
        if (MV.agent[0]) { TRF(s, sizeof s, bot_move_agent, TS("agent", MV.agent)); line(ui, s); }
        else line(ui, TR(bot_move_login));
        if (MV.autos) { TRF(s, sizeof s, bot_move_autos, TN("n", MV.autos)); line(ui, s); }
        line(ui, TR(bot_move_channels));
        if (MV.left) { TRF(s, sizeof s, bot_move_left_out, TN("n", MV.left)); line(ui, s); }
        if (MV.linux_there) line(ui, TR(bot_move_service));
        kit_dialog_footer(ui) {
            if (kit_button(ui, "mv-close", TR(env_done), KIT_BUTTON_GHOST, true)) MV.open = false;
            if (kit_button(ui, "mv-open", TR(bot_move_open), KIT_BUTTON_PRIMARY, true)) {
                OPEN.bot = MV.made;
                OPEN.at = yb_now();
                yb_snprintf(OPEN.env, sizeof OPEN.env, "%s", MV.to);
                if (strcmp(M.env, MV.to)) ui_env_switch_soon(MV.to);
                MV.open = false;
            }
        }
    }
    if (!MV.open) over();
}

void ui_bot_move_dialogs(cui_ctx *ui) {
    ui_bot_move_frame();
    if (MV.step == MV_ASK || MV.step == MV_PACK) ask_dialog(ui);
    else if (MV.step == MV_DONE) done_dialog(ui);
}

/* ---- the new bot's dialog: where it lives. Another computer picked: the window goes there, and the dialog comes again with what
 * was written in it (also when it did not get there) ---- */
static struct { bool on; char to[24]; } LV;

bool ui_bot_lives_row(cui_ctx *ui) {   /* true: the dialog goes for now */
    if (!M.nenvs) return false;
    char id[24];
    yb_snprintf(id, sizeof id, "%s", M.env);
    bool other = false;
    cui_row(ui, .width = CUI_FILL, .gap = 2, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, TR(bot_lives), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        other = pick(ui, "bot-lives", id, sizeof id, true);
    }
    if (other) ui_bot_lives_go(id);
    return other;
}

void ui_bot_lives_go(const char *id) {
    LV.on = true;
    yb_snprintf(LV.to, sizeof LV.to, "%s", id);
    ui_env_switch_soon(id);
}

static void lives_frame(void) {
    if (!LV.on || ui_env_switch_due() || (!strcmp(M.env, LV.to) && !(ui_env_ready() && M.nagents))) return;
    LV.on = false;
    ui_new_bot_again();
}

void ui_bot_move_test(int64_t bot, const char *to) {   /* self test: as its dialog's "Move" pressed */
    ui_bot_move_ask(bot);
    yb_snprintf(MV.to, sizeof MV.to, "%s", to);
    if (MV.step == MV_ASK) go();
}

void ui_bot_move_test_state(int *at, int64_t *made, int *autos, int *left, bool *paused) {
    *at = MV.step; *made = MV.made; *autos = MV.autos; *left = MV.left; *paused = MV.paused;
}
void ui_bot_move_test_close(bool open_it) {
    if (open_it) { OPEN.bot = MV.made; OPEN.at = yb_now(); yb_snprintf(OPEN.env, sizeof OPEN.env, "%s", MV.to); if (strcmp(M.env, MV.to)) ui_env_switch_soon(MV.to); }
    over();
}
