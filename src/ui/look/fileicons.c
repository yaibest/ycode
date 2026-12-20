/* Folder and file icons of the file tree: a mark per kind of file, drawn in
 * lines like the other icons, in a color per kind (bright in dark themes,
 * dark in light ones). The kinds come from filekinds_table.c (generated from
 * Winc's tables by tools/winc-file-kinds.py); the rules with conditions are here.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/icons/files.rs
 * (folder, document, file, monogram) and crates/winc-app/src/theme/kinds.rs
 * (file_kind, document_kind, by_language), Apache-2.0. Modified: C. */
#include "ui/ui_internal.h"
#include "ui/look/filekinds.h"
#include "syntax/syntax.h"
#include "syntax/symbols.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI_F 3.14159265f
#define HALF_PI_F 1.57079633f
#define MARK_SCALE 1.55f
#define DOT 2.4f
#define FILE_W 12.0f

typedef yc_glyph glyph;
typedef yc_file_kind kind;

#define DOCKER_C { 0x5AA9E6, 0x1D63B8 }
#define YELLOW_C { 0xE0BD6A, 0x93700F }
#define DOC_C    { 0x8FB3D9, 0x44709E }
#define DIM_C    { 0x80858F, 0x8A8F99 }
#define GREY_C   { 0x9AA0AA, 0x5F6570 }
#define PYTHON_C { 0x6CA6E0, 0x2F6FB0 }
#define PLAIN_C  { 0x9AA0AA, 0x6B707A }

static const kind *lookup(const yc_file_kind_row *rows, int n, const char *key) {
    for (int i = 0; i < n; i++) if (!strcmp(rows[i].key, key)) return &rows[i].k;
    return NULL;
}

static bool ends(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcmp(s + n - m, suffix);
}

static const kind *by_extension(const char *ext) {
    static const kind data_dim = { G_DATA, NULL, DIM_C };
    const kind *k = lookup(yc_file_kinds_by_ext, yc_file_kinds_by_ext_count, ext);
    if (k) return k;
    if (ends(ext, "ignore")) return &data_dim;   /* the .xxxignore files: a path per line */
    return NULL;
}

yc_file_kind yc_file_kind_of(const char *name) {
    char lower[256];
    size_t n = strlen(name);
    if (n >= sizeof lower) n = sizeof lower - 1;
    for (size_t i = 0; i < n; i++) lower[i] = (char)tolower((unsigned char)name[i]);
    lower[n] = 0;
    char stem[256];
    yc_snprintf(stem, sizeof stem, "%s", lower);
    char *dot = strchr(stem, '.');
    if (dot) *dot = 0;
    const kind *w = lookup(yc_file_kinds_by_name, yc_file_kinds_by_name_count, lower);
    if (w) return *w;
    if (!strncmp(lower, "dockerfile.", 11) || ends(lower, ".dockerfile")) return (kind){ G_DOCKER, NULL, DOCKER_C };
    if ((!strcmp(stem, "docker-compose") || !strcmp(stem, "compose")) && (ends(lower, ".yml") || ends(lower, ".yaml")))
        return (kind){ G_DOCKER, NULL, DOCKER_C };
    if (!strncmp(stem, "requirements", 12) && (ends(lower, ".txt") || ends(lower, ".in"))) return (kind){ G_PACKAGE, NULL, PYTHON_C };
    if (!strncmp(lower, ".env.", 5)) return (kind){ G_KEY, NULL, YELLOW_C };
    /* a name like .bashrc with no other dot: the whole name after the dot is the extension */
    const char *ext = lower;
    if (lower[0] == '.' && !strchr(lower + 1, '.')) ext = lower + 1;
    else { const char *d = strrchr(lower, '.'); if (d) ext = d + 1; }
    const kind *known = by_extension(ext);
    kind lang;
    if (!known) {   /* a language the editor colors: its main extension's mark, or Code */
        const yc_language *l = ui_syn_detect(name);   /* (Y4: the person's languages too) */
        if (!yc_syn_is_plain(l)) {
            const kind *m = l->extensions && l->extensions[0] ? by_extension(l->extensions[0]) : NULL;
            lang = m ? *m : (kind){ G_CODE, NULL, GREY_C };
            known = &lang;
        }
    }
    /* documents known by name, when the extension says nothing more: copying.rs stays code */
    if (!known || known->g == G_TEXT || known->g == G_MARKDOWN) {
        if (!strncmp(stem, "license", 7) || !strncmp(stem, "licence", 7) || !strcmp(stem, "copying")) return (kind){ G_LICENSE, NULL, YELLOW_C };
        if (!strcmp(stem, "notice")) return (kind){ G_TEXT, NULL, DOC_C };
        if (!strncmp(stem, "readme", 6)) return (kind){ G_INFO, NULL, DOC_C };
    }
    return known ? *known : (kind){ G_PLAIN, NULL, PLAIN_C };
}

#define LINE(a, b, c, d) ((kit_stroke){ KIT_STROKE_LINE, { (a), (b), (c), (d), 0 } })
#define CIRCLE(x, y, r) ((kit_stroke){ KIT_STROKE_CIRCLE, { (x), (y), (r), 0, 0 } })
#define ARC(x, y, r, f, t) ((kit_stroke){ KIT_STROKE_ARC, { (x), (y), (r), (f), (t) } })

/* the folder, 15 x 12 with (x, y) its top left; open: the front tips forward */
void ui_icon_folder(cui_ctx *ui, float x, float y, bool open, cui_color c) {
    float h = KIT_STROKE_W / 2, l = x + h, t = y + h, r = x + 15 - h, b = y + 12 - h, cr = 2, tab_end = l + 5, lid = t + 2;
    kit_stroke s[12];
    int n = 0;
    s[n++] = LINE(l, b - cr, l, t + cr);
    s[n++] = ARC(l + cr, t + cr, cr, -PI_F, -HALF_PI_F);
    s[n++] = LINE(l + cr, t, tab_end, t);
    s[n++] = LINE(tab_end, t, tab_end + 1.5f, lid);
    s[n++] = LINE(tab_end + 1.5f, lid, r - cr, lid);
    s[n++] = ARC(r - cr, lid + cr, cr, -HALF_PI_F, 0);
    if (open) {
        float front = lid + 3;
        s[n++] = LINE(r, lid + cr, r, front);
        s[n++] = LINE(l + 2.75f, front, r + 0.25f, front);
        s[n++] = LINE(r + 0.25f, front, r - 2, b);
        s[n++] = LINE(r - 2, b, l + cr, b);
        s[n++] = ARC(l + cr, b - cr, cr, HALF_PI_F, PI_F);
        s[n++] = LINE(l + 2.75f, front, l + 0.4f, b - 0.75f);
    } else {
        s[n++] = LINE(r, lid + cr, r, b - cr);
        s[n++] = ARC(r - cr, b - cr, cr, 0, HALF_PI_F);
        s[n++] = LINE(r - cr, b, l + cr, b);
        s[n++] = ARC(l + cr, b - cr, cr, HALF_PI_F, PI_F);
    }
    kit_stroke_draw(ui, s, n, KIT_STROKE_W, c);
}

/* a sheet with a folded corner, w x h at (x, y) */
static void document(cui_ctx *ui, float x, float y, float w, float h, cui_color c) {
    float r = 3, fold = w * 0.3f, right = x + w, bottom = y + h;
    kit_stroke s[11] = {
        ARC(x + r, y + r, r, -PI_F, -HALF_PI_F), LINE(x + r, y, right - fold, y), LINE(right - fold, y, right, y + fold),
        LINE(right, y + fold, right, bottom - r), ARC(right - r, bottom - r, r, 0, HALF_PI_F), LINE(right - r, bottom, x + r, bottom),
        ARC(x + r, bottom - r, r, HALF_PI_F, PI_F), LINE(x, bottom - r, x, y + r),
        LINE(right - fold, y, right - fold, y + fold - r), ARC(right - fold + r, y + fold - r, r, HALF_PI_F, PI_F),
        LINE(right - fold + r, y + fold, right, y + fold),
    };
    kit_stroke_draw(ui, s, 11, KIT_STROKE_W, c);
}

/* letters drawn in lines on a 4 x 6 grid each, 1.5 apart, scaled to about 11 wide */
typedef struct { char ch; float w; int n; const float (*pts)[2]; const int *lens; } letter;

static const float LT[][2] = { { 0, 0 }, { 4, 0 }, { 2, 0 }, { 2, 6 } };
static const int LTn[] = { 2, 2 };
static const float LS[][2] = { { 4, 0.9f }, { 3.1f, 0 }, { 0.9f, 0 }, { 0, 0.9f }, { 0, 2.1f }, { 0.9f, 3 }, { 3.1f, 3 }, { 4, 3.9f }, { 4, 5.1f }, { 3.1f, 6 }, { 0.9f, 6 }, { 0, 5.1f } };
static const int LSn[] = { 12 };
static const float LJ[][2] = { { 4, 0 }, { 4, 4.8f }, { 2.8f, 6 }, { 1.2f, 6 }, { 0, 4.8f } };
static const int LJn[] = { 5 };
static const float LP[][2] = { { 0, 6 }, { 0, 0 }, { 3, 0 }, { 4, 1 }, { 4, 2 }, { 3, 3 }, { 0, 3 } };
static const int LPn[] = { 7 };
static const float LY[][2] = { { 0, 0 }, { 2, 3 }, { 4, 0 }, { 2, 3 }, { 2, 6 } };
static const int LYn[] = { 3, 2 };
static const float LG[][2] = { { 4, 1 }, { 3, 0 }, { 1, 0 }, { 0, 1 }, { 0, 5 }, { 1, 6 }, { 3, 6 }, { 4, 5 }, { 4, 3 }, { 2.25f, 3 } };
static const int LGn[] = { 10 };
static const float LO[][2] = { { 1, 0 }, { 3, 0 }, { 4, 1 }, { 4, 5 }, { 3, 6 }, { 1, 6 }, { 0, 5 }, { 0, 1 }, { 1, 0 } };
static const int LOn[] = { 9 };
static const float LR[][2] = { { 0, 6 }, { 0, 0 }, { 3, 0 }, { 4, 1 }, { 4, 2 }, { 3, 3 }, { 0, 3 }, { 2, 3 }, { 4, 6 } };
static const int LRn[] = { 7, 2 };
static const float LC[][2] = { { 4, 1 }, { 3, 0 }, { 1, 0 }, { 0, 1 }, { 0, 5 }, { 1, 6 }, { 3, 6 }, { 4, 5 } };
static const int LCn[] = { 8 };
static const float LK[][2] = { { 0, 0 }, { 0, 6 }, { 4, 0 }, { 0, 4 }, { 1.5f, 2.5f }, { 4, 6 } };
static const int LKn[] = { 2, 2, 2 };
static const float LB[][2] = { { 0, 3 }, { 0, 0 }, { 2.8f, 0 }, { 3.7f, 0.9f }, { 3.7f, 2.1f }, { 2.8f, 3 }, { 0, 3 },
                               { 0, 3 }, { 0, 6 }, { 3.1f, 6 }, { 4, 5.1f }, { 4, 3.9f }, { 3.1f, 3 } };
static const int LBn[] = { 7, 6 };
static const float LW[][2] = { { 0, 0 }, { 1, 6 }, { 2, 2.5f }, { 3, 6 }, { 4, 0 } };
static const int LWn[] = { 5 };
static const float LE[][2] = { { 4, 0 }, { 0, 0 }, { 0, 6 }, { 4, 6 }, { 0, 3 }, { 3, 3 } };
static const int LEn[] = { 4, 2 };
static const float LX[][2] = { { 0, 0 }, { 4, 6 }, { 4, 0 }, { 0, 6 } };
static const int LXn[] = { 2, 2 };
static const float LPLUS[][2] = { { 0, 3 }, { 2.5f, 3 }, { 1.25f, 1.75f }, { 1.25f, 4.25f } };
static const int LPLUSn[] = { 2, 2 };
static const float LHASH[][2] = { { 1, 1.25f }, { 0.6f, 5.25f }, { 2.4f, 1.25f }, { 2, 5.25f }, { 0, 2.5f }, { 3, 2.5f }, { 0, 4 }, { 3, 4 } };
static const int LHASHn[] = { 2, 2, 2, 2 };

static const letter LETTERS[] = {
    { 'T', 4, 2, LT, LTn }, { 'S', 4, 1, LS, LSn }, { 'J', 4, 1, LJ, LJn }, { 'P', 4, 1, LP, LPn }, { 'Y', 4, 2, LY, LYn },
    { 'G', 4, 1, LG, LGn }, { 'O', 4, 1, LO, LOn }, { 'R', 4, 2, LR, LRn }, { 'C', 4, 1, LC, LCn }, { 'K', 4, 3, LK, LKn },
    { 'B', 4, 2, LB, LBn }, { 'W', 4, 1, LW, LWn }, { 'E', 4, 2, LE, LEn }, { 'X', 4, 2, LX, LXn },
    { '+', 2.5f, 2, LPLUS, LPLUSn }, { '#', 3, 4, LHASH, LHASHn },
};

static const letter *letter_of(char ch) {
    for (size_t i = 0; i < sizeof LETTERS / sizeof LETTERS[0]; i++) if (LETTERS[i].ch == ch) return &LETTERS[i];
    return NULL;
}

static void monogram(cui_ctx *ui, const char *text, float cx, float cy, cui_color c) {
    const float GAP = 1.5f;
    float width = 0;
    int count = 0;
    for (const char *p = text; *p; p++) { const letter *l = letter_of(*p); width += l ? l->w : 4; count++; }
    width += GAP * (float)(count > 0 ? count - 1 : 0);
    float scale = fminf(11.0f / width, 1.3f), left = cx - width * scale / 2, top = cy - 3.0f * scale, x = 0;
    kit_stroke s[32];
    int n = 0;
    for (const char *p = text; *p; p++) {
        const letter *l = letter_of(*p);
        if (l) {
            int at = 0;
            for (int path = 0; path < l->n; path++) {
                for (int k = 0; k + 1 < l->lens[path] && n < 32; k++) {
                    const float *a = l->pts[at + k], *b = l->pts[at + k + 1];
                    s[n++] = LINE(left + (x + a[0]) * scale, top + a[1] * scale, left + (x + b[0]) * scale, top + b[1] * scale);
                }
                at += l->lens[path];
            }
        }
        x += (l ? l->w : 4) + GAP;
    }
    kit_stroke_draw(ui, s, n, KIT_STROKE_W, c);
}

/* the outline of a rounded rectangle: four sides and four corner arcs (Winc's rounded_outline) */
static int rounded_outline(kit_stroke *s, float x, float y, float w, float h, float r) {
    float right = x + w, bottom = y + h;
    s[0] = LINE(x + r, y, right - r, y);
    s[1] = ARC(right - r, y + r, r, -HALF_PI_F, 0);
    s[2] = LINE(right, y + r, right, bottom - r);
    s[3] = ARC(right - r, bottom - r, r, 0, HALF_PI_F);
    s[4] = LINE(right - r, bottom, x + r, bottom);
    s[5] = ARC(x + r, bottom - r, r, HALF_PI_F, PI_F);
    s[6] = LINE(x, bottom - r, x, y + r);
    s[7] = ARC(x + r, y + r, r, -PI_F, -HALF_PI_F);
    return 8;
}

/* the file's mark, centered in a 12 x 15 slot whose top left is (x, y) */
static void file_glyph(cui_ctx *ui, float x, float y, kind k, cui_color c) {
    float cx = x + FILE_W / 2, cy = y + 7.5f, s = MARK_SCALE;
#define L(x0, y0, x1, y1) LINE(cx + (x0) * s, cy + (y0) * s, cx + (x1) * s, cy + (y1) * s)
    switch (k.g) {
    case G_CODE: {
        kit_stroke m[4] = { L(-1.25f, -2.5f, -3.5f, 0), L(-3.5f, 0, -1.25f, 2.5f), L(1.25f, -2.5f, 3.5f, 0), L(3.5f, 0, 1.25f, 2.5f) };
        kit_stroke_draw(ui, m, 4, KIT_STROKE_W, c);
        break;
    }
    case G_TEXT: {
        document(ui, cx - 4.75f, cy - 6, 9.5f, 12, c);
        kit_stroke m[3] = { LINE(cx - 2.5f, cy - 1.5f, cx + 2.5f, cy - 1.5f), LINE(cx - 2.5f, cy + 1, cx + 2.5f, cy + 1),
                           LINE(cx - 2.5f, cy + 3.5f, cx + 0.75f, cy + 3.5f) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    case G_DATA: {
        kit_stroke keys[2] = { L(-2.75f, -1.5f, -2.75f, -1.5f), L(-2.75f, 1.75f, -2.75f, 1.75f) };
        kit_stroke vals[2] = { L(-0.5f, -1.5f, 3, -1.5f), L(-0.5f, 1.75f, 2, 1.75f) };
        kit_stroke_draw(ui, keys, 2, DOT, c);
        kit_stroke_draw(ui, vals, 2, KIT_STROKE_W, c);
        break;
    }
    case G_SHELL: {
        kit_stroke m[3] = { L(-3.25f, -2.25f, -1, 0), L(-1, 0, -3.25f, 2.25f), L(0.5f, 2.25f, 3.25f, 2.25f) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    case G_JSON: {
        for (int side = -1; side <= 1; side += 2) {
            float sd = (float)side;
            kit_stroke m[6] = { L(sd * 1, -3.5f, sd * 2, -3), L(sd * 2, -3, sd * 2, -0.75f), L(sd * 2, -0.75f, sd * 3, 0),
                               L(sd * 3, 0, sd * 2, 0.75f), L(sd * 2, 0.75f, sd * 2, 3), L(sd * 2, 3, sd * 1, 3.5f) };
            kit_stroke_draw(ui, m, 6, KIT_STROKE_W, c);
        }
        break;
    }
    case G_MARKDOWN: {
        kit_stroke m[4] = { L(-0.75f, -3.25f, -1.5f, 3.25f), L(1.75f, -3.25f, 1, 3.25f), L(-3, -1.25f, 3.25f, -1.25f), L(-3.25f, 1.25f, 3, 1.25f) };
        kit_stroke_draw(ui, m, 4, KIT_STROKE_W, c);
        break;
    }
    case G_GIT: {
        float node = 1.1f, tx = cx + 2.25f * s, ty = cy - 2.25f * s, bx = cx - 2.25f * s, by = cy + 2.25f * s;
        float ax = cx + (-2.25f + node) * s, ay = cy + (-2.25f + node) * s;
        kit_stroke m[4] = { L(-2.25f, -3.75f, -2.25f, 2.25f - node), CIRCLE(tx, ty, node * s), CIRCLE(bx, by, node * s),
                           ARC(ax, ay, (2.25f + 2.25f - node) * s, 0, HALF_PI_F) };
        kit_stroke_draw(ui, m, 4, KIT_STROKE_W, c);
        break;
    }
    case G_CONFIG: {
        float root = 4.1f, tip = 5.7f, hub = 1.6f, step = PI_F / 4, base = step * 0.3f, top = step * 0.17f;
        float pts[32][2];
        for (int j = 0; j < 32; j++) {
            float a = (float)(j / 4) * step, ang = j % 4 == 0 ? a - base : j % 4 == 1 ? a - top : j % 4 == 2 ? a + top : a + base;
            float rr = j % 4 == 1 || j % 4 == 2 ? tip : root;
            pts[j][0] = cx + rr * cosf(ang);
            pts[j][1] = cy + rr * sinf(ang);
        }
        kit_stroke m[33];
        for (int i = 0; i < 32; i++) m[i] = LINE(pts[i][0], pts[i][1], pts[(i + 1) % 32][0], pts[(i + 1) % 32][1]);
        m[32] = CIRCLE(cx, cy, hub);
        kit_stroke_draw(ui, m, 33, KIT_STROKE_W, c);
        break;
    }
    case G_INFO: {
        kit_stroke dot[1] = { L(0, -3, 0, -3) }, m[3] = { L(-1, -0.75f, 0, -0.75f), L(0, -0.75f, 0, 3), L(-1.25f, 3, 1.25f, 3) };
        kit_stroke_draw(ui, dot, 1, DOT, c);
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    case G_IMAGE: {   /* a rounded frame with mountains and a sun; the mountains stand on its bottom edge */
        kit_stroke m[12];
        int n = rounded_outline(m, cx - 3.5f * s, cy - 3.25f * s, 7 * s, 6.5f * s, 1.5f);
        m[n++] = L(-3.5f, 2.5f, -1, -0.25f);
        m[n++] = L(-1, -0.25f, 1, 1.75f);
        m[n++] = L(1, 1.75f, 2, 0.75f);
        m[n++] = L(2, 0.75f, 3.5f, 2.25f);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        kit_stroke sun[1] = { L(1.5f, -1.5f, 1.5f, -1.5f) };
        kit_stroke_draw(ui, sun, 1, DOT - 0.4f, c);
        break;
    }
    case G_ARCHIVE: {   /* a rounded box with a zip down the middle, its pull below */
        kit_stroke m[11];
        int n = rounded_outline(m, cx - 3.5f * s, cy - 3.5f * s, 7 * s, 7 * s, 1.5f);
        m[n++] = L(-0.6f, -3.5f, 0, -3.5f);
        m[n++] = L(-0.6f, -2.25f, 0.6f, -2.25f);
        m[n++] = L(-0.6f, -1, 0.6f, -1);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        cui_draw_rect(ui, (cui_rect){ cx - 1 * s, cy + 0.5f * s, 2 * s, 2.25f * s }, CUI_CORNERS(0.75f), c);
        break;
    }
    case G_AUDIO: {
        kit_stroke m[2] = { L(0.75f, 2, 0.75f, -3.25f), L(0.75f, -3.25f, 3, -2.25f) }, head[1] = { L(-0.9f, 2.25f, -0.9f, 2.25f) };
        kit_stroke_draw(ui, m, 2, KIT_STROKE_W, c);
        kit_stroke_draw(ui, head, 1, DOT + 1, c);
        break;
    }
    case G_VIDEO: {   /* a rounded screen with a play triangle */
        kit_stroke m[11];
        int n = rounded_outline(m, cx - 3.5f * s, cy - 3 * s, 7 * s, 6 * s, 1.5f);
        m[n++] = L(-1, -1.5f, -1, 1.5f);
        m[n++] = L(-1, -1.5f, 1.75f, 0);
        m[n++] = L(1.75f, 0, -1, 1.5f);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        break;
    }
    case G_FONT: {
        kit_stroke m[3] = { L(-3.25f, 3, 0, -3.25f), L(0, -3.25f, 3.25f, 3), L(-1.75f, 0.75f, 1.75f, 0.75f) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    case G_BINARY: {   /* the sheet with two rows of three dots */
        document(ui, cx - 4.75f, cy - 6, 9.5f, 12, c);
        kit_stroke d[6];
        const float at[6][2] = { { -2.25f, -0.25f }, { 0, -0.25f }, { 2.25f, -0.25f }, { -2.25f, 2.5f }, { 0, 2.5f }, { 2.25f, 2.5f } };
        for (int i = 0; i < 6; i++) d[i] = LINE(cx + at[i][0], cy + at[i][1], cx + at[i][0], cy + at[i][1]);
        kit_stroke_draw(ui, d, 6, 1.75f, c);
        break;
    }
    case G_LOCK: {
        kit_stroke m[11] = { ARC(cx, cy - 1.25f * s, 1.75f * s, -PI_F, 0), L(-1.75f, -1.25f, -1.75f, 0), L(1.75f, -1.25f, 1.75f, 0) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        int n = rounded_outline(m, cx - 3 * s, cy, 6 * s, 3.75f * s, 1);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        break;
    }
    case G_DOCKER: {   /* three containers below, two above (small solid squares), a hull under them */
        const float at[5][2] = { { -2.4f, 0.6f }, { 0, 0.6f }, { 2.4f, 0.6f }, { -1.2f, -1.8f }, { 1.2f, -1.8f } };
        float sz = 2 * s;
        for (int i = 0; i < 5; i++)
            cui_draw_rect(ui, (cui_rect){ cx + at[i][0] * s - sz / 2, cy + at[i][1] * s - sz / 2, sz, sz }, CUI_CORNERS(0.4f), c);
        kit_stroke hull[1] = { L(-3.5f, 3, 3.5f, 3) };
        kit_stroke_draw(ui, hull, 1, KIT_STROKE_W, c);
        break;
    }
    case G_LICENSE: {
        kit_stroke m[3] = { CIRCLE(cx, cy - 1 * s, 2.25f * s), L(-1.1f, 1, -1.75f, 3.5f), L(1.1f, 1, 1.75f, 3.5f) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    case G_KEY: {
        kit_stroke m[3] = { CIRCLE(cx - 1.5f * s, cy - 1.5f * s, 1.6f * s), L(-0.35f, -0.35f, 3, 3), L(1.75f, 1.75f, 2.75f, 0.75f) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    case G_PACKAGE: {
        kit_stroke m[9] = { L(0, -3.5f, 3, -1.75f), L(3, -1.75f, 3, 1.75f), L(3, 1.75f, 0, 3.5f), L(0, 3.5f, -3, 1.75f), L(-3, 1.75f, -3, -1.75f),
                           L(-3, -1.75f, 0, -3.5f), L(-3, -1.75f, 0, 0), L(0, 0, 3, -1.75f), L(0, 0, 0, 3.5f) };
        kit_stroke_draw(ui, m, 9, KIT_STROKE_W, c);
        break;
    }
    case G_TABLE: {
        kit_stroke m[7] = { L(-3.25f, -3, 3.25f, -3), L(3.25f, -3, 3.25f, 3), L(3.25f, 3, -3.25f, 3), L(-3.25f, 3, -3.25f, -3),
                           L(-3.25f, -0.75f, 3.25f, -0.75f), L(-3.25f, 1.25f, 3.25f, 1.25f), L(-0.5f, -3, -0.5f, 3) };
        kit_stroke_draw(ui, m, 7, KIT_STROKE_W, c);
        break;
    }
    case G_DATABASE: {   /* a cylinder: a whole ellipse on top, half of one below, two sides; ellipses as 10 segments each */
        const float rx = 3, ry = 1.2f;
        kit_stroke m[22];
        int n = 0;
        for (int e = 0; e < 2; e++) {
            float y = e ? 2.5f : -2.5f, from = 0, to = e ? PI_F : 2 * PI_F;
            for (int i = 0; i < 10; i++) {
                float a0 = from + (to - from) * (float)i / 10, a1 = from + (to - from) * (float)(i + 1) / 10;
                m[n++] = L(rx * cosf(a0), y + ry * sinf(a0), rx * cosf(a1), y + ry * sinf(a1));
            }
        }
        m[n++] = L(-rx, -2.5f, -rx, 2.5f);
        m[n++] = L(rx, -2.5f, rx, 2.5f);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        break;
    }
    case G_JAVA: {   /* a cup wider at the top, a handle on the right, two wisps of steam */
        kit_stroke m[9] = { L(-3.25f, -0.5f, 1.75f, -0.5f), L(-3.25f, -0.5f, -2.5f, 3), L(-2.5f, 3, 1, 3), L(1, 3, 1.75f, -0.5f),
                           ARC(cx + 2 * s, cy + 0.9f * s, 1.1f * s, -HALF_PI_F, HALF_PI_F),
                           L(-1.6f, -2, -1, -3), L(-1, -3, -1.6f, -4), L(0.3f, -2, 0.9f, -3), L(0.9f, -3, 0.3f, -4) };
        kit_stroke_draw(ui, m, 9, KIT_STROKE_W, c);
        break;
    }
    case G_PROJECT: {   /* a rounded block below, two shorter layers above it */
        kit_stroke m[10];
        int n = rounded_outline(m, cx - 3.5f * s, cy - 0.25f * s, 7 * s, 3.75f * s, 1.5f);
        m[n++] = L(-2.5f, -1.75f, 2.5f, -1.75f);
        m[n++] = L(-1.5f, -3.25f, 1.5f, -3.25f);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        break;
    }
    case G_LETTERS: monogram(ui, k.letters, cx, cy, c); break;
    default: document(ui, cx - 4.75f, cy - 6, 9.5f, 12, c); break;
    }
#undef L
}

/* (x, cy): the slot's left edge and the row's icon center */
void ui_icon_file(cui_ctx *ui, float x, float cy, const char *name, bool dark) { ui_icon_file_faded(ui, x, cy, name, dark, 1); }

void ui_icon_file_faded(cui_ctx *ui, float x, float cy, const char *name, bool dark, float alpha) {
    kind k = yc_file_kind_of(name);
    uint32_t v = k.color[dark ? 0 : 1];
    uint8_t a = (uint8_t)roundf(255 * (alpha < 0 ? 0 : alpha > 1 ? 1 : alpha));
    file_glyph(ui, x, cy - 7.5f, k, (cui_color){ (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, a });
}

/* the outline's symbol marks, in the file marks' slot (Winc's icons/symbols.rs): (x, y) the slot's top left */
void ui_icon_symbol(cui_ctx *ui, float x, float y, int kind, cui_color c) {
    float cx = x + FILE_W / 2, cy = y + 7.5f, s = MARK_SCALE;
#define L(x0, y0, x1, y1) LINE(cx + (x0) * s, cy + (y0) * s, cx + (x1) * s, cy + (y1) * s)
    switch (kind) {
    case YC_SYM_FUNCTION: case YC_SYM_METHOD: {   /* a cube: the hexagon and three edges from the middle */
        const float w = 3, h = 1.75f;
        kit_stroke m[9] = { L(0, -2 * h, w, -h), L(w, -h, w, h), L(w, h, 0, 2 * h), L(0, 2 * h, -w, h), L(-w, h, -w, -h), L(-w, -h, 0, -2 * h),
                           L(-w, -h, 0, 0), L(0, 0, w, -h), L(0, 0, 0, 2 * h) };
        kit_stroke_draw(ui, m, 9, KIT_STROKE_W, c);
        break;
    }
    case YC_SYM_TYPE: {   /* a card with a header line */
        kit_stroke m[9];
        float w = 6 * s, h = 6 * s;
        int n = rounded_outline(m, cx - w / 2, cy - h / 2, w, h, 1.5f);
        m[n++] = L(-3, -1, 3, -1);
        kit_stroke_draw(ui, m, n, KIT_STROKE_W, c);
        break;
    }
    case YC_SYM_MODULE:
        for (int side = -1; side <= 1; side += 2) {   /* braces */
            float sd = (float)side;
            kit_stroke m[6] = { L(sd * 1, -3.5f, sd * 2, -3), L(sd * 2, -3, sd * 2, -0.75f), L(sd * 2, -0.75f, sd * 3, 0),
                               L(sd * 3, 0, sd * 2, 0.75f), L(sd * 2, 0.75f, sd * 2, 3), L(sd * 2, 3, sd * 1, 3.5f) };
            kit_stroke_draw(ui, m, 6, KIT_STROKE_W, c);
        }
        break;
    case YC_SYM_VARIABLE: {   /* a circle with a dot */
        kit_stroke ring[1] = { CIRCLE(cx, cy, 3 * s) }, dot[1] = { LINE(cx, cy, cx, cy) };
        kit_stroke_draw(ui, ring, 1, KIT_STROKE_W, c);
        kit_stroke_draw(ui, dot, 1, DOT, c);
        break;
    }
    case YC_SYM_HEADING: {   /* lines of text, the last short */
        kit_stroke m[3] = { L(-3.25f, -2.5f, 3.25f, -2.5f), L(-3.25f, 0, 3.25f, 0), L(-3.25f, 2.5f, 1, 2.5f) };
        kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        break;
    }
    default:
        for (int side = -1; side <= 1; side += 2) {   /* brackets */
            float sd = (float)side;
            kit_stroke m[3] = { L(sd * 1.25f, -3.25f, sd * 3, -3.25f), L(sd * 3, -3.25f, sd * 3, 3.25f), L(sd * 3, 3.25f, sd * 1.25f, 3.25f) };
            kit_stroke_draw(ui, m, 3, KIT_STROKE_W, c);
        }
    }
#undef L
}
