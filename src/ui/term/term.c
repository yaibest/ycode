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
    int cols, rows;
    bool started, exited, want_focus;
    bool got_output;           /* its program has written something: until then "Starting the shell..." */
    uint64_t fed;              /* bytes of output given to the emulator (the self test's flood) */
    uint64_t received;         /* the core's offset of the end of its shell's output taken: CMD_TERM_OPEN gives it again when the
                                  link comes back, so the core sends only what is missing (core/term/termhost.c attach) */
    char tail[2048];           /* the last bytes fed, NUL ended (the self test reads what came) */
    double started_at;         /* when it was asked to start (cui_time) */
    int exit_status;
    char *command, *cwd, *env;   /* a run configuration's (CMD_TERM_OPEN's s1..s3); NULL: the shell */
    int nimages_shown;         /* Kitty images placed in the last frame */
    struct ui_term *next;
} ui_term;

static ui_term *g_terms;
static ui_term *g_focused;     /* the terminal whose canvas had keyboard focus last frame */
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
    apply_theme(x);   /* the theme's colors before its first byte, not on its first frame */
    x->next = g_terms;
    g_terms = x;
    return x;
}

static void term_free(ui_term *x) {
    if (g_focused == x) g_focused = NULL;
    for (int i = 0; i < x->ntex; i++) cui_image_destroy(g_ui, x->tex[i].tex);
    ghostty_render_state_image_iterator_free(x->images);
    ghostty_key_event_free(x->ev);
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
void term_exited(int64_t root, int slot, int gen, int status) {
    ui_term *x = term_get(root, slot, false);
    if (x && x->gen == gen) { x->exited = true; x->started = false; x->exit_status = status; }
}

/* slot -1: every terminal of the root (its folder has no project or thread any more) */
void term_forget(int64_t root, int slot) {
    for (ui_term **pp = &g_terms; *pp;) {
        ui_term *x = *pp;
        if (x->root == root && (slot < 0 || x->slot == slot)) { *pp = x->next; term_free(x); }
        else pp = &x->next;
    }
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
static GhosttyColorRgb ghostty_rgb(yc_color c) { return (GhosttyColorRgb){ (uint8_t)(c.r * 255 + 0.5f), (uint8_t)(c.g * 255 + 0.5f), (uint8_t)(c.b * 255 + 0.5f) }; }

static void apply_theme(ui_term *x) {
    const yc_palette *p = ui_pal();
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

static void paste(ui_term *x, cui_ctx *ui) {
    const char *clip = cui_get_clipboard_text(ui);
    if (!clip || !*clip) return;
    /* bracketed paste tells the shell this is pasted text, not typed commands */
    send_input(x, "\x1b[200~", 6);
    send_input(x, clip, strlen(clip));
    send_input(x, "\x1b[201~", 6);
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
        if (e->mods & CUI_MOD_SUPER) {
            if (e->key == CUI_KEY_V) { paste(x, ui); return true; }
            return false;
        }
        uint32_t cp;
        GhosttyKey k = map_key(e->key, &cp);
        if (k == GHOSTTY_KEY_UNIDENTIFIED) return false;
        bool printable = cp != 0 && !(e->mods & (CUI_MOD_CTRL | CUI_MOD_ALT));
        if (printable) return true;   /* the text event that follows carries it */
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

typedef struct { ui_term *x; cui_id id; float cw, ch, asc; bool focused; term_image *images; int nimages; float waiting; } term_paint;   /* waiting: the "Starting" line's opacity */

static cui_color rgb(GhosttyColorRgb c) { return (cui_color){ c.r, c.g, c.b, 255 }; }

static void paint_term(cui_ctx *ui, cui_rect r, void *user) {
    term_paint *p = user;
    ui_term *x = p->x;
    cui_wheel_region(ui, p->id, r);
    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors);
    /* the default background and text are the theme's, always: only cells a program colored use
     * the emulator's colors, so a terminal is never black before its colors arrive */
    const yc_palette *pal = ui_pal();
    colors.background = ghostty_rgb(pal->editor_bg);
    colors.foreground = ghostty_rgb(pal->text);
    cui_draw_rect(ui, r, CUI_CORNERS(0), rgb(colors.background));
    float ox = r.x + TERM_PAD, oy = r.y + TERM_PAD / 2;
    cui_push_clip(ui, r);
    if (ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &x->it) == GHOSTTY_SUCCESS) {
        int row = 0;
        while (ghostty_render_state_row_iterator_next(x->it)) {
            if (ghostty_render_state_row_get(x->it, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &x->cells) != GHOSTTY_SUCCESS) { row++; continue; }
            float y = oy + (float)row * p->ch;
            int col = 0;
            while (ghostty_render_state_row_cells_next(x->cells)) {
                float cx = ox + (float)col * p->cw;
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
                if (has_bg || selected) {
                    cui_color c = selected ? (cui_color){ 80, 110, 200, 255 } : rgb(bg);
                    cui_draw_rect(ui, (cui_rect){ cx, y, p->cw + 0.5f, p->ch + 0.5f }, CUI_CORNERS(0), c);
                }
                uint32_t glen = 0;
                ghostty_render_state_row_cells_get(x->cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN, &glen);
                if (glen && !(styled && (st.flags & GHOSTTY_STYLE_FLAG_INVISIBLE))) {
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
                    cui_draw_text(ui, CUI_FONT_MONO, TERM_FONT_SIZE, (cui_vec2){ cx, y }, fc, utf8, n);
                    if (styled && (st.flags & GHOSTTY_STYLE_FLAG_BOLD))   /* one mono weight: a second pass a hair to the right */
                        cui_draw_text(ui, CUI_FONT_MONO, TERM_FONT_SIZE, (cui_vec2){ cx + 0.6f, y }, fc, utf8, n);
                    if (styled && GHOSTTY_STYLE_UNDERLINE(st))
                        cui_draw_rect(ui, (cui_rect){ cx, y + p->ch - 2, p->cw, 1 }, CUI_CORNERS(0), fc);
                    if (styled && (st.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH))
                        cui_draw_rect(ui, (cui_rect){ cx, y + p->ch * 0.5f, p->cw, 1 }, CUI_CORNERS(0), fc);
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
    GhosttyRenderStateCursor cur = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    if (ghostty_render_state_get(x->rs, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cur) == GHOSTTY_SUCCESS && cur.visible && cur.viewport_has_value) {
        float cx = ox + (float)cur.viewport_x * p->cw, cy = oy + (float)cur.viewport_y * p->ch;
        cui_color cc = rgb(colors.foreground);
        if (!p->focused) cui_draw_rect_border(ui, (cui_rect){ cx, cy, p->cw, p->ch }, CUI_CORNERS(0), (cui_color){ 0, 0, 0, 0 }, cc, 1);
        else if (cur.visual_style == GHOSTTY_CURSOR_STYLE_BAR) cui_draw_rect(ui, (cui_rect){ cx, cy, 2, p->ch }, CUI_CORNERS(0), cc);
        else if (cur.visual_style == GHOSTTY_CURSOR_STYLE_UNDERLINE) cui_draw_rect(ui, (cui_rect){ cx, cy + p->ch - 2, p->cw, 2 }, CUI_CORNERS(0), cc);
        else { cc.a = 170; cui_draw_rect(ui, (cui_rect){ cx, cy, p->cw, p->ch }, CUI_CORNERS(0), cc); }
    }
    if (p->waiting > 0) {   /* started, nothing written yet */
        const yc_palette *pal = ui_pal();
        const char *what = x->command ? TR(term_starting_command) : TR(term_starting_shell);
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ ox, oy + 2 }, ui_c(yc_alpha(pal->text_dim, pal->text_dim.a * p->waiting)), what, -1);
    }
    cui_pop_clip(ui);
}

void term_view(cui_ctx *ui, int64_t root, int slot, float height) {
    ui_term *x = term_get(root, slot, true);
    if (!x) return;
    apply_theme(x);
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_MONO, TERM_FONT_SIZE, "M", 1);
    float cw = m.width > 0 ? m.width : 7.8f;
    float ch = ceilf(m.line_height > 0 ? m.line_height : TERM_FONT_SIZE * 1.3f);
    cui_push_id_int(ui, (int)root);
    cui_push_id_int(ui, slot);
    cui_id id = cui_make_id(ui, "term");
    bool focused = cui_focused_id(ui) == id && cui_window_focused(ui);
    g_focused = focused ? x : (g_focused == x ? NULL : g_focused);
    ghostty_render_state_update(x->rs, x->term);   /* also before it starts (its colors, not black) and after it ends (its output) */
    term_paint p = { x, id, cw, ch, m.ascent, focused, NULL, 0, 0 };
    if (x->started && !x->got_output) {   /* from 150 ms on, fading in */
        double age = cui_time(ui) - x->started_at;
        p.waiting = age < 0.15 ? 0 : age > 0.3 ? 1 : (float)((age - 0.15) / 0.15);
        cui_request_wakeup(ui, age < 0.15 ? (float)(0.15 - age) : 1.0f / 30);
    }
    if (x->started) p.images = collect_images(ui, x, cw, ch, &p.nimages);
    x->nimages_shown = p.nimages;
    cui_canvas_result r = cui_canvas_ex(ui, "term", CUI_FILL, CUI_PX(height), paint_term, &p, sizeof p,
                                        &(cui_canvas_opts){ .focusable = true, .component_input = true });
    if (r.clicked || x->want_focus) { cui_request_component_focus(ui, id); x->want_focus = false; }
    if (r.hovered) cui_set_cursor(ui, CUI_CURSOR_TEXT);
    /* size: from the canvas as laid out last frame */
    int cols = (int)((r.rect.w - TERM_PAD * 2) / cw), rows = (int)((r.rect.h - TERM_PAD) / ch);
    if (cols < 20) cols = 20;
    if (rows < 4) rows = 4;
    if (r.rect.w > 0 && (cols != x->cols || rows != x->rows || !x->started)) {
        if (cols != x->cols || rows != x->rows) {
            ghostty_terminal_resize(x->term, (uint16_t)cols, (uint16_t)rows, (uint32_t)cw, (uint32_t)ch);   /* a cell is cw x ch image pixels */
            x->cols = cols;
            x->rows = rows;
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
    cui_vec2 wheel;
    if (cui_wheel_take(ui, id, &wheel) && wheel.y != 0) {
        GhosttyTerminalScrollViewport sv = { .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA, .value = { .delta = (intptr_t)(-wheel.y * 3) } };
        ghostty_terminal_scroll_viewport(x->term, sv);
    }
    if (x->exited) {
        cui_row(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 6, .gap = 8, .align = CUI_ALIGN_CENTER) {
            char buf[64];
            if (x->command) TRF(buf, sizeof buf, term_command_exited, TN("status", x->exit_status));
            else TRF(buf, sizeof buf, term_shell_exited, TN("status", x->exit_status));
            kit_text(ui, buf, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            if (kit_button(ui, x->command ? "Run again" : "Restart", x->command ? TR(term_run_again) : TR(term_restart), KIT_BUTTON_NEUTRAL, true)) {

                x->exited = false;
                ghostty_terminal_reset(x->term);
                x->colors_for = 0;   /* the reset cleared them: set again at once */
                apply_theme(x);
            }
        }
    }
    cui_pop_id(ui);
    cui_pop_id(ui);
}
