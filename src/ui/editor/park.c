/* The editor's documents (editor_internal.h): opened from the core's file or read on a thread of their own (a
 * large file), put away (parked) and taken back, closed, backed up while they have unsaved edits. Split from editor.c (S1). */
#include "ui/editor/editor_internal.h"
#include "ui/env.h"

/* a document's backup to the core (text NULL: removed); on a remote environment this computer's core keeps a copy (env.c) */
static void backup_cmd(int64_t root, const char *path, const char *text, int hash) {
    ui_cmd(CMD_BACKUP_SAVE, 0, root, path, text, hash, 0);
    ui_env_backup_copy(root, path, text, hash);
}

/* the bookmarks of files closed, back when they open again (while ycode runs) */
static struct { int64_t root; char *path; yb_bookmarks *bm; } kept_marks[KEPT_MARKS];
static int nkept_marks;

static yb_bookmarks *marks_take(int64_t root, const char *path) {
    for (int i = 0; i < nkept_marks; i++)
        if (kept_marks[i].root == root && !strcmp(kept_marks[i].path, path)) {
            yb_bookmarks *b = kept_marks[i].bm;
            free(kept_marks[i].path);
            kept_marks[i] = kept_marks[--nkept_marks];
            return b;
        }
    return calloc(1, sizeof(yb_bookmarks));
}

static void marks_keep(void) {
    if (!D.bm) return;
    if (!D.bm->n || !D.path) { yb_bookmarks_free(D.bm); free(D.bm); D.bm = NULL; return; }
    if (nkept_marks == KEPT_MARKS) {   /* the oldest goes */
        free(kept_marks[0].path);
        yb_bookmarks_free(kept_marks[0].bm);
        free(kept_marks[0].bm);
        memmove(&kept_marks[0], &kept_marks[1], sizeof kept_marks[0] * (KEPT_MARKS - 1));
        nkept_marks--;
    }
    kept_marks[nkept_marks].root = D.root;
    kept_marks[nkept_marks].path = yb_strdup(D.path);
    kept_marks[nkept_marks++].bm = D.bm;
    D.bm = NULL;
}

void close_doc(void) {
    marks_keep();
    if (D.backed && D.path) backup_cmd(D.root, D.path, NULL, 0);   /* closed with no edits: its backup goes */
    free(D.blk);
    free(D.probs);
    yb_symbols_free(D.syms, D.nsyms);
    ed_words_free(&D.words);
    yb_text_free(D.text);
    yb_history_free(D.hist);
    yb_highlighter_free(D.hl);
    if (D.map) yb_file_unmap(D.map, D.map_size);
    free(D.owned);
    free(D.path);
    free(D.base);
    free(D.saving_text);
    free(D.theirs);
    free(D.flat);
    cui_ctx *ui = D.ui;
    find_clear();
    memset(&D, 0, sizeof D);
    D.ui = ui;
    D.want_x = -1;
}

static const char *root_dir(int64_t root) { return model_root_path(root); }

/* Unsaved edits: the history moved on since the save, and the text is not what was loaded or saved
 * (undoing back to it, or typing it back, is clean again). The comparison runs once a version, and
 * only when the lengths match. */
bool dirty(void) {
    if (!D.hist) return false;
    unsigned long v = yb_history_version(D.hist);
    if (v == D.saved) return false;
    if (v != D.same_for) {
        D.same_for = v;
        D.same = false;
        size_t n = yb_text_len(D.text);
        if (D.base && n == strlen(D.base)) {
            char *now = yb_text_dup(D.text, 0, n);
            D.same = now && !memcmp(now, D.base, n);
            free(now);
        }
    }
    return !D.same;
}

/* ---- documents put away, parked ----
 * A pane that shows another file, or closes, does not drop its document: it waits here, whole
 * (text, undo, caret, scroll), and comes back at once when its file is opened again, so switching
 * tabs draws the file on the same frame instead of an empty editor until it is read. The core still
 * reads the file then, and what it reads is merged in (it may have changed on disk meanwhile).
 * Clean ones are kept up to PARK_CLEAN_MAX bytes each. When the list is full (MAX_PARKED) or holds more
 * than PARK_BYTES_MAX, the oldest clean one goes; when all have unsaved edits, the oldest of those goes
 * with its edits written to its backup first (A3), so opening the file again brings them back
 * (backup_check). In the order they were put away. */
ed_doc parked[MAX_PARKED];
int nparked;
int park_max = MAX_PARKED;   /* self test: fewer (ui_editor_test_park_max), to fill it with a few files */
static size_t park_bytes_max = PARK_BYTES_MAX;


/* D goes for good. Unsaved edits are written to its backup first (and the backup kept, not removed as
 * close_doc does for a clean one): the file opened again restores them (A3) */
static void evict_doc(void) {
    if (D.text && D.path && dirty()) {
        char *all = yb_text_dup(D.text, 0, yb_text_len(D.text));
        if (all) backup_cmd(D.root, D.path, all, 0);
        free(all);
        D.backed = 0;
    }
    close_doc();
}

int parked_dropped;   /* self test: how many went (ui_editor_test_park_max) */

static void drop_parked(int i) {   /* a parked document, closed (its edits to its backup) */
    parked_dropped++;
    ed_doc keep = D;
    D = parked[i];
    evict_doc();
    D = keep;
    memmove(&parked[i], &parked[i + 1], sizeof parked[0] * (size_t)(nparked - i - 1));
    nparked--;
}

/* batch 9: another environment current: every document closed, unsaved edits to its backup on the old one's core (the
 * link is still the old one's when this runs: ui/env.c) -- a root's id on another core is another folder */
void ui_editor_forget_all(void) {
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS; i++) { ed = &eds[i]; if (D.text) evict_doc(); }
    ed = was;
    while (nparked) drop_parked(nparked - 1);
}

/* the parked one to make room: the oldest clean one, else the oldest */
static int park_victim(void) {
    for (int i = 0; i < nparked; i++) {
        ed_doc was = D;
        D = parked[i];
        bool clean = !dirty();
        D = was;
        if (clean) return i;
    }
    return nparked ? 0 : -1;
}

static size_t parked_bytes(void) {
    size_t n = 0;
    for (int i = 0; i < nparked; i++) n += parked[i].text ? yb_text_len(parked[i].text) : 0;
    return n;
}

/* D goes: parked (unsaved edits always; a clean one when small enough), else closed */
void put_away(void) {
    if (!D.text) return;
    fold_motion_end();
    bool keep = dirty() || (!D.map && yb_text_len(D.text) <= PARK_CLEAN_MAX);
    if (!keep) { close_doc(); return; }
    size_t mine = yb_text_len(D.text);
    while (nparked && (nparked >= park_max || parked_bytes() + mine > park_bytes_max)) drop_parked(park_victim());
    if (nparked >= park_max) { evict_doc(); return; }   /* park_max 0 */
    cui_ctx *ui = D.ui;
    find_clear();
    free(D.flat);   /* parked: made again if a preview asks */
    D.flat = NULL;
    parked[nparked++] = D;
    memset(&D, 0, sizeof D);
    D.ui = ui;
    D.want_x = -1;
}

/* the parked document of this file, back in D (what D had is put away); false none */
static bool take_parked(int64_t root, const char *path) {
    for (int i = 0; i < nparked; i++) {
        if (parked[i].root != root || !parked[i].path || !path || strcmp(parked[i].path, path)) continue;
        ed_doc back = parked[i];
        memmove(&parked[i], &parked[i + 1], sizeof parked[0] * (size_t)(nparked - i - 1));
        nparked--;
        put_away();
        cui_ctx *ui = D.ui;
        D = back;
        D.ui = ui;
        D.focused = D.was_focused = false;   /* disk_ver kept: a version of the file since is merged in */
        return true;
    }
    return false;
}


/* the file was read again (it changed on disk, or after a save): taken into the open text */
static void reloaded(const char *content) {
    size_t n = strlen(content);
    if (!dirty()) {
        size_t a, b;
        if (yb_sync_apply(D.text, D.hist, content, n, DISK_ORIGIN, cui_time(D.ui), &D.anchor, &D.caret, &a, &b)) {
            yb_highlighter_invalidate_from(D.hl, a);
            D.pulse_first = a;
            D.pulse_last = b;
            D.pulse = kit_clock_start(D.ui, PULSE);
        }
        D.saved = yb_history_version(D.hist);   /* the text is what is on disk */
        yb_replace(&D.base, content);
        free(D.theirs);
        D.theirs = NULL;
        return;
    }
    int r = D.base ? yb_sync_merge(D.text, D.hist, D.base, strlen(D.base), content, n, DISK_ORIGIN, cui_time(D.ui), &D.anchor, &D.caret) : -1;
    if (r >= 0) {
        if (r == 1) yb_highlighter_invalidate_from(D.hl, 0);
        yb_replace(&D.base, content);
        free(D.theirs);
        D.theirs = NULL;
        D.backed = 0;   /* backed up again: over the new disk text */
    } else {
        yb_replace(&D.theirs, content);   /* a conflict: mine stays, the bar offers the disk version */
        D.theirs_restored = false;
    }
}

/* ---- a large file, opened on a thread of its own ----
 * Reading and counting the lines of a 1 GB file takes seconds when it is not cached, so it is
 * not done on the UI thread. A file up to EDIT_MAX is read into memory, so a change on disk
 * (an agent writing it in place, a truncation) cannot reach the open text; a larger one is
 * mapped, read only, and opened again when it changes. */
static struct {
    uv_thread_t th;
    uv_mutex_t lock;
    bool lock_made, running, done;
    int64_t root;
    int slot;                      /* the editor that asked: only it takes the result */
    char *rel, *full;              /* what is being opened */
    yb_text *text;                 /* the result: text over owned or map; NULL when the file could not be read */
    char *owned;
    const void *map;
    size_t map_size;
} LD;

static void load_main(void *arg) {
    (void)arg;
    yb_text *text = NULL;
    char *owned = NULL;
    const void *map = NULL;
    size_t map_size = 0;
    struct stat st;
    if (stat(LD.full, &st) == 0) {
        if ((unsigned long long)st.st_size <= EDIT_MAX) {
            FILE *f = fopen(LD.full, "rb");
            if (f) {
                owned = malloc((size_t)st.st_size + 1);
                size_t n = owned ? fread(owned, 1, (size_t)st.st_size, f) : 0;
                fclose(f);
                if (owned) text = yb_text_new(owned, n, true);
            }
        } else if ((map = yb_file_map(LD.full, &map_size)) != NULL) text = yb_text_new(map, map_size, true);
    }
    uv_mutex_lock(&LD.lock);
    LD.text = text;
    LD.owned = owned;
    LD.map = map;
    LD.map_size = map_size;
    LD.done = true;
    uv_mutex_unlock(&LD.lock);
    yb_wake_ui();
}

static void load_drop(void) {   /* a result nobody wants */
    yb_text_free(LD.text);
    free(LD.owned);
    if (LD.map) yb_file_unmap(LD.map, LD.map_size);
    LD.text = NULL;
    LD.owned = NULL;
    LD.map = NULL;
}

long large_remote_opened;   /* self test: large files opened from a remote core */

/* 1: D has the file; 0: still opening; -1: it could not be read */
static int load_large(int64_t root, const char *rel) {
    if (M.core.remote) {   /* batch 9: not on this computer: its bytes from the core (RK_FILEBODY, 64 MB at most) */
        yc_rkey k = { RK_FILEBODY, root, 0, rel };
        const ui_res *r = ui_res_use(k, YC_PRIO_VISIBLE);
        if (r->error) {
            static int64_t told_root;
            static char told[512];
            if (told_root != root || strcmp(told, rel)) { told_root = root; yb_snprintf(told, sizeof told, "%s", rel); yb_replace(&M.toast_text, TR(env_too_large)); M.toast_tone = 2; }
            return -1;
        }
        if (r->taken) { ui_res_refetch(k); return 0; }   /* (opened before, closed: asked again) */
        if (!r->blob) return 0;
        size_t n = 0;
        char *body = ui_res_take(k, &n);
        if (!body) return 0;
        D.text = yb_text_new(body, n, true);
        D.owned = body;
        D.map = NULL;
        D.map_size = 0;
        D.read_only = false;
        large_remote_opened++;
        return 1;
    }
    if (!LD.lock_made) { uv_mutex_init(&LD.lock); LD.lock_made = true; }
    if (LD.running) {
        uv_mutex_lock(&LD.lock);
        bool done = LD.done;
        uv_mutex_unlock(&LD.lock);
        if (!done || LD.slot != (int)(ed - eds)) return 0;   /* another pane's file: wait for it to be taken */
        uv_thread_join(&LD.th);
        LD.running = false;
        bool mine = LD.root == root && !strcmp(LD.rel, rel);
        free(LD.rel);
        free(LD.full);
        LD.rel = LD.full = NULL;
        if (!mine) load_drop();   /* another file was asked for since: open that one */
        else {
            if (!LD.text) return -1;
            D.text = LD.text;
            D.owned = LD.owned;
            D.map = LD.map;
            D.map_size = LD.map_size;
            D.read_only = D.map != NULL;
            LD.text = NULL;
            LD.owned = NULL;
            LD.map = NULL;
            return 1;
        }
    }
    const char *dir = root_dir(root);
    if (!dir) return -1;
    LD.root = root;
    LD.slot = (int)(ed - eds);
    LD.rel = yb_strdup(rel);
    LD.full = yb_printf("%s/%s", dir, rel);
    LD.done = false;
    LD.running = uv_thread_create(&LD.th, load_main, NULL) == 0;
    if (!LD.running) { free(LD.rel); free(LD.full); LD.rel = LD.full = NULL; return -1; }
    return 0;
}

bool ui_editor_opening(void) { return LD.running; }

static void doc_opened(int64_t root, const char *path);

static void backup_check(void);

/* a new version of D's file on disk: merged in (docsync.c), or a large file opened again when it has
 * no edits (with edits: kept, and saving them wins) */
static void disk_changed(const ui_file_state *fs) {
    if (D.large || D.map || fs->kind == FILE_LARGE) {
        if (!dirty()) close_doc();
        else D.disk_ver = fs->ver;
        return;
    }
    if (fs->kind != FILE_TEXT) { D.disk_ver = fs->ver; return; }   /* not text any more: left as it is */
    size_t n;
    char *text = model_file_take(D.root, D.path, &n);
    if (!text) {   /* another pane showing the file took it: sent again */
        if (fs->taken) model_file_refetch(D.root, D.path);
        return;
    }
    D.disk_ver = fs->ver;
    reloaded(text);
    free(text);
}

/* The pane's document of (thread, path), its file used this frame (RK_FILE): the one it has, the
 * parked one, or opened from the text taken from the file's copy (a large file: read on a thread of
 * the editor's own). A new version on disk is merged in. 1: D has it; 0: not yet; -1: not a text the
 * editor opens (binary, an image, not there) */
int doc_sync(int64_t root, const char *path, int prio) {
    if (!path) return -1;
    ui_file_state fs = model_file(root, path, prio);
    bool same = D.text && D.root == root && D.path && !strcmp(D.path, path);
    if (!same) {
        put_away();
        same = take_parked(root, path);
    }
    if (same) {
        if (fs.ver && fs.ver != D.disk_ver) disk_changed(&fs);
        if (!D.text) return 0;   /* closed to be opened again */
        backup_check();
        return 1;
    }
    if (fs.loading) return 0;
    if (!fs.ver) return -1;   /* it could not be read */
    if (fs.kind == FILE_TEXT) {
        size_t n;
        char *text = model_file_take(root, path, &n);
        if (!text) {   /* taken by another pane, or before: sent again */
            if (fs.taken) model_file_refetch(root, path);
            return 0;
        }
        D.owned = text;   /* the text's pieces point into it */
        D.text = yb_text_new(text, n, true);
        D.base = yb_strndup(text, n);
        D.backup_pending = true;
    } else if (fs.kind == FILE_LARGE) {
        int got = load_large(root, path);
        if (got <= 0) return got;
        D.large = true;
    } else return -1;
    D.disk_ver = fs.ver;
    doc_opened(root, path);
    if (D.backup_pending) backup_check();
    return 1;
}

static void restore_backup(const char *text);

/* D.text is in: the rest of the document */
/* P5a: what ycode writes again in a bot's home each turn (bot.c): AGENTS.md, CLAUDE.md at its top */
static bool generated(int64_t root, const char *path) {
    const ui_project *p = model_root_project(root);
    return p && p->bot && p->root == root && (!strcmp(path, "AGENTS.md") || !strcmp(path, "CLAUDE.md"));
}

static void doc_opened(int64_t root, const char *path) {
    D.root = root;
    D.path = yb_strdup(path);
    if (generated(root, path)) D.read_only = D.generated = true;
    D.hist = yb_history_new();
    D.bm = marks_take(root, path);   /* bookmarks follow every edit, undo included */
    if (D.bm) {
        size_t lines = yb_text_lines(D.text);
        while (D.bm->n && D.bm->lines[D.bm->n - 1] >= lines) D.bm->n--;
        yb_text_listen(D.text, yb_bookmarks_follow, D.bm);
    }
    char first[256];
    size_t n = yb_text_read(D.text, 0, sizeof first - 1, first);
    first[n] = 0;
    D.lang = ui_syntax_for_path(path, first);
    D.hl = yb_highlighter_new(D.lang);
}

/* Y5: a new language set: each document's language found again in it (by its name and first line) and colored again,
 * its blocks and outline worked out again; the old set is still there while this runs */
void ui_editor_syntax_changed(void) {
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS + nparked; i++) {
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        if (!D.text || !D.path) continue;
        char first[256];
        size_t n = yb_text_read(D.text, 0, sizeof first - 1, first);
        first[n] = 0;
        D.lang = ui_syntax_for_path(D.path, first);
        yb_highlighter_free(D.hl);
        D.hl = yb_highlighter_new(D.lang);
        D.blk_text = NULL;
        D.syms_text = NULL;
    }
    ed = was;
}

/* a backup's text becomes the document's, as one edit over the disk's: it shows unsaved, and undo goes back */
static void restore_backup(const char *text) {
    size_t a, b;
    if (yb_sync_apply(D.text, D.hist, text, strlen(text), 0, D.ui ? cui_time(D.ui) : 0, &D.anchor, &D.caret, &a, &b)) {
        D.backed = 1;
        yb_replace(&M.toast_text, TR(editor_restored));
        M.toast_tone = 0;
    }
}

/* the disk text a backup was made over, as the backup keeps it (backup.c's first line): FNV-1a, never 0 (unknown) */
static uint32_t base_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (const char *p = s ? s : ""; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h ? h : 1;
}

/* edits from before a crash or quit (RK_BACKUP: a mark line, then the text), asked for once the document
 * opened from the disk: one the same as the disk is removed, another opened as an edit when there are none
 * yet. When the file changed on disk after the backup (the mark is another disk text's hash, or "!"), the
 * edits are not laid over the new text silently: the bar offers the disk's version too. The copy is
 * forgotten once looked at (it may be megabytes) */
static void backup_check(void) {
    if (!D.backup_pending || !D.path) return;
    yc_rkey k = { RK_BACKUP, D.root, 0, D.path };
    const ui_res *r = ui_res_use(k, YC_PRIO_VISIBLE);
    if (r->state == RS_LOADING || r->state == RS_IDLE || r->refreshing) return;
    D.backup_pending = false;
    const char *nl = r->state == RS_READY && r->blob ? strchr(r->blob, '\n') : NULL;
    const char *text = nl ? nl + 1 : NULL;
    if (text && *text) {
        size_t ml = (size_t)(nl - r->blob);
        bool moved = ml == 1 && r->blob[0] == '!';
        if (ml == 8) {
            char hex[9];
            memcpy(hex, r->blob, 8);
            hex[8] = 0;
            moved = (uint32_t)strtoul(hex, NULL, 16) != base_hash(D.base);
        }
        if (D.base && !strcmp(text, D.base)) backup_cmd(D.root, D.path, NULL, 0);   /* nothing in it */
        else if (!dirty()) {
            restore_backup(text);
            if (moved && D.base) {
                yb_replace(&D.theirs, D.base);
                D.theirs_restored = true;
            }
        }
    }
    ui_res_forget(k);
}

/* a document the editor holds for (root, path), shown by a preview only (the editor not built, so doc_sync
 * not run): a new version on disk taken in all the same, so the preview is not left on the old text */
void ui_editor_follow_disk(int64_t root, const char *path) {
    if (!path) return;
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS + nparked; i++) {
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        if (!D.text || D.root != root || !D.path || strcmp(D.path, path)) continue;
        ui_file_state fs = model_file(root, path, YC_PRIO_VISIBLE);
        if (fs.ver && fs.ver != D.disk_ver) disk_changed(&fs);
    }
    ed = was;
}

/* the bar of the conflict with the disk, over a preview of a document the editor holds (in the editor it is the editor's) */
void ui_editor_disk_bar(cui_ctx *ui, int64_t root, const char *path) {
    if (!path) return;
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS + nparked; i++) {
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        if (D.text && D.theirs && D.root == root && D.path && !strcmp(D.path, path)) { disk_bar(ui); break; }
    }
    ed = was;
}

/* every 2 s: each document with unsaved edits backed up when they changed; one saved or undone loses its backup */
void backup_tick(double now) {
    static double last;
    if (now >= 0 && now - last < 2.0) return;   /* now < 0: at once (on quit) */
    last = now;
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS + nparked; i++) {
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        if (!D.text || !D.path || D.map) continue;
        unsigned long v = yb_history_version(D.hist);
        if (dirty() && v != D.backed && yb_text_len(D.text) <= (16u << 20)) {
            char *all = yb_text_dup(D.text, 0, yb_text_len(D.text));
            bool as_disk = D.base && !strcmp(all, D.base);   /* undone back to the disk's: nothing to keep */
            if (as_disk && D.backed) backup_cmd(D.root, D.path, NULL, 0);
            else if (!as_disk) {
                /* over D.base; restored edits not yet weighed against a newer disk text were not: a hash that cannot match it,
                 * so the next start offers both again */
                uint32_t h = base_hash(D.base);
                if (D.theirs && D.theirs_restored) h = h ^ 1 ? h ^ 1 : 2;
                backup_cmd(D.root, D.path, all, (int)h);
            }
            free(all);
            D.backed = as_disk ? 0 : v ? v : 1;
        } else if (!dirty() && D.backed) {
            backup_cmd(D.root, D.path, NULL, 0);
            D.backed = 0;
        }
    }
    ed = was;
}
