/* What libyremote's host asks of a system it has no file for yet (Linux: no input, clipboard or pointer), for ycoded as the
 * phone's tests' computer (YCODE_HEADLESS_DESK, tests/phone-desk.sh in CI): nothing there, said so. Never in what is given out. */
#include "yremote/os/clipboard.h"
#include "yremote/os/cursor.h"
#include "yremote/os/inject.h"

bool yr_inject_allowed(bool ask) { (void)ask; return false; }
int yr_inject(const yr_inj *e) { (void)e; return -1; }
void yr_inject_release_all(void) {}
bool yr_inject_sas_can(void) { return false; }
int yr_inject_sas(void) { return -1; }

int64_t yr_clip_count(void) { return 0; }
int yr_clip_text(char *out, size_t cap) { if (cap) out[0] = 0; return 0; }
int64_t yr_clip_set_text(const char *text, size_t len) { (void)text; (void)len; return 0; }
size_t yr_clip_image(uint8_t **png) { *png = NULL; return 0; }
int64_t yr_clip_set_image(const uint8_t *png, size_t len) { (void)png; (void)len; return 0; }
int yr_clip_files(char **out, int max) { (void)out; (void)max; return 0; }
int64_t yr_clip_set_files(const char *const *paths, int n) { (void)paths; (void)n; return 0; }
bool yr_clip_from_remote(void) { return false; }

int yr_cursor_kind(void) { return 0; }
