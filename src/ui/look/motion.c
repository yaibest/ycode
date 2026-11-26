/* Motion: one clock and one curve for the window's transitions (sidebar,
 * view switch, tree, tabs, cards). Durations and the curve are Winc's
 * (https://github.com/DEEIX-AI/Winc, crates/winc-app/src/app/animation.rs,
 * Apache-2.0): ease out cubic, 70 to 220 ms. A self test can freeze time so
 * screenshots do not depend on when they were taken. */
#include "ui/ui_internal.h"
#include <cui/cui_app.h>
#include <stdlib.h>

static double frozen = -1;   /* seconds since a clock started, for every clock; < 0 off */

static bool off;              /* Appearance > Animations off: every clock is done as it starts */

void ui_motion_freeze(double at) { frozen = at; }
void ui_motion_enable(bool on) { off = !on; }
bool ui_motion_on(void) { return !off; }

ui_clock ui_clock_start(cui_ctx *ui, float duration) {
    ui_clock c = { cui_time(ui), off ? 0 : duration };
    return c;
}

float ui_clock_linear(cui_ctx *ui, ui_clock c) {
    if (c.duration <= 0) return 1;
    double e = frozen >= 0 ? frozen : cui_time(ui) - c.start;
    float t = (float)(e / c.duration);
    if (t < 1) cui_request_wakeup(ui, 0);   /* the next frame continues it */
    return t < 0 ? 0 : t > 1 ? 1 : t;
}

float ui_clock_progress(cui_ctx *ui, ui_clock c) {
    float u = 1 - ui_clock_linear(ui, c);
    return 1 - u * u * u;
}

float ui_clock_between(cui_ctx *ui, ui_clock c, float from, float to) { return from + (to - from) * ui_clock_progress(ui, c); }

bool ui_clock_done(cui_ctx *ui, ui_clock c) { return c.duration <= 0 || ui_clock_linear(ui, c) >= 1; }
