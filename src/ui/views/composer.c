/* The composer: the message box with attached files and @ file mentions,
 * then the agent and its config options (mode, model, ...) as pickers.
 * The agent can change until the first message. */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include "ui/look/brandicons.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define MENTION_MAX 8

/* ---- attachments ---- */

#define ATTACH_MAX 16   /* a message's files; one more (dropped, picked, pasted) is refused with a note */

static void attach(ui_thread *t, const char *path) {
    for (int i = 0; i < t->nattach; i++) if (!strcmp(t->attach[i], path)) return;
    if (t->nattach >= ATTACH_MAX) { yc_replace(&M.toast_text, TR(composer_attach_full)); M.toast_tone = 2; return; }
    t->attach = realloc(t->attach, sizeof(char *) * (size_t)(t->nattach + 1));
    t->attach[t->nattach++] = yc_strdup(path);
}

static void detach(ui_thread *t, int i) {
    if (i < 0 || i >= t->nattach) return;
    free(t->attach[i]);
    memmove(&t->attach[i], &t->attach[i + 1], sizeof(char *) * (size_t)(t->nattach - i - 1));
    t->nattach--;
}

static char *attachments_json(ui_thread *t) {
    if (!t->nattach) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < t->nattach; i++) yyjson_mut_arr_add_strcpy(d, arr, t->attach[i]);
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

/* ---- pasted pictures and files (research/ycode-对话页优化设计.html 10) ----
 * Paste in the text (CUI_COMPOSER_PASTE): files copied in a file manager are attached by path, as
 * dropped ones; a picture's PNG goes to the core (the UI writes no file, R1), which keeps it in the
 * data folder and answers with its path (EV_ATTACHED), attached then to the composer that asked:
 * its thread, or for a draft its project's. The clipboard's text goes in as always. */
#define PASTES 8   /* pictures on their way at once; past them the oldest's answer is not waited for */
static struct { int seq; int64_t thread, project; } pastes[PASTES];
static int npastes, paste_seq;

static void paste_png(ui_thread *t, unsigned char *png, size_t n);

static void paste(ui_thread *t) {
    char *files = cui_app_clipboard_files(NULL);
    if (files) {
        for (char *line = files, *end; *line; line = end + 1) {
            if (!(end = strchr(line, '\n'))) break;
            *end = 0;
            if (*line) attach(t, line);
        }
        free(files);
        return;
    }
    size_t n = 0;
    unsigned char *png = cui_app_clipboard_image(NULL, YC_ATTACH_MAX, &n);   /* NULL: none, or over the ceiling */
    if (png) paste_png(t, png, n);
}

/* self test: a picture pasted as from the clipboard (png: malloc'd, handed over) */
void ui_composer_test_paste_png(ui_thread *t, unsigned char *png, size_t n) { paste_png(t, png, n); }

static void paste_png(ui_thread *t, unsigned char *png, size_t n) {
    if (npastes == PASTES) { memmove(&pastes[0], &pastes[1], sizeof pastes[0] * (PASTES - 1)); npastes--; }
    pastes[npastes].seq = ++paste_seq;
    pastes[npastes].thread = t->id;
    pastes[npastes++].project = t->project;
    ui_cmd_blob(CMD_ATTACH_IMAGE, t->project, t->id, paste_seq, (char *)png, n);   /* handed over: the message frees it */
}

void ui_composer_attached(int64_t thread, int64_t project, int seq, const char *path, const char *error) {
    int k = 0;
    while (k < npastes && pastes[k].seq != seq) k++;
    if (k == npastes) return;   /* not this window's, or given up on */
    memmove(&pastes[k], &pastes[k + 1], sizeof pastes[0] * (size_t)(npastes - k - 1));
    npastes--;
    if (!path) { if (error) { yc_replace(&M.toast_text, error); M.toast_tone = 2; } return; }
    ui_thread *t = thread > 0 ? model_thread(thread) : model_draft(project, false);
    if (t) attach(t, path);
}

static void take_dropped_files(cui_ctx *ui, ui_thread *t) {
    int n = cui_dropped_file_count(ui);
    for (int i = 0; i < n; i++) attach(t, cui_dropped_file(ui, i));
}

/* ---- @ mentions ---- */

/* the "@query" being typed at the end of the draft, or NULL */
static char *mention_query(const char *draft, size_t *at) {
    size_t n = strlen(draft);
    size_t i = n;
    while (i > 0 && draft[i - 1] != '@' && draft[i - 1] != ' ' && draft[i - 1] != '\n') i--;
    if (i == 0 || draft[i - 1] != '@') return NULL;
    if (i >= 2 && draft[i - 2] != ' ' && draft[i - 2] != '\n') return NULL;   /* an e-mail address, not a mention */
    *at = i - 1;
    return yc_strdup(draft + i);
}

/* subsequence match; lower is better, -1 when it does not match */
static int match_score(const char *path, const char *q) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!*q) return (int)strlen(path);
    if (!strncmp(base, q, strlen(q))) return (int)strlen(path);   /* a file name prefix ranks first */
    const char *p = path;
    int gaps = 0;
    for (const char *c = q; *c; c++) {
        const char *f = strchr(p, *c);
        if (!f) return -1;
        gaps += (int)(f - p);
        p = f + 1;
    }
    return 100000 + gaps * 4 + (int)strlen(path);
}

static void mention_menu(cui_ctx *ui, ui_thread *t) {
    size_t at = 0;
    char *q = mention_query(t->draft, &at);
    if (!q) return;
    const ui_paths *ix = model_file_index(t->root, YC_PRIO_VISIBLE, NULL);   /* the folder's files, while @ is typed */
    int best[MENTION_MAX], score[MENTION_MAX], n = 0;
    for (int i = 0; ix && i < ix->n; i++) {
        int s = match_score(ix->p[i], q);
        if (s < 0) continue;
        /* keep the best MENTION_MAX, sorted */
        int k;
        if (n < MENTION_MAX) k = n++;
        else if (s < score[MENTION_MAX - 1]) k = MENTION_MAX - 1;
        else continue;
        while (k > 0 && score[k - 1] > s) { best[k] = best[k - 1]; score[k] = score[k - 1]; k--; }
        best[k] = i;
        score[k] = s;
    }
    if (n) {
        kit_list_card(ui) {
            for (int k = 0; k < n; k++) {
                const char *path = ix->p[best[k]];
                cui_push_id_int(ui, k);
                if (kit_list_item(ui, path, CUI_ICON_FILE, "mentions")) {
                    t->draft[at] = 0;
                    snprintf(t->draft + at, sizeof t->draft - at, "@%s ", path);
                }
                cui_pop_id(ui);
            }
        }
    }
    free(q);
}

/* ---- pickers: in the composer's bottom row, menus with the choice as their label (Winc's popup menus) ---- */

static void paint_agent_mark(cui_ctx *ui, cui_rect r, void *user) {
    ui_icon_brand(ui, (const char *)user, r.x, r.y + (r.h - 14) / 2, 14, ui_c(ui_pal()->text_muted));
}

static void agent_picker(cui_ctx *ui, ui_thread *t);

/* the agent's mark beside its picker, when it has one (look/brandicons.h) */
static void agent_mark(cui_ctx *ui, const char *agent) {
    char id[48];
    snprintf(id, sizeof id, "%s", agent ? agent : "");
    if (!id[0] || !yc_brand_for(id)) return;
    ui_painted(ui, "agent-mark", CUI_PX(14), CUI_PX(22), paint_agent_mark, id, sizeof id);
}

static void agent_picker(cui_ctx *ui, ui_thread *t) {
    bool started = t->turn_count > 0;   /* the core's count: its items may not be here yet */
    for (int i = 0; i < t->nitems && !started; i++) started = t->items[i].kind == IT_USER;
    const ui_agent *cur = t->agent ? model_agent(t->agent) : NULL;
    const char *label = cur ? cur->name : TR(common_no_agent);
    const ui_res *catalog = ui_res_peek(ui_rkey(RK_AGENTS, 0));
    if (!cur && (!catalog || catalog->state == RS_IDLE || catalog->state == RS_LOADING)) {   /* the catalog not here yet: a placeholder, not "No agent" */
        static double since;
        if (!since) since = cui_time(ui);
        kit_skeleton_box(ui, "agent-wait", CUI_PX(84), CUI_PX(22), KIT_SKELETON_TEXT, 22, KIT_AT_ONCE(since));
        return;
    }
    if (started) {   /* a thread keeps its agent */
        kit_text(ui, label, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
        return;
    }
    kit_dropdown(ui, "agent-picker", .label = label, .placement = CUI_PLACE_TOP_START, .width = 240) {
        kit_menu_label(ui, TR(common_agent));
        int shown = 0;
        for (int i = 0; i < M.nagents; i++) {
            if (!M.agents[i].available) continue;
            shown++;
            cui_push_id_int(ui, i);
            if (kit_menu_item(ui, M.agents[i].name, .checked = cur == &M.agents[i], .shortcut = M.agents[i].detail))
            {
                if (t->is_draft) yc_replace(&t->agent, M.agents[i].id);   /* a draft's: the thread is made with it */
                else ui_cmd(CMD_SET_AGENT, 0, t->id, M.agents[i].id, NULL, 0, 0);
            }
            cui_pop_id(ui);
        }
        if (!shown) kit_menu_item(ui, TR(composer_no_agent_found), .disabled = true);
    }
}

static char model_label[160];   /* self test: the model button's label as last built */
const char *ui_composer_test_model_label(void) { return model_label; }

static ui_config *config_of(ui_thread *t, const char *category) {
    for (int c = 0; c < t->nconfigs; c++)
        if (t->configs[c].category && !strcmp(t->configs[c].category, category) && t->configs[c].nchoices) return &t->configs[c];
    return NULL;
}

static const char *choice_name(const ui_config *cf, int k) {   /* the drivers' names are ids */
    return yc_tr_core_rot(k >= 0 && k < cf->nchoices && cf->names[k] ? cf->names[k] : cf->name ? cf->name : "");
}

/* one choice picked: the read model at once (the driver's answer confirms it), the core told */
static void pick(ui_thread *t, ui_config *cf, int k) {
    if (k == cf->selected || k < 0 || k >= cf->nchoices) return;
    cf->selected = k;
    if (t->is_draft) { yc_replace(&cf->current, cf->choices[k].value); return; }   /* no session: it goes with the first message */
    ui_cmd(CMD_SET_CONFIG, 0, t->id, cf->id, cf->choices[k].value, 0, 0);
}

/* a draft's options: its agent's, as a session of it reported them last (RK_AGENTOPTS); none until one has */
static void draft_options(ui_thread *d) {
    if (!d->is_draft || !d->agent) return;
    const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, d->agent }, YC_PRIO_VISIBLE);
    bool other = !d->opts_agent || strcmp(d->opts_agent, d->agent);
    if (other && d->nconfigs) model_draft_configs(d, "[]");   /* another agent: its own options, not the last one's */
    if (other) { yc_replace(&d->opts_agent, d->agent); d->opts_ver = 0; }
    if (r && r->state == RS_READY && r->blob && r->ver != d->opts_ver) { model_draft_configs(d, r->blob); d->opts_ver = r->ver; }
}

static void choices_menu(ui_thread *t, ui_config *cf, cui_ctx *ui) {
    kit_menu_label(ui, cf->name ? yc_tr_core_rot(cf->name) : "");
    cui_push_id(ui, cf->id);
    for (int k = 0; k < cf->nchoices; k++) {
        cui_push_id_int(ui, k);
        if (kit_menu_item(ui, choice_name(cf, k), .checked = k == cf->selected)) pick(t, cf, k);
        cui_pop_id(ui);
    }
    cui_pop_id(ui);
}

/* self test: a choice made as its menu item or the bolt would */
void ui_composer_test_pick(ui_thread *t, const char *category, int k) {
    ui_config *cf = config_of(t, category);
    if (cf) pick(t, cf, k);
}

/* The agent's options, as it reports them (configOptions, research/ycode-对话页优化设计.html 2): the
 * mode and any other its own picker; the model and its thinking level one button, "Opus · High",
 * opening the models and then the levels; the speed a bolt to switch on its faster tier (the
 * agent's words on what that costs in its tip). Only what this session reported is shown. */
static void config_pickers(cui_ctx *ui, ui_thread *t) {
    ui_config *model = config_of(t, "model"), *level = config_of(t, "thought_level"), *speed = config_of(t, "_speed");
    for (int c = 0; c < t->nconfigs; c++) {
        ui_config *cf = &t->configs[c];
        if (!cf->nchoices || cf == model || cf == level || cf == speed) continue;
        cui_push_id(ui, cf->id);
        const char *label = choice_name(cf, cf->selected < 0 ? 0 : cf->selected);
        kit_dropdown(ui, "config-picker", .label = label, .placement = CUI_PLACE_TOP_START, .width = 260) { choices_menu(t, cf, ui); }
        cui_pop_id(ui);
    }
    if (model || level) {
        char label[160];
        const char *mn = model ? choice_name(model, model->selected < 0 ? 0 : model->selected) : NULL;
        const char *ln = level && level->selected >= 0 ? choice_name(level, level->selected) : NULL;
        snprintf(label, sizeof label, "%s%s%s", mn ? mn : "", mn && ln ? " \xc2\xb7 " : "", ln ? ln : "");
        snprintf(model_label, sizeof model_label, "%s", label);
        kit_dropdown(ui, "model-picker", .label = label, .placement = CUI_PLACE_TOP_START, .width = 280) {
            if (model) choices_menu(t, model, ui);
            if (model && level) kit_menu_separator(ui);
            if (level) choices_menu(t, level, ui);
        }
    }
    if (speed && speed->nchoices >= 2) {   /* standard first, the faster tier after it */
        bool fast = speed->selected > 0;
        int other = fast ? 0 : 1;
        char tip[256];
        const ui_choice *f = &speed->choices[1];
        snprintf(tip, sizeof tip, "%s%s%s", yc_tr_core_rot(f->name ? f->name : ""), f->description ? " \xc2\xb7 " : "", f->description ? f->description : "");
        if (ui_icon_toggle(ui, "speed", ICON_FAST, UI_BUTTON_SMALL, tip, fast)) pick(t, speed, other);
    }
}

static void composer_tools(cui_ctx *ui, void *user) {
    ui_thread *t = user;
    draft_options(t);
    agent_mark(ui, t->agent);
    agent_picker(ui, t);
    config_pickers(ui, t);
    if (t->worktree) kit_text(ui, "worktree", .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    if (t->is_draft && ui_icon_toggle(ui, "draft-worktree", ICON_WORKTREE, UI_BUTTON_SMALL, TR(sidebar_new_worktree), t->draft_worktree))
        t->draft_worktree = !t->draft_worktree;   /* the thread it becomes gets a worktree of its own */
}

/* ---- the composer ---- */

static void send(ui_thread *t) {
    char *files = attachments_json(t);
    if (t->is_draft) {   /* its first message: the thread is made with it, and the draft goes */
        ui_send_draft(t, files);
        free(files);
        return;
    }
    ui_cmd(CMD_PROMPT, 0, t->id, t->draft, files, 0, 0);
    free(files);
    t->draft[0] = 0;
    while (t->nattach) detach(t, 0);
    t->at_bottom = true;
}

void ui_composer_test_send(ui_thread *t) { send(t); }   /* self test: as the send button */

void ui_composer(cui_ctx *ui, ui_thread *t) {
    bool busy = ui_thread_busy(t);
    take_dropped_files(ui, t);
    mention_menu(ui, t);
    const char *names[32];
    int nn = t->nattach < 32 ? t->nattach : 32, removed = -1;
    for (int i = 0; i < nn; i++) names[i] = yc_basename(t->attach[i]);
    /* Winc's input bar (design 6): group_bg, radius 10, no shadow; it grows to 40 % of the pane */
    const yc_palette *p = ui_pal();
    int max_lines = t->view_h > 0 ? (int)(t->view_h * 0.4f / (UI_FONT * 1.5f)) : 12;
    if (max_lines < 3) max_lines = 3;
    int ev = cui_chat_composer(ui, "composer", t->draft, sizeof t->draft,
                               .placeholder = busy ? TR(composer_working) : TR(composer_placeholder),
                               .busy = busy, .max_lines = max_lines, .attachments = names, .attachment_count = nn, .removed = &removed,
                               .bg = ui_c(p->group_bg), .border_color = ui_over(p->group_bg, p->border), .radius = 10, .flat = true,
                               .tools = composer_tools, .tools_user = t, .focus = t->want_focus, .button_size = 26, .round_buttons = true);
    t->want_focus = false;
    if ((ev & CUI_COMPOSER_SEND) && t->draft[0]) send(t);
    if (ev & CUI_COMPOSER_STOP) ui_cmd(CMD_CANCEL, 0, t->id, NULL, NULL, 0, 0);
    if (ev & CUI_COMPOSER_REMOVE) detach(t, removed);
    if (ev & CUI_COMPOSER_PASTE) paste(t);
    if (ev & CUI_COMPOSER_ATTACH) {
        char path[4096];
        if (cui_app_file_dialog(NULL, &(cui_file_dialog_opts){ .kind = CUI_FILE_OPEN, .title = TR(composer_attach) }
, path, sizeof path)) attach(t, path);
    }
}
