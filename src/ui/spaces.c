/* Spaces in the window (ui/spaces.h). */
#include "ui/ui_internal.h"
#include "proto/link.h"
#include "client/spaces.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define RECENT_SAVED 64        /* of the projects last used, kept over a restart; past them the oldest are left out */
#define UNDO_SECONDS 8.0f
#define WAITS 8                /* commands whose answer something follows; past them the oldest is let go (it just says nothing) */

typedef struct { int64_t id[YC_SPACES_MAX + 1]; int n; } folds;   /* (0 the projects in none) */

static struct {
    struct { int64_t project, thread; } recent[UI_RECENT_PROJECTS];
    int nrecent;
    bool list_set;
    int64_t list;                      /* ui_list_space, when list_set */
    folds list_folds, dock_folds;      /* the spaces folded in the thread list, in the Dock */
    bool tidy_off;
    int seq;
    struct { int seq, then, result; int64_t space; bool came; } wait[WAITS];
    int next_wait;
    int64_t open;                      /* the Dock is to open it */
    bool open_name;
    /* an undo: a space disbanded (made again as it was) or one just made (disbanded) */
    struct { bool offer, made; int64_t space, before; char name[YCS_NAME_CAP]; int64_t *ids; int n, toast; } undo;
    bool test_undo;
} W;

/* ---- the core's list ---- */

void ui_spaces_apply(const yc_msg *m) {
    static ycs_space got[YC_SPACES_MAX];
    M.nspaces = ycs_read(m->blob, m->nblob, got, YC_SPACES_MAX);
    for (int i = 0; i < M.nspaces; i++) {
        M.spaces[i].id = got[i].id;
        yb_snprintf(M.spaces[i].name, sizeof M.spaces[i].name, "%s", got[i].name);
    }
    M.spaces_known = true;
}

const ui_space *ui_space_get(int64_t id) {
    for (int i = 0; id > 0 && i < M.nspaces; i++) if (M.spaces[i].id == id) return &M.spaces[i];
    return NULL;
}

int64_t ui_space_of(const ui_project *p) { return ui_project_plain(p) && ui_space_get(p->space) ? p->space : 0; }

void ui_space_sums(ui_space_sum *out) {
    memset(out, 0, sizeof *out * (size_t)(M.nspaces + 1));
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        if (!ui_project_plain(p)) continue;
        int at = M.nspaces;
        for (int k = 0; p->space && k < M.nspaces; k++) if (M.spaces[k].id == p->space) { at = k; break; }
        out[at].running += p->sum_running;
        out[at].waiting += p->sum_waiting;
        out[at].review += p->sum_review;
        out[at].errors += p->sum_error;
        out[at].projects++;
    }
}

void ui_every_sum(ui_space_sum *every, ui_space_sum *groups) {
    memset(every, 0, sizeof *every);
    memset(groups, 0, sizeof *groups);
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        if (p->bot) continue;
        for (int k = 0; k < 1 + (p->group != 0); k++) {
            ui_space_sum *s = k ? groups : every;
            s->running += p->sum_running; s->waiting += p->sum_waiting; s->review += p->sum_review; s->errors += p->sum_error;
            s->projects++;
        }
    }
}

void ui_space_sum_text(const ui_space_sum *s, char *out, size_t cap) {
    yb_buf b = { 0 };
    char part[64];
    const int n[4] = { s->errors, s->waiting, s->review, s->running };
    for (int i = 0; i < 4; i++) {
        if (!n[i]) continue;
        if (i == 0) TRF(part, sizeof part, space_errors, TN("n", n[i]));
        else if (i == 1) TRF(part, sizeof part, space_waiting, TN("n", n[i]));
        else if (i == 2) TRF(part, sizeof part, space_review, TN("n", n[i]));
        else TRF(part, sizeof part, space_running, TN("n", n[i]));
        if (b.len) yb_buf_append(&b, " \xc2\xb7 ", 4);
        yb_buf_append(&b, part, strlen(part));
    }
    yb_snprintf(out, cap, "%.*s", (int)b.len, b.p ? b.p : "");
    yb_buf_free(&b);
}

/* ---- the projects last used ---- */

static void used(int64_t project, int64_t thread) {   /* the project shown, and its thread (0 its blank page) */
    int at = 0;
    while (at < W.nrecent && W.recent[at].project != project) at++;
    if (at == W.nrecent) { if (W.nrecent < UI_RECENT_PROJECTS) W.nrecent++; else at--; }
    memmove(&W.recent[1], &W.recent[0], sizeof W.recent[0] * (size_t)at);
    W.recent[0].project = project;
    W.recent[0].thread = thread;
}

int ui_recent_projects(int64_t *out, int cap) {
    int n = 0;
    for (int i = 0; i < W.nrecent && n < cap; i++) if (model_project(W.recent[i].project)) out[n++] = W.recent[i].project;
    return n;
}

bool ui_project_go_back(void) {
    const ui_project *cur = model_current_project();
    for (int i = 0; i < W.nrecent; i++) {
        const ui_project *p = model_project(W.recent[i].project);
        if (!p || (cur && p->id == cur->id)) continue;
        const ui_thread *t = model_thread(W.recent[i].thread);
        if (t && t->project == p->id && !t->archived) ui_select_thread(t->id);
        else ui_open_project(p->id);
        return true;
    }
    return false;
}

/* ---- which space shows ---- */

static bool any_in(int64_t space) {
    for (int i = 0; i < M.nprojects; i++) if (ui_project_plain(&M.projects[i]) && ui_space_of(&M.projects[i]) == space) return true;
    return false;
}

int64_t ui_list_space(void) {
    if (!ui_spaces_on() || !W.list_set) return UI_SPACES_ALL;
    return W.list > 0 ? (ui_space_get(W.list) ? W.list : UI_SPACES_ALL) : any_in(0) ? 0 : UI_SPACES_ALL;
}

void ui_list_space_set(int64_t space) { W.list = space; W.list_set = space != UI_SPACES_ALL; }

static bool folds_has(const folds *f, int64_t space) {
    for (int i = 0; i < f->n; i++) if (f->id[i] == space) return true;
    return false;
}

static void folds_set(folds *f, int64_t space, bool folded) {
    int n = 0;
    for (int i = 0; i < f->n; i++)   /* (those of spaces gone are let go here) */
        if (f->id[i] != space && (!f->id[i] || ui_space_get(f->id[i]))) f->id[n++] = f->id[i];
    f->n = n;
    if (folded && n < YC_SPACES_MAX + 1) f->id[f->n++] = space;
}

bool ui_space_folded(int64_t space) { return folds_has(&W.list_folds, space); }
void ui_space_fold(int64_t space, bool folded) { folds_set(&W.list_folds, space, folded); }
bool ui_dock_folded(int64_t space) { return folds_has(&W.dock_folds, space); }
void ui_dock_fold(int64_t space, bool folded) { folds_set(&W.dock_folds, space, folded); }

bool ui_spaces_tidy_off(void) { return W.tidy_off; }
void ui_spaces_tidy_dismiss(void) { W.tidy_off = true; }

/* ---- the commands ---- */

static char *ids_json(const int64_t *ids, int n) {
    yb_buf b = { 0 };
    yb_buf_append(&b, "[", 1);
    for (int i = 0; i < n && i < YC_SPACE_IDS; i++) {
        char one[32];
        int k = yb_snprintf(one, sizeof one, i ? ",%lld" : "%lld", (long long)ids[i]);
        yb_buf_append(&b, one, (size_t)k);
    }
    yb_buf_append(&b, "]", 2);   /* (its end too) */
    return b.p;
}

static int send_space(int what, int64_t space, const char *name, char *ids, int64_t before, int then) {   /* ids taken */
    yc_msg *m = yc_msg_new(CMD_SPACE);
    m->i1 = what;
    m->seq = ++W.seq;
    m->ver = (uint64_t)space;
    m->base = (uint64_t)before;
    m->s1 = yb_strdup(name);
    m->s2 = ids;
    yc_core_send(m);
    int k = W.next_wait++ % WAITS;
    W.wait[k].seq = W.seq; W.wait[k].then = then; W.wait[k].came = false; W.wait[k].space = 0; W.wait[k].result = 0;
    return W.seq;
}

const char *ui_space_refusal(int result) {
    return result == YC_SPACE_TAKEN ? TR(space_name_taken) : result == YC_SPACE_BAD_NAME ? TR(space_name_bad)
         : result == YC_SPACE_FULL ? TR(space_full) : TR(space_gone);
}

static void undo_drop(void) { free(W.undo.ids); memset(&W.undo, 0, sizeof W.undo); }

void ui_space_done(const yc_msg *m) {
    for (int i = 0; i < WAITS; i++) {
        if (W.wait[i].seq != m->seq || W.wait[i].came) continue;
        W.wait[i].came = true;
        W.wait[i].result = m->i1;
        W.wait[i].space = (int64_t)m->ver;
        int then = W.wait[i].then;
        if (then == UI_SPACE_QUIET) return;
        if (m->i1 != YC_SPACE_OK) { yb_replace(&M.toast_text, ui_space_refusal(m->i1)); M.toast_tone = 2; return; }
        if (then == UI_SPACE_UNDO || then == UI_SPACE_NAME) {
            undo_drop();
            W.undo.offer = W.undo.made = true;
            W.undo.space = (int64_t)m->ver;
        }
        if (then == UI_SPACE_OPEN || then == UI_SPACE_NAME) { W.open = (int64_t)m->ver; W.open_name = then == UI_SPACE_NAME; }
        return;
    }
}

bool ui_space_answer(int seq, int *result, int64_t *space) {
    for (int i = 0; i < WAITS; i++)
        if (W.wait[i].seq == seq && W.wait[i].came) { *result = W.wait[i].result; if (space) *space = W.wait[i].space; return true; }
    return false;
}

int ui_space_new(const char *name, const int64_t *ids, int n, int64_t before, int then) {
    return send_space(YC_SPACE_NEW, 0, name, n > 0 ? ids_json(ids, n) : NULL, before, then);
}
int ui_space_rename(int64_t space, const char *name, int then) { return send_space(YC_SPACE_RENAME, space, name, NULL, 0, then); }
void ui_space_move(int64_t space, int64_t before) { send_space(YC_SPACE_MOVE, space, NULL, NULL, before, UI_SPACE_SAY); }
int ui_space_set(int64_t space, const int64_t *ids, int n) { return send_space(YC_SPACE_SET, space, NULL, ids_json(ids, n), 0, UI_SPACE_QUIET); }

void ui_space_disband(int64_t space) {
    const ui_space *s = ui_space_get(space);
    if (!s) return;
    undo_drop();
    W.undo.ids = malloc(sizeof(int64_t) * (size_t)(M.nprojects + 1));
    if (!W.undo.ids) abort();
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].space == space) W.undo.ids[W.undo.n++] = M.projects[i].id;
    int at = (int)(s - M.spaces);
    W.undo.before = at + 1 < M.nspaces ? M.spaces[at + 1].id : 0;
    yb_snprintf(W.undo.name, sizeof W.undo.name, "%s", s->name);
    W.undo.offer = true;
    send_space(YC_SPACE_DISBAND, space, NULL, NULL, 0, UI_SPACE_SAY);
}

void ui_project_to_space(int64_t project, int64_t space, int64_t before) {
    yc_msg *m = yc_msg_new(CMD_PROJECT_SPACE);
    m->project = project;
    m->ver = (uint64_t)space;
    m->base = (uint64_t)before;
    yc_core_send(m);
}

int64_t ui_space_open_wanted(bool *name) {
    int64_t s = W.open;
    if (!s || !ui_space_get(s)) return 0;   /* (EV_SPACES comes before the answer, so one not there is gone) */
    *name = W.open_name;
    W.open = 0;
    return s;
}
void ui_space_open_ask(int64_t space) { W.open = space; W.open_name = false; }

void ui_space_name_new(const int64_t *ids, int n, char out[YCS_NAME_CAP]) {
    char want[YCS_NAME_CAP] = "";
    for (int i = 0; i < n; i++) {
        const ui_project *p = model_project(ids[i]);
        size_t a = 0, b = 0;
        const char *path = p && p->path ? p->path : "";
        if (!i) { ycs_parent_name(path, want); continue; }
        const ui_project *f = model_project(ids[0]);
        if (!f || !f->path || !ycs_parent(path, &a) || !ycs_parent(f->path, &b) || a != b || memcmp(path, f->path, a)) want[0] = 0;
    }
    const char *taken[YC_SPACES_MAX];
    for (int i = 0; i < M.nspaces; i++) taken[i] = M.spaces[i].name;
    ycs_free_name(want[0] ? want : TR(space_new_name), taken, M.nspaces, out);
}

/* ---- each frame ---- */

static void undo_frame(cui_ctx *ui) {
    if (W.undo.offer) {
        const ui_space *s = W.undo.made ? ui_space_get(W.undo.space) : NULL;
        char text[YCS_NAME_CAP + 80];
        if (W.undo.made && !s) { undo_drop(); return; }
        if (W.undo.made) TRF(text, sizeof text, space_made, TS("name", s->name));
        else TRF(text, sizeof text, space_disbanded, TS("name", W.undo.name));
        W.undo.offer = false;
        W.undo.toast = kit_toast_action(ui, text, NULL, TR(space_undo), UNDO_SECONDS);
    }
    if (!W.undo.toast || !(kit_toast_clicked(ui, W.undo.toast) || W.test_undo)) return;
    W.test_undo = false;
    if (W.undo.made) send_space(YC_SPACE_DISBAND, W.undo.space, NULL, NULL, 0, UI_SPACE_SAY);
    else ui_space_new(W.undo.name, W.undo.ids, W.undo.n, W.undo.before, UI_SPACE_SAY);
    undo_drop();
}

long ui_spaces_test_undo(void) { W.test_undo = W.undo.toast > 0; return W.test_undo; }

void ui_spaces_frame(cui_ctx *ui) {
    const ui_project *p = model_current_project();
    if (p && !p->bot) {
        const ui_thread *t = model_thread(M.selected);
        if (!t || t->project == p->id) {   /* (another's still selected while the switch goes on: the next frame) */
            bool own = t && !t->parent && t->home == p->id;
            int64_t th = own ? t->id : t && W.nrecent && W.recent[0].project == p->id ? W.recent[0].thread : 0;
            if (!W.nrecent || W.recent[0].project != p->id) used(p->id, th);
            else W.recent[0].thread = th;
        }
    }
    undo_frame(ui);
}

void ui_spaces_reset(void) {
    undo_drop();
    int seq = W.seq;
    memset(&W, 0, sizeof W);
    W.seq = seq;
}

/* ---- the window's state (session.c) ---- */

static void folds_save(yyjson_mut_doc *d, yyjson_mut_val *root, const char *key, const folds *f) {
    if (!f->n) return;
    yyjson_mut_val *a = yyjson_mut_arr(d);
    for (int i = 0; i < f->n; i++) yyjson_mut_arr_add_int(d, a, f->id[i]);
    yyjson_mut_obj_add_val(d, root, key, a);
}

static void folds_load(yyjson_val *root, const char *key, folds *f) {
    size_t idx, max;
    yyjson_val *o;
    f->n = 0;
    yyjson_arr_foreach(yyjson_obj_get(root, key), idx, max, o)
        if (yyjson_is_int(o) && f->n < YC_SPACES_MAX + 1) f->id[f->n++] = yyjson_get_sint(o);
}

void ui_spaces_save(yyjson_mut_doc *d, yyjson_mut_val *root) {
    if (W.nrecent) {
        yyjson_mut_val *a = yyjson_mut_arr(d);
        for (int i = 0; i < W.nrecent && i < RECENT_SAVED; i++) {
            const ui_project *p = model_project(W.recent[i].project);
            if (!p || !p->path) continue;
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "path", p->path);
            yyjson_mut_obj_add_int(d, o, "thread", W.recent[i].thread);
            yyjson_mut_arr_append(a, o);
        }
        yyjson_mut_obj_add_val(d, root, "recent_projects", a);
    }
    if (W.list_set) yyjson_mut_obj_add_int(d, root, "list_space", W.list);
    folds_save(d, root, "spaces_folded", &W.list_folds);
    folds_save(d, root, "dock_folded", &W.dock_folds);
    if (W.tidy_off) yyjson_mut_obj_add_bool(d, root, "spaces_tidy_off", true);
}

void ui_spaces_load(yyjson_val *root) {
    size_t idx, max;
    yyjson_val *o;
    W.nrecent = 0;
    yyjson_arr_foreach(yyjson_obj_get(root, "recent_projects"), idx, max, o) {
        const char *path = yyjson_get_str(yyjson_obj_get(o, "path"));
        for (int i = 0; path && i < M.nprojects && W.nrecent < UI_RECENT_PROJECTS; i++) {
            if (!M.projects[i].path || !yb_path_same(M.projects[i].path, path)) continue;
            W.recent[W.nrecent].project = M.projects[i].id;
            W.recent[W.nrecent++].thread = yyjson_get_sint(yyjson_obj_get(o, "thread"));
            break;
        }
    }
    yyjson_val *l = yyjson_obj_get(root, "list_space");
    if (yyjson_is_int(l)) ui_list_space_set(yyjson_get_sint(l));
    folds_load(root, "spaces_folded", &W.list_folds);
    folds_load(root, "dock_folded", &W.dock_folds);
    W.tidy_off = yyjson_get_bool(yyjson_obj_get(root, "spaces_tidy_off"));
}
