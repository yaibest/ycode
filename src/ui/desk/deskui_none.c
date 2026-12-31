/* A build without the remote desktop (YCODE_DESK off, or no libnpf): its parts do nothing, its row never shows. */
#include "ui/desk/desk.h"

void ui_desk_init(cui_app *app) { (void)app; }
void ui_desk_quit(void) {}
bool ui_desk_key(int code, bool down, int mods) { (void)code; (void)down; (void)mods; return false; }
void ui_desk_frame_begin(void) {}
void ui_desk_frame_end(cui_ctx *ui) { (void)ui; }
void ui_desk_event(const yc_msg *m) { (void)m; }
bool ui_desk_page_on(void) { return false; }
void ui_desk_toggle(void) {}
void ui_desk_page_off(void) {}
bool ui_desk_can_toggle(void) { return false; }
int ui_desk_count(void) { return 0; }
bool ui_desk_row_on(void) { return false; }
void ui_desk_row(cui_ctx *ui) { (void)ui; }
void ui_desk_page_body(cui_ctx *ui, float w, float h) { (void)ui; (void)w; (void)h; }
bool ui_desk_test_ready(void) { return false; }
cui_rect ui_desk_test_area(void) { return (cui_rect){ 0 }; }
void ui_desk_test_tab(int files, bool open) { (void)files; (void)open; }
int ui_desk_test_live(void) { return 0; }
int ui_desk_viewers(void) { return 0; }
void ui_desk_viewers_menu(cui_ctx *ui, const char *id, cui_rect anchor) { (void)ui; (void)id; (void)anchor; }
