/* The Markdown preview, after Winc's (crates/winc-app/src/view/preview/markdown.rs, app/preview/
 * markdown/laid.rs, theme.rs, Apache-2.0): the text at most 880 wide, centered, 32 around it (20
 * when the area is under 600); and the outline at its left: a dash per heading, the section being
 * read longer and in the accent, those read in the muted color. The pointer resting on the dashes
 * for 200 ms opens the list of headings on a card, growing out of the dashes in 160 ms; a click on
 * one scrolls to it and flashes it. The pin on the list's first row keeps it open beside the text,
 * without its card, when the area has room for it (the text then keeps 560); pinned, it is part of
 * the page, and it turns back to dashes where there is no room.
 *
 * The text is drawn a section per heading (each its own cui_markdown in a box), so where each
 * heading is laid out is known from its box. */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/lang/tr.h"
#include "syntax/suggest.h"
#include "syntax/lint.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WIDTH 880.0f
#define PAD 32.0f
#define PAD_NARROW 20.0f
#define TOC_X 10.0f
#define TOC_GAP 36.0f
#define TOC_DASH 14.0f
#define TOC_CURRENT 18.0f
#define TOC_ROOM (TOC_X + TOC_CURRENT + 8.0f)
#define TOC_STEP 8.0f
#define TOC_BAR 2.0f
#define TOC_ROW 20.0f
#define TOC_PAD 4.0f
#define TOC_INDENT 12.0f
#define TOC_PIN TOC_ROW
#define TOC_W_MIN 180.0f
#define TOC_W_MAX 320.0f
#define TOC_PINNED_COLUMN TOC_W_MIN
#define TOC_PINNED_EDGE 12.0f
#define TOC_PINNED_BODY (600.0f - 2.0f * PAD_NARROW)
#define TOC_DELAY 0.2
#define TOC_MOTION 0.16f
#define TOC_FLASH 1.2f
#define MAX_SECTIONS 2048   /* U10: a heading each; past it the last one holds the rest (built whole when in view) */
#define HEAD_SECTIONS 1536        /* past so many a heading begins one only CUT_BYTES after the last: the rest go to some MB more */
#define MAX_ANCHORS 2048          /* the blocks the sync maps by; more: the last ones interpolated */
#define MAX_DEFS_BYTES (64 * 1024)   /* of definition lines; past it the rest hold only in their own section */
#define MAX_SYNC_LINES (1u << 20) /* more lines: no scroll sync (the line table would be large) */

#define CUT_BYTES (8 * 1024)      /* a section longer than this goes on in another one at its next paragraph: a text without
                                   * headings is laid out a part at a time too */

/* text[from, to): a heading and what follows it; level 0: before the first heading, or the rest of a long section */
typedef struct { int level; char title[160]; size_t from, to; uint64_t hash; } md_section;

static struct {
    uint64_t key;                  /* the text the sections are for: its version, or its hash when it has none */
    md_section sec[MAX_SECTIONS];
    int n, headings;               /* sections; how many begin with a heading */
    int head[MAX_SECTIONS];        /* those, in order */
    float y[MAX_SECTIONS];         /* each section's top in the scrolled content, last frame */
    float h[MAX_SECTIONS];         /* its height when it was laid out last, 0 not yet (for this text and width) */
    bool built[MAX_SECTIONS];      /* laid out last frame: its box tells its height */
    cui_id scope[MAX_SECTIONS];    /* the id scope its cui_markdown was built in */
    bool pinned;
    double rest_since;             /* the pointer on the dashes since; 0 not */
    bool open;                     /* the list shown on its card (hovered) */
    kit_clock grow, shrink;         /* opening; closing */
    int flash;                     /* the heading clicked, flashing; -1 none */
    kit_clock flash_clock;
    float card_top;                /* where the open card was placed when it opened */
    uint32_t *ls;                  /* each line's first byte, of the text the sections are for (scroll sync) */
    size_t nls, cap_ls;            /* 0: too many lines, no sync */
    struct { double line; float y; } anc[MAX_ANCHORS];   /* source line -> content y, last frame, both rising */
    int nanc;
    char *defs;                    /* the text's definition lines ("[id]: url", "[^id]: text"), each with its line's end */
    size_t ndefs, cap_defs;
} MD = { .flash = -1 };

static uint64_t text_hash(const char *s, size_t n) {   /* eight bytes at a time: a long text is hashed at each key */
    uint64_t h = 1469598103934665603ull ^ n;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, s + i, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ (uint8_t)s[i]) * 1099511628211ull;
    return h | 1;
}

/* the first byte of the last line with words, for may_cut: 'l' a list's (a "- - -" is a rule) */
static char line_kind(const char *line, size_t n) {
    size_t k = 0;
    while (k < n && (line[k] == ' ' || line[k] == '\t')) k++;
    if (k + 1 < n && strchr("-*+", line[k]) && (line[k + 1] == ' ' || line[k + 1] == '\t'))
        for (size_t i = k; i < n; i++) if (!strchr("-* \t\r", line[i])) return 'l';
    return k ? 'l' : n ? line[0] : 0;
}

/* whether a long section may end before this line, after a blank one: it starts a paragraph (which ends a list), and what is
 * above has the same gap under it as a paragraph (a heading and a rule have another) */
static bool may_cut(const char *line, size_t n, char before) {
    static const char OTHER[] = " \t#>-*+_`~|<[:=\r0123456789!";
    return n && !memchr(OTHER, line[0], sizeof OTHER - 1) && before && !strchr("#-*_<=[", before);
}

/* the sections are for another text: heights stay with the sections that did not change (those before and after an edit) */
static void keep_heights(const md_section *was, const float *h, int n) {
    int a = 0, b = 0;
    while (a < n && a < MD.n && was[a].hash == MD.sec[a].hash) a++;
    while (b < n - a && b < MD.n - a && was[n - 1 - b].hash == MD.sec[MD.n - 1 - b].hash) b++;
    static float keep[MAX_SECTIONS];
    memset(keep, 0, sizeof *keep * (size_t)MD.n);
    memcpy(keep, h, sizeof *h * (size_t)a);
    memcpy(keep + MD.n - b, h + n - b, sizeof *h * (size_t)b);
    if (a && n != MD.n && (a == n || a == MD.n)) keep[a - 1] = 0;   /* (the last section has no space under it) */
    memcpy(MD.h, keep, sizeof *keep * (size_t)MD.n);
    memset(MD.built, 0, sizeof *MD.built * (size_t)MD.n);
}

/* how deep in HTML's containers a line leaves the text (cui_markdown_opts.html draws an element whole, so a heading in a
 * <table>'s cell or a centered <div> must not start a section and cut it): their opening tags in, closing ones out. Only
 * a line that starts with a tag (as an HTML block does), and not in `code` ("`<div>`" in a sentence is words) */
static int html_depth(const char *line, size_t n, int depth) {
    static const char *const NAMES[] = { "table", "div", "details", "center", "section", "article", "blockquote", "figure" };
    size_t lead = 0;
    while (lead < n && lead < 3 && line[lead] == ' ') lead++;
    if (lead >= n || line[lead] != '<') return depth;
    bool code = false;
    for (size_t i = lead; i + 1 < n; i++) {
        if (line[i] == '`') code = !code;
        if (code || line[i] != '<') continue;
        bool close = line[i + 1] == '/';
        size_t s = i + 1 + close;
        for (size_t k = 0; k < sizeof NAMES / sizeof NAMES[0]; k++) {
            size_t l = strlen(NAMES[k]);
            if (s + l > n || strncasecmp(line + s, NAMES[k], l)) continue;
            if (s + l < n && line[s + l] != '>' && line[s + l] != ' ' && line[s + l] != '\t' && line[s + l] != '/') continue;
            depth += close ? -1 : 1;
            if (depth < 0) depth = 0;
            break;
        }
    }
    return depth;
}

/* the sections: one before the first heading (if it has text), then one per ATX heading outside
 * fenced code and HTML's containers; a heading's title without its #s, trailing #s and spaces. Worked out once per
 * version of the text (`key`; 0: none known, the text is hashed) */
static void split(const char *text, size_t len, uint64_t key) {
    uint64_t h = key ? key : text_hash(text, len);
    if (h == MD.key && MD.n) return;
    static md_section was[MAX_SECTIONS];
    int nwas = MD.n;
    memcpy(was, MD.sec, sizeof *was * (size_t)nwas);
    uint64_t defs_was = MD.ndefs ? text_hash(MD.defs, MD.ndefs) : 0;
    MD.key = h;
    MD.n = MD.headings = 0;
    char before = 0;      /* the last line with words: its first byte */
    bool blank = false;   /* and a blank one since */
    MD.nls = 0;
    MD.nanc = 0;
    MD.ndefs = 0;
    char fence_c = 0;     /* in fenced code: its mark, and how many opened it (as many close it: "```" in "````" is code) */
    size_t fence_n = 0;
    int html = 0;   /* inside HTML's containers (html_depth): a heading there is the element's, not a section */
    MD.sec[0] = (md_section){ 0, "", 0, len, 0 };
    MD.n = 1;
    bool lines_ok = len < UINT32_MAX;
    for (size_t at = 0; at < len;) {
        const char *line = text + at;
        const char *nl = memchr(line, '\n', len - at);
        size_t n = nl ? (size_t)(nl - line) : len - at;
        if (lines_ok && MD.nls == MD.cap_ls) {   /* the line table, grown */
            size_t c = MD.cap_ls ? MD.cap_ls * 2 : 1024;
            if (c > MAX_SYNC_LINES) lines_ok = false;
            else { MD.ls = realloc(MD.ls, c * sizeof *MD.ls); if (!MD.ls) abort(); MD.cap_ls = c; }   /* small: fatal when it fails */
        }
        if (lines_ok) MD.ls[MD.nls++] = (uint32_t)at;
        size_t k = 0;
        while (k < n && k < 3 && line[k] == ' ') k++;
        size_t marks = 0;
        const char *close;
        while (k + marks < n && (line[k] == '`' || line[k] == '~') && line[k + marks] == line[k]) marks++;
        bool info = false;   /* words after the marks: an opening line may have them (no ` in a ` fence's), a closing one not */
        for (size_t i = k + marks; i < n; i++) info |= line[i] != ' ' && line[i] != '\t' && line[i] != '\r';
        if (marks >= 3 && !fence_c && !(line[k] == '`' && memchr(line + k + marks, '`', n - k - marks))) {
            fence_c = line[k];
            fence_n = marks;
        } else if (fence_c && line[k < n ? k : 0] == fence_c && marks >= fence_n && !info) {
            fence_c = 0;
        } else if (!fence_c && k + 4 < n && line[k] == '[' && (close = memchr(line + k, ']', n - k - 1)) && close[1] == ':') {
            /* a link's or a footnote's definition: every section is given all of them */
            if (MD.ndefs + n + 1 <= MAX_DEFS_BYTES) {
                if (MD.ndefs + n + 1 > MD.cap_defs) {
                    MD.cap_defs = (MD.ndefs + n + 1) * 2;
                    MD.defs = realloc(MD.defs, MD.cap_defs);
                    if (!MD.defs) abort();   /* small: fatal when it fails */
                }
                memcpy(MD.defs + MD.ndefs, line, n);
                MD.ndefs += n;
                MD.defs[MD.ndefs++] = '\n';
            }
        } else if (!fence_c && !html && k < n && line[k] == '#') {
            int level = 0;
            while (k < n && line[k] == '#' && level < 7) { level++; k++; }
            if (level <= 6 && (k == n || line[k] == ' ' || line[k] == '\t') && MD.n < MAX_SECTIONS &&
                (MD.n < HEAD_SECTIONS || at - MD.sec[MD.n - 1].from >= CUT_BYTES)) {
                while (k < n && (line[k] == ' ' || line[k] == '\t')) k++;
                size_t e = n;
                while (e > k && (line[e - 1] == ' ' || line[e - 1] == '\t' || line[e - 1] == '\r')) e--;
                while (e > k && line[e - 1] == '#') e--;
                while (e > k && (line[e - 1] == ' ' || line[e - 1] == '\t')) e--;
                if (MD.sec[MD.n - 1].from == at) MD.n--;   /* an empty first section gives way */
                md_section *s = &MD.sec[MD.n++];
                memset(s, 0, sizeof *s);
                s->level = level;
                yb_snprintf(s->title, sizeof s->title, "%.*s", (int)(e - k), line + k);
                s->from = at;
                s->to = len;
                if (MD.n > 1) MD.sec[MD.n - 2].to = at;
                MD.head[MD.headings++] = MD.n - 1;
            }
        } else if (!fence_c && !html && blank && at - MD.sec[MD.n - 1].from >= CUT_BYTES && MD.n < MAX_SECTIONS && may_cut(line, n, before)) {
            MD.sec[MD.n - 1].to = at;
            md_section *s = &MD.sec[MD.n++];
            memset(s, 0, sizeof *s);
            s->from = at;
            s->to = len;
        }
        blank = k == n || (k == n - 1 && line[k] == '\r');
        if (!blank) before = fence_c || html ? '<' : line_kind(line, n);
        if (!fence_c) html = html_depth(line, n, html);
        at += n + (nl ? 1 : 0);
    }
    if (!lines_ok) MD.nls = 0;
    for (int i = 0; i < MD.n; i++) MD.sec[i].hash = text_hash(text + MD.sec[i].from, MD.sec[i].to - MD.sec[i].from);
    if ((MD.ndefs ? text_hash(MD.defs, MD.ndefs) : 0) != defs_was) nwas = 0;   /* a definition changes the sections that use it */
    keep_heights(was, MD.h, nwas);
}

int md_sections(void) { return MD.n; }
bool md_section_at(int i, md_place *out) {
    if (i < 0 || i >= MD.n) return false;
    *out = (md_place){ .from = MD.sec[i].from, .to = MD.sec[i].to, .y = MD.y[i], .h = MD.h[i], .scope = MD.scope[i] };
    yb_snprintf(out->id, sizeof out->id, "md-sec-%d", i);
    return true;
}
int md_section_of(size_t at) {
    int lo = 0, hi = MD.n;
    while (hi - lo > 1) { int mid = (lo + hi) / 2; if (MD.sec[mid].from <= at) lo = mid; else hi = mid; }
    return lo;
}

/* ---- scrolled with the source (split view) ----
 * The preview's top-level blocks (cui_markdown_blocks) are anchors: the source line each begins at,
 * and its top in the scrolled content. Between two anchors a line's place is interpolated. The side
 * the person moves leads: the preview for a moment after its wheel or bar moved it (its glide is
 * followed too), else the editor whenever its top line changed (keys, wheel, the caret). The other
 * side is set, with no motion, and that is not taken for a move of its own. */
static double line_of_byte(size_t at) {
    size_t lo = 0, hi = MD.nls;
    while (hi - lo > 1) { size_t mid = (lo + hi) / 2; if (MD.ls[mid] <= at) lo = mid; else hi = mid; }
    return (double)lo;
}

static float y_of_line(double line) {
    int lo = 0, hi = MD.nanc - 1;
    if (line <= MD.anc[0].line) return MD.anc[0].y;
    if (line >= MD.anc[hi].line) return MD.anc[hi].y;
    while (hi - lo > 1) { int mid = (lo + hi) / 2; if (MD.anc[mid].line <= line) lo = mid; else hi = mid; }
    double span = MD.anc[hi].line - MD.anc[lo].line;
    return MD.anc[lo].y + (float)(span > 0 ? (line - MD.anc[lo].line) / span : 0) * (MD.anc[hi].y - MD.anc[lo].y);
}

static double line_of_y(float y) {
    int lo = 0, hi = MD.nanc - 1;
    if (y <= MD.anc[0].y) return MD.anc[0].line;
    if (y >= MD.anc[hi].y) return MD.anc[hi].line;
    while (hi - lo > 1) { int mid = (lo + hi) / 2; if (MD.anc[mid].y <= y) lo = mid; else hi = mid; }
    float span = MD.anc[hi].y - MD.anc[lo].y;
    return MD.anc[lo].line + (span > 0 ? (y - MD.anc[lo].y) / span : 0) * (MD.anc[hi].line - MD.anc[lo].line);
}

static void anchor(double line, float y) {
    if (MD.nanc && (line <= MD.anc[MD.nanc - 1].line || y < MD.anc[MD.nanc - 1].y)) return;   /* rising only */
    if (MD.nanc < MAX_ANCHORS) { MD.anc[MD.nanc].line = line; MD.anc[MD.nanc].y = y; MD.nanc++; }
}

static struct {
    int lead;                      /* 0 none, 1 the editor, 2 the preview (for a moment after it moved) */
    double since;                  /* the preview's last move */
    double line;                   /* the editor's top line, as last seen or set */
    float y;                       /* the preview's offset, as last seen */
    bool have_y, set_editor, set_preview;   /* set by the sync last frame: what came of it is the new baseline */
} SY;
static int sync_events;   /* self test: times the other side was set */
static float test_jump = -1;   /* self test: the preview moved as a person would (its offset, not by the sync) */

/* before the preview's scroll is built: the leader this frame, and the other side set */
static void sync_scroll(cui_ctx *ui, cui_scroll_info si, float pad) {
    if (MD.nanc < 2) return;
    double now = cui_time(ui), e = kit_editor_top_line();
    if (e < 0) return;
    if (SY.set_editor) { SY.line = e; SY.set_editor = false; }   /* what the editor made of the line it was given (clamped) */
    /* the preview moved by itself: the wheel and its glide, the bar, keys, a jump from the outline */
    bool moved = SY.have_y && !SY.set_preview && fabsf(si.y - SY.y) > 0.5f;
    SY.set_preview = false;
    SY.y = si.y;
    SY.have_y = true;
    if (si.user_dy != 0 || moved) { SY.lead = 2; SY.since = now; }
    if (SY.lead == 2 && now - SY.since < 0.3) {   /* the editor follows the preview */
        double line = line_of_y(si.y + pad);
        if (fabs(line - SY.line) > 0.01) { kit_editor_scroll_line(line); SY.line = line; SY.set_editor = true; sync_events++; }
        cui_request_wakeup(ui, 1.0f / 60);
        return;
    }
    SY.lead = 0;
    if (fabs(e - SY.line) > 0.001) {   /* the editor moved: the preview follows */
        float y = y_of_line(e) - pad;
        if (y < 0) y = 0;
        if (fabsf(y - si.y) > 0.5f) { cui_scroll_jump(ui, "md-preview", y); SY.set_preview = true; sync_events++; }
        SY.line = e;
        SY.lead = 1;
    }
}

void ui_markdown_test_jump(float y) { test_jump = y; }
static float synced_y;   /* self test: the preview's scroll last frame */
int ui_markdown_test_sync(double *editor_line, float *preview_y, double *line_there) {
    *editor_line = kit_editor_top_line();
    *preview_y = synced_y;
    *line_there = MD.nanc >= 2 ? line_of_y(synced_y + PAD) : -1;
    return sync_events;
}

/* ---- the outline ---- */

typedef struct {
    int count;                     /* the headings, a dash each */
    int current;                   /* the one being read, -1 none */
    int top_level;
    float x0, y0, step;            /* the dashes' left, first and spacing */
    int shown;                     /* dashes that fit */
    float open;                    /* 0 dashes .. 1 the list */
    bool pinned;                   /* drawn beside the text, no card */
    cui_rect card;
    int start, rows;               /* the headings listed on the card */
    int hover_row;                 /* -1 none; rows: 0..; the pin: -2 */
    float flash;                   /* the clicked heading's flash, 0..1 */
} toc_paint;

static float dash_y(const toc_paint *t, int i) { return t->y0 + (float)i * t->step + TOC_BAR / 2; }

static void paint_toc(cui_ctx *ui, cui_rect r, void *user) {
    (void)r;
    const toc_paint *t = user;
    const kit_palette *p = kit_pal();
    if (t->open <= 0.001f) {   /* the dashes */
        for (int i = 0; i < t->shown; i++) {
            bool cur = i == t->current;
            float thick = cur ? TOC_BAR + 1 : TOC_BAR, len = cur ? TOC_CURRENT : TOC_DASH;
            kit_color c = cur ? p->accent : t->current >= 0 && i < t->current ? p->text_muted : p->text_dim;
            cui_draw_rect(ui, (cui_rect){ t->x0, t->y0 + (float)i * t->step + (TOC_BAR - thick) / 2, len, thick }, CUI_CORNERS(thick / 2), kit_c(c));
        }
        return;
    }
    float k = t->open;
    cui_rect c = t->card;
    /* the card grows out of the dashes; pinned, no card at all */
    if (!t->pinned) {
        cui_rect seed = { t->x0 - 8, t->y0 - 8, TOC_CURRENT + 16, (float)(t->shown > 0 ? t->shown - 1 : 0) * t->step + TOC_BAR + 16 };
        cui_rect g = { seed.x + (c.x - seed.x) * k, seed.y + (c.y - seed.y) * k, seed.w + (c.w - seed.w) * k, seed.h + (c.h - seed.h) * k };
        for (int s = 1; s <= 4; s++)
            cui_draw_rect(ui, (cui_rect){ g.x - (float)s, g.y - (float)s + 2, g.w + 2 * (float)s, g.h + 2 * (float)s }, CUI_CORNERS(KIT_RADIUS_POPUP + (float)s),
                          kit_c(kit_alpha(p->shadow, p->shadow.a * 0.10f * k)));
        cui_draw_rect(ui, (cui_rect){ g.x - 1, g.y - 1, g.w + 2, g.h + 2 }, CUI_CORNERS(KIT_RADIUS_POPUP + 1), kit_c(kit_alpha(p->popup_border, p->popup_border.a * k)));
        cui_draw_rect(ui, g, CUI_CORNERS(KIT_RADIUS_POPUP), kit_c(kit_alpha(p->popup_bg, k)));
        cui_push_clip(ui, g);
    }
    float text_x = c.x + TOC_PAD + 8 + TOC_DASH + 10;
    for (int n = 0; n < t->rows; n++) {
        int i = t->start + n;
        const md_section *s = &MD.sec[MD.head[i]];
        cui_rect band = { c.x + TOC_PAD, c.y + TOC_PAD + (float)n * TOC_ROW, c.w - 2 * TOC_PAD, TOC_ROW };
        if (t->hover_row == n) cui_draw_rect(ui, band, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(kit_alpha(p->hover, p->hover.a * k)));
        /* the row's dash: slid from its place among the dashes to its row */
        float mid = band.y + band.h / 2, from = i < t->shown ? dash_y(t, i) : mid, y = from + (mid - from) * k;
        bool cur = i == t->current;
        float thick = cur ? TOC_BAR + 1 : TOC_BAR, len = cur ? TOC_CURRENT : TOC_DASH;
        float dx = t->x0 + (c.x + TOC_PAD + 8 - t->x0) * k;
        kit_color dc = cur ? p->accent : t->current >= 0 && i < t->current ? p->text_muted : p->text_dim;
        cui_draw_rect(ui, (cui_rect){ dx, y - thick / 2, len, thick }, CUI_CORNERS(thick / 2), kit_c(kit_alpha(dc, k)));
        float tx = text_x + (float)(s->level - t->top_level > 3 ? 3 : s->level - t->top_level) * TOC_INDENT;
        float room = band.x + band.w - 8 - (n == 0 ? TOC_PIN : 0) - tx;
        char title[160];
        kit_fit_text(ui, cur ? CUI_FONT_MEDIUM : CUI_FONT_BODY, KIT_FONT, s->title, room > 0 ? room : 0, true, title, sizeof title);
        cui_draw_text(ui, cur ? CUI_FONT_MEDIUM : CUI_FONT_BODY, KIT_FONT, (cui_vec2){ tx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, band.y, band.h) },
                      kit_c(kit_alpha(cur ? p->text : p->text_muted, k)), title, -1);
        if (n == 0) {   /* the pin, at the first row's right: in the accent when pinned */
            float px = band.x + band.w - TOC_PIN / 2, py = band.y + band.h / 2;
            if (t->hover_row == -2) cui_draw_rect(ui, (cui_rect){ px - TOC_PIN / 2, band.y, TOC_PIN, TOC_PIN }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
            cui_color pc = kit_c(kit_alpha(t->pinned ? p->accent : p->text_dim, k));
            cui_draw_rect(ui, (cui_rect){ px - 2.5f, py - 6, 5, 5 }, CUI_CORNERS(1.5f), pc);
            cui_draw_rect(ui, (cui_rect){ px - 4.5f, py - 1, 9, 1.5f }, CUI_CORNERS(0.75f), pc);
            cui_draw_rect(ui, (cui_rect){ px - 0.6f, py + 0.5f, 1.2f, 5.5f }, CUI_CORNERS(0.6f), pc);
        }
    }
    if (!t->pinned) cui_pop_clip(ui);
}

/* the flash behind a heading clicked in the list */
typedef struct { cui_rect r; float a; } flash_paint;
static void paint_flash(cui_ctx *ui, cui_rect full, void *user) {
    (void)full;
    const flash_paint *f = user;
    kit_color a = kit_pal()->accent;
    cui_draw_rect(ui, f->r, CUI_CORNERS(3), kit_c(kit_alpha(a, a.a * f->a)));
}

static cui_rect last_bars;   /* where the dashes were last drawn (self test) */

static void toc(cui_ctx *ui, cui_rect area, cui_rect scroll_r, cui_scroll_info si, float body_x, float body_w, float pad, bool pinned) {
    toc_paint t;
    memset(&t, 0, sizeof t);
    t.count = MD.headings;
    t.top_level = 6;
    for (int i = 0; i < t.count; i++) if (MD.sec[MD.head[i]].level < t.top_level) t.top_level = MD.sec[MD.head[i]].level;
    /* the section read: the last heading at the top or above; at the end, the last one in view */
    t.current = -1;
    bool at_end = si.content_h > si.view_h && si.y >= si.content_h - si.view_h - 0.5f;
    for (int i = 0; i < t.count; i++) {
        float y = MD.y[MD.head[i]];
        if (at_end ? y < si.y + si.view_h - 2 * pad : y <= si.y + pad + 1) t.current = i;
    }
    float room = area.h - 2 * pad;
    t.step = room / (float)t.count;
    if (t.step > TOC_STEP) t.step = TOC_STEP;
    if (t.step < TOC_BAR + 2) t.step = TOC_BAR + 2;
    t.shown = (int)floorf(room / t.step);
    if (t.shown > t.count) t.shown = t.count;
    t.x0 = body_x - TOC_GAP - TOC_CURRENT;
    if (t.x0 < area.x + TOC_X) t.x0 = area.x + TOC_X;
    t.y0 = area.y + pad;
    cui_rect bars = { t.x0 - 8, t.y0 - 8, TOC_CURRENT + 16, (float)(t.shown > 0 ? t.shown - 1 : 0) * t.step + TOC_BAR + 16 };
    last_bars = bars;
    /* the list's size: as wide as its widest title, 180 to 320 */
    float widest = 0;
    for (int i = 0; i < t.count; i++) {
        const md_section *s = &MD.sec[MD.head[i]];
        int d = s->level - t.top_level > 3 ? 3 : s->level - t.top_level;
        float w = (float)d * TOC_INDENT + cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT, s->title, -1).width;
        if (w > widest) widest = w;
    }
    float natural = widest + TOC_PAD + 8 + TOC_DASH + 10 + 8 + TOC_PAD + TOC_PIN;
    if (natural < TOC_W_MIN) natural = TOC_W_MIN;
    if (natural > TOC_W_MAX) natural = TOC_W_MAX;
    int fit = (int)floorf((area.h - 16 - 2 * TOC_PAD) / TOC_ROW);
    t.rows = t.count < fit ? t.count : fit > 0 ? fit : 1;
    t.start = (t.current > 0 ? t.current : 0) - t.rows / 2;
    if (t.start > t.count - t.rows) t.start = t.count - t.rows;
    if (t.start < 0) t.start = 0;
    float h = (float)t.rows * TOC_ROW + 2 * TOC_PAD;
    double now = cui_time(ui);
    cui_vec2 m = cui_mouse_pos(ui);
    cui_rect region;
    if (pinned) {   /* beside the text, its first row on the first dash */
        float x = area.x + 4, w = body_x - 8 - x;
        if (w > natural) { x = body_x - 8 - natural; w = natural; }
        t.card = (cui_rect){ x, dash_y(&t, 0) - (TOC_PAD + TOC_ROW / 2), w, h };
        t.open = 1;
        t.pinned = true;
        region = t.card;
        MD.open = false;
    } else {
        bool over_region = false;
        cui_rect last = cui_get_rect(ui, cui_make_id(ui, "md-toc"));
        over_region = cui_hovered_id(ui) == cui_make_id(ui, "md-toc") && m.x >= last.x && m.x < last.x + last.w && m.y >= last.y && m.y < last.y + last.h;
        if (over_region) {
            if (!MD.rest_since) MD.rest_since = now;
            if (!MD.open && now - MD.rest_since >= TOC_DELAY) {   /* rested: the list opens, its current row on its dash */
                MD.open = true;
                MD.grow = kit_clock_start(ui, TOC_MOTION);
                int anchor = t.current >= t.start && t.current < t.start + t.rows && t.current < t.shown ? t.current : t.start;
                float bar_mid = dash_y(&t, anchor < t.shown ? anchor : t.shown - 1), row_mid = TOC_PAD + (float)(anchor - t.start) * TOC_ROW + TOC_ROW / 2;
                float y = bar_mid - row_mid;
                if (y > area.y + area.h - 8 - h) y = area.y + area.h - 8 - h;
                if (y < area.y + 8) y = area.y + 8;
                MD.card_top = y - area.y;
            } else if (!MD.open) cui_request_wakeup(ui, (float)(TOC_DELAY - (now - MD.rest_since)));
        } else {
            MD.rest_since = 0;
            if (MD.open) { MD.open = false; MD.shrink = kit_clock_start(ui, TOC_MOTION); }
        }
        t.open = MD.open ? kit_clock_progress(ui, MD.grow) : MD.shrink.duration > 0 ? 1 - kit_clock_progress(ui, MD.shrink) : 0;
        float x = t.x0 - (TOC_PAD + 8);
        if (x < area.x + 4) x = area.x + 4;
        float w = natural < area.x + area.w - 16 - x ? natural : area.x + area.w - 16 - x;
        t.card = (cui_rect){ x, area.y + MD.card_top, w, h };
        region = t.open > 0 ? (cui_rect){ fminf(bars.x, t.card.x), fminf(bars.y, t.card.y),
                                          fmaxf(bars.x + bars.w, t.card.x + t.card.w) - fminf(bars.x, t.card.x),
                                          fmaxf(bars.y + bars.h, t.card.y + t.card.h) - fminf(bars.y, t.card.y) } : bars;
    }
    /* the row under the pointer; the pin */
    t.hover_row = -1;
    if (t.open > 0.5f && m.x >= t.card.x && m.x < t.card.x + t.card.w && m.y >= t.card.y + TOC_PAD && m.y < t.card.y + h - TOC_PAD) {
        int n = (int)((m.y - t.card.y - TOC_PAD) / TOC_ROW);
        if (n >= 0 && n < t.rows) t.hover_row = n;
        if (n == 0 && m.x >= t.card.x + t.card.w - TOC_PAD - TOC_PIN) t.hover_row = -2;
    }
    /* the flash of the heading clicked, fading out */
    if (MD.flash >= 0 && !kit_clock_done(ui, MD.flash_clock)) {
        flash_paint f = { { body_x - 8, scroll_r.y + MD.y[MD.flash] - si.y - 4, body_w + 16, fminf(MD.h[MD.flash], 44) + 4 }, 0.14f * (1 - kit_clock_linear(ui, MD.flash_clock)) };
        cui_paint_overlay(ui, paint_flash, &f, sizeof f);
    } else MD.flash = -1;
    cui_row(ui, .width = CUI_FILL, .pad_left = region.x - area.x, .pad_top = region.y - area.y) {
        cui_canvas_result r = cui_canvas(ui, "md-toc", CUI_PX(region.w), CUI_PX(region.h), paint_toc, &t, sizeof t);
        if (r.clicked && t.hover_row == -2) { MD.pinned = !MD.pinned; MD.open = false; MD.shrink = (kit_clock){ 0 }; }
        else if (r.clicked && t.hover_row >= 0) {
            int i = MD.head[t.start + t.hover_row];
            cui_scroll_to(ui, "md-preview", MD.y[i] - 8 > 0 ? MD.y[i] - 8 : 0);
            MD.flash = i;
            MD.flash_clock = kit_clock_start(ui, TOC_FLASH);
        }
        if (t.hover_row != -1) cui_set_cursor(ui, CUI_CURSOR_HAND);
    }
}

/* self test: the outline's state */
int ui_markdown_test_defs(void) { int n = 0; for (size_t i = 0; i < MD.ndefs; i++) n += MD.defs[i] == '\n'; return n; }   /* self test: definition lines */
int ui_markdown_test_toc(bool *open, bool *pinned, int *headings) { *open = MD.open; *pinned = MD.pinned; *headings = MD.headings; return MD.n; }
void ui_markdown_test_pin(bool on) { MD.pinned = on; }
cui_rect ui_markdown_test_bars(void) { return last_bars; }

/* ---- pictures ----
 * A picture alone in its paragraph (cui_markdown_opts.image): its link resolved in the file's folder
 * (yb_path_resolve; a URL, data: or a path out of the folder keep their alt text), decoded by the core
 * (RK_IMAGE) at the size the width needs, drawn at its own size in points or narrower. Waiting:
 * placeholders; it cannot be shown: its alt text and the reason, dimmed. */
typedef struct { int64_t root; char dir[1024]; float body_w; } pic_ctx;
static pic_ctx PC;

/* a ```mermaid diagram drawn (views/diagram.c); any other block: CUI's own */
static bool md_code(cui_ctx *ui, void *user, const char *lang, const char *code, int len, int index) {
    const pic_ctx *c = user;
    if (!lang || strcmp(lang, "mermaid")) return false;
    char id[24];
    yb_snprintf(id, sizeof id, "diagram-%d", index);
    return ui_mermaid_view(ui, id, code, len, c->body_w);
}

static bool md_code_link(cui_ctx *ui, void *user, const char *code, int len) { return ui_link_is_file(ui, ((const pic_ctx *)user)->root, code, len); }

static int pic_side(cui_ctx *ui, float w) {   /* pixels wanted, in a few sizes so widths share a decode */
    float px = w * cui_dpi_scale(ui);
    return px <= 512 ? 512 : px <= 1024 ? 1024 : 2048;
}

static bool md_picture(cui_ctx *ui, void *user, const char *src, int slen, const char *alt, int alen, float max_w) {
    const pic_ctx *c = user;
    char rel[1024];
    bool net = slen > 8 && !strncmp(src, "https://", 8) && slen < (int)sizeof rel;   /* F10: from the network, when allowed */
    if (net && !ui_pref(PREF_NET_IMAGES)) {   /* off (the default): its alt text, and why */
        char line[700];
        yb_snprintf(line, sizeof line, "%.*s  (%s)", alen > 0 ? alen : slen, alen > 0 ? alt : src, TR(md_net_images_off));
        kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .fill = true);
        return true;
    }
    if (net) yb_snprintf(rel, sizeof rel, "%.*s", slen, src);
    else if (!c->root || !yb_path_resolve(c->dir, src, (size_t)slen, rel, sizeof rel)) return false;
    ui_picture pic = ui_picture_use(ui, net ? 0 : c->root, rel, pic_side(ui, max_w), YC_PRIO_VISIBLE);
    cui_push_id(ui, rel);
    if (pic.state == UI_PIC_READY) {
        float w = pic.w > 0 ? (float)pic.w : max_w, h = pic.h > 0 ? (float)pic.h : w, dw = w < max_w ? w : max_w;
        kit_picture(ui, pic.tex, roundf(dw), roundf(h * dw / w), 6);
    } else if (pic.state == UI_PIC_LOADING) {
        kit_skeleton_box(ui, "pic-wait", CUI_PX(max_w < 480 ? max_w : 480), CUI_PX(180), KIT_SKELETON_TEXT, 24,
                         KIT_AT_ONCE(pic.since > 0 ? pic.since : cui_time(ui)));
    } else {
        char buf[256], line[700];
        const char *why = yc_tr_core(pic.error ? pic.error : YC_T("core-unreadable"), buf, sizeof buf);
        yb_snprintf(line, sizeof line, "%.*s  (%s)", alen > 0 ? alen : (int)strlen(rel), alen > 0 ? alt : rel, why ? why : "");
        kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .fill = true);
    }
    cui_pop_id(ui);
    return true;
}

/* F10: a picture among words (a badge, an icon in a sentence; cui_markdown_opts.inline_image): resolved as above, drawn
 * in the line once decoded (CUI fits it to the line); waiting, failed, a URL with network pictures off: its alt text */
static int inline_shown;   /* self test: pictures given to lines this frame */
static uint64_t inline_frame;
static bool md_inline_picture(cui_ctx *ui, void *user, const char *src, int slen, cui_md_picture *out) {
    const pic_ctx *c = user;
    char rel[1024];
    bool net = slen > 8 && !strncmp(src, "https://", 8) && slen < (int)sizeof rel;
    if (net && !ui_pref(PREF_NET_IMAGES)) return false;
    if (net) yb_snprintf(rel, sizeof rel, "%.*s", slen, src);
    else if (!c->root || !yb_path_resolve(c->dir, src, (size_t)slen, rel, sizeof rel)) return false;
    ui_picture pic = ui_picture_use(ui, net ? 0 : c->root, rel, 512, YC_PRIO_VISIBLE);
    if (pic.state != UI_PIC_READY || pic.w <= 0 || pic.h <= 0) return false;
    out->tex = pic.tex;
    out->w = (float)pic.w;
    out->h = (float)pic.h;
    if (inline_frame != cui_frame_count(ui)) { inline_frame = cui_frame_count(ui); inline_shown = 0; }
    inline_shown++;
    return true;
}
int ui_markdown_test_inline_pictures(void) { return inline_shown; }

int ui_markdown_test_pictures(void) { int n = 0; ui_pictures_bytes(&n); return n; }

/* a link clicked in the preview: followed from its file (editor/links.c); the anchor of one followed to this file, the
 * preview scrolled to its section (alone: in the split view the editor's caret goes there and the preview follows) */
static char test_link[512];
static int scroll_line = -1;   /* a heading's line to scroll to once its section is measured, -1 none */
void ui_markdown_test_link(const char *href) { yb_snprintf(test_link, sizeof test_link, "%s", href); }
int ui_markdown_test_flashed(void) { return MD.flash; }

static void link_frame(cui_ctx *ui, const char *text, size_t len, bool follow, int64_t root, const char *path) {
    char anchor[256];
    if (!follow && path && ui_link_anchor(root, path, true, anchor, sizeof anchor)) {
        scroll_line = ui_link_line_anchor(anchor);
        if (scroll_line < 0) scroll_line = yb_md_anchor_line(text, len, anchor);
    }
    if (scroll_line < 0 || !MD.n) return;
    int pick = 0;   /* the last section starting at or before the line */
    for (int i = 0; i < MD.n; i++) if (line_of_byte(MD.sec[i].from) <= (double)scroll_line) pick = i;
    if (MD.h[pick] <= 0) { cui_request_wakeup(ui, 0); return; }   /* not laid out yet: next frame */
    cui_scroll_to(ui, "md-preview", MD.y[pick] - 8 > 0 ? MD.y[pick] - 8 : 0);
    MD.flash = pick;
    MD.flash_clock = kit_clock_start(ui, TOC_FLASH);
    scroll_line = -1;
}

void ui_markdown_preview(cui_ctx *ui, const char *text, size_t len, uint64_t key, bool follow, int64_t root, const char *path) {
    if (!text) { text = ""; len = 0; key = 1; }
    PC.root = root;   /* the pictures' folder: the file's */
    PC.dir[0] = 0;
    if (path) {
        const char *slash = strrchr(path, '/');
        if (slash && (size_t)(slash - path) < sizeof PC.dir) yb_snprintf(PC.dir, sizeof PC.dir, "%.*s", (int)(slash - path), path);
    }
    for (int i = 0; i < MD.n; i++) {   /* the heights laid out last frame, before the sections may be another text's */
        if (!MD.built[i]) continue;
        char id[16];
        yb_snprintf(id, sizeof id, "md-box-%d", i);   /* (the box, not the markdown in it: with the gap under it) */
        MD.h[i] = cui_get_rect(ui, cui_make_id(ui, id)).h;
    }
    split(text, len, key);
    follow = follow && MD.nls > 0;
    const kit_palette *p = kit_pal();
    cui_rect area = cui_get_rect(ui, cui_make_id(ui, "md-area"));
    float pad = area.w >= 600 || area.w <= 0 ? PAD : PAD_NARROW;
    bool has_toc = MD.headings >= 2;
    bool pinned_fits = MD.pinned && has_toc && area.w - (TOC_PINNED_COLUMN + TOC_PINNED_EDGE) - 2 * pad >= TOC_PINNED_BODY;
    float reserved = pinned_fits ? TOC_PINNED_COLUMN + TOC_PINNED_EDGE : 0;
    float body_w = area.w > 0 ? area.w - 2 * pad - reserved : 600;
    if (body_w > MAX_WIDTH) body_w = MAX_WIDTH;
    if (body_w < 120) body_w = 120;
    PC.body_w = body_w;
    float body_left = reserved + pad + floorf((area.w - reserved - 2 * pad - body_w) / 2);
    if (body_left < pad) body_left = pad;
    cui_scroll_info si = cui_scroll_get(ui, "md-preview");
    cui_rect scroll_r = cui_get_rect(ui, cui_make_id(ui, "md-preview"));
    /* each section's top in the content (one not laid out since keeps the height it had) */
    float top = pad;
    for (int i = 0; i < MD.n; i++) {
        MD.y[i] = top;
        top += MD.h[i];
    }
    bool live = !follow && md_live_can();
    md_view mv = { si, scroll_r, pad };
    if (live) md_live_begin(ui, &mv, text, len);
    if (test_jump >= 0) { cui_scroll_jump(ui, "md-preview", test_jump); test_jump = -1; cui_request_redraw(ui); }   /* seen next frame, as a person's move */
    if (follow) sync_scroll(ui, si, pad);   /* with last frame's anchors */
    link_frame(ui, text, len, follow, root, path);
    bool clicked_code = false;    /* it is inline code: a path from the folder's top, or the end of one */
    const char *clicked = NULL;   /* a link clicked in a section this frame */
    if (test_link[0]) clicked = test_link;
    synced_y = si.y;
    MD.nanc = 0;
    cui_markdown_block blk[64];
    cui_box(ui, .id = "md-area", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        cui_scroll(ui, .id = "md-preview", .width = CUI_FILL, .height = CUI_FILL) {
            cui_row(ui, .width = CUI_FILL, .pad_left = body_left, .pad_top = pad, .pad_bottom = pad) {
                cui_column(ui, .width = CUI_PX(body_w)) {
                    cui_text_pointer mouse;
                    cui_id text_id = cui_make_id(ui, "md-text");
                    cui_selectable(ui, "md-text", .pointer = live ? &mouse : NULL) {
                        /* U10: a section a view or more away is a box of its height when it was laid out last; one not laid out
                         * for this text is built wherever it is, all when the width changed (their heights with it), and in the
                         * split view (its scroll follows the editor's by each block's line: a box has only its first) */
                        static float built_w;
                        bool all = follow || built_w != body_w || si.view_h <= 0;   /* split view: every block an anchor */
                        built_w = body_w;
                        if (live) md_live_pointer(ui, &mv, &mouse, text_id);
                        float gone = 0;   /* sections away in a row: one box */
                        for (int i = 0; i < MD.n; i++) {
                            char id[16], box[16];
                            yb_snprintf(id, sizeof id, "md-sec-%d", i);
                            yb_snprintf(box, sizeof box, "md-box-%d", i);
                            const md_section *s = &MD.sec[i];
                            MD.built[i] = all || MD.h[i] <= 0 || (MD.y[i] + MD.h[i] >= si.y - si.view_h && MD.y[i] <= si.y + 2 * si.view_h);
                            if (!MD.built[i]) {
                                gone += MD.h[i];
                                if (follow) anchor(line_of_byte(s->from), MD.y[i]);
                                continue;
                            }
                            if (gone > 0) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(gone)) {}
                            gone = 0;
                            cui_box(ui, .id = box, .width = CUI_FILL, .pad_bottom = i + 1 < MD.n ? 12 : 0) {
                                MD.scope[i] = cui_id_scope_now(ui);
                                if (live && md_live_steady(s->from, s->to)) cui_scroll_anchor(ui, cui_last_id(ui));
                                if (s->to > s->from || live) {   /* (a length of 0 would mean "to the NUL": none there) */
                                    cui_markdown_result mr = cui_markdown(ui, id, s->to > s->from ? text + s->from : "", .length = (int)(s->to - s->from), .image = md_picture, .image_user = &PC,
                                                                          .inline_image = md_inline_picture, .inline_image_user = &PC, .code_block = md_code, .code_block_user = &PC,
                                                                          .html = true, .table_grid = true, .tasks_read_only = !live, .edit = live ? md_live_edit(ui, s->from, s->to) : NULL,
                                                                          .code_link = md_code_link, .code_link_user = &PC,
                                                                          .definitions = MD.ndefs ? MD.defs : NULL, .definitions_length = (int)MD.ndefs);
                                    if (live && mr.task_offset >= 0) md_live_task(ui, s->from + (size_t)mr.task_offset, mr.task_checked);
                                    if (mr.link) { clicked = mr.link; clicked_code = mr.link_code; }
                                }
                                if (follow) {   /* this section's blocks, as laid out last frame: anchors for next frame */
                                    int nb = s->to > s->from ? cui_markdown_blocks(ui, id, blk, 64) : 0;
                                    if (!nb) anchor(line_of_byte(s->from), MD.y[i]);
                                    for (int k = 0; k < nb; k++) anchor(line_of_byte(s->from + (size_t)blk[k].offset), MD.y[i] + blk[k].y);
                                }
                            }
                        }
                        if (gone > 0) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(gone)) {}
                        float under = scroll_r.h - top - pad - 1;   /* the empty part of the view below a short text: a click there is one at its end */
                        if (live && under > 0) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(under)) {}
                    }
                    if (live) md_live_after(ui, &mv);
                }
            }
        }
        if (follow && MD.n) anchor((double)MD.nls, MD.y[MD.n - 1] + MD.h[MD.n - 1]);   /* the end: past the last line */
        if (clicked) {   /* (frame memory, or the test's: followed before it goes) */
            char href[YB_SUG_PATH_MAX];
            yb_snprintf(href, sizeof href, "%s", clicked);
            test_link[0] = 0;
            ui_open_link(ui, root, path && !clicked_code ? path : "", YB_PATH_LINK, clicked_code, href);
        }
        if (live) md_tools_view(ui, &mv, text, len);
        if (has_toc && area.w > 0 && body_left >= TOC_ROOM) toc(ui, area, scroll_r, si, area.x + body_left, body_w, pad, pinned_fits);
    }
    (void)p;
}
