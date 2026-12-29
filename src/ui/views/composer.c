/* The composer: the message box with attached files and @ file mentions,
 * then the agent and its config options (mode, model, ...) as pickers.
 * The agent can change until the first message. */
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include <ykit/composer.h>
#include "base/util.h"   /* (strncasecmp under MSVC) */
#include "text/fuzzy.h"
#include "client/res.h"
#include "proto/link.h"
#include "ui/look/brandicons.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define MENTION_MAX 8

/* ---- attachments ---- */

#define ATTACH_MAX 16   /* a message's files; one more (dropped, picked, pasted) is refused with a note */
#define QUOTES_MAX 8    /* a message's quotes; one more is refused with a note */
#define INSERT_MAX 256  /* placeholders waiting to go in at the caret (16 of "[Image 99] "); past it the picture comes without one */

static bool picture_file(const char *path);

/* A picture gets a number and its placeholder ("[Image 3]") in the text, at the caret: one piece there (cui's atoms), so the
 * message can say which picture it means; the same name goes just before the picture to the agent (the files JSON's
 * label). Taking the placeholder out of the text takes the picture away, and the chip's x takes the placeholder with it.
 * Numbers go on in the thread (not reused while it runs), so an earlier message's [Image 1] stays its own. */
static void attach_tok(ui_thread *t, const char *path, const char *tok) {
    for (int i = 0; i < t->nattach; i++) if (!strcmp(t->attach[i], path)) return;
    if (t->nattach >= ATTACH_MAX) { yb_replace(&M.toast_text, TR(composer_attach_full)); M.toast_tone = 2; return; }
    t->attach = realloc(t->attach, sizeof(char *) * (size_t)(t->nattach + 1));
    t->attach_tok = realloc(t->attach_tok, sizeof(char *) * (size_t)(t->nattach + 1));
    if (!t->attach || !t->attach_tok) abort();
    t->attach_tok[t->nattach] = tok ? yb_strdup(tok) : NULL;
    t->attach[t->nattach++] = yb_strdup(path);
}

static void attach(ui_thread *t, const char *path) {
    for (int i = 0; i < t->nattach; i++) if (!strcmp(t->attach[i], path)) return;
    if (!picture_file(path) || t->nattach >= ATTACH_MAX) { attach_tok(t, path, NULL); return; }
    if (!t->attach_next)   /* the first in this run: past the numbers its loaded messages used */
        for (int k = 0; k < t->nitems; k++) {
            const char *in = t->items[k].kind == IT_USER ? t->items[k].input : NULL;
            for (const char *l = in ? strstr(in, "\"label\"") : NULL; l; l = strstr(l + 7, "\"label\"")) {
                const char *dig = l + 7 + strcspn(l + 7, "0123456789\"}");
                if (*dig >= '0' && *dig <= '9' && atoi(dig) > t->attach_next) t->attach_next = atoi(dig);
            }
        }
    char tok[48];
    TRF(tok, sizeof tok, composer_image_token, TN("n", ++t->attach_next));
    size_t have = t->insert ? strlen(t->insert) : 0;
    if (have + strlen(tok) + 2 > INSERT_MAX) { attach_tok(t, path, NULL); return; }
    attach_tok(t, path, tok);
    char *ins = yb_printf("%s%s%s", t->insert ? t->insert : "", have ? " " : "", tok);
    free(t->insert);
    t->insert = ins;
}

/* a message's files back in the composer (edit it again): a picture's label is its placeholder, in the text already */
/* a file chosen to attach (ui_pick): its thread, or its project's draft, as it is now */
static void attach_picked(const char *path, int64_t thread, int64_t draft_project) {
    ui_thread *t = draft_project ? model_draft(draft_project, false) : model_thread(thread);
    if (t) attach(t, path);
}

void ui_composer_attach_json(ui_thread *t, const char *files_json) {
    yyjson_doc *d = files_json ? yyjson_read(files_json, strlen(files_json), 0) : NULL;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        const char *path = yyjson_is_str(x) ? yyjson_get_str(x) : yyjson_is_obj(x) ? yyjson_get_str(yyjson_obj_get(x, "path")) : NULL;
        const char *label = yyjson_is_obj(x) ? yyjson_get_str(yyjson_obj_get(x, "label")) : NULL;
        if (!path) continue;
        if (label && strstr(ui_draft(t), label)) {
            attach_tok(t, path, label);
            const char *dig = label + strcspn(label, "0123456789");
            if (atoi(dig) > t->attach_next) t->attach_next = atoi(dig);
        } else attach_tok(t, path, NULL);
    }
    yyjson_doc_free(d);
}

static void detach(ui_thread *t, int i) {
    if (i < 0 || i >= t->nattach) return;
    free(t->attach[i]);
    free(t->attach_tok[i]);
    memmove(&t->attach[i], &t->attach[i + 1], sizeof(char *) * (size_t)(t->nattach - i - 1));
    memmove(&t->attach_tok[i], &t->attach_tok[i + 1], sizeof(char *) * (size_t)(t->nattach - i - 1));
    t->nattach--;
}

static void detach_all(ui_thread *t) {
    while (t->nattach) detach(t, 0);
    free(t->insert);
    t->insert = NULL;
}

/* the chip's x: its placeholder out of the text too (and one space beside it) */
static void remove_attachment(ui_thread *t, int i) {
    if (i < 0 || i >= t->nattach) return;
    char *d = ui_draft(t), *at = t->attach_tok[i] ? strstr(d, t->attach_tok[i]) : NULL;
    if (at) {
        size_t n = strlen(t->attach_tok[i]);
        if (at[n] == ' ') n++;
        else if (at > d && at[-1] == ' ') { at--; n++; }
        memmove(at, at + n, strlen(at + n) + 1);
    }
    detach(t, i);
}

/* the text edited: a picture whose placeholder is gone is taken away */
static void drop_untold(ui_thread *t) {
    for (int i = t->nattach - 1; i >= 0; i--)
        if (t->attach_tok[i] && !strstr(ui_draft(t), t->attach_tok[i])) detach(t, i);
}

char *ui_composer_files_json(const ui_thread *t) {
    if (!t->nattach) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < t->nattach; i++) {
        if (!t->attach_tok[i]) { yyjson_mut_arr_add_strcpy(d, arr, t->attach[i]); continue; }
        yyjson_mut_val *o = yyjson_mut_obj(d);   /* a picture: its placeholder goes with it */
        yyjson_mut_obj_add_strcpy(d, o, "path", t->attach[i]);
        yyjson_mut_obj_add_strcpy(d, o, "label", t->attach_tok[i]);
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

/* ---- quotes (t3code's "Cite"): a passage selected in the conversation, a chip over the text (where it is from, its first
 * words; the whole as its tip, a click goes to it), sent before the message as a header line and "> " lines ---- */
void ui_composer_add_quote(ui_thread *t, const char *text, int seq, int turn) {
    if (!text || !*text) return;
    if (t->nquotes >= QUOTES_MAX) { yb_replace(&M.toast_text, TR(composer_quotes_full)); M.toast_tone = 2; return; }
    t->quotes = realloc(t->quotes, sizeof *t->quotes * (size_t)(t->nquotes + 1));
    if (!t->quotes) abort();
    t->quotes[t->nquotes++] = (ui_quote){ yb_strdup(text), seq, turn };
    t->want_focus = true;
}

static void unquote(ui_thread *t, int i) {
    if (i < 0 || i >= t->nquotes) return;
    free(t->quotes[i].text);
    memmove(&t->quotes[i], &t->quotes[i + 1], sizeof *t->quotes * (size_t)(t->nquotes - i - 1));
    t->nquotes--;
}

static void unquote_all(ui_thread *t) { while (t->nquotes) unquote(t, 0); }

/* what goes to the agent: each quote (its header, its lines as "> "), a blank line, then the text */
char *ui_composer_outgoing(ui_thread *t) {
    if (!t->nquotes) return yb_strdup(ui_draft(t));
    yb_buf b = { 0 };
    for (int q = 0; q < t->nquotes; q++) {
        char head[96];
        TRF(head, sizeof head, composer_quote_header, TN("n", t->quotes[q].turn));
        yb_buf_puts(&b, head);
        yb_buf_puts(&b, "\n");
        for (const char *p = t->quotes[q].text; *p;) {
            size_t n = strcspn(p, "\n");
            yb_buf_puts(&b, "> ");
            yb_buf_append(&b, p, n);
            yb_buf_puts(&b, "\n");
            p += n;
            if (*p == '\n') p++;
        }
        yb_buf_puts(&b, "\n");
    }
    yb_buf_puts(&b, ui_draft(t));
    return yb_buf_take(&b);
}

void ui_composer_sent(ui_thread *t) { detach_all(t); unquote_all(t); }   /* the draft's message went (actions.c's first message too) */

/* ---- pasted pictures and files (research/ycode-对话页优化设计.html 10) ----
 * Paste in the text (CUI_COMPOSER_PASTE): files copied in a file manager are attached by path, as
 * dropped ones; a picture's PNG goes to the core (the UI writes no file, R1), which keeps it in the
 * data folder and answers with its path (EV_ATTACHED), attached then to the composer that asked:
 * its thread, or for a draft its project's. The clipboard's text goes in as always. */
#define PASTES 8   /* pictures on their way at once; past them the oldest's answer is not waited for */
static struct { int seq; int64_t thread, project; } pastes[PASTES];
static int npastes, paste_seq;

static void paste_png(ui_thread *t, unsigned char *png, size_t n);
static void attach_local(ui_thread *t, const char *path);
static void paste_raw(ui_thread *t, unsigned char *raw, size_t n, int format);

static void paste(ui_thread *t) {
    char *files = cui_app_clipboard_files(NULL);
    if (files) {
        for (char *line = files, *end; *line; line = end + 1) {
            if (!(end = strchr(line, '\n'))) break;
            *end = 0;
            if (*line) attach_local(t, line);
        }
        free(files);
        return;
    }
    size_t n = 0;
    int format = 0;   /* U19: read here (the clipboard is the UI thread's), made PNG on the paste's thread */
    unsigned char *raw = cui_app_clipboard_image_raw(NULL, YC_ATTACH_MAX, &n, &format);   /* NULL: none, or over the ceiling */
    if (raw) paste_raw(t, raw, n, format);
}

static void paste_png(ui_thread *t, unsigned char *png, size_t n) { paste_raw(t, png, n, CUI_CLIP_PNG); }

/* self test: a picture pasted as from the clipboard (png: malloc'd, handed over) */
void ui_composer_test_paste_png(ui_thread *t, unsigned char *png, size_t n) { paste_png(t, png, n); }
void ui_composer_test_paste_raw(ui_thread *t, unsigned char *raw, size_t n, int format) { paste_raw(t, raw, n, format); }

static void paste_raw(ui_thread *t, unsigned char *raw, size_t n, int format) {
    if (npastes == PASTES) { memmove(&pastes[0], &pastes[1], sizeof pastes[0] * (PASTES - 1)); npastes--; }
    pastes[npastes].seq = ++paste_seq;
    pastes[npastes].thread = t->id;
    pastes[npastes++].project = t->project;
    /* the thumbnail and the bytes to the core when it is PNG (ui_paste_drain, look/thumbs.c) */
    if (!ui_paste_submit(paste_seq, t->id, t->project, raw, n, format)) ui_paste_failed(paste_seq);
}

/* a paste that could not be made PNG (or too many at once): no longer waited for, said */
void ui_paste_failed(int seq) {
    int k = 0;
    while (k < npastes && pastes[k].seq != seq) k++;
    if (k < npastes) { memmove(&pastes[k], &pastes[k + 1], sizeof pastes[0] * (size_t)(npastes - k - 1)); npastes--; }
    yb_replace(&M.toast_text, TR(composer_paste_failed));
    M.toast_tone = 2;
}

/* Text pasted from YC_PASTE_ATTACH long: out of the message (where it went, in part: the draft is 16 KB) and to
 * the core as a .txt beside the pictures, attached like them; the agent reads the file. */
static char paste_before[UI_DRAFT_CAP];
static bool paste_big;

static void paste_text(ui_thread *t, const char *text, size_t n) {
    if (npastes == PASTES) { memmove(&pastes[0], &pastes[1], sizeof pastes[0] * (PASTES - 1)); npastes--; }
    pastes[npastes].seq = ++paste_seq;
    pastes[npastes].thread = t->id;
    pastes[npastes++].project = t->project;
    char *copy = malloc(n);
    if (!copy) return;
    memcpy(copy, text, n);
    yc_msg *m = yc_msg_new(CMD_ATTACH_IMAGE);
    m->project = t->project; m->thread = t->id; m->seq = paste_seq; m->i1 = 1;
    m->blob = copy; m->nblob = n;
    yc_core_send(m);
}

/* before the composer: Cmd+V with long text on the clipboard, the draft as it was kept (put back after) */
static void paste_check(cui_ctx *ui, ui_thread *t) {
    paste_big = false;
    if (!cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_V)) return;
    const char *clip = cui_get_clipboard_text(ui);
    if (!clip || strlen(clip) < YC_PASTE_ATTACH) return;
    memcpy(paste_before, ui_draft(t), sizeof paste_before);
    paste_big = true;
}

static bool test_big_paste;
void ui_composer_test_paste_text(ui_thread *t, const char *text) { paste_text(t, text, strlen(text)); test_big_paste = true; }
bool ui_composer_test_pasted_big(void) { bool b = test_big_paste; test_big_paste = false; return b; }

void ui_composer_attached(int64_t thread, int64_t project, int seq, const char *path, const char *error) {
    int k = 0;
    while (k < npastes && pastes[k].seq != seq) k++;
    if (k == npastes) return;   /* not this window's, or given up on */
    memmove(&pastes[k], &pastes[k + 1], sizeof pastes[0] * (size_t)(npastes - k - 1));
    npastes--;
    if (!path) { if (error) { yb_replace(&M.toast_text, error); M.toast_tone = 2; } return; }
    ui_thumb_named(seq, path);
    ui_thread *t = thread > 0 ? model_thread(thread) : model_draft(project, false);
    if (t) attach(t, path);
}

/* a file of this computer's for the message: by its path here; in a remote environment (whose core cannot see this
 * computer's files) its bytes go to that core's attachments folder (read on the paste's thread, at most
 * YC_ATTACH_MAX), attached by the path there when it answers (EV_ATTACHED), as a pasted picture */
static void attach_local(ui_thread *t, const char *path) {
    if (!M.env[0]) { attach(t, path); return; }
    if (npastes == PASTES) { memmove(&pastes[0], &pastes[1], sizeof pastes[0] * (PASTES - 1)); npastes--; }
    pastes[npastes].seq = ++paste_seq;
    pastes[npastes].thread = t->id;
    pastes[npastes++].project = t->project;
    if (!ui_upload_submit(paste_seq, t->id, t->project, path)) ui_upload_failed(paste_seq, false);
}

void ui_upload_failed(int seq, bool too_large) {
    ui_paste_failed(seq);
    yb_replace(&M.toast_text, too_large ? TR(composer_upload_too_large) : TR(composer_upload_failed));
}

static void take_dropped_files(cui_ctx *ui, ui_thread *t) {
    if (ui_srvfiles_shown()) return;   /* sent to the server whose files are shown (views/serverfiles.c) */
    if (ui_files_drop_here(ui)) return;   /* dropped on the file tree: copied into the folder there */
    int n = cui_dropped_file_count(ui);
    for (int i = 0; i < n; i++) attach_local(t, cui_dropped_file(ui, i));
}

void ui_composer_test_upload(ui_thread *t, const char *path) { attach_local(t, path); }   /* self test: as dropped */

/* ---- @ mentions ---- */

/* the "@query" being typed at the end of the draft, or NULL */
static char *mention_query(const char *draft, size_t *at) {
    size_t n = strlen(draft);
    size_t i = n;
    while (i > 0 && draft[i - 1] != '@' && draft[i - 1] != ' ' && draft[i - 1] != '\n') i--;
    if (i == 0 || draft[i - 1] != '@') return NULL;
    if (i >= 2 && draft[i - 2] != ' ' && draft[i - 2] != '\n') return NULL;   /* an e-mail address, not a mention */
    *at = i - 1;
    return yb_strdup(draft + i);
}

/* The @ and / lists float over the conversation, right above the composer and as wide as it (a popover by the
 * composer's rect of the last frame); they follow the draft: open while it has a query, closed when not. */
static cui_rect composer_rect;   /* the composer last frame */

static bool float_list(cui_ctx *ui, const char *id, bool shown) { return kit_float_list_begin(ui, id, shown, composer_rect); }

/* the @ list: the roles and agents first (J10), then the folder's files ranked as quick open ranks them (text/fuzzy.c);
 * rows of the tree's height, flush; ↑ ↓ to pick, Return to take it, Esc to put the list away until the query changes */
#define MENTION_WHO 48    /* bots, roles and agents listed before the files, a third of it each at most; past it typing narrows them */
#define MENTION_ROW KIT_TREE_ROW
#define MENTION_ROWS 10   /* rows the list is high; more scroll */
static struct { int64_t thread; int hits[MENTION_MAX], n, hl; char query[128], dismissed[160]; bool moved;
                char who_id[MENTION_WHO][48], who_name[MENTION_WHO][80], who_agent[MENTION_WHO][64]; char who_kind[MENTION_WHO]; int nwho; } MN;
enum { WHO_AGENT, WHO_ROLE, WHO_BOT };
static bool mention_seen;   /* self test: the picked row was in view last frame */

/* a role that can be given work: its agent here, or none of its own (the one asking's) */
static bool role_runs(const ui_role *r) {
    const ui_agent *a = r->agent[0] ? model_agent(r->agent) : NULL;
    return !r->agent[0] || (a && a->available);
}

/* J10: the bots, the roles and the agents whose name starts with the query, before the files */
static void mention_who(const char *q) {
    MN.nwho = 0;
    size_t nq = strlen(q);
    const ui_role *who;
    int n = ui_who(&who);
    for (int bots = 1; bots >= 0; bots--)
        for (int i = 0, k = 0; i < n && k < MENTION_WHO / 3; i++) {
            if (who[i].bot != (bots != 0) || !role_runs(&who[i]) || strncasecmp(who[i].name, q, nq)) continue;
            k++;
            yb_snprintf(MN.who_id[MN.nwho], sizeof MN.who_id[0], "%s", who[i].id);
            MN.who_kind[MN.nwho] = bots ? WHO_BOT : WHO_ROLE;
            yb_snprintf(MN.who_name[MN.nwho], sizeof MN.who_name[0], "%s", who[i].name);
            yb_snprintf(MN.who_agent[MN.nwho++], sizeof MN.who_agent[0], "%s", who[i].agent);
        }
    for (int i = 0; i < M.nagents && MN.nwho < MENTION_WHO; i++) {   /* (a bare "@" lists them too: they are picked here) */
        const ui_agent *a = &M.agents[i];
        if (!a->available || !a->name || strncasecmp(a->name, q, nq)) continue;
        yb_snprintf(MN.who_id[MN.nwho], sizeof MN.who_id[0], "%s", a->id);
        MN.who_kind[MN.nwho] = WHO_AGENT;
        yb_snprintf(MN.who_name[MN.nwho], sizeof MN.who_name[0], "%s", a->name);
        yb_snprintf(MN.who_agent[MN.nwho++], sizeof MN.who_agent[0], "%s", a->id);
    }
}

/* J10: the roles, bots and agents named in the text ("@Name" whole, as listed), ids a line each; NULL none */
char *ui_named_in(const char *text) {
    yb_buf b = { 0 };
    int k = 0;
    const ui_role *roles;
    int n = ui_who(&roles);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < (pass ? M.nagents : n) && k < 4; i++) {
            const char *name = pass ? M.agents[i].name : roles[i].name, *id = pass ? M.agents[i].id : roles[i].id;
            if (!name || !*name) continue;
            size_t nl = strlen(name);
            for (const char *p = text; (p = strchr(p, '@')); p++)
                if (!strncasecmp(p + 1, name, nl) && (!p[1 + nl] || strchr(" \t\n,.;:!?)", p[1 + nl]))) {
                    if (k++) yb_buf_puts(&b, "\n");
                    yb_buf_puts(&b, id);
                    break;
                }
        }
    char *s = b.len ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    return s;
}

/* the roles, bots and agents named in the text ("@Name" whole, as ui_named_in finds them), each as it is written there: the
 * composer's atoms (one piece to edit, drawn marked); the longest name where two start alike; at most cap */
#define MENTION_ATOMS 8
static int mention_atoms(const char *text, char out[][88], int cap) {
    int k = 0;
    const ui_role *roles;
    int nr = ui_who(&roles);
    for (const char *p = text; k < cap && (p = strchr(p, '@')); p++) {
        if (p > text && p[-1] != ' ' && p[-1] != '\n') continue;   /* an e-mail address */
        size_t best = 0;
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < (pass ? M.nagents : nr); i++) {
                const char *name = pass ? M.agents[i].name : roles[i].name;
                if (!name || !*name) continue;
                size_t nl = strlen(name);
                if (nl > best && nl < 86 && !strncasecmp(p + 1, name, nl) && (!p[1 + nl] || strchr(" \t\n,.;:!?)", p[1 + nl]))) best = nl;
            }
        if (!best) continue;
        yb_snprintf(out[k++], 88, "%.*s", (int)best + 1, p);
        p += best;
    }
    return k;
}

/* the folders whose files the @ list has: the thread's own, then with a project group's each member's (plan 26 step 3c), written
 * "<the member's name>/<path>" (the core gives the agent the member's folder in its place: group/grouptext.c). A hit is a
 * number over all of them, one folder's after the other's. This frame's: the indexes are the resources' */
typedef struct { const ui_paths *ix; char name[128]; const char *path; } mention_folder;   /* name "": the thread's own; path: of a member whose name another has too, written in full */
static mention_folder mention_in[1 + YC_GROUP_MEMBERS];
static int nmention_in;
#define MENTION_PATH 1200

static uint64_t mention_folders(const ui_thread *t) {   /* what they are now: a number that changes with them */
    uint64_t ver = 0, sig = (uint64_t)t->root;
    nmention_in = 0;
    mention_in[nmention_in++] = (mention_folder){ model_file_index(t->root, YC_PRIO_VISIBLE, &ver), "", NULL };
    sig = sig * 31 + ver;
    const ui_project *g = model_project(t->project);
    if (!g || !g->group || g->root != t->root) return sig;
    for (int i = 0; i < g->nmembers; i++) {
        const ui_project *p = model_project(g->members[i].id);
        if (!p || !p->name || !*p->name) continue;
        mention_folder *f = &mention_in[nmention_in];
        f->ix = model_file_index(p->root, YC_PRIO_VISIBLE, &ver);
        f->path = NULL;
        yb_snprintf(f->name, sizeof f->name, "%s", p->name);
        for (int k = 1; k < nmention_in; k++) if (!strcmp(mention_in[k].name, f->name)) f->path = p->path;   /* (the name alone means the first of them) */
        nmention_in++;
        sig = (sig * 31 + (uint64_t)p->root) * 31 + ver;
    }
    return sig;
}

/* a hit's folder; its path there in *path. NULL: past them */
static const mention_folder *mention_hit(int hit, const char **path) {
    for (int k = 0; k < nmention_in; k++) {
        const ui_paths *ix = mention_in[k].ix;
        if (!ix) continue;
        if (hit < ix->n) { *path = ix->p[hit]; return &mention_in[k]; }
        hit -= ix->n;
    }
    return NULL;
}

static void mention_shown(const mention_folder *f, const char *path, bool sent, char *out, size_t cap) {   /* sent: as it goes into the message */
    if (!f->name[0]) yb_snprintf(out, cap, "%s", path);
    else yb_snprintf(out, cap, "%s/%s", sent && f->path ? f->path : f->name, path);
}

#define MENTION_SLICE 0.0015   /* seconds of scoring a frame: a group's members, a huge repository go on in the next one */
#define MENTION_STEP 512       /* paths between two looks at the clock */

static bool mention_rank(uint64_t sig, const char *q) {   /* true: not all of them yet, again next frame */
    /* U4: ranked once for a query and the indexes (their versions), not every frame */
    static uint64_t ranked_sig;
    static char ranked_q[128];
    static int ranked_count = -1;   /* what it gave: the list emptied meanwhile (Esc, a pick) is ranked again */
    static long best[MENTION_MAX];
    static int k, i, from;          /* how far it is: the folder, its path, the paths before that folder */
    if (sig != ranked_sig || MN.n != ranked_count || strcmp(q, ranked_q)) {
        ranked_sig = sig;
        yb_snprintf(ranked_q, sizeof ranked_q, "%s", q);
        MN.n = k = i = from = 0;
    }
    char needle[256];
    size_t nq = yb_fuzzy_normalize(q, needle, sizeof needle);
    double t0 = yb_now();
    for (int done = 0; k < nmention_in; k++, i = 0) {
        const mention_folder *f = &mention_in[k];
        char full[MENTION_PATH];
        size_t head = f->name[0] ? strlen(f->name) + 1 : 0;
        if (head) { memcpy(full, f->name, head - 1); full[head - 1] = '/'; }
        for (; f->ix && i < f->ix->n; i++) {
            if (++done % MENTION_STEP == 0 && yb_now() - t0 > MENTION_SLICE) { ranked_count = MN.n; return true; }
            const char *p = f->ix->p[i];
            size_t len = strlen(p);
            if (head) {   /* (scored with its member's name before it: "api/ma" is main.c of api) */
                if (head + len >= sizeof full) continue;
                memcpy(full + head, p, len + 1);
                p = full;
            }
            long s = nq ? yb_fuzzy_score(needle, nq, p, NULL) : -(long)(head + len);   /* no query: the shortest paths */
            if (nq && s < 0) continue;
            if (MN.n == MENTION_MAX && s <= best[MENTION_MAX - 1]) continue;
            yb_topk_add(best, MN.hits, &MN.n, MENTION_MAX, s, from + i);
        }
        if (f->ix) from += f->ix->n;
    }
    ranked_count = MN.n;
    return false;
}

static void mention_take(ui_thread *t, size_t at, const char *path) {
    ui_draft(t)[at] = 0;
    yb_snprintf(ui_draft(t) + at, UI_DRAFT_CAP - at, "@%s ", path);
    t->caret_end = true;
    MN.n = 0;
}

/* a role's or an agent's row, as a file's (picker.c's ui_file_row): its mark where the file's icon is, the name with the
 * query's letters in the accent, "Bot", "Role" or "Agent" dim at the right */
typedef kit_mention_row who_paint;   /* (YKit's row: its brand an agent's id, the host's brand mark maps it) */


static bool mention_up;                 /* the list is this frame's, for Return */
static cui_rect who_rect1;              /* self test: the second role or agent row last frame */
static size_t mention_at;

static void mention_menu(cui_ctx *ui, ui_thread *t) {
    size_t at = 0;
    char *q = mention_query(ui_draft(t), &at);
    bool on = q && strcmp(MN.dismissed, ui_draft(t));
    mention_up = false;
    if (!on) { MN.n = MN.nwho = 0; float_list(ui, "mention-list", false); free(q); return; }   /* (both: a stale who took Return) */
    uint64_t sig = mention_folders(t);   /* the folder's files, while @ is typed */
    if (MN.thread != t->id || strcmp(MN.query, q)) { MN.thread = t->id; MN.hl = 0; MN.moved = true; yb_snprintf(MN.query, sizeof MN.query, "%s", q); }
    if (mention_rank(sig, q)) cui_request_wakeup(ui, 0);
    mention_who(q);
    mention_up = true;
    mention_at = at;
    int all = MN.nwho + MN.n;   /* (hl over both: the roles and agents, then the files) */
    if (all) {
        if (cui_key_pressed(ui, CUI_KEY_DOWN)) { MN.hl = (MN.hl + 1) % all; MN.moved = true; }
        if (cui_key_pressed(ui, CUI_KEY_UP)) { MN.hl = (MN.hl + all - 1) % all; MN.moved = true; }
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) { yb_snprintf(MN.dismissed, sizeof MN.dismissed, "%s", ui_draft(t)); MN.n = MN.nwho = 0; all = 0; }
        if (MN.hl >= all) MN.hl = all ? all - 1 : 0;
    }
    int rows = all < MENTION_ROWS ? all : MENTION_ROWS;
    if (float_list(ui, "mention-list", all > 0)) {
        if (MN.moved) { kit_reveal_row(ui, "mention-scroll", MN.hl, MENTION_ROW, (float)rows * MENTION_ROW); MN.moved = false; }
        cui_scroll(ui, .id = "mention-scroll", .width = CUI_FILL, .height = CUI_PX((float)rows * MENTION_ROW)) {
            for (int k = 0; k < MN.nwho; k++) {
                cui_push_id_int(ui, 900 + k);
                who_paint w;
                memset(&w, 0, sizeof w);
                yb_snprintf(w.name, sizeof w.name, "%s", MN.who_name[k]);
                yb_snprintf(w.tag, sizeof w.tag, "%s", MN.who_kind[k] == WHO_BOT ? TR(composer_bot) : MN.who_kind[k] == WHO_ROLE ? TR(composer_role) : TR(common_agent));
                w.marked = strlen(q) < strlen(w.name) ? strlen(q) : strlen(w.name);   /* (the query is the name's start) */
                const ui_role *wr = MN.who_kind[k] ? ui_role_find(MN.who_id[k]) : NULL;   /* a role, a bot: its avatar (J1) */
                if (wr) ui_role_kit_avatar(wr, &w.av);
                yb_snprintf(w.brand, sizeof w.brand, "%s", MN.who_agent[k]);   /* (its mark: the host maps the id, model_agent_brand) */
                w.hl = k == MN.hl;
                w.hovered = kit_hovering(ui, "who-row");
                cui_canvas_result wr_ = kit_painted(ui, "who-row", CUI_FILL, CUI_PX(MENTION_ROW), kit_mention_row_paint, &w, sizeof w);
                if (k == 1) who_rect1 = wr_.rect;   /* (self test: where to click) */
                if (wr_.clicked) mention_take(t, at, MN.who_name[k]);
                if (w.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                cui_pop_id(ui);
            }
            for (int k = 0; k < MN.n; k++) {
                const char *p = NULL;
                const mention_folder *f = mention_hit(MN.hits[k], &p);
                if (!f) continue;
                char shown[MENTION_PATH];
                mention_shown(f, p, false, shown, sizeof shown);
                cui_push_id_int(ui, k);
                if (ui_file_row(ui, shown, q, k + MN.nwho == MN.hl)) { mention_shown(f, p, true, shown, sizeof shown); mention_take(t, at, shown); }
                cui_pop_id(ui);
            }
        }
        cui_scroll_info si = cui_scroll_get(ui, "mention-scroll");
        mention_seen = (float)MN.hl * MENTION_ROW >= si.y - 1 && (float)(MN.hl + 1) * MENTION_ROW <= si.y + si.view_h + 1;
        kit_popover_end(ui);
    }
    free(q);
}

/* Return while the @ list is up: the picked file in the draft (not sent) */
static bool mention_accept(ui_thread *t) {
    /* only while an "@query" still ends the draft where the list was made for: the list closed (a space typed after
     * "@Name"), what it held is stale and Return sends; taking it cut the message back to "@Name " */
    size_t at = 0;
    char *q = mention_query(ui_draft(t), &at);
    bool typing = q != NULL;
    if (typing && mention_up) mention_rank(mention_folders(t), q);   /* (the indexes may be others since the list was made: the last frame's may be freed) */
    free(q);
    if (!typing || at != mention_at) { MN.n = MN.nwho = 0; return false; }
    if (MN.hl >= 0 && MN.hl < MN.nwho) { mention_take(t, mention_at, MN.who_name[MN.hl]); MN.nwho = 0; return true; }   /* J10 */
    int f = MN.hl - MN.nwho;
    const char *p = NULL;
    const mention_folder *in = MN.n && mention_up && f >= 0 && f < MN.n ? mention_hit(MN.hits[f], &p) : NULL;
    if (!in) return false;
    char full[MENTION_PATH];
    mention_shown(in, p, true, full, sizeof full);
    mention_take(t, mention_at, full);
    return true;
}

/* CMD_PROMPT with J10's names (s3: the roles named, a line each) */
static void prompt_cmd(ui_thread *t, const char *text, const char *files, bool steer) {
    yc_msg *m = yc_msg_new(CMD_PROMPT);
    m->thread = t->id;
    m->s1 = ui_composer_outgoing(t);   /* (text is the draft; its quotes go before it) */
    m->s2 = files ? yb_strdup(files) : NULL;
    m->s3 = ui_named_in(text);
    m->i1 = steer ? 1 : 0;
    yc_core_send(m);
}

/* ---- pickers: in the composer's bottom row, compact chips (kit_chip) opening their menus ---- */

/* a chip and its menu above it; true while the menu is built (end it with kit_menu_end) */
#define chip_menu kit_chip_menu_begin

static bool test_agent_menu;   /* self test: the agent menu (a started thread's "hand it to") opened */
void ui_composer_test_agent_menu(void) { test_agent_menu = true; }

/* batch 8: the roles whose agent is here, under the agents (pick: draft its executor; started, "role:<id>" next) */
static int role_items(cui_ctx *ui, ui_thread *t, bool draft) {
    const ui_role *roles;
    int n = ui_roles(&roles), shown = 0;
    for (int i = 0; i < n; i++) {
        const ui_agent *a = roles[i].agent[0] ? model_agent(roles[i].agent) : NULL;   /* (NULL: none of its own, the draft's or thread's goes on) */
        if (!role_runs(&roles[i])) continue;
        if (!shown++) kit_menu_label(ui, TR(composer_roles));
        cui_push_id_int(ui, 5000 + i);
        bool on = t->role && !strcmp(t->role, roles[i].id);
        kit_avatar av;
        ui_role_kit_avatar(&roles[i], &av);
        if (kit_menu_item(ui, roles[i].name, .brand = a ? a->id : NULL, .avatar = &av, .checked = draft && on, .shortcut = a ? a->name : NULL)) {
            if (draft) { yb_replace(&t->role, roles[i].id); if (a) yb_replace(&t->agent, a->id); }
            else {
                char who[48];
                yb_snprintf(who, sizeof who, "role:%s", roles[i].id);
                ui_cmd(CMD_SET_AGENT, 0, t->id, who, NULL, 0, 0);
            }
        }
        cui_pop_id(ui);
    }
    return shown;
}

/* a draft's: the bots. One picked is not who runs this conversation (BT10: a bot works at its own place): a new one with it is
 * opened there, what was typed here moved over */
static int bot_items(cui_ctx *ui, ui_thread *t) {
    int shown = 0;
    for (int i = 0; ui_bots_on() && i < M.nbots; i++) {
        const ui_bot *b = &M.bots[i];
        if (b->project <= 0 || !model_project(b->project)) continue;
        if (!shown++) kit_menu_label(ui, TR(composer_bots));
        const ui_role *r = b->role ? ui_role_find(b->role) : NULL;
        kit_avatar av = { 0 };
        if (r) ui_role_kit_avatar(r, &av);
        cui_push_id_int(ui, 6000 + i);
        if (kit_menu_item(ui, b->name ? b->name : "", .avatar = r ? &av : NULL, .shortcut = TR(composer_bot_goes))) {
            ui_bot_ask(b->id, ui_draft(t));
            ui_draft(t)[0] = 0;
        }
        cui_pop_id(ui);
    }
    return shown;
}

/* P5b, a thread of a bot's home: the bot on an agent. Following the bot's (its default, changed with it) or one picked
 * for this thread only (kept when the bot's changes); started: from its next message (G20), still the bot */
/* a narrow conversation (beside a panel in a small window: chat.c's last width): its chips say less, so that all of them and the
 * send button stay in it: the agent only its mark (its name in the tip and the menu), "answered by YCode" in the tip */
#define TIGHT_BELOW 480.0f
#define SNUG_BELOW 640.0f      /* its worktree's branch cut to SNUG_TREE bytes; tight, one that does an item of the list has none (ycode sees to that worktree, and the status bar names it) */
#define SNUG_TREE 12
static bool tight(const ui_thread *t) { return t->view_w > 0 && t->view_w < TIGHT_BELOW; }

static void bot_agent_picker(cui_ctx *ui, ui_thread *t, const ui_bot *b, bool started) {
    const char *dflt = b && b->agent ? b->agent : t->agent;
    if (t->is_draft && !t->draft_agent_own && dflt && (!t->agent || strcmp(t->agent, dflt))) yb_replace(&t->agent, dflt);   /* (the bot's changed) */
    const ui_role *next_role = t->agent_next ? ui_role_find(t->agent_next) : NULL;
    const char *on = t->agent_next ? (next_role ? next_role->agent : t->agent_next) : t->agent;   /* what it runs on from now */
    const ui_agent *a = on ? model_agent(on) : NULL, *d = dflt ? model_agent(dflt) : NULL;
    bool own = on && dflt && strcmp(on, dflt);
    const char *label = a ? a->name : TR(common_no_agent);
    const char *shown_label = tight(t) && on && ui_brand_known(on) ? NULL : label;
    if (started && (ui_thread_busy(t) || t->parent) && !t->agent_next) { kit_chip(ui, "agent-shown", .label = shown_label, .brand = on, .inert = true, .tip = shown_label ? NULL : label); return; }
    char tip[200] = "";
    if (!shown_label) yb_snprintf(tip, sizeof tip, "%s", label);
    if (own) TRF(tip, sizeof tip, composer_bot_agent_own, TS("agent", label));
    if (test_agent_menu) { cui_popover_open(ui, "agent-bot-menu"); test_agent_menu = false; }
    if (chip_menu(ui, "agent-bot", &(kit_chip_opts){ .label = shown_label, .brand = on, .chevron = true, .tip = tip[0] ? tip : NULL }, 260, NULL)) {
        kit_menu_label(ui, TR(composer_bot_agent_title));
        char follow[160];
        TRF(follow, sizeof follow, composer_bot_agent_follow, TS("agent", d ? d->name : "?"));
        if (kit_menu_item(ui, follow, .brand = dflt, .checked = !own) && own) {
            if (t->is_draft) { t->draft_agent_own = false; yb_replace(&t->agent, dflt); }
            else if (b && b->role) { char who[48]; yb_snprintf(who, sizeof who, "role:%s", b->role); ui_cmd(CMD_SET_AGENT, 0, t->id, who, NULL, 0, 0); }
        }
        for (int i = 0; i < M.nagents; i++) {
            if (!M.agents[i].available || (dflt && !strcmp(M.agents[i].id, dflt))) continue;
            cui_push_id_int(ui, i);
            bool here = on && !strcmp(on, M.agents[i].id);
            if (kit_menu_item(ui, M.agents[i].name, .brand = M.agents[i].id, .checked = here, .shortcut = M.agents[i].detail) && !here) {
                if (t->is_draft) { t->draft_agent_own = true; yb_replace(&t->agent, M.agents[i].id); }
                else ui_cmd(CMD_SET_AGENT, 0, t->id, M.agents[i].id, NULL, 0, 0);   /* (the core keeps it the bot: who_in) */
            }
            cui_pop_id(ui);
        }
        kit_menu_end(ui);
    }
}

/* the agent: its mark and name in one chip; a thread keeps its agent, so there it is only shown */
static void agent_picker(cui_ctx *ui, ui_thread *t) {
    bool started = t->turn_count > 0;   /* the core's count: its items may not be here yet */
    for (int i = 0; i < t->nitems && !started; i++) started = t->items[i].kind == IT_USER;
    const ui_agent *cur = t->agent ? model_agent(t->agent) : NULL;
    const char *label = cur ? cur->name : TR(common_no_agent);
    const ui_role *as = t->role ? ui_role_find(t->role) : NULL;   /* batch 8: running as a role: its name */
    if (as && cur) label = as->name;
    const ui_res *catalog = ui_res_peek(ui_rkey(RK_AGENTS, 0));
    if (!cur && (!catalog || catalog->state == RS_IDLE || catalog->state == RS_LOADING)) {   /* the catalog not here yet: a placeholder, not "No agent" */
        static double since;
        if (!since) since = cui_time(ui);
        kit_skeleton_box(ui, "agent-wait", CUI_PX(84), CUI_PX(22), KIT_SKELETON_TEXT, 22, KIT_AT_ONCE(since));
        return;
    }
    const ui_project *bot_home = model_project(t->project);
    if (cur && bot_home && bot_home->bot) { bot_agent_picker(ui, t, model_bot(bot_home->bot), started); return; }
    if (started) {   /* it has talked: another agent takes it over (the conversation handed to it, core/agent/handoff.c) */
        const ui_role *next_role = t->agent_next ? ui_role_find(t->agent_next) : NULL;   /* ("role:<id>") */
        const ui_agent *next = t->agent_next ? model_agent(!next_role ? t->agent_next : next_role->agent[0] ? next_role->agent : t->agent) : NULL;   /* G20: chosen, from the next message on */
        if (next) { label = next_role ? next_role->name : next->name; }
        bool busy = ui_thread_busy(t) || t->parent;
        const char *brand = next ? next->id : t->agent;
        const bool marked = tight(t) && !as && !next_role && brand && ui_brand_known(brand);   /* (a role's name is not its agent's mark) */
        if (busy && !next) { kit_chip(ui, "agent-shown", .label = marked ? NULL : label, .brand = t->agent, .inert = true, .tip = marked ? label : NULL); return; }
        if (test_agent_menu) { cui_popover_open(ui, "agent-switch-menu"); test_agent_menu = false; }
        if (chip_menu(ui, "agent-switch", &(kit_chip_opts){ .label = marked ? NULL : label, .brand = brand, .chevron = true, .tip = marked ? label : TR(composer_switch_tip) }, 260, NULL)) {
            kit_menu_label(ui, TR(composer_switch_to));
            int shown = 0;
            if (next && cur && kit_menu_item(ui, as ? as->name : cur->name, .brand = cur->id, .shortcut = TR(composer_switch_keep))) {   /* undone: its own agent goes on */
                char who[48];
                if (as) yb_snprintf(who, sizeof who, "role:%s", as->id);
                ui_cmd(CMD_SET_AGENT, 0, t->id, as ? who : cur->id, NULL, 0, 0);
            }
            for (int i = 0; i < M.nagents; i++) {
                if (!M.agents[i].available || (cur == &M.agents[i] && !as) || (next == &M.agents[i] && !next_role)) continue;
                shown++;
                cui_push_id_int(ui, i);
                if (kit_menu_item(ui, M.agents[i].name, .brand = M.agents[i].id, .shortcut = M.agents[i].detail)) ui_cmd(CMD_SET_AGENT, 0, t->id, M.agents[i].id, NULL, 0, 0);
                cui_pop_id(ui);
            }
            shown += role_items(ui, t, false);
            if (!shown) kit_menu_item(ui, TR(composer_no_agent_found), .disabled = true);
            kit_menu_end(ui);
        }
        return;
    }
    if (test_agent_menu) { cui_popover_open(ui, "agent-picker-menu"); test_agent_menu = false; }
    const bool marked = tight(t) && !as && cur && ui_brand_known(cur->id);
    if (chip_menu(ui, "agent-picker", &(kit_chip_opts){ .label = marked ? NULL : label, .brand = t->agent, .chevron = true, .tip = marked ? label : NULL }, 240, NULL)) {
        kit_menu_label(ui, TR(common_agent));
        int shown = 0;
        for (int i = 0; i < M.nagents; i++) {
            if (!M.agents[i].available) continue;
            shown++;
            cui_push_id_int(ui, i);
            if (kit_menu_item(ui, M.agents[i].name, .brand = M.agents[i].id, .checked = cur == &M.agents[i] && !as, .shortcut = M.agents[i].detail))
            {
                if (t->is_draft) { yb_replace(&t->agent, M.agents[i].id); free(t->role); t->role = NULL; }   /* a draft's: the thread is made with it */
                else ui_cmd(CMD_SET_AGENT, 0, t->id, M.agents[i].id, NULL, 0, 0);
            }
            cui_pop_id(ui);
        }
        shown += role_items(ui, t, t->is_draft);
        if (t->is_draft) shown += bot_items(ui, t);
        if (!shown) kit_menu_item(ui, TR(composer_no_agent_found), .disabled = true);
        kit_menu_end(ui);
    }
}

static char model_label[160];   /* self test: the model and level chips' labels as last built */
const char *ui_composer_test_model_label(void) { return model_label; }

static ui_config *config_of(ui_thread *t, const char *category) {
    for (int c = 0; c < t->nconfigs; c++)
        if (t->configs[c].category && !strcmp(t->configs[c].category, category) && t->configs[c].nchoices) return &t->configs[c];
    return NULL;
}

static const char *choice_name(const ui_config *cf, int k) {   /* the drivers' names are ids */
    return yc_tr_core_rot(k >= 0 && k < cf->nchoices && cf->names[k] ? cf->names[k] : cf->name ? cf->name : "");
}

/* one choice picked: the read model at once (the driver's answer confirms it), the core told; with no
 * session (an old thread after a restart) the core keeps it for the session's start */
static void pick(ui_thread *t, ui_config *cf, int k) {
    if (k == cf->selected || k < 0 || k >= cf->nchoices) return;
    cf->selected = k;
    yb_replace(&cf->current, cf->choices[k].value);
    if (t->is_draft) return;   /* no thread: it goes with the first message */
    ui_cmd(CMD_SET_CONFIG, 0, t->id, cf->id, cf->choices[k].value, 0, 0);
}

/* With no session's options (a draft, a thread whose agent has not run since the start, or one switching to another
 * agent with its next message): the agent's options as the core works them out (RK_AGENTOPTS "agent \t model", id
 * the thread: its catalog, the thread's choices, the person's last picks; catalog.c). The model in the key: another
 * model picked, its own levels come. */
static void cached_options(ui_thread *t) {
    const char *agent = t->agent;
    bool next = false;
    if (!t->is_draft && t->agent_next) {   /* G20: the next agent's options, chosen for its start */
        const ui_role *nr = ui_role_find(t->agent_next);
        const char *na = !nr ? t->agent_next : nr->agent[0] ? nr->agent : NULL;   /* (a role with none: this one goes on) */
        if (na && *na) { agent = na; next = true; }
    }
    if (!agent || (!t->is_draft && t->configs_live && !next)) return;
    bool other = !t->opts_agent || strcmp(t->opts_agent, agent);
    if (other && t->nconfigs) model_draft_configs(t, "[]");   /* another agent: its own options, not the last one's */
    if (other) { yb_replace(&t->opts_agent, agent); t->opts_ver = 0; }
    const ui_config *mc = other ? NULL : config_of(t, "model");
    char path[256];
    yb_snprintf(path, sizeof path, "%s%s%s", agent, mc && mc->current ? "\t" : "", mc && mc->current ? mc->current : "");
    const ui_project *home = t->is_draft ? model_project(t->project) : NULL;
    const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTOPTS, t->is_draft ? 0 : t->id, home && home->bot ? (int)home->bot : home && home->group ? YC_DRAFT_GROUP : 0, path }, YC_PRIO_VISIBLE);   /* (a bot's draft: its own mode) */
    bool other_key = !t->opts_path || strcmp(t->opts_path, path);   /* (another key's version is not this one's) */
    if (r && r->state == RS_READY && r->blob && (r->ver != t->opts_ver || other_key)) {
        model_draft_configs(t, r->blob);
        t->opts_ver = r->ver;
        yb_replace(&t->opts_path, path);
    }
    if (t->want_model && t->is_draft && r && r->state == RS_READY) {   /* a model of this agent picked with it: chosen now */
        for (int c = 0; c < t->nconfigs; c++) {
            ui_config *cf = &t->configs[c];
            if (!cf->category || strcmp(cf->category, "model")) continue;
            for (int k = 0; k < cf->nchoices; k++)
                if (cf->choices[k].value && !strcmp(cf->choices[k].value, t->want_model)) { cf->selected = k; yb_replace(&cf->current, cf->choices[k].value); }
        }
        free(t->want_model);
        t->want_model = NULL;
    }
}

static void choices_menu(ui_thread *t, ui_config *cf, cui_ctx *ui) {
    kit_menu_label(ui, cf->name ? yc_tr_core_rot(cf->name) : "");
    cui_push_id(ui, cf->id);
    for (int k = 0; k < cf->nchoices; k++) {
        cui_push_id_int(ui, k);
        if (kit_menu_item(ui, choice_name(cf, k), .checked = k == cf->selected)) pick(t, cf, k);
        cui_pop_id(ui);
    }
    cui_pop_id(ui);
}

/* case-insensitive: q in s */
static bool contains(const char *s, const char *q) {
    if (!q[0]) return true;
    for (; s && *s; s++) {
        size_t i = 0;
        while (q[i] && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)q[i])) i++;
        if (!q[i]) return true;
    }
    return false;
}

#define MODEL_ROWS 10       /* the model list's height in rows; more scroll */
#define MODEL_ENTRIES 8192  /* rows of the model list (its own, other agents' labels and models); more are left out */
#define MODEL_SEARCH_AT 7   /* models before the list has a search field */
#define MENU_ROW 24.0f      /* the menu look's row (look.c) */

/* the models: a search field when there are many, then the list, MODEL_ROWS high, scrolling */
static char model_query[64];
static struct { bool open, close; char query[64]; } test_models;   /* self test: the model menu opened with this typed, closed */
static bool open_level;   /* /effort: the level's menu opens */

void ui_composer_test_open_models(const char *query) {
    if (!query) { test_models.close = true; return; }
    test_models.open = true;
    yb_snprintf(test_models.query, sizeof test_models.query, "%s", query);
    yb_snprintf(model_query, sizeof model_query, "%s", query);   /* typed, when it is open already */
}

/* ---- the other agents' models (research/ycode-多账号与多供应商设计.html 5) ----
 * After the agent's own, each other agent (another account, provider, CLI) with models known: the ones its last session
 * reported, or a profile's own list (RK_AGENTOPTS, used while the menu is open). One picked switches the thread to that
 * agent with it: the conversation goes on there (core.c's switch_agent), the model in effect from its next start. */
#define OTHER_AGENTS 16   /* agents listed after the own; more are left out */
#define OTHER_MODELS 64   /* an agent's models listed; more are left out */
typedef struct { char *agent; uint64_t ver; int n; char *value[OTHER_MODELS], *name[OTHER_MODELS]; } other_models;
static other_models others[OTHER_AGENTS];
static int nothers;

static void other_clear(other_models *o) {
    for (int k = 0; k < o->n; k++) { free(o->value[k]); free(o->name[k]); }
    o->n = 0;
}

/* agent's models, decoded when its options' version changes; NULL none known yet */
static const other_models *other_of(const char *agent) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, (char *)agent }, YC_PRIO_VISIBLE);
    int i = 0;
    while (i < nothers && strcmp(others[i].agent, agent)) i++;
    if (i == nothers) {
        if (nothers == OTHER_AGENTS) return NULL;
        others[nothers].agent = yb_strdup(agent);
        others[nothers].ver = 0;
        nothers++;
    }
    other_models *o = &others[i];
    if (!r || r->state != RS_READY || !r->blob) return o->n ? o : NULL;
    if (r->ver == o->ver) return o->n ? o : NULL;
    o->ver = r->ver;
    other_clear(o);
    yyjson_doc *d = yyjson_read(r->blob, strlen(r->blob), 0);
    size_t i2, n2, j, m;
    yyjson_val *opt, *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i2, n2, opt) {
        const char *cat = yyjson_get_str(yyjson_obj_get(opt, "category"));
        if (!cat || strcmp(cat, "model")) continue;
        yyjson_arr_foreach(yyjson_obj_get(opt, "options"), j, m, x) {
            const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
            if (!v || o->n == OTHER_MODELS) continue;
            o->value[o->n] = yb_strdup(v);
            o->name[o->n] = yb_strdup(nm ? nm : v);
            o->n++;
        }
        break;
    }
    yyjson_doc_free(d);
    return o->n ? o : NULL;
}

/* one of another agent's models picked: the thread (a draft: its agent and model at once) switched to it */
static void pick_other(ui_thread *t, const char *agent, const char *model) {
    if (t->is_draft) {
        yb_replace(&t->agent, agent);
        yb_replace(&t->want_model, model);   /* chosen once that agent's options are here (cached_options) */
        return;
    }
    ui_cmd(CMD_SET_AGENT, 0, t->id, agent, model, 0, 0);
}

static void model_menu(cui_ctx *ui, ui_thread *t, ui_config *cf, bool opened) {
    char *query = model_query;
    if (opened) yb_snprintf(model_query, sizeof model_query, "%s", test_models.query);
    test_models.query[0] = 0;
    bool search = cf->nchoices >= MODEL_SEARCH_AT;
    kit_menu_label(ui, cf->name ? yc_tr_core_rot(cf->name) : "");
    if (search) {
        cui_box(ui, .width = CUI_FILL, .pad_left = 4, .pad_right = 4, .pad_bottom = 4) {
            kit_search_field(ui, "model-search", model_query, sizeof model_query, TR(composer_search_models), true, NULL);
        }
    }
    int n = 0, at = -1;
    for (int k = 0; k < cf->nchoices; k++)
        if (contains(choice_name(cf, k), query) || contains(cf->choices[k].value, query)) { if (k == cf->selected) at = n; n++; }
    /* the other agents with models known, and how many of theirs match */
    const other_models *oth[OTHER_AGENTS];
    const ui_agent *oth_agent[OTHER_AGENTS];
    int no = 0;
    bool can_switch = !t->parent && !ui_thread_busy(t);
    for (int i = 0; i < M.nagents && no < OTHER_AGENTS; i++) {
        const ui_agent *a = &M.agents[i];
        if (!a->available || (t->agent && !strcmp(a->id, t->agent))) continue;
        const other_models *o = other_of(a->id);
        if (!o) continue;
        int matched = 0;
        for (int k = 0; k < o->n; k++) matched += contains(o->name[k], query) || contains(o->value[k], query) || contains(a->name, query);
        if (!matched) continue;
        oth[no] = o;
        oth_agent[no++] = a;
        n += matched + 1;   /* its label a row too */
    }
    if (!n) { kit_menu_item(ui, TR(composer_no_models), .disabled = true); return; }
    /* one list of rows (its own models, then each other agent's label and models), only those in view built
     * (cui_virtual_list: a provider such as OpenRouter lists hundreds) */
    static struct { short g; int k; } rows_of[MODEL_ENTRIES];   /* g -1: its own model k; g >= 0: other agent g's label (k -1) or model k */
    int nr = 0;
    for (int k = 0; k < cf->nchoices && nr < MODEL_ENTRIES; k++)
        if (contains(choice_name(cf, k), query) || contains(cf->choices[k].value, query)) { rows_of[nr].g = -1; rows_of[nr++].k = k; }
    for (int g = 0; g < no && nr < MODEL_ENTRIES; g++) {
        rows_of[nr].g = (short)g; rows_of[nr++].k = -1;
        for (int k = 0; k < oth[g]->n && nr < MODEL_ENTRIES; k++)
            if (contains(oth[g]->name[k], query) || contains(oth[g]->value[k], query) || contains(oth_agent[g]->name, query)) { rows_of[nr].g = (short)g; rows_of[nr++].k = k; }
    }
    int rows = nr < MODEL_ROWS ? nr : MODEL_ROWS, first = 0, last = 0;
    if (opened && at >= rows) cui_scroll_jump(ui, "model-list", (float)(at - rows / 2) * MENU_ROW);   /* the current one in view */
    cui_push_id(ui, cf->id);
    kit_menu_keep_check_column(ui);   /* the checked one may be out of view: the labels stay where they are */
    cui_virtual_list(ui, "model-list", nr, MENU_ROW, CUI_PX((float)rows * MENU_ROW), &first, &last) {
        for (int r = first; r < last; r++) {
            int g = rows_of[r].g, k = rows_of[r].k;
            cui_push_id_int(ui, r);
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(MENU_ROW)) {
                if (g < 0) { if (kit_menu_item(ui, choice_name(cf, k), .checked = k == cf->selected)) pick(t, cf, k); }
                else if (k < 0) kit_menu_label(ui, oth_agent[g]->name);   /* the other agents': a label each, their models under it */
                else if (kit_menu_item(ui, oth[g]->name[k], .disabled = !can_switch)) pick_other(t, oth_agent[g]->id, oth[g]->value[k]);
            }
            cui_pop_id(ui);
        }
    }
    cui_pop_id(ui);
}

/* self test: one of another agent's models picked, as its menu item would */
void ui_composer_test_pick_other(ui_thread *t, const char *agent, const char *model) { pick_other(t, agent, model); }

/* self test: a choice made as its menu item or the bolt would */
void ui_composer_test_pick(ui_thread *t, const char *category, int k) {
    ui_config *cf = config_of(t, category);
    if (cf) pick(t, cf, k);
}

/* The agent's options, as it reports them (configOptions, research/ycode-对话页优化设计.html 2): the
 * mode and any other its own chip; the model and its thinking level a joined pair, each its own menu
 * ("GPT-6-Sol | 中"); the speed a bolt to switch on its faster tier (the agent's words on what that
 * costs in its tip). Only what the session (or the agent's last one) reported is shown. */
/* ---- batch 15 AA: "allowed by YCode", the thread's own (docs/design/agent/auto-approve.md) ----
 * In the mode chip's menu, a part of its own under the agent's modes (YCode answering, not one of the agent's modes); with
 * no mode chip a chip of its own with the same menu. Only for ACP agents: Claude and Codex have a mode that allows all of
 * their own, pi asks nothing. Switched on, confirmed once (unless the person said not to ask again) */
static struct { bool open, dont_ask; int64_t thread, project; } AUTO;

static bool auto_offered(const ui_thread *t) {
    const ui_agent *ag = model_agent(t->agent ? t->agent : ui_default_agent());
    return ag && ag->driver && !strcmp(ag->driver, "acp");
}

static void auto_set(ui_thread *t, bool on) {
    t->auto_approve = on;   /* (at once; the core's summary confirms it) */
    if (!t->is_draft) ui_cmd(CMD_SET_CONFIG, 0, t->id, YC_AUTO_OPTION, on ? "1" : "0", 0, 0);
}

static void auto_items(cui_ctx *ui, ui_thread *t) {
    if (kit_menu_item(ui, TR(composer_auto), .checked = t->auto_approve, .shortcut = TR(composer_auto_hint))) ui_auto_click(t);
}

/* the confirmation (view.c draws it with the other dialogs) */
void ui_auto_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(dialog_auto_title), &AUTO.open, .width = 460, .description = TR(dialog_auto_desc)) {
        kit_checkbox(ui, "auto-dont-ask", TR(dialog_auto_dont_ask), &AUTO.dont_ask);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "auto-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) AUTO.open = false;
            if (kit_button(ui, "auto-on", TR(dialog_auto_on), KIT_BUTTON_PRIMARY, true)) {
                AUTO.open = false;
                ui_thread *t = AUTO.thread > 0 ? model_thread(AUTO.thread) : model_draft(AUTO.project, false);
                if (t) auto_set(t, true);
                if (AUTO.dont_ask) ui_pref_set(PREF_AUTO_TOLD, 1);
            }
        }
    }
}
bool ui_auto_test_asked(void) { return AUTO.open; }
bool ui_auto_offered(const ui_thread *t) { return auto_offered(t); }
static bool test_auto_menu;   /* self test: the mode chip's menu opened (its YCode part shown) */
void ui_auto_test_menu(bool open) { test_auto_menu = open; }
void ui_auto_test_agree(void) {   /* self test: as "Allow for this thread" */
    AUTO.open = false;
    ui_thread *t = AUTO.thread > 0 ? model_thread(AUTO.thread) : model_draft(AUTO.project, false);
    if (t) auto_set(t, true);
}
void ui_auto_click(ui_thread *t) {
    if (t->auto_approve) auto_set(t, false);
    else if (ui_pref(PREF_AUTO_TOLD)) auto_set(t, true);
    else { AUTO.open = true; AUTO.dont_ask = false; AUTO.thread = t->is_draft ? 0 : t->id; AUTO.project = t->project; }
}

static void config_pickers(cui_ctx *ui, ui_thread *t) {
    ui_config *model = config_of(t, "model"), *level = config_of(t, "thought_level"), *speed = config_of(t, "_speed");
    bool offered = auto_offered(t), placed = false;
    char tip[160] = "";
    if (offered && t->auto_approve && t->auto_count > 0) {
        char n[32];
        kit_count_text(n, sizeof n, t->auto_count);
        TRF(tip, sizeof tip, composer_auto_count, TS("n", n));
    }
    for (int c = 0; c < t->nconfigs; c++) {
        ui_config *cf = &t->configs[c];
        if (!cf->nchoices || cf == model || cf == level || cf == speed) continue;
        bool mode = offered && !placed && cf->category && !strcmp(cf->category, "mode");   /* the agent's modes, then YCode's part */
        char label[160];
        const char *name = choice_name(cf, cf->selected < 0 ? 0 : cf->selected);
        if (mode && t->auto_approve && !tight(t)) TRF(label, sizeof label, composer_auto_mark, TS("mode", name));
        else yb_snprintf(label, sizeof label, "%s", name);
        if (mode && t->auto_approve && tight(t) && !tip[0]) TRF(tip, sizeof tip, composer_auto_mark, TS("mode", name));
        cui_push_id(ui, cf->id);
        if (mode && test_auto_menu) { cui_popover_open(ui, "config-picker-menu"); test_auto_menu = false; }
        if (chip_menu(ui, "config-picker", &(kit_chip_opts){ .label = label, .chevron = true, .tip = mode && tip[0] ? tip : NULL }, 300, NULL)) {
            choices_menu(t, cf, ui);
            if (mode) { kit_menu_separator(ui); auto_items(ui, t); }
            kit_menu_end(ui);
        }
        cui_pop_id(ui);
        placed |= mode;
    }
    if (offered && !placed && chip_menu(ui, "auto-picker", &(kit_chip_opts){ .label = t->auto_approve ? TR(composer_auto_on) : TR(composer_auto_off), .chevron = true,
                                                                         .tip = tip[0] ? tip : NULL }, 300, NULL)) {
        auto_items(ui, t);   /* (an agent with no modes: a chip of its own) */
        kit_menu_end(ui);
    }
    const char *mn = model ? choice_name(model, model->selected < 0 ? 0 : model->selected) : NULL;
    const char *ln = level && level->selected >= 0 ? choice_name(level, level->selected) : NULL;
    yb_snprintf(model_label, sizeof model_label, "%s%s%s", mn ? mn : "", mn && ln ? " | " : "", ln ? ln : "");
    if (model || (level && ln)) cui_row(ui, .gap = 0, .align = CUI_ALIGN_CENTER) {   /* the pair flush: one shape */
        if (model) {
            static bool was_open;
            bool open;
            if (test_models.close) { cui_popover_close(ui, "model-picker-menu"); test_models.close = false; }
            if (test_models.open) { cui_popover_open(ui, "model-picker-menu"); test_models.open = false; }
            if (chip_menu(ui, "model-picker", &(kit_chip_opts){ .label = mn, .chevron = !ln, .join = ln ? KIT_CHIP_LEFT : KIT_CHIP_ALONE }, 280, &open)) {
                model_menu(ui, t, model, !was_open);
                kit_menu_end(ui);
            }
            was_open = open;
        }
        if (open_level) { cui_popover_open(ui, "level-picker-menu"); open_level = false; }
    if (level && ln && chip_menu(ui, "level-picker", &(kit_chip_opts){ .label = ln, .chevron = true, .join = model ? KIT_CHIP_RIGHT : KIT_CHIP_ALONE }, 200, NULL)) {
            choices_menu(t, level, ui);
            kit_menu_end(ui);
        }
    }
    if (speed && speed->nchoices >= 2) {   /* standard first, the faster tier after it */
        bool fast = speed->selected > 0;
        int other = fast ? 0 : 1;
        char tip[256];
        const ui_choice *f = &speed->choices[1];
        yb_snprintf(tip, sizeof tip, "%s%s%s", yc_tr_core_rot(f->name ? f->name : ""), f->description ? " \xc2\xb7 " : "", f->description ? f->description : "");
        if (ui_icon_toggle(ui, "speed", ICON_FAST, KIT_BUTTON_SMALL, tip, fast)) pick(t, speed, other);
    }
}

static void stash_chip(cui_ctx *ui, ui_thread *t);

/* ---- where it runs (worktree step 4) ----
 * A draft: "Project folder" / "New worktree" / a worktree there already; a new one has a second chip, its start
 * (the current commit, the remote's default branch, a branch); "Bring N uncommitted changes" under them when the
 * folder has some. The project keeps the last choice. A thread in a worktree: its branch, a menu to show the folder,
 * copy its path, or start another thread there */
#define WHERE_TREES 32   /* worktrees in the menu (a menu scrolls itself) */

static void remember_where(ui_thread *d) {
    ui_project *p = model_project(d->project);
    if (!p) return;
    p->where_new = d->draft_worktree;
    p->where_base = d->draft_wt_base;
    yb_snprintf(p->where_ref, sizeof p->where_ref, "%s", d->draft_wt_ref);
}

static bool test_where_open;   /* self test: the "where" menu opened (shot), ui_composer_test_where */
static bool wt_no_shown;       /* self test: a new worktree not offered (RK_WTCAN said why) */
bool ui_composer_test_wt_no(void) { return wt_no_shown; }
void ui_composer_test_where(void) { test_where_open = true; }

static void where_picker(cui_ctx *ui, ui_thread *t) {
    ui_project *p = model_project(t->project);
    int64_t root = p ? p->root : 0;
    const char *label = t->draft_wt_at ? yb_basename(t->draft_wt_at) : t->draft_worktree ? TR(composer_where_new) : TR(composer_where_folder);
    static ui_wt_entry trees[WHERE_TREES];
    int ntrees = model_worktrees(root, trees, WHERE_TREES, YC_PRIO_BACKGROUND);
    const ui_gitstatus *gs = root ? model_git_status(root, YC_PRIO_BACKGROUND) : NULL;
    int changes = gs ? gs->n : 0;
    const ui_res *can = root ? ui_res_use(ui_rkey(RK_WTCAN, root), YC_PRIO_BACKGROUND) : NULL;   /* step 3: why not, "" it can */
    char wt_no[200] = "";
    if (can && can->state == RS_READY && can->blob && can->n) yb_snprintf(wt_no, sizeof wt_no, "%s", yc_tr_core_rot(can->blob));
    wt_no_shown = wt_no[0] != 0;
    if (wt_no[0] && t->draft_worktree) { t->draft_worktree = false; remember_where(t); }   /* (chosen before: the folder then) */
    if (test_where_open) { cui_popover_open(ui, "where-menu"); test_where_open = false; }
    if (chip_menu(ui, "where", &(kit_chip_opts){ .label = label, .chevron = true, .tip = TR(composer_where_tip) }, 320, NULL)) {
        if (kit_menu_item(ui, TR(composer_where_folder), .checked = !t->draft_worktree && !t->draft_wt_at)) {
            t->draft_worktree = false; yb_replace(&t->draft_wt_at, NULL); remember_where(t);
        }
        if (kit_menu_item(ui, TR(composer_where_new), .checked = t->draft_worktree, .icon = NULL, .disabled = wt_no[0] != 0) && !wt_no[0]) {
            t->draft_worktree = true; yb_replace(&t->draft_wt_at, NULL); remember_where(t);
        }
        if (wt_no[0]) kit_menu_label(ui, wt_no);
        bool label_shown = false;
        for (int i = 0; i < ntrees; i++) {
            if (trees[i].current) continue;
            if (!label_shown) { kit_menu_separator(ui); kit_menu_label(ui, TR(composer_where_existing)); label_shown = true; }
            cui_push_id_int(ui, i);
            bool on = t->draft_wt_at && !strcmp(t->draft_wt_at, trees[i].path);
            if (kit_menu_item(ui, yb_basename(trees[i].path), .checked = on, .shortcut = trees[i].branch)) {
                t->draft_worktree = false; yb_replace(&t->draft_wt_at, trees[i].path);
            }
            cui_pop_id(ui);
        }
        if (changes && t->draft_worktree) {
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TRS(composer_where_carry, TN("n", changes)), .checked = t->draft_wt_carry)) t->draft_wt_carry = !t->draft_wt_carry;
        }
        kit_menu_end(ui);
    }
    if (!t->draft_worktree) return;
    const ui_res *br = root ? ui_res_use(ui_rkey(RK_BRANCHES, root), YC_PRIO_BACKGROUND) : NULL;
    const ui_branches *bs = br ? br->data : NULL;
    const char *from = t->draft_wt_base == YC_WT_BASE_REMOTE ? TR(composer_base_remote) : t->draft_wt_base == YC_WT_BASE_BRANCH ? t->draft_wt_ref : TR(composer_base_head);
    char flabel[160];
    TRF(flabel, sizeof flabel, composer_base_from, TS("what", from));
    if (chip_menu(ui, "where-base", &(kit_chip_opts){ .label = flabel, .chevron = true }, 280, NULL)) {
        if (kit_menu_item(ui, TR(composer_base_head), .checked = t->draft_wt_base == YC_WT_BASE_HEAD)) { t->draft_wt_base = YC_WT_BASE_HEAD; remember_where(t); }
        if (kit_menu_item(ui, TR(composer_base_remote), .checked = t->draft_wt_base == YC_WT_BASE_REMOTE)) { t->draft_wt_base = YC_WT_BASE_REMOTE; remember_where(t); }
        bool shown = false;
        for (int i = 0; bs && i < bs->n; i++) {
            if (bs->b[i].kind != 'l' || !bs->b[i].name) continue;
            if (!shown) { kit_menu_separator(ui); kit_menu_label(ui, TR(composer_base_branches)); shown = true; }
            cui_push_id_int(ui, i);
            bool on = t->draft_wt_base == YC_WT_BASE_BRANCH && !strcmp(t->draft_wt_ref, bs->b[i].name);
            if (kit_menu_item(ui, bs->b[i].name, .checked = on)) {
                t->draft_wt_base = YC_WT_BASE_BRANCH;
                yb_snprintf(t->draft_wt_ref, sizeof t->draft_wt_ref, "%s", bs->b[i].name);
                remember_where(t);
            }
            cui_pop_id(ui);
        }
        kit_menu_end(ui);
    }
}

/* RK_WTSUMMARY's "name \t n" line, -1 none */
static int summary_num(const char *blob, const char *name) {
    char key[32];
    yb_snprintf(key, sizeof key, "%s\t", name);
    for (const char *p = blob; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (!strncmp(p, key, strlen(key))) return atoi(p + strlen(key));
    return -1;
}

static bool test_back_apply;   /* self test (WTAPPLY): the menu's "apply, with its uncommitted changes" as clicked */
static bool test_back_update;  /* (WTUPDATE): "update to its base" */
void ui_composer_test_back(int what) { if (what == YC_WT_APPLY) test_back_apply = true; else test_back_update = true; }

static char chip_says[160];    /* self test: the chip's label as last built */
const char *ui_composer_test_at(void) { return chip_says; }

/* plan 25 AW5: the worktrees its agent made besides, the one it works in first, then the newest */
static void tree_items(cui_ctx *ui, ui_thread *t) {
    const ui_tree *at = model_tree_at(t);
    for (int i = t->ntrees; i >= 0; i--) {
        const ui_tree *w = i == t->ntrees ? at : &t->trees[i];
        if (!w || w->state != YC_WT_READY || (i < t->ntrees && w == at)) continue;
        char name[96], head[320];
        ui_tree_name(w, name, sizeof name);
        yb_snprintf(head, sizeof head, "%s%s%s%s%s", name, strcmp(name, w->branch) ? " \xc2\xb7 " : "", strcmp(name, w->branch) ? w->branch : "", w == at ? " \xc2\xb7 " : "",
                    w == at ? TR(tree_at) : "");
        cui_push_id_int(ui, (int)w->id);
        kit_menu_label(ui, head);
        if (kit_menu_item(ui, TR(tree_changes))) ui_tree_changes(t, w);
        if (kit_menu_item(ui, TR(tree_terminal))) ui_tree_terminal(t, w);
        cui_pop_id(ui);
    }
}

/* where a thread works: "in <name>" when its agent is in a worktree it made or went into (plan 25), else its own
 * worktree's branch (the path on hover), else the project's folder. A menu: the folder shown, its path, another thread
 * there; for one ycode made, its work brought back (step 5): applied to the project's folder, updated to its base, a
 * merge's conflicts handed to the agent or taken back; the others' changes and terminals */
static void worktree_chip(cui_ctx *ui, ui_thread *t) {
    char label[160];
    const ui_tree *at = model_tree_at(t);
    const char *folder = t->worktree ? t->worktree : model_root_path(t->root);
    if (at) {
        char name[96];
        ui_tree_name(at, name, sizeof name);
        TRF(label, sizeof label, tree_in, TS("name", name));
    } else yb_snprintf(label, sizeof label, "%s", !t->worktree ? TR(composer_where_folder) : t->branch && *t->branch ? t->branch : yb_basename(t->worktree));
    yb_snprintf(chip_says, sizeof chip_says, "%s", label);
    char tip[700];
    yb_snprintf(tip, sizeof tip, "%s", at ? at->path : folder ? folder : "");
    if (t->view_w > 0 && t->view_w < SNUG_BELOW && !at && t->worktree && strlen(label) > SNUG_TREE) {   /* its beginning, without the "ycode/" they all have; whole in the tip */
        char whole[160];
        yb_snprintf(whole, sizeof whole, "%s", label);
        const char *own = strncmp(whole, "ycode/", 6) ? whole : whole + 6;
        yb_snprintf(label, sizeof label, "%.*s\xe2\x80\xa6", (int)yb_utf8_cut(own, strlen(own), SNUG_TREE - 3), own);
        yb_snprintf(tip, sizeof tip, "%s\n%s", whole, folder ? folder : "");
    }
    bool ours = t->worktree && t->wt_state == YC_WT_READY, idle = !ui_thread_busy(t);
    const bool more = model_trees_there(t) > 0;
    if (test_where_open) { cui_popover_open(ui, "worktree-menu"); test_where_open = false; }
    if (ours && test_back_apply) { test_back_apply = false; ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_APPLY, 1); }
    if (ours && test_back_update) { test_back_update = false; ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_UPDATE, 0); }
    if (chip_menu(ui, "worktree", &(kit_chip_opts){ .label = label, .chevron = true, .tip = tip }, 300, NULL)) {
        if (more) {
            tree_items(ui, t);
            char own[200];
            kit_menu_separator(ui);
            TRF(own, sizeof own, tree_main_folder, TS("name", folder ? yb_basename(folder) : ""));
            kit_menu_label(ui, own);
        }
        if (ours) {
            const ui_res *r = ui_res_use((yc_rkey){ RK_WTSUMMARY, t->id, 0, NULL }, YC_PRIO_VISIBLE);
            int changed = summary_num(r->blob, "changed"), ahead = summary_num(r->blob, "ahead");
            int behind = summary_num(r->blob, "behind"), conflicts = summary_num(r->blob, "conflicts");
            if (r->blob) {   /* "↑3 ↓12 · merges cleanly" */
                char s[160], c[96] = "";
                if (conflicts > 0) TRF(c, sizeof c, composer_wt_conflicts, TN("n", conflicts));
                else if (conflicts == 0 && behind > 0) yb_snprintf(c, sizeof c, "%s", TR(composer_wt_clean_merge));
                yb_snprintf(s, sizeof s, "\xe2\x86\x91%d \xe2\x86\x93%d%s%s", ahead < 0 ? 0 : ahead, behind < 0 ? 0 : behind, c[0] ? " \xc2\xb7 " : "", c);
                kit_menu_label(ui, s);
            }
            if (t->wt_merging) {
                if (kit_menu_item(ui, TR(composer_wt_resolve), .disabled = !idle)) ui_cmd(CMD_PROMPT, 0, t->id, TR(composer_wt_resolve_prompt), NULL, 0, 0);
                if (kit_menu_item(ui, TR(composer_wt_abort), .disabled = !idle)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_MERGE_ABORT, 0);
            } else {
                if (kit_menu_item(ui, TR(composer_wt_apply), .disabled = !idle)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_APPLY, 0);
                if (changed > 0 && kit_menu_item(ui, TR(composer_wt_apply_all), .disabled = !idle)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_APPLY, 1);
                if (kit_menu_item(ui, TR(composer_wt_update), .disabled = !idle)) ui_cmd(CMD_WORKTREE, 0, t->id, NULL, NULL, YC_WT_UPDATE, 0);
            }
            kit_menu_separator(ui);
        }
        if (!M.core.remote && kit_menu_item(ui, TR(files_reveal))) ui_cmd(CMD_REVEAL, 0, 0, folder, NULL, 0, 0);   /* (another machine's file manager: not shown) */
        if (kit_menu_item(ui, TR(files_copy_path))) cui_set_clipboard_text(ui, folder ? folder : "");
        if (t->worktree) {
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(git_worktree_new_thread))) ui_new_thread_in(t->project, t->worktree);
        }
        kit_menu_end(ui);
    }
}

/* translation-send.md TS7: the person's messages go translated: "→ EN" says so (a click: its settings) */
static void translate_chip(cui_ctx *ui, const ui_thread *t) {
    if (!ui_pref(PREF_TRANSLATE_SEND) || t->parent) return;
    const char *lang = ui_pref_text(PREF_TEXT_TR_SEND_LANG);
    if (!lang || !*lang) lang = "en";
    char label[32];
    size_t n = strcspn(lang, "-_");
    yb_snprintf(label, sizeof label, "\xe2\x86\x92 %.*s", (int)(n < 8 ? n : 8), lang);   /* "→ en", shown "→ EN" */
    for (char *c = label; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
    if (kit_chip(ui, "send-lang", .label = label, .tip = TR(composer_translate_tip))) ui_settings_open(SET_PAGE_AGENTS);
}

static void composer_tools(cui_ctx *ui, void *user) {
    ui_thread *t = user;
    translate_chip(ui, t);
    cached_options(t);
    agent_picker(ui, t);
    config_pickers(ui, t);
    const ui_project *wp = t->is_draft ? model_project(t->project) : NULL;
    if (t->is_draft && !(wp && (wp->bot || wp->group)) && !t->draft_keeps) where_picker(ui, t);   /* a bot's, a project group's, the main one: in its folder, always */
    else if ((t->worktree || model_trees_there(t)) && !(tight(t) && ui_lead_page_item() > 0)) worktree_chip(ui, t);   /* (A9: no English literal) */
    stash_chip(ui, t);
}

/* ---- "/" commands (research/ycode-对话页优化设计.html 12) ----
 * Typed at the start of the draft: the agent's commands (EV_COMMANDS; with no session, its agent's last
 * list, RK_AGENTOPTS "cmds:<agent>") and ycode's own, filtered as it types; ↑↓ pick, Return fills in
 * "/name " (or sends it once it is whole), Esc closes. ycode's own are done here; the rest go to the agent
 * as the message's text (Claude Code and ACP agents read "/name args" so; the Codex driver turns /compact
 * and a skill's name into their requests). */

/* with no session's list: its agent's last one */
static void cached_commands(ui_thread *t) {
    if (!t->agent || (!t->is_draft && t->cmds_live)) return;
    char key[96];
    yb_snprintf(key, sizeof key, "cmds:%s", t->agent);
    const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, key }, YC_PRIO_VISIBLE);
    bool other = !t->cmds_agent || strcmp(t->cmds_agent, t->agent);
    if (other) { model_commands(t, NULL); yb_replace(&t->cmds_agent, t->agent); t->cmds_ver = 0; }
    if (r && r->state == RS_READY && r->blob && r->ver != t->cmds_ver) { model_commands(t, r->blob); t->cmds_ver = r->ver; }
}

/* ycode's own: what they need (a model to pick, a thread to rename) */
enum { OWN_MODEL, OWN_EFFORT, OWN_FAST, OWN_RENAME, OWN_CLEAR, OWN_COUNT };
static const char *const OWN_NAMES[OWN_COUNT] = { "model", "effort", "fast", "rename", "clear" };

static bool own_offered(ui_thread *t, int k) {
    switch (k) {
    case OWN_MODEL: return config_of(t, "model") != NULL;
    case OWN_EFFORT: return config_of(t, "thought_level") != NULL;
    case OWN_FAST: return config_of(t, "_speed") != NULL;
    case OWN_RENAME: return !t->is_draft;
    default: return true;
    }
}

static const char *own_description(const ui_thread *t, int k) {
    static const int ids[OWN_COUNT] = { TR_cmd_own_model, TR_cmd_own_effort, TR_cmd_own_fast, TR_cmd_own_rename, TR_cmd_own_clear };
    const ui_bot *b = k == OWN_CLEAR && !t->is_draft ? ui_bot_page_bot(t) : NULL;
    if (b && b->home_thread == t->id) return yc_tr(TR_cmd_own_clear_bot);   /* a bot's main conversation: a new one */
    return yc_tr(ids[k]);
}

#define SLASH_SHOWN 60   /* matches listed; the rest are found by typing more */
#define SLASH_ROWS 8     /* rows the list is high; more scroll */
#define SLASH_ROW 30.0f

typedef struct { const char *name, *description, *hint; int group; } slash_entry;
static struct { slash_entry e[SLASH_SHOWN]; int n, hl; char dismissed[64]; int64_t thread; bool moved; } SL;

/* the "/query" being typed: the whole draft, one word; NULL none */
static const char *slash_query(const ui_thread *t) {
    if (ui_draft_text(t)[0] != '/' || strpbrk(ui_draft_text(t), " \t\n")) return NULL;
    if (SL.dismissed[0] && !strcmp(SL.dismissed, ui_draft_text(t))) return NULL;   /* Esc'd: until it changes */
    return ui_draft_text(t) + 1;
}

static bool icontains(const char *s, const char *q, size_t *at) {
    size_t qn = strlen(q);
    for (size_t i = 0; s && s[i]; i++) if (!strncasecmp(s + i, q, qn)) { if (at) *at = i; return true; }
    return false;
}

/* the matches, best first: a name starting with it, then one holding it, then a description; by group, then name */
static int slash_score(const char *name, const char *desc, const char *q) {
    size_t at = 0;
    if (!*q || !strncasecmp(name, q, strlen(q))) return (int)strlen(name);
    if (icontains(name, q, &at)) return 1000 + (int)at;
    if (icontains(desc, q, NULL)) return 2000;
    return -1;
}

static void slash_collect(ui_thread *t, const char *q) {
    int score[SLASH_SHOWN];
    SL.n = 0;
    int total = OWN_COUNT + t->ncmds;
    for (int i = 0; i < total; i++) {
        slash_entry e;
        if (i < OWN_COUNT) {
            if (!own_offered(t, i)) continue;
            e = (slash_entry){ OWN_NAMES[i], own_description(t, i), i == OWN_RENAME ? "<name>" : "", UI_CMD_YCODE };
        } else {
            const ui_command *c = &t->cmds[i - OWN_COUNT];
            bool own = false;   /* ycode does it: the agent's of that name not listed */
            for (int k = 0; k < OWN_COUNT && !own; k++) own = own_offered(t, k) && !strcmp(c->name, OWN_NAMES[k]);
            if (own) continue;
            e = (slash_entry){ c->name, c->description ? yc_tr_core_rot(c->description) : "", c->hint ? c->hint : "", c->group };
        }
        int s = slash_score(e.name, e.description, q);
        if (s < 0) continue;
        s = s * UI_CMD_GROUPS + e.group;
        int k;
        if (SL.n < SLASH_SHOWN) k = SL.n++;
        else if (s < score[SLASH_SHOWN - 1]) k = SLASH_SHOWN - 1;
        else continue;
        while (k > 0 && (score[k - 1] > s || (score[k - 1] == s && strcmp(SL.e[k - 1].name, e.name) > 0))) { SL.e[k] = SL.e[k - 1]; score[k] = score[k - 1]; k--; }
        SL.e[k] = e;
        score[k] = s;
    }
}

typedef kit_command_row slash_paint;


static int slash_built;   /* self test: rows in the list last frame */
int ui_composer_test_slash(void) { return slash_built; }

/* the command picked: the draft becomes "/name ", the caret after it (next frame's composer), the keyboard back there */
static void fill(ui_thread *t, const char *name) {
    yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "/%s ", name);
    SL.dismissed[0] = 0;
    t->caret_end = true;
    t->want_focus = true;
}

static void slash_menu(cui_ctx *ui, ui_thread *t) {
    slash_built = 0;
    const char *q = slash_query(t);
    if (!q) { SL.n = 0; float_list(ui, "slash-float", false); return; }
    if (SL.thread != t->id) { SL.thread = t->id; SL.hl = 0; SL.moved = true; }
    static char last_q[64];
    if (strcmp(last_q, q)) { yb_snprintf(last_q, sizeof last_q, "%s", q); SL.hl = 0; SL.moved = true; }
    slash_collect(t, q);
    if (!SL.n) { float_list(ui, "slash-float", false); return; }
    if (cui_key_pressed(ui, CUI_KEY_DOWN)) { SL.hl = (SL.hl + 1) % SL.n; SL.moved = true; }
    if (cui_key_pressed(ui, CUI_KEY_UP)) { SL.hl = (SL.hl + SL.n - 1) % SL.n; SL.moved = true; }
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) { yb_snprintf(SL.dismissed, sizeof SL.dismissed, "%s", ui_draft(t)); SL.n = 0; float_list(ui, "slash-float", false); return; }
    if (SL.hl >= SL.n) SL.hl = SL.n - 1;
    static const int group_ids[UI_CMD_GROUPS] = { TR_cmd_group_ycode, TR_cmd_group_builtin, TR_cmd_group_project, TR_cmd_group_user,
                                                  TR_cmd_group_skill, TR_cmd_group_plugin, TR_cmd_group_other };
    int rows = SL.n < SLASH_ROWS ? SL.n : SLASH_ROWS;
    if (float_list(ui, "slash-float", true)) {
        if (SL.moved) { kit_reveal_row(ui, "slash-list", SL.hl, SLASH_ROW, (float)rows * SLASH_ROW); SL.moved = false; }
        cui_scroll(ui, .id = "slash-list", .width = CUI_FILL, .height = CUI_PX((float)rows * SLASH_ROW)) {
            for (int k = 0; k < SL.n; k++) {
                slash_paint w;
                memset(&w, 0, sizeof w);
                yb_snprintf(w.name, sizeof w.name, "/%s", SL.e[k].name);
                yb_snprintf(w.hint, sizeof w.hint, "%s", SL.e[k].hint ? SL.e[k].hint : "");
                yb_snprintf(w.desc, sizeof w.desc, "%s", SL.e[k].description ? SL.e[k].description : "");
                yb_snprintf(w.group, sizeof w.group, "%s", yc_tr(group_ids[SL.e[k].group]));
                w.hl = k == SL.hl;
                cui_push_id_int(ui, k);
                w.hovered = kit_hovering(ui, "slash");
                if (kit_painted(ui, "slash", CUI_FILL, CUI_PX(SLASH_ROW), kit_command_row_paint, &w, sizeof w).clicked) fill(t, SL.e[k].name);
                if (w.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                cui_pop_id(ui);
                slash_built++;
            }
        }
        kit_popover_end(ui);
    }
}

/* Return while the list is up: the picked one filled in, unless it is what is typed already (then it is sent) */
static bool slash_accept(ui_thread *t) {
    if (!slash_query(t) || !SL.n || SL.hl < 0 || SL.hl >= SL.n) return false;
    if (!strcmp(ui_draft(t) + 1, SL.e[SL.hl].name)) return false;
    fill(t, SL.e[SL.hl].name);
    return true;
}

/* ycode's own commands, done here: true when the draft was one */
static bool own_command(ui_thread *t) {
    if (ui_draft(t)[0] != '/') return false;
    size_t n = strcspn(ui_draft(t) + 1, " \t\n");
    const char *args = ui_draft(t) + 1 + n;
    while (*args == ' ' || *args == '\t') args++;
    int k = 0;
    while (k < OWN_COUNT && !(strlen(OWN_NAMES[k]) == n && !strncmp(ui_draft(t) + 1, OWN_NAMES[k], n))) k++;
    if (k == OWN_COUNT || !own_offered(t, k)) return false;
    if ((k == OWN_MODEL || k == OWN_EFFORT) && *args) return false;   /* "/model opus": the agent's own */
    ui_config *speed = config_of(t, "_speed");
    switch (k) {
    case OWN_MODEL: test_models.open = true; test_models.query[0] = 0; break;
    case OWN_EFFORT: open_level = true; break;
    case OWN_FAST: if (speed && speed->nchoices >= 2) pick(t, speed, speed->selected > 0 ? 0 : 1); break;
    case OWN_RENAME: if (!*args) return false; ui_cmd(CMD_RENAME_THREAD, 0, t->id, args, NULL, 0, 0); break;
    case OWN_CLEAR: if (!t->is_draft && !ui_bot_page_clear(t)) ui_new_thread(t->project, false); break;
    }
    ui_draft(t)[0] = 0;
    return true;
}

/* ---- Up and Down: earlier messages (shell-like, as agent CLIs do), when the draft is empty or is the one recalled: this
 * thread's first (its pages in memory, newest first), then the project's other conversations' (RK_PROMPTS, newest first),
 * no text twice ---- */

#define HIST_OWN 200                          /* the thread's own, at most */
#define HIST_MAX (HIST_OWN + YC_PROMPTS_MAX)  /* the list: past it the older ones are not reached */
typedef struct { const char *p; size_t n; } hist_entry;

static bool hist_seen(const hist_entry *h, int k, const char *p, size_t n) {
    for (int i = 0; i < k; i++) if (h[i].n == n && !memcmp(h[i].p, p, n)) return true;
    return false;
}

/* the list as it is now (built on a key press, not each frame: the pointers are the items' and the resource's, used
 * only till this press is handled) */
static int hist_list(const ui_thread *t, hist_entry *h) {
    int k = 0;
    for (int i = t->nitems - 1; i >= 0 && k < HIST_OWN; i--) {
        const ui_item *it = &t->items[i];
        if ((it->kind != IT_USER && it->kind != IT_STEER) || !it->loaded || !it->text.p || !it->text.p[0] || ui_msgcard_is(it)) continue;   /* (cards: not the person's words) */
        size_t n = strlen(it->text.p);
        if (!hist_seen(h, k, it->text.p, n)) h[k++] = (hist_entry){ it->text.p, n };
    }
    const ui_res *r = t->project > 0 ? ui_res_use(ui_rkey(RK_PROMPTS, t->project), YC_PRIO_BACKGROUND) : NULL;
    const char *p = r && r->blob ? r->blob : NULL, *end = p ? p + r->n : NULL;
    while (p && p < end && k < HIST_MAX) {   /* "thread \t text \x1e" */
        const char *rs = memchr(p, '\x1e', (size_t)(end - p));
        if (!rs) break;
        const char *tab = memchr(p, '\t', (size_t)(rs - p));
        if (tab && rs > tab + 1 && !hist_seen(h, k, tab + 1, (size_t)(rs - tab - 1))) h[k++] = (hist_entry){ tab + 1, (size_t)(rs - tab - 1) };
        p = rs + 1;
    }
    return k;
}

static bool blank(const char *s) { for (; *s; s++) if (*s != ' ' && *s != '\n' && *s != '\t') return false; return true; }

/* older (dir -1) or newer (+1) than the one recalled; true when the draft changed. Where the recalled one is: found again
 * by its text (the list may have changed since: a message sent, a new version), t->hist_at only marks the draft as one */
static bool history(ui_thread *t, int dir) {
    static hist_entry h[HIST_MAX];   /* (UI thread only) */
    int k = hist_list(t, h);
    const char *d = ui_draft_text(t);
    size_t dn = strlen(d);
    int at = -1;
    if (t->hist_at) {
        int hint = t->hist_at - 1;
        if (hint < k && h[hint].n == dn && !memcmp(h[hint].p, d, dn)) at = hint;
        for (int i = 0; i < k && at < 0; i++) if (h[i].n == dn && !memcmp(h[i].p, d, dn)) at = i;
    }
    if (at < 0) {
        t->hist_at = 0;
        if (dir > 0 || !blank(d)) return false;
    }
    int to = at + (dir < 0 ? 1 : -1);   /* (none recalled: at -1, Up gives the newest) */
    if (to < 0) { ui_draft(t)[0] = 0; t->hist_at = 0; t->caret_end = true; return true; }   /* past the newest: empty again */
    if (to >= k) return false;                                                               /* the oldest: stays */
    size_t n = h[to].n < UI_DRAFT_CAP - 1 ? h[to].n : UI_DRAFT_CAP - 1;
    yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "%.*s", (int)n, h[to].p);
    t->hist_at = to + 1;
    t->caret_end = true;
    return true;
}

void ui_composer_test_history(ui_thread *t, int dir) { history(t, dir); }   /* self test: as Up / Down */

/* ---- stashed drafts (t3code's Cmd+S): the draft put aside, the composer empty for something else; the
 * stash chip lists them, a click brings one back (the draft there goes in its place). Per thread (a draft
 * thread: per project), kept for this run, at most STASHES: past them the oldest goes. */
#define STASHES 16
/* a draft put aside with its files and quotes (moved out of the thread, not copied) */
typedef struct { int64_t thread, project; char *text; char **attach, **tok; int nattach; ui_quote *quotes; int nquotes; } stash_entry;
static stash_entry stash[STASHES];
static int nstash;

static bool stash_mine(int k, const ui_thread *t) { return t->id > 0 ? stash[k].thread == t->id : !stash[k].thread && stash[k].project == t->project; }

int ui_composer_stashed(const ui_thread *t) { int c = 0; for (int k = 0; k < nstash; k++) c += stash_mine(k, t); return c; }

static void stash_free(int k) {
    free(stash[k].text);
    for (int i = 0; i < stash[k].nattach; i++) { free(stash[k].attach[i]); free(stash[k].tok[i]); }
    free(stash[k].attach);
    free(stash[k].tok);
    for (int i = 0; i < stash[k].nquotes; i++) free(stash[k].quotes[i].text);
    free(stash[k].quotes);
}

static void stash_put(ui_thread *t) {
    if (blank(ui_draft(t)) && !t->nquotes && !t->nattach) return;
    if (nstash == STASHES) { stash_free(0); memmove(&stash[0], &stash[1], sizeof stash[0] * (STASHES - 1)); nstash--; }
    stash[nstash].thread = t->id > 0 ? t->id : 0;
    stash[nstash].project = t->project;
    stash[nstash].text = yb_strdup(ui_draft(t));
    stash[nstash].attach = t->attach; stash[nstash].tok = t->attach_tok; stash[nstash].nattach = t->nattach;
    stash[nstash].quotes = t->quotes; stash[nstash].nquotes = t->nquotes;
    nstash++;
    t->attach = t->attach_tok = NULL; t->nattach = 0;
    t->quotes = NULL; t->nquotes = 0;
    free(t->insert);
    t->insert = NULL;
    ui_draft(t)[0] = 0;
    t->hist_at = 0;
}

static void stash_take(ui_thread *t, int k) {
    stash_entry e = stash[k];
    memmove(&stash[k], &stash[k + 1], sizeof stash[0] * (size_t)(nstash - k - 1));
    nstash--;
    stash_put(t);   /* what was being written takes its place (the composer is empty after it) */
    yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s", e.text);
    free(e.text);
    t->attach = e.attach; t->attach_tok = e.tok; t->nattach = e.nattach;
    t->quotes = e.quotes; t->nquotes = e.nquotes;
    t->want_focus = true;
    t->caret_end = true;
}

void ui_composer_test_stash(ui_thread *t, bool put) {   /* self test: Cmd+S, or the newest brought back */
    if (put) { stash_put(t); return; }
    for (int k = nstash - 1; k >= 0; k--) if (stash_mine(k, t)) { stash_take(t, k); return; }
}

/* the chip in the composer's bottom row: "N stashed", its menu the drafts' first lines */
static void stash_chip(cui_ctx *ui, ui_thread *t) {
    int count = ui_composer_stashed(t);
    if (!count) return;
    char label[48];
    TRF(label, sizeof label, composer_stashed, TN("n", count));
    static bool open;
    kit_chip_opts o = { .label = label, .chevron = true, .tip = TR(composer_stash_tip) };
    if (chip_menu(ui, "stash", &o, 320, &open)) {
        for (int k = nstash - 1; k >= 0; k--) {
            if (!stash_mine(k, t)) continue;
            char line[96];
            size_t n = strcspn(stash[k].text, "\n");
            yb_snprintf(line, sizeof line, "%.*s%s", (int)yb_utf8_cut(stash[k].text, n, 80), stash[k].text, n > 80 || stash[k].text[n] ? "…" : "");
            cui_push_id_int(ui, k);
            bool hit = kit_menu_item(ui, line);
            cui_pop_id(ui);
            if (hit) { stash_take(t, k); break; }
        }
        kit_menu_end(ui);
    }
}

/* ---- an attached picture, shown: a click on its chip opens it in a dialog, as large as the window allows (decoded by
 * the core: RK_ATTACHIMAGE), zoomed and moved as the file view's pictures are ---- */
static struct { char *path; bool open; cui_image_view view; } PV;

static bool picture_file(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return false;
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp" };
    for (size_t i = 0; i < sizeof ext / sizeof *ext; i++) if (!strcasecmp(dot, ext[i])) return true;
    return false;
}

cui_rect ui_composer_test_rect(void) { return composer_rect; }   /* self test: the composer last frame */
void ui_composer_test_chip_point(float *x, float *y) { *x = composer_rect.x + 20; *y = composer_rect.y + 18; }   /* self test: the first chip's thumbnail */
bool ui_composer_test_preview(const char **path) { if (path) *path = PV.path; return PV.open; }   /* self test */

void ui_show_picture(const char *path) {   /* a picture attached to a message (the composer's, or one sent) in the dialog */
    if (!path || !picture_file(path)) return;
    yb_replace(&PV.path, path);
    memset(&PV.view, 0, sizeof PV.view);
    PV.open = true;
}

/* built once a frame, wherever a conversation is (the chat view calls it) */
void ui_picture_dialog(cui_ctx *ui) {
    static double built;
    if (!PV.path || built == cui_time(ui)) return;
    built = cui_time(ui);
    cui_vec2 vp = cui_viewport_size(ui);
    float w = vp.x - 160 < 1000 ? vp.x - 160 : 1000;
    if (w < 360) w = 360;
    kit_dialog(ui, yb_basename(PV.path), &PV.open, .width = w) {
        ui_picture pic = ui_picture_use(ui, 0, PV.path, 2048, YC_PRIO_VISIBLE);
        float iw = w - 48, room = vp.y * 0.62f;   /* the dialog's insides; its title and the window's margin above and below */
        if (pic.state == UI_PIC_LOADING) {
            kit_skeleton_box(ui, "picture-wait", CUI_PX(iw), CUI_PX(room * 0.6f), KIT_SKELETON_CODE, UI_CODE_LINE, KIT_AT_ONCE(pic.since > 0 ? pic.since : cui_time(ui)));
        } else if (pic.state != UI_PIC_READY || !pic.tex) {
            char buf[256];
            kit_alert(ui, TR(files_image_failed), pic.error ? yc_tr_core(pic.error, buf, sizeof buf) : NULL, KIT_TONE_WARNING);
        } else {
            float h = pic.w > 0 ? (float)pic.h * iw / (float)pic.w : room;   /* as tall as it is at the dialog's width, */
            if (h > room) h = room;                                         /* at most what the window has */
            if (h < 120) h = 120;
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h)) { kit_image_view(ui, "picture", pic.tex, pic.w, pic.h, &PV.view); }
        }
    }
}

/* ---- the composer ---- */

/* the link to the core is down (a socket core restarting): nothing is sent; the draft stays to send once it is back */
static bool link_down(void) {
    int s = yc_link_state();
    if (s == YC_LINK_UP || s == YC_LINK_LOCAL) return false;
    yb_replace(&M.toast_text, TR(app_link_not_sent));
    M.toast_tone = 2;
    return true;
}

/* while a turn runs: queued for after it, or steered into it (PREF_FOLLOWUP; Cmd+Enter the other way) */
static void follow_up(ui_thread *t, bool other) {
    if (link_down()) return;
    char *files = ui_composer_files_json(t);
    bool want_steer = (ui_pref(PREF_FOLLOWUP) == 1) != other;
    prompt_cmd(t, ui_draft(t), files, want_steer);
    free(files);
    ui_draft(t)[0] = 0;
    ui_composer_sent(t);
    t->at_bottom = true;
}

bool ui_composer_test_command(ui_thread *t, const char *text) {   /* self test: text typed and sent, one of ycode's own */
    yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s", text);
    return own_command(t);
}

void ui_composer_test_follow_up(ui_thread *t, bool steer) { follow_up(t, (ui_pref(PREF_FOLLOWUP) == 1) != steer); }   /* self test */

static void send(ui_thread *t) {
    if (mention_accept(t) || slash_accept(t) || own_command(t)) return;
    if (link_down()) return;
    char *files = ui_composer_files_json(t);
    if (t->is_draft) {   /* its first message: the thread is made with it, and the draft goes */
        ui_send_draft(t, files);
        free(files);
        return;
    }
    prompt_cmd(t, ui_draft(t), files, false);
    free(files);
    ui_draft(t)[0] = 0;
    ui_composer_sent(t);
    t->at_bottom = true;
}

void ui_composer_test_send(ui_thread *t) { send(t); }   /* self test: as the send button */
bool ui_composer_test_mention_accept(ui_thread *t) { return mention_accept(t); }   /* self test: Return taken by the @ list */
int ui_composer_test_mention_picked(bool *seen) { *seen = mention_seen; return MN.hl; }
int ui_composer_test_mention_who(void) { return MN.nwho; }
bool ui_composer_test_mention_first(char *out, size_t cap) {   /* self test: the first file listed, as shown */
    const char *p = NULL;
    const mention_folder *f = MN.n && mention_up ? mention_hit(MN.hits[0], &p) : NULL;
    if (f) mention_shown(f, p, false, out, cap);
    return f != NULL;
}
cui_rect ui_composer_test_who_rect(void) { return who_rect1; }   /* self test: roles and agents in the @ list */

static bool direct_hint;   /* self test: the J12 line shown last frame */
bool ui_composer_test_direct_hint(void) { return direct_hint; }

void ui_composer(cui_ctx *ui, ui_thread *t) {
    bool busy = ui_thread_busy(t);
    direct_hint = false;
    const ui_agent *next = !t->is_draft && t->agent_next ? model_agent(t->agent_next) : NULL;
    if (next) {   /* G20: chosen, not done: the next message is its, and the choice can be taken back */
        char line[200];
        TRF(line, sizeof line, composer_switch_next, TS("agent", next->name));
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_left = 4) {
            kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            if (kit_link(ui, "agent-next-undo", TR(composer_switch_undo))) ui_cmd(CMD_SET_AGENT, 0, t->id, t->agent, NULL, 0, 0);
        }
    }
    const char *draft = ui_draft(t);
    const ui_agent *ag = t->agent ? model_agent(t->agent) : NULL;
    bool cannot_send_on = !ui_pref(PREF_AGENT_TOOLS) || (ag && ag->driver && (!strcmp(ag->driver, "acp") || !strcmp(ag->driver, "pi"))) || t->origin;   /* (as core.c's J12) */
    if (cannot_send_on && strchr(draft, '@')) {   /* J12: named, and its agent cannot send the work on: ycode will, said before it is sent */
        char *named = ui_named_in(draft);
        if (named) {
            char first[64];
            yb_snprintf(first, sizeof first, "%.*s", (int)strcspn(named, "\n"), named);
            const ui_role *r = ui_role_find(first);
            const ui_agent *a = r ? NULL : model_agent(first);
            char line[200];
            TRF(line, sizeof line, composer_direct_named, TS("name", r ? r->name : a && a->name ? a->name : first));
            cui_row(ui, .width = CUI_FILL, .pad_left = 4) { kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
            direct_hint = true;
            free(named);
        }
    }
    take_dropped_files(ui, t);
    cached_commands(t);
    paste_check(ui, t);
    /* the chips: the quotes, then the files (a picture named as its placeholder says, "Image 1") */
    const char *names[QUOTES_MAX + ATTACH_MAX], *icons[QUOTES_MAX + ATTACH_MAX], *tips[QUOTES_MAX + ATTACH_MAX];
    char labels[QUOTES_MAX + ATTACH_MAX][96];
    cui_texture thumbs[QUOTES_MAX + ATTACH_MAX];
    int nq = t->nquotes < QUOTES_MAX ? t->nquotes : QUOTES_MAX, na = t->nattach < ATTACH_MAX ? t->nattach : ATTACH_MAX;
    int nn = nq + na, removed = -1, opened = -1;

    for (int q = 0; q < nq; q++) {
        char first[64];
        const char *src = t->quotes[q].text;
        size_t n = strcspn(src, "\n");
        if (n > 40) { n = 40; while (n && ((unsigned char)src[n] & 0xC0) == 0x80) n--; }
        yb_snprintf(first, sizeof first, "%.*s%s", (int)n, src, src[n] && src[n] != '\n' ? "…" : src[n] ? " …" : "");
        TRF(labels[q], sizeof labels[q], composer_quote_chip, TN("n", t->quotes[q].turn), TS("text", first));
        names[q] = labels[q]; icons[q] = CUI_ICON_MESSAGE_SQUARE; tips[q] = src; thumbs[q] = 0;
    }
    for (int i = 0; i < na; i++) {
        const char *tok = t->attach_tok[i];
        if (tok) { size_t n = strlen(tok); yb_snprintf(labels[nq + i], sizeof labels[nq + i], "%.*s", n > 2 ? (int)n - 2 : (int)n, n > 2 ? tok + 1 : tok); }
        names[nq + i] = tok ? labels[nq + i] : yb_basename(t->attach[i]);
        icons[nq + i] = NULL; tips[nq + i] = tok ? yb_basename(t->attach[i]) : NULL;
        thumbs[nq + i] = ui_thumb(t->attach[i]);
    }
    const char *atoms[ATTACH_MAX + MENTION_ATOMS];
    int natoms = 0;
    for (int i = 0; i < na; i++) if (t->attach_tok[i]) atoms[natoms++] = t->attach_tok[i];
    char named[MENTION_ATOMS][88];   /* the "@Name"s in it: one piece each, marked in the accent */
    int nnamed = strchr(draft, '@') ? mention_atoms(draft, named, MENTION_ATOMS) : 0;
    for (int i = 0; i < nnamed; i++) atoms[natoms++] = named[i];
    const char *insert = t->insert;   /* (freed once it is in) */
    /* YKit's bar (kit_composer: Winc's input bar, at most 40 % of the pane); while its agent works, a light in shifting
     * colors runs round its border (PREF_RUNNING_GLOW) */
    bool glowing = busy && t->id > 0 && ui_pref(PREF_RUNNING_GLOW) && kit_motion_on();
    kit_composer_opts co = {
        .cui = { ._ = 0, .placeholder = busy ? (ui_pref(PREF_FOLLOWUP) == 1 ? TR(composer_working_steer) : TR(composer_working_queue)) : ui_lead_page_drawing() && ui_lead_says_to(t) ? ui_lead_says_to(t) : TR(composer_placeholder),
                 .busy = busy, .attachments = names, .attachment_count = nn, .attachment_images = thumbs, .attachment_icons = icons, .attachment_tips = tips,
                 .removed = &removed, .opened = &opened, .atoms = atoms, .atom_count = natoms, .insert = insert,
                 .tools = composer_tools, .tools_user = t, .focus = t->want_focus, .send_while_busy = t->id > 0, .caret_end = t->caret_end },
        .pane_h = t->pane_h > 0 ? t->pane_h : t->view_h, .glow = glowing,
    };
    int ev = kit_composer(ui, "composer", ui_draft(t), UI_DRAFT_CAP, &co, &composer_rect);   /* (the lists float right above it, next frame) */
    ui_dock_composer_at(ui, composer_rect, t->id == M.selected);   /* (12-14: the bottom Dock's handle may sit on it, PREF_DOCK_AT) */
    if (insert) { free(t->insert); t->insert = NULL; }
    if (ev & CUI_COMPOSER_CHANGED) drop_untold(t);
    t->want_focus = false;
    t->caret_end = false;
    mention_menu(ui, t);
    slash_menu(ui, t);
    if ((ev & CUI_COMPOSER_FOCUSED) && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_S) && !blank(ui_draft(t))) {
        stash_put(t);
        kit_toast(ui, TR(composer_stashed_toast), 1);
    }
    if (t->project > 0) ui_res_use(ui_rkey(RK_PROMPTS, t->project), YC_PRIO_BACKGROUND);   /* Up's list, there by the time it is pressed */
    if ((ev & (CUI_COMPOSER_PREV | CUI_COMPOSER_NEXT)) && !SL.n && !MN.n && !MN.nwho && history(t, (ev & CUI_COMPOSER_PREV) ? -1 : 1)) cui_request_redraw(ui);
    if ((ev & CUI_COMPOSER_SEND) && ui_draft(t)[0]) {
        if (busy && t->id > 0 && !mention_accept(t) && !slash_accept(t)) follow_up(t, (ev & CUI_COMPOSER_ALT) != 0);
        else if (!busy || t->id <= 0) {
            bool draft = t->is_draft;
            int64_t project = t->project;
            send(t);
            /* a draft sent is freed (model_draft_drop): nothing below may touch t (a paste or a removal in the same
             * frame wrote into the freed draft) */
            if (draft && model_draft(project, false) != t) { ui_picture_dialog(ui); return; }
        }
    }
    if (ev & CUI_COMPOSER_STOP) ui_stop_thread(t);   /* G44: asked when threads it started still work */
    if ((ev & CUI_COMPOSER_REMOVE) && removed >= 0) { if (removed < nq) unquote(t, removed); else remove_attachment(t, removed - nq); }
    if ((ev & CUI_COMPOSER_OPEN) && opened >= 0 && opened < nq) { t->reveal_seq = t->quotes[opened].seq; t->reveal_frames = 4; }   /* to where it is from */
    else if ((ev & CUI_COMPOSER_OPEN) && opened >= nq && opened < nn && picture_file(t->attach[opened - nq])) {
        ui_show_picture(t->attach[opened - nq]);
    }
    ui_picture_dialog(ui);
    if ((ev & CUI_COMPOSER_PASTE) && paste_big) {   /* the long text out of the draft, into a file */
        memcpy(ui_draft(t), paste_before, UI_DRAFT_CAP);
        const char *clip = cui_get_clipboard_text(ui);
        if (clip) paste_text(t, clip, strlen(clip));
        t->caret_end = true;
    } else if (ev & CUI_COMPOSER_PASTE) paste(t);
    if (ev & CUI_COMPOSER_ATTACH) {
        ui_pick(&(ui_pick_opts){ .kind = UI_PICK_OPEN, .title = TR(composer_attach), .here = true, .a = t->id, .b = t->is_draft ? t->project : 0 },
                attach_picked);
    }
}
