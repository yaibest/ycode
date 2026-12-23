/* The rows of what an agent did on a server with ycode's own tools (plan 25, docs/design/agent/own-tools.md OT8): how it ended
 * and how long it took at the row's end, and where a click goes: a folder there in the files' window, a file fetched in its
 * tab, a list of servers to their pages; a command's row opens, its activity entry and a terminal on the server one press away.
 * The rows themselves are ownrow.c's, which asks here for these tools' words and ways. */
#include "ui/views/chat_internal.h"
#include "ui/servers.h"
#include <string.h>

#define CMD_SHOWN 80   /* bytes of a command inside a row's words; longer is cut */

bool ui_ownsrv_is(int tool) { return tool >= YC_OWN_SSH_HOSTS && tool <= YC_OWN_SSH_UPLOAD; }

static bool is_file(int tool) { return tool == YC_OWN_SSH_LIST || tool == YC_OWN_SSH_DOWNLOAD || tool == YC_OWN_SSH_UPLOAD; }
static const char *last_part(const char *p) { const char *b = p; for (; *p; p++) if ((*p == '/' || *p == '\\') && p[1]) b = p + 1; return b; }

static void line_of(char *out, size_t cap, const char *s) {   /* its first line */
    if (!s) s = "";
    s += strspn(s, " \n\r\t");
    size_t n = strcspn(s, "\r\n");
    if (n >= cap) n = yb_utf8_cut(s, n, cap - 1);
    memcpy(out, s, n);
    out[n] = 0;
}

/* "web-1 $ make": the command it is about */
static void command_of(char *out, size_t cap, const yc_own *o) {
    size_t n = strlen(o->name), k = n > CMD_SHOWN ? yb_utf8_cut(o->name, n, CMD_SHOWN) : n;
    if (o->name[0]) yb_snprintf(out, cap, "%s $ %.*s%s", o->host, (int)k, o->name, k < n ? "\xe2\x80\xa6" : "");
    else yb_snprintf(out, cap, "%s", o->host);
}

static void ends_of(char *out, size_t cap, const yc_own *o) {   /* "exit 2 · 12s" */
    char how[64] = "", took[32] = "";
    if (o->exit_known && o->exit) TRF(how, sizeof how, chat_tool_exit, TN("n", o->exit));
    else if (o->tool == YC_OWN_SSH_LIST && o->count >= 0) TRF(how, sizeof how, chat_own_ssh_entries, TN("n", o->count));
    else if (!strcmp(o->end, "stopped") && o->tool != YC_OWN_SSH_STOP) yb_snprintf(how, sizeof how, "%s", TR(chat_card_end_stopped));
    else if (o->tool == YC_OWN_SSH_EXEC && !strcmp(o->end, "late")) yb_snprintf(how, sizeof how, "%s", TR(chat_own_ssh_on));   /* (as it was when the agent was answered) */
    else if (!strcmp(o->end, "late") || !strcmp(o->end, "waiting")) yb_snprintf(how, sizeof how, "%s", TR(chat_own_end_late));
    if (o->ms >= 1000 && o->ms < 10000) yb_snprintf(took, sizeof took, "%.1fs", (double)o->ms / 1000);
    else if (o->ms >= 10000) kit_duration_text(took, sizeof took, (int)(o->ms / 1000));
    yb_snprintf(out, cap, "%s%s%s", how, how[0] && took[0] ? " \xc2\xb7 " : "", took);
}

static const char *why_of(const ui_item *it, const yc_own *o) {   /* a job's answer begins with what it is ("web-1 download /tmp/x"); why, after it */
    const char *s = it->output ? it->output : "", *nl = strchr(s, '\n');
    size_t n = strlen(o->host);
    return o->job && nl && n && !strncmp(s, o->host, n) && s[n] == ' ' ? nl + 1 : s;
}

typedef struct { int now, done, fail; } words;
static const words WORDS[] = {   /* from YC_OWN_SSH_HOSTS */
    { TR_chat_own_ssh_hosts_now, TR_chat_own_ssh_hosts_done, TR_chat_own_ssh_hosts_fail },
    { TR_chat_tool_execute_now, -1, TR_chat_tool_execute_failed },
    { TR_chat_own_wait_now, TR_chat_own_wait_done, TR_chat_own_wait_fail },
    { TR_chat_own_ssh_input_now, TR_chat_own_ssh_input_done, TR_chat_own_ssh_input_fail },
    { TR_chat_own_stop_now, TR_chat_own_stop_done, TR_chat_own_stop_fail },
    { TR_chat_own_ssh_output_now, TR_chat_own_ssh_output_done, TR_chat_own_ssh_output_fail },
    { TR_chat_own_ssh_list_now, TR_chat_own_ssh_list_done, TR_chat_own_ssh_list_fail },
    { TR_chat_own_ssh_get_now, TR_chat_own_ssh_get_done, TR_chat_own_ssh_get_fail },
    { TR_chat_own_ssh_put_now, TR_chat_own_ssh_put_done, TR_chat_own_ssh_put_fail },
};

void ui_ownsrv_phrase(const ui_item *it, const yc_own *o, bool running, bool bad, kit_tool_row *rp) {
    const words *w = &WORDS[o->tool - YC_OWN_SSH_HOSTS];
    char cmd[200], where[400];
    command_of(cmd, sizeof cmd, o);
    if (is_file(o->tool)) yb_snprintf(where, sizeof where, "%s %s", o->host, o->path);
    else yb_snprintf(where, sizeof where, "%s", o->tool == YC_OWN_SSH_INPUT ? cmd : o->host);
    rp->icon = is_file(o->tool) || o->tool == YC_OWN_SSH_HOSTS ? KIT_TK_LIST : KIT_TK_EXECUTE;
    rp->mark = running ? 1 : bad || (o->exit_known && o->exit) ? 3 : 2;
    rp->verb[0] = rp->arg[0] = rp->meta[0] = 0;
    const int id = running ? w->now : bad ? w->fail : w->done;
    const char *name = o->tool == YC_OWN_SSH_DOWNLOAD || o->tool == YC_OWN_SSH_UPLOAD ? o->host : where;
    if (id >= 0) yc_tr_fmt(rp->verb, sizeof rp->verb, id, 2, (const yc_targ[]){ TS("name", name), TN("n", o->nsrvs + (o->tool == YC_OWN_SSH_HOSTS ? o->more : 0)) });
    if (o->tool == YC_OWN_SSH_EXEC) line_of(rp->arg, sizeof rp->arg, it->title);   /* ("web-1 $ df -h": the core's, core/ssh/srvperm.c) */
    else if (bad) line_of(rp->arg, sizeof rp->arg, why_of(it, o));
    else if (o->tool == YC_OWN_SSH_INPUT) line_of(rp->arg, sizeof rp->arg, o->line);
    else if (o->tool == YC_OWN_SSH_LIST) line_of(rp->arg, sizeof rp->arg, where);
    else if (o->tool == YC_OWN_SSH_DOWNLOAD) line_of(rp->arg, sizeof rp->arg, last_part(o->path));
    else if (o->tool == YC_OWN_SSH_UPLOAD) line_of(rp->arg, sizeof rp->arg, o->path);
    else if (o->tool != YC_OWN_SSH_HOSTS) line_of(rp->arg, sizeof rp->arg, cmd);
    if (!running && o->tool != YC_OWN_SSH_HOSTS) ends_of(rp->meta, sizeof rp->meta, o);
}

/* ---- where they go ---- */

static const ui_srv *server_of(const yc_own *o, bool *known) {   /* NULL: gone, or the servers are not here yet (known false) */
    const ui_srv *all;
    int state;
    ui_srv_list(&all, &state);
    *known = state == UI_SRV_READY;
    return o->srv[0] ? ui_srv_find(o->srv) : NULL;
}

/* a fetched file inside the folder this conversation works in, or in its project's: which root, its path in it */
static const char *in_root(const ui_thread *t, const char *path, int64_t *root) {
    const ui_project *p = model_project(t->project);
    int64_t roots[2] = { t->root, p ? p->root : 0 };
    for (int i = 0; i < 2; i++) {
        const char *dir = roots[i] ? model_root_path(roots[i]) : NULL;
        size_t n = dir ? strlen(dir) : 0;
        if (!n || strncmp(path, dir, n)) continue;
        const char *rest = path + n;
        if (dir[n - 1] != '/' && dir[n - 1] != '\\') { if (*rest != '/' && *rest != '\\') continue; rest++; }
        if (!*rest) continue;
        *root = roots[i];
        return rest;
    }
    return NULL;
}

bool ui_ownsrv_goes(const ui_thread *t, const yc_own *o, const char **tip) {
    bool known;
    int64_t root;
    *tip = NULL;
    if (o->tool == YC_OWN_SSH_DOWNLOAD) {
        if (!o->to[0] || strcmp(o->end, "done")) return false;
        bool in = in_root(t, o->to, &root) != NULL;
        *tip = in ? TR(chat_own_ssh_file) : TR(files_reveal);
        return in || !M.core.remote;   /* (another machine's file manager is not shown) */
    }
    if ((o->tool != YC_OWN_SSH_LIST && o->tool != YC_OWN_SSH_UPLOAD) || !o->path[0] || !server_of(o, &known)) return false;
    *tip = TR(chat_own_ssh_folder);
    return true;
}

static struct { int files, logs, terms, tabs; } went;   /* self test */
void ui_ownsrv_test_went(int *files, int *logs, int *terms, int *tabs) { *files = went.files; *logs = went.logs; *terms = went.terms; *tabs = went.tabs; }

void ui_ownsrv_go(const ui_thread *t, const yc_own *o) {
    int64_t root = 0;
    if (o->tool == YC_OWN_SSH_DOWNLOAD) {
        const char *rel = in_root(t, o->to, &root);
        if (rel) { ui_tab_open_file(root, rel, true); went.tabs++; }
        else ui_cmd(CMD_REVEAL, 0, 0, o->to, NULL, 0, 0);
        return;
    }
    char folder[sizeof o->path];
    yb_snprintf(folder, sizeof folder, "%s", o->path);
    if (o->tool == YC_OWN_SSH_UPLOAD) {   /* the folder it was put in */
        char *cut = strrchr(folder, '/');
        if (cut) cut[cut == folder] = 0; else folder[0] = 0;
    }
    ui_srvfiles_open_at(o->srv, folder);
    went.files++;
}

static bool has_terminal(const yc_own *o) {
    bool known;
    return !is_file(o->tool) && server_of(o, &known) != NULL;
}
static void to_log(const yc_own *o) { ui_srvlog_show_row(o->log); went.logs++; }
static void to_terminal(const yc_own *o) { ui_server_terminal(o->srv); went.terms++; }

/* at a hovered row's end; under an opened one, the same in words */
int ui_ownsrv_buttons(const yc_own *o) { return o->tool == YC_OWN_SSH_HOSTS ? 0 : (o->log > 0) + has_terminal(o); }
void ui_ownsrv_buttons_draw(cui_ctx *ui, const yc_own *o) {
    if (o->log > 0 && kit_icon_button(ui, CUI_ICON_HISTORY, TR(chat_own_ssh_log))) to_log(o);
    if (has_terminal(o) && kit_icon_button(ui, CUI_ICON_SQUARE_TERMINAL, TR(srv_open_terminal))) to_terminal(o);
}
void ui_ownsrv_links(cui_ctx *ui, const yc_own *o) {
    if (!ui_ownsrv_buttons(o)) return;
    cui_row(ui, .width = CUI_FILL, .pad_left = 26, .pad_top = 4, .gap = 14, .align = CUI_ALIGN_CENTER) {
        if (o->log > 0 && kit_link(ui, "own-log", TR(chat_own_ssh_log))) to_log(o);
        if (has_terminal(o) && kit_link(ui, "own-term", TR(srv_open_terminal))) to_terminal(o);
    }
}

void ui_ownsrv_host_row(cui_ctx *ui, const yc_own *o, int k) {   /* ssh_hosts': a server, to its page */
    const ui_srv *all, *s;
    int state;
    ui_srv_list(&all, &state);
    s = ui_srv_find(o->srvs[k]);
    ui_list_row r;
    memset(&r, 0, sizeof r);
    r.server = true;
    r.dim = !s;
    yb_snprintf(r.title, sizeof r.title, "%s", s ? s->name : state == UI_SRV_READY ? TR(chat_own_ssh_gone) : o->srvs[k]);
    if (s) yb_snprintf(r.what, sizeof r.what, "%s", s->login);
    if (ui_list_row_draw(ui, "row", &r).clicked && s) { ui_servers_show(o->srvs[k]); ui_settings_open(SET_PAGE_SERVERS); }
}
