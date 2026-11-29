/* Finding one face in a font file by its PostScript name, whether it has a
 * character, and its family, style and pitch. A collection
 * (.ttc) holds several faces, e.g. PingFang SC, TC and HK in each weight; the
 * system font lookup (os/sysfont.h) names the face it wants and this
 * finds its index. The file is read with bounds checks only, so a damaged
 * file just finds nothing. */
#ifndef YC_FONTFACE_H
#define YC_FONTFACE_H
#include <stddef.h>
#include <stdint.h>

#define YC_FONT_MAX_FACES 256   /* collections claiming more are refused */

/* How many faces the data holds: 1 for a single font, the count for a
 * collection, 0 when it is not a font file. */
int yc_font_face_count(const unsigned char *data, size_t size);

/* Whether face `face` has outlines CUI can draw (TrueType or CFF, not color
 * bitmaps). */
int yc_font_face_usable(const unsigned char *data, size_t size, int face);

/* Whether face `face` maps the character cp to a glyph (cmap formats 4 and 12). */
int yc_font_face_has_char(const unsigned char *data, size_t size, int face, uint32_t cp);

/* The index of the face whose PostScript name (name ID 6) is `psname`,
 * compared ASCII case-insensitively, among the usable ones; -1 when there is
 * none. */
int yc_font_face_find(const unsigned char *data, size_t size, const char *psname);
/* a face's family ("JetBrains Mono"; the typographic family when it has one), style ("Bold Italic"),
 * weight class (100..900, 400 regular), italic and fixed pitch (the post table's flag, or 'i', 'M', '0'
 * as wide). Names are UTF-8, English by preference. 0 when the face is not usable or has no family. */
typedef struct {
    char family[128], style[64];
    int weight, italic, mono;
} yc_face_info;
int yc_font_face_info(const unsigned char *data, size_t size, int face, yc_face_info *out);

/* the face's units per em (head) and its x-height and cap height (OS/2, version 2 on); 0 when it has none */
int yc_font_face_heights(const unsigned char *data, size_t size, int face, int *units_per_em, int *x_height, int *cap_height);

#endif
