/* A resource's first look (SC14, docs/ui.md): its data here is the view's to draw; still on its way, placeholders; not to be
 * had, why, and "try again". One place for it, so no view stays on its placeholders after an error. */
#include "ui/ui_internal.h"
#include "client/res.h"

static int failed_shown;   /* self test: errors drawn this frame */
static unsigned long failed_frame;
static bool press;         /* self test: the next one drawn is asked for again, as if clicked */
void ui_res_test_again(void) { press = true; }
int ui_res_test_failed(cui_ctx *ui) { return cui_frame_count(ui) - failed_frame <= 1 ? failed_shown : 0; }

bool ui_res_failed(cui_ctx *ui, const ui_res *r, const char *id) {
    if (r->state != RS_ERROR) return false;
    if (failed_frame != cui_frame_count(ui)) { failed_frame = cui_frame_count(ui); failed_shown = 0; }
    failed_shown++;
    cui_column(ui, .width = CUI_FILL, .pad_x = 2, .pad_y = 6, .gap = 6) {
        kit_text(ui, r->error && *r->error ? r->error : TR(common_res_failed), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        cui_push_id(ui, id);
        if (kit_link(ui, "again", TR(common_try_again)) || press) { press = false; ui_res_refresh(r->key); }
        cui_pop_id(ui);
    }
    return true;
}

bool ui_res_wait(cui_ctx *ui, const ui_res *r, const char *id, int rows, float row_h, float indent) {
    if (r->blob || r->data) return false;   /* (after an error too: what came before stays) */
    if (ui_res_failed(ui, r, id)) return true;
    /* (idle: used first this frame, asked for at its end) */
    kit_skeleton(ui, id, rows, row_h, indent, KIT_AT_ONCE(r->state == RS_LOADING ? r->loading_since : cui_time(ui)));
    return true;
}
