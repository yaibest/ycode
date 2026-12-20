#include "ui/term/term.h"
#include "proto/link.h"
#include "base/util.h"
#include "media/image.h"
#include "ui/ui_internal.h"
#include <ghostty/vt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TERM_FONT_SIZE ui_term_font   /* Terminal > Font Size (ui/settings.c), 13 by default */
#define TERM_PAD 8.0f

#define TERM_IMAGE_STORAGE (64u << 20)   /* bytes of decoded Kitty images a terminal may keep */
#define TERM_MAX_TEXTURES 32
#define SURFACE_SCALE 64.0          /* the selection gesture counts in whole "surface pixels": points times this */
#define RESIZE_SETTLE 0.12          /* seconds a new size holds before the grid takes it (a panel maximized, a window dragged) */
#define AUTOSCROLL_EVERY 0.05       /* seconds between rows scrolled while a selection is dragged past an edge */
#define TERM_TITLE_MAX 120          /* bytes of a program's title kept (OSC 0 / 2); longer is cut at a character */
#define TERM_NOTE_TITLE_MAX 200     /* a program's notification (OSC 9 / 777): its title and body, cut at a character */
#define TERM_NOTE_BODY_MAX 1000
#define TERM_NOTE_EVERY 3.0         /* seconds: at most one notification a terminal this often; the others dropped */

typedef struct { uint32_t id; uint64_t generation; cui_texture tex; } term_tex;

typedef struct ui_term {
    int64_t root;
    int slot;                  /* which of the root's terminals (0..YC_TERMS-1): the panel's tab */
    int gen;                   /* this emulator's number: its shell's events carry it (CMD_TERM_OPEN seq) */
    uint32_t colors_for;       /* the theme's colors applied last (a hash): set again when they change */
    GhosttyRenderStateImageIterator images;
    term_tex tex[TERM_MAX_TEXTURES];
    int ntex;
    GhosttyTerminal term;
    GhosttyRenderState rs;
    GhosttyRenderStateRowIterator it;
    GhosttyRenderStateRowCells cells;
    GhosttyKeyEncoder enc;
    GhosttyKeyEvent ev;
    GhosttyMouseEncoder menc;  /* the pointer, to a program that tracks the mouse (vim, htop, TUIs): clicks, drags, the wheel */
    GhosttyMouseEvent mev;
    int mouse_btn;             /* the button pressed in it and sent to the program, not let go yet: 0 none, else GhosttyMouseButton */
    int mouse_col, mouse_row;  /* the cell the last motion was sent from (-1 none): one report a cell */
    unsigned long mouse_sent;  /* the self test's: presses, releases and motions the program was sent */
    float wheel_left;          /* a trackpad's part of a line, not sent to the program yet */
    unsigned long wheel_sent;  /* the self test's: wheel steps the program was sent (buttons or arrow keys) */
    int cols, rows;
    int want_cols, want_rows;  /* a size it is being given that the grid has not taken yet */
    double want_since;         /* since when: taken once it held RESIZE_SETTLE (resizes counted in resizes) */
    unsigned long resizes;
    unsigned long claims;      /* the self test's: times focus gained took the shell's size (CMD_TERM_RESIZE seq 1) */
    bool started, exited, want_focus;
    bool was_focused;          /* focused last frame: focus gained claims the shell's size from another client */
    bool got_output;           /* its program has written something: until then "Starting the shell..." */
    uint64_t fed;              /* bytes of output given to the emulator (the self test's flood) */
    uint64_t received;         /* the core's offset of the end of its shell's output taken: CMD_TERM_OPEN gives it again when the
                                  link comes back, so the core sends only what is missing (core/term/termhost.c attach) */
    char tail[2048];           /* the last bytes fed, NUL ended (the self test reads what came) */
    double started_at;         /* when it was asked to start (cui_time) */
    int exit_status;
    char exit_why[512];        /* why it ended without running (EV_TERM_EXIT s1, the core's text: its folder not made, the OS's
                                  words), "" none: shown instead of the status, translated as drawn (yc_tr_core) */
    char *command, *cwd, *env;   /* a run configuration's (CMD_TERM_OPEN's s1..s3); NULL: the shell */
    int nimages_shown;         /* Kitty images placed in the last frame */
    /* what its program said about itself (libghostty-vt's effects): its title (OSC 0 / 2, "" none; the panel's tab name),
     * a bell rung while nobody looked (a dot on its tab until it is looked at), its last notification's time */
    char title[TERM_TITLE_MAX + 1];
    unsigned long titles, bells, notes;   /* counts (the self test) */
    bool bell;
    double note_at;
    unsigned long shown_frame;  /* the frame it was last drawn in */
    /* the selection: libghostty-vt keeps it (tracked, so it stays on its text as output scrolls it) and
     * reads the pointer's gestures into it: a drag selects cells, a double click words, a triple lines */
    GhosttySelectionGesture gesture;
    GhosttySelectionGestureEvent g_press, g_drag, g_release, g_tick;
    bool selecting;            /* a press in it, not let go yet */
    double next_tick;          /* while dragged past the top or bottom: when to scroll another row */
    int drawn_cursor_cells;    /* the self test's: cells the cursor covered last paint (2 on a wide character), 0 none */
    int drawn_preedit_cols;    /* the self test's: columns of the composition drawn last paint, 0 none */
    cui_rect rect;             /* the canvas last frame */
    float cw, ch;              /* its cell last frame */
    struct ui_term *next;
} ui_term;

static ui_term *g_terms;
static ui_term *g_focused;     /* the terminal whose canvas had keyboard focus last frame */
/* closed this frame, off g_terms already: freed when the next frame starts (term_frame_begin), since a canvas built
 * earlier this frame still paints with it at the frame's end. At most YC_TERMS a root a frame; emptied every frame. */
static ui_term *g_dead;
static int g_last_mods;
static cui_ctx *g_ui;

static void send_input(const struct ui_term *x, const char *data, size_t len) {
    if (!len) return;
    yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
    m->thread = x->root;
    m->i3 = x->slot;
    m->s1 = yc_strndup(data, len);
    m->i1 = (int)len;
    yc_core_send(m);
}

/* replies the terminal owes the program (cursor position, device attributes...) */
static void on_write_pty(GhosttyTerminal t, void *user, const uint8_t *data, size_t len) {
    ui_term *x = user;
    send_input(x, (const char *)data, len);
}

static void apply_theme(ui_term *x);
static bool term_mode(ui_term *x, GhosttyMode mode);

unsigned long ui_term_test_resizes(void) {   /* self test, bench: grid resizes so far, every terminal's */
    unsigned long n = 0;
    for (ui_term *x = g_terms; x; x = x->next) n += x->resizes;
    return n;
}

/* looked at now: drawn last frame (or this one) with the window in front */
static bool looked_at(const ui_term *x) {
    return g_ui && cui_window_focused(g_ui) && !ui_notify_away_test() && x->shown_frame + 1 >= cui_frame_count(g_ui);
}

static void on_title(GhosttyTerminal t, void *user) {   /* OSC 0 / 2 */
    ui_term *x = user;
    GhosttyString str = { 0 };
    if (ghostty_terminal_get(t, GHOSTTY_TERMINAL_DATA_TITLE, &str) != GHOSTTY_SUCCESS) str.len = 0;
    yc_clean_line(x->title, sizeof x->title, (const char *)str.ptr, str.len, TERM_TITLE_MAX);
    x->titles++;
}

static void on_reset(GhosttyTerminal t, void *user) {   /* RIS: the title cleared, without on_title */
    (void)t;
    ((ui_term *)user)->title[0] = 0;
}

static void on_bell(GhosttyTerminal t, void *user) {
    (void)t;
    ui_term *x = user;
    x->bells++;
    if (ui_pref(PREF_TERM_NOTIFY) && !looked_at(x)) x->bell = true;
}

static void on_notification(GhosttyTerminal t, void *user, const GhosttyTerminalDesktopNotification *n) {   /* OSC 9 / 777 */
    (void)t;
    ui_term *x = user;
    x->notes++;
    if (!ui_pref(PREF_TERM_NOTIFY) || !g_ui || looked_at(x)) return;
    double now = cui_time(g_ui);
    if (x->note_at && now - x->note_at < TERM_NOTE_EVERY) return;   /* a program sending many: the first only */
    x->note_at = now;
    char title[TERM_NOTE_TITLE_MAX + 1], body[TERM_NOTE_BODY_MAX + 1];
    yc_clean_line(title, sizeof title, (const char *)n->title.ptr, n->title.len, TERM_NOTE_TITLE_MAX);
    yc_clean_line(body, sizeof body, (const char *)n->body.ptr, n->body.len, TERM_NOTE_BODY_MAX);
    if (!title[0]) yc_snprintf(title, sizeof title, "%s", x->title[0] ? x->title : TR(term_note_title));
    x->bell = true;   /* its tab marked too */
    ui_notify_terminal(x->root, x->slot, title, body);
}

static ui_term *term_get(int64_t root, int slot, bool create) {
    for (ui_term *x = g_terms; x; x = x->next) if (x->root == root && x->slot == slot) return x;
    if (!create) return NULL;
    ui_term *x = calloc(1, sizeof *x);
    static int gens;
    x->root = root;
    x->slot = slot;
    x->gen = ++gens;
    x->cols = 80;
    x->rows = 24;
    if (ghostty_terminal_new(NULL, &x->term, (uint16_t)x->cols, (uint16_t)x->rows) != GHOSTTY_SUCCESS) { free(x); return NULL; }
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_USERDATA, x);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_WRITE_PTY, (const void *)on_write_pty);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED, (const void *)on_title);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_RESET, (const void *)on_reset);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_BELL, (const void *)on_bell);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_DESKTOP_NOTIFICATION, (const void *)on_notification);
    size_t lines = 10000;
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &lines);
    ghostty_render_state_new(NULL, &x->rs);
    ghostty_render_state_row_iterator_new(NULL, &x->it);
    ghostty_render_state_row_cells_new(NULL, &x->cells);
    ghostty_key_encoder_new(NULL, &x->enc);
    uint64_t limit = TERM_IMAGE_STORAGE;
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_STORAGE_LIMIT, &limit);
    ghostty_render_state_image_iterator_new(NULL, &x->images);
    ghostty_key_event_new(NULL, &x->ev);
    ghostty_mouse_encoder_new(NULL, &x->menc);
    ghostty_mouse_event_new(NULL, &x->mev);
    x->mouse_col = x->mouse_row = -1;
    ghostty_selection_gesture_new(NULL, &x->gesture);
    ghostty_selection_gesture_event_new(NULL, &x->g_press, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_PRESS);
    ghostty_selection_gesture_event_new(NULL, &x->g_drag, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_DRAG);
    ghostty_selection_gesture_event_new(NULL, &x->g_release, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_RELEASE);
    ghostty_selection_gesture_event_new(NULL, &x->g_tick, GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_AUTOSCROLL_TICK);
    apply_theme(x);   /* the theme's colors before its first byte, not on its first frame */
    x->next = g_terms;
    g_terms = x;
    return x;
}

static void term_free(ui_term *x) {
    if (g_focused == x) g_focused = NULL;
    for (int i = 0; i < x->ntex; i++) cui_image_destroy(g_ui, x->tex[i].tex);
    ghostty_selection_gesture_event_free(x->g_press);
    ghostty_selection_gesture_event_free(x->g_drag);
    ghostty_selection_gesture_event_free(x->g_release);
    ghostty_selection_gesture_event_free(x->g_tick);
    ghostty_selection_gesture_free(x->gesture, x->term);   /* before the terminal: it releases what it tracks there */
    ghostty_render_state_image_iterator_free(x->images);
    ghostty_key_event_free(x->ev);
    ghostty_mouse_event_free(x->mev);
    ghostty_mouse_encoder_free(x->menc);
    ghostty_key_encoder_free(x->enc);
    ghostty_render_state_row_cells_free(x->cells);
    ghostty_render_state_row_iterator_free(x->it);
    ghostty_render_state_free(x->rs);
    ghostty_terminal_free(x->term);
    free(x->command);
    free(x->cwd);
    free(x->env);
    free(x);
}

void term_feed(int64_t root, int slot, int gen, uint64_t at, const char *data, size_t len) {
    ui_term *x = term_get(root, slot, false);
    if (!x || x->gen != gen) return;
    if (at < x->received) {   /* sent again after the link came back: what it has already is not fed twice */
        uint64_t skip = x->received - at;
        if (skip >= len) return;
        data += skip; len -= (size_t)skip; at += skip;
    }
    ghostty_terminal_vt_write(x->term, (const uint8_t *)data, len);
    x->got_output = true;
    x->fed += len;
    x->received = at + len;
    size_t keep = sizeof x->tail - 1, have = strlen(x->tail);
    if (len >= keep) { memcpy(x->tail, data + len - keep, keep); x->tail[keep] = 0; }
    else {
        if (have + len > keep) { memmove(x->tail, x->tail + (have + len - keep), keep - len); have = keep - len; }
        memcpy(x->tail + have, data, len);
        x->tail[have + len] = 0;
    }
}

const char *term_title(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && !x->command ? x->title : "";   /* a run configuration's tab keeps its configuration's name */
}

bool term_bell(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && x->bell;
}

void term_test_effects(int64_t root, int slot, unsigned long *titles, unsigned long *bells, unsigned long *notes) {
    ui_term *x = term_get(root, slot, false);
    *titles = x ? x->titles : 0;
    *bells = x ? x->bells : 0;
    *notes = x ? x->notes : 0;
}

void term_test_size(int64_t root, int slot, int *cols, int *rows, unsigned long *claims) {
    ui_term *x = term_get(root, slot, false);
    *cols = x ? x->cols : 0;
    *rows = x ? x->rows : 0;
    *claims = x ? x->claims : 0;
}

const char *term_test_tail(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->tail : "";
}

/* the link to the core came back (link.h): each running emulator opens again with what it holds, the core attaching it
 * to its shell and sending what it lacks; done when each is next shown */
void term_reattach_all(void) {
    for (ui_term *x = g_terms; x; x = x->next) if (x->started && !x->exited) x->started = false;
}

uint64_t term_fed(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->fed : 0;
}

/* only its own shell's: a closed tab's old shell may report after a new terminal took its place */
void term_exited(int64_t root, int slot, int gen, int status, const char *why) {
    ui_term *x = term_get(root, slot, false);
    if (!x || x->gen != gen) return;
    x->exited = true;
    x->started = false;
    x->exit_status = status;
    yc_snprintf(x->exit_why, sizeof x->exit_why, "%s", why ? why : "");
}

const char *term_test_exit_why(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->exit_why : "";
}

/* slot -1: every terminal of the root (its folder has no project or thread any more) */
void term_forget(int64_t root, int slot) {
    for (ui_term **pp = &g_terms; *pp;) {
        ui_term *x = *pp;
        if (x->root == root && (slot < 0 || x->slot == slot)) {
            *pp = x->next;
            if (g_focused == x) g_focused = NULL;
            x->next = g_dead;
            g_dead = x;
        } else pp = &x->next;
    }
}

/* before the frame is built: last frame's closed terminals, painted for the last time, go */
void term_frame_begin(void) {
    while (g_dead) { ui_term *x = g_dead; g_dead = x->next; term_free(x); }
}

/* a tab closed: its shell ends, its terminal goes */
void term_close(int64_t root, int slot) {
    yc_msg *m = yc_msg_new(CMD_TERM_CLOSE);
    m->thread = root;
    m->i3 = slot;
    yc_core_send(m);
    term_forget(root, slot);
}

int term_image_count(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->nimages_shown : 0;
}

bool term_is_running(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && x->started;
}

bool term_has_exited(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && x->exited;
}

/* a run configuration's command for a terminal not started yet (a fresh one: its tab was just made) */
void term_set_command(int64_t root, int slot, const char *command, const char *cwd, const char *env) {
    ui_term *x = term_get(root, slot, true);
    if (!x) return;
    free(x->command); free(x->cwd); free(x->env);
    x->command = command ? yc_strdup(command) : NULL;
    x->cwd = cwd ? yc_strdup(cwd) : NULL;
    x->env = env ? yc_strdup(env) : NULL;
}

/* the program ends; its output stays (the exit arrives as for any end) */
void term_stop(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    if (!x || !x->started) return;
    yc_msg *m = yc_msg_new(CMD_TERM_CLOSE);
    m->thread = root;
    m->i3 = slot;
    yc_core_send(m);
}

int term_exit_status(int64_t root, int slot) {   /* -1 while it runs, or with none */
    ui_term *x = term_get(root, slot, false);
    return x && x->exited ? x->exit_status : -1;
}

bool term_has_focus(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && g_focused == x;
}

void term_focus(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    if (x) x->want_focus = true;
}

/* the theme's colors (Winc's terminal follows its theme): the text and the panel's background,
 * the cursor in the text color, and the 16 ANSI colors; 16..255 the xterm cube and grays */
static GhosttyColorRgb ghostty_rgb(kit_color c) { return (GhosttyColorRgb){ (uint8_t)(c.r * 255 + 0.5f), (uint8_t)(c.g * 255 + 0.5f), (uint8_t)(c.b * 255 + 0.5f) }; }

static void apply_theme(ui_term *x) {
    const kit_palette *p = kit_pal();
    uint32_t h = 2166136261u;
    const float *f = (const float *)p->ansi;
    for (size_t i = 0; i < (sizeof p->ansi) / (sizeof(float)); i++) { uint32_t b; memcpy(&b, &f[i], 4); h = (h ^ b) * 16777619u; }
    uint32_t b;
    memcpy(&b, &p->editor_bg.r, 4); h = (h ^ b) * 16777619u;
    memcpy(&b, &p->text.r, 4); h = (h ^ b) * 16777619u;
    if (h == x->colors_for) return;
    x->colors_for = h;
    GhosttyColorRgb fg = ghostty_rgb(p->text), bg = ghostty_rgb(p->editor_bg);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &fg);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &bg);
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_COLOR_CURSOR, &fg);
    GhosttyColorRgb pal[256];
    for (int i = 0; i < 16; i++) pal[i] = ghostty_rgb(p->ansi[i]);
    static const uint8_t level[6] = { 0, 95, 135, 175, 215, 255 };
    for (int i = 16; i < 232; i++) { int k = i - 16; pal[i] = (GhosttyColorRgb){ level[k / 36], level[(k / 6) % 6], level[k % 6] }; }
    for (int i = 232; i < 256; i++) { uint8_t g = (uint8_t)(8 + (i - 232) * 10); pal[i] = (GhosttyColorRgb){ g, g, g }; }
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, pal);
}

/* ---- the selection ---- */

static bool has_selection(ui_term *x) {
    GhosttySelection sel;
    return ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_SELECTION, &sel) == GHOSTTY_SUCCESS;
}

static void clear_selection(ui_term *x) {
    if (!has_selection(x)) return;
    ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_SELECTION, NULL);
    ghostty_selection_gesture_reset(x->gesture, x->term);
    x->selecting = false;
}

/* the selected text (malloc'd, NULL none): rows the terminal wrapped come out as one line, trailing
 * blanks trimmed (the formatter's). At most the scrollback's 10000 lines, so bounded */
static char *selection_text(ui_term *x) {
    GhosttySelection sel;
    if (ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_SELECTION, &sel) != GHOSTTY_SUCCESS) return NULL;
    GhosttyFormatter f = NULL;
    if (ghostty_formatter_terminal_new(NULL, &f, x->term) != GHOSTTY_SUCCESS) return NULL;
    bool unwrap = true;
    ghostty_formatter_set(f, GHOSTTY_FORMATTER_OPT_UNWRAP, &unwrap);
    ghostty_formatter_set(f, GHOSTTY_FORMATTER_OPT_SELECTION, &sel);
    uint8_t *out = NULL;
    size_t n = 0;
    char *text = NULL;
    if (ghostty_formatter_format_alloc(f, NULL, &out, &n) == GHOSTTY_SUCCESS && out) {
        text = yc_strndup((const char *)out, n);   /* NUL ended */
        ghostty_free(NULL, out, n);
    }
    ghostty_formatter_free(f);
    return text;
}

static bool copy_selection(ui_term *x, cui_ctx *ui) {
    char *text = selection_text(x);
    if (!text) return false;
    cui_set_clipboard_text(ui, text);
    free(text);
    return true;
}

/* translation-select.md SL1: the selection translated in a popover by the pointer (where the selection was made), kept
 * inside the terminal */
static bool translate_selection(ui_term *x, cui_ctx *ui) {
    char *text = selection_text(x);
    if (!text) return false;
    cui_vec2 m = cui_mouse_pos(ui);
    cui_rect r = x->rect;
    float ax = m.x < r.x ? r.x : m.x > r.x + r.w ? r.x + r.w : m.x, ay = m.y < r.y ? r.y : m.y > r.y + r.h ? r.y + r.h : m.y;
    ui_seltr_open(ui, text, strlen(text), (cui_rect){ ax, ay, 1, x->ch > 0 ? x->ch : 16 });
    free(text);
    return true;
}

static void select_all(ui_term *x) {
    GhosttySelection sel;
    if (ghostty_terminal_select_all(x->term, &sel) == GHOSTTY_SUCCESS) ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_SELECTION, &sel);
}

/* the drag's geometry in surface units: the grid's columns and cell, the pad on its left, its height */
static GhosttySelectionGestureGeometry gesture_geometry(const ui_term *x) {
    GhosttySelectionGestureGeometry g = { (uint32_t)x->cols, (uint32_t)lround(x->cw * SURFACE_SCALE), (uint32_t)lround(TERM_PAD * SURFACE_SCALE),
                                          (uint32_t)lround((double)x->rows * x->ch * SURFACE_SCALE) };
    if (!g.cell_width) g.cell_width = 1;
    if (!g.screen_height) g.screen_height = 1;
    return g;
}

/* the pointer: its viewport cell (clamped to the grid, so a drag past an edge keeps going) and its
 * place on the surface (x from the canvas's left, y from the grid's top; past the grid when it is) */
static bool pointer_at(ui_term *x, cui_vec2 m, GhosttyGridRef *ref, GhosttyPointCoordinate *cell, GhosttySurfacePosition *pos) {
    float ox = x->rect.x + TERM_PAD, oy = x->rect.y + TERM_PAD / 2;
    long col = (long)floorf((m.x - ox) / x->cw), row = (long)floorf((m.y - oy) / x->ch);
    if (col < 0) col = 0;
    if (col >= x->cols) col = x->cols - 1;
    if (row < 0) row = 0;
    if (row >= x->rows) row = x->rows - 1;
    *cell = (GhosttyPointCoordinate){ (uint16_t)col, (uint32_t)row };
    *pos = (GhosttySurfacePosition){ (m.x - x->rect.x) * SURFACE_SCALE, (m.y - oy) * SURFACE_SCALE };
    GhosttyPoint pt = { .tag = GHOSTTY_POINT_TAG_VIEWPORT, .value = { .coordinate = *cell } };
    return ghostty_terminal_grid_ref(x->term, pt, ref) == GHOSTTY_SUCCESS;
}

static void take_selection(ui_term *x, GhosttyResult r, const GhosttySelection *sel) {
    if (r == GHOSTTY_SUCCESS) ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_SELECTION, sel);
}

/* a press in the terminal starts a gesture; held, it drags (and past the top or bottom scrolls a
 * row every AUTOSCROLL_EVERY); let go, it ends. Uses last frame's canvas, before this frame's state */
static void selection_input(cui_ctx *ui, ui_term *x, cui_id id) {
    if (x->rect.w <= 0 || x->cw <= 0 || x->ch <= 0) return;
    cui_vec2 m = cui_mouse_pos(ui);
    GhosttyGridRef ref;
    GhosttyPointCoordinate cell;
    GhosttySurfacePosition pos;
    GhosttySelection sel;
    double now = cui_time(ui);
    if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && cui_hovered_id(ui) == id) {
        if (!pointer_at(x, m, &ref, &cell, &pos)) return;
        uint64_t t = (uint64_t)(now * 1e9), interval = 400000000u;   /* a double click within 400 ms */
        double dist = 6 * SURFACE_SCALE;
        bool rect = (cui_key_mods(ui) & CUI_MOD_ALT) != 0;   /* ⌥ drags a block */
        ghostty_selection_gesture_event_set(x->g_press, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
        ghostty_selection_gesture_event_set(x->g_press, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &pos);
        ghostty_selection_gesture_event_set(x->g_press, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_TIME_NS, &t);
        ghostty_selection_gesture_event_set(x->g_press, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REPEAT_INTERVAL_NS, &interval);
        ghostty_selection_gesture_event_set(x->g_press, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REPEAT_DISTANCE, &dist);
        ghostty_selection_gesture_event_set(x->g_drag, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_RECTANGLE, &rect);
        ghostty_selection_gesture_event_set(x->g_tick, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_RECTANGLE, &rect);
        GhosttyResult r = ghostty_selection_gesture_event(x->gesture, x->term, x->g_press, &sel);
        if (r == GHOSTTY_SUCCESS) ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_SELECTION, &sel);   /* a word, a line */
        else ghostty_terminal_set(x->term, GHOSTTY_TERMINAL_OPT_SELECTION, NULL);   /* a single click: none until it drags */
        x->selecting = true;
        x->next_tick = 0;
        return;
    }
    if (!x->selecting) return;
    if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        x->selecting = false;
        if (pointer_at(x, m, &ref, &cell, &pos)) ghostty_selection_gesture_event_set(x->g_release, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
        else ghostty_selection_gesture_event_set(x->g_release, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, NULL);
        ghostty_selection_gesture_event(x->gesture, x->term, x->g_release, NULL);
        return;
    }
    GhosttySelectionGestureGeometry geo = gesture_geometry(x);
    GhosttySelectionGestureAutoscroll dir = GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE;
    ghostty_selection_gesture_get(x->gesture, x->term, GHOSTTY_SELECTION_GESTURE_DATA_AUTOSCROLL, &dir);
    if (dir != GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE) {   /* past an edge: a row at a time, from a timer of ours */
        if (now >= x->next_tick) {
            if (!pointer_at(x, m, &ref, &cell, &pos)) return;
            ghostty_selection_gesture_event_set(x->g_tick, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_VIEWPORT, &cell);
            ghostty_selection_gesture_event_set(x->g_tick, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &pos);
            ghostty_selection_gesture_event_set(x->g_tick, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_GEOMETRY, &geo);
            take_selection(x, ghostty_selection_gesture_event(x->gesture, x->term, x->g_tick, &sel), &sel);
            x->next_tick = now + AUTOSCROLL_EVERY;
        }
        cui_request_wakeup(ui, (float)(x->next_tick - now > 0 ? x->next_tick - now : 0));
    }
    /* every held frame, also after a wheel scroll: the end follows the pointer over what is under it now */
    if (!pointer_at(x, m, &ref, &cell, &pos)) return;
    ghostty_selection_gesture_event_set(x->g_drag, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
    ghostty_selection_gesture_event_set(x->g_drag, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &pos);
    ghostty_selection_gesture_event_set(x->g_drag, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_GEOMETRY, &geo);
    take_selection(x, ghostty_selection_gesture_event(x->gesture, x->term, x->g_drag, &sel), &sel);
    if (dir == GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE) {   /* it may just have gone past an edge: start the timer */
        ghostty_selection_gesture_get(x->gesture, x->term, GHOSTTY_SELECTION_GESTURE_DATA_AUTOSCROLL, &dir);
        if (dir != GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE) { x->next_tick = now + AUTOSCROLL_EVERY; cui_request_wakeup(ui, (float)AUTOSCROLL_EVERY); }
    }
}

/* self test: a text in the rows in view (ASCII), the window point of a cell, what is selected */
bool term_test_find(int64_t root, int slot, const char *needle, int *col, int *row) {
    ui_term *x = term_get(root, slot, false);
    if (!x || ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &x->it) != GHOSTTY_SUCCESS) return false;
    char line[512];
    for (int r = 0; ghostty_render_state_row_iterator_next(x->it); r++) {
        int n = 0;
        if (ghostty_render_state_row_get(x->it, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &x->cells) != GHOSTTY_SUCCESS) continue;
        while (ghostty_render_state_row_cells_next(x->cells) && n < (int)sizeof line - 1) {
            uint32_t glen = 0, cp = ' ';
            ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN, &glen);
            if (glen) {
                uint32_t cps[8];
                GhosttyCodepointBuffer gb = { .ptr = cps, .cap = 8 };
                ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &gb);
                cp = gb.len ? cps[0] : ' ';
            }
            line[n++] = cp < 0x80 ? (char)cp : '?';
        }
        line[n] = 0;
        const char *at = strstr(line, needle);
        if (at) { *col = (int)(at - line); *row = r; return true; }
    }
    return false;
}

void term_test_dump(int64_t root, int slot, const char *tag) {   /* its rows in view, not empty, to stderr (ASCII, ? otherwise) */
    ui_term *x = term_get(root, slot, false);
    if (!x || ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &x->it) != GHOSTTY_SUCCESS) return;
    char line[512];
    for (int r = 0; ghostty_render_state_row_iterator_next(x->it); r++) {
        int n = 0;
        if (ghostty_render_state_row_get(x->it, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &x->cells) != GHOSTTY_SUCCESS) continue;
        while (ghostty_render_state_row_cells_next(x->cells) && n < (int)sizeof line - 1) {
            uint32_t glen = 0, cp = ' ';
            ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN, &glen);
            if (glen) {
                uint32_t cps[8];
                GhosttyCodepointBuffer gb = { .ptr = cps, .cap = 8 };
                ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &gb);
                cp = gb.len ? cps[0] : ' ';
            }
            line[n++] = cp < 0x80 ? (char)cp : '?';
        }
        while (n && line[n - 1] == ' ') n--;
        line[n] = 0;
        if (n) fprintf(stderr, "selftest: %s row %d: %s\n", tag, r, line);
    }
}

bool term_test_cell_point(int64_t root, int slot, float col, int row, float *px, float *py) {
    ui_term *x = term_get(root, slot, false);
    if (!x || x->rect.w <= 0) return false;
    *px = x->rect.x + TERM_PAD + col * x->cw;
    *py = x->rect.y + TERM_PAD / 2 + ((float)row + 0.5f) * x->ch;
    return true;
}

char *term_test_selected(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? selection_text(x) : NULL;
}

int term_test_rows(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->rows : 0;
}

void term_test_drawn(int64_t root, int slot, int *cursor_cells, int *preedit_cols) {
    ui_term *x = term_get(root, slot, false);
    *cursor_cells = x ? x->drawn_cursor_cells : 0;
    *preedit_cols = x ? x->drawn_preedit_cols : 0;
}

/* ---- keyboard ---- */

static GhosttyKey map_key(cui_key k, uint32_t *cp) {
    *cp = 0;
    if (k >= CUI_KEY_A && k <= CUI_KEY_Z) { *cp = 'a' + (uint32_t)(k - CUI_KEY_A); return (GhosttyKey)(GHOSTTY_KEY_A + (k - CUI_KEY_A)); }
    if (k >= CUI_KEY_0 && k <= CUI_KEY_9) { *cp = '0' + (uint32_t)(k - CUI_KEY_0); return (GhosttyKey)(GHOSTTY_KEY_DIGIT_0 + (k - CUI_KEY_0)); }
    if (k >= CUI_KEY_F1 && k <= CUI_KEY_F12) return (GhosttyKey)(GHOSTTY_KEY_F1 + (k - CUI_KEY_F1));
    switch (k) {
    case CUI_KEY_TAB: return GHOSTTY_KEY_TAB;
    case CUI_KEY_ENTER: return GHOSTTY_KEY_ENTER;
    case CUI_KEY_ESCAPE: return GHOSTTY_KEY_ESCAPE;
    case CUI_KEY_BACKSPACE: return GHOSTTY_KEY_BACKSPACE;
    case CUI_KEY_DELETE: return GHOSTTY_KEY_DELETE;
    case CUI_KEY_SPACE: *cp = ' '; return GHOSTTY_KEY_SPACE;
    case CUI_KEY_LEFT: return GHOSTTY_KEY_ARROW_LEFT;
    case CUI_KEY_RIGHT: return GHOSTTY_KEY_ARROW_RIGHT;
    case CUI_KEY_UP: return GHOSTTY_KEY_ARROW_UP;
    case CUI_KEY_DOWN: return GHOSTTY_KEY_ARROW_DOWN;
    case CUI_KEY_HOME: return GHOSTTY_KEY_HOME;
    case CUI_KEY_END: return GHOSTTY_KEY_END;
    case CUI_KEY_PAGE_UP: return GHOSTTY_KEY_PAGE_UP;
    case CUI_KEY_PAGE_DOWN: return GHOSTTY_KEY_PAGE_DOWN;
    case CUI_KEY_MINUS: *cp = '-'; return GHOSTTY_KEY_MINUS;
    case CUI_KEY_EQUAL: *cp = '='; return GHOSTTY_KEY_EQUAL;
    case CUI_KEY_COMMA: *cp = ','; return GHOSTTY_KEY_COMMA;
    case CUI_KEY_PERIOD: *cp = '.'; return GHOSTTY_KEY_PERIOD;
    case CUI_KEY_SLASH: *cp = '/'; return GHOSTTY_KEY_SLASH;
    default: return GHOSTTY_KEY_UNIDENTIFIED;
    }
}

static GhosttyMods map_mods(int m) {
    GhosttyMods g = 0;
    if (m & CUI_MOD_SHIFT) g |= GHOSTTY_MODS_SHIFT;
    if (m & CUI_MOD_CTRL) g |= GHOSTTY_MODS_CTRL;
    if (m & CUI_MOD_ALT) g |= GHOSTTY_MODS_ALT;
    if (m & CUI_MOD_SUPER) g |= GHOSTTY_MODS_SUPER;
    return g;
}

#define PASTE_MAX (16u << 20)   /* bytes of the clipboard pasted at most; more is cut at a character */

/* The clipboard, framed as the program asked (libghostty-vt's encoder): in ESC[200~ ... ESC[201~ only when it turned
 * bracketed paste (2004) on; a program that did not (a password prompt: sudo, ssh) gets the bare text, and the markers
 * no longer end up in what it reads. Control bytes (ESC, NUL...) become spaces; unbracketed, a newline becomes Enter. */
static void paste_text(ui_term *x, const char *clip) {
    if (!clip || !*clip) return;
    size_t n = strlen(clip);
    if (n > PASTE_MAX) n = yc_utf8_cut(clip, n, PASTE_MAX);
    bool bracketed = term_mode(x, GHOSTTY_MODE_BRACKETED_PASTE);
    char *data = malloc(n ? n : 1);
    if (!data) return;   /* a large allocation: nothing pasted */
    memcpy(data, clip, n);
    size_t need = 0;
    ghostty_paste_encode(data, n, bracketed, NULL, 0, &need);
    uint8_t *out = need ? malloc(need) : NULL;
    size_t len = 0;
    if (out && ghostty_paste_encode(data, n, bracketed, out, need, &len) == GHOSTTY_SUCCESS) send_input(x, (const char *)out, len);
    free(out);
    free(data);
}

static void paste(ui_term *x, cui_ctx *ui) { paste_text(x, cui_get_clipboard_text(ui)); }

void term_test_paste(int64_t root, int slot, const char *text) {   /* self test: a paste without the user's clipboard */
    ui_term *x = term_get(root, slot, false);
    if (x && x->started) paste_text(x, text);
}

/* Owns keys and text while the terminal has focus; everything else (and
 * Cmd/Super shortcuts other than paste) goes on to CUI. */
static bool input_hook(cui_ctx *ui, const cui_input_event *e, void *user) {
    if (ui_editor_input(ui, e)) return true;   /* the editor, when it has the keyboard */
    ui_term *x = g_focused;
    if (!x || !x->started) return false;
    if (e->kind == CUI_INPUT_KEY) {
        g_last_mods = e->mods;
        if (!e->down) return false;
        /* the clipboard: ⌘C ⌘V ⌘A on macOS; elsewhere Ctrl+Shift+C/V/A (Ctrl+C is the shell's) */
#ifdef __APPLE__
        bool clip_mods = (e->mods & (CUI_MOD_SUPER | CUI_MOD_CTRL | CUI_MOD_ALT)) == CUI_MOD_SUPER;
#else
        bool clip_mods = (e->mods & (CUI_MOD_CTRL | CUI_MOD_SHIFT | CUI_MOD_ALT | CUI_MOD_SUPER)) == (CUI_MOD_CTRL | CUI_MOD_SHIFT);
#endif
        if (clip_mods) {
            if (e->key == CUI_KEY_V) { clear_selection(x); paste(x, ui); return true; }
            if (e->key == CUI_KEY_C) return copy_selection(x, ui);   /* nothing selected: on to the app's ⌘C */
            if (e->key == CUI_KEY_A) { select_all(x); return true; }
        }
        static const int TR_KEY[] = { UI_K_TRANSLATE_SEL };   /* (before the shell gets it: Ctrl+Shift+Y off macOS) */
        if (ui_key_match(e->mods, e->key, TR_KEY, 1) == UI_K_TRANSLATE_SEL && has_selection(x)) return translate_selection(x, ui);
        if (e->mods & CUI_MOD_SUPER) return false;
        uint32_t cp;
        GhosttyKey k = map_key(e->key, &cp);
        if (k == GHOSTTY_KEY_UNIDENTIFIED) return false;
        bool printable = cp != 0 && !(e->mods & (CUI_MOD_CTRL | CUI_MOD_ALT));
        if (printable) return true;   /* the text event that follows carries it */
        clear_selection(x);   /* typed to the program: what was selected goes (as in other terminals) */
        ghostty_key_encoder_set_from_terminal(x->enc, x->term);
        ghostty_key_event_set_action(x->ev, GHOSTTY_KEY_ACTION_PRESS);
        ghostty_key_event_set_key(x->ev, k);
        ghostty_key_event_set_mods(x->ev, map_mods(e->mods));
        ghostty_key_event_set_consumed_mods(x->ev, 0);
        ghostty_key_event_set_unshifted_codepoint(x->ev, cp);
        ghostty_key_event_set_utf8(x->ev, (GhosttyString){ NULL, 0 });
        uint8_t buf[64];
        size_t n = 0;
        if (ghostty_key_encoder_encode(x->enc, x->ev, buf, sizeof buf, &n) == GHOSTTY_SUCCESS && n) send_input(x, (const char *)buf, n);
        else if (cp && (e->mods & CUI_MOD_CTRL) && cp >= 'a' && cp <= 'z') { char c = (char)(cp - 'a' + 1); send_input(x, &c, 1); }
        return true;
    }
    if (e->kind == CUI_INPUT_TEXT && e->text) {
        if (g_last_mods & (CUI_MOD_CTRL | CUI_MOD_SUPER)) return true;   /* already sent as a key */
        clear_selection(x);
        send_input(x, e->text, strlen(e->text));
        return true;
    }
    return false;
}

/* Kitty images arrive as PNG in terminal output, which is untrusted (media/image.c) */
static uint8_t *ghostty_buf(void *u, size_t len) { return ghostty_alloc((const GhosttyAllocator *)u, len); }
static void ghostty_buf_free(void *u, uint8_t *p, size_t len) { ghostty_free((const GhosttyAllocator *)u, p, len); }

static bool decode_png(void *user, const GhosttyAllocator *allocator, const uint8_t *data, size_t len, GhosttySysImage *out) {
    yc_png_alloc a = { ghostty_buf, ghostty_buf_free, (void *)allocator };
    return yc_decode_png(data, len, &a, &out->width, &out->height, &out->data, &out->data_len);
}

void term_install(cui_ctx *ui) {
    g_ui = ui;
    cui_set_input_hook(ui, input_hook, NULL);
    ghostty_sys_set(GHOSTTY_SYS_OPT_DECODE_PNG, (const void *)decode_png);
}

/* ---- images ---- */

typedef struct { cui_texture tex; cui_rect r, uv; } term_image;

static cui_texture image_texture(cui_ctx *ui, ui_term *x, GhosttyKittyGraphics g, uint32_t id, uint64_t gen) {
    for (int i = 0; i < x->ntex; i++)
        if (x->tex[i].id == id) {
            if (x->tex[i].generation == gen) return x->tex[i].tex;
            cui_image_destroy(ui, x->tex[i].tex);
            x->tex[i] = x->tex[--x->ntex];
            break;
        }
    GhosttyKittyGraphicsImage img = ghostty_kitty_graphics_image(g, id);
    uint32_t w = 0, h = 0;
    GhosttyKittyImageFormat fmt = GHOSTTY_KITTY_IMAGE_FORMAT_RGBA;
    GhosttyString px = { 0 };
    if (!img || ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_WIDTH, &w) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_HEIGHT, &h) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_FORMAT, &fmt) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_PIXELS, &px) != GHOSTTY_SUCCESS || !w || !h)
        return 0;
    size_t n = (size_t)w * h;
    uint8_t *rgba = malloc(n * 4);
    if (!rgba) return 0;
    const uint8_t *src = (const uint8_t *)px.ptr;
    for (size_t i = 0; i < n; i++) {   /* every format to RGBA8 */
        uint8_t r = 0, gg = 0, b = 0, a = 255;
        switch (fmt) {
        case GHOSTTY_KITTY_IMAGE_FORMAT_RGB: if (px.len >= n * 3) { r = src[i * 3]; gg = src[i * 3 + 1]; b = src[i * 3 + 2]; } break;
        case GHOSTTY_KITTY_IMAGE_FORMAT_GRAY_ALPHA: if (px.len >= n * 2) { r = gg = b = src[i * 2]; a = src[i * 2 + 1]; } break;
        case GHOSTTY_KITTY_IMAGE_FORMAT_GRAY: if (px.len >= n) r = gg = b = src[i]; break;
        default: if (px.len >= n * 4) { r = src[i * 4]; gg = src[i * 4 + 1]; b = src[i * 4 + 2]; a = src[i * 4 + 3]; } break;
        }
        rgba[i * 4] = r; rgba[i * 4 + 1] = gg; rgba[i * 4 + 2] = b; rgba[i * 4 + 3] = a;
    }
    cui_texture tex = cui_image_create(ui, (int)w, (int)h, rgba);
    free(rgba);
    if (!tex) return 0;
    if (x->ntex == TERM_MAX_TEXTURES) { cui_image_destroy(ui, x->tex[0].tex); x->tex[0] = x->tex[--x->ntex]; }
    x->tex[x->ntex++] = (term_tex){ id, gen, tex };
    return tex;
}

/* the placements in view, as rectangles relative to the grid's top-left */
static term_image *collect_images(cui_ctx *ui, ui_term *x, float cw, float ch, int *count) {
    *count = 0;
    GhosttyKittyGraphics g = NULL;
    if (ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &g) != GHOSTTY_SUCCESS || !g) return NULL;
    if (ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_IMAGE_ITERATOR, &x->images) != GHOSTTY_SUCCESS) return NULL;
    term_image *list = cui_frame_alloc(ui, sizeof(term_image) * 16);
    while (*count < 16 && ghostty_render_state_image_iterator_next(x->images)) {
        GhosttyImageProtocol proto = 0;
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_PROTOCOL, &proto);
        if (proto != GHOSTTY_IMAGE_PROTOCOL_KITTY) continue;
        uint32_t id = 0, col = 0, row = 0, ox = 0, oy = 0, pw = 0, ph = 0, sx = 0, sy = 0, sw = 0, sh = 0, iw = 0, ih = 0;
        int32_t vcol = 0, vrow = 0;
        uint64_t gen = 0;
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_ID, &id);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_GENERATION, &gen);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_COL, &vcol);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_ROW, &vrow);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_X, &ox);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_Y, &oy);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_WIDTH, &pw);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_HEIGHT, &ph);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_X, &sx);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_Y, &sy);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_WIDTH, &sw);
        ghostty_render_state_image_get(x->images, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_HEIGHT, &sh);
        (void)col; (void)row;
        cui_texture tex = image_texture(ui, x, g, id, gen);
        if (!tex || !pw || !ph) continue;
        GhosttyKittyGraphicsImage img = ghostty_kitty_graphics_image(g, id);
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_WIDTH, &iw);
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_HEIGHT, &ih);
        if (!iw || !ih) continue;
        if (!sw) sw = iw;
        if (!sh) sh = ih;
        /* image pixels are terminal pixels: one cell is cw x ch points */
        term_image *t = &list[(*count)++];
        t->tex = tex;
        t->r = (cui_rect){ (float)vcol * cw + (float)ox, (float)vrow * ch + (float)oy, (float)pw, (float)ph };
        t->uv = (cui_rect){ (float)sx / (float)iw, (float)sy / (float)ih, (float)sw / (float)iw, (float)sh / (float)ih };
    }
    return list;
}

/* ---- painting ---- */

#define PREEDIT_MAX 256   /* bytes of an input method's composition drawn (CUI keeps 255); longer is cut at a character */

typedef struct {
    ui_term *x; cui_id id; float cw, ch, asc; bool focused; term_image *images; int nimages; float waiting;   /* waiting: the "Starting" line's opacity */
    char preedit[PREEDIT_MAX];   /* the input method's text being composed (pinyin...), drawn at the cursor; "" when none */
    int preedit_len, preedit_caret;
} term_paint;

static cui_color rgb(GhosttyColorRgb c) { return (cui_color){ c.r, c.g, c.b, 255 }; }

/* one UTF-8 character at s[*i] (n bytes in all), *i past it; a bad byte is U+FFFD and one byte */
static uint32_t utf8_next(const char *s, int n, int *i) {
    const unsigned char *u = (const unsigned char *)s + *i;
    int left = n - *i, len = u[0] < 0x80 ? 1 : (u[0] >> 5) == 6 ? 2 : (u[0] >> 4) == 14 ? 3 : (u[0] >> 3) == 30 ? 4 : 0;
    if (!len || len > left) { (*i)++; return 0xFFFD; }
    for (int k = 1; k < len; k++) if ((u[k] & 0xC0) != 0x80) { (*i)++; return 0xFFFD; }
    uint32_t c = len == 1 ? u[0] : len == 2 ? (u[0] & 0x1Fu) : len == 3 ? (u[0] & 0x0Fu) : (u[0] & 0x07u);
    for (int k = 1; k < len; k++) c = (c << 6) | (u[k] & 0x3Fu);
    *i += len;
    return c;
}

/* columns the composition takes, as the terminal will lay it out once committed; *caret_cols: up to its caret */
static int preedit_cols(const char *s, int n, int caret, int *caret_cols) {
    int cols = 0, i = 0;
    *caret_cols = -1;
    while (i < n) {
        if (i >= caret && *caret_cols < 0) *caret_cols = cols;
        cols += ghostty_unicode_codepoint_width(utf8_next(s, n, &i));
    }
    if (*caret_cols < 0) *caret_cols = cols;
    return cols;
}

/* the composition at the cursor: over the cells it will take (moved left when it would pass the right edge),
 * underlined, each character at its column (a wide one takes two), the input method's caret a bar in it */
static void paint_preedit(cui_ctx *ui, const term_paint *p, float ox, float y, int col, GhosttyRenderStateColors colors) {
    int caret_cols, cols = preedit_cols(p->preedit, p->preedit_len, p->preedit_caret, &caret_cols);
    p->x->drawn_preedit_cols = cols;
    if (col + cols > p->x->cols) col = p->x->cols - cols > 0 ? p->x->cols - cols : 0;
    float x0 = ox + (float)col * p->cw;
    cui_color fg = rgb(colors.foreground);
    cui_draw_rect(ui, (cui_rect){ x0, y, (float)cols * p->cw + 0.5f, p->ch }, CUI_CORNERS(0), rgb(colors.background));
    int i = 0, at = col;
    while (i < p->preedit_len) {
        int from = i;
        uint32_t c = utf8_next(p->preedit, p->preedit_len, &i);
        int w = ghostty_unicode_codepoint_width(c);
        float cx = ox + (float)(w ? at : (at > col ? at - 1 : at)) * p->cw;   /* a combining mark: on the character before it */
        cui_draw_text(ui, ui_term_face, TERM_FONT_SIZE, (cui_vec2){ cx, y }, fg, p->preedit + from, i - from);
        at += w;
    }
    cui_draw_rect(ui, (cui_rect){ x0, y + p->ch - 2, (float)cols * p->cw, 1 }, CUI_CORNERS(0), fg);
    cui_draw_rect(ui, (cui_rect){ x0 + (float)caret_cols * p->cw, y, 2, p->ch }, CUI_CORNERS(0), fg);
}

static void paint_term(cui_ctx *ui, cui_rect r, void *user) {
    term_paint *p = user;
    ui_term *x = p->x;
    cui_wheel_region(ui, p->id, r);
    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors);
    /* the default background and text are the theme's, always: only cells a program colored use
     * the emulator's colors, so a terminal is never black before its colors arrive */
    const kit_palette *pal = kit_pal();
    colors.background = ghostty_rgb(pal->editor_bg);
    colors.foreground = ghostty_rgb(pal->text);
    cui_draw_rect(ui, r, CUI_CORNERS(0), rgb(colors.background));
    float ox = r.x + TERM_PAD, oy = r.y + TERM_PAD / 2;
    /* a grid taller than the canvas (its size not taken yet: being restored): its bottom in view, where the prompt is */
    float grid_h = (float)x->rows * p->ch;
    if (grid_h > r.h - TERM_PAD / 2) oy = r.y + r.h - grid_h;
    cui_push_clip(ui, r);
    GhosttyRenderStateCursor cur = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    bool has_cur = ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cur) == GHOSTTY_SUCCESS && cur.viewport_has_value;
    /* the cell the cursor is on: on the second half of a wide character, the character's first */
    int cur_col = has_cur ? (int)cur.viewport_x - (cur.wide_tail && cur.viewport_x > 0) : -1, cur_row = has_cur ? (int)cur.viewport_y : -1;
    int cur_cells = 1;   /* 2 on a wide character (CJK, emoji): the cursor covers both its cells */
    /* two passes over the grid: every cell's background, then the text. A wide character (CJK, emoji) is drawn from
     * its first cell over two; drawn cell by cell, the second cell's background (a selection, a colored line) covered
     * its right half, and a row's background the descenders of the row above. */
    for (int pass = 0; pass < 2; pass++) {
        if (ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &x->it) != GHOSTTY_SUCCESS) break;
        int row = 0;
        while (ghostty_render_state_row_iterator_next(x->it)) {
            if (ghostty_render_state_row_get(x->it, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &x->cells) != GHOSTTY_SUCCESS) { row++; continue; }
            float y = oy + (float)row * p->ch;
            int col = 0;
            while (ghostty_render_state_row_cells_next(x->cells)) {
                float cx = ox + (float)col * p->cw;
                GhosttyCell cell;
                GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
                if (ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &cell) == GHOSTTY_SUCCESS)
                    ghostty_cell_get(cell, GHOSTTY_CELL_DATA_WIDE, &wide);
                float span = p->cw * (wide == GHOSTTY_CELL_WIDE_WIDE ? 2 : 1);   /* the character's width: its underline */
                if (pass == 0 && row == cur_row && col == cur_col && wide == GHOSTTY_CELL_WIDE_WIDE) cur_cells = 2;
                GhosttyColorRgb bg, fg;
                bool has_bg = ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &bg) == GHOSTTY_SUCCESS;
                bool has_fg = ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR, &fg) == GHOSTTY_SUCCESS;
                if (!has_fg) fg = colors.foreground;
                if (!has_bg) bg = colors.background;
                GhosttyStyle st;
                memset(&st, 0, sizeof st);
                bool styled = false;
                ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_HAS_STYLING, &styled);
                if (styled) ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &st);
                if (styled && (st.flags & GHOSTTY_STYLE_FLAG_INVERSE)) { GhosttyColorRgb t = fg; fg = bg; bg = t; has_bg = true; }
                bool selected = false;
                ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_SELECTED, &selected);
                if (pass == 0 && (has_bg || selected)) {   /* the selection in the theme's color, laid on the cell's own (opaque: cells overlap by half a point) */
                    cui_color c = rgb(bg);
                    if (selected) {
                        kit_color sc = p->focused ? pal->selection : pal->selection_inactive;
                        float a = sc.a;
                        c = (cui_color){ (uint8_t)(bg.r * (1 - a) + sc.r * 255 * a + 0.5f), (uint8_t)(bg.g * (1 - a) + sc.g * 255 * a + 0.5f),
                                         (uint8_t)(bg.b * (1 - a) + sc.b * 255 * a + 0.5f), 255 };
                    }
                    cui_draw_rect(ui, (cui_rect){ cx, y, p->cw + 0.5f, p->ch + 0.5f }, CUI_CORNERS(0), c);
                }
                uint32_t glen = 0;
                ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN, &glen);
                if (pass == 1 && glen && !(styled && (st.flags & GHOSTTY_STYLE_FLAG_INVISIBLE))) {
                    uint32_t cps[8];
                    GhosttyCodepointBuffer gb = { .ptr = cps, .cap = 8 };
                    ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &gb);
                    char utf8[40];
                    int n = 0;
                    size_t cnt = gb.len < gb.cap ? gb.len : gb.cap;
                    for (size_t i = 0; i < cnt && n < 34; i++) {
                        uint32_t c = cps[i];
                        if (c < 0x80) utf8[n++] = (char)c;
                        else if (c < 0x800) { utf8[n++] = (char)(0xC0 | (c >> 6)); utf8[n++] = (char)(0x80 | (c & 0x3F)); }
                        else if (c < 0x10000) { utf8[n++] = (char)(0xE0 | (c >> 12)); utf8[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); utf8[n++] = (char)(0x80 | (c & 0x3F)); }
                        else { utf8[n++] = (char)(0xF0 | (c >> 18)); utf8[n++] = (char)(0x80 | ((c >> 12) & 0x3F)); utf8[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); utf8[n++] = (char)(0x80 | (c & 0x3F)); }
                    }
                    cui_color fc = rgb(fg);
                    if (styled && (st.flags & GHOSTTY_STYLE_FLAG_FAINT)) fc.a = 150;
                    cui_draw_text(ui, ui_term_face, TERM_FONT_SIZE, (cui_vec2){ cx, y }, fc, utf8, n);
                    if (styled && (st.flags & GHOSTTY_STYLE_FLAG_BOLD))   /* one mono weight: a second pass a hair to the right */
                        cui_draw_text(ui, ui_term_face, TERM_FONT_SIZE, (cui_vec2){ cx + 0.6f, y }, fc, utf8, n);
                    if (styled && GHOSTTY_STYLE_UNDERLINE(st))
                        cui_draw_rect(ui, (cui_rect){ cx, y + p->ch - 2, span, 1 }, CUI_CORNERS(0), fc);
                    if (styled && (st.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH))
                        cui_draw_rect(ui, (cui_rect){ cx, y + p->ch * 0.5f, span, 1 }, CUI_CORNERS(0), fc);
                }
                col++;
            }
            row++;
        }
    }
    for (int i = 0; i < p->nimages; i++) {
        const term_image *im = &p->images[i];
        cui_draw_image(ui, im->tex, (cui_rect){ ox + im->r.x, oy + im->r.y, im->r.w, im->r.h }, im->uv, CUI_CORNERS(0), (cui_color){ 255, 255, 255, 255 });
    }
    x->drawn_cursor_cells = x->drawn_preedit_cols = 0;
    if (has_cur && p->focused && p->preedit_len)   /* composing: the composition where the text will go, in place of the cursor */
        paint_preedit(ui, p, ox, oy + (float)cur_row * p->ch, cur_col, colors);
    else if (has_cur && cur.visible) {
        float cx = ox + (float)cur_col * p->cw, cy = oy + (float)cur_row * p->ch, cw = p->cw * (float)cur_cells;
        cui_color cc = rgb(colors.foreground);
        x->drawn_cursor_cells = cur_cells;
        if (!p->focused) cui_draw_rect_border(ui, (cui_rect){ cx, cy, cw, p->ch }, CUI_CORNERS(0), (cui_color){ 0, 0, 0, 0 }, cc, 1);
        else if (cur.visual_style == GHOSTTY_CURSOR_STYLE_BAR) cui_draw_rect(ui, (cui_rect){ cx, cy, 2, p->ch }, CUI_CORNERS(0), cc);
        else if (cur.visual_style == GHOSTTY_CURSOR_STYLE_UNDERLINE) cui_draw_rect(ui, (cui_rect){ cx, cy + p->ch - 2, cw, 2 }, CUI_CORNERS(0), cc);
        else { cc.a = 170; cui_draw_rect(ui, (cui_rect){ cx, cy, cw, p->ch }, CUI_CORNERS(0), cc); }
    }
    if (p->waiting > 0) {   /* started, nothing written yet */
        const kit_palette *pal = kit_pal();
        const char *what = x->command ? TR(term_starting_command) : TR(term_starting_shell);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ ox, oy + 2 }, kit_c(kit_alpha(pal->text_dim, pal->text_dim.a * p->waiting)), what, -1);
    }
    cui_pop_clip(ui);
}

#define WHEEL_STEPS_MAX 20   /* wheel steps sent to a program in one frame; more (a fling) are dropped */

static bool term_mode(ui_term *x, GhosttyMode mode) {
    GhosttyTerminalModeConfig m = { mode, false };
    return ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_MODE, &m) == GHOSTTY_SUCCESS && m.value;
}

static bool mouse_tracking(ui_term *x) {
    bool tracking = false;
    return ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking) == GHOSTTY_SUCCESS && tracking;
}

/* a pointer event at the pointer, in the program's tracking mode and format (libghostty-vt's encoder, which also drops
 * what the mode does not report: motion under 1000, a release under X10). button 0: none (motion with nothing held).
 * Last frame's canvas, in surface units as the selection's. Returns the bytes, 0 nothing to send */
static size_t mouse_encode(cui_ctx *ui, ui_term *x, GhosttyMouseAction action, int button, int mods, uint8_t *buf, size_t cap) {
    cui_vec2 m = cui_mouse_pos(ui);
    float oy = x->rect.y + TERM_PAD / 2;
    GhosttyMouseEncoderSize sz = GHOSTTY_INIT_SIZED(GhosttyMouseEncoderSize);
    sz.screen_width = (uint32_t)lround(x->rect.w * SURFACE_SCALE);
    sz.screen_height = (uint32_t)lround(x->rect.h * SURFACE_SCALE);
    sz.cell_width = (uint32_t)lround(x->cw * SURFACE_SCALE);
    sz.cell_height = (uint32_t)lround(x->ch * SURFACE_SCALE);
    sz.padding_left = (uint32_t)lround(TERM_PAD * SURFACE_SCALE);
    sz.padding_top = (uint32_t)lround((oy - x->rect.y) * SURFACE_SCALE);
    if (!sz.cell_width || !sz.cell_height || !sz.screen_width || !sz.screen_height) return 0;
    bool held = x->mouse_btn != 0;
    ghostty_mouse_encoder_set_from_terminal(x->menc, x->term);
    ghostty_mouse_encoder_set(x->menc, GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &sz);
    ghostty_mouse_encoder_set(x->menc, GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &held);
    ghostty_mouse_event_set_action(x->mev, action);
    if (button) ghostty_mouse_event_set_button(x->mev, (GhosttyMouseButton)button);
    else ghostty_mouse_event_clear_button(x->mev);
    ghostty_mouse_event_set_mods(x->mev, map_mods(mods));
    ghostty_mouse_event_set_position(x->mev, (GhosttyMousePosition){ (m.x - x->rect.x) * (float)SURFACE_SCALE, (m.y - x->rect.y) * (float)SURFACE_SCALE });
    size_t len = 0;
    if (ghostty_mouse_encoder_encode(x->menc, x->mev, buf, cap, &len) != GHOSTTY_SUCCESS) len = 0;
    return len;
}

static void mouse_send(cui_ctx *ui, ui_term *x, GhosttyMouseAction action, int button, int mods) {
    uint8_t buf[128];
    size_t len = mouse_encode(ui, x, action, button, mods, buf, sizeof buf);
    if (len) { send_input(x, (const char *)buf, len); x->mouse_sent++; }
}

/* Clicks, drags and moves go to a program that tracks the mouse (vim with mouse=a, htop, mc, agent TUIs), as other
 * terminals do: the left and middle buttons (the right one keeps the terminal's menu). Shift held, they select here
 * instead. Uses last frame's canvas, before the selection's. true: the pointer is the program's this frame */
static bool mouse_to_program(cui_ctx *ui, ui_term *x, cui_id id) {
    if (x->rect.w <= 0 || x->cw <= 0 || x->ch <= 0) return false;
    int mods = cui_key_mods(ui);
    bool tracking = x->started && !x->exited && mouse_tracking(x);
    if (x->mouse_btn) {   /* pressed in it: its release and drag go to the program wherever the pointer is */
        cui_mouse_button b = x->mouse_btn == GHOSTTY_MOUSE_BUTTON_MIDDLE ? CUI_MOUSE_MIDDLE : CUI_MOUSE_LEFT;
        int btn = x->mouse_btn;
        if (!cui_mouse_down(ui, b)) {
            x->mouse_btn = 0;
            x->mouse_col = x->mouse_row = -1;
            if (tracking) mouse_send(ui, x, GHOSTTY_MOUSE_ACTION_RELEASE, btn, mods);
            return true;
        }
        if (!tracking) { x->mouse_btn = 0; return true; }   /* it stopped tracking meanwhile: the press ends here */
    }
    if (!tracking) return false;
    if (!x->mouse_btn && (mods & CUI_MOD_SHIFT)) return false;   /* Shift: the terminal's own selection */
    cui_vec2 m = cui_mouse_pos(ui);
    bool over = cui_hovered_id(ui) == id;
    if (!x->mouse_btn && over) {
        int btn = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) ? GHOSTTY_MOUSE_BUTTON_LEFT
                : cui_mouse_clicked(ui, CUI_MOUSE_MIDDLE) ? GHOSTTY_MOUSE_BUTTON_MIDDLE : 0;
        if (btn) {
            clear_selection(x);
            mouse_send(ui, x, GHOSTTY_MOUSE_ACTION_PRESS, btn, mods);
            x->mouse_btn = btn;
            x->mouse_col = (int)floorf((m.x - x->rect.x - TERM_PAD) / x->cw);
            x->mouse_row = (int)floorf((m.y - x->rect.y - TERM_PAD / 2) / x->ch);
            return true;
        }
    }
    if (!x->mouse_btn && !over) return true;   /* moves outside it are not the program's (a held drag's are) */
    int col = (int)floorf((m.x - x->rect.x - TERM_PAD) / x->cw), row = (int)floorf((m.y - x->rect.y - TERM_PAD / 2) / x->ch);
    if (col != x->mouse_col || row != x->mouse_row) {   /* a move to another cell: 1002 reports it while held, 1003 always */
        x->mouse_col = col;
        x->mouse_row = row;
        mouse_send(ui, x, GHOSTTY_MOUSE_ACTION_MOTION, x->mouse_btn, mods);
    }
    return true;
}

/* The wheel goes to the program when it handles scrolling itself, as other terminals do: one that tracks the
 * mouse (vim with mouse=a, htop, agent TUIs) gets wheel buttons at the pointer; a full-screen one on the
 * alternate screen without it (less, man) gets arrow keys when it left alternate scroll (1007) on. Otherwise,
 * and with Shift held, the wheel scrolls the terminal's own history. false: not the program's. */
static bool wheel_to_program(cui_ctx *ui, ui_term *x, float dy) {
    int mods = cui_key_mods(ui);
    if (!x->started || x->exited || (mods & CUI_MOD_SHIFT)) return false;
    bool tracking = false;
    ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
    ghostty_terminal_get(x->term, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen);
    bool arrows = !tracking && screen == GHOSTTY_TERMINAL_SCREEN_ALTERNATE && term_mode(x, GHOSTTY_MODE_MOUSE_ALTERNATE_SCROLL);
    if (!tracking && !arrows) { x->wheel_left = 0; return false; }
    x->wheel_left += dy;   /* a trackpad gives parts of a line: whole ones are sent, the rest waits */
    int steps = (int)x->wheel_left;
    x->wheel_left -= (float)steps;
    bool up = steps > 0;
    int n = up ? steps : -steps;
    if (n > WHEEL_STEPS_MAX) n = WHEEL_STEPS_MAX;
    uint8_t buf[128];
    size_t len = 0;
    if (tracking) {
        len = mouse_encode(ui, x, GHOSTTY_MOUSE_ACTION_PRESS, up ? GHOSTTY_MOUSE_BUTTON_FOUR : GHOSTTY_MOUSE_BUTTON_FIVE, mods, buf, sizeof buf);
    } else {
        ghostty_key_encoder_set_from_terminal(x->enc, x->term);   /* Up / Down as the program asked for them (DECCKM) */
        ghostty_key_event_set_action(x->ev, GHOSTTY_KEY_ACTION_PRESS);
        ghostty_key_event_set_key(x->ev, up ? GHOSTTY_KEY_ARROW_UP : GHOSTTY_KEY_ARROW_DOWN);
        ghostty_key_event_set_mods(x->ev, 0);
        ghostty_key_event_set_consumed_mods(x->ev, 0);
        ghostty_key_event_set_unshifted_codepoint(x->ev, 0);
        ghostty_key_event_set_utf8(x->ev, (GhosttyString){ NULL, 0 });
        if (ghostty_key_encoder_encode(x->enc, x->ev, buf, sizeof buf, &len) != GHOSTTY_SUCCESS) len = 0;
    }
    for (int i = 0; i < n && len; i++) send_input(x, (const char *)buf, len);
    if (len) x->wheel_sent += (unsigned long)n;
    return true;
}

unsigned long term_test_mouse_sent(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->mouse_sent : 0;
}

unsigned long term_test_wheel_sent(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->wheel_sent : 0;
}

void term_view(cui_ctx *ui, int64_t root, int slot, float height) {
    ui_term *x = term_get(root, slot, true);
    if (!x) return;
    apply_theme(x);
    cui_text_metrics m = cui_measure_text(ui, ui_term_face, TERM_FONT_SIZE, "M", 1);
    float cw = m.width > 0 ? m.width : 7.8f;
    float ch = ceilf(m.line_height > 0 ? m.line_height : TERM_FONT_SIZE * 1.3f);
    cui_push_id_int(ui, (int)root);
    cui_push_id_int(ui, slot);
    cui_id id = cui_make_id(ui, "term");
    bool focused = cui_focused_id(ui) == id && (cui_window_focused(ui) || getenv("YCODE_SELFTEST_FOCUS"));   /* hidden test windows have no focus */
    g_focused = focused ? x : (g_focused == x ? NULL : g_focused);
    x->shown_frame = cui_frame_count(ui);
    if (focused) x->bell = false;   /* looked at: its mark goes */
    /* the wheel and the pointer first, on last frame's canvas: what they change shows in this frame */
    cui_vec2 wheel;
    if (cui_wheel_take(ui, id, &wheel) && wheel.y != 0 && !wheel_to_program(ui, x, wheel.y)) {   /* a selection stays on its text; one being dragged follows the pointer below */
        GhosttyTerminalScrollViewport sv = { .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA, .value = { .delta = (intptr_t)(-wheel.y * 3) } };
        ghostty_terminal_scroll_viewport(x->term, sv);
    }
    if (!mouse_to_program(ui, x, id)) selection_input(ui, x, id);
    else if (x->selecting) x->selecting = false;   /* the program took the pointer mid-drag: the selection stops there */
    ghostty_render_state_update(x->rs, x->term);   /* also before it starts (its colors, not black) and after it ends (its output) */
    term_paint p = { x, id, cw, ch, m.ascent, focused, NULL, 0, 0, { 0 }, 0, 0 };
    if (focused && x->started) {   /* an input method composing (pinyin...): drawn at the cursor until committed */
        int caret = 0;
        const char *pre = cui_preedit_text(ui, &caret);
        int n = pre ? (int)strlen(pre) : 0;
        if (n >= PREEDIT_MAX) { n = PREEDIT_MAX - 1; while (n > 0 && ((unsigned char)pre[n] & 0xC0) == 0x80) n--; }
        if (n) memcpy(p.preedit, pre, (size_t)n);
        p.preedit[n] = 0;
        p.preedit_len = n;
        p.preedit_caret = caret < 0 ? 0 : caret > n ? n : caret;
    }
    if (x->started && !x->got_output) {   /* from 150 ms on, fading in */
        double age = cui_time(ui) - x->started_at;
        p.waiting = age < 0.15 ? 0 : age > 0.3 ? 1 : (float)((age - 0.15) / 0.15);
        cui_request_wakeup(ui, age < 0.15 ? (float)(0.15 - age) : 1.0f / 30);
    }
    if (x->started) p.images = collect_images(ui, x, cw, ch, &p.nimages);
    x->nimages_shown = p.nimages;
    /* the canvas and, once it ended, the row saying so under it, together `height` high: the row takes its room from the
     * canvas (a canvas of the whole height pushed it out of the panel, which clips: an empty terminal, nothing said) */
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(height), .gap = 0) {
    cui_canvas_result r = cui_canvas_ex(ui, "term", CUI_FILL, CUI_FILL, paint_term, &p, sizeof p,
                                        &(cui_canvas_opts){ .focusable = true, .component_input = true });
    if (r.pressed || x->want_focus) { cui_request_component_focus(ui, id); x->want_focus = false; }   /* on the press: a drag selects in a focused terminal */
    if (r.hovered) cui_set_cursor(ui, CUI_CURSOR_TEXT);
    if (focused && x->started && r.rect.w > 0) {   /* the input method's candidate window goes under the cursor (each frame: CUI's contract) */
        GhosttyRenderStateCursor cur = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
        if (ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cur) == GHOSTTY_SUCCESS && cur.viewport_has_value) {
            float oy = r.rect.y + TERM_PAD / 2, grid_h = (float)x->rows * ch;   /* as paint_term places the grid */
            if (grid_h > r.rect.h - TERM_PAD / 2) oy = r.rect.y + r.rect.h - grid_h;
            int caret_cols = 0;
            if (p.preedit_len) preedit_cols(p.preedit, p.preedit_len, p.preedit_caret, &caret_cols);
            float cx = r.rect.x + TERM_PAD + (float)(cur.viewport_x + caret_cols) * cw;
            if (cx > r.rect.x + r.rect.w - cw) cx = r.rect.x + r.rect.w - cw;
            cui_set_text_input_rect(ui, (cui_rect){ cx, oy + (float)cur.viewport_y * ch, cw, ch });
        }
    }
    x->rect = r.rect;
    x->cw = cw;
    x->ch = ch;
    kit_context_menu(ui, "term-menu") {
        bool any = has_selection(x);
        if (kit_menu_item(ui, TR(cmd_copy), .keys = UI_K_COPY, .disabled = !any)) copy_selection(x, ui);
        if (kit_menu_item(ui, TR(cmd_paste), .keys = UI_K_PASTE, .disabled = !x->started)) { clear_selection(x); paste(x, ui); }
        if (kit_menu_item(ui, TR(cmd_translate_selection), .keys = UI_K_TRANSLATE_SEL, .disabled = !any)) translate_selection(x, ui);
        kit_menu_separator(ui);
        if (kit_menu_item(ui, TR(cmd_select_all), .keys = UI_K_SELECT_ALL)) select_all(x);
    }
    /* size: from the canvas as laid out last frame */
    int cols = (int)((r.rect.w - TERM_PAD * 2) / cw), rows = (int)((r.rect.h - TERM_PAD) / ch);
    if (cols < 20) cols = 20;
    if (rows < 4) rows = 4;
    /* While the size keeps changing (a panel maximized or restored, the window or a divider dragged), the grid keeps
     * its size, drawn clipped: resized every frame, the text was wrapped anew each frame and the shell redrew its
     * prompt each time (SIGWINCH), the move juddered. It takes the size once it held RESIZE_SETTLE; a new one at once. */
    bool settled = true;
    if (x->started && r.rect.w > 0 && (cols != x->cols || rows != x->rows)) {
        double now = cui_time(ui);
        if (cols != x->want_cols || rows != x->want_rows) { x->want_cols = cols; x->want_rows = rows; x->want_since = now; }
        settled = now - x->want_since >= RESIZE_SETTLE;
        if (!settled) cui_request_wakeup(ui, (float)(RESIZE_SETTLE - (now - x->want_since)) + 0.01f);
    }
    if (r.rect.w > 0 && settled && (cols != x->cols || rows != x->rows || !x->started)) {
        if (cols != x->cols || rows != x->rows) {
            ghostty_terminal_resize(x->term, (uint16_t)cols, (uint16_t)rows, (uint32_t)cw, (uint32_t)ch);   /* a cell is cw x ch image pixels */
            x->cols = cols;
            x->rows = rows;
            x->resizes++;
        }
        if (!x->started && !x->exited) {
            yc_msg *o = yc_msg_new(CMD_TERM_OPEN);
            o->thread = root; o->i3 = slot; o->i1 = cols; o->i2 = rows; o->seq = x->gen;
            o->ver = x->received;   /* 0 for a new one; after a reconnect, what it has: the core attaches it to the running shell */
            if (x->command) { o->s1 = yc_strdup(x->command); o->s2 = x->cwd ? yc_strdup(x->cwd) : NULL; o->s3 = x->env ? yc_strdup(x->env) : NULL; }
            yc_core_send(o);
            x->started = true;
            x->want_focus = true;
            if (!x->received) x->got_output = false;   /* attached again: what it shows stays */
            x->started_at = cui_time(ui);
        } else if (x->started) {
            yc_msg *o = yc_msg_new(CMD_TERM_RESIZE);
            o->thread = root; o->i3 = slot; o->i1 = cols; o->i2 = rows;
            yc_core_send(o);
        }
    }
    /* focus gained (clicked into, or the window back in front): the shell takes this grid's size, which another client
     * (a remote window, the phone) may have changed meanwhile -- else the width stayed theirs until a key or a drag */
    if (focused && !x->was_focused && x->started && !x->exited && x->cols > 0) {
        yc_msg *o = yc_msg_new(CMD_TERM_RESIZE);
        o->thread = root; o->i3 = slot; o->i1 = x->cols; o->i2 = x->rows; o->seq = 1;
        yc_core_send(o);
        x->claims++;
    }
    x->was_focused = focused;
    if (x->exited) {
        cui_row(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 6, .gap = 8, .align = CUI_ALIGN_CENTER) {
            char buf[640];
            if (x->exit_why[0]) yc_tr_core(x->exit_why, buf, sizeof buf);
            else if (x->command) TRF(buf, sizeof buf, term_command_exited, TN("status", x->exit_status));
            else TRF(buf, sizeof buf, term_shell_exited, TN("status", x->exit_status));
            kit_text(ui, buf, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
            if (kit_button(ui, x->command ? "Run again" : "Restart", x->command ? TR(term_run_again) : TR(term_restart), KIT_BUTTON_NEUTRAL, true)) {
                x->exited = false;
                x->exit_why[0] = 0;
                ghostty_terminal_reset(x->term);
                x->colors_for = 0;   /* the reset cleared them: set again at once */
                apply_theme(x);
            }
        }
    }
    }
    cui_pop_id(ui);
    cui_pop_id(ui);
}
