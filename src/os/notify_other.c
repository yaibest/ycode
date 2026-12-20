/* No system notifications here yet (Windows toasts, Linux org.freedesktop.Notifications are to come):
 * the Dock / taskbar attention of wake.h is what draws the eye. */
#include "os/notify.h"

bool yb_notify_init(const char *allow_label, const char *reject_label) { (void)allow_label; (void)reject_label; return false; }
void yb_notify_post(const char *id, const char *title, const char *body, bool ask) { (void)id; (void)title; (void)body; (void)ask; }
void yb_notify_remove(const char *id) { (void)id; }
bool yb_notify_take(char *id, size_t cap, int *action) { (void)id; (void)cap; (void)action; return false; }
int yb_notify_status(void) { return YB_NOTIFY_NONE; }
void yb_notify_refresh(void) {}
void yb_notify_request(void) {}
