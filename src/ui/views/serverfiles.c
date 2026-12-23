/* A server's files (ui/servers.h; docs/servers.md "文件"): a window over the window (kit_modal) with CUI's file browser over
 * RK_SRVDIR, what can be done with an entry above it, the files being sent and fetched (RK_SRVXFERS, an agent's too) under
 * it. The other end of a transfer is on the core's machine: chosen with ui_pick. A file dropped on it is sent to the folder
 * shown. Closed, transfers go on: the status bar tells of them (ui_srvfiles_status). */
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include "client/res.h"
#include "proto/browse.h"
#include "proto/link.h"
#include <cui/cui_app.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define FILES_ROW 30.0f        /* (CUI's file browser's rows) */
#define XFER_ROW 42.0f
#define XFER_HEAD 32.0f
#define SEND_MAX 256           /* dropped at once, the core's queue: more are not taken, said */
#define NAMES_MAX (YC_BROWSE_MAX > 10000 ? YC_BROWSE_MAX : 10000)   /* the core lists 10,000 (ssh.h YC_SF_ENTRIES) */

enum { D_NONE, D_MKDIR, D_RENAME, D_DELETE, D_REPLACE };

static struct {
    bool open, hidden;
    char id[24], name[256], login[400], env[24];
    bool production;
    char path[4096];           /* the folder shown ("" until the login's home is known) */
    char want[512];            /* where to begin instead of there: ui_srvfiles_open_at's */
    char listed[4096];         /* what the lister answered last: asked again for it, F5 */
    uint64_t listed_ver;       /* its version then; another one there: the browser is asked to list again (`version`) */
    unsigned version;
    bool listed_hidden, reloading;
    int dirs, files, more;
    /* the entry selected: looked up in the list when it, or the list, changes */
    char sel[512];
    uint64_t sel_ver;
    bool sel_there, sel_dir;
    uint64_t sel_size;
    /* the dialog */
    int dlg;
    bool dlg_open, dlg_focus;
    char what[512], field[512];     /* the entry it is about; the name typed */
    /* sent: the files chosen or dropped; those there already asked about first */
    char *send[SEND_MAX];
    int nsend, nthere;
    /* self test */
    char test_sel[256];
    bool test_go;
} F;

static yc_rkey dir_key(const char *path) {   /* (its text holds for the next few calls: the registry keeps a copy) */
    static char bufs[4][sizeof F.path + sizeof F.id + 2];
    static int at;
    char *k = bufs[at++ & 3];
    yb_snprintf(k, sizeof bufs[0], "%s\x1f%s", F.id, path);
    return (yc_rkey){ RK_SRVDIR, 0, 0, k };
}

static void send_free(void) { for (int i = 0; i < F.nsend; i++) free(F.send[i]); F.nsend = F.nthere = 0; }

static void say(const char *text) { yb_replace(&M.toast_text, text); M.toast_tone = 1; }

void ui_srvfiles_open(const char *id) {
    char want[sizeof F.id];
    if (!id || !*id) return;
    yb_snprintf(want, sizeof want, "%s", id);   /* (into the servers' text) */
    ui_settings_close();
    if (F.open && !strcmp(F.id, want)) return;
    bool hidden = F.hidden;
    send_free();
    memset(&F, 0, sizeof F);
    F.open = true;
    F.hidden = hidden;
    yb_snprintf(F.id, sizeof F.id, "%s", want);
    yb_snprintf(F.env, sizeof F.env, "%s", M.env);
}
void ui_srvfiles_open_at(const char *id, const char *folder) {
    ui_srvfiles_open(id);
    if (!F.open || !folder || !*folder || strlen(folder) >= sizeof F.want) return;
    if (folder[0] == '/') yb_snprintf(F.path, sizeof F.path, "%s", folder);
    else { yb_snprintf(F.want, sizeof F.want, "%s", folder); F.path[0] = 0; }   /* (from the home, once that is known) */
}
bool ui_srvfiles_shown(void) { return F.open; }

/* ---- the folder ---- */

static void join(char *out, size_t cap, const char *name) {
    size_t n = strlen(F.path);
    yb_snprintf(out, cap, "%s%s%s", F.path, n && F.path[n - 1] == '/' ? "" : "/", name);
}
static const char *base_of(const char *p) { const char *b = p; for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1; return b; }

typedef struct { cui_file_entry *out; int cap, n, dirs, more; char *names; size_t names_cap, used; bool hidden; } fill;
static void put(fill *f, const char *name, size_t len, bool dir, uint64_t bytes, int64_t modified, bool hidden) {
    if (hidden && !f->hidden) return;
    if (f->n >= f->cap || f->used + len + 1 > f->names_cap) { f->more++; return; }   /* (counted, not shown) */
    memcpy(f->names + f->used, name, len);
    f->names[f->used + len] = 0;
    f->out[f->n++] = (cui_file_entry){ f->names + f->used, dir, bytes, modified };
    f->used += len + 1;
    f->dirs += dir;
}
static void put_folder(void *u, const char *name, size_t len, int64_t modified, bool hidden) { put(u, name, len, true, 0, modified, hidden); }
static void put_file(void *u, const char *name, size_t len, int64_t modified, uint64_t bytes, bool hidden) { put(u, name, len, false, bytes, modified, hidden); }
static void put_more(void *u, int n) { ((fill *)u)->more += n > 0 ? n : 0; }

/* cui_file_list_fn over RK_SRVDIR */
static int list(void *user, const char *path, cui_file_entry *out, int cap, char *names, size_t names_cap, bool hidden) {
    (void)user;
    yc_rkey key = dir_key(path);
    const ui_res *r = ui_res_use(key, YC_PRIO_VISIBLE);
    if (!F.reloading && !strcmp(F.listed, path) && F.listed_hidden == hidden && F.listed_ver == r->ver) {   /* asked for what it has: F5 */
        ui_res_refresh(key);
        F.reloading = true;
        r = ui_res_use(key, YC_PRIO_VISIBLE);
    }
    if (r->state == RS_ERROR && !r->retrying) { F.reloading = false; return -1; }
    if (!r->blob || r->refreshing || r->state == RS_ERROR) return CUI_FILE_LIST_PENDING;
    F.reloading = false;
    fill f = { out, cap, 0, 0, 0, names, names_cap, 0, hidden };
    yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .folder = put_folder, .file = put_file, .more = put_more }, &f);
    yb_snprintf(F.listed, sizeof F.listed, "%s", path);
    F.listed_hidden = hidden;
    F.listed_ver = r->ver;
    F.dirs = f.dirs;
    F.files = f.n - f.dirs;
    F.more = f.more;
    return f.n;
}

typedef struct { const char *name; size_t n; bool found, dir; uint64_t size; } look;
static void look_folder(void *u, const char *name, size_t len, int64_t m, bool h) { look *l = u; (void)m; (void)h; if (len == l->n && !memcmp(name, l->name, len)) l->found = l->dir = true; }
static void look_file(void *u, const char *name, size_t len, int64_t m, uint64_t b, bool h) { look *l = u; (void)m; (void)h; if (len == l->n && !memcmp(name, l->name, len)) { l->found = true; l->size = b; } }
static look find(const char *name) {   /* in the folder shown, as last listed */
    look l = { .name = name, .n = strlen(name) };
    const ui_res *r = ui_res_peek(dir_key(F.path));
    if (r && r->blob) yc_browse_parse(r->blob, r->n, &(yc_browse_sink){ .folder = look_folder, .file = look_file }, &l);
    return l;
}

static void select_entry(const char *full) {
    const char *name = full ? base_of(full) : "";
    const ui_res *r = ui_res_peek(dir_key(F.path));
    uint64_t ver = r && r->blob ? r->ver : 0;
    if (F.test_sel[0]) name = F.test_sel;
    if (!strcmp(name, F.sel) && ver == F.sel_ver) return;
    yb_snprintf(F.sel, sizeof F.sel, "%s", name);
    F.sel_ver = ver;
    look l = name[0] ? find(name) : (look){ 0 };
    F.sel_there = l.found;
    F.sel_dir = l.dir;
    F.sel_size = l.size;
}

/* ---- what is done ---- */

static void command(int op, const char *id, const char *path, const char *other, int n) {
    yc_msg *m = yc_msg_new(CMD_SRV_FILE);
    m->i1 = op;
    m->i2 = n;
    m->s1 = yb_strdup(id);
    m->s2 = yb_strdup(path);
    m->s3 = yb_strdup(other);
    yc_core_send(m);
}

static void send_all(bool over) {   /* those waiting in F.send; there already: over, or left out */
    char to[4700];
    for (int i = 0; i < F.nsend; i++) {
        const char *b = base_of(F.send[i]);
        bool there = F.nthere && find(b).found;
        if (there && !over) continue;
        join(to, sizeof to, b);
        command(YC_SRVF_UPLOAD, F.id, to, F.send[i], there);
    }
    send_free();
}

static void send_ask(void) {   /* F.send is filled: a name that is there is asked about first */
    F.nthere = 0;
    for (int i = 0; i < F.nsend; i++) {
        look l = find(base_of(F.send[i]));
        if (!l.found) continue;
        if (!F.nthere++) yb_snprintf(F.what, sizeof F.what, "%s", base_of(F.send[i]));
    }
    if (!F.nthere) { send_all(false); return; }
    F.dlg = D_REPLACE;
    F.dlg_open = true;
}

static void upload_picked(const char *path, int64_t a, int64_t b) {
    (void)a; (void)b;
    if (!F.open || !path[0]) return;
    send_free();
    F.send[F.nsend++] = yb_strdup(path);
    send_ask();
}

static void download_picked(const char *path, int64_t a, int64_t b) {
    (void)a; (void)b;
    if (!F.open || !F.what[0] || !path[0]) return;
    char from[4700];
    join(from, sizeof from, F.what);
    command(YC_SRVF_DOWNLOAD, F.id, from, path, 1);   /* (the picker asked about a file that is there) */
}

static void download(const char *name) {
    yb_snprintf(F.what, sizeof F.what, "%s", name);
    ui_pick(&(ui_pick_opts){ .kind = UI_PICK_SAVE, .title = TR(srvf_download_title), .action = TR(srvf_download), .name = name }, download_picked);
}

static void dropped(cui_ctx *ui) {
    int n = cui_dropped_file_count(ui);
    if (!n) return;
    cui_claim_dropped_files(ui);
    if (M.core.remote) { say(TR(srvf_drop_remote)); return; }
    if (!F.path[0] || F.dlg_open) return;
    send_free();
    for (int i = 0; i < n && F.nsend < SEND_MAX; i++) { const char *f = cui_dropped_file(ui, i); if (f && *f) F.send[F.nsend++] = yb_strdup(f); }
    if (n > SEND_MAX) say(TRS(srvf_drop_many, TN("n", SEND_MAX)));
    send_ask();
}

/* ---- the transfers ---- */

typedef struct { const char *server, *name, *remote, *local, *error, *left; int id, state; int64_t thread; double size, bytes, secs; bool up, exists; } xfer;
static struct { yyjson_doc *doc; uint64_t ver; xfer *v; int n, going; } X;

static void xfers_read(int prio) {
    const ui_res *r = ui_res_use(ui_rkey(RK_SRVXFERS, 0), prio);
    if (!r->blob) { X.n = X.going = 0; X.ver = 0; return; }
    if (r->ver == X.ver && X.doc) return;
    yyjson_doc_free(X.doc);
    X.doc = yyjson_read(r->blob, r->n, 0);
    X.ver = r->ver;
    yyjson_val *top = yyjson_doc_get_root(X.doc), *list = yyjson_obj_get(top, "list"), *o;
    size_t i, max;
    X.v = yb_realloc(X.v, (yyjson_arr_size(list) + 1) * sizeof *X.v);
    X.n = X.going = 0;
    for (int going = 1; going >= 0; going--) {   /* those going first, in their order; then the last one over first */
        int from = X.n;
        yyjson_arr_foreach(list, i, max, o) {
            #define S(k) (yyjson_get_str(yyjson_obj_get(o, k)) ? yyjson_get_str(yyjson_obj_get(o, k)) : "")
            #define N(k) yyjson_get_num(yyjson_obj_get(o, k))
            xfer x = { S("server"), S("name"), S("remote"), S("local"), S("error"), S("left"), (int)N("id"), (int)N("state"), (int64_t)N("thread"),
                       N("size"), N("bytes"), N("secs"), yyjson_get_bool(yyjson_obj_get(o, "up")), yyjson_get_bool(yyjson_obj_get(o, "exists")) };
            #undef S
            #undef N
            if ((x.state <= YC_SRVX_RUNNING) == going) X.v[X.n++] = x;
        }
        if (going) X.going = X.n;
        else for (int a = from, b = X.n - 1; a < b; a++, b--) { xfer t = X.v[a]; X.v[a] = X.v[b]; X.v[b] = t; }
    }
}

/* the status bar's: "↑ web-1 · 2 files · 34%", "" none going; *id the server's to open */
void ui_srvfiles_status(char *out, size_t cap, const char **id) {
    xfers_read(YC_PRIO_BACKGROUND);
    out[0] = 0;
    if (!X.going) return;
    double size = 0, bytes = 0;
    int servers = 0;
    bool up = false, down = false;
    for (int i = 0; i < X.going; i++) {
        size += X.v[i].size; bytes += X.v[i].bytes;
        int k = 0;
        while (k < i && strcmp(X.v[k].server, X.v[i].server)) k++;
        servers += k == i;   /* (the core lets 6 go, 256 wait) */
        if (X.v[i].up) up = true; else down = true;
    }
    *id = X.v[0].server;
    char who[120];
    if (servers == 1) yb_snprintf(who, sizeof who, "%.*s", (int)yb_utf8_cut(X.v[0].name, strlen(X.v[0].name), 40), X.v[0].name); else TRF(who, sizeof who, srvf_status_servers, TN("n", servers));
    yb_snprintf(out, cap, "%s%s %s", up ? "\xe2\x86\x91" : "", down ? "\xe2\x86\x93" : "", who);
    size_t k = strlen(out);
    k += (size_t)yb_snprintf(out + k, cap - k, " \xc2\xb7 ");
    TRF(out + k, cap - k, srvf_status_rest, TN("n", X.going), TN("percent", size > 0 ? (int)(bytes * 100 / size) : 0));
}

typedef struct { char name[300], where[700], says[400]; float part; bool up, bad, first; float right; } xfer_paint;
static void paint_xfer(cui_ctx *ui, cui_rect r, void *user) {
    const xfer_paint *x = user;
    const kit_palette *p = kit_pal();
    if (!x->first) cui_draw_rect(ui, (cui_rect){ r.x, r.y, r.w, 1 }, CUI_CORNERS(0), kit_c(p->border));
    float sw = r.w * 0.3f < 120 ? 120 : r.w * 0.3f > 230 ? 230 : r.w * 0.3f, tx = r.x + 34, sx = r.x + r.w - x->right - sw, max = sx - tx - 12;
    char fit[700];
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 14, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text_muted), x->up ? "\xe2\x86\x91" : "\xe2\x86\x93", -1);
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, x->name, max, true, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ tx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y + 3, 19) }, kit_c(p->text), fit, -1);
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, x->where, max, true, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ tx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y + 22, 16) }, kit_c(p->text_muted), fit, -1);
    bool bar = x->part >= 0;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, x->says, sw, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ sx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, bar ? r.y + 7 : r.y, bar ? 18 : r.h) }, kit_c(x->bad ? p->error : p->text_muted), fit, -1);
    if (bar) {
        cui_rect b = { sx, r.y + 28, sw, 4 };
        cui_draw_rect(ui, b, CUI_CORNERS(2), kit_c(kit_alpha(p->text_muted, 0.25f)));
        b.w *= x->part;
        cui_draw_rect(ui, b, CUI_CORNERS(2), kit_c(p->accent));
    }
}

static void xfer_row(cui_ctx *ui, const xfer *x, bool first) {
    xfer_paint g = { .first = first, .up = x->up, .part = -1, .right = 92 };
    char a[24], b[24], rate[24];
    const char *there = x->remote, *from = x->up ? x->local : there, *to = x->up ? there : x->local;
    yb_snprintf(g.name, sizeof g.name, "%.*s", (int)yb_utf8_cut(base_of(from), strlen(base_of(from)), sizeof g.name - 1), base_of(from));
    size_t k = 0;
    if (strcmp(x->server, F.id)) k = (size_t)yb_snprintf(g.where, sizeof g.where, "%.60s \xc2\xb7 ", x->name);
    if (x->thread) {
        ui_thread *t = model_thread(x->thread);
        TRF(g.where + k, sizeof g.where - k, srvf_by_agent, TS("title", t && t->title ? t->title : TR(common_thread)));
        k = strlen(g.where);
        k += (size_t)yb_snprintf(g.where + k, sizeof g.where - k, " \xc2\xb7 ");
    }
    TRF(g.where + k, sizeof g.where - k, srvf_to, TS("path", to));
    ui_srvfile_size(b, sizeof b, x->state <= YC_SRVX_RUNNING ? x->size : x->bytes);
    if (x->state == YC_SRVX_RUNNING) {
        ui_srvfile_size(a, sizeof a, x->bytes);
        ui_srvfile_size(rate, sizeof rate, x->secs > 0.2 ? x->bytes / x->secs : 0);
        if (x->size > 0) yb_snprintf(g.says, sizeof g.says, "%s / %s \xc2\xb7 %s/s", a, b, rate); else yb_snprintf(g.says, sizeof g.says, "%s", TR(srvf_starting));
        g.part = x->size > 0 ? (float)(x->bytes / x->size) : 0;
    } else if (x->state == YC_SRVX_WAITING) yb_snprintf(g.says, sizeof g.says, "%s", TR(srvf_waiting));
    else if (x->state == YC_SRVX_DONE) yb_snprintf(g.says, sizeof g.says, "%s", b);
    else if (x->state == YC_SRVX_STOPPED && !x->left[0]) yb_snprintf(g.says, sizeof g.says, "%s", TR(srvf_stopped));
    else { g.bad = true; yb_snprintf(g.says, sizeof g.says, "%s", x->left[0] ? TRS(srvf_left, TS("path", x->left)) : yc_tr_core_rot(x->error)); }
    cui_push_id_int(ui, x->id);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(XFER_ROW)) {
        cui_canvas_result r = kit_painted(ui, "row", CUI_FILL, CUI_PX(XFER_ROW), paint_xfer, &g, sizeof g);
        if (r.hovered && g.bad) kit_tooltip(ui, g.says, UI_K_NONE);
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END, .pad_right = 10) {
            if (x->state <= YC_SRVX_RUNNING) { if (kit_button(ui, "stop", TR(srvf_stop), KIT_BUTTON_NEUTRAL, true)) command(YC_SRVF_STOP, F.id, NULL, NULL, x->id); }
            else if (x->exists && !x->thread) {
                if (kit_button(ui, "replace", TR(srvf_replace), KIT_BUTTON_NEUTRAL, true)) {
                    command(x->up ? YC_SRVF_UPLOAD : YC_SRVF_DOWNLOAD, x->server, x->remote, x->local, 1);
                    command(YC_SRVF_CLEAR, F.id, NULL, NULL, x->id);
                }
            } else if (kit_icon_button(ui, CUI_ICON_X, TR(srvf_clear_one))) command(YC_SRVF_CLEAR, F.id, NULL, NULL, x->id);
        }
    }
    cui_pop_id(ui);
}

static float xfers_full;      /* its height when shown whole */
static void xfers_part(cui_ctx *ui, float room) {
    static float held;        /* what it had, while it closes */
    float want = XFER_HEAD + (float)X.n * XFER_ROW, most = room * 0.34f;
    if (most > XFER_HEAD + 3.5f * XFER_ROW) most = XFER_HEAD + 3.5f * XFER_ROW;
    if (most < XFER_HEAD + XFER_ROW) most = XFER_HEAD + XFER_ROW;
    if (want > most) want = most;
    if (X.n) held = want;
    float k = kit_fold_progress(ui, "srvf-xfers", X.n > 0);
    xfers_full = held * k;
    if (!kit_fold_begin(ui, k, X.n > 0, held)) return;
    const kit_palette *p = kit_pal();
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(held), .radius = 8, .bg = kit_over(p->popup_bg, p->hover), .clip = true) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(XFER_HEAD), .align = CUI_ALIGN_CENTER, .gap = 8, .pad_left = 14, .pad_right = 10) {
            char head[160];
            TRF(head, sizeof head, srvf_count, TN("going", X.going), TN("over", X.n - X.going));
            kit_text(ui, head, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .nowrap = true);
            if (X.n > X.going && kit_button(ui, "clear", TR(srvf_clear), KIT_BUTTON_NEUTRAL, true)) command(YC_SRVF_CLEAR, F.id, NULL, NULL, 0);
        }
        int first = 0, last = 0;
        cui_virtual_list(ui, "xfer-list", X.n, XFER_ROW, CUI_FILL, &first, &last) for (int i = first; i < last && i < X.n; i++) xfer_row(ui, &X.v[i], i == 0);
    }
    kit_fold_end(ui);
}

/* ---- the dialogs ---- */

static bool name_ok(const char *n) { return n[0] && !strpbrk(n, "/\r\n") && strcmp(n, ".") && strcmp(n, "..") && strlen(n) < 256; }

static void dialogs(cui_ctx *ui) {
    if (!F.dlg) return;
    bool go = F.test_go, skip = false, naming = F.dlg == D_MKDIR || F.dlg == D_RENAME;
    F.test_go = false;
    char title[700], full[4700];
    if (F.dlg == D_MKDIR) yb_snprintf(title, sizeof title, "%s", TR(srvf_mkdir));
    else if (F.dlg == D_RENAME) TRF(title, sizeof title, srvf_rename_title, TS("name", F.what));
    else if (F.dlg == D_DELETE) TRF(title, sizeof title, srvf_delete_title, TS("name", F.what));
    else TRF(title, sizeof title, srvf_over_title, TN("n", F.nthere), TS("name", F.what));
    bool open = false, taken = naming && F.field[0] && strcmp(F.field, F.what) && find(F.field).found;
    bool can = !naming || (name_ok(F.field) && !taken && (F.dlg == D_MKDIR || strcmp(F.field, F.what)));
    kit_dialog(ui, title, &F.dlg_open, .width = 440, .description = F.dlg == D_DELETE ? TR(srvf_delete_desc) : F.dlg == D_REPLACE ? TRS(srvf_over_desc, TS("path", F.path)) : NULL) {
        open = true;
        cui_column(ui, .width = CUI_FILL, .gap = 8) {
            if (naming) {
                kit_text(ui, TRS(srvf_in, TS("path", F.path)), .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
                if ((kit_input(ui, "srvf-name", F.field, sizeof F.field, .framed = true, .autofocus = F.dlg_focus, .placeholder = TR(srvf_name)) & CUI_SUBMITTED) && can) go = true;
                F.dlg_focus = false;
                if (taken) kit_text(ui, TR(srvf_taken), .small = true, .tone = KIT_TONE_ERROR, .fill = true);
            } else if (F.dlg == D_DELETE) {
                join(full, sizeof full, F.what);
                kit_text(ui, full, .small = true, .mono = true, .fill = true, .anywhere = true);
                if (F.sel_dir) kit_text(ui, TR(srvf_delete_folder), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            }
            if (F.production && !naming) kit_text(ui, TR(srvf_production), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) F.dlg_open = false;
            if (F.dlg == D_REPLACE && F.nsend > F.nthere && kit_button(ui, "skip", TR(srvf_skip), KIT_BUTTON_NEUTRAL, true)) skip = true;
            const char *yes = F.dlg == D_MKDIR ? TR(srvf_create) : F.dlg == D_RENAME ? TR(srvf_rename) : F.dlg == D_DELETE ? TR(srvf_delete) : TR(srvf_replace);
            if (kit_button(ui, "yes", yes, naming ? KIT_BUTTON_PRIMARY : KIT_BUTTON_DANGER, can)) go = true;
        }
    }
    if (skip) { send_all(false); F.dlg_open = false; }
    else if (go && can) {
        char to[4700];
        join(full, sizeof full, F.dlg == D_MKDIR ? F.field : F.what);
        join(to, sizeof to, F.field);
        if (F.dlg == D_MKDIR) command(YC_SRVF_MKDIR, F.id, full, NULL, 0);
        else if (F.dlg == D_RENAME) command(YC_SRVF_RENAME, F.id, full, to, 0);
        else if (F.dlg == D_DELETE) command(YC_SRVF_REMOVE, F.id, full, NULL, 0);
        else send_all(true);
        F.dlg_open = false;
    }
    if (!F.dlg_open && !open) { F.dlg = D_NONE; send_free(); }
}

static void dialog(int which) {
    F.dlg = which;
    F.dlg_open = F.dlg_focus = true;
    yb_snprintf(F.what, sizeof F.what, "%s", which == D_MKDIR ? "" : F.sel);
    yb_snprintf(F.field, sizeof F.field, "%s", which == D_RENAME ? F.sel : "");
}

/* ---- the window ---- */

void ui_srvfiles_frame(cui_ctx *ui) {
    if (!F.open) return;
    if (strcmp(F.env, M.env)) { F.open = false; send_free(); return; }   /* (another environment's servers) */
    const ui_srv *all, *s;   /* its name and login as they are now */
    int state;
    ui_srv_list(&all, &state);
    s = ui_srv_find(F.id);
    if (s) {
        F.production = s->tag == YC_SRV_TAG_PRODUCTION;
        yb_snprintf(F.name, sizeof F.name, "%s", s->name);
        yb_snprintf(F.login, sizeof F.login, "%s", s->login);
    } else if (state == UI_SRV_READY) { F.open = false; send_free(); return; }   /* (deleted meanwhile) */
    xfers_read(YC_PRIO_VISIBLE);
    const ui_res *home = NULL;
    if (!F.path[0]) {   /* the login's home first: what "" resolves to */
        home = ui_res_use(dir_key(""), YC_PRIO_VISIBLE);
        const char *nl = home->blob && home->state != RS_ERROR ? strchr(home->blob, '\n') : NULL;
        if (nl && (size_t)(nl - home->blob) + sizeof F.want < sizeof F.path) {
            yb_snprintf(F.path, sizeof F.path, "%.*s", (int)(nl - home->blob), home->blob);
            const char *rest = F.want + (F.want[0] == '~' && (!F.want[1] || F.want[1] == '/'));   /* "~", "~/logs", "logs" */
            rest += strspn(rest, "/");
            if (*rest) { char at[sizeof F.path]; join(at, sizeof at, rest); yb_snprintf(F.path, sizeof F.path, "%s", at); }
            F.want[0] = 0;
        }
    }
    const kit_palette *p = kit_pal();
    kit_modal(ui, "server-files", &F.open, .width = 1000, .height = 680) {
        float room = cui_viewport_size(ui).y - 64;
        if (room > 680) room = 680;
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 16, .gap = 10) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, F.name, .medium = true, .nowrap = true);
                if (F.production) kit_text(ui, TR(srv_tag_production), .small = true, .tone = KIT_TONE_WARNING, .nowrap = true);
                kit_text(ui, F.login, .small = true, .mono = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
                if (kit_icon_button(ui, CUI_ICON_X, TR(win_close))) F.open = false;
            }
            bool ready = F.path[0] != 0, some = ready && F.sel_there;
            cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
                if (kit_button(ui, "upload", TR(srvf_upload), KIT_BUTTON_PRIMARY, ready))
                    ui_pick(&(ui_pick_opts){ .kind = UI_PICK_OPEN, .title = TR(srvf_upload_title), .action = TR(srvf_upload_do) }, upload_picked);
                if (kit_button(ui, "mkdir", TR(srvf_mkdir), KIT_BUTTON_NEUTRAL, ready)) dialog(D_MKDIR);
                cui_box(ui, .width = CUI_PX(4)) {}
                if (kit_button(ui, "download", TR(srvf_download_do), KIT_BUTTON_NEUTRAL, some && !F.sel_dir)) download(F.sel);
                if (kit_button(ui, "rename", TR(srvf_rename_do), KIT_BUTTON_NEUTRAL, some)) dialog(D_RENAME);
                if (kit_button(ui, "delete", TR(srvf_delete_do), KIT_BUTTON_NEUTRAL, some)) dialog(D_DELETE);
                cui_box(ui, .width = CUI_FILL) {}
                kit_text(ui, TR(pick_hidden), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                if (kit_switch(ui, "hidden", F.hidden)) F.hidden = !F.hidden;
            }
            cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
                if (!ready) {
                    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                        if (home && home->state == RS_ERROR && !home->retrying) {
                            kit_alert(ui, TR(srvf_failed), home->error ? yc_tr_core_rot(home->error) : NULL, KIT_TONE_ERROR);
                            cui_box(ui, .pad_top = 10) { if (kit_button(ui, "again", TR(srvf_again), KIT_BUTTON_NEUTRAL, true)) ui_res_refresh(dir_key("")); }
                        } else kit_skeleton(ui, "srvf-wait", 8, FILES_ROW, 12, KIT_AT_ONCE(home ? home->loading_since : 0));
                    }
                } else {
                    const ui_res *r = ui_res_use(dir_key(F.path), YC_PRIO_VISIBLE);
                    if (r->blob && !strcmp(F.listed, F.path) && r->ver != F.listed_ver) F.version++;   /* it changed on the server */
                    cui_file_browser_result fr = kit_file_browser(ui, "srvf-browse", F.path, sizeof F.path, .fill = true, .list = list, .hidden = F.hidden, .version = F.version,
                                                                  .max_entries = NAMES_MAX, .dates = true);
                    if (!fr.pending && !fr.error) select_entry(fr.selected); else F.sel[0] = 0, F.sel_there = false;
                    if (fr.picked && !fr.pending) download(base_of(fr.picked));
                    if (fr.error && r->error) kit_alert(ui, TR(srvf_failed), yc_tr_core_rot(r->error), KIT_TONE_ERROR);
                }
                if (cui_file_drag_active(ui) && ready && !F.dlg_open)
                    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 4, .radius = 8,
                               .bg = kit_c(kit_alpha(p->popup_bg, 0.92f)), .border = 2, .border_color = kit_c(p->accent)) {
                        kit_text(ui, TR(srvf_drop), .medium = true);
                        kit_text(ui, F.path, .small = true, .tone = KIT_TONE_MUTED, .anywhere = true);
                    }
            }
            if (ready) {
                char m[260], size[24];
                TRF(m, sizeof m, srvf_entries, TN("dirs", F.dirs), TN("files", F.files));
                size_t k = strlen(m);
                if (F.more) { m[k++] = ' '; TRF(m + k, sizeof m - k, pick_more, TN("n", F.more)); k = strlen(m); }
                if (some && !F.sel_dir) { ui_srvfile_size(size, sizeof size, (double)F.sel_size); yb_snprintf(m + k, sizeof m - k, " \xc2\xb7 %s", size); }
                kit_text(ui, m, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
            }
            xfers_part(ui, room);
        }
    }
    dropped(ui);
    dialogs(ui);
    if (!F.open) { send_free(); F.dlg = D_NONE; F.dlg_open = false; }
}

/* ---- self test ---- */

int ui_srvfiles_test(int *files, int *going, int *over) { xfers_read(YC_PRIO_BACKGROUND); *files = F.files; *going = X.going; *over = X.n - X.going; return F.open && F.path[0] && !strcmp(F.listed, F.path) ? F.dirs + F.files : -1; }
const char *ui_srvfiles_test_path(void) { return F.open ? F.path : ""; }
void ui_srvfiles_test_go(const char *path) { yb_snprintf(F.path, sizeof F.path, "%s", path); }
void ui_srvfiles_test_select(const char *name) { yb_snprintf(F.test_sel, sizeof F.test_sel, "%s", name ? name : ""); }
void ui_srvfiles_test_dialog(int which, const char *field) { dialog(which); if (field) yb_snprintf(F.field, sizeof F.field, "%s", field); }
void ui_srvfiles_test_confirm(void) { F.test_go = true; }
void ui_srvfiles_test_send(const char *path) { upload_picked(path, 0, 0); }
void ui_srvfiles_test_fetch(const char *name, const char *to) { yb_snprintf(F.what, sizeof F.what, "%s", name); download_picked(to, 0, 0); }
void ui_srvfiles_test_close(void) { F.open = false; }
bool ui_srvfiles_test_dialog_open(void) { return F.dlg_open; }
