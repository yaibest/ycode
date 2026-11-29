/* Face lookup by PostScript name in TrueType / OpenType fonts and
 * collections, and which characters a face has (see fontface.h). Only the
 * font header, the table directory, the 'name' table and the 'cmap' table
 * (formats 4 and 12) are read. */
#include "ui/look/fontface.h"
#include <stdint.h>
#include <string.h>

static uint32_t rd16(const unsigned char *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* whether [off, off + len) lies inside the data */
static int inside(size_t size, size_t off, size_t len) { return off <= size && len <= size - off; }

static int is_sfnt(uint32_t tag) {
    return tag == 0x00010000u || tag == 0x4F54544Fu /* OTTO */ || tag == 0x74727565u /* true */;
}

int yc_font_face_count(const unsigned char *data, size_t size) {
    if (!data || size < 12) return 0;
    uint32_t tag = rd32(data);
    if (is_sfnt(tag)) return 1;
    if (tag != 0x74746366u /* ttcf */) return 0;
    uint32_t n = rd32(data + 8);
    if (n == 0 || n > YC_FONT_MAX_FACES || !inside(size, 12, (size_t)n * 4)) return 0;
    return (int)n;
}

/* where face i's table directory starts, (size_t)-1 when it is out of range */
static size_t face_offset(const unsigned char *data, size_t size, int i) {
    if (is_sfnt(rd32(data))) return i == 0 ? 0 : (size_t)-1;
    size_t off = rd32(data + 12 + (size_t)i * 4);
    return inside(size, off, 12) && is_sfnt(rd32(data + off)) ? off : (size_t)-1;
}

/* the table `tag` of the face whose directory is at dir */
static int find_table(const unsigned char *data, size_t size, size_t dir, uint32_t tag, size_t *off, size_t *len) {
    uint32_t ntables = rd16(data + dir + 4);
    if (!inside(size, dir + 12, (size_t)ntables * 16)) return 0;
    for (uint32_t t = 0; t < ntables; t++) {
        const unsigned char *rec = data + dir + 12 + t * 16;
        if (rd32(rec) != tag) continue;
        *off = rd32(rec + 8);
        *len = rd32(rec + 12);
        return inside(size, *off, *len);
    }
    return 0;
}

/* outlines stb_truetype draws: TrueType (glyf + loca) or CFF, with a cmap.
 * Not CFF2, not Apple's private formats (the PingFang UI fonts have 'hvgl'),
 * and not color bitmap fonts (sbix, CBDT: Apple Color Emoji, Noto Color
 * Emoji), whose outlines are empty. */
static int drawable(const unsigned char *data, size_t size, size_t dir) {
    size_t off, len;
    if (!find_table(data, size, dir, 0x636D6170u /* cmap */, &off, &len)) return 0;
    if (find_table(data, size, dir, 0x73626978u /* sbix */, &off, &len) ||
        find_table(data, size, dir, 0x43424454u /* CBDT */, &off, &len)) return 0;
    if (find_table(data, size, dir, 0x43464620u /* CFF  */, &off, &len)) return 1;
    return find_table(data, size, dir, 0x676C7966u /* glyf */, &off, &len) &&
           find_table(data, size, dir, 0x6C6F6361u /* loca */, &off, &len);
}

/* ---- the character map ---- */

/* format 4: segments of the BMP; t is the subtable, len its bytes; the glyph, 0 none */
static uint32_t cmap4_glyph(const unsigned char *t, size_t len, uint32_t cp) {
    if (cp > 0xFFFF || len < 14) return 0;
    size_t segs = rd16(t + 6) / 2;
    size_t ends = 14, starts = ends + segs * 2 + 2, deltas = starts + segs * 2, ranges = deltas + segs * 2;
    if (!inside(len, ranges, segs * 2)) return 0;
    for (size_t s = 0; s < segs; s++) {
        uint32_t end = rd16(t + ends + s * 2), start = rd16(t + starts + s * 2);
        if (cp > end) continue;
        if (cp < start) return 0;   /* segments are sorted by end */
        uint32_t delta = rd16(t + deltas + s * 2), ro = rd16(t + ranges + s * 2);
        if (!ro) return (cp + delta) & 0xFFFF;
        size_t at = ranges + s * 2 + ro + (size_t)(cp - start) * 2;
        if (!inside(len, at, 2)) return 0;
        uint32_t g = rd16(t + at);
        return g ? (g + delta) & 0xFFFF : 0;
    }
    return 0;
}

/* format 12: groups of code points over all planes; the glyph, 0 none */
static uint32_t cmap12_glyph(const unsigned char *t, size_t len, uint32_t cp) {
    if (len < 16) return 0;
    size_t groups = rd32(t + 12);
    if (groups > (len - 16) / 12) return 0;
    size_t lo = 0, hi = groups;
    while (lo < hi) {   /* groups are sorted */
        size_t mid = lo + (hi - lo) / 2;
        const unsigned char *g = t + 16 + mid * 12;
        uint32_t start = rd32(g), end = rd32(g + 4);
        if (cp < start) hi = mid;
        else if (cp > end) lo = mid + 1;
        else return rd32(g + 8) + (cp - start);
    }
    return 0;
}

static uint32_t glyph_of(const unsigned char *data, size_t size, size_t dir, uint32_t cp) {
    size_t off, len;
    if (!find_table(data, size, dir, 0x636D6170u /* cmap */, &off, &len) || len < 4) return 0;
    const unsigned char *cmap = data + off;
    size_t count = rd16(cmap + 2);
    if (!inside(len, 4, count * 8)) return 0;
    for (size_t r = 0; r < count; r++) {
        const unsigned char *rec = cmap + 4 + r * 8;
        uint32_t platform = rd16(rec), encoding = rd16(rec + 2);
        size_t at = rd32(rec + 4);
        if (!(platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10)))) continue;   /* Unicode maps only */
        if (!inside(len, at, 4)) continue;
        const unsigned char *t = cmap + at;
        uint32_t format = rd16(t);
        size_t tlen = format == 12 ? (inside(len, at, 8) ? rd32(t + 4) : 0) : rd16(t + 2);
        if (!inside(len, at, tlen)) tlen = len - at;   /* some fonts state a wrong length; stay inside the table */
        uint32_t g = format == 4 ? cmap4_glyph(t, tlen, cp) : format == 12 ? cmap12_glyph(t, tlen, cp) : 0;
        if (g) return g;
    }
    return 0;
}

static int has_char(const unsigned char *data, size_t size, size_t dir, uint32_t cp) { return glyph_of(data, size, dir, cp) != 0; }

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* a name record's string against want: one byte per character (Mac
 * platform) or UTF-16BE (Unicode and Windows platforms) */
static int same_name(const unsigned char *s, size_t len, int wide, const char *want) {
    size_t n = strlen(want), step = wide ? 2 : 1;
    if (len != n * step) return 0;
    for (size_t i = 0; i < n; i++) {
        const unsigned char *c = s + i * step;
        if ((wide && c[0]) || lower(c[step - 1]) != lower((unsigned char)want[i])) return 0;
    }
    return 1;
}

static int has_psname(const unsigned char *data, size_t size, size_t dir, const char *want) {
    size_t off, len;
    if (!find_table(data, size, dir, 0x6E616D65u /* name */, &off, &len) || len < 6) return 0;
    const unsigned char *tbl = data + off;
    size_t count = rd16(tbl + 2), strings = rd16(tbl + 4);
    if (!inside(len, 6, count * 12)) return 0;
    for (size_t r = 0; r < count; r++) {
        const unsigned char *rec = tbl + 6 + r * 12;
        uint32_t platform = rd16(rec), name_id = rd16(rec + 6);
        size_t slen = rd16(rec + 8), soff = strings + rd16(rec + 10);
        if (name_id != 6 || !inside(len, soff, slen)) continue;
        if (same_name(tbl + soff, slen, platform != 1, want)) return 1;
    }
    return 0;
}

int yc_font_face_usable(const unsigned char *data, size_t size, int face) {
    if (face < 0 || face >= yc_font_face_count(data, size)) return 0;
    size_t dir = face_offset(data, size, face);
    return dir != (size_t)-1 && drawable(data, size, dir);
}

int yc_font_face_has_char(const unsigned char *data, size_t size, int face, uint32_t cp) {
    if (face < 0 || face >= yc_font_face_count(data, size)) return 0;
    size_t dir = face_offset(data, size, face);
    return dir != (size_t)-1 && has_char(data, size, dir, cp);
}

int yc_font_face_find(const unsigned char *data, size_t size, const char *psname) {
    if (!psname || !*psname) return -1;
    int n = yc_font_face_count(data, size);
    for (int i = 0; i < n; i++) {
        size_t dir = face_offset(data, size, i);
        if (dir != (size_t)-1 && has_psname(data, size, dir, psname) && drawable(data, size, dir)) return i;
    }
    return -1;
}

/* ---- a face's family, style and pitch ---- */

/* a name record's text as UTF-8 into out (cap bytes, NUL ended): UTF-16BE for the Unicode and Windows
 * platforms, one byte a character for the Mac one (ASCII only: others become '?'); false when it is
 * empty or holds a control character */
static int name_utf8(const unsigned char *s, size_t len, int wide, char *out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; i < len && n + 5 < cap;) {
        uint32_t c;
        if (wide) {
            if (i + 2 > len) break;
            c = rd16(s + i);
            i += 2;
            if (c >= 0xD800 && c < 0xDC00 && i + 2 <= len && rd16(s + i) >= 0xDC00 && rd16(s + i) < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (rd16(s + i) - 0xDC00);
                i += 2;
            } else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;   /* a lone surrogate */
        } else {
            c = s[i++];
            if (c >= 0x80) c = '?';
        }
        if (c < 0x20 || c == 0x7F) return 0;
        if (c < 0x80) out[n++] = (char)c;
        else if (c < 0x800) { out[n++] = (char)(0xC0 | (c >> 6)); out[n++] = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out[n++] = (char)(0xE0 | (c >> 12)); out[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[n++] = (char)(0x80 | (c & 0x3F)); }
        else { out[n++] = (char)(0xF0 | (c >> 18)); out[n++] = (char)(0x80 | ((c >> 12) & 0x3F)); out[n++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[n++] = (char)(0x80 | (c & 0x3F)); }
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return n > 0;
}

/* name `id`, the English one by preference: Windows US English, then the Mac's English, then any
 * Unicode or Windows record; false when the face has none */
static int name_of(const unsigned char *data, size_t size, size_t dir, uint32_t id, char *out, size_t cap) {
    size_t off, len;
    if (!find_table(data, size, dir, 0x6E616D65u /* name */, &off, &len) || len < 6) return 0;
    const unsigned char *tbl = data + off;
    size_t count = rd16(tbl + 2), strings = rd16(tbl + 4);
    if (!inside(len, 6, count * 12)) return 0;
    int best = -1, best_rank = 9;
    for (size_t r = 0; r < count; r++) {
        const unsigned char *rec = tbl + 6 + r * 12;
        uint32_t platform = rd16(rec), encoding = rd16(rec + 2), lang = rd16(rec + 4), name_id = rd16(rec + 6);
        size_t slen = rd16(rec + 8), soff = strings + rd16(rec + 10);
        if (name_id != id || !slen || !inside(len, soff, slen)) continue;
        int rank = platform == 3 && lang == 0x409 ? 0 : platform == 1 && lang == 0 && encoding == 0 ? 1 : platform == 0 ? 2 : platform == 3 ? 3 : 9;
        if (rank < best_rank) { best_rank = rank; best = (int)r; }
    }
    if (best < 0) return 0;
    const unsigned char *rec = tbl + 6 + (size_t)best * 12;
    return name_utf8(tbl + strings + rd16(rec + 10), rd16(rec + 8), rd16(rec) != 1, out, cap);
}

/* the advance of a glyph (hmtx; past the last metric, the last one's) */
static int advance_of(const unsigned char *data, size_t size, size_t dir, uint32_t glyph, uint32_t *adv) {
    size_t off, len, hoff, hlen;
    if (!find_table(data, size, dir, 0x68686561u /* hhea */, &hoff, &hlen) || hlen < 36) return 0;
    uint32_t n = rd16(data + hoff + 34);
    if (!n || !find_table(data, size, dir, 0x686D7478u /* hmtx */, &off, &len)) return 0;
    uint32_t i = glyph < n ? glyph : n - 1;
    if (!inside(len, (size_t)i * 4, 2)) return 0;
    *adv = rd16(data + off + (size_t)i * 4);
    return 1;
}

int yc_font_face_info(const unsigned char *data, size_t size, int face, yc_face_info *out) {
    memset(out, 0, sizeof *out);
    if (face < 0 || face >= yc_font_face_count(data, size)) return 0;
    size_t dir = face_offset(data, size, face);
    if (dir == (size_t)-1 || !drawable(data, size, dir)) return 0;
    /* the typographic family and style (16, 17) when there are, else the legacy ones (1, 2) */
    if (!name_of(data, size, dir, 16, out->family, sizeof out->family) && !name_of(data, size, dir, 1, out->family, sizeof out->family)) return 0;
    if (!name_of(data, size, dir, 17, out->style, sizeof out->style)) name_of(data, size, dir, 2, out->style, sizeof out->style);
    out->weight = 400;
    size_t off, len;
    if (find_table(data, size, dir, 0x4F532F32u /* OS/2 */, &off, &len) && len >= 64) {
        uint32_t w = rd16(data + off + 4);
        if (w >= 1 && w <= 1000) out->weight = (int)w;
        out->italic = (rd16(data + off + 62) & 1) != 0;   /* fsSelection ITALIC */
    } else if (find_table(data, size, dir, 0x68656164u /* head */, &off, &len) && len >= 46) {
        out->italic = (rd16(data + off + 44) & 2) != 0;   /* macStyle */
    }
    /* fixed pitch: the post table says so, or 'i', 'M' and '0' are as wide */
    if (find_table(data, size, dir, 0x706F7374u /* post */, &off, &len) && len >= 16 && rd32(data + off + 12)) out->mono = 1;
    else {
        uint32_t gi = glyph_of(data, size, dir, 'i'), gm = glyph_of(data, size, dir, 'M'), g0 = glyph_of(data, size, dir, '0'), ai, am, a0;
        out->mono = gi && gm && g0 && advance_of(data, size, dir, gi, &ai) && advance_of(data, size, dir, gm, &am) &&
                    advance_of(data, size, dir, g0, &a0) && ai && ai == am && am == a0;
    }
    return 1;
}

int yc_font_face_heights(const unsigned char *data, size_t size, int face, int *units_per_em, int *x_height, int *cap_height) {
    if (face < 0 || face >= yc_font_face_count(data, size)) return 0;
    size_t dir = face_offset(data, size, face);
    if (dir == (size_t)-1 || !inside(size, dir, 12)) return 0;
    size_t off, len;
    if (!find_table(data, size, dir, 0x68656164u /* head */, &off, &len) || len < 20) return 0;
    *units_per_em = (int)rd16(data + off + 18);
    if (!find_table(data, size, dir, 0x4F532F32u /* OS/2 */, &off, &len) || len < 90 || rd16(data + off) < 2) return 0;
    *x_height = (int)(int16_t)rd16(data + off + 86);
    *cap_height = (int)(int16_t)rd16(data + off + 88);
    return *units_per_em > 0;
}
