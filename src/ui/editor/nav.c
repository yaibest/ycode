/* Go to definition (F12) and find usages (shift F12) for the name under the
 * caret, with Winc's rules (syntax/definition.c): first in the open file,
 * where local variables count too, then in the project through a search on
 * the navigation channel. The results are listed in the quick open card;
 * a definition found once, and nowhere else, is gone to at once.
 *
 * Winc ranks the project's hits by language and folder (definition.rs, rank):
 * related languages first, the open file's folder first among them. The core
 * checks each file's hits against its tokens and the rules (search.c). */
#include "ui/ui_internal.h"
#include "text/searchmatch.h"
#include "syntax/definition.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    bool open, usages;
    char name[128], title[200];
    char *path;                    /* the open file's, relative */
    const yb_language *lang;
    ui_nav_hit *here;              /* the open file's results */
    char **texts;
    int nhere;
    int64_t root;                 /* the folder searched: the file's */
    bool jumped;
    ui_search_key key;             /* the project's search (RK_SEARCH) */
} N;

/* Y5: a new language set: the card's language found again in it (the old one is still there while this runs) */
void ui_nav_syntax_changed(void) {
    if (N.lang) N.lang = yb_syn_set_find(ui_syn_set(), N.lang->id);
}

/* the project's hits so far, used this frame while the card is open */
static const ui_search *project_hits(bool *running) {
    static const ui_search none = { 0 };
    if (!N.open) { if (running) *running = false; return &none; }
    return model_search(&N.key, YC_PRIO_VISIBLE, running, NULL);
}

static void clear_here(void) {
    for (int i = 0; i < N.nhere; i++) free(N.texts[i]);
    free(N.texts);
    free(N.here);
    N.texts = NULL;
    N.here = NULL;
    N.nhere = 0;
}

static void add_here(const char *text, size_t n, int line, int col, int len) {
    /* the line's text, without its leading blanks, as the search sends */
    const char *s = text;
    for (int l = 0; l < line && s; l++) { s = memchr(s, '\n', (size_t)(text + n - s)); if (s) s++; }
    if (!s) return;
    const char *e = memchr(s, '\n', (size_t)(text + n - s));
    size_t ln = e ? (size_t)(e - s) : (size_t)(text + n - s), lead = 0;
    while (lead < ln && (s[lead] == ' ' || s[lead] == '\t')) lead++;
    N.here = realloc(N.here, sizeof *N.here * (size_t)(N.nhere + 1));
    N.texts = realloc(N.texts, sizeof *N.texts * (size_t)(N.nhere + 1));
    size_t keep = yb_utf8_cut(s + lead, ln - lead, 200);
    char *t = malloc(keep + 1);
    memcpy(t, s + lead, keep);
    t[keep] = 0;
    N.texts[N.nhere] = t;
    N.here[N.nhere++] = (ui_nav_hit){ N.path, line + 1, col, len, t, true };
}

void ui_nav_close(void) { N.open = false; }
bool ui_nav_shown(void) { return N.open; }
const char *ui_nav_title(void) { return N.title; }

void ui_nav_find(cui_ctx *ui, bool usages) {
    (void)ui;
    ui_tab *tab = ui_tab_active();
    int64_t root = tab && tab->kind == TAB_FILE ? tab->root : 0;
    const yb_language *lang;
    const char *path;
    char name[128];
    if (!root || !kit_editor_name_at_caret(name, sizeof name, &lang, &path)) {
        yb_replace(&M.toast_text, TR(nav_no_name));
        M.toast_tone = 1;
        return;
    }
    clear_here();
    N.open = true;
    N.usages = usages;
    N.jumped = false;
    N.root = root;
    N.lang = lang;
    yb_snprintf(N.name, sizeof N.name, "%s", name);
    if (usages) TRF(N.title, sizeof N.title, nav_usages_of, TS("name", name));
    else TRF(N.title, sizeof N.title, nav_definitions_of, TS("name", name));

    yb_replace(&N.path, path);
    size_t n = 0;
    char *text = kit_editor_text(&n);
    bool ignore_case = yb_usage_ignores_case(name, lang);
    if (!usages) {
        yb_def_finder *f = yb_def_finder_new(name, true, ignore_case);   /* the open file: local ones too */
        yb_definition *d;
        int k = f ? yb_def_in_text(f, text, n, lang, &d) : 0;
        for (int i = 0; i < k; i++) add_here(text, n, d[i].line, d[i].col, (int)strlen(name));
        if (k) free(d);
        yb_def_finder_free(f);
    } else {
        yb_usage_filter *u = yb_usage_filter_new(name, lang);
        if (u) {
            int *ls, *cs, k = yb_usage_occurrences(u, text, n, &ls, &cs);
            bool *ok = malloc(sizeof(bool) * (size_t)(k ? k : 1));
            yb_usages(u, lang, text, n, ls, cs, k, ok);
            for (int i = 0; i < k; i++) if (ok[i]) add_here(text, n, ls[i], cs[i], (int)strlen(name));
            free(ok); free(ls); free(cs);
            yb_usage_filter_free(u);
        }
    }
    free(text);
    /* the project: the forms as one pattern, or the name as a whole word */
    int flags = YB_SEARCH_NAV | (ignore_case ? 0 : YB_SEARCH_CASE);
    char check[200];   /* the core checks each file's hits as Winc does: real definitions, real uses */
    yb_snprintf(check, sizeof check, "%s\t%s\t%s", usages ? "u" : "d", name, lang->id);
    if (!usages) {
        char *q = yb_def_query(name, ignore_case);
        model_search_set(&N.key, root, flags | YB_SEARCH_REGEX, NULL, NULL, check, q);
        free(q);
    } else model_search_set(&N.key, root, flags | YB_SEARCH_WORD, NULL, NULL, check, name);
    model_search_again(&N.key);   /* the same name again: over the files as they are now */
}

/* the project's hits worth listing: not in the open file (those are found above), of a related language */
static bool keep_hit(const ui_search_hit *h) {
    if (N.path && !strcmp(h->path, N.path)) return false;
    return !N.usages || yb_syn_is_related(N.lang, ui_syn_detect(h->path));
}

/* Winc's rank: a related language first, then the open file's folder */
static int rank_of(const ui_search_hit *h) {
    bool related = yb_syn_is_related(N.lang, ui_syn_detect(h->path));
    const char *a = strrchr(h->path, '/'), *b = N.path ? strrchr(N.path, '/') : NULL;
    size_t da = a ? (size_t)(a - h->path) : 0, db = b ? (size_t)(b - N.path) : 0;
    bool same_dir = da == db && (!da || !strncmp(h->path, N.path, da));
    return (related ? 0 : 2) + (same_dir ? 0 : 1);
}

int ui_nav_count(void) {
    int k = N.nhere;
    const ui_search *P = project_hits(NULL);
    for (int i = 0; i < P->nhits; i++) k += keep_hit(&P->hits[i]);
    return k;
}

bool ui_nav_hit_at(int i, ui_nav_hit *h) {
    if (i < N.nhere) { *h = N.here[i]; return true; }
    i -= N.nhere;
    const ui_search *P = project_hits(NULL);
    for (int r = 0; r < 4; r++)   /* the project's in rank order, each rank in the search's order */
        for (int k = 0; k < P->nhits; k++) {
            const ui_search_hit *s = &P->hits[k];
            if (!keep_hit(s) || rank_of(s) != r) continue;
            if (i-- == 0) { *h = (ui_nav_hit){ s->path, s->line, s->at, s->len ? s->len : (int)strlen(N.name), s->text, false }; return true; }
        }
    return false;
}

void ui_nav_choose(int i) {
    ui_nav_hit h;
    if (!ui_nav_hit_at(i, &h)) return;
    ui_files *F = &M.files;
    if (h.here) {
        F->goto_line = h.line;
        F->goto_at = h.col;
        F->goto_len = h.len;
        kit_editor_focus_next();
    } else {
        free(F->reveal_path);
        F->reveal_path = yb_strdup(h.path);
        F->reveal_line = h.line;
        F->reveal_at = h.col;
        F->reveal_len = h.len;
        ui_tab_open_file(N.root, h.path, true);
    }
    N.open = false;
}

bool ui_nav_running(void) { bool running; project_hits(&running); return running; }

/* each frame while open: one definition and the search done, nothing else: gone to at once */
void ui_nav_frame(void) {
    bool running;
    project_hits(&running);   /* used each frame while open: the subscription stays */
    if (!N.open || N.usages || N.jumped || running) return;
    N.jumped = true;
    if (ui_nav_count() == 1) ui_nav_choose(0);
}
