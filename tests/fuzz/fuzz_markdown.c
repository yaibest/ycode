/* A Markdown file in the preview (CUI's cui_markdown with HTML on, as editor/mdpreview.c draws it): whatever the bytes
 * (tags not closed, nested past the depth, a comment with no end, a table of rows of nothing, NULs), a frame builds
 * and lays out, and the pictures asked for have sources and alt texts that can be read whole.
 * Byte 0: the column's width (narrow ones stack a table's cells) and whether the pictures are taken. Its lowest two bits also
 * choose how it is drawn: as a file (HTML), as an answer (inline HTML, code as links), as one still arriving, and as a
 * file's section with the whole text as its definitions.
 * Each text is also edited (cui_markdown_opts.edit): the caret at a byte the text chooses, a selection, sometimes a composition,
 * and the layout asked about points and offsets: what it answers is always inside the text, and stepping always ends. */
#include <cui/cui.h>
#include <cui/cui_render.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static volatile unsigned sink;

static bool readable(const char *p, int n) {   /* every byte read (ASan says when one is not the text's or the frame's) */
    if (n < 0 || n > (1 << 20) || (n && !p)) return false;
    for (int i = 0; i < n; i++) sink += (unsigned char)p[i];
    return true;
}

static bool picture(cui_ctx *ui, void *user, const char *src, int slen, const char *alt, int alen, float max_w) {
    bool take = *(bool *)user;
    if (!readable(src, slen) || slen <= 0 || !readable(alt, alen) || !(max_w >= 0) || max_w > 1e6f) abort();
    if (take) cui_box(ui, .width = CUI_PX(max_w < 64 ? max_w : 64), .height = CUI_PX(20)) {}
    return take;
}

static bool inline_picture(cui_ctx *ui, void *user, const char *src, int slen, cui_md_picture *out) {
    (void)ui;
    if (!readable(src, slen) || slen <= 0) abort();
    if (!*(bool *)user) return false;
    out->tex = 1;
    out->w = 30;
    out->h = 30;
    return true;
}

static bool code_link(cui_ctx *ui, void *user, const char *code, int len) {
    (void)ui;
    (void)user;
    if (!readable(code, len)) abort();
    return len & 1;
}

/* the text with a caret in it: laid out, walked by stops and rows */
static void edited(cui_ctx *ui, const char *text, int len, float width, bool take) {
    unsigned h = 2166136261u;
    for (int i = 0; i < len; i++) h = (h ^ (unsigned char)text[i]) * 16777619u;
    int at = len ? (int)(h % (unsigned)(len + 1)) : 0, other = len ? (int)((h >> 8) % (unsigned)(len + 1)) : 0;
    cui_md_edit e = { .caret = at, .reveal = h & 1 << 20 ? other : at, .focused = true, .upstream = (h & 1 << 21) != 0 };
    if (h & 1 << 22) { e.sel_from = at < other ? at : other; e.sel_to = at < other ? other : at; }
    if (h & 1 << 23) { e.preedit = "ni *h"; e.preedit_caret = 3; }
    for (int frame = 0; frame < 2; frame++) {
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_column(ui, .width = CUI_PX(width)) {
            cui_markdown(ui, "ed", len ? text : "", .length = len, .html = (h & 1 << 24) != 0, .edit = &e, .image = picture, .image_user = &take, .inline_image = inline_picture, .inline_image_user = &take);
        }
        cui_end_frame(ui);
    }
    cui_rect r;
    cui_md_pos p;
    if (cui_markdown_caret(ui, "ed", at, false, &r) && !(r.h > 0 && r.x > -1e6f && r.x < 1e6f)) abort();
    for (int k = 0; k < 8; k++)
        if (cui_markdown_hit(ui, "ed", (cui_vec2){ (float)((h >> k) % 900), (float)((h >> (k + 3)) % 700) }, &p) && (p.offset < 0 || p.offset > len)) abort();
    if (cui_markdown_row_edge(ui, "ed", at, false, true, &p) && (p.offset < 0 || p.offset > len)) abort();
    int steps = 0;
    for (int o = 0; (o = cui_markdown_stop(ui, "ed", o, 1)) >= 0; steps++) if (o > len || steps > len + 1) abort();
    steps = 0;
    for (int o = len; (o = cui_markdown_stop(ui, "ed", o, -1)) >= 0; steps++) if (o > len || steps > len + 1) abort();
    steps = 0;
    p = (cui_md_pos){ -1, false };
    while (steps < 64 && cui_markdown_row(ui, "ed", p.offset, p.upstream, true, 40, &p)) { if (p.offset < 0 || p.offset > len) abort(); steps++; }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static cui_sw_renderer *sw;
    static cui_ctx *ui;
    if (size < 1 || size > (1 << 16)) return 0;
    if (!sw) sw = cui_sw_create();
    if (!ui) {
        ui = cui_create(&(cui_ctx_desc){ .renderer = cui_sw_iface(sw) });
        cui_set_viewport(ui, 900, 700, 1);
        cui_set_reduced_motion(ui, true);
    }
    float width = 80 + (float)(data[0] & 0x7f) * 7;
    bool take = data[0] & 0x80;
    char *text = malloc(size > 1 ? size - 1 : 1);   /* (exactly the text's bytes: a read past them is ASan's) */
    if (!text) return 0;
    memcpy(text, data + 1, size - 1);
    int how = data[0] & 3;
    for (int frame = 0; frame < 2; frame++) {
        cui_begin_frame(ui, 1.0f / 60.0f);
        cui_column(ui, .width = CUI_PX(width)) {
            cui_markdown(ui, "md", size > 1 ? text : "", .length = (int)(size - 1), .html = how == 0 || how == 3, .inline_html = how == 1 || how == 2, .streaming = how == 2,
                         .tasks_read_only = how != 0, .code_link = how ? code_link : NULL, .definitions = how == 3 && size > 1 ? text : NULL,
                         .definitions_length = how == 3 ? (int)(size - 1) : 0, .image = picture, .image_user = &take,
                         .inline_image = inline_picture, .inline_image_user = &take);
        }
        cui_end_frame(ui);
    }
    if (size <= 8192) edited(ui, text, (int)(size - 1), width, take);   /* (stepping is per byte: long texts would only be slow) */
    free(text);
    return 0;
}
