/* User actions: each one becomes a CMD_* message to the core, sometimes after
 * a confirmation dialog. The dialogs live here with the actions that open them. */
#include "proto/link.h"
#include "proto/sshtext.h"
#include "ui/env.h"
#include "ui/term/term.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "present/toolrow.h"
#include "ui/desk/desk.h"
#include "ui/desk/rtools.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <yyjson.h>

static struct {
    bool quit_open;                /* "Quit completely" asked while agents work */
    int quit_running;
    bool trust_open;
    char trust_path[4096];
    int64_t trust_space;       /* the space it goes in (batch 23), 0 none */
    struct { char *file, *agent, *session; } trust_import;   /* a session to import once its folder is added (importview.c) */
    bool remove_open, remove_group;   /* a project group: another question */
    int64_t remove_project;
    bool rename_open;
    char rename_buf[256];
    bool label_open;               /* 12-10: a Dock tile's name */
    char label_buf[4 * YC_TILE_LABEL + 1];
    int64_t label_project;
    int64_t rename_thread;
    bool revert_open;
    int64_t revert_thread;
    int revert_turn;
    bool revert_fresh;             /* G28: in a new session */
    int revert_since;              /* A11: files changed in the folder since the thread's last turn (said in the dialog) */
    bool revert_files_offered;     /* A11: no other thread runs in the folder: the files may go back */
    bool stop_open, stop_children; /* G44: a stop of a thread whose started threads still run: them too (ticked) */
    int64_t stop_thread;
    bool discard_open, discard_untracked;
    int64_t discard_root;
    char discard_path[1024];
} D;

/* the Git view's Discard: asked first, as it cannot be undone (an untracked file goes to the trash) */
void ui_ask_discard(int64_t root, const char *path, bool untracked) {
    D.discard_open = true;
    D.discard_root = root;
    D.discard_untracked = untracked;
    yb_snprintf(D.discard_path, sizeof D.discard_path, "%s", path);
}

void ui_cmd(int kind, int64_t project, int64_t thread, const char *s1, const char *s2, int i1, int seq) {
    yc_msg *m = yc_msg_new(kind);
    m->project = project;
    m->thread = thread;
    m->s1 = yb_strdup(s1);
    m->s2 = yb_strdup(s2);
    m->i1 = i1;
    m->seq = seq;
    yc_core_send(m);
}

/* a command carrying bytes (a pasted picture's PNG): blob is handed over, the message frees it */
/* CMD_AGENT_ACCOUNT's add: three strings (the CLI's agent, the name, the folder) */
void ui_agent_account_add(const char *base, const char *name, const char *folder, bool instructions) {
    yc_msg *m = yc_msg_new(CMD_AGENT_ACCOUNT);
    m->i1 = 1;
    m->i2 = instructions;
    m->s1 = yb_strdup(base);
    m->s2 = yb_strdup(name);
    m->s3 = yb_strdup(folder);
    yc_core_send(m);
}

/* CMD_AGENT_AUTH: a subscription agent's login, op 0 state, 1 log in (arg how, key a Codex API key), 2 a code, 3 cancel, 4 out */
void ui_agent_auth(const char *agent, int op, const char *arg, const char *key) {
    yc_msg *m = yc_msg_new(CMD_AGENT_AUTH);
    m->s1 = yb_strdup(agent);
    m->i1 = op;
    m->s2 = yb_strdup(arg);
    m->s3 = yb_strdup(key);
    yc_core_send(m);
}

/* CMD_PROVIDER_MODELS: four strings (the URL, the key typed, the profile whose stored key, where its list is) */
void ui_fetch_provider_models(int64_t seq, const char *url, const char *key, const char *agent, const char *models_url) {
    yc_msg *m = yc_msg_new(CMD_PROVIDER_MODELS);
    m->seq = seq;
    m->s1 = yb_strdup(url);
    m->s2 = yb_strdup(key);
    m->s3 = yb_strdup(agent);
    m->s4 = yb_strdup(models_url);
    yc_core_send(m);
}

void ui_cmd_blob(int kind, int64_t project, int64_t thread, int seq, char *blob, size_t n) {
    yc_msg *m = yc_msg_new(kind);
    m->project = project;
    m->thread = thread;
    m->seq = seq;
    m->blob = blob;
    m->nblob = n;
    yc_core_send(m);
}

bool ui_thread_busy(const ui_thread *t) { return t && (t->status == TH_RUNNING || t->status == TH_STARTING); }

static const char *default_agent(void) {
    /* the person's last new thread's agent (the core's: catalog.c, RK_AGENTOPTS "pick:"), else the newest thread's,
     * else the first installed one */
    const ui_res *pick = ui_res_peek((yc_rkey){ RK_AGENTOPTS, 0, 0, "pick:" });
    if (pick && pick->state == RS_READY && pick->blob) {
        const ui_agent *a = model_agent(pick->blob);
        if (a && a->available) return a->id;
    }
    for (int i = 0; i < M.nthreads; i++) {
        const ui_agent *a = model_agent(M.threads[i]->agent);
        if (a && a->available) return a->id;
    }
    for (int i = 0; i < M.nagents; i++) if (M.agents[i].available) return M.agents[i].id;
    return NULL;   /* the core picks */
}
const char *ui_default_agent(void) { return default_agent(); }   /* a draft's agent when it has none of its own (batch 15's composer) */

/* a session in a folder that is no project yet: the folder's trust, then the import (CMD_ADD_PROJECT first) */
/* "Quit completely" (research/ycode-core拆分设计.html 8.3): the window and the core both end, the agents and shells with
 * them; asked once when something runs (a turn, a queued message waiting its turn), at once otherwise */
void ui_quit_all(void) {
    int running = 0;
    for (int i = 0; i < M.nthreads; i++) running += ui_thread_busy(M.threads[i]) || M.threads[i]->ask_seq;
    if (!running) { M.quit_all = true; return; }
    D.quit_running = running;
    D.quit_open = true;
}

/* the space a new project is offered: the one those beside it are in, else the one the thread list shows */
static int64_t space_for(const char *path) {
    int64_t s = ui_space_beside(path);
    if (!s && ui_lay()->list_spaces && ui_list_space() > 0) s = ui_list_space();
    return s;
}

void ui_trust_then_import(const char *folder, const char *file, const char *agent, const char *session) {
    yb_snprintf(D.trust_path, sizeof D.trust_path, "%s", folder);
    D.trust_space = space_for(folder);
    yb_replace(&D.trust_import.file, file);
    yb_replace(&D.trust_import.agent, agent);
    yb_replace(&D.trust_import.session, session);
    D.trust_open = true;
}

/* 12-14: a project the person opens is switched to. The folder is one already: gone to at once. Else its EV_PROJECT, when
 * it comes (ui_project_arrived): the first project new to the window within ADD_SWITCH_S of trusting the folder */
#define ADD_SWITCH_S 15.0
static struct { char path[4096]; double at; } adding;

static bool same_folder(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    while (la > 1 && a[la - 1] == '/') la--;
    while (lb > 1 && b[lb - 1] == '/') lb--;
    return la == lb && !memcmp(a, b, la);
}

void ui_project_arrived(const ui_project *p, bool fresh) {
    if (!adding.at || p->bot) return;
    if (yb_now() - adding.at > ADD_SWITCH_S) { adding.at = 0; return; }
    if (!fresh && !(p->path && same_folder(p->path, adding.path))) return;
    adding.at = 0;
    ui_open_project(p->id);
    if (ui_lay()->list_spaces) ui_thread_list_locate(p->id);   /* (batch 23: the list may show another space) */
}

void ui_test_add_project(const char *path) {   /* self test: as the trust dialog's "Trust and add" for a folder */
    yb_snprintf(adding.path, sizeof adding.path, "%s", path);
    adding.at = yb_now();
    ui_cmd(CMD_ADD_PROJECT, 0, 0, path, NULL, 0, 0);
}

bool ui_url_own_address(const char *url) {
    const char *h = strstr(url, "://");
    h = h ? h + 3 : url;
    return !strncmp(h, "localhost", 9) || !strncmp(h, "127.", 4) || !strncmp(h, "[::1]", 5) || !strncmp(h, "0.0.0.0", 7);
}

/* a link followed (an agent's reply, a tool's output, the editor, a terminal): on a remote environment one to this machine's own
 * address is that machine's, not this computer's (remote.md "文件和端口"): opened through a port here that leads to it,
 * asked first (desk/rtools.c); any other (its scheme, an address of its own) said, not opened here */
void ui_open_url(const char *url) {
    if (!url || !*url) return;
    if (ui_rtools_link(url)) return;
    if (M.core.remote && ui_url_own_address(url)) {
        yb_replace(&M.toast_text, TR(env_localhost));
        M.toast_tone = 0;
        return;
    }
    if (!ui_kept_back("a page")) cui_app_open_url(url);
}

bool ui_off_screen(void) {
    static int off = -1;
    if (off < 0) off = getenv("YCODE_HIDDEN") || (selftest_enabled() && !getenv("YCODE_SELFTEST_SHOW"));
    return off;
}

bool ui_kept_back(const char *what) {
    if (!ui_off_screen()) return false;
    fprintf(stderr, "ycode: off the screen: %s\n", what);
    selftest_kept_back(what);
    return true;
}

/* a sign-in page's way back (its redirect_uri, %-encoded or not) to the machine's own address: its port, 0 none. On a
 * remote environment that address is the remote machine's (remote.md "在窗口里登录 CLI", "MCP 服务的 OAuth") */
int ui_login_callback_port(const char *url) {
    const char *r = url ? strstr(url, "redirect_uri=") : NULL;
    if (!r) return 0;
    char dec[256];
    size_t k = 0;
    for (const char *p = r + 13; *p && *p != '&' && k + 1 < sizeof dec; p++) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            char hx[3] = { p[1], p[2], 0 };
            dec[k++] = (char)strtol(hx, NULL, 16);
            p += 2;
        } else dec[k++] = *p;
    }
    dec[k] = 0;
    const char *h = strstr(dec, "://");
    h = h ? h + 3 : dec;
    const char *after = !strncmp(h, "localhost:", 10) ? h + 10 : !strncmp(h, "127.0.0.1:", 10) ? h + 10 : !strncmp(h, "[::1]:", 6) ? h + 6 : NULL;
    int port = after ? atoi(after) : 0;
    return port > 0 && port < 65536 ? port : 0;
}

/* a folder chosen (this computer's picker, or a remote environment's browser: envview.c): its trust asked first */
void ui_add_project_path(const char *path) {
    for (int i = 0; i < M.nprojects; i++)   /* a project already: it, at once (no trust asked again) */
        if (!M.projects[i].bot && M.projects[i].path && same_folder(M.projects[i].path, path)) { ui_open_project(M.projects[i].id); return; }
    yb_snprintf(D.trust_path, sizeof D.trust_path, "%s", path);
    D.trust_space = space_for(path);
    yb_replace(&D.trust_import.file, NULL);   /* only the folder */
    D.trust_open = true;
}

static void project_picked(const char *path, int64_t a, int64_t b) { (void)a; (void)b; ui_add_project_path(path); }

void ui_add_project(void) {   /* a remote environment: that machine's folders, through its core (batch 9; ui_pick) */
    char title[256];
    const struct ui_env *e = ui_env_now();
    if (M.core.remote) TRF(title, sizeof title, env_browse_title, TS("name", e ? e->name : "?"));
    else yb_snprintf(title, sizeof title, "%s", TR(dialog_add_project));
    ui_pick(&(ui_pick_opts){ .kind = UI_PICK_FOLDER, .title = title, .action = TR(env_browse_add) }, project_picked);
}

/* "New thread": the project's draft, shown (A: its tab; C: the page). Nothing is made until its first
 * message is sent (ui_send_draft): no empty thread is left behind by a look */
void ui_new_thread(int64_t project, bool worktree) {
    ui_thread *d = model_draft(project, true);
    if (!d) return;
    ui_project *p = model_project(project);
    const ui_bot *bot = p && p->bot ? model_bot(p->bot) : NULL;
    if (bot && bot->agent) yb_replace(&d->agent, bot->agent);   /* a bot's folder: its agent unless one is picked (P5b), in its folder */
    d->draft_agent_own = d->draft_keeps = d->draft_list = false;
    if (!d->agent) yb_replace(&d->agent, default_agent());
    d->draft_worktree = !bot && worktree;   /* the project's folder unless a new worktree was asked for (12-10: the last
                                              * choice is not carried over; a new worktree is the rarer one) */
    if (p) ui_res_refresh(ui_rkey(RK_RUNCONFIGS, p->root));   /* step 6: its run.json's setup as it is now, by the time it is sent */
    if (p && !bot) {   /* a new worktree's start, should it be picked: the project's last, else the setting's */
        bool remembered = p->where_new || p->where_base;
        d->draft_wt_base = remembered ? p->where_base : ui_pref(PREF_WT_START) == 1 ? YC_WT_BASE_REMOTE : YC_WT_BASE_HEAD;
        yb_snprintf(d->draft_wt_ref, sizeof d->draft_wt_ref, "%s", remembered ? p->where_ref : "");
    }
    yb_replace(&d->draft_wt_at, NULL);
    ui_show_draft(project);
    d->want_focus = true;
}

/* a draft that runs in a worktree there already (its path; NULL: the project's folder) */
void ui_new_thread_in(int64_t project, const char *worktree_path) {
    ui_new_thread(project, false);
    ui_thread *d = model_draft(project, false);
    if (!d) return;
    d->draft_worktree = false;
    yb_replace(&d->draft_wt_at, worktree_path);
}

/* the draft's worktree options (the core's, CMD_NEW_THREAD's blob): NULL the defaults */
static char *draft_wt_opts(const ui_thread *d, const char *setup, bool setup_wait) {
    if (!d->draft_worktree && !d->draft_wt_at) return NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(doc);
    if (d->draft_wt_at) yyjson_mut_obj_add_strcpy(doc, o, "existing", d->draft_wt_at);
    else {
    yyjson_mut_obj_add_str(doc, o, "base", d->draft_wt_base == YC_WT_BASE_REMOTE ? "remote" : d->draft_wt_base == YC_WT_BASE_BRANCH ? "branch" : "head");
    if (d->draft_wt_base == YC_WT_BASE_BRANCH) yyjson_mut_obj_add_strcpy(doc, o, "ref", d->draft_wt_ref);
    if (d->draft_wt_carry) yyjson_mut_obj_add_bool(doc, o, "carry", true);
    if (setup && *setup) { yyjson_mut_obj_add_strcpy(doc, o, "setup", setup); yyjson_mut_obj_add_bool(doc, o, "wait", setup_wait); }   /* step 6, agreed to */
    }
    yyjson_mut_doc_set_root(doc, o);
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

const char *ui_draft_title(const ui_thread *d) { return d && d->draft_keeps ? TR(lead_draft) : d && d->draft_list ? TR(lead_title) : TR(draft_title); }

void ui_show_draft(int64_t project) {
    ui_project *p = model_project(project);
    if (!p || !model_draft(project, true)) return;
    ui_desk_leave();
    M.selected = 0;
    M.current_project = project;
    ui_session_follow();   /* from a worktree's thread: the project's own folder first (its tabs come back) */
    M.selected = 0;        /* not the thread its state had selected: the draft is shown */
    M.draft_project = project;
    if (!ui_lay()->thread_page) ui_tab_open_draft(p->root);   /* A: its tab; C: the page shows it */
}

/* the draft's first message: the thread is made with it (CMD_NEW_THREAD's s2), and the draft goes */
/* the thread to hand a folder's work to (review notes, a failed commit): the one shown when it is on it, else the newest */
ui_thread *ui_thread_on_root(int64_t root) {
    ui_thread *s = ui_shown_thread();
    if (s && s->id > 0 && s->root == root) return s;
    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->root == root && !M.threads[i]->archived) return M.threads[i];
    return NULL;
}

/* the agent asked to compact its context: "/compact" as a message (Claude Code, ACP agents read it so; the
 * Codex driver turns it into thread/compact/start); the line in the conversation comes from its report */
void ui_compact(ui_thread *t) {
    if (!t || t->id <= 0 || ui_thread_busy(t)) return;
    ui_cmd(CMD_PROMPT, 0, t->id, "/compact", NULL, 0, 0);
    t->at_bottom = true;
}

/* worktree step 6: a project whose run.json has a "worktree.setup": asked once (as a run configuration is) before the
 * worktree is made; agreed, the command goes in the worktree's options, the core runs it in the new folder */
static struct { bool open; int64_t project; char cmd[1000]; bool wait; char *files; } SETUP;
static void send_draft_with(ui_thread *d, const char *files_json, const char *setup, bool setup_wait);

void ui_send_draft(ui_thread *d, const char *files_json) {
    if (!d || !d->is_draft || !ui_draft_has(d)) return;
    char cmd[1000];
    bool wait = true, agreed = false;
    const ui_project *p = model_project(d->project);
    if (d->draft_worktree && !d->draft_wt_at && p && ui_term_setup(p->root, cmd, sizeof cmd, &wait, &agreed)) {
        if (agreed) { send_draft_with(d, files_json, cmd, wait); return; }
        SETUP.open = true;
        SETUP.project = d->project;
        yb_snprintf(SETUP.cmd, sizeof SETUP.cmd, "%s", cmd);
        SETUP.wait = wait;
        yb_replace(&SETUP.files, files_json);
        return;
    }
    send_draft_with(d, files_json, NULL, false);
}

void ui_setup_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(dialog_setup_title), &SETUP.open, .description = TR(dialog_setup_desc)) {
        kit_text(ui, SETUP.cmd, .small = true, .mono = true, .fill = true);
        kit_dialog_footer(ui) {
            ui_thread *d = model_draft(SETUP.project, false);
            const ui_project *p = model_project(SETUP.project);
            if (kit_button(ui, "setup-skip", TR(dialog_setup_skip), KIT_BUTTON_GHOST, true)) { SETUP.open = false; if (d) send_draft_with(d, SETUP.files, NULL, false); }
            if (kit_button(ui, "setup-run", TR(dialog_setup_run), KIT_BUTTON_PRIMARY, true)) {
                SETUP.open = false;
                if (p) ui_term_setup_agree(p->root, SETUP.cmd);
                if (d) send_draft_with(d, SETUP.files, SETUP.cmd, SETUP.wait);
            }
        }
    }
}
void ui_setup_test_agree(void) {   /* self test: as "Run it" */
    ui_thread *d = model_draft(SETUP.project, false);
    const ui_project *p = model_project(SETUP.project);
    SETUP.open = false;
    if (p) ui_term_setup_agree(p->root, SETUP.cmd);
    if (d) send_draft_with(d, SETUP.files, SETUP.cmd, SETUP.wait);
}
bool ui_setup_test_asked(void) { return SETUP.open; }

static void send_draft_with(ui_thread *d, const char *files_json, const char *setup, bool setup_wait) {
    int64_t project = d->project;
    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
    m->project = project;
    m->s1 = yb_strdup(d->agent ? d->agent : default_agent());
    m->i1 = d->draft_worktree;
    m->s2 = ui_composer_outgoing(d);   /* its quotes before its text */
    m->s3 = files_json ? yb_strdup(files_json) : NULL;
    m->s4 = model_draft_choices(d);   /* its mode, model and level, from the first turn */
    char *opts = draft_wt_opts(d, setup, setup_wait);   /* worktree step 3, 4, 6: its start, changes carried, one there already, its setup */
    if (opts) { m->blob = opts; m->nblob = strlen(opts); }
    yc_core_send(m);
    M.select_next_new = project;   /* selected as it comes (model.c) */
    ui_project *p = model_project(project);
    for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind == TAB_DRAFT && p && M.tabs[i].root == p->root) ui_tab_close(i);
    if (M.draft_project == project) M.draft_project = 0;
    model_draft_drop(project);
}

/* 12-11: "to review" (待验收): its last turn ended and the person has not looked at it yet, with or without changes; idle,
 * not stopped on an error, not waiting. Looking at it ends it (changes are accepted by default; a turn can be reverted).
 * The core's bit (EV_SUMMARY's YC_SUMMARY_UNSEEN); the core counts the same for the project (projsum.c) */
bool ui_thread_to_review(const ui_thread *t) {
    return t && t->unseen && !t->listed && !ui_thread_waits(t) && !ui_thread_busy(t) && t->status != TH_ERROR;   /* (one that does an item: that is what there is to look at) */
}

bool ui_thread_waits(const ui_thread *t) { return t->pending > 0 || t->sent_waiting > 0 || ui_lead_waiting(ui_lead_kept_by(t->id)) > 0; }   /* (the core's counts: EV_SUMMARY, EV_LEAD) */

/* stopped on an error the person has not looked at yet (one looked at and left is not gone back to) */
bool ui_thread_error_new(const ui_thread *t) {
    return t && t->unseen && t->status == TH_ERROR && !ui_thread_waits(t);
}

/* the threads a switch to a project may go to: not a sub-agent's conversation, not one another drives, not archived */
static bool focusable(const ui_thread *t, int64_t project) {
    return t->home == project && t->id > 0 && !t->parent && !t->archived;
}

/* the workbench (ui_layout.focus_last, 12-11): an error not seen, then the one waiting longest, then one to review, then one
 * running; in each of those the one it last showed when it is one of them, else the list's first (the newest). Nothing
 * needing the person: what it last showed (a thread still there, else its blank page); never shown: its newest thread */
static int64_t bench_focus(int64_t project) {
    const ui_project *p = model_project(project);
    int64_t last = p && p->last_known ? p->last_shown : -1;
    for (int tier = 0; tier < 4; tier++) {
        int64_t pick = 0;
        for (int i = 0; i < M.nthreads; i++) {
            const ui_thread *t = M.threads[i];
            if (!focusable(t, project)) continue;
            bool waits = ui_thread_waits(t);
            bool in = tier == 0 ? ui_thread_error_new(t) : tier == 1 ? waits : tier == 2 ? ui_thread_to_review(t) : !waits && ui_thread_busy(t);
            if (!in) continue;
            if (tier == 1) pick = t->id;   /* the list is newest first: the last one met has waited longest */
            else if (t->id == last) return t->id;
            else if (!pick) pick = t->id;
        }
        if (pick) return pick;
    }
    if (last > 0) {
        const ui_thread *t = model_thread(last);
        if (t && focusable(t, project)) return last;
    }
    if (last == 0) return 0;   /* its blank page */
    for (int i = 0; i < M.nthreads; i++) if (focusable(M.threads[i], project)) return M.threads[i]->id;
    return 0;
}

/* the thread a switch to the project goes to, 0 its blank page. The workbench: bench_focus. Else (12-10) its first one to
 * review ("待验收", first of all), else its first one running; in the list's order. The thread page (C) is not changed: its
 * first running one alone, as before */
int64_t ui_project_focus(int64_t project) {
    const ui_project *g = model_project(project);
    const ui_lead *l = ui_lead_of(project);
    const ui_thread *k = l && l->keeper ? model_thread(l->keeper) : NULL;
    if (k && focusable(k, project)) return k->id;   /* plan 30 (OC5): the project's name is the way to its main conversation, whatever else goes on in it */
    if (ui_lay()->focus_last || (g && g->group)) return bench_focus(project);   /* (a project group: gone back to as it was left, in every layout) */
    bool page = ui_lay()->thread_page;
    for (int pass = page ? 1 : 0; pass < 2; pass++)
        for (int i = 0; i < M.nthreads; i++) {
            const ui_thread *t = M.threads[i];
            if (!focusable(t, project)) continue;
            if (pass == 0 ? ui_thread_to_review(t) : ui_thread_busy(t)) return t->id;
        }
    return 0;
}

/* from outside the window (a notification clicked, 12-10): the thread's project made the current one at once (its tabs
 * back, as a switch of project does), the thread focused there, the window brought to the front */
void ui_go_to_thread(int64_t thread) {
    ui_thread *t = model_thread(thread);
    if (!t) return;
    M.draft_project = 0;
    M.current_project = t->project;
    M.selected = thread;
    ui_session_follow();   /* the window on its root now: the project's own tabs come back (session.c) */
    ui_select_thread(thread);
    M.front = true;
}

/* a folder's terminal asked for (its notification clicked): its project current, a thread on that folder when it is a
 * worktree's (the panel shows the current root's terminals) */
void ui_go_to_root(int64_t root) {
    ui_desk_leave();
    if (!root || root == model_current_root()) { M.front = true; return; }
    ui_project *p = model_root_project(root);
    if (p) {
        M.draft_project = 0;
        M.current_project = p->id;
        M.selected = 0;
        ui_session_follow();
    } else
        for (int i = 0; i < M.nthreads; i++)
            if (M.threads[i]->root == root) { ui_go_to_thread(M.threads[i]->id); break; }
    M.front = true;
}

void ui_open_project(int64_t project) {
    int64_t th = ui_project_focus(project);
    const ui_project *g = model_project(project);
    const ui_lead *l = g && g->group ? ui_lead_of(project) : NULL;
    if (th && l && l->keeper == th) { ui_lead_open(project); return; }   /* a project group: its main conversation with its list open beside it */
    if (th) { ui_select_thread(th); return; }
    ui_thread *d = ui_lay()->focus_last || (g && g->group) ? model_draft(project, false) : NULL;
    if (d) { ui_show_draft(project); d->want_focus = true; return; }   /* the workbench: its blank page as it was left */
    ui_new_thread(project, false);
}

/* the conversation the window shows: the selected thread, else the draft shown (A: its tab's; C: the
 * page's, the current project's when none was asked for: the empty page is where a new thread starts) */
ui_thread *ui_shown_thread(void) {
    ui_thread *t = model_thread(M.selected);
    if (t) return t;
    ui_project *cur = model_current_project();
    int64_t p = M.draft_project ? M.draft_project : ui_lay()->thread_page && cur ? cur->id : 0;
    ui_thread *d = p ? model_draft(p, true) : NULL;
    if (d && !d->agent) yb_replace(&d->agent, default_agent());
    return d;
}

/* a thread made at once, with no message (the self tests: they drive what a draft would) */
void ui_create_thread(int64_t project, bool worktree) {
    M.select_next_new = project;
    ui_cmd(CMD_NEW_THREAD, project, 0, default_agent(), NULL, worktree, 0);
}

void ui_select_thread(int64_t thread) {
    ui_desk_leave();   /* (the remote desktop's page over it: also when it is the one selected already) */
    M.selected = thread;
    ui_tab_open_thread(thread);
}

/* the Git view's list: a thread's turn (its two checkpoints), or a folder's working tree (thread 0) */
static void load_changes(int64_t thread, int64_t root, int64_t project, int turn, int64_t tree, int64_t folder) {
    bool same = M.diff_thread == thread && M.diff_root == root && M.diff_turn == turn && M.diff_tree == tree && M.diff_folder == folder;
    M.diff_thread = thread;
    M.diff_root = root;
    M.diff_project = project;
    M.diff_turn = turn;
    M.diff_tree = tree;
    M.diff_folder = folder;
    M.diff_first = false;
    if (!same) { M.diff_selected = -1; yb_replace(&M.diff_keep, NULL); }
    model_changes_point();   /* what is held of that list (the cache) shows at once; the core is asked again */
    ui_res_refresh((yc_rkey){ RK_CHANGES, folder ? folder : tree ? tree : turn ? thread : root, folder ? YC_TURN_FOLDER : turn, NULL });
    if (!tree && !folder) ui_res_refresh(ui_rkey(RK_REPOS, root));   /* the other repositories and the worktrees, with it (when the view uses them) */
}

void ui_load_changes(ui_thread *t, int turn) {
    if (t && turn >= 0) load_changes(t->id, t->root, t->project, turn, 0, 0);
    M.diff_first = t && turn > 0;
}

/* what a turn changed in another folder it worked in (a row of RK_TURNFOLDERS), 0 its own (plan 26 step 3b) */
void ui_load_turn_folder(ui_thread *t, int turn, int64_t row) {
    if (t && turn > 0) load_changes(t->id, t->root, t->project, turn, 0, row);
}

void ui_load_root_changes(int64_t root) {
    ui_project *p = model_root_project(root);
    if (root) load_changes(0, root, p ? p->id : 0, 0, 0, 0);
}

/* an attached worktree's, all since it began, in t's diff tab (plan 25) */
void ui_load_tree_changes(ui_thread *t, const ui_tree *w) {
    if (t && w) load_changes(t->id, w->root, t->project, YC_TURN_TREE, w->id, 0);
}

void ui_show_changes(ui_thread *t, int turn) {
    if (!t) return;
    M.sidebar_view = VIEW_GIT;
    M.sidebar_shown = true;
    ui_load_changes(t, turn);
}

/* ---- the request a thread waits on (EV_SUMMARY's copy): the thread list's row and the card in the
 * composer's place answer it the same way ---- */

int ui_ask_options(const ui_thread *t, ui_ask_option *out, int cap) {
    yyjson_doc *d = t->ask_options ? yyjson_read(t->ask_options, strlen(t->ask_options), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d), *o;
    size_t i, n;
    int k = 0;
    /* allow once first (else the first that is not a reject), a reject second, then the rest in order */
    for (int pass = 0; pass < 4 && cap > 0; pass++)
        yyjson_arr_foreach(arr, i, n, o) {
            const char *id = yyjson_get_str(yyjson_obj_get(o, "optionId")), *kind = yyjson_get_str(yyjson_obj_get(o, "kind"));
            const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
            if (!id || k == cap) continue;
            bool allow = kind && !strcmp(kind, "allow_once"), reject = kind && !strncmp(kind, "reject", 6), taken = false;
            for (int j = 0; j < k; j++) taken |= !strcmp(out[j].id, id);
            if (taken) continue;
            int role = pass == 0 ? (allow ? UI_ASK_ALLOW : -1) : pass == 1 ? (k == 0 && !reject ? UI_ASK_ALLOW : -1)
                     : pass == 2 ? (reject && (k == 0 || out[k - 1].role == UI_ASK_ALLOW) ? UI_ASK_REJECT : -1) : UI_ASK_OTHER;
            if (role < 0) continue;
            yb_snprintf(out[k].id, sizeof out[k].id, "%s", id);
            yb_snprintf(out[k].name, sizeof out[k].name, "%s", name ? yc_tr_core_rot(name) : id);
            out[k++].role = role;
            if (pass < 3) break;   /* one allow, one reject */
        }
    yyjson_doc_free(d);
    return k;
}

void ui_ask_answer(ui_thread *t, const char *option) {
    if (t->ask_seq) ui_cmd(CMD_PERMISSION, 0, t->id, option, NULL, 0, t->ask_seq);
}

bool ui_ask_is_form(const ui_thread *t) {
    static const char head[] = "{\"" YC_QUESTIONS_KEY "\"";
    return t->ask_detail && !strncmp(t->ask_detail, head, sizeof head - 1);
}

bool ui_ask_is_srv(const ui_thread *t) { return yc_srvask_is(t->ask_detail); }

char *ui_ask_words(const ui_thread *t) {
    if (ui_ask_is_form(t)) return NULL;   /* questions: the first one's text (the title) */
    char *srv = yc_srvask_text(t->ask_detail), *own = srv ? NULL : ui_own_ask_words(t);
    return srv ? srv : own ? own : yb_strdup(t->ask_detail);
}

void ui_ask_said(const char *title, char *out, size_t cap) {
    ya_mcp_name mcp;
    if (title && ya_mcp_name_of(title, &mcp)) yb_snprintf(out, cap, "%.*s \xc2\xb7 %.*s%s", (int)mcp.server_n, mcp.server, (int)mcp.tool_n, mcp.tool, mcp.rest);
    else yb_snprintf(out, cap, "%s", title ? yc_tr_core_rot(title) : "");
}

void ui_ask_title(const ui_thread *t, char *out, size_t cap) {
    if (!ui_own_ask_short(t, out, cap)) ui_ask_said(t->ask_title, out, cap);
}

/* the title says all of it: allowed from a row or a notification. A server's with more lines, or cut, is read in the card;
 * so is a call of ycode's own tools that does something (what is said to another conversation, where work goes) */
bool ui_ask_whole(const ui_thread *t) {
    size_t n = t->ask_title ? strlen(t->ask_title) : 0;
    char words[8];
    if (ui_own_ask_short(t, words, sizeof words)) return ui_own_ask_plain(t);
    return !ui_ask_is_srv(t) || (n > 3 && strcmp(t->ask_title + n - 3, "\xe2\x80\xa6"));
}

/* the threads panel at the sidebar's foot: shown (with the sidebar), or put away */
void ui_toggle_threads(void) {
    if (M.sidebar_shown && M.threads_open) M.threads_open = false;
    else { M.sidebar_shown = true; M.threads_open = true; }
}

void ui_toggle_changes(ui_thread *t) {
    if (M.sidebar_shown && M.sidebar_view == VIEW_GIT) M.sidebar_view = VIEW_FILES;
    else ui_show_changes(t, 0);
}

/* the terminals: A's card under the content, C's tab of the panel beside the page (the root's, as
 * the panel's other state) */
bool ui_term_shown(void) { return ui_term_in_panel() ? M.panel_open && M.panel_term : M.term_open; }

void ui_term_show(bool on) {
    if (!ui_term_in_panel()) { M.term_open = on; return; }   /* A, or C with the terminal at the bottom */
    if (on) { M.panel_open = M.panel_term = M.panel_term_tab = true; return; }
    if (!M.panel_term) return;
    /* hidden: its tab goes (the shells go on: the root's); with nothing else in the panel, it closes too */
    M.panel_term = M.panel_term_tab = false;
    ui_tab *a = ui_tab_active();
    if (!M.panel_view && !(a && a->kind != TAB_THREAD && a->kind != TAB_DRAFT)) { M.panel_open = false; M.panel_max = false; }
}

void ui_toggle_terminal(int64_t root) {
    ui_term_show(!ui_term_shown());
    if (ui_term_shown() && root) ui_term_panel_focus(root);
}

/* whose terminals show: the folder the window is on (C: the page's; A: the front tab's, which is the same) */
int64_t ui_term_root(void) {
    if (ui_desk_shown()) return YC_ROOT_HOME;   /* plan 19: the remote desktop's page: that machine's home folder, no project's */
    ui_tab *tab = ui_tab_active();
    if (!ui_lay()->thread_page && tab && tab->root) return tab->root;
    return model_current_root();
}

void ui_test_remove_ok(void) { if (D.remove_open) ui_cmd(CMD_REMOVE_PROJECT, D.remove_project, 0, NULL, NULL, 0, 0); D.remove_open = false; }   /* self test */

bool ui_project_dialog_open(void) { return D.remove_open || D.label_open || ui_space_dialog_open() || ui_intro_dialog_open() || ui_group_dialog_open(); }

void ui_confirm_remove_project(int64_t project) {
    D.remove_project = project;
    D.remove_open = true;
}

/* Back to after `turn`: the message that started the next one returns to the composer (its files with it,
 * an unsent draft kept above it), to edit and send again; keep_files leaves the files as they are. */
/* G44: the threads `t` started that are still working (at most cap, into out); their count */
int ui_started_running(const ui_thread *t, ui_thread **out, int cap) {
    int n = 0;
    for (int i = 0; t && i < M.nthreads; i++)
        if (M.threads[i]->origin == t->id && ui_thread_busy(M.threads[i])) { if (n < cap && out) out[n] = M.threads[i]; n++; }
    return n;
}

/* the Stop button: at once, unless threads it started still work: then asked, them listed, "stop them too" ticked */
void ui_stop_thread(ui_thread *t) {
    if (!t) return;
    if (!ui_started_running(t, NULL, 0)) { ui_cmd(CMD_CANCEL, 0, t->id, NULL, NULL, 0, 0); return; }
    D.stop_thread = t->id;
    D.stop_children = true;
    D.stop_open = true;
}

void ui_stop_children(const ui_thread *t) {   /* G44: the threads it started that work, stopped */
    ui_thread *kids[64];
    int n = ui_started_running(t, kids, 64);
    for (int i = 0; i < n && i < 64; i++) ui_cmd(CMD_CANCEL, 0, kids[i]->id, NULL, NULL, 0, 0);
}

void ui_revert_test_info(int *since, bool *files) { *since = D.revert_since; *files = D.revert_files_offered; }   /* self test (A11) */
void ui_revert_test_close(void) { D.revert_open = false; }

bool ui_test_stop_dialog(bool answer) {   /* self test: the stop dialog open; answered (them too or not) */
    if (!D.stop_open) return false;
    ui_thread *t = model_thread(D.stop_thread);
    if (t) { ui_cmd(CMD_CANCEL, 0, t->id, NULL, NULL, 0, 0); if (answer) ui_stop_children(t); }
    D.stop_open = false;
    return true;
}

/* the started threads still working, a line each (in a box that scrolls past a few) */
void ui_started_list(cui_ctx *ui, const ui_thread *t) {
    ui_thread *kids[64];
    int n = ui_started_running(t, kids, 64);
    cui_scroll_info si = cui_scroll_get(ui, "started-list");
    float h = si.content_h > 0 && si.content_h < 160 ? si.content_h : 160;
    cui_scroll(ui, .id = "started-list", .width = CUI_FILL, .height = CUI_PX(h)) {
        cui_column(ui, .width = CUI_FILL, .gap = 4, .pad_left = KIT_CHILD_INDENT) {
            for (int i = 0; i < n && i < 64; i++) {
                cui_push_id_int(ui, (int)kids[i]->id);
                kit_text(ui, kids[i]->title ? kids[i]->title : "", .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
                cui_pop_id(ui);
            }
        }
    }
}

/* how the thread can go back to after `turn`: the agent rewinding itself, or a new session (G28); 0 not */
int ui_revert_kind(const ui_thread *t, int turn) {
    if (!t || turn < 0) return 0;
    if (t->can_revert && (!t->handoff_turn || turn > t->handoff_turn)) return YC_REVERT_NATIVE;   /* as the core's cmd_revert */
    return t->can_restart ? YC_REVERT_FRESH : 0;
}

void ui_revert(ui_thread *t, int turn, bool keep_files) {
    int kind = ui_revert_kind(t, turn);
    if (!kind) return;   /* it cannot go back: nothing changes (the button is not offered) */
    int users = 0;
    for (int i = 0; i < t->nitems; i++) {
        const ui_item *it = &t->items[i];
        if (it->kind != IT_USER || ++users != turn + 1) continue;
        if (it->loaded && it->text.p) {
            char *was = yb_strdup(ui_draft(t));
            yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s%s%s", was, was[0] ? "\n\n" : "", it->text.p);
            free(was);
            if (!ui_msgcard_is(it)) ui_composer_attach_json(t, it->input);   /* (J60: a message's cards are not its files) */
            t->want_focus = true;
        }
        break;
    }
    ui_cmd(CMD_REVERT, 0, t->id, NULL, NULL, turn, (keep_files ? 1 : 0) | (kind == YC_REVERT_FRESH ? 2 : 0));
}

void ui_confirm_revert(ui_thread *t, int turn) {
    D.revert_thread = t->id;
    D.revert_turn = turn;
    D.revert_fresh = ui_revert_kind(t, turn) == YC_REVERT_FRESH;
    D.revert_open = true;
    ui_turns_back_asked(t, turn);
}

/* a project's Dock tile named (12-10): what it shows in place of its initials, YC_TILE_LABEL characters at most */
void ui_start_tile_label(int64_t project) {
    const ui_project *p = model_project(project);
    if (!p) return;
    D.label_project = project;
    yb_snprintf(D.label_buf, sizeof D.label_buf, "%s", p->label ? p->label : "");
    D.label_open = true;
}

static int utf8_chars(const char *s) {
    int n = 0;
    for (; *s; s++) n += ((unsigned char)*s & 0xc0) != 0x80;
    return n;
}

void ui_start_rename(ui_thread *t) {
    D.rename_thread = t->id;
    yb_snprintf(D.rename_buf, sizeof D.rename_buf, "%s", t->title ? t->title : "");
    D.rename_open = true;
}

static void trust_add(void) {   /* the folder trusted: added */
    yc_msg *am = yc_msg_new(CMD_ADD_PROJECT);
    am->s1 = yb_strdup(D.trust_path);
    am->ver = ui_spaces_on() && ui_space_get(D.trust_space) ? (uint64_t)D.trust_space : 0;
    yc_core_send(am);
    if (!D.trust_import.file) { yb_snprintf(adding.path, sizeof adding.path, "%s", D.trust_path); adding.at = yb_now(); }   /* (switched to when it comes) */
    if (D.trust_import.file) ui_import_send(D.trust_import.file, D.trust_import.agent, D.trust_path, D.trust_import.session);   /* after it, in order */
    D.trust_open = false;
}
void ui_test_trust_ok(void) { trust_add(); }

void ui_dialogs(cui_ctx *ui) {
    ui_space_dialogs(ui);
    ui_intro_dialog(ui);
    ui_group_dialog(ui);
    ui_group_commit_dialog(ui);
    /* Agents run hooks, MCP servers and commands from the project's own config
     * (for example .claude/settings.json) without asking, so a folder is
     * trusted once, when it is added. */
    kit_dialog(ui, TR(dialog_trust_title), &D.trust_open, .description = TR(dialog_trust_desc)) {
        kit_text(ui, D.trust_path, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        if (ui_spaces_on()) ui_space_field(ui, "trust-space", &D.trust_space);   /* batch 23: into which space; the one most beside it are in */
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.trust_open = false;
            if (kit_button(ui, "Trust and add", TR(dialog_trust_ok), KIT_BUTTON_PRIMARY, true)) {
                trust_add();
            }
        }
    }
    const ui_project *rp = D.remove_open ? model_project(D.remove_project) : NULL;
    D.remove_group = D.remove_open ? rp && rp->group : D.remove_group;   /* (kept while it closes) */
    kit_dialog(ui, D.remove_group ? TR(group_delete_title) : TR(dialog_remove_project_title), &D.remove_open,
               .description = D.remove_group ? TR(group_delete_desc) : TR(dialog_remove_project_desc)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.remove_open = false;
            if (kit_button(ui, "Remove", D.remove_group ? TR(group_delete) : TR(common_remove), KIT_BUTTON_DANGER, true)) {
                ui_cmd(CMD_REMOVE_PROJECT, D.remove_project, 0, NULL, NULL, 0, 0);
                D.remove_open = false;
            }
        }
    }
    kit_dialog(ui, D.discard_untracked ? TR(dialog_trash_title) : TR(dialog_discard_title), &D.discard_open,
               .description = D.discard_untracked ? TR(dialog_trash_desc) : TR(dialog_discard_desc)) {
        kit_text(ui, D.discard_path, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.discard_open = false;
            if (kit_button(ui, D.discard_untracked ? "Move to Trash" : "Discard", D.discard_untracked ? TR(common_trash) : TR(common_discard), KIT_BUTTON_DANGER, true)) {
                if (D.discard_untracked) ui_cmd(CMD_FILE_OP, 0, D.discard_root, D.discard_path, NULL, FILE_OP_TRASH, 0);
                else ui_cmd(CMD_GIT_DISCARD, 0, D.discard_root, D.discard_path, NULL, 0, 0);
                D.discard_open = false;
            }
        }
    }
    kit_dialog(ui, TR(dialog_rename_thread), &D.rename_open) {
        int f = kit_input(ui, "name", D.rename_buf, sizeof D.rename_buf, .framed = true, .autofocus = true);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.rename_open = false;
            if (kit_button(ui, "Rename", TR(common_rename), KIT_BUTTON_PRIMARY, true) || (f & CUI_SUBMITTED)) {
                ui_cmd(CMD_RENAME_THREAD, 0, D.rename_thread, D.rename_buf, NULL, 0, 0);
                D.rename_open = false;
            }
        }
    }
    kit_dialog(ui, TR(dock_label_title), &D.label_open, .description = TR(dock_label_desc)) {
        int f = kit_input(ui, "tile-label", D.label_buf, sizeof D.label_buf, .framed = true, .autofocus = true);
        int chars = utf8_chars(D.label_buf);
        bool ok = chars > 0 && chars <= YC_TILE_LABEL;
        kit_dialog_footer(ui) {
            const ui_project *lp = model_project(D.label_project);
            if (lp && lp->label && kit_button(ui, "Initials", TR(dock_label_clear), KIT_BUTTON_GHOST, true)) {
                ui_cmd(CMD_PROJECT_ICON, D.label_project, 0, "-", NULL, 0, 0);
                D.label_open = false;
            }
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.label_open = false;
            if ((kit_button(ui, "Save", TR(common_rename), KIT_BUTTON_PRIMARY, ok) || (f & CUI_SUBMITTED)) && ok) {
                char v[sizeof D.label_buf + 1];
                yb_snprintf(v, sizeof v, "=%s", D.label_buf);
                ui_cmd(CMD_PROJECT_ICON, D.label_project, 0, v, NULL, 0, 0);
                D.label_open = false;
            }
        }
    }
    char quit_desc[200];
    TRF(quit_desc, sizeof quit_desc, dialog_quit_all_desc, TN("n", D.quit_running));
    kit_dialog(ui, TR(dialog_quit_all_title), &D.quit_open, .description = quit_desc) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.quit_open = false;
            if (kit_button(ui, "Quit", TR(dialog_quit_all_ok), KIT_BUTTON_DANGER, true)) { D.quit_open = false; M.quit_all = true; }
        }
    }
    kit_dialog(ui, TR(dialog_stop_title), &D.stop_open, .description = TR(dialog_stop_desc)) {
        ui_thread *st = model_thread(D.stop_thread);
        if (!st || !ui_started_running(st, NULL, 0)) {   /* they ended meanwhile: the stop as asked */
            if (st) ui_cmd(CMD_CANCEL, 0, st->id, NULL, NULL, 0, 0);
            D.stop_open = false;
        } else {
            ui_started_list(ui, st);
            kit_checkbox(ui, "stop-kids", TR(dialog_stop_children), &D.stop_children);
            kit_dialog_footer(ui) {
                if (kit_button(ui, "stop-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.stop_open = false;
                if (kit_button(ui, "stop-ok", TR(dialog_stop_ok), KIT_BUTTON_DANGER, true)) {
                    ui_cmd(CMD_CANCEL, 0, st->id, NULL, NULL, 0, 0);
                    if (D.stop_children) ui_stop_children(st);
                    D.stop_open = false;
                }
            }
        }
    }
    /* A11: a folder shared with other threads: the files changed since this thread's last turn said (the files go back
     * only if asked: "Keep the files" first), and none put back while another thread there runs. Its own worktree: as before */
    ui_thread *rt = D.revert_open ? model_thread(D.revert_thread) : NULL;
    bool own_tree = rt && rt->worktree && rt->wt_state == YC_WT_READY;
    int since = 0;
    bool other_runs = false;
    if (rt && !own_tree) {
        const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTCHG, rt->id, 1, NULL }, YC_PRIO_VISIBLE);
        for (const char *p = r->blob; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) if (*p != '\n') since++;
        for (int i = 0; i < M.nthreads; i++)
            if (M.threads[i] != rt && M.threads[i]->root == rt->root && ui_thread_busy(M.threads[i])) other_runs = true;
    }
    D.revert_since = since;
    D.revert_files_offered = !other_runs;
    const char *rdesc = D.revert_fresh ? (D.revert_turn ? TR(dialog_revert_fresh_desc_turn) : TR(dialog_revert_fresh_desc_start))
                                       : D.revert_turn ? TR(dialog_revert_desc_turn) : TR(dialog_revert_desc_start);
    kit_dialog(ui, TR(dialog_revert_title), &D.revert_open, .description = rdesc) {
        if (other_runs) kit_alert(ui, TR(dialog_revert_other_runs), NULL, KIT_TONE_WARNING);
        /* its background tasks: going back ends the agent's process when it is a new session, or Claude Code's own
         * rewind (a restart at that turn; Codex rewinds in its running process) */
        const ui_agent *ag = rt && rt->agent ? model_agent(rt->agent) : NULL;
        if (rt && rt->nbg && (D.revert_fresh || (ag && ag->driver && !strcmp(ag->driver, "claude")))) {
            char w[200];
            TRF(w, sizeof w, dialog_revert_background, TN("n", rt->nbg));
            kit_alert(ui, w, NULL, KIT_TONE_WARNING);
        }
        else if (since) { char w[200]; TRF(w, sizeof w, dialog_revert_since, TN("n", since)); kit_alert(ui, w, NULL, KIT_TONE_WARNING); }
        if (rt && model_trees_there(rt)) {   /* plan 25: the worktrees its agent made */
            char names[300], w[400];
            ui_tree_names(rt, names, sizeof names);
            TRF(w, sizeof w, tree_reverted_how, TS("names", names));
            kit_text(ui, w, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        }
        if (rt) ui_turns_back_list(ui, rt, D.revert_turn);   /* plan 26 step 3b: the other folders its turns changed */
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) D.revert_open = false;
            bool keep = kit_button(ui, "Keep", TR(dialog_revert_keep), since || other_runs ? KIT_BUTTON_PRIMARY : KIT_BUTTON_NEUTRAL, true);
            if ((!other_runs && kit_button(ui, "Revert", TR(dialog_revert_ok), KIT_BUTTON_DANGER, true)) || keep) {
                ui_revert(model_thread(D.revert_thread), D.revert_turn, keep);
                D.revert_open = false;
            }
        }
    }
}

/* lint step 3: the review's new problems (yc_review_list's lines) worded, one a line: "path:line: what  `code`" */
static void review_problem_lines(const char *list, yb_buf *b, bool code) {
    for (const char *p = list; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        char row[512];
        yb_snprintf(row, sizeof row, "%.*s", (int)(n < sizeof row - 1 ? n : sizeof row - 1), p);
        char *f[6] = { 0 };
        int k = 0;
        for (char *q = row; k < 6 && q;) { f[k++] = q; char *tab = k < 6 ? strchr(q, '\t') : NULL; if (tab) { *tab = 0; q = tab + 1; } else q = NULL; }
        if (k == 6) {
            yb_problem pr;
            memset(&pr, 0, sizeof pr);
            pr.line = (uint32_t)strtoul(f[1], NULL, 10);
            pr.rule = (uint8_t)atoi(f[2]);
            pr.level = (uint8_t)atoi(f[3]);
            yb_snprintf(pr.arg, sizeof pr.arg, "%s", f[4]);
            char *line = code && f[5][0] ? yb_printf("- %s:%u: %s  `%s`\n", f[0], pr.line + 1, kit_editor_problem_text(&pr), f[5])
                                         : yb_printf("%s:%u: %s\n", f[0], pr.line + 1, kit_editor_problem_text(&pr));
            yb_buf_puts(b, line);
            free(line);
        }
        p = nl ? nl + 1 : NULL;
    }
}

const char *ui_review_problems_text(const char *list) {   /* for a tooltip: one a line (rotating: until the next frame) */
    static char *last;
    yb_buf b = { 0 };
    review_problem_lines(list, &b, false);
    free(last);
    last = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return last;
}

/* "Let the agent fix": the problems the turn brought, as a message in the thread's composer; not sent */
void ui_review_fix(ui_thread *t) {
    if (!t || !t->review_list) return;
    yb_buf b = { 0 };
    char *head = yb_printf("%s%s\n", ui_draft(t)[0] ? "\n\n" : "", TR(git_review_fix_head));
    yb_buf_puts(&b, head);
    free(head);
    review_problem_lines(t->review_list, &b, true);
    if (t->review.problems > YC_REVIEW_LIST_MAX) { char *more = yb_printf("%s\n", TRS(editor_fix_more, TN("n", t->review.problems - YC_REVIEW_LIST_MAX))); yb_buf_puts(&b, more); free(more); }
    size_t used = strlen(ui_draft(t));
    if (used + b.len < UI_DRAFT_CAP) memcpy(ui_draft(t) + used, b.p, b.len + 1);
    yb_buf_free(&b);
    ui_select_thread(t->id);
    t->want_focus = true;
}

/* F9: the conversation as Markdown, where the save dialog says (the core writes it, its items read first if they are
 * not in memory); the file's name from its title */
static void export_picked(const char *path, int64_t thread, int64_t b) { (void)b; ui_cmd(CMD_EXPORT_THREAD, 0, thread, path, NULL, 0, 0); }   /* (the core writes it) */

void ui_export_thread(ui_thread *t) {
    if (!t || t->id <= 0) return;
    char name[96];
    yb_snprintf(name, sizeof name, "%.80s", t->title && *t->title ? t->title : "conversation");
    for (char *c = name; *c; c++) if (*c == '/' || *c == '\\' || *c == ':' || *c == '*' || *c == '?' || *c == '"' || *c == '<' || *c == '>' || *c == '|') *c = '-';
    char def[112], path[4096];
    yb_snprintf(def, sizeof def, "%s.md", name);
    (void)path;
    ui_pick(&(ui_pick_opts){ .kind = UI_PICK_SAVE, .title = TR(cmd_export), .filter_name = "Markdown", .filter = "md", .name = def, .a = t->id },
            export_picked);
}
