/* Choosing a file or a folder (ui_pick): the system's dialog, or YCode's own, a window over the window as the settings
 * window (kit_modal): CUI's file browser over RK_BROWSE, so it shows the machine the core is on. A remote environment
 * always has YCode's (that machine has no dialog here); this computer's has it when the setting asks for it
 * (PREF_FILE_PICKER), else the system's. A file that is this computer's (an attachment, `here`) on a remote environment
 * takes the system's: the remote core cannot list this computer's disk. docs/ui.md "文件选择器". */
#include "base/util.h"
#include "proto/browse.h"
#include "ui/env.h"
#include <ykit/kit.h>
#include "ui/lang/tr.h"
#include "ui/model.h"
#include "ui/settings.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICK_ROW 30.0f   /* (CUI's file browser's rows) */
#define PICK_KEY(p) ((yc_rkey){ RK_BROWSE, 0, P.kind == UI_PICK_FOLDER ? 1 : 2, (p) })   /* 1: folders, 2: files too; both
                                                                                          * with their times, the home's
                                                                                          * with the places */
typedef struct { int kind; char path[1024], name[256]; } pick_place;
static struct {
    bool open, hidden;
    int kind;              /* UI_PICK_* */
    char title[256], action[64], filter[256], filter_name[128];   /* filter: CUI's "*.png;*.jpg" */
    char name[256];        /* SAVE: the file's name */
    ui_pick_fn done;
    int64_t a, b;
    char env[24];          /* the environment it was opened in (closed when that changes) */
    char path[4096];       /* the folder shown ("" until its home is known) */
    char home[4096];       /* that machine's home, as RK_BROWSE "" resolved it (listed under that key) */
    pick_place places[YC_BROWSE_PLACES];   /* that machine's, from the home's answer (copies: the answer may go) */
    int nplaces;
    /* the lister's: what it answered last, to tell a reload (F5) from a new folder or the hidden ones shown */
    char listed[4096];
    bool listed_hidden, reloading;
    int count, files, more;   /* entries it gave (files of them); past YC_BROWSE_MAX, how many more */
    char replace[4096];    /* SAVE onto a file there: the path, asked first ("" none) */
    bool replace_open;
    bool focus_name;
} P;

/* a "png;jpg" list (the system dialog's) as CUI's patterns "*.png;*.jpg" */
static void glob_of(char *out, size_t cap, const char *exts) {
    out[0] = 0;
    if (!exts || !*exts) return;
    size_t n = 0;
    for (const char *p = exts; *p;) {
        while (*p == ';' || *p == ' ') p++;
        const char *e = p;
        while (*e && *e != ';') e++;
        if (e > p && n + (size_t)(e - p) + 4 < cap) n += (size_t)yb_snprintf(out + n, cap - n, "%s*.%.*s", n ? ";" : "", (int)(e - p), p);
        p = e;
    }
}

static bool builtin(const ui_pick_opts *o) {
    if (M.core.remote) return !o->here;   /* that machine's: YCode's; this computer's: the system's */
    return ui_pref(PREF_FILE_PICKER) == 1;
}

void ui_pick(const ui_pick_opts *o, ui_pick_fn done) {
    if (!o || !done) return;
    if (!builtin(o)) {   /* the system's dialog: it answers at once */
        char path[4096];
        if (ui_kept_back("the system's file dialog")) return;
        cui_file_dialog_kind k = o->kind == UI_PICK_SAVE ? CUI_FILE_SAVE : o->kind == UI_PICK_FOLDER ? CUI_FILE_FOLDER : CUI_FILE_OPEN;
        if (cui_app_file_dialog(NULL, &(cui_file_dialog_opts){ .kind = k, .title = o->title, .filter_name = o->filter_name, .filter = o->filter,
                                                               .default_name = o->name }, path, sizeof path))
            done(path, o->a, o->b);
        return;
    }
    memset(&P, 0, sizeof P);
    P.open = P.focus_name = true;
    P.kind = o->kind;
    P.done = done;
    P.a = o->a;
    P.b = o->b;
    yb_snprintf(P.title, sizeof P.title, "%s", o->title ? o->title : "");
    yb_snprintf(P.action, sizeof P.action, "%s", o->action ? o->action : "");
    yb_snprintf(P.filter_name, sizeof P.filter_name, "%s", o->filter_name ? o->filter_name : "");
    glob_of(P.filter, sizeof P.filter, o->kind == UI_PICK_FOLDER ? NULL : o->filter);
    yb_snprintf(P.name, sizeof P.name, "%s", o->name ? o->name : "");
    yb_snprintf(P.path, sizeof P.path, "%s", o->start ? o->start : "");   /* ("": its home) */
    yb_snprintf(P.env, sizeof P.env, "%s", M.env);
}

bool ui_pick_open(void) { return P.open; }
void ui_pick_close(void) { P.open = false; }
/* self tests: the folder shown; what it lists; that machine's places; picking an entry by name as a double click would
 * (OPEN: done; SAVE: the name taken; FOLDER: went into) or confirming (the button) */
void ui_pick_test_path(const char *path) { if (P.open) yb_snprintf(P.path, sizeof P.path, "%s", path ? path : ""); }
int ui_pick_test_listed(void) { return P.open ? P.count : -1; }
int ui_pick_test_files(void) { return P.open ? P.files : -1; }
int ui_pick_test_places(void) { return P.open ? P.nplaces : -1; }
bool ui_pick_test_replacing(void) { return P.open && P.replace_open; }
static bool test_confirm, test_replace;
static char test_entry[256];
void ui_pick_test_entry(const char *name) { yb_snprintf(test_entry, sizeof test_entry, "%s", name ? name : ""); }
void ui_pick_test_confirm(void) { test_confirm = true; }
void ui_pick_test_replace(void) { test_replace = true; }

/* the key a folder is listed under: its home's is "" (the first answer, the one that told the home) */
static const char *pick_key(const char *path) { return P.home[0] && !strcmp(path, P.home) ? "" : path; }

/* the answer's lines (proto/browse.h) into CUI's entries */
typedef struct { cui_file_entry *out; int cap, n, files, more; char *names; size_t names_cap, used; bool hidden; } pick_fill;
static void put_entry(pick_fill *f, const char *name, size_t len, bool dir, uint64_t bytes, int64_t modified, bool hidden) {
    if (hidden && !f->hidden) return;
    if (f->n >= f->cap || f->used + len + 1 > f->names_cap) { f->more++; return; }   /* (counted, not shown) */
    memcpy(f->names + f->used, name, len);
    f->names[f->used + len] = 0;
    f->out[f->n++] = (cui_file_entry){ f->names + f->used, dir, bytes, modified };
    f->used += len + 1;
    if (!dir) f->files++;
}
static void fill_folder(void *u, const char *name, size_t len, int64_t modified, bool hidden) { put_entry(u, name, len, true, 0, modified, hidden); }
static void fill_file(void *u, const char *name, size_t len, int64_t modified, uint64_t bytes, bool hidden) { put_entry(u, name, len, false, bytes, modified, hidden); }
static void fill_more(void *u, int n) { ((pick_fill *)u)->more += n > 0 ? n : 0; }

static void home_dir(void *u, const char *path, size_t n) { (void)u; yb_snprintf(P.home, sizeof P.home, "%.*s", (int)yb_utf8_cut(path, n, sizeof P.home - 1), path); }
static void home_place(void *u, int kind, const char *path, size_t pn, const char *name, size_t nn) {
    (void)u;
    if (P.nplaces >= YC_BROWSE_PLACES || pn >= sizeof P.places[0].path) return;   /* (a path too long to go to: left out) */
    pick_place *p = &P.places[P.nplaces++];
    p->kind = kind;
    yb_snprintf(p->path, sizeof p->path, "%.*s", (int)pn, path);
    yb_snprintf(p->name, sizeof p->name, "%.*s", (int)yb_utf8_cut(name, nn, sizeof p->name - 1), name);
}

/* cui_file_list_fn over RK_BROWSE. Not here yet: CUI_FILE_LIST_PENDING (asked again next frame) */
static int pick_list(void *user, const char *path, cui_file_entry *out, int cap, char *names, size_t names_cap, bool hidden) {
    (void)user;
    yc_rkey key = PICK_KEY(pick_key(path));
    bool again = !P.reloading && !strcmp(P.listed, path) && P.listed_hidden == hidden;   /* asked for what it has: F5 */
    if (again) { ui_res_refresh(key); P.reloading = true; }
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    if (r->state == RS_ERROR && !r->retrying) { P.reloading = false; return -1; }
    if (!r->blob || r->refreshing || r->state == RS_ERROR) return CUI_FILE_LIST_PENDING;   /* (a passing error: tried again) */
    P.reloading = false;
    pick_fill f = { out, cap, 0, 0, 0, names, names_cap, 0, hidden };
    yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .folder = fill_folder, .file = fill_file, .more = fill_more }, &f);
    yb_snprintf(P.listed, sizeof P.listed, "%s", path);
    P.listed_hidden = hidden;
    P.count = f.n;
    P.files = f.files;
    P.more = f.more;
    return f.n;
}

/* the sidebar: that machine's places, named in the interface language ("C:\\" as "Local disk (C:)"), this frame */
static int pick_sidebar(cui_file_place *out, char (*labels)[300]) {
    bool volumes = false;
    for (int i = 0; i < P.nplaces; i++) {
        const pick_place *p = &P.places[i];
        const char *icon = CUI_ICON_FOLDER, *label = NULL;
        bool vol = false;
        switch (p->kind) {
        case YC_PLACE_HOME: icon = CUI_ICON_HOUSE; label = TR(files_place_home); break;
        case YC_PLACE_DESKTOP: label = TR(files_place_desktop); break;
        case YC_PLACE_DOCUMENTS: label = TR(files_place_documents); break;
        case YC_PLACE_DOWNLOADS: icon = CUI_ICON_DOWNLOAD; label = TR(files_place_downloads); break;
        case YC_PLACE_ROOT: icon = CUI_ICON_MONITOR; label = TR(files_place_root); vol = true; break;
        default: icon = p->kind == YC_PLACE_NETWORK ? CUI_ICON_LINK : CUI_ICON_MONITOR; vol = true; break;
        }
        bool drive = vol && p->path[0] && p->path[1] == ':';   /* a drive letter: its name and the letter, "Data (D:)" */
        if (drive) {
            const char *what = p->name[0] ? p->name : p->kind == YC_PLACE_NETWORK ? TR(files_place_network)
                              : p->kind == YC_PLACE_REMOVABLE ? TR(files_place_removable) : TR(files_place_disk);
            yb_snprintf(labels[i], sizeof labels[i], "%s (%c:)", what, p->path[0]);
            label = labels[i];
        } else if (vol && p->kind != YC_PLACE_ROOT) label = p->name[0] ? p->name : NULL;   /* (NULL: the path's last part) */
        out[i] = (cui_file_place){ p->path, label, icon, i == 0 ? TR(files_places) : vol && !volumes ? TR(files_volumes) : NULL };
        if (vol) volumes = true;
    }
    return P.nplaces;
}

/* the folder shown and a name in it, with that machine's separator */
static void join(char *out, size_t cap, const char *dir, const char *name) {
    const char *sep = M.core.sep[0] ? M.core.sep : "/";
    size_t dl = strlen(dir);
    bool has = dl && (dir[dl - 1] == '/' || dir[dl - 1] == '\\');
    yb_snprintf(out, cap, "%s%s%s", dir, has ? "" : sep, name);
}

/* SAVE: a file of that name in the folder shown (as last listed) */
typedef struct { const char *name; size_t n; bool found; } find_ctx;
static void find_file(void *u, const char *name, size_t len, int64_t m, uint64_t b, bool h) {
    (void)m; (void)b; (void)h;
    find_ctx *c = u;
    if (len == c->n && !memcmp(name, c->name, len)) c->found = true;
}
static bool exists_here(const char *name) {
    const ui_res *r = ui_res_peek(PICK_KEY(pick_key(P.path)));
    if (!r || !r->blob) return false;
    find_ctx c = { name, strlen(name), false };
    yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .file = find_file }, &c);
    return c.found;
}

static void finish(const char *path) {
    char copy[4096];   /* (the caller's done may open another picker) */
    yb_snprintf(copy, sizeof copy, "%s", path);
    ui_pick_fn done = P.done;
    int64_t a = P.a, b = P.b;
    P.open = false;
    done(copy, a, b);
}

/* SAVE: the name taken, the folder's file of that name asked about first */
static void save(void) {
    if (!P.name[0] || strpbrk(P.name, "/\\")) return;
    char path[4096];
    join(path, sizeof path, P.path, P.name);
    if (exists_here(P.name)) { yb_snprintf(P.replace, sizeof P.replace, "%s", path); P.replace_open = true; return; }
    finish(path);
}

static void replace_dialog(cui_ctx *ui) {
    const char *base = strrchr(P.replace, '/');
    const char *b2 = strrchr(P.replace, '\\');
    if (b2 > base) base = b2;
    char title[400];
    TRF(title, sizeof title, pick_replace_title, TS("name", base ? base + 1 : P.replace));
    bool go = test_replace;
    test_replace = false;
    kit_dialog(ui, title, &P.replace_open, .width = 420, .description = TR(pick_replace_desc)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "keep", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) P.replace_open = false;
            if (kit_button(ui, "replace", TR(pick_replace), KIT_BUTTON_DANGER, true)) go = true;
        }
    }
    if (go) { P.replace_open = false; finish(P.replace); }
}

void ui_pick_frame(cui_ctx *ui) {
    if (!P.open) return;
    if (strcmp(P.env, M.env)) { P.open = false; return; }   /* (the environment changed meanwhile: its folders went) */
    if (!P.home[0]) {   /* its home first: RK_BROWSE "" tells it, and that machine's places */
        const ui_res *r = ui_res_use(PICK_KEY(""), YC_PRIO_VISIBLE);
        if (r->blob && r->state != RS_ERROR) {
            P.nplaces = 0;
            yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .dir = home_dir, .place = home_place }, NULL);
            if (P.home[0] && !P.path[0]) yb_snprintf(P.path, sizeof P.path, "%s", P.home);
        }
    }
    const char *action = P.action[0] ? P.action : P.kind == UI_PICK_SAVE ? TR(pick_save) : P.kind == UI_PICK_FOLDER ? TR(pick_choose) : TR(pick_open);
    bool was_open = P.open;
    kit_modal(ui, "file-pick", &P.open, .width = 760, .height = 560) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 16, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, P.title, .medium = true, .nowrap = true, .fill = true);
                kit_text(ui, TR(pick_hidden), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                if (kit_switch(ui, "hidden", P.hidden)) P.hidden = !P.hidden;
            }
            const char *chosen = NULL;   /* what the button takes: a file selected (OPEN), a folder (FOLDER) */
            bool sel_dir = false;
            if (!P.path[0]) {   /* (no browser before a folder to show) */
                const ui_res *r = ui_res_use(PICK_KEY(""), YC_PRIO_VISIBLE);
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                    if (r->state == RS_ERROR && !r->retrying) kit_alert(ui, TR(pick_failed), r->error ? yc_tr_core_rot(r->error) : NULL, KIT_TONE_ERROR);
                    else kit_skeleton(ui, "pick-wait", 6, PICK_ROW, 12, KIT_AT_ONCE(r->loading_since));
                }
            } else {
                (void)ui_res_use(PICK_KEY(pick_key(P.path)), YC_PRIO_VISIBLE);   /* (kept subscribed: F5 asks again) */
                cui_file_place places[YC_BROWSE_PLACES];
                static char labels[YC_BROWSE_PLACES][300];   /* (this frame's: a drive's name and letter) */
                int np = pick_sidebar(places, labels);
                cui_file_browser_result fr = kit_file_browser(ui, "browse", P.path, sizeof P.path, .fill = true, .list = pick_list,
                                                              .hidden = P.hidden, .max_entries = YC_BROWSE_MAX * 2, .dates = true,
                                                              .folders_only = P.kind == UI_PICK_FOLDER, .filter = P.filter[0] ? P.filter : NULL,
                                                              .places = places, .place_count = np);
                const char *picked = fr.picked;   /* a file double-clicked or Entered */
                char tp[4096];
                if (test_entry[0] && !fr.pending) {   /* (self test: as that entry double-clicked) */
                    join(tp, sizeof tp, P.path, test_entry);
                    test_entry[0] = 0;
                    if (P.kind == UI_PICK_FOLDER) yb_snprintf(P.path, sizeof P.path, "%s", tp);
                    else picked = tp;
                }
                if (fr.selected && !fr.pending) {   /* is the selection a folder: its name not among the files listed */
                    const char *nm = fr.selected + strlen(fr.selected);
                    while (nm > fr.selected && nm[-1] != '/' && nm[-1] != '\\') nm--;
                    bool file = exists_here(nm);
                    sel_dir = !file;
                    if (P.kind == UI_PICK_SAVE && file && strcmp(P.name, nm)) yb_snprintf(P.name, sizeof P.name, "%s", nm);   /* a file selected: its name */
                }
                if (picked && P.kind == UI_PICK_OPEN) finish(picked);
                else if (picked && P.kind == UI_PICK_SAVE) {
                    const char *nm = picked + strlen(picked);
                    while (nm > picked && nm[-1] != '/' && nm[-1] != '\\') nm--;
                    yb_snprintf(P.name, sizeof P.name, "%s", nm);
                    save();
                }
                if (!fr.pending && !fr.error) {
                    if (P.kind == UI_PICK_FOLDER) chosen = fr.selected ? fr.selected : P.path;   /* a folder selected in it, else the one shown */
                    else if (P.kind == UI_PICK_OPEN && fr.selected) chosen = fr.selected;
                }
            }
            if (!P.open) continue;   /* (finished above) */
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                bool go = test_confirm;
                test_confirm = false;
                if (P.kind == UI_PICK_SAVE) {
                    kit_text(ui, TR(pick_name), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                    cui_box(ui, .width = CUI_FILL) {
                        if (kit_input(ui, "name", P.name, sizeof P.name, .framed = true, .autofocus = P.focus_name) & CUI_SUBMITTED) go = true;
                    }
                    P.focus_name = false;
                } else {
                    char m[160] = "";
                    if (P.more) TRF(m, sizeof m, pick_more, TN("n", P.more));
                    else if (P.filter_name[0]) yb_snprintf(m, sizeof m, "%s", P.filter_name);
                    kit_text(ui, m, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
                }
                if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) P.open = false;
                bool can = P.kind == UI_PICK_SAVE ? P.name[0] && !strpbrk(P.name, "/\\") && P.path[0] : chosen != NULL;
                if (kit_button(ui, "ok", action, KIT_BUTTON_PRIMARY, can)) go = true;
                if (go && can) {
                    if (P.kind == UI_PICK_SAVE) save();
                    else if (P.kind == UI_PICK_OPEN && sel_dir) yb_snprintf(P.path, sizeof P.path, "%s", chosen);   /* Open on a folder goes into it */
                    else finish(chosen);
                }
            }
        }
    }
    if (was_open && P.open && P.replace_open) replace_dialog(ui);
}
