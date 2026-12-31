/* Terminal output (libghostty-vt as ui/term/term.c sets it up, with media/image.c
 * decoding Kitty images): any bytes, in pieces, then everything the
 * panel reads back to draw a frame. Byte 0 sets the piece size and byte 1
 * the grid size, so resizes in the middle of a sequence are covered too. */
#include "media/image.h"
#include "base/util.h"
#include "ykit/term.h"
#include <ghostty/vt.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static uint8_t *ghostty_buf(void *u, size_t len) { return ghostty_alloc((const GhosttyAllocator *)u, len); }
static void ghostty_buf_free(void *u, uint8_t *p, size_t len) { ghostty_free((const GhosttyAllocator *)u, p, len); }

static bool decode_png(void *user, const GhosttyAllocator *allocator, const uint8_t *data, size_t len, GhosttySysImage *out) {
    (void)user;
    yb_png_alloc a = { ghostty_buf, ghostty_buf_free, (void *)allocator };
    return yb_decode_png(data, len, &a, &out->width, &out->height, &out->data, &out->data_len);
}

static void on_write_pty(GhosttyTerminal t, void *user, const uint8_t *data, size_t len) { (void)t; (void)user; (void)data; (void)len; }

/* the effects term.c installs: a title (OSC 0 / 2) and a notification (OSC 9 / 777) read and cleaned as it does */
static void on_title(GhosttyTerminal t, void *user) {
    (void)user;
    GhosttyString str = { 0 };
    char out[121];
    if (ghostty_terminal_get(t, GHOSTTY_TERMINAL_DATA_TITLE, &str) == GHOSTTY_SUCCESS) yb_clean_line(out, sizeof out, (const char *)str.ptr, str.len, 120);
}

static void on_note(GhosttyTerminal t, void *user, const GhosttyTerminalDesktopNotification *n) {
    (void)t; (void)user;
    char a[201], b[1001];
    yb_clean_line(a, sizeof a, (const char *)n->title.ptr, n->title.len, 200);
    yb_clean_line(b, sizeof b, (const char *)n->body.ptr, n->body.len, 1000);
}

static void on_bell(GhosttyTerminal t, void *user) { (void)t; (void)user; }

/* what the panel reads for a frame: every cell, the cursor, the image placements */
static void read_frame(GhosttyTerminal term, GhosttyRenderState rs, GhosttyRenderStateRowIterator it, GhosttyRenderStateRowCells cells,
                       GhosttyRenderStateImageIterator images) {
    ghostty_render_state_update(rs, term);
    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(rs, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors);
    if (ghostty_render_state_get(rs, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &it) == GHOSTTY_SUCCESS)
        while (ghostty_render_state_row_iterator_next(it)) {
            if (ghostty_render_state_row_get(it, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &cells) != GHOSTTY_SUCCESS) continue;
            while (ghostty_render_state_row_cells_next(cells)) {
                GhosttyColorRgb c;
                GhosttyStyle st;
                bool b = false;
                uint32_t glen = 0, cps[8];
                ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &c);
                ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR, &c);
                ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_HAS_STYLING, &b);
                if (b) ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &st);
                ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_SELECTED, &b);
                ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN, &glen);
                GhosttyCodepointBuffer gb = { .ptr = cps, .cap = 8 };
                if (glen) ghostty_render_state_row_cells_get(cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &gb);
            }
        }
    GhosttyRenderStateCursor cur = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    ghostty_render_state_get(rs, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cur);
    GhosttyKittyGraphics g = NULL;
    if (ghostty_terminal_get(term, GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &g) != GHOSTTY_SUCCESS || !g) return;
    if (ghostty_render_state_get(rs, GHOSTTY_RENDER_STATE_DATA_IMAGE_ITERATOR, &images) != GHOSTTY_SUCCESS) return;
    while (ghostty_render_state_image_iterator_next(images)) {
        uint32_t id = 0, w = 0, h = 0;
        GhosttyString px = { 0 };
        ghostty_render_state_image_get(images, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_ID, &id);
        GhosttyKittyGraphicsImage img = ghostty_kitty_graphics_image(g, id);
        if (!img) continue;
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_WIDTH, &w);
        ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_HEIGHT, &h);
        if (ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_PIXELS, &px) == GHOSTTY_SUCCESS && px.len)
            (void)((volatile const uint8_t *)px.ptr)[px.len - 1];   /* the pixels are readable to their end */
    }
}

/* One terminal for every input, reset in between, as the app keeps one per
 * thread. Creating and freeing a terminal per input made memory grow without
 * bound under AddressSanitizer only (libghostty-vt's allocations; a plain
 * build stays flat), which ended runs as out-of-memory. */
static struct {
    GhosttyTerminal term;
    GhosttyRenderState rs;
    GhosttyRenderStateRowIterator it;
    GhosttyRenderStateRowCells cells;
    GhosttyRenderStateImageIterator images;
} T;

static bool setup(void) {
    if (T.term) return true;
    ghostty_sys_set(GHOSTTY_SYS_OPT_DECODE_PNG, (const void *)decode_png);
    if (ghostty_terminal_new(NULL, &T.term, 80, 24) != GHOSTTY_SUCCESS) return false;
    ghostty_terminal_set(T.term, GHOSTTY_TERMINAL_OPT_WRITE_PTY, (const void *)on_write_pty);
    ghostty_terminal_set(T.term, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED, (const void *)on_title);
    ghostty_terminal_set(T.term, GHOSTTY_TERMINAL_OPT_BELL, (const void *)on_bell);
    ghostty_terminal_set(T.term, GHOSTTY_TERMINAL_OPT_DESKTOP_NOTIFICATION, (const void *)on_note);
    size_t lines = 200;
    ghostty_terminal_set(T.term, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &lines);
    uint64_t limit = 8u << 20;
    ghostty_terminal_set(T.term, GHOSTTY_TERMINAL_OPT_KITTY_IMAGE_STORAGE_LIMIT, &limit);
    ghostty_render_state_new(NULL, &T.rs);
    ghostty_render_state_row_iterator_new(NULL, &T.it);
    ghostty_render_state_row_cells_new(NULL, &T.cells);
    ghostty_render_state_image_iterator_new(NULL, &T.images);
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2 || !setup()) return 0;
    ghostty_terminal_reset(T.term);
    ghostty_terminal_resize(T.term, 80, 24, 8, 16);
    size_t piece = (size_t)data[0] % 128 + 1;
    for (size_t at = 2, k = 0; at < size; at += piece, k++) {
        ghostty_terminal_vt_write(T.term, data + at, at + piece <= size ? piece : size - at);
        if (k == 3) ghostty_terminal_resize(T.term, (uint16_t)(data[1] % 120 + 2), (uint16_t)(data[1] / 4 % 50 + 2), 8, 16);
        if (k % 8 == 0) read_frame(T.term, T.rs, T.it, T.cells, T.images);
    }
    read_frame(T.term, T.rs, T.it, T.cells, T.images);
    int from, to;   /* a web address in its text (ykit/term.h), wherever the pointer is */
    for (int at = 0, n = size < 4096 ? (int)size : 4096, step = 1 + n / 64; at < n; at += step)
        if (kit_term_url_at((const char *)data, n, at, &from, &to) && !(from >= 0 && from <= at && at < to && to <= n)) abort();
    return 0;
}
