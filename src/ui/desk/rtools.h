/* The files and the ports of the remote environment (docs/remote.md "文件和端口"): the sidebar's row, the page with both
 * tabs (libyremote's: yremote/ui/files_page.h, ports_card.h), the question a localhost link asks, files dropped on a
 * remote project's tree. The same things are in the remote desktop's own two tabs (deskui.c). UI thread, except where it
 * says. Without YC_HAVE_TOOLS (a build without libnpf) nothing of it shows. */
#ifndef YC_UI_RTOOLS_H
#define YC_UI_RTOOLS_H
#include <cui/cui.h>
#include "proto/msg.h"

enum { RTOOLS_FILES = 0, RTOOLS_PORTS };

void ui_rtools_init(void);                  /* before any remote link starts */
void ui_rtools_quit(void);
void ui_rtools_hello(const yc_msg *m);      /* the current environment's EV_HELLO (applied) */
void ui_rtools_down(void);                  /* its link went, or is about to be stopped: nothing is sent after this returns */
void ui_rtools_forget(const char *env);     /* an environment removed from this computer: its ports too */
void ui_rtools_frame_begin(void);
void ui_rtools_overlays(cui_ctx *ui);       /* the link's question; what ended meanwhile said */

bool ui_rtools_has(void);                   /* the current environment is a remote one: the row shows */
const char *ui_rtools_no(void);             /* why there is nothing of it with this one now, "" there is */
bool ui_rtools_shown(void);                 /* its page covers the main content */
void ui_rtools_open(int tab);
void ui_rtools_leave(void);
void ui_rtools_row(cui_ctx *ui);
void ui_rtools_page(cui_ctx *ui, float w, float h);

/* a link to the machine's own address, on a remote environment: opened through a port of this computer (asked first when
 * there is none), or why not said. false: it is no such link */
bool ui_rtools_link(const char *url);
/* files and folders of this computer into a folder there (n of them); a file or folder of theirs into this computer's
 * downloads. false: nothing begun, why said */
bool ui_rtools_put(const char *const *paths, int n, const char *dir);
bool ui_rtools_get(const char *const *paths, int n);

/* self tests */
typedef struct { int tasks, going, done, failed, asks, rules, listening; unsigned long long moved /* bytes of all the tasks */; bool ask_open; char last_url[256], said[400], why[600] /* the first file not copied, else the first port not listened on */; } ui_rtools_look;
void ui_rtools_test_look(ui_rtools_look *l);
void ui_rtools_test_answer(bool yes);       /* the link's question, as its buttons */
#endif
