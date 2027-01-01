/* The servers in the window (docs/servers.md; docs/design/remote/servers.md SV12): the read model over RK_SERVERS, the
 * settings' pages (views/serversview.c) and the dialogs (views/serverdlg.c: adding, importing, ssh's questions). */
#ifndef UI_SERVERS_H
#define UI_SERVERS_H

#include "proto/msg.h"
#include "proto/sshtext.h"
#include <cui/cui.h>

typedef struct {
    const char *id, *name, *alias, *login, *key, *jump, *group;   /* (into RK_SERVERS' text: this frame only) */
    int auth, tag, level, projects, test;
    bool password;
    int64_t last_at;
} ui_srv;

enum { UI_SRV_LOADING = 0, UI_SRV_READY, UI_SRV_BROKEN };
int ui_srv_list(const ui_srv **out, int *state);   /* uses RK_SERVERS this frame; by group, then name */
int ui_srv_home_list(const ui_srv **out);          /* this computer's, whichever environment is current (RK_HOME_SERVERS; plan 22 SV15) */
const ui_srv *ui_srv_find(const char *id);         /* among those last listed; NULL none */
void ui_srv_send(int op, const char *s1, const char *s2);   /* CMD_SRV, YC_SRV_* */
/* one field of a server changed: CMD_SRV SET {id, key: value} */
void ui_srv_set_int(const char *id, const char *key, int v);
void ui_srv_set_bool(const char *id, const char *key, bool v);
void ui_srv_set_str(const char *id, const char *key, const char *v);
struct yyjson_val *ui_srv_detail(const char *id, bool *gone);   /* RK_SERVER decoded, this frame only; NULL not here yet */
struct yyjson_val *ui_srv_conf(void);                           /* RK_SSHCONF decoded, this frame only */

/* views/serversview.c */
void ui_servers_page(cui_ctx *ui);        /* the settings' body: its own scrolls */
void ui_servers_actions(cui_ctx *ui);     /* import, add: at the end of the settings' tabs row, over the list */
void ui_srvlog_page(cui_ctx *ui);
const char *ui_servers_shown(void);       /* the server whose details are shown: its name (the breadcrumb's), NULL the list */
void ui_servers_show(const char *id);     /* its details; NULL the list */
void ui_srvlog_show(const char *id);      /* the activity of that server (NULL: all) */
void ui_srvlog_show_row(int64_t log);     /* only that entry of it, open (plan 25: from a conversation's row) */
void ui_server_terminal(const char *id);  /* its terminal, in the panel of the folder the window is on; the settings close */
const char *ui_srv_why(int why);          /* YC_SSH_* in words, NULL none for it */
void ui_srv_time(int64_t at, char *out, size_t cap);   /* "09:12", "12-19 09:12", "2025-12-19" */

/* views/serverdlg.c */
void ui_server_add_open(void);
void ui_server_edit_open(const char *id);
void ui_server_import_open(void);
void ui_server_delete_open(const char *id);
void ui_server_projects_open(const char *id);
void ui_server_note_open(const char *id);
void ui_server_rules_open(const char *id);
void ui_server_connect_open(void);        /* "Connect to Server...": one chosen, its terminal */
void ui_server_files_choose(void);       /* "Files on a Server...": one chosen, its files */
void ui_server_dialogs(cui_ctx *ui);      /* each frame, over everything: also ssh's questions */
void ui_srv_ask_arrived(const yc_msg *m);   /* EV_SRV_ASK */
void ui_srv_asks_forget(void);              /* another environment is current */
int ui_srv_asks(void);                      /* open; self test too */
/* a server chosen from a searchable list, in a form's field: true when *id changed ("" none, when none is given) */
bool ui_server_field_home(cui_ctx *ui, const char *fid, char *id, size_t cap, const char *none);   /* ... among this computer's */
bool ui_server_field(cui_ctx *ui, const char *fid, char *id, size_t cap, const char *none, const char *not_id, bool no_jumps);

/* views/serverfiles.c: its files, a window over the window */
void ui_srvfiles_open(const char *id);     /* the settings close */
void ui_srvfiles_open_at(const char *id, const char *folder);   /* ... at that folder: "/var/log", "~/x", "x" (from the login's home) */
bool ui_srvfiles_shown(void);
void ui_srvfiles_frame(cui_ctx *ui);       /* each frame, under the file picker */
void ui_srvfiles_status(char *out, size_t cap, const char **id);   /* the files on their way, for the status bar: "" none; *id the first one's server */
int ui_srvfiles_test(int *files, int *going, int *over);   /* entries listed, -1 not yet; its files; transfers going, over */
const char *ui_srvfiles_test_path(void);
void ui_srvfiles_test_go(const char *path);
void ui_srvfiles_test_select(const char *name);
void ui_srvfiles_test_dialog(int which, const char *field);   /* 1 new folder, 2 rename, 3 delete */
void ui_srvfiles_test_confirm(void);
bool ui_srvfiles_test_dialog_open(void);
void ui_srvfiles_test_send(const char *path);
void ui_srvfiles_test_fetch(const char *name, const char *to);
void ui_srvfiles_test_close(void);

/* self test */
int ui_servers_test_rows(void);           /* rows built last frame (the list's) */
int ui_srvlog_test_rows(void);
void ui_server_test_form(const char *address, const char *name, const char *group, int auth, int tag);   /* typed into the open form */
void ui_server_test_save(bool and_test);
void ui_server_test_close(void);           /* the dialogs closed */
void ui_servers_test_scroll(float y);      /* the details scrolled there next frame */
int ui_server_test_import(bool go);       /* the names it lists; go: imported */
int ui_srv_test_ask(char *out, size_t cap);   /* the kind of the question shown, 0 none; its words */
void ui_srv_test_answer(const char *s, bool keep);   /* NULL: cancelled */
void ui_srvlog_test_open(int row);
int ui_srvlog_test_only(void);             /* the entry shown alone, open: 1 */
void ui_srvlog_test_back(void);            /* the open entry's "its conversation" pressed */

#endif
