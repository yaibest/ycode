/* Pasting into the Markdown preview being edited (docs/design/editor/markdown-insert.md MI3, MI4): an address over words is
 * their link, a spreadsheet's cells a table, a web page's words Markdown, a picture a file beside the text with its link.
 * What fits none of these is the editor's own paste. The rules are ybase's (text/mdedit.h, mdcells.h, mdhtml.h). */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/lang/tr.h"
#include "text/mdcells.h"
#include "text/mdhtml.h"
#include <cui/cui_app.h>
#include <stdlib.h>
#include <string.h>

/* ---- the clipboard ---- */

static struct { bool on; char *html; unsigned char *png; size_t npng; } FAKE;   /* self test: what it holds besides text */

void ui_mdpaste_test_clip(const char *html, const unsigned char *png, size_t n) {
    free(FAKE.html);
    free(FAKE.png);
    memset(&FAKE, 0, sizeof FAKE);
    FAKE.on = true;
    if (html) FAKE.html = yb_strdup(html);
    if (png && (FAKE.png = malloc(n))) { memcpy(FAKE.png, png, n); FAKE.npng = n; }
}

static char *clip_html(void) {
    if (FAKE.on) return FAKE.html ? yb_strdup(FAKE.html) : NULL;
    return cui_app_clipboard_html(NULL, YB_MDHTML_MAX);
}

static unsigned char *clip_picture(size_t *n, int *format) {
    if (!FAKE.on) return cui_app_clipboard_image_raw(NULL, YC_ATTACH_MAX, n, format);
    unsigned char *p = FAKE.png ? malloc(FAKE.npng) : NULL;
    if (!p) return NULL;
    memcpy(p, FAKE.png, *n = FAKE.npng);
    *format = CUI_CLIP_PNG;
    return p;
}

/* ---- what the text is ---- */

static bool is_url(const char *s, size_t n) {
    static const char *const START[] = { "https://", "http://", "mailto:" };
    size_t k = 0;
    for (size_t i = 0; i < 3 && !k; i++) if (n > strlen(START[i]) && !strncmp(s, START[i], strlen(START[i]))) k = 1;
    for (size_t i = 0; k && i < n; i++) if ((unsigned char)s[i] <= ' ') k = 0;
    return k;
}

static bool is_picture_url(const char *s, size_t n) {
    static const char *const EXT[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg", ".avif", ".bmp" };
    size_t e = 0;
    while (e < n && s[e] != '?' && s[e] != '#') e++;
    for (size_t i = 0; i < sizeof EXT / sizeof EXT[0]; i++) {
        size_t k = strlen(EXT[i]);
        if (e > k && !strncasecmp(s + e - k, EXT[i], k)) return true;
    }
    return false;
}

/* the Markdown is one paragraph: it goes among the words at the caret */
static bool one_paragraph(const char *s, size_t n) {
    if (!n || strstr(s, "\n\n")) return false;
    if (strchr("#>|<-+", s[0]) || !strncmp(s, "```", 3) || !strncmp(s, "~~~", 3) || (s[0] == '*' && s[1] == ' ')) return false;
    size_t d = strspn(s, "0123456789");
    return !(d && (s[d] == '.' || s[d] == ')') && s[d + 1] == ' ');
}

/* ---- blocks ---- */

/* the caret is within a paragraph's words, out of a list and a quote: the block goes between its two halves */
static bool splits(const md_doc *m) {
    size_t line = yb_text_line_of(m->t, m->a), s = yb_text_line_start(m->t, line), e = yb_text_line_end(m->t, line);
    int c = s < e ? yb_text_byte(m->t, s) : -1;
    return c >= 0 && !strchr(" \t\r-*+>#|<0123456789", c);
}

static bool blank(const yb_text *t, size_t at) { int c = yb_text_byte(t, at); return c == ' ' || c == '\t'; }

static bool put_block(const md_doc *m, void *u, yb_md_edit *e) {
    const char *block = u;
    if (md_write_kind(m, m->a) != YB_MD_PROSE) return false;
    if (!splits(m)) return yb_md_block_in(m->t, m->from, m->a, block, e);
    size_t line = yb_text_line_of(m->t, m->a), s = yb_text_line_start(m->t, line), z = yb_text_line_end(m->t, line);
    const char *eol = z > s && yb_text_byte(m->t, z - 1) == '\r' ? "\r\n" : "\n";
    if (*eol == '\r') z--;
    yb_buf o = { 0 };
    size_t a = m->a, b = m->a;   /* the blanks around the caret go: they would end one half and begin the other */
    while (a > s && blank(m->t, a - 1)) a--;
    while (b < z && blank(m->t, b)) b++;
    if (a > s) { yb_buf_puts(&o, eol); yb_buf_puts(&o, eol); }
    for (const char *p = block; *p; p++) if (*p == '\n') yb_buf_puts(&o, eol); else yb_buf_append(&o, p, 1);
    size_t end = a + o.len;
    if (b < z) { yb_buf_puts(&o, eol); yb_buf_puts(&o, eol); }
    *e = (yb_md_edit){ .at = a, .del = b - a, .n = o.len, .anchor = end, .caret = end };
    e->ins = yb_buf_take(&o);
    return true;
}

static bool paste_block(md_doc *m, char *md) {   /* md: malloc'd, freed */
    size_t n = strlen(md);
    while (n && (md[n - 1] == '\n' || md[n - 1] == '\r')) md[--n] = 0;
    for (char *p = md; *p; p++) if (*p == '\1') *p = ' ';   /* (yb_md_block_in's mark for the caret) */
    yb_md_edit e;
    bool ok = n && md_write_over(m, m->a, m->b, put_block, md, &e) && md_write_make(&e);
    free(md);
    return ok;
}

/* ---- pictures: made PNG on the paste's thread, written by the core, then linked ---- */

#define PICTURES 8            /* on their way; past them a paste is refused (said) */
#define PICTURE_WAIT 60.0     /* s; no answer by then (a core of an older build): given up, said */
static struct { int seq; int64_t root; char path[1024], made[1100]; double since; } PIC[PICTURES];
static int pic_seq;

static void pic_failed(void) { yb_replace(&M.toast_text, TR(composer_paste_failed)); M.toast_tone = 2; }

static void pic_told(const char *made) {   /* where it is: its link was not put in */
    char s[1200];
    TRF(s, sizeof s, md_picture_saved, TS("path", made));
    yb_replace(&M.toast_text, s);
    M.toast_tone = 0;
}

static bool paste_picture(void) {
    int64_t root;
    const char *path = kit_editor_doc_path(&root);
    size_t n = 0;
    int format = 0, i = 0;
    if (!path || strlen(path) >= sizeof PIC[0].path) return false;
    unsigned char *raw = clip_picture(&n, &format);
    if (!raw) return false;
    while (i < PICTURES && PIC[i].seq) i++;
    if (i == PICTURES) { free(raw); pic_failed(); return true; }
    PIC[i].seq = ++pic_seq;
    PIC[i].root = root;
    PIC[i].made[0] = 0;
    PIC[i].since = yb_now();
    yb_snprintf(PIC[i].path, sizeof PIC[i].path, "%s", path);
    if (!ui_picture_submit(PIC[i].seq, root, path, raw, n, format)) ui_md_pictured(PIC[i].seq, NULL);
    return true;
}

/* made: the picture's path from the root (the core's answer), NULL: it could not be kept. Linked in the preview's next frame */
void ui_md_pictured(int seq, const char *made) {
    for (int i = 0; i < PICTURES; i++) {
        if (!seq || PIC[i].seq != seq) continue;
        if (!made || strlen(made) >= sizeof PIC[i].made) { PIC[i].seq = 0; if (!made) pic_failed(); return; }
        yb_snprintf(PIC[i].made, sizeof PIC[i].made, "%s", made);
        ui_tab *tab = ui_tab_active();
        if (!tab || tab->kind != TAB_FILE || !tab->path || tab->root != PIC[i].root || strcmp(tab->path, PIC[i].path)) { PIC[i].seq = 0; pic_told(made); }
    }
}

static bool link_picture(int i) {   /* into the document it was pasted in, still the pane's */
    int64_t root;
    const char *path = kit_editor_doc_path(&root);
    md_doc m;
    if (!path || root != PIC[i].root || strcmp(path, PIC[i].path) || !md_write_doc(&m)) return false;
    const char *slash = strrchr(path, '/');
    size_t dir = slash ? (size_t)(slash - path) + 1 : 0;
    yb_md_edit e;
    return yb_md_link(m.t, m.from, m.a, m.b, PIC[i].made + (strncmp(PIC[i].made, path, dir) ? 0 : dir), true, &e) && md_write_make(&e);
}

bool md_paste_waiting(void) {
    for (int i = 0; i < PICTURES; i++) if (PIC[i].seq) return true;
    return false;
}

void md_paste_frame(cui_ctx *ui) {
    for (int i = 0; i < PICTURES; i++) {
        if (!PIC[i].seq) continue;
        double age = yb_now() - PIC[i].since;
        if (PIC[i].made[0]) {
            if (!md_live_on() || !link_picture(i)) {   /* another file by now, or the caret in code: where it is, said */
                pic_told(PIC[i].made);
            }
            PIC[i].seq = 0;
        } else if (age > PICTURE_WAIT) { PIC[i].seq = 0; pic_failed(); }
        else cui_request_wakeup(ui, (float)(PICTURE_WAIT - age) + 0.1f);
    }
}

/* ---- the paste ---- */

bool md_paste(cui_ctx *ui) {   /* true: done; false: the editor's own paste */
    md_doc m;
    if (!md_live_on() || !md_write_doc(&m)) return false;
    const char *got = cui_get_clipboard_text(ui);
    size_t n = got ? strlen(got) : 0;
    if (!n) return paste_picture();
    int kind = md_write_kind(&m, m.a);
    if (kind == YB_MD_TABLE) return md_write_cell(got, n);
    if (kind != YB_MD_PROSE || md_write_kind(&m, m.b) != YB_MD_PROSE || md_write_in_code(&m, m.a)) return false;
    size_t a = 0, z = n;
    while (a < z && strchr(" \t\r\n", got[a])) a++;
    while (z > a && strchr(" \t\r\n", got[z - 1])) z--;
    bool line = m.a == m.b || yb_text_line_of(m.t, m.a) == yb_text_line_of(m.t, m.b), picture = is_picture_url(got + a, z - a);
    yb_md_edit e;
    if (line && is_url(got + a, z - a) && (m.a != m.b || picture)) {
        char *url = yb_strndup(got + a, z - a);
        bool ok = yb_md_link(m.t, m.from, m.a, m.b, url, m.a == m.b, &e) && md_write_make(&e);
        free(url);
        if (ok) return true;
    }
    char *md = yb_md_from_tsv(got, n);
    if (md) return paste_block(&m, md);
    char *html = clip_html();
    if (!html) return false;
    bool rich = false;
    size_t k = 0;
    md = yb_md_from_html(html, strlen(html), &rich, &k);
    free(html);
    if (!md || !rich) { free(md); return false; }
    while (k && md[k - 1] == '\n') md[--k] = 0;
    if (!one_paragraph(md, k)) return paste_block(&m, md);
    bool ok = kit_editor_doc_replace(m.a, m.b - m.a, md, k, m.a + k, m.a + k, false);
    free(md);
    if (ok) md_live_wrote();
    return ok;
}
