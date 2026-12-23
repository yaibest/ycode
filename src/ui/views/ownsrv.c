/* The rows of what an agent did on a server with ycode's own tools (plan 25, docs/design/agent/own-tools.md OT8): how it ended
 * and how long it took at the row's end, and where a click goes: a folder there in the files' window, a file fetched in its
 * tab, a list of servers to their pages; a command's row opens, its activity entry and a terminal on the server one press away.
 * The rows themselves are ownrow.c's, which asks here for these tools' words and ways. */
#include "ui/views/chat_internal.h"
#include "ui/servers.h"
#include "client/ownsay.h"
#include <string.h>

static bool is_file(int tool) { return tool == YC_OWN_SSH_LIST || tool == YC_OWN_SSH_DOWNLOAD || tool == YC_OWN_SSH_UPLOAD; }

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
