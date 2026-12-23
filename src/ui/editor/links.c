/* Following a link: Cmd+click (Ctrl elsewhere) or F12 in the editor, a click in the Markdown preview or in the
 * conversation (views/mdtext.c). syntax/suggest.c finds the link (yb_link_at) and where a path may be (yb_ref_candidates: the
 * same places the core's check looks, core/fs/refs.c):
 *   an URL                   the system's browser
 *   #anchor                  this file's heading (the editor's caret to it, the preview scrolled to it)
 *   a path                   its file opened in a tab, from the file's folder (a link starting / from the root); the
 *                            first candidate the folder's file index (RK_FILEINDEX) has. The UI reads no project file:
 *                            the index says what is there. A bare include: also any file whose path ends with it
 *   path#anchor, path#L12    the file opened, then its heading or its line
 *   path:12, path:12-20      (as answers write) the file at that line, when path:12 itself is not a file
 *   an absolute path, file://  a file of the folder by its whole path
 *   a.c, core/a.c            (answers: bare) not there from the root: the file whose path ends with it; several: a menu asks
 * Not in the index: a file git ignores is looked for in its folder's listing (RK_DIR lists ignored entries too); a
 * folder or nothing there: a toast. With no index (not a repository) the path as written.
 * The index may not be in yet: the link waits for it LINK_WAIT; an anchor waits ANCHOR_WAIT for its file to open. */
#include "ui/editor/editor_internal.h"
#include "syntax/suggest.h"
#include <cui/cui_app.h>
#include <ctype.h>

#define LINK_WAIT 3.0     /* seconds a link waits for the folder's file index; then the path as written */
#define PICK_MAX 40       /* files a menu offers when several end with what an answer wrote; past it the rest are left out */
#define SEEN_MAX 1024     /* code spans remembered as a file's path or not (a slot each by its hash; another takes its place) */
#define SEEN_BUDGET 0.001 /* seconds a frame spends finding out about new ones; the rest wait for the next frame */
#define ANCHOR_WAIT 5.0   /* seconds an anchor waits for its file's editor or preview */

static struct { bool on; int64_t root; char from[512], target[YB_SUG_PATH_MAX]; int style; bool bare; double since; } PEND;
static struct { bool on; int64_t root; char path[512], anchor[256]; double since; bool editor_done, preview_done; } ANC;
static struct { bool on, open; int64_t root; char anchor[256], path[PICK_MAX][512]; int n; cui_rect at; } PICK;
static struct { uint64_t key, ver; bool file; } seen[SEEN_MAX];
static int followed, missed;   /* self test */
static char last_url[256];     /* self test: the URL followed last (a self test opens no browser) */

static void opened(int64_t root, const char *path, const char *anchor);
static bool line_suffix(char *path, char *anchor, size_t acap);

static void want_anchor(int64_t root, const char *path, const char *anchor) {
    if (!anchor || !anchor[0]) { ANC.on = false; return; }
    ANC.on = true;
    ANC.root = root;
    yb_snprintf(ANC.path, sizeof ANC.path, "%s", path);
    yb_snprintf(ANC.anchor, sizeof ANC.anchor, "%s", anchor);
    ANC.since = yb_now();
    ANC.editor_done = ANC.preview_done = false;
}

static bool has_file(const ui_paths *ix, const char *p) {   /* (a click: once; the index's order is git's, scanned) */
    for (int i = 0; i < ix->nfiles; i++) if (!strcmp(ix->p[i], p)) return true;
    return false;
}

static bool has_folder(const ui_paths *ix, const char *p) {   /* the index's folders, "a/", after its files */
    size_t n = strlen(p);
    for (int i = ix->nfiles; i < ix->n; i++) if (!strncmp(ix->p[i], p, n) && ix->p[i][n] == '/' && !ix->p[i][n + 1]) return true;
    return false;
}

/* a path git ignores is not in the index (research/, a build's output): its folder's listing says (RK_DIR, which lists
 * ignored entries too). 1 a file, 2 a folder, 0 not there, -1 the listing not here yet */
static int on_disk(int64_t root, const char *p) {
    const char *slash = strrchr(p, '/');
    char dir[YB_SUG_PATH_MAX];
    yb_snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - p) : 0, p);
    const char *name = slash ? slash + 1 : p;
    if (!*name) return 0;
    const ui_res *r = ui_res_use((yc_rkey){ RK_DIR, root, 0, dir }, YC_PRIO_VISIBLE);
    if (!r || (!r->data && r->state != RS_ERROR)) return -1;
    const ui_dir *d = r->data;
    for (int i = 0; d && i < d->n; i++) if (!strcmp(d->names[i], name)) return d->dirs[i] ? 2 : 1;
    return 0;
}

/* an absolute path or a file:// URL that is in root's folder: from the folder (path itself changed); false any other */
static bool from_folder(int64_t root, char *path) {
    const char *top = model_root_path(root), *p = path;
    if (!top || !*top) return false;
    if (!strncmp(p, "file://", 7)) { p += 7; if (p[0] == '/' && isalpha((unsigned char)p[1]) && p[2] == ':') p++; }   /* (file:///C:/a) */
    size_t n = strlen(top);
    while (n > 1 && (top[n - 1] == '/' || top[n - 1] == '\\')) n--;
    for (size_t i = 0; i < n; i++) {
        char a = p[i] == '\\' ? '/' : p[i], b = top[i] == '\\' ? '/' : top[i];
        if (a != b && !(i == 0 && n > 1 && top[1] == ':' && tolower((unsigned char)a) == tolower((unsigned char)b))) return false;
    }
    if (p[n] != '/' && p[n] != '\\') return false;
    memmove(path, p + n + 1, strlen(p + n + 1) + 1);
    for (char *q = path; *q; q++) if (*q == '\\') *q = '/';
    return true;
}

/* the index's files that are path, or end with "/path": the first cap in out; how many there are (stops past cap) */
static int by_end(const ui_paths *ix, const char *path, int *out, int cap) {
    size_t pl = strlen(path);
    int n = 0;
    for (int i = 0; i < ix->nfiles && n <= cap; i++) {
        size_t l = strlen(ix->p[i]);
        if (l < pl || memcmp(ix->p[i] + l - pl, path, pl) || (l > pl && ix->p[i][l - pl - 1] != '/')) continue;
        if (n < cap) out[n] = i;
        n++;
    }
    return n;
}

/* an answer's path that is not there from the root: the one file that ends with it opened, several asked about */
static bool open_by_end(cui_ctx *ui, int64_t root, const ui_paths *ix, const char *path, const char *anchor) {
    int at[PICK_MAX];
    while (!strncmp(path, "./", 2)) path += 2;
    int n = *path ? by_end(ix, path, at, PICK_MAX) : 0;
    if (!n) return false;
    if (n == 1) { opened(root, ix->p[at[0]], anchor); return true; }
    PICK.on = PICK.open = true;
    PICK.root = root;
    PICK.n = n < PICK_MAX ? n : PICK_MAX;
    for (int i = 0; i < PICK.n; i++) yb_snprintf(PICK.path[i], sizeof PICK.path[i], "%s", ix->p[at[i]]);
    yb_snprintf(PICK.anchor, sizeof PICK.anchor, "%s", anchor ? anchor : "");
    cui_vec2 m = cui_mouse_pos(ui);
    PICK.at = (cui_rect){ m.x, m.y, 1, 1 };
    followed++;
    return true;
}

bool ui_link_is_file(cui_ctx *ui, int64_t root, const char *code, int len) {
    if (!root || len < 3 || len > 255) return false;
    int dot = -1;   /* looks like a file's path: no spaces, and a dot in its name with something after it */
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)code[i];
        if (c <= ' ' || strchr("*?\"'<>|(){}[]$=,;&!`", c)) return false;
        if (c == '/' || c == '\\') dot = -1;
        else if (c == '.') dot = i;
    }
    if (dot < 0 || dot + 1 >= len) return false;
    uint64_t ver = 0, key = 1469598103934665603ull ^ (uint64_t)root * 0x9E3779B97F4A7C15ull;
    const ui_paths *ix = model_file_index(root, YC_PRIO_VISIBLE, &ver);
    if (!ix || !ix->nfiles) return false;
    for (int i = 0; i < len; i++) key = (key ^ (uint8_t)code[i]) * 1099511628211ull;
    int slot = (int)(key % SEEN_MAX);
    if (seen[slot].key == key && seen[slot].ver == ver) return seen[slot].file;
    static uint64_t frame;
    static double spent;
    if (frame != cui_frame_count(ui)) { frame = cui_frame_count(ui); spent = 0; }
    if (spent > SEEN_BUDGET) { cui_request_wakeup(ui, 0); return seen[slot].key == key && seen[slot].file; }   /* (as it was, till looked at again) */
    double t0 = yb_now();
    char path[256], anchor[32];
    yb_snprintf(path, sizeof path, "%.*s", len, code);
    line_suffix(path, anchor, sizeof anchor);
    bool abs = yb_path_absolute(path);
    const char *p = path;
    while (!strncmp(p, "./", 2)) p += 2;
    int at;
    bool file = abs ? from_folder(root, path) && has_file(ix, path) : *p && by_end(ix, p, &at, 1) > 0;
    seen[slot].key = key;
    seen[slot].ver = ver;
    seen[slot].file = file;
    spent += yb_now() - t0;
    return file;
}

static void opened(int64_t root, const char *path, const char *anchor) {
    ui_tab_open_file(root, path, false);
    want_anchor(root, path, anchor);
    followed++;
}

/* "a.c:12" or "a.c:12:5": the path and "L12"; false: no line there */
static bool line_suffix(char *path, char *anchor, size_t acap) {
    char *c = strrchr(path, ':');
    if (!c || !isdigit((unsigned char)c[1])) return false;
    char *dash = strchr(c, '-');   /* a.c:12-20: its first line */
    if (dash && isdigit((unsigned char)dash[1])) {
        for (char *p = dash + 1; *p; p++) if (!isdigit((unsigned char)*p)) return false;
        *dash = 0;
    }
    for (char *p = c + 1; *p; p++) if (!isdigit((unsigned char)*p)) return false;
    char *c2 = NULL;
    *c = 0;
    if ((c2 = strrchr(path, ':')) && c2[1]) {   /* a.c:12:5: the line is the first number */
        bool num = true;
        for (char *p = c2 + 1; *p; p++) num &= isdigit((unsigned char)*p) != 0;
        if (num) { yb_snprintf(anchor, acap, "L%s", c2 + 1); *c2 = 0; return true; }
    }
    yb_snprintf(anchor, acap, "L%s", c + 1);
    return true;
}

/* the pending link resolved and opened: true done (opened, or said why not), false waiting for the index */
static bool resolve(cui_ctx *ui) {
    char path[YB_SUG_PATH_MAX], anchor[256] = "";
    if (PEND.style == YB_PATH_LINK) yb_link_split(PEND.target, path, sizeof path, anchor, sizeof anchor);
    else yb_snprintf(path, sizeof path, "%s", PEND.target);
    if (!path[0]) {   /* #anchor: this file */
        want_anchor(PEND.root, PEND.from, anchor);
        followed++;
        return true;
    }
    bool whole = from_folder(PEND.root, path);   /* its whole path: from the folder now */
    char dir[512];
    const char *slash = whole ? NULL : strrchr(PEND.from, '/');
    yb_snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - PEND.from) : 0, PEND.from);
    const char *rel = path;
    if (PEND.style == YB_PATH_LINK && path[0] == '/') { dir[0] = 0; rel = path + 1; }   /* a link from the root */
    uint64_t ver = 0;
    const ui_paths *ix = model_file_index(PEND.root, YC_PRIO_VISIBLE, &ver);
    if (!ix && yb_now() - PEND.since < LINK_WAIT) return false;
    char (*c)[YB_SUG_PATH_MAX] = malloc(sizeof *c * YB_REF_CANDIDATES);
    if (!c) abort();   /* small: fatal when it fails */
    int style = PEND.style == YB_PATH_INCLUDE ? YB_PATH_PLAIN : PEND.style;
    int n = yb_ref_candidates(style, dir, rel, c, YB_REF_CANDIDATES);
    bool done = false;
    if (n && (!ix || !ix->n)) { opened(PEND.root, c[0], anchor); done = true; }   /* no index (not a repository): as written */
    for (int i = 0; i < n && !done; i++) if (has_file(ix, c[i])) { opened(PEND.root, c[i], anchor); done = true; }
    if (!done && ix && PEND.bare && PEND.style == YB_PATH_INCLUDE) {   /* found through -I: a file whose path ends with it */
        size_t pl = strlen(path);
        for (int i = 0; i < ix->nfiles && !done; i++) {
            size_t l = strlen(ix->p[i]);
            if (l > pl && ix->p[i][l - pl - 1] == '/' && !strcmp(ix->p[i] + l - pl, path)) { opened(PEND.root, ix->p[i], NULL); done = true; }
        }
    }
    bool folder = false;
    if (!done && ix) {   /* not in the index: one git ignores, from its folder's listing */
        bool wait = false;
        for (int i = 0; i < n && !done; i++) {
            int k = on_disk(PEND.root, c[i]);
            if (k == 1) { opened(PEND.root, c[i], anchor); done = true; }
            else if (k == 2) folder = true;
            else if (k < 0) wait = true;
        }
        if (!done && wait && yb_now() - PEND.since < LINK_WAIT) { free(c); return false; }
    }
    if (!done && ix && line_suffix(path, anchor, sizeof anchor)) {   /* an answer's "src/a.c:12" */
        n = yb_ref_candidates(YB_PATH_PLAIN, dir, path[0] == '/' ? path + 1 : path, c, YB_REF_CANDIDATES);
        for (int i = 0; i < n && !done; i++) if (has_file(ix, c[i])) { opened(PEND.root, c[i], anchor); done = true; }
    }
    if (!done && ix && !folder && PEND.bare && PEND.style == YB_PATH_LINK && path[0] != '/') done = open_by_end(ui, PEND.root, ix, path, anchor);
    if (!done) {
        missed++;
        for (int i = 0; i < n && ix && !folder; i++) folder = has_folder(ix, c[i]);
        char msg[700];
        if (folder) TRF(msg, sizeof msg, editor_link_folder, TS("path", path));
        else TRF(msg, sizeof msg, editor_link_missing, TS("path", path));
        kit_toast(ui, msg, 2);
    }
    free(c);
    return true;
}

void ui_open_link(cui_ctx *ui, int64_t root, const char *from, int style, bool bare, const char *target) {
    if (!target || !target[0]) return;
    bool url = (strstr(target, "://") != NULL && strncmp(target, "file://", 7)) || !strncmp(target, "mailto:", 7);
    if (url) {
        yb_snprintf(last_url, sizeof last_url, "%s", target);
        if (!getenv("YCODE_SELFTEST")) ui_open_url(target);
        followed++;
        return;
    }
    if (!root) return;
    PEND.on = true;
    PEND.root = root;
    yb_snprintf(PEND.from, sizeof PEND.from, "%s", from ? from : "");
    yb_snprintf(PEND.target, sizeof PEND.target, "%s", target);
    PEND.style = style;
    PEND.bare = bare;
    PEND.since = yb_now();
    if (resolve(ui)) PEND.on = false;
    else cui_request_wakeup(ui, 0.05f);
}

void ui_links_frame(cui_ctx *ui) {   /* view.c, once a frame: a link waiting for the file index */
    if (PEND.on) { if (resolve(ui)) PEND.on = false; else cui_request_wakeup(ui, 0.05f); }
    if (PICK.on) {
        if (PICK.open) { cui_popover_open(ui, "link-pick"); PICK.open = false; }
        kit_menu(ui, "link-pick", .placement = CUI_PLACE_BOTTOM_START, .width = 420, .anchor = PICK.at)
            for (int i = 0; i < PICK.n; i++) {
                cui_push_id_int(ui, i);
                if (kit_menu_item(ui, PICK.path[i], .icon = CUI_ICON_FILE)) { opened(PICK.root, PICK.path[i], PICK.anchor); PICK.on = false; }
                cui_pop_id(ui);
            }
    }
    if (ANC.on && yb_now() - ANC.since > ANCHOR_WAIT) ANC.on = false;
}

/* the anchor waiting for this file, for its editor (preview false) or its preview; given once to each */
bool ui_link_anchor(int64_t root, const char *path, bool preview, char *anchor, size_t cap) {
    if (!ANC.on || ANC.root != root || !path || strcmp(ANC.path, path) || (preview ? ANC.preview_done : ANC.editor_done)) return false;
    if (preview) ANC.preview_done = true; else ANC.editor_done = true;
    yb_snprintf(anchor, cap, "%s", ANC.anchor);
    return true;
}

/* "L12" (GitHub's): line 11 from 0; -1 not one */
int ui_link_line_anchor(const char *anchor) {
    if (anchor[0] != 'L' || !isdigit((unsigned char)anchor[1])) return -1;
    long v = strtol(anchor + 1, NULL, 10);
    return v > 0 && v < (1L << 30) ? (int)v - 1 : -1;
}

/* ---- in the editor ---- */
/* the link at the text's byte at (its line read whole, up to the suggest limit); false none */
bool yc_ed_link_at(size_t at, yb_link *out, size_t *line_start) {
    if (!D.text) return false;
    size_t line = yb_text_line_of(D.text, at), ls = yb_text_line_start(D.text, line), le = yb_text_line_end(D.text, line);
    if (le - ls > 4096) return false;
    char buf[4097];
    for (size_t i = ls; i < le; i++) buf[i - ls] = (char)yb_text_byte(D.text, i);
    buf[le - ls] = 0;
    if (!yb_link_at(buf, le - ls, at - ls, D.lang, out)) return false;
    if (line_start) *line_start = ls;
    return true;
}

bool yc_ed_follow_link(cui_ctx *ui, size_t at) {   /* Cmd+click, F12: true when there was a link to follow */
    yb_link k;
    if (!ed_link_at(at, &k, NULL)) return false;
    ui_open_link(ui, D.root, D.path, k.style, k.bare, k.target);
    return true;
}

/* each frame of an editor: an anchor waiting for its file, the caret to its heading or line (a third down the view) */
void yc_ed_links_frame(void) {
    char anchor[256];
    if (!D.text || !D.path || !ui_link_anchor(D.root, D.path, false, anchor, sizeof anchor)) return;
    int line = ui_link_line_anchor(anchor);
    if (line < 0) {
        size_t n = 0;
        char *text = kit_editor_text(&n);
        line = text ? yb_md_anchor_line(text, n, anchor) : -1;
        free(text);
    }
    if (line < 0 || (size_t)line >= yb_text_lines(D.text)) return;
    unfold_around((size_t)line);
    D.nex = 0;
    move_to(yb_text_line_start(D.text, (size_t)line), false);
    D.sy = (double)row_of((size_t)line) * UI_CODE_LINE - (D.area.h > 0 ? D.area.h : 600) / 3;
    if (D.sy < 0) D.sy = 0;
    D.want_x = -1;
}

int ui_links_test_pick(int open) {   /* self test: how many files the menu offers; open >= 0: that one chosen */
    if (open >= 0 && open < PICK.n) opened(PICK.root, PICK.path[open], PICK.anchor);
    if (open >= 0) PICK.on = false;
    return PICK.on ? PICK.n : 0;
}
const char *ui_links_test_url(void) { return last_url; }
void ui_links_test_counts(int *f, int *m) { *f = followed; *m = missed; }
bool kit_editor_test_follow(cui_ctx *ui, int line, int col) {   /* self test: Cmd+click at that line and byte */
    if (!D.text) return false;
    size_t at = yb_text_line_start(D.text, (size_t)line) + (size_t)col;
    return ed_follow_link(ui, at);
}
