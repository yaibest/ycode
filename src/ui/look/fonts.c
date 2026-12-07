/* System fonts for what CUI's embedded fonts (Latin only) cannot draw.
 *
 * At start, a Chinese font becomes the fallback of every text role: the
 * regular face backs Body and Mono, the medium face (or the regular one when
 * there is none) backs Medium and Display. YCODE_CJK_FONT=<file> (and
 * YCODE_CJK_FACE=<PostScript name or index>) picks it instead.
 *
 * Every other script works the way mature toolkits do it, per character:
 * CUI reports each character no loaded font has (cui_missing_glyphs), and
 * before the frame is built ui_fonts_frame asks the system which font has it
 * and loads that. CUI's glyph lookup tries every loaded font, so these need
 * no fallback links; they come in the regular weight only.
 *
 * The files are mapped, not read: system collections run to 20-80 MB and
 * only the glyphs drawn are paged in.
 *
 * The editor's and the terminal's fonts can be chosen (settings: editor.fontFamily,
 * terminal.fontFamily; ui_fonts_use): the editor's takes the code role (the diff, code blocks and
 * the editor draw with it), the terminal's is a font of its own (ui_term_face), the editor's when
 * none is chosen. A chosen font gets the Chinese fallback too. CUI keeps a font loaded until the
 * window closes, so at most FONTS_MAX_CHOSEN are loaded a run; a pick past that waits for the next
 * start. */
#include "os/filemap.h"
#include "os/sysfont.h"
#include "ui/look/fontface.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FONTS_MAX_MAPS 40      /* font files mapped */
#define FONTS_MAX_LOADED 32    /* faces loaded for missing characters */
#define FONTS_PER_FRAME 32     /* missing characters looked up per frame */
#define FONTS_FRAME_BUDGET 0.03   /* seconds of lookups per frame; the rest wait a frame */
#define FONTS_MAX_CHOSEN 8     /* fonts picked in the settings loaded this run; past it a pick waits for the next start (UI_FONT_FULL) */

typedef struct { const unsigned char *data; size_t size; int face; } loaded_face;

static struct {
    struct { char path[1024]; const void *data; size_t size; } maps[FONTS_MAX_MAPS];
    int nmaps;
    char name[2][128];   /* the Chinese faces in use, "" when none */
    loaded_face loaded[FONTS_MAX_LOADED];   /* every face loaded, the Chinese ones first */
    int nloaded;
    int found, missed;   /* characters a font was loaded for, and those none has */
    double seconds, slowest;   /* spent looking fonts up, in all and in one frame */
    uint32_t pending[FONTS_PER_FRAME];   /* reported, not looked up yet (out of time) */
    int npending;
    float optical[2];    /* (x-height + cap height) / 4, per em: the interface font, the code font */
    cui_font cjk;        /* the Chinese regular face: every chosen font's fallback; -1 none */
    cui_font default_mono;   /* the system's code font (interface_fonts), -1 CUI's own */
    float default_optical;
    char default_family[128];
    struct { char path[1024]; int face; cui_font font; float optical; } chosen[FONTS_MAX_CHOSEN];
    int nchosen;
    int status[2];       /* UI_FONT_* of the editor's and the terminal's last ui_fonts_use */
} F = { .cjk = -1, .default_mono = -1 };

cui_font ui_term_face = CUI_FONT_MONO;

/* Where text goes in a row, as Winc places it (crates/winc-app/src/view.rs,
 * ui_baseline and optical_center, Apache-2.0): the baseline at the row's middle
 * plus the font's optical center, (x-height + cap height) / 4, rounded; so
 * lowercase letters sit level with icons and buttons. Returns the y to draw at. */
float ui_text_top(cui_ctx *ui, cui_font font, float size, float row_y, float row_h) {
    float k = F.optical[font == CUI_FONT_MONO];
    if (k <= 0) k = 0.3127f;   /* SF Pro's */
    float baseline = floorf(row_y + row_h / 2 + k * size + 0.5f);
    cui_text_metrics m = cui_measure_text(ui, font, size, "x", 1);
    return baseline - m.ascent;
}

/* an icon's center in a row, level with the row's text (Winc's icon_center_y): to half pixels */
float ui_icon_center_y(cui_ctx *ui, float size, float row_y, float row_h) {
    float k = F.optical[0] > 0 ? F.optical[0] : 0.3127f;
    float baseline = floorf(row_y + row_h / 2 + k * size + 0.5f);
    (void)ui;
    return floorf((baseline - k * size) * 2 + 0.5f) / 2;
}

/* Where a line of code goes in its line box (Winc's editor rows, view/editor/area/line.rs,
 * and baseline_in in view.rs): the baseline at the box's top plus half what is
 * left of the line height beside ascent and descent, plus the ascent, rounded. */
float ui_line_top(cui_ctx *ui, cui_font font, float size, float y, float lh) {
    cui_text_metrics m = cui_measure_text(ui, font, size, "x", 1);
    float descent = m.descent < 0 ? -m.descent : m.descent;
    float baseline = floorf(y + (lh - (m.ascent + descent)) / 2 + m.ascent + 0.5f);
    return baseline - m.ascent;
}

static const void *map_once(const char *path, size_t *size) {
    for (int i = 0; i < F.nmaps; i++)
        if (!strcmp(F.maps[i].path, path)) { *size = F.maps[i].size; return F.maps[i].data; }
    if (F.nmaps == FONTS_MAX_MAPS) return NULL;
    const void *d = yc_file_map(path, size);
    if (!d) return NULL;
    yc_snprintf(F.maps[F.nmaps].path, sizeof F.maps[F.nmaps].path, "%s", path);
    F.maps[F.nmaps].data = d;
    F.maps[F.nmaps].size = *size;
    F.nmaps++;
    return d;
}

/* the first candidate that maps, has the face and loads */
static cui_font load_first(cui_ctx *ui, const yc_sysfont *c, int n, char *name, size_t name_cap) {
    for (int i = 0; i < n; i++) {
        size_t size;
        const unsigned char *d = map_once(c[i].path, &size);
        if (!d) continue;
        int face = yc_font_face_find(d, size, c[i].psname);
        if (face < 0 && c[i].face >= 0 && yc_font_face_usable(d, size, c[i].face)) face = c[i].face;
        if (face < 0) continue;
        cui_font f = cui_font_load_memory_face(ui, d, size, false, face);
        if (f < 0) continue;
        if (F.nloaded < FONTS_MAX_LOADED) F.loaded[F.nloaded++] = (loaded_face){ d, size, face };
        if (c[i].psname[0]) yc_snprintf(name, name_cap, "%s", c[i].psname);
        else yc_snprintf(name, name_cap, "%s#%d", c[i].path, face);
        return f;
    }
    return -1;
}

static int candidates(int medium, yc_sysfont *out) {
    const char *file = getenv("YCODE_CJK_FONT");
    if (!file || !*file) return yc_sysfont_chinese(medium, out, YC_SYSFONT_MAX);
    if (medium) return 0;   /* the chosen font serves both weights */
    const char *face = getenv("YCODE_CJK_FACE");
    char *end = NULL;
    long index = face && *face ? strtol(face, &end, 10) : 0;
    bool numeric = !face || !*face || (end && !*end);
    yc_snprintf(out->path, sizeof out->path, "%s", file);
    yc_snprintf(out->psname, sizeof out->psname, "%s", numeric ? "" : face);
    out->face = numeric ? (int)index : -1;
    return 1;
}

/* The system's interface and code fonts take CUI's roles, as in Winc: SF Pro
 * and SF Mono on macOS (one weight, 400, for every role: stb_truetype draws
 * a variable font's default instance). YCODE_SYSTEM_FONTS=0 keeps CUI's own. */
static void interface_fonts(cui_ctx *ui) {
    const char *env = getenv("YCODE_SYSTEM_FONTS");
    if (env && !strcmp(env, "0")) return;
    for (int mono = 0; mono < 2; mono++) {
        yc_sysfont c[YC_SYSFONT_MAX];
        int n = yc_sysfont_interface(mono, c, YC_SYSFONT_MAX);
        for (int i = 0; i < n; i++) {
            size_t size;
            const unsigned char *d = map_once(c[i].path, &size);
            if (!d) continue;
            int face = c[i].psname[0] ? yc_font_face_find(d, size, c[i].psname) : c[i].face < 0 ? 0 : c[i].face;
            if (face < 0 || !yc_font_face_usable(d, size, face)) continue;
            cui_font f = cui_font_load_memory_face(ui, d, size, false, face);
            if (f < 0) continue;
            cui_font_set_plain_advances(ui, f, true);   /* Winc lays text out by advances alone: no kerning, no tracking */
            if (F.nloaded < FONTS_MAX_LOADED) F.loaded[F.nloaded++] = (loaded_face){ d, size, face };
            int upm, xh, ch;
            if (yc_font_face_heights(d, size, face, &upm, &xh, &ch)) F.optical[mono] = (float)(xh + ch) / (float)upm / 4.0f;
            if (mono) {
                cui_font_set_role(ui, CUI_FONT_MONO, f);
                F.default_mono = f;
                F.default_optical = F.optical[1];
                yc_face_info fi;
                if (yc_font_face_info(d, size, face, &fi)) yc_snprintf(F.default_family, sizeof F.default_family, "%s", fi.family);
            }
            else {
                cui_font_set_role(ui, CUI_FONT_BODY, f);
                cui_font_set_role(ui, CUI_FONT_MEDIUM, f);
                cui_font_set_role(ui, CUI_FONT_DISPLAY, f);
            }
            break;
        }
    }
}

void ui_fonts_install(cui_ctx *ui) {
    interface_fonts(ui);
    yc_sysfont c[YC_SYSFONT_MAX];
    cui_font regular = load_first(ui, c, candidates(0, c), F.name[0], sizeof F.name[0]);
    if (regular < 0) { fprintf(stderr, "ycode: no Chinese font found; Chinese text will not show\n"); return; }
    cui_font medium = load_first(ui, c, candidates(1, c), F.name[1], sizeof F.name[1]);
    if (medium < 0) { medium = regular; yc_snprintf(F.name[1], sizeof F.name[1], "%s", F.name[0]); }
    F.cjk = regular;
    cui_font_add_fallback(ui, CUI_FONT_BODY, regular);
    cui_font_add_fallback(ui, CUI_FONT_MONO, regular);
    cui_font_add_fallback(ui, CUI_FONT_MEDIUM, medium);
    cui_font_add_fallback(ui, CUI_FONT_DISPLAY, medium);
}

/* ---- the chosen fonts ---- */

/* face `face` of the file, loaded once a run (with the Chinese fallback); -1 when it cannot be or
 * when FONTS_MAX_CHOSEN are loaded already (*full) */
static int load_chosen(cui_ctx *ui, const char *path, int face, const char *family, bool *full) {
    *full = false;
    for (int i = 0; i < F.nchosen; i++)
        if (F.chosen[i].face == face && !strcmp(F.chosen[i].path, path)) return i;
    if (F.nchosen == FONTS_MAX_CHOSEN) { *full = true; return -1; }
    size_t size;
    const unsigned char *d = map_once(path, &size);
    yc_face_info fi;
    /* the file still holds that family there (a font updated or removed since the setting was saved) */
    if (!d || !yc_font_face_info(d, size, face, &fi) || (family && strcmp(fi.family, family))) return -1;
    cui_font f = cui_font_load_memory_face(ui, d, size, false, face);
    if (f < 0) return -1;
    cui_font_set_plain_advances(ui, f, true);
    if (F.cjk >= 0) cui_font_add_fallback(ui, f, F.cjk);
    int i = F.nchosen++;
    yc_snprintf(F.chosen[i].path, sizeof F.chosen[i].path, "%s", path);
    F.chosen[i].face = face;
    F.chosen[i].font = f;
    int upm, xh, ch;
    F.chosen[i].optical = yc_font_face_heights(d, size, face, &upm, &xh, &ch) ? (float)(xh + ch) / (float)upm / 4.0f : 0;
    return i;
}

static void put_font(cui_ctx *ui, int slot, int chosen) {
    if (slot == UI_FONT_CODE) {
        cui_font f = chosen >= 0 ? F.chosen[chosen].font : F.default_mono;
        if (f >= 0) cui_font_set_role(ui, CUI_FONT_MONO, f);
        F.optical[1] = chosen >= 0 ? F.chosen[chosen].optical : F.default_optical;
    } else ui_term_face = chosen >= 0 ? F.chosen[chosen].font : CUI_FONT_MONO;
}

int ui_fonts_use(cui_ctx *ui, int slot, const char *family, const char *path, int face, char *found, size_t found_cap, int *found_face) {
    slot = slot == UI_FONT_TERM ? UI_FONT_TERM : UI_FONT_CODE;
    if (found && found_cap) found[0] = 0;
    if (!family || !*family) { put_font(ui, slot, -1); return F.status[slot] = UI_FONT_OK; }
    bool full = false;
    int i = path && *path ? load_chosen(ui, path, face, family, &full) : -1;
    if (i < 0 && !full) {   /* where the family is now: from the list of what is installed */
        bool busy = false;
        int n;
        ui_font_families_scan();
        ui_font_families(&n, &busy);
        const ui_font_family *fam = ui_font_family_find(family);
        if (!fam) {
            put_font(ui, slot, -1);
            return F.status[slot] = busy || n == 0 ? UI_FONT_PENDING : UI_FONT_MISSING;
        }
        i = load_chosen(ui, fam->path, fam->face, NULL, &full);
        if (i >= 0 && found) { yc_snprintf(found, found_cap, "%s", fam->path); *found_face = fam->face; }
    }
    if (i < 0) { put_font(ui, slot, -1); return F.status[slot] = full ? UI_FONT_FULL : UI_FONT_MISSING; }
    put_font(ui, slot, i);
    return F.status[slot] = UI_FONT_OK;
}

int ui_fonts_status(int slot) { return F.status[slot == UI_FONT_TERM]; }
const char *ui_fonts_default_family(void) { return F.default_family; }

/* ---- per character ---- */

static bool loaded_has(uint32_t cp) {
    for (int i = 0; i < F.nloaded; i++)
        if (yc_font_face_has_char(F.loaded[i].data, F.loaded[i].size, F.loaded[i].face, cp)) return true;
    return false;
}

static bool is_loaded(const unsigned char *d, int face) {
    for (int i = 0; i < F.nloaded; i++)
        if (F.loaded[i].data == d && F.loaded[i].face == face) return true;
    return false;
}

/* loads the first system font that has cp and CUI can draw */
static void load_for(cui_ctx *ui, uint32_t cp) {
    yc_sysfont c[YC_SYSFONT_MAX];
    int n = yc_sysfont_for_char(cp, c, YC_SYSFONT_MAX);
    for (int i = 0; i < n; i++) {
        size_t size;
        const unsigned char *d = map_once(c[i].path, &size);
        if (!d) continue;
        int face = yc_font_face_find(d, size, c[i].psname);
        if (face < 0 && c[i].face >= 0 && yc_font_face_usable(d, size, c[i].face)) face = c[i].face;
        if (face < 0 || is_loaded(d, face) || !yc_font_face_has_char(d, size, face, cp)) continue;
        if (cui_font_load_memory_face(ui, d, size, false, face) < 0) continue;
        F.loaded[F.nloaded++] = (loaded_face){ d, size, face };
        F.found++;
        return;
    }
    F.missed++;
}

void ui_fonts_frame(cui_ctx *ui) {
    /* the ones left from the last frame first; CUI reports a character only once */
    uint32_t cps[FONTS_PER_FRAME];
    int n = F.npending;
    memcpy(cps, F.pending, (size_t)n * sizeof *cps);
    n += cui_missing_glyphs(ui, cps + n, FONTS_PER_FRAME - n);
    if (!n) return;
    double t0 = yc_now();
    int i = 0;
    for (; i < n && F.nloaded < FONTS_MAX_LOADED && yc_now() - t0 < FONTS_FRAME_BUDGET; i++)
        if (!loaded_has(cps[i])) load_for(ui, cps[i]);   /* a font loaded for an earlier one may have it */
    F.npending = F.nloaded < FONTS_MAX_LOADED ? n - i : 0;   /* with no room for fonts, the rest stay missing */
    memmove(F.pending, cps + i, (size_t)F.npending * sizeof *cps);
    double spent = yc_now() - t0;
    F.seconds += spent;
    if (spent > F.slowest) F.slowest = spent;
    if (F.npending || n == FONTS_PER_FRAME) cui_request_wakeup(ui, 0);
}

void ui_fonts_release(void) {
    ui_font_families_release();
    for (int i = 0; i < F.nmaps; i++) yc_file_unmap(F.maps[i].data, F.maps[i].size);
    memset(&F, 0, sizeof F);
    F.cjk = F.default_mono = -1;
    ui_term_face = CUI_FONT_MONO;
}

const char *ui_fonts_chinese(int medium) { return F.name[medium != 0]; }

void ui_fonts_stats(ui_font_stats *s) {
    *s = (ui_font_stats){ F.nloaded, F.found, F.missed, F.seconds, F.slowest };
}
