/* What a project's threads are at, as marks (statemark.h). */
#include "ui/ui_internal.h"
#include "ui/views/statemark.h"
#include <math.h>
#include <string.h>

#define MARK 12.0f             /* an icon beside a number */
#define MARK_TEXT 4.0f         /* from it to the number */
#define MARK_NEXT 9.0f         /* from a number to the next icon */
#define PI 3.14159265f

const int ui_state_order[UI_STATES] = { TILE_ERROR, TILE_WAITING, TILE_REVIEW, TILE_RUNNING };

int ui_sum_state(const ui_space_sum *s, int state) {
    return state == TILE_ERROR ? s->errors : state == TILE_WAITING ? s->waiting : state == TILE_REVIEW ? s->review : state == TILE_RUNNING ? s->running : 0;
}

void ui_state_icon(cui_ctx *ui, int state, cui_vec2 at, float size, float alpha) {
    const kit_palette *p = kit_pal();
    if (state == TILE_RUNNING) {   /* as the tile's corner: an arc turning over its faint ring */
        float r = size * 0.39f, w = size * 0.13f, a = 2 * PI * (float)fmod(kit_anim_time(ui), 1.0);
        cui_color c = kit_c(p->accent), track;
        c.a = (uint8_t)(c.a * alpha);
        track = c;
        track.a = (uint8_t)(track.a * 0.25f);
        cui_draw_arc(ui, at, r, 0, 2 * PI, w, track);
        cui_draw_arc(ui, at, r, a, a + 1.4f * PI, w, c);
        return;
    }
    const char *icon = state == TILE_REVIEW ? CUI_ICON_CIRCLE_CHECK : state == TILE_ERROR ? CUI_ICON_CIRCLE_ALERT : CUI_ICON_MESSAGE_SQUARE;
    cui_color c = kit_c(state == TILE_REVIEW ? p->git[KIT_GIT_ADDED] : state == TILE_ERROR ? p->error : p->warning);
    c.a = (uint8_t)(c.a * alpha);
    cui_draw_icon(ui, icon, (cui_rect){ at.x - size / 2, at.y - size / 2, size, size }, size, c);
}

static float number(cui_ctx *ui, int n, char out[16]) {
    yb_snprintf(out, 16, "%d", n);
    return cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, out, -1).width;
}

float ui_paint_counts(cui_ctx *ui, cui_rect row, float right, const ui_space_sum *s, float alpha) {
    cui_color c = kit_c(kit_pal()->text_muted);
    c.a = (uint8_t)(c.a * alpha);
    for (int i = UI_STATES - 1; i >= 0; i--) {
        int n = ui_sum_state(s, ui_state_order[i]);
        if (!n) continue;
        char t[16];
        right -= number(ui, n, t);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) }, c, t, -1);
        right -= MARK_TEXT + MARK;
        ui_state_icon(ui, ui_state_order[i], (cui_vec2){ right + MARK / 2, row.y + row.h / 2 }, MARK, alpha);
        right -= MARK_NEXT;
    }
    return right;
}

float ui_counts_width(cui_ctx *ui, const ui_space_sum *s) {
    float w = 0;
    char t[16];
    for (int i = 0; i < UI_STATES; i++) {
        int n = ui_sum_state(s, ui_state_order[i]);
        if (n) w += MARK + MARK_TEXT + number(ui, n, t) + MARK_NEXT;
    }
    return w;
}

void ui_counts_fit(cui_ctx *ui, ui_space_sum *s, float room) {
    for (int i = UI_STATES - 1; i > 0 && ui_counts_width(ui, s) > room; i--) {
        bool other = false;
        for (int k = 0; k < i; k++) other |= ui_sum_state(s, ui_state_order[k]) > 0;
        if (!other) return;
        int *n = ui_state_order[i] == TILE_RUNNING ? &s->running : ui_state_order[i] == TILE_REVIEW ? &s->review : &s->waiting;
        *n = 0;
    }
}

void ui_counts_wake(cui_ctx *ui, const ui_space_sum *s) { if (s->running) kit_wake_anim(ui, UI_STATE_FPS); }
