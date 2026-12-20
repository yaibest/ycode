/* The editor's completion list (the setting editor.suggest, on): a list under the caret while typing, as VS Code's and
 * Zed's, of what fits there (syntax/suggest.c says what the caret is in):
 *   a word      this file's names (its symbols), its language's keywords and built-ins, its words (complete.c's list);
 *               in a string or a comment only the words. Opens by itself from SUG_WORD_MIN characters, Ctrl+Space at once
 *   a path      in an #include "...", an import './...', a Python from .pkg, a Markdown link, a string starting ./ or
 *               ../: the folder's entries (RK_DIR, from the core: the UI reads no project file), a folder taken goes on
 *               into it. A bare include or link with no / yet: the folder's files by name too (RK_FILEINDEX, scored a
 *               slice a frame), put in as the path from the includes' root (learned from the file's own includes) or
 *               from the file's folder
 *   an anchor   in a Markdown link after #: this file's headings, put in as GitHub makes their anchors
 * Ranked by text/fuzzy.c (the first letter must match, a prefix first, then names over words); ↑ ↓ pick, Tab or Return
 * takes it, Esc puts it away until another word is started. The list follows typing: a caret moved without an edit
 * (a click, an arrow) or a command closes it. Bounded: SUG_MAX rows (past them "N more"), a slice of the index a frame. */
#include "ui/editor/editor_internal.h"
#include "syntax/suggest.h"
#include "text/fuzzy.h"
#ifdef _WIN32
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

#define SUG_MAX 60               /* rows a list keeps; past them the count of the rest, "type more" */
#define SUG_ROWS 9               /* rows in view; more scroll */
#define SUG_ROW 24.0f
#define SUG_W 380.0f
#define SUG_WORD_MIN 2           /* characters of a word typed before the list opens by itself */
#define SUG_INDEX_MIN 2          /* characters typed before a bare include or link looks through the folder's files */
#define SUG_SCAN_S 0.001         /* of the UI thread a frame for scoring the file index */
#define SUG_LINE_MAX 4096        /* bytes of the caret's line looked at */

enum { SK_WORD, SK_KEYWORD, SK_BUILTIN, SK_SYMBOL, SK_DIR, SK_FILE, SK_INDEX, SK_ANCHOR };

typedef struct { const char *s; long score; uint8_t kind, sym; } cand;   /* while ranking: s points into the source */
typedef struct {
    uint8_t kind, sym;
    char label[160], insert[300], detail[160];
    unsigned char marked[160];   /* the label's bytes the query matched (1) */
} sug_item;

static struct {
    ed_doc *doc;                 /* the editor and the document (its text) the state is of */
    const void *text;
    bool armed, manual, shown;
    int hl;
    bool moved;
    cand c[SUG_MAX];
    int nc, more;
    sug_item it[SUG_MAX];
    int n;
    size_t start;                /* the text's byte the taken one replaces from (to the caret) */
    yc_suggest_ctx ctx;
    char sig[1200];              /* what the list was ranked for: a new one ranks again */
    char needle[256];
    size_t nq;
    size_t last_caret;
    unsigned long last_ver;
    size_t dismissed;            /* Esc: the start it was put away at, + 1; 0 none */
    char base[YC_SUG_PATH_MAX];  /* PATH: the folder listed, from the root ("" the root) */
    const ui_paths *ix;          /* the file index being scored (this frame's), from scan_at; -1 done */
    int scan_at;
    yc_suggest_habits hab;       /* the file's habits, for hab_ver */
    unsigned long hab_ver;
    const void *hab_text;        /* (a document is its text: a pane's editor shows another file with the same ed) */
    char inc_root[256];          /* the includes' root learned (from the index inc_ix), "" none */
    uint64_t inc_ix;
    const void *inc_text;
    cui_rect panel;              /* the rows' rectangle last frame (a press on it keeps the list while the editor loses the keyboard) */
    uint64_t uid, hab_uid, inc_uid;   /* the document's id with each text above: a closed file's text address may be the next one's */
} S;

static bool same_doc(void) { return S.doc == ed && S.text == (const void *)D.text && S.uid == ed_doc_uid(); }
static void reset(void) { memset(&S, 0, sizeof S); S.doc = ed; S.text = D.text; S.uid = ed_doc_uid(); }
bool ed_suggest_shown(void) { return S.shown && same_doc(); }

static void hide(cui_ctx *ui) {
    if (cui_popover_is_open(ui, "ed-suggest")) cui_popover_close(ui, "ed-suggest");
    S.shown = false;
    S.panel = (cui_rect){ 0, 0, 0, 0 };
}

void ed_suggest_cancel(void) { S.armed = S.manual = false; S.sig[0] = 0; }

void ed_suggest_typed(void) {
    if (!same_doc()) reset();
    S.armed = true;
    S.last_caret = D.caret;
    S.last_ver = D.hist ? yc_history_version(D.hist) : 0;
}

void ed_suggest_manual(void) { ed_suggest_typed(); S.manual = true; S.dismissed = 0; S.sig[0] = 0; }

/* ---- ranking ---- */
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* s's score for what is typed: -1 no match. The first letter must match (as VS Code's); a prefix far ahead */
static long rate(const char *s) {
    const char *p = S.ctx.prefix;
    size_t pn = strlen(p);
    if (!S.nq) return 0;
    if (lower((unsigned char)s[0]) != (unsigned char)S.needle[0]) return -1;
    long f = yc_fuzzy_score(S.needle, S.nq, s, NULL);
    if (f < 0) return -1;
    if (!strncasecmp(s, p, pn)) f += 1000;
    if (!strncmp(s, p, pn)) f += 100;
    return f;
}

static bool listed(const char *s) {
    for (int i = 0; i < S.nc; i++) if (!strcmp(S.c[i].s, s)) return true;
    return false;
}

/* into the SUG_MAX best (by score, then the order added); more counts those past them */
static void add(const char *s, long score, int kind, int sym) {
    if (S.nc == SUG_MAX && score <= S.c[SUG_MAX - 1].score) { S.more++; return; }
    if (S.nc == SUG_MAX) S.more++;
    int at = S.nc < SUG_MAX ? S.nc++ : SUG_MAX - 1;
    while (at > 0 && score > S.c[at - 1].score) { S.c[at] = S.c[at - 1]; at--; }
    S.c[at] = (cand){ s, score, (uint8_t)kind, (uint8_t)sym };
}

static void words_list(void) {
    yc_suggest_ctx *x = &S.ctx;
    size_t pn = strlen(x->prefix);
    bool code = !x->in_string && !x->in_comment;
    if (code) {
        int ns = 0;
        const yc_symbol *sy = ui_editor_symbols(&ns);
        for (int i = 0; i < ns; i++) {
            if (sy[i].kind == YC_SYM_HEADING || sy[i].kind == YC_SYM_SECTION || !sy[i].name || !strcmp(sy[i].name, x->prefix) || listed(sy[i].name)) continue;
            long r = rate(sy[i].name);
            if (r >= 0) add(sy[i].name, r + 40 - (S.nq ? 0 : i), SK_SYMBOL, sy[i].kind);
        }
        for (int pass = 0; pass < 2 && D.lang; pass++)
            for (const char *const *k = pass ? D.lang->builtins : D.lang->keywords; k && *k; k++) {
                if (strlen(*k) <= pn || listed(*k)) continue;
                long r = rate(*k);
                if (r >= 0) add(*k, r + (pass ? 15 : 20), pass ? SK_BUILTIN : SK_KEYWORD, 0);
            }
    }
    const ed_words *w = &D.words;
    for (int cs = 0; cs < (S.nq ? 2 : 1); cs++) {   /* the words starting with the first letter, either case (sorted by bytes) */
        int lo = 0, hi = w->n;
        char first = S.nq ? (char)(cs ? S.needle[0] - 32 : S.needle[0]) : 0;
        if (cs && (S.needle[0] < 'a' || S.needle[0] > 'z')) break;
        if (S.nq) {
            while (lo < hi) { int mid = (lo + hi) / 2; if ((unsigned char)w->blob[w->off[mid]] < (unsigned char)first) lo = mid + 1; else hi = mid; }
        }
        for (int i = lo; i < w->n; i++) {
            const char *s = w->blob + w->off[i];
            if (S.nq && s[0] != first) break;
            if (!strcmp(s, x->prefix) || strlen(s) <= pn) continue;
            long r = rate(s);
            if (r < 0) continue;
            r += w->count[i] < 30 ? (long)w->count[i] : 30;
            if (S.nc == SUG_MAX && r <= S.c[SUG_MAX - 1].score) { S.more++; continue; }
            if (listed(s)) continue;
            add(s, r, SK_WORD, 0);
        }
    }
}

/* ---- paths ---- */
/* dir + rel, with . and .. taken out, into out ("" the root); false past the root or the room */
static bool join(char *out, size_t cap, const char *dir, const char *rel) {
    char buf[1100];
    int n = yc_snprintf(buf, sizeof buf, "%s%s%s", dir, dir[0] && rel[0] ? "/" : "", rel);
    if (n < 0 || (size_t)n >= sizeof buf) return false;
    size_t k = 0;
    out[0] = 0;
    for (char *seg = buf; seg && *seg;) {
        char *slash = strchr(seg, '/');
        if (slash) *slash = 0;
        if (!strcmp(seg, "..")) {
            if (!k) return false;
            while (k > 0 && out[k - 1] != '/') k--;
            if (k > 0) k--;
            out[k] = 0;
        } else if (seg[0] && strcmp(seg, ".")) {
            size_t sl = strlen(seg);
            if (k + sl + 2 > cap) return false;
            if (k) out[k++] = '/';
            memcpy(out + k, seg, sl + 1);
            k += sl;
        }
        seg = slash ? slash + 1 : NULL;
    }
    return true;
}

static void file_dir(char *out, size_t cap) {
    const char *p = D.path ? D.path : "", *slash = strrchr(p, '/');
    yc_snprintf(out, cap, "%.*s", slash ? (int)(slash - p) : 0, p);
}

/* the path from folder `from` to `to` (both from the root): "../" as needed */
static void rel_from(const char *from, const char *to, char *out, size_t cap) {
    size_t i = 0, common = 0;
    while (from[i] && to[i] && from[i] == to[i]) { i++; if (from[i] == '/' && to[i] == '/') common = i + 1; }
    if (!from[i] && (to[i] == '/' || !from[0])) common = from[0] ? i + 1 : 0;
    size_t k = 0;
    out[0] = 0;
    if (from[common]) {   /* a "../" for each folder of from past the common part */
        for (const char *p = from + common; *p; p++)
            if ((p == from + common || p[-1] == '/') && k + 3 < cap) { memcpy(out + k, "../", 3); k += 3; }
    }
    yc_snprintf(out + k, cap - k, "%s", to + common);
}

static void habits(void) {
    unsigned long v = D.hist ? yc_history_version(D.hist) : 0;
    if (S.hab_text == (const void *)D.text && S.hab_uid == ed_doc_uid() && S.hab_ver == v) return;
    S.hab_text = D.text;
    S.hab_uid = ed_doc_uid();
    S.hab_ver = v;
    size_t end = yc_text_line_start(D.text, YC_SUG_HABIT_LINES);
    char *t = yc_text_dup(D.text, 0, end);
    yc_suggest_habits_of(t, end, D.lang, &S.hab);
    free(t);
}

/* the includes' root: where the file's own bare includes are found in the folder ("src/" for "ui/x.h" at src/ui/x.h),
 * the most common; once an index version */
static void include_root(const ui_paths *ix, uint64_t ver) {
    if (S.inc_text == (const void *)D.text && S.inc_uid == ed_doc_uid() && S.inc_ix == ver) return;
    S.inc_text = D.text;
    S.inc_uid = ed_doc_uid();
    S.inc_ix = ver;
    S.inc_root[0] = 0;
    habits();
    char roots[YC_SUG_HABIT_INCLUDES][256];
    int votes[YC_SUG_HABIT_INCLUDES] = { 0 }, nroots = 0;
    for (int h = 0; h < S.hab.nincludes && ix; h++) {
        const char *inc = S.hab.includes[h];
        size_t il = strlen(inc);
        for (int i = 0; i < ix->nfiles; i++) {
            const char *p = ix->p[i];
            size_t pl = strlen(p);
            if (pl < il || strcmp(p + pl - il, inc) || (pl > il && p[pl - il - 1] != '/') || pl - il >= 256) continue;
            int r = 0;
            while (r < nroots && (strlen(roots[r]) != pl - il || strncmp(roots[r], p, pl - il))) r++;
            if (r == nroots) { yc_snprintf(roots[r], sizeof roots[r], "%.*s", (int)(pl - il), p); nroots++; }
            votes[r]++;
            break;
        }
    }
    int best = -1;
    for (int r = 0; r < nroots; r++) if (best < 0 || votes[r] > votes[best]) best = r;
    if (best >= 0) yc_snprintf(S.inc_root, sizeof S.inc_root, "%s", roots[best]);
}

static bool header_name(const char *s) {
    const char *dot = strrchr(s, '.');
    static const char *const exts[] = { ".h", ".hh", ".hpp", ".hxx", ".inc", ".inl", ".def", NULL };
    for (int i = 0; dot && exts[i]; i++) if (!strcmp(dot, exts[i])) return true;
    return false;
}

static void dir_list(const ui_dir *d) {
    yc_suggest_ctx *x = &S.ctx;
    size_t pn = strlen(x->prefix);
    for (int i = 0; i < d->n; i++) {
        const char *s = d->names[i];
        if (!strcmp(s, ".git") || (s[0] == '.' && x->prefix[0] != '.')) continue;
        if (!d->dirs[i] && D.path) {   /* the file itself: not offered (a link to itself is an anchor) */
            size_t bl = strlen(S.base);
            if (!strncmp(D.path, S.base, bl) && (bl ? D.path[bl] == '/' : true) && !strcmp(D.path + bl + (bl ? 1 : 0), s)) continue;
        }
        if (d->ignored[i] && (!pn || strncasecmp(s, x->prefix, pn))) continue;   /* git ignores it: only when its name is typed */
        if (x->style == YC_PATH_PYMOD) {
            const char *dot = strrchr(s, '.');
            if (d->dirs[i] ? !strcmp(s, "__pycache__") : !(dot && (!strcmp(dot, ".py") || !strcmp(dot, ".pyi")))) continue;
        }
        long r = S.nq ? rate(s) : -i;
        if (S.nq && r < 0) continue;
        add(s, r + 500, d->dirs[i] ? SK_DIR : SK_FILE, 0);   /* (the folder's own before the index's) */
    }
}

/* a slice of the file index: its files by name (a bare include: headers only), until the time is up */
static void index_scan(void) {
    const ui_paths *ix = S.ix;
    if (!ix || S.scan_at < 0) return;
    double until = yc_now() + SUG_SCAN_S;
    int i = S.scan_at;
    bool inc = S.ctx.style == YC_PATH_INCLUDE;
    size_t bl = strlen(S.base);
    for (; i < ix->nfiles; i++) {
        if ((i & 255) == 255 && yc_now() > until) break;
        const char *p = ix->p[i], *slash = strrchr(p, '/'), *name = slash ? slash + 1 : p;
        if (inc && !header_name(name)) continue;
        if ((size_t)(name - p) == bl + (bl ? 1 : 0) && !strncmp(p, S.base, bl)) continue;   /* in the folder listed: there already */
        long r = rate(name);
        if (r < 0) continue;
        r -= (long)(strlen(p) / 8);
        if (S.nc == SUG_MAX && r <= S.c[SUG_MAX - 1].score) { S.more++; continue; }
        add(p, r, SK_INDEX, 0);
    }
    S.scan_at = i < ix->nfiles ? i : -1;
}

/* ---- the items, from the candidates ---- */
static void mark(sug_item *it) {
    memset(it->marked, 0, sizeof it->marked);
    if (!S.nq) return;
    size_t pos[128], cp = 0;
    if (yc_fuzzy_score(S.needle, S.nq, it->label, pos) < 0) return;
    size_t q = 0;
    for (size_t b = 0; it->label[b] && b < sizeof it->marked && q < S.nq; b++) {
        if (((unsigned char)it->label[b] & 0xC0) == 0x80) { it->marked[b] = it->marked[b - 1]; continue; }
        if (cp == pos[q]) { it->marked[b] = 1; q++; }
        cp++;
    }
}

static void escape_link(const char *s, char *out, size_t cap) {   /* a link's spaces and parentheses as %xx */
    size_t k = 0;
    for (; *s && k + 4 < cap; s++) {
        if (*s == ' ' || *s == '(' || *s == ')') k += (size_t)yc_snprintf(out + k, cap - k, "%%%02X", (unsigned char)*s);
        else out[k++] = *s;
    }
    out[k] = 0;
}

static void file_insert(const char *name, char *out, size_t cap) {
    int style = S.ctx.style;
    const char *dot = strrchr(name, '.');
    size_t n = strlen(name);
    if (style == YC_PATH_MODULE) {
        size_t cut = n >= 5 && !strcmp(name + n - 5, ".d.ts") ? n - 5 : dot && (!strcmp(dot, ".ts") || !strcmp(dot, ".tsx") || !strcmp(dot, ".js") || !strcmp(dot, ".jsx")) ? (size_t)(dot - name) : n;
        habits();
        bool js = cut < n && S.hab.js_ext > S.hab.js_bare && n - cut != 5;   /* ESM's habit: ./x.js for x.ts */
        yc_snprintf(out, cap, "%.*s%s", (int)cut, name, js ? ".js" : "");
    } else if (style == YC_PATH_PYMOD) yc_snprintf(out, cap, "%.*s", dot ? (int)(dot - name) : (int)n, name);
    else if (style == YC_PATH_LINK) escape_link(name, out, cap);
    else yc_snprintf(out, cap, "%s", name);
}

static void materialize(void) {
    char fdir[YC_SUG_PATH_MAX];
    file_dir(fdir, sizeof fdir);
    S.n = 0;
    for (int i = 0; i < S.nc; i++) {
        const cand *c = &S.c[i];
        sug_item *it = &S.it[S.n];
        memset(it, 0, sizeof *it);
        it->kind = c->kind;
        it->sym = c->sym;
        switch (c->kind) {
        case SK_DIR:
            yc_snprintf(it->label, sizeof it->label, "%s/", c->s);
            if (S.ctx.style == YC_PATH_PYMOD) yc_snprintf(it->insert, sizeof it->insert, "%s", c->s);
            else if (S.ctx.style == YC_PATH_LINK) { escape_link(c->s, it->insert, sizeof it->insert - 1); strcat(it->insert, "/"); }
            else yc_snprintf(it->insert, sizeof it->insert, "%s/", c->s);
            break;
        case SK_FILE:
            yc_snprintf(it->label, sizeof it->label, "%s", c->s);
            file_insert(c->s, it->insert, sizeof it->insert);
            break;
        case SK_INDEX: {
            const char *slash = strrchr(c->s, '/');
            yc_snprintf(it->label, sizeof it->label, "%s", slash ? slash + 1 : c->s);
            yc_snprintf(it->detail, sizeof it->detail, "%.*s", slash ? (int)(slash - c->s) : 0, c->s);
            size_t rl = strlen(S.inc_root);
            char path[600];
            if (S.ctx.style == YC_PATH_INCLUDE && rl && !strncmp(c->s, S.inc_root, rl)) yc_snprintf(path, sizeof path, "%s", c->s + rl);
            else rel_from(fdir, c->s, path, sizeof path);
            if (S.ctx.style == YC_PATH_LINK) escape_link(path, it->insert, sizeof it->insert);
            else yc_snprintf(it->insert, sizeof it->insert, "%s", path);
            break;
        }
        case SK_ANCHOR:
            yc_snprintf(it->label, sizeof it->label, "%s", c->s);
            yc_md_slug(c->s, it->insert, sizeof it->insert);
            yc_snprintf(it->detail, sizeof it->detail, "#%s", it->insert);
            break;
        default:
            yc_snprintf(it->label, sizeof it->label, "%s", c->s);
            yc_snprintf(it->insert, sizeof it->insert, "%s", c->s);
            break;
        }
        if (!it->insert[0]) continue;
        if (c->kind == SK_KEYWORD) yc_snprintf(it->detail, sizeof it->detail, "%s", TR(editor_suggest_keyword));
        else if (c->kind == SK_BUILTIN) yc_snprintf(it->detail, sizeof it->detail, "%s", TR(editor_suggest_builtin));
        else if (c->kind == SK_SYMBOL) yc_snprintf(it->detail, sizeof it->detail, "%s",
                                                 c->sym == YC_SYM_FUNCTION ? TR(editor_suggest_function) : c->sym == YC_SYM_METHOD ? TR(editor_suggest_method)
                                                 : c->sym == YC_SYM_TYPE ? TR(editor_suggest_type) : c->sym == YC_SYM_MODULE ? TR(editor_suggest_module)
                                                 : TR(editor_suggest_variable));
        else if (c->kind == SK_WORD) yc_snprintf(it->detail, sizeof it->detail, "%s", TR(editor_suggest_word));
        mark(it);
        S.n++;
    }
    if (S.hl >= S.n) S.hl = S.n ? S.n - 1 : 0;
}

/* the list for the context: ranked again when what it is of changed; the index scored on meanwhile */
static void build(cui_ctx *ui, const yc_suggest_ctx *x, size_t start) {
    char sig[sizeof S.sig];
    uint64_t dver = 0, iver = 0;
    const ui_dir *d = NULL;
    const ui_paths *ix = NULL;
    S.ctx = *x;
    S.start = start;
    if (x->kind == YC_SUG_PATH) {
        char fdir[YC_SUG_PATH_MAX], from[YC_SUG_PATH_MAX];
        file_dir(fdir, sizeof fdir);
        bool use_index = x->bare && !x->dir[0] && strlen(x->prefix) >= SUG_INDEX_MIN && (x->style == YC_PATH_INCLUDE || x->style == YC_PATH_LINK);
        bool need_root = x->bare && x->style == YC_PATH_INCLUDE;
        if (use_index || need_root) ix = model_file_index(D.root, YC_PRIO_VISIBLE, &iver);
        if (need_root && ix) include_root(ix, iver);
        if (x->rooted) yc_snprintf(from, sizeof from, "%s", "");
        else if (need_root && S.inc_root[0]) yc_snprintf(from, sizeof from, "%.*s", (int)strlen(S.inc_root) - 1, S.inc_root);
        else yc_snprintf(from, sizeof from, "%s", fdir);
        if (!join(S.base, sizeof S.base, from, x->rooted ? x->dir + 1 : x->dir)) { S.nc = S.n = 0; return; }
        const ui_res *r = ui_res_use((yc_rkey){ RK_DIR, D.root, 0, S.base }, YC_PRIO_VISIBLE);
        d = r ? r->data : NULL;
        dver = r ? r->ver : 0;
        if (!use_index) ix = NULL;
    }
    int ns = 0;
    const yc_symbol *sy = x->kind == YC_SUG_ANCHOR || x->kind == YC_SUG_WORD ? ui_editor_symbols(&ns) : NULL;
    /* addresses alone may be freed ones given again (the rows point into the folder's listing: kept while the index is
     * scored over frames): with the document's id, the words' version (set with the blocks) and the core's epoch (a new
     * core's versions start again) */
    yc_snprintf(sig, sizeof sig, "%p|%p|%llu|%d|%d|%zu|%s|%s|%d|%d|%p|%lu|%lu|%p|%llu|%llu|%p|%llu", (void *)ed, (const void *)D.text,
             (unsigned long long)ed_doc_uid(), x->kind, x->style, start, x->dir, x->prefix, x->in_string, x->in_comment,
             (const void *)D.words.blob, D.blk_version, D.syms_ver, (const void *)sy, (unsigned long long)dver,
             (unsigned long long)iver, (const void *)ix, (unsigned long long)ui_res_epoch());
    if (strcmp(sig, S.sig)) {
        yc_snprintf(S.sig, sizeof S.sig, "%s", sig);
        S.nc = S.more = 0;
        S.hl = 0;
        S.nq = yc_fuzzy_normalize(x->prefix, S.needle, sizeof S.needle);
        if (x->kind == YC_SUG_WORD) words_list();
        else if (x->kind == YC_SUG_PATH && d) dir_list(d);
        else if (x->kind == YC_SUG_ANCHOR && !x->dir[0])
            for (int i = 0; i < ns; i++) {
                if (sy[i].kind != YC_SYM_HEADING || !sy[i].name) continue;
                long r = S.nq ? rate(sy[i].name) : -i;
                char slug[160];
                yc_md_slug(sy[i].name, slug, sizeof slug);
                if (S.nq && r < 0 && (r = rate(slug)) < 0) continue;   /* (by its text, or its anchor as typed) */
                add(sy[i].name, r, SK_ANCHOR, 0);
            }
        S.ix = ix;
        S.scan_at = ix ? 0 : -1;
        index_scan();
        materialize();
    } else if (S.scan_at >= 0) {
        S.ix = ix;
        index_scan();
        materialize();
    }
    if (S.scan_at >= 0) cui_request_wakeup(ui, 0);   /* the index's next slice */
}

/* ---- the list ---- */
typedef struct {
    sug_item it;
    bool selected, hovered, dark;
} sug_paint;

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    const sug_paint *w = user;
    const sug_item *it = &w->it;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, w->selected, true, w->hovered);
    float cy = r.y + r.h / 2, x = r.x + 8;
    if (it->kind == SK_DIR) ui_icon_folder(ui, x, roundf(cy - 6), false, kit_c(p->folder));
    else if (it->kind == SK_FILE || it->kind == SK_INDEX) ui_icon_file(ui, x, cy, it->label, w->dark);
    else {
        int sym = it->kind == SK_SYMBOL ? it->sym : it->kind == SK_KEYWORD ? YC_SYM_MODULE : it->kind == SK_BUILTIN ? YC_SYM_TYPE
                : it->kind == SK_ANCHOR ? YC_SYM_HEADING : YC_SYM_VARIABLE;
        kit_color c = it->kind == SK_KEYWORD ? p->syntax[KIT_SC_KEYWORD] : it->kind == SK_BUILTIN ? p->syntax[KIT_SC_BUILTIN]
                   : sym == YC_SYM_FUNCTION || sym == YC_SYM_METHOD ? p->syntax[KIT_SC_FUNCTION] : sym == YC_SYM_TYPE ? p->syntax[KIT_SC_BUILTIN]
                   : it->kind == SK_SYMBOL ? p->syntax[KIT_SC_PROPERTY] : p->text_dim;
        ui_icon_symbol(ui, x, cy - 7.5f, sym, kit_c(c));
    }
    x = r.x + 8 + 16 + 8;
    float right = r.x + r.w - 8, dw = 0;
    if (it->detail[0]) {
        dw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, it->detail, -1).width;
        float room = (right - x) * 0.45f;
        if (dw > room) dw = room;
        cui_push_clip(ui, (cui_rect){ right - dw, r.y, dw, r.h });
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - dw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), it->detail, -1);
        cui_pop_clip(ui);
    }
    cui_push_clip(ui, (cui_rect){ x, r.y, right - dw - 8 - x, r.h });
    float ty = kit_text_top(ui, CUI_FONT_MONO, UI_CODE_FONT, r.y, r.h);
    for (int i = 0; it->label[i];) {   /* the label in runs: the letters typed in the accent */
        int n = 0;
        bool m = it->marked[i];
        while (it->label[i + n] && (bool)it->marked[i + n] == m) n++;
        float at = cui_measure_text(ui, CUI_FONT_MONO, UI_CODE_FONT, it->label, i).width;
        cui_draw_text(ui, CUI_FONT_MONO, UI_CODE_FONT, (cui_vec2){ x + at, ty }, kit_c(m ? p->accent : p->text), it->label + i, n);
        i += n;
    }
    cui_pop_clip(ui);
}

static void take(cui_ctx *ui, int k) {
    if (k < 0 || k >= S.n) return;
    const sug_item *it = &S.it[k];
    bool on = it->kind == SK_DIR && S.ctx.style != YC_PATH_PYMOD;   /* a folder: its entries next */
    size_t from = S.start <= D.caret ? S.start : D.caret;
    replace(from, D.caret - from, it->insert, strlen(it->insert), YC_EDIT_OTHER);
    hide(ui);
    S.armed = on;
    S.manual = false;
    S.sig[0] = 0;
    S.last_caret = D.caret;
    S.last_ver = D.hist ? yc_history_version(D.hist) : 0;
}

bool ed_suggest_key(cui_ctx *ui, int key, int mods) {   /* while the list shows: ↑ ↓ Page Up/Down, Tab and Return take, Esc puts away */
    if (!ed_suggest_shown() || !S.n || (mods & (CUI_MOD_SUPER | CUI_MOD_CTRL | CUI_MOD_ALT))) return false;
    switch (key) {
    case CUI_KEY_DOWN: S.hl = (S.hl + 1) % S.n; S.moved = true; return true;
    case CUI_KEY_UP: S.hl = (S.hl + S.n - 1) % S.n; S.moved = true; return true;
    case CUI_KEY_PAGE_DOWN: S.hl = S.hl + SUG_ROWS - 1 < S.n ? S.hl + SUG_ROWS - 1 : S.n - 1; S.moved = true; return true;
    case CUI_KEY_PAGE_UP: S.hl = S.hl > SUG_ROWS - 1 ? S.hl - (SUG_ROWS - 1) : 0; S.moved = true; return true;
    case CUI_KEY_TAB: case CUI_KEY_ENTER:
        if (mods & CUI_MOD_SHIFT) return false;
        take(ui, S.hl);
        return true;
    case CUI_KEY_ESCAPE: S.dismissed = S.start + 1; hide(ui); return true;
    default: return false;
    }
}

/* each frame of the editor that has the keyboard, after its canvas (D.area is this frame's) */
void ed_suggest_frame(cui_ctx *ui) {
    if (!same_doc()) { bool was = S.shown; reset(); if (was) hide(ui); }
    static int test_focus = -1;
    if (test_focus < 0) test_focus = getenv("YCODE_SELFTEST_FOCUS") != NULL;
    cui_vec2 m = cui_mouse_pos(ui);
    bool on_panel = S.shown && m.x >= S.panel.x && m.x < S.panel.x + S.panel.w && m.y >= S.panel.y && m.y < S.panel.y + S.panel.h;
    bool focused = D.focused || test_focus || on_panel;
    unsigned long hv = D.hist ? yc_history_version(D.hist) : 0;
    if (D.caret != S.last_caret && hv == S.last_ver) S.armed = S.manual = false;   /* moved without an edit: a click, an arrow */
    S.last_caret = D.caret;
    S.last_ver = hv;
    int pc = 0;
    const char *pre = cui_preedit_text(ui, &pc);
    if (!S.armed || !ui_pref(PREF_SUGGEST) || !focused || D.read_only || D.locked || D.nex || D.caret != D.anchor || (pre && pre[0]) || !D.text) {
        if (S.shown) hide(ui);
        return;
    }
    size_t line = yc_text_line_of(D.text, D.caret), ls = yc_text_line_start(D.text, line), le = yc_text_line_end(D.text, line);
    if (D.caret - ls > SUG_LINE_MAX) { hide(ui); return; }
    size_t end = le - ls > SUG_LINE_MAX ? ls + SUG_LINE_MAX : le;
    char buf[SUG_LINE_MAX + 1];
    for (size_t i = ls; i < end; i++) buf[i - ls] = (char)yc_text_byte(D.text, i);
    buf[end - ls] = 0;
    yc_suggest_ctx x;
    if (!yc_suggest_context(buf, end - ls, D.caret - ls, D.lang, &x)) { S.armed = S.manual = false; hide(ui); return; }
    size_t start = ls + x.start;
    if ((x.kind == YC_SUG_WORD && !S.manual && strlen(x.prefix) < SUG_WORD_MIN) || S.dismissed == start + 1) { if (S.shown) hide(ui); return; }
    build(ui, &x, start);
    if (!S.n) { if (S.shown) hide(ui); return; }
    cui_rect at = ed_text_rect(ui, start);
    if (at.y < D.area.y || at.y + at.h > D.area.y + D.area.h || at.x < D.area.x + D.gutter - 1 || at.x > D.area.x + D.area.w) { if (S.shown) hide(ui); return; }
    at.x -= 8 + 16 + 8;   /* the labels under the word, their icons left of it */
    S.shown = true;
    int rows = S.n < SUG_ROWS ? S.n : SUG_ROWS;
    if (S.moved) {   /* the picked one in view */
        cui_scroll_info si = cui_scroll_get(ui, "ed-suggest-list");
        float y = (float)S.hl * SUG_ROW;
        if (y < si.y) cui_scroll_jump(ui, "ed-suggest-list", y);
        else if (y + SUG_ROW > si.y + (float)rows * SUG_ROW) cui_scroll_jump(ui, "ed-suggest-list", y + SUG_ROW - (float)rows * SUG_ROW);
        S.moved = false;
    }
    if (!cui_popover_is_open(ui, "ed-suggest")) { cui_popover_open(ui, "ed-suggest"); cui_scroll_jump(ui, "ed-suggest-list", 0); }
    cui_rect panel = { 0, 0, 0, 0 };
    int took = -1;
    kit_popover(ui, "ed-suggest", .placement = CUI_PLACE_BOTTOM_START, .width = SUG_W, .pad = 4, .anchor = at, .keep_open = true,
                .max_height = (float)SUG_ROWS * SUG_ROW + 40) {
        cui_scroll(ui, .id = "ed-suggest-list", .width = CUI_FILL, .height = CUI_PX((float)rows * SUG_ROW)) {
            for (int k = 0; k < S.n; k++) {
                sug_paint w;
                memset(&w, 0, sizeof w);
                w.it = S.it[k];
                w.selected = k == S.hl;
                w.dark = kit_pal()->dark;
                cui_push_id_int(ui, k);
                w.hovered = kit_hovering(ui, "sug");
                cui_canvas_result r = kit_painted(ui, "sug", CUI_FILL, CUI_PX(SUG_ROW), paint_row, &w, sizeof w);
                if (r.clicked) took = k;
                if (r.rect.w > 0) {
                    if (!panel.w) panel = r.rect;
                    else { float b = fmaxf(panel.y + panel.h, r.rect.y + r.rect.h); panel.y = fminf(panel.y, r.rect.y); panel.h = b - panel.y; }
                }
                cui_pop_id(ui);
            }
        }
        if (S.more || S.scan_at >= 0) {
            char num[24];
            yc_snprintf(num, sizeof num, "%d", S.more);
            cui_row(ui, .width = CUI_FILL, .pad_x = 8, .pad_y = 2) {   /* (in from the edge as the rows' labels) */
                kit_text(ui, S.scan_at >= 0 ? TR(editor_suggest_looking) : TRS(editor_suggest_more, TS("n", num)), .small = true, .tone = KIT_TONE_DIM,
                         .nowrap = true);
            }
        }
    }
    S.panel = panel;
    if (took >= 0) { S.hl = took; take(ui, took); ui_editor_focus_next(); }
}

/* self test: the rows shown (0 none) and the first's label */
int ui_editor_test_suggest(char *first, size_t cap) {
    if (first && cap) first[0] = 0;
    if (!ed_suggest_shown()) return 0;
    if (first && S.n) yc_snprintf(first, cap, "%s", S.it[0].label);
    return S.n;
}
bool ui_editor_test_suggest_has(const char *label, const char *insert) {
    for (int i = 0; ed_suggest_shown() && i < S.n; i++)
        if (!strcmp(S.it[i].label, label) && (!insert || !strcmp(S.it[i].insert, insert))) return true;
    return false;
}
bool ui_editor_test_suggest_key(cui_ctx *ui, int key) { return ed_suggest_key(ui, key, 0); }
bool ui_editor_test_suggest_picked(char *label, size_t cap) {   /* the row ↑ ↓ are on */
    if (!ed_suggest_shown() || S.hl < 0 || S.hl >= S.n) return false;
    yc_snprintf(label, cap, "%s", S.it[S.hl].label);
    return true;
}
