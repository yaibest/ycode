/* Recording mode, for the website's videos (research/ycode-官网设计.html 8, 13): YCODE_RECORD=<path> writes every
 * frame, read back as RGBA, to <path> (a FIFO that tools/site/record.sh feeds to ffmpeg, or a file), with the
 * pointer and its clicks drawn in: the read back has no system cursor, and a video without one is hard to follow.
 *
 *   YCODE_RECORD=<path>        where the frames go; <path>.size gets "W H FPS" first (atomically), so the reader
 *                              knows the frame size before the first frame comes
 *   YCODE_RECORD_FPS=<n>       frames a second (default 30). The window's clock advances exactly 1/n a frame
 *                              (cui_app_desc.fixed_dt) and frames come at that rate, so animations play at their
 *                              true speed; a frame that costs more than 1/n only delays the next
 *   YCODE_RECORD_WAIT=1        start paused: a scene calls ui_record_set(true) when its setup is done
 *
 * The window counts as in front while recording (the Dock's tiles animate only then; a self test's window is hidden).
 * Writing on the UI thread is this mode's own exception to "no disk I/O on the UI thread": it is a test tool, and a
 * FIFO's back pressure is what keeps the recording whole (a slow encoder slows the app, nothing is dropped).
 * The frame size is fixed by the first frame; a window that changes size ends the recording with a message. */
#include "os/fs.h"
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <signal.h>
#endif

#define REC_FPS_DEFAULT 30
#define REC_FPS_MAX 120
#define RIPPLE_SECONDS 0.4f   /* a click's ring grows and fades over this */
#define RIPPLE_RADIUS 20.0f   /* points, at its widest */

static struct {
    bool checked, on, broken, opened, seen_pointer, was_down;
    int fps, w, h;
    long frames;
    double t_first;   /* yc_now at the first frame written: the end says how close to real time it kept */
    FILE *out;
    unsigned char *px;
    float ripple_x, ripple_y, ripple_age;   /* age < 0: none */
    float last_x, last_y;
} R = { .ripple_age = -1 };

static void check(void) {
    if (R.checked) return;
    R.checked = true;
    const char *p = getenv("YCODE_RECORD");
    if (!p || !*p) return;
    R.fps = getenv("YCODE_RECORD_FPS") ? atoi(getenv("YCODE_RECORD_FPS")) : REC_FPS_DEFAULT;
    if (R.fps <= 0 || R.fps > REC_FPS_MAX) R.fps = REC_FPS_DEFAULT;
    R.on = !getenv("YCODE_RECORD_WAIT");
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);   /* a reader that goes away is a write error, not the end of the app */
#endif
}

bool ui_record_enabled(void) { check(); return getenv("YCODE_RECORD") && *getenv("YCODE_RECORD") && !R.broken; }
float ui_record_dt(void) { return ui_record_enabled() ? 1.0f / (float)R.fps : 0; }
void ui_record_set(bool on) { check(); R.on = on; }
long ui_record_frames(void) { return R.frames; }

void ui_record_frame_begin(cui_ctx *ui) {
    if (!ui_record_enabled()) return;
    cui_input_focus(ui, true);   /* as if in front: what animates only for a window in front animates */
}

/* ---- the pointer, drawn into the frame ---- */

/* an arrow in points, tip at (0, 0): the usual shape, so it reads as "the pointer" at a glance */
static const float ARROW[][2] = { {0, 0}, {0, 16.5f}, {4.2f, 12.6f}, {6.9f, 18.6f}, {9.4f, 17.5f}, {6.8f, 11.7f}, {12.2f, 11.7f} };
#define ARROW_N (int)(sizeof ARROW / sizeof ARROW[0])

static bool inside(float x, float y) {
    bool in = false;
    for (int i = 0, j = ARROW_N - 1; i < ARROW_N; j = i++) {
        float xi = ARROW[i][0], yi = ARROW[i][1], xj = ARROW[j][0], yj = ARROW[j][1];
        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}

static float edge_dist(float x, float y) {
    float best = 1e9f;
    for (int i = 0, j = ARROW_N - 1; i < ARROW_N; j = i++) {
        float ax = ARROW[j][0], ay = ARROW[j][1], bx = ARROW[i][0], by = ARROW[i][1];
        float dx = bx - ax, dy = by - ay, t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float ex = ax + t * dx - x, ey = ay + t * dy - y, d = sqrtf(ex * ex + ey * ey);
        if (d < best) best = d;
    }
    return best;
}

static void blend(unsigned char *p, float r, float g, float b, float a) {
    if (a <= 0) return;
    if (a > 1) a = 1;
    p[0] = (unsigned char)(p[0] + (r - p[0]) * a);
    p[1] = (unsigned char)(p[1] + (g - p[1]) * a);
    p[2] = (unsigned char)(p[2] + (b - p[2]) * a);
}

static void draw_ripple(float s) {
    if (R.ripple_age < 0) return;
    float k = R.ripple_age / RIPPLE_SECONDS, rad = (6 + (RIPPLE_RADIUS - 6) * (1 - (1 - k) * (1 - k))) * s, ring = 2.2f * s;
    float alpha = 0.55f * (1 - k), cx = R.ripple_x * s, cy = R.ripple_y * s;
    int x0 = (int)(cx - rad - ring - 1), x1 = (int)(cx + rad + ring + 1), y0 = (int)(cy - rad - ring - 1), y1 = (int)(cy + rad + ring + 1);
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < R.h; y++)
        for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < R.w; x++) {
            float d = sqrtf((x + .5f - cx) * (x + .5f - cx) + (y + .5f - cy) * (y + .5f - cy));
            float fill = d < rad ? 0.18f : 0, edge = 1 - fabsf(d - rad) / ring;
            float a = alpha * (fill + (edge > 0 ? edge : 0));
            blend(R.px + ((size_t)y * R.w + x) * 4, 106, 165, 255, a);
        }
}

static void draw_pointer(float px_x, float px_y, float s) {
    const float border = 1.15f;   /* points of white round the black */
    int x0 = (int)(px_x - 2 * s), y0 = (int)(px_y - 2 * s), x1 = (int)(px_x + 15 * s), y1 = (int)(px_y + 22 * s);
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < R.h; y++)
        for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < R.w; x++) {
            float white = 0, black = 0, shadow = 0;
            for (int sy = 0; sy < 3; sy++)   /* 3 x 3 samples a pixel: smooth edges */
                for (int sx = 0; sx < 3; sx++) {
                    float ux = (x + (sx + .5f) / 3 - px_x) / s, uy = (y + (sy + .5f) / 3 - px_y) / s;
                    if (inside(ux, uy)) { if (edge_dist(ux, uy) > border) black++; else white++; }
                    else if (edge_dist(ux, uy) < 0.35f) white += 0.6f;
                    else if (inside(ux - 0.6f, uy - 1.0f)) shadow++;   /* a soft drop shadow below right */
                }
            unsigned char *p = R.px + ((size_t)y * R.w + x) * 4;
            blend(p, 0, 0, 0, shadow / 9 * 0.25f);
            blend(p, 255, 255, 255, white / 9);
            blend(p, 0, 0, 0, black / 9);
        }
}

/* ---- the frame ---- */

static bool open_out(void) {
    const char *path = getenv("YCODE_RECORD");
    char *size = yc_printf("%s.size", path), *tmp = yc_printf("%s.size.tmp", path);
    FILE *f = fopen(tmp, "w");
    bool ok = f && fprintf(f, "%d %d %d\n", R.w, R.h, R.fps) > 0;
    if (f) fclose(f);
    ok = ok && yc_fs_rename(tmp, size, NULL);
    free(size); free(tmp);
    if (ok) R.out = fopen(path, "wb");   /* a FIFO: waits here for the reader */
    if (!R.out) { fprintf(stderr, "record: cannot write %s\n", path); return false; }
    fprintf(stderr, "record: %dx%d at %d fps to %s\n", R.w, R.h, R.fps, path);
    return true;
}

void ui_record_frame(cui_ctx *ui, cui_app *app) {
    if (!ui_record_enabled()) return;
    /* the pointer and its clicks follow the input even while paused, so a ripple started before is right */
    cui_vec2 m = cui_mouse_pos(ui);
    if (m.x != R.last_x || m.y != R.last_y) { R.seen_pointer = true; R.last_x = m.x; R.last_y = m.y; }   /* none drawn before it first moves */
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    if (down && !R.was_down) { R.ripple_x = m.x; R.ripple_y = m.y; R.ripple_age = 0; }
    R.was_down = down;
    if (!R.on) return;

    const cui_draw_data *dd = cui_get_draw_data(ui);
    if (dd->width_px <= 0 || dd->height_px <= 0) return;   /* the first frames, before the window has its size */
    if (!R.opened) {
        R.opened = true;
        R.w = dd->width_px; R.h = dd->height_px;
        R.px = malloc((size_t)R.w * (size_t)R.h * 4);
        if (!R.px) abort();
        if (!open_out()) { R.broken = true; return; }
    }
    if (dd->width_px != R.w || dd->height_px != R.h) {
        fprintf(stderr, "record: the window changed size (%dx%d to %dx%d): stopped after %ld frames\n", R.w, R.h, dd->width_px, dd->height_px, R.frames);
        ui_record_end();
        R.broken = true;
        return;
    }
    if (!cui_app_screenshot(app, R.px, R.w, R.h)) return;
    float s = (float)R.w / cui_viewport_size(ui).x;   /* pixels a point */
    draw_ripple(s);
    if (R.seen_pointer) draw_pointer(m.x * s, m.y * s, s);
    if (R.ripple_age >= 0 && (R.ripple_age += 1.0f / (float)R.fps) > RIPPLE_SECONDS) R.ripple_age = -1;
    if (fwrite(R.px, 1, (size_t)R.w * R.h * 4, R.out) != (size_t)R.w * R.h * 4) {
        fprintf(stderr, "record: the reader went away: stopped after %ld frames\n", R.frames);
        ui_record_end();
        R.broken = true;
        return;
    }
    if (!R.frames) R.t_first = yc_now();
    R.frames++;
}

void ui_record_end(void) {
    if (R.out) {
        fclose(R.out);
        R.out = NULL;
        double real = R.frames > 1 ? yc_now() - R.t_first : 0, video = (double)R.frames / R.fps;
        fprintf(stderr, "record: %ld frames, %.1f s of video in %.1f s (%.0f%% of real time)\n", R.frames, video, real, real > 0 ? 100 * video / real : 100);
    }
    free(R.px);
    R.px = NULL;
}
