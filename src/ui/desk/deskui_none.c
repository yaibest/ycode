/* A build without the remote desktop (YCODE_DESK off, or no libnpf): its parts do nothing, its section never shows. */
#include "ui/desk/desk.h"

void ui_desk_init(cui_app *app) { (void)app; }
void ui_desk_quit(void) {}
bool ui_desk_key(int code, bool down, int mods) { (void)code; (void)down; (void)mods; return false; }
void ui_desk_frame_begin(void) {}
void ui_desk_frame_end(cui_ctx *ui) { (void)ui; }
void ui_desk_event(const yc_msg *m) { (void)m; }
bool ui_desk_shown(void) { return false; }
void ui_desk_toggle(void) {}
bool ui_desk_can_toggle(void) { return false; }
int ui_desk_count(void) { return 0; }
void ui_desk_section(cui_ctx *ui, kit_stack_section *s) { (void)ui; *s = (kit_stack_section){ .look = KIT_SEC_TITLE, .shown_id = "desk-shown", .hidden = true }; }
void ui_desk_list(cui_ctx *ui) { (void)ui; }
void ui_desk_split(cui_ctx *ui, kit_split_opts *o) {
    (void)ui;
    *o = (kit_split_opts){ .box = { .id = "desk-switch", .width = CUI_FILL, .height = CUI_FILL }, .vertical = true, .sized_first = true, .total = 1, .size = 1,
                          .k = 0, .over = true, .other = { .id = "desk-content" }, .other_fill = true };
}
void ui_desk_page(cui_ctx *ui) { (void)ui; }
bool ui_desk_test_ready(void) { return false; }
int ui_desk_test_live(void) { return 0; }
int ui_desk_viewers(void) { return 0; }
void ui_desk_viewers_menu(cui_ctx *ui, const char *id, cui_rect anchor) { (void)ui; (void)id; (void)anchor; }
