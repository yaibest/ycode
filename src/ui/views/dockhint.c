/* "Group by folder?", over the Dock while no space is made: many projects, folders to group them by (spaces.md SP6). It
 * stays away for good once turned down. */
#include "ui/views/dock_internal.h"
#include <math.h>

#define HINT_EDGE 12.0f        /* kept this far inside the window */
#define HINT_PROJECTS 8        /* fewer are found without */
#define HINT_H 44.0f

static bool on(cui_rect r, cui_vec2 m) { return r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

static struct { cui_rect dock, r; bool beside, can, shown; uint64_t frame; int projects; } H;

void dockhint_at(cui_rect dock, bool beside) { H.dock = dock; H.beside = beside; }
bool dockhint_has(cui_vec2 m) { return H.shown && on((cui_rect){ H.r.x, H.r.y, H.r.w, H.r.h + 40 }, m); }   /* (and down to the Dock) */
bool ui_dock_test_hint(void) { return H.shown; }

static void paint_hint(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_shadow(ui, r, CUI_CORNERS(KIT_RADIUS_POPUP + 4), 24, 0, (cui_vec2){ 0, 8 }, (cui_color){ 0, 0, 0, kit_pal()->dark ? 130 : 50 });
    kit_card(ui, r, KIT_RADIUS_POPUP + 4, 1);
}

void dockhint(cui_ctx *ui) {
    int n = 0;
    for (int i = 0; i < M.nprojects && n < HINT_PROJECTS; i++) n += ui_project_plain(&M.projects[i]);
    if (M.nprojects != H.projects) { H.projects = M.nprojects; H.can = n >= HINT_PROJECTS && ui_space_tidy_can(); }   /* (looked at as projects come and go, not each frame) */
    bool want = H.can && n >= HINT_PROJECTS && M.spaces_known && !M.nspaces && !ui_spaces_tidy_off() && H.dock.w > 0 && !dock_dragging() && !ui_project_dialog_open();
    float t = kit_ease_progress(ui, "space-hint", want);
    H.shown = want;
    if (t <= 0.002f || H.r.w < 0) { H.dock = (cui_rect){ 0 }; return; }
    cui_vec2 vp = cui_viewport_size(ui);
    cui_rect at = cui_get_rect(ui, cui_make_id(ui, "space-hint-box"));
    float w = at.w > 0 ? at.w : 360;
    if (H.dock.w > 0) {
        float x = H.beside ? H.dock.x + H.dock.w + 6 : H.dock.x + H.dock.w / 2 - w / 2, y = H.beside ? H.dock.y + H.dock.h - HINT_H : H.dock.y - 36 - HINT_H;
        H.r = (cui_rect){ roundf(fmaxf(HINT_EDGE, fminf(x, vp.x - HINT_EDGE - w))), roundf(fmaxf(HINT_EDGE, fminf(y, vp.y - HINT_EDGE - HINT_H))), w, HINT_H };
    }
    H.dock = (cui_rect){ 0 };
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = H.r.x, .pad_top = H.r.y, .opacity = t) {
        cui_push_disabled(ui, !want);
        cui_box(ui, .dir = CUI_STACK) {
            cui_canvas_ex(ui, "space-hint-panel", CUI_PX(w), CUI_PX(HINT_H), paint_hint, NULL, 0, &(cui_canvas_opts){ .unclipped = true });
            cui_row(ui, .id = "space-hint-box", .height = CUI_PX(HINT_H), .align = CUI_ALIGN_CENTER, .gap = 8, .pad_left = 14, .pad_right = 10) {
                kit_text(ui, TR(space_tidy_hint), .nowrap = true);
                if (kit_button(ui, "space-hint-no", TR(space_tidy_no), KIT_BUTTON_GHOST, true)) ui_spaces_tidy_dismiss();
                if (kit_button(ui, "space-hint-look", TR(space_tidy_look), KIT_BUTTON_PRIMARY, true)) { ui_space_tidy_open(); dock_leave(); }
            }
        }
        cui_pop_disabled(ui);
    }
}

