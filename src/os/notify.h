/* System notifications, from the UI thread: notify_mac.m (UNUserNotificationCenter, only when ycode runs
 * as an app bundle: a bare executable has none), notify_other.c elsewhere (none yet). A notification can
 * carry two actions (allow once, reject) for a request waiting; what the person does on it is queued (any
 * thread may add to it, under a lock) and taken by the UI thread each frame. */
#ifndef YB_NOTIFY_H
#define YB_NOTIFY_H
#include <stdbool.h>
#include <stddef.h>

enum { YB_NOTIFY_OPEN = 1, YB_NOTIFY_ALLOW, YB_NOTIFY_REJECT };
#define YB_NOTIFY_ANSWERS 16   /* answers queued between two frames; past it, the oldest goes */

/* once: the action buttons' labels (the interface's language); false when there are no notifications */
bool yb_notify_init(const char *allow_label, const char *reject_label);
/* id names it (posting the same id again replaces it); ask: with the allow / reject buttons */
void yb_notify_post(const char *id, const char *title, const char *body, bool ask);
void yb_notify_remove(const char *id);
/* the oldest answer given on one: its id, YC_NOTIFY_*; false none */
bool yb_notify_take(char *id, size_t cap, int *action);

/* whether ycode may show them (the settings' permissions page): as last read; refresh reads it again (the UI
 * is woken when it has), request asks the system's question when it has not been asked yet */
enum { YB_NOTIFY_NONE /* none here */, YB_NOTIFY_UNDECIDED, YB_NOTIFY_DENIED, YB_NOTIFY_ALLOWED };
int yb_notify_status(void);
void yb_notify_refresh(void);
void yb_notify_request(void);

#endif
