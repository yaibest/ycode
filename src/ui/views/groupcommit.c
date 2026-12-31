/* Several members' changes committed at once (plan 26 step 3d, docs/design/group/group.md PG8): a dialog with a section for each
 * member of the project group that has uncommitted changes: its files, those this thread changed ticked (RK_TURNMINE), a message of
 * its own; a commit in each repository (CMD_GIT_COMMIT), nothing pushed. One that fails holds none of the others up. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ROW KIT_TREE_ROW
#define BOX_X (KIT_LEVEL_PAD(0) + 7)   /* a member's check box, from the left (its middle); a file's is a level further in */
#define ROWS_WHOLE 8        /* a member's files shown all; past it, so many rows that scroll */
#define PICKS_MAX 2000      /* files ticked or unticked by hand, a member; past it no more by hand (the box over them still does) */
#define SAID_LINES 8        /* of a hook's output shown; the agent gets it whole */

enum { MINE, MIXED, OTHERS };            /* whose a file's changes are: this thread's, its and others', not its */
enum { AS_IS, ASKED, COMMITTED, FAILED };
typedef struct { int at; unsigned char whose; bool on; } file_row;   /* at: its place in the member's RK_CHANGES */
typedef struct { char *path; bool on; } pick;
typedef struct {
    int64_t project, root;
    char msg[2048];
    int state;
    bool open, folded_by_hand, writing;
    char *said;                          /* the commit made; why it failed; why no message was written (AS_IS) */
    /* made again when the member's changes or whose they are come anew */
    file_row *f;
    int n, on, mine;
    uint64_t ver, mine_ver;
    bool known, mine_fresh;              /* whose they are is in, as of after the dialog opened */
    int every;                           /* the box over them: 0 as they are of themselves, 1 all, -1 none */
    pick *picks;
    int npicks;
} section;

static struct {
    bool open;
    int64_t group, thread;               /* thread: whose changes are ticked; 0: a new one, none */
    section *s;
    int n;
} C;

static void picks_clear(section *s) {
    for (int i = 0; i < s->npicks; i++) free(s->picks[i].path);
    free(s->picks);
    s->picks = NULL;
    s->npicks = 0;
}

static void clear(void) {
    for (int i = 0; i < C.n; i++) { free(C.s[i].said); free(C.s[i].f); picks_clear(&C.s[i]); }
    free(C.s);
    memset(&C, 0, sizeof C);
}

static bool waits(const section *s) { return s->state == ASKED || s->writing; }

static yc_rkey mine_key(const section *s) { return (yc_rkey){ RK_TURNMINE, C.thread, (int)s->project, NULL }; }

void ui_group_commit_open(int64_t group, int64_t thread) {
    const ui_project *g = model_project(group);
    if (!g || !g->group) return;
    bool going = false;
    for (int i = 0; i < C.n; i++) going |= waits(&C.s[i]);
    if (going && C.group == group) { C.open = true; return; }   /* (closed while its commits were made: how they went) */
    /* what was written in it before, and what failed, is there again */
    section *was = C.group == group && C.thread == (thread > 0 ? thread : 0) ? C.s : NULL;
    int nwas = was ? C.n : 0;
    if (was) { C.s = NULL; C.n = 0; }
    clear();
    C.group = group;
    C.thread = thread > 0 ? thread : 0;
    C.s = calloc((size_t)g->nmembers + 1, sizeof *C.s);
    if (!C.s) abort();
    for (int i = 0; i < g->nmembers; i++) {
        const ui_project *p = model_project(g->members[i].id);
        if (!p || !p->root) continue;
        section *s = &C.s[C.n++];
        s->project = p->id;
        s->root = p->root;
        if (C.thread) ui_res_forget(mine_key(s));
        for (int k = 0; k < nwas; k++) {
            if (was[k].root != s->root || was[k].state == COMMITTED) continue;
            memcpy(s->msg, was[k].msg, sizeof s->msg);
            if (was[k].state == FAILED) { s->state = FAILED; s->said = was[k].said; was[k].said = NULL; }
        }
    }
    for (int k = 0; k < nwas; k++) { free(was[k].said); free(was[k].f); picks_clear(&was[k]); }
    free(was);
    C.open = true;
}

/* ---- the files, and which go in ---- */

static int by_name(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

/* one line's path is among the sorted ones */
static bool among(const char **list, int n, const char *path) { return n && bsearch(&path, list, (size_t)n, sizeof *list, by_name); }

static bool ticked(const section *s, const char *path, int whose) {
    for (int i = 0; i < s->npicks; i++) if (!strcmp(s->picks[i].path, path)) return s->picks[i].on;
    return s->every ? s->every > 0 : whose == MINE;
}

static void pick_file(section *s, const char *path, bool on) {
    for (int i = 0; i < s->npicks; i++) if (!strcmp(s->picks[i].path, path)) { s->picks[i].on = on; s->ver = 0; return; }
    if (s->npicks == PICKS_MAX) return;
    s->picks = realloc(s->picks, sizeof *s->picks * (size_t)(s->npicks + 1));
    if (!s->picks) abort();
    s->picks[s->npicks++] = (pick){ yb_strdup(path), on };
    s->ver = 0;   /* (counted again) */
}

static void pick_all(section *s, bool on) {
    picks_clear(s);
    s->every = on ? 1 : -1;
    s->ver = 0;
}

/* the member's changes now, NULL not known yet; its rows made again when they, or whose they are, are others */
static const ui_diff_file *files_of(section *s) {
    uint64_t ver = 0;
    int n = 0;
    const ui_diff_file *f = model_root_changes(s->root, YC_PRIO_VISIBLE, &n, &ver);
    const ui_res *m = C.thread ? ui_res_use(mine_key(s), YC_PRIO_VISIBLE) : NULL;
    if (m && ((m->blob && !m->refreshing) || m->state == RS_ERROR)) s->mine_fresh = true;   /* (not the core's kept copy of an earlier look) */
    s->known = f && (!m || s->mine_fresh);
    if (!s->known) return NULL;
    uint64_t mv = m ? m->ver : 0;
    if (ver == s->ver && mv == s->mine_ver) return f;
    if (m && s->ver && ver != s->ver && mv == s->mine_ver) ui_res_refresh(m->key);   /* changed while it is open: whose, asked again */
    s->ver = ver;
    s->mine_ver = mv;
    int lines = 0, no = 0, nm = 0;
    for (const char *p = m ? m->blob : NULL; p && *p; p++) lines += *p == '\n';
    char *text = m && m->blob ? yb_strdup(m->blob) : NULL;
    const char **own = malloc(sizeof *own * (size_t)(lines + 1)), **mix = malloc(sizeof *mix * (size_t)(lines + 1));
    if (!own || !mix) abort();
    for (char *p = text, *nl; p && *p; p = nl + 1) {
        nl = strchr(p, '\n');
        if (!nl) break;
        *nl = 0;
        if (p[0] == 'o' && p[1] == '\t') own[no++] = p + 2;
        else if (p[0] == 'm' && p[1] == '\t') mix[nm++] = p + 2;
    }
    yb_qsort(own, (size_t)no, sizeof *own, by_name);
    yb_qsort(mix, (size_t)nm, sizeof *mix, by_name);
    free(s->f);
    s->f = malloc(sizeof *s->f * (size_t)(n + 1));
    if (!s->f) abort();
    s->n = s->on = s->mine = 0;
    unsigned char *whose = malloc((size_t)n + 1);
    if (!whose) abort();
    for (int i = 0; i < n; i++) whose[i] = among(own, no, f[i].path) ? MINE : among(mix, nm, f[i].path) ? MIXED : OTHERS;
    for (int w = MINE; w <= OTHERS; w++)   /* its own first */
        for (int i = 0; i < n; i++) {
            size_t len = strlen(f[i].path);
            if (whose[i] != w || !len || f[i].path[len - 1] == '/') continue;   /* (a repository inside it: never committed into this one) */
            file_row r = { i, (unsigned char)w, ticked(s, f[i].path, w) };
            s->f[s->n++] = r;
            s->on += r.on;
            s->mine += w != OTHERS;
        }
    free(whose);
    free(own); free(mix); free(text);
    if (!s->folded_by_hand) s->open = s->on > 0 || s->mine > 0;   /* (nothing of this thread's: only its line) */
    return f;
}

static char *chosen(const section *s, const ui_diff_file *f) {   /* a line each; never NULL: that would be every change */
    yb_buf b = { 0 };
    for (int i = 0; i < s->n; i++) if (s->f[i].on) { yb_buf_puts(&b, f[s->f[i].at].path); yb_buf_puts(&b, "\n"); }
    return b.len ? yb_buf_take(&b) : NULL;
}

static bool blank(const char *s) { return !s[strspn(s, " \t\r\n")]; }

/* goes in at the next "Commit": files ticked, not committed already */
static bool goes(const section *s) { return s->known && s->on && s->state != COMMITTED; }

/* the member whose message one left empty takes: the first that has one */
static const section *with_message(void) {
    for (int i = 0; i < C.n; i++) if (goes(&C.s[i]) && !blank(C.s[i].msg)) return &C.s[i];
    return NULL;
}

/* ---- asked, answered ---- */

static void write_message(section *s) {
    char *paths = s->writing || !goes(s) ? NULL : chosen(s, files_of(s));
    if (!paths) return;
    s->writing = true;
    if (s->state != FAILED) yb_replace(&s->said, NULL);
    yc_msg *m = yc_msg_new(CMD_GIT_MESSAGE);
    m->thread = s->root;
    m->s2 = paths;
    yc_core_send(m);
}

static void commit_all(void) {
    const section *from = with_message();
    for (int i = 0; from && i < C.n; i++) {
        section *s = &C.s[i];
        char *paths = goes(s) && s->state != ASKED ? chosen(s, files_of(s)) : NULL;
        if (!paths) continue;
        if (blank(s->msg)) yb_snprintf(s->msg, sizeof s->msg, "%s", from->msg);   /* (its own from here on: should it fail) */
        yc_msg *m = yc_msg_new(CMD_GIT_COMMIT);
        m->thread = s->root;
        m->s1 = yb_strdup(s->msg);
        m->s2 = paths;
        s->state = ASKED;
        yb_replace(&s->said, NULL);
        yc_core_send(m);
    }
}

static void tally(int *made, int *failed, int *going) {
    *made = *failed = *going = 0;
    for (int i = 0; i < C.n; i++) { *made += C.s[i].state == COMMITTED; *failed += C.s[i].state == FAILED; *going += C.s[i].state == ASKED; }
}

/* EV_GIT_DONE of one of its commits or messages; false: another view's */
bool ui_group_commit_done(const yc_msg *m) {
    section *s = NULL;
    for (int i = 0; i < C.n && !s; i++)
        if (C.s[i].root == m->thread && (m->i2 == CMD_GIT_MESSAGE ? C.s[i].writing : m->i2 == CMD_GIT_COMMIT && C.s[i].state == ASKED)) s = &C.s[i];
    if (!s) return false;
    if (m->i2 == CMD_GIT_MESSAGE) {
        s->writing = false;
        if (m->i1 && m->s1) yb_snprintf(s->msg, sizeof s->msg, "%s", m->s1);
        else if (s->state != FAILED) yb_replace(&s->said, m->s1);
        return true;
    }
    s->state = m->i1 ? COMMITTED : FAILED;
    yb_replace(&s->said, m->s1);
    int made, failed, going;
    tally(&made, &failed, &going);
    if (going) return true;
    if (!failed || !C.open) {   /* all of them; or nobody looks: how it went, said */
        yb_replace(&M.toast_text, failed ? TRS(group_commit_partly, TN("ok", made), TN("bad", failed)) : TRS(group_commit_done, TN("n", made)));
        M.toast_tone = failed ? 2 : 1;
    }
    if (!failed) C.open = false;
    return true;
}

static void to_agent(const section *s) {
    const ui_project *p = model_project(s->project);
    ui_thread *t = model_thread(C.thread);
    if (!p || !t) return;
    char *msg = yb_printf("%s\n\n%s: %s\n\n```\n%s\n```", TR(git_fix_prompt), p->name ? p->name : "", p->path, s->said ? s->said : "");
    ui_cmd(CMD_PROMPT, 0, t->id, msg, NULL, 0, 0);
    free(msg);
    C.open = false;
    ui_select_thread(t->id);
}

/* ---- the dialog ---- */

typedef struct { char name[256], dir[400], note[80]; char status; bool on, hovered, warn, dim; } row_paint;

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    const row_paint *d = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, false, false, d->hovered);
    float cy = r.y + r.h / 2, x = r.x + BOX_X + KIT_CHILD_INDENT, right = r.x + r.w - 10;
    kit_icon_checkbox(ui, x, cy, d->on ? 1 : -1, kit_c(p->accent_fill), kit_c(p->text_dim), kit_c(p->text_on_accent));
    x += 15;
    ui_icon_file(ui, x + 1.5f, cy, d->name, p->dark);
    x += 20;
    char letter[2] = { d->status == '?' ? 'U' : d->status, 0 }, fit[400];
    float lw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, letter, -1).width, ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h);
    kit_color tone = d->status == 'A' || d->status == '?' ? p->git[KIT_GIT_ADDED] : d->status == 'D' ? p->git[KIT_GIT_DELETED]
                   : d->status == 'U' ? p->git[KIT_GIT_CONFLICT] : p->git[KIT_GIT_MODIFIED];
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - lw, ty }, kit_c(tone), letter, -1);
    right -= 20;
    if (d->note[0]) {
        kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->note, (right - x) * 0.5f, false, fit, sizeof fit);
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, fit, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, ty }, kit_c(d->warn ? p->warning : p->text_dim), fit, -1);
        right -= w + 10;
    }
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, d->name, right - x, true, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(d->dim ? p->text_muted : p->text), fit, -1);
    x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, fit, -1).width + 6;
    if (!d->dir[0] || right - x < 24) return;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->dir, right - x, true, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, ty }, kit_c(p->text_dim), fit, -1);
}

static void rows_of(cui_ctx *ui, section *s, const ui_diff_file *f, float high) {
    int first = 0, last = 0;
    const char *hit = NULL;
    bool to = false;
    cui_virtual_list(ui, "commit-files", s->n, ROW, CUI_PX(high), &first, &last) for (int i = first; i < last; i++) {
        const ui_diff_file *x = &f[s->f[i].at];
        const char *slash = strrchr(x->path, '/');
        row_paint d;
        memset(&d, 0, sizeof d);
        yb_snprintf(d.name, sizeof d.name, "%s", slash ? slash + 1 : x->path);
        if (slash) yb_snprintf(d.dir, sizeof d.dir, "%.*s", (int)(slash - x->path), x->path);
        d.status = x->status;
        d.on = s->f[i].on;
        d.warn = s->f[i].whose == MIXED;
        d.dim = s->f[i].whose == OTHERS && C.thread;
        if (C.thread && s->f[i].whose != MINE) yb_snprintf(d.note, sizeof d.note, "%s", d.warn ? TR(group_commit_mixed) : TR(group_commit_others));
        cui_push_id_int(ui, i);
        d.hovered = kit_hovering(ui, "commit-file");
        if (kit_painted(ui, "commit-file", CUI_FILL, CUI_PX(ROW), paint_row, &d, sizeof d).clicked && s->state != ASKED) { hit = x->path; to = !d.on; }
        if (d.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
        cui_pop_id(ui);
    }
    if (hit) pick_file(s, hit, to);
}

static void failure(cui_ctx *ui, const section *s) {
    const kit_palette *p = kit_pal();
    size_t n = 0, len = strlen(s->said);
    int lines = 0;
    while (len && strchr(" \r\n", s->said[len - 1])) len--;
    for (; n < len && lines < SAID_LINES && n < 1500; n++) lines += s->said[n] == '\n';
    char head[1600];
    yb_snprintf(head, sizeof head, "%.*s%s", (int)yb_utf8_cut(s->said, len, n), s->said, n < len ? "\xe2\x80\xa6" : "");
    cui_column(ui, .width = CUI_FILL, .gap = 4, .pad = 8, .radius = 6, .bg = kit_c(kit_alpha(p->error, 0.08f))) {
        kit_text(ui, yc_tr_core_rot(head), .small = true, .tone = KIT_TONE_ERROR, .fill = true);
        if (C.thread) cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END) if (kit_link(ui, "commit-fix", TR(git_fix_with_agent))) to_agent(s);
    }
}

static void member(cui_ctx *ui, section *s, const ui_diff_file *f, const section *from) {
    const ui_project *p = model_project(s->project);
    const char *name = p && p->name ? p->name : "";
    if (s->state == COMMITTED) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(ROW + 4), .gap = 8, .align = CUI_ALIGN_CENTER, .pad_left = BOX_X - 7) {
            cui_icon(ui, CUI_ICON_CHECK, 14, kit_c(kit_pal()->git[KIT_GIT_ADDED]));
            kit_text(ui, name, .nowrap = true);
            kit_text(ui, yc_tr_core_rot(s->said ? s->said : ""), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
        }
        return;
    }
    char count[48] = "";
    if (f) yb_snprintf(count, sizeof count, "%d / %d", s->on, s->n);
    float fold = 0;
    int hit = kit_group(ui, "commit-member", s->open, &fold, .title = name, .count = count, .flush = true, .box = !f || !s->n ? KIT_NO_BOX : s->on == s->n ? 1 : s->on ? 0 : -1);
    if (hit == KIT_HIT_BOX && s->state != ASKED) { pick_all(s, s->on < s->n); if (s->on < s->n) s->open = s->folded_by_hand = true; }
    else if (hit == KIT_HIT_ROW) { s->open = !s->open; s->folded_by_hand = true; }
    int shown = s->n < ROWS_WHOLE ? s->n : ROWS_WHOLE;
    float list = (float)(f ? shown : 3) * ROW;
    if (!kit_fold_begin(ui, fold, s->open, list + 100)) return;
    if (!f) {
        static double since;
        if (!since || cui_time(ui) - since > 5) since = cui_time(ui);
        kit_skeleton(ui, "commit-wait", 3, ROW, BOX_X - 7 + KIT_CHILD_INDENT, KIT_AT_ONCE(since));
    } else {
        rows_of(ui, s, f, list);
        cui_column(ui, .width = CUI_FILL, .gap = 6, .pad_left = BOX_X + 9, .pad_top = 6, .pad_bottom = 8) if (s->on) {
            char *hint = cui_frame_alloc(ui, 160);   /* (drawn when the frame ends) */
            const ui_project *q = from && from != s ? model_project(from->project) : NULL;
            if (q) TRF(hint, 160, group_commit_same, TS("name", q->name ? q->name : "")); else yb_snprintf(hint, 160, "%s", TR(group_commit_message));
            kit_textarea(ui, "commit-message", s->msg, sizeof s->msg, .framed = true, .placeholder = hint, .height = 48, .disabled = s->state == ASKED);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                if (s->state == ASKED) kit_loader(ui, KIT_LOADER_BARS, 12);
                if (s->state == AS_IS && s->said) kit_text(ui, yc_tr_core_rot(s->said), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
                else cui_box(ui, .width = CUI_FILL) {}
                if (s->writing) kit_loader(ui, KIT_LOADER_DOTS, 10);
                else if (s->state != ASKED && kit_link(ui, "commit-write", TR(git_write_message))) write_message(s);
            }
            if (s->state == FAILED && s->said) failure(ui, s);
        }
    }
    kit_fold_end(ui);
}

void ui_group_commit_dialog(cui_ctx *ui) {
    if (C.open && !model_project(C.group)) C.open = false;   /* (deleted meanwhile) */
    kit_dialog(ui, TR(group_commit_title), &C.open, .size = KIT_DIALOG_PICK, .description = C.thread ? TR(group_commit_desc) : TR(group_commit_desc_new)) {
        const ui_thread *t = C.thread ? model_thread(C.thread) : NULL;
        if (t && ui_thread_busy(t)) kit_text(ui, TR(group_commit_busy), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        int repos = 0, files = 0, unwritten = 0, writing = 0, shown = 0;
        bool known = true;
        const ui_diff_file **f = cui_frame_alloc(ui, sizeof *f * (size_t)(C.n + 1));
        for (int i = 0; i < C.n; i++) {
            f[i] = C.s[i].state == COMMITTED ? NULL : files_of(&C.s[i]);
            if (C.s[i].state != COMMITTED) known &= f[i] != NULL;
        }
        const section *from = with_message();
        cui_column(ui, .width = CUI_FILL, .gap = 2) for (int i = 0; i < C.n; i++) {
            section *s = &C.s[i];
            if (s->state == AS_IS && (f[i] ? !s->n : !model_git_status(s->root, YC_PRIO_VISIBLE)->n)) continue;   /* nothing changed there */
            shown++;
            if (goes(s)) { repos++; files += s->on; unwritten += blank(s->msg); writing += s->writing; }
            cui_push_id_int(ui, (int)s->project);
            member(ui, s, f[i], from);
            cui_pop_id(ui);
        }
        if (!shown) kit_text(ui, TR(group_commit_nothing), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        int made, failed, going;
        tally(&made, &failed, &going);
        bool can = known && repos && from && !going && !writing;
        kit_dialog_footer(ui) {
            char say[160] = "";
            if (repos && !from && !writing) yb_snprintf(say, sizeof say, "%s", TR(group_commit_need));
            else if (repos) TRF(say, sizeof say, group_commit_count, TN("repos", repos), TN("files", files));
            else if (shown && known && !made) yb_snprintf(say, sizeof say, "%s", TR(group_commit_none));
            kit_text(ui, say, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            if (repos > 1 && kit_button(ui, "commit-write-all", TR(group_commit_write_all), KIT_BUTTON_GHOST, unwritten > 0 && !going && !writing))
                for (int i = 0; i < C.n; i++) if (blank(C.s[i].msg)) write_message(&C.s[i]);
            if (kit_button(ui, "commit-close", made ? TR(git_dismiss) : TR(common_cancel), KIT_BUTTON_GHOST, true)) C.open = false;
            if (kit_button(ui, "commit-go", TR(group_commit_go), KIT_BUTTON_PRIMARY, can) || (can && ui_key(ui, UI_K_COMMIT))) commit_all();
        }
    }
}

/* self test */
static section *of(int64_t project) { for (int i = 0; i < C.n; i++) if (C.s[i].project == project) return &C.s[i]; return NULL; }
int ui_group_commit_test(int64_t project, int *on, int *all, const char **said) {   /* its state, -1 no such section, -2 not known yet */
    const section *s = of(project);
    *on = s ? s->on : 0;
    *all = s ? s->n : 0;
    if (said) *said = s && s->said ? s->said : "";
    return !s ? -1 : s->state == AS_IS && !s->known ? -2 : s->state;
}
const char *ui_group_commit_test_message(int64_t project) { const section *s = of(project); return s ? s->msg : ""; }
bool ui_group_commit_test_open(void) { return C.open; }
void ui_group_commit_test_tick(int64_t project, const char *path, bool on) { section *s = of(project); if (s) pick_file(s, path, on); }
void ui_group_commit_test_say(int64_t project, const char *msg) { section *s = of(project); if (s) yb_snprintf(s->msg, sizeof s->msg, "%s", msg); }
void ui_group_commit_test_write(int64_t project) { section *s = of(project); if (s) write_message(s); }
void ui_group_commit_test_go(void) { commit_all(); }
void ui_group_commit_test_close(void) { C.open = false; }
