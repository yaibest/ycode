/* ycode's terminals (term.h): YKit's terminal (ykit/term.h, the emulator, drawn and driven) for each root's slot, with
 * what is ycode's: the core's shells (CMD_TERM_OPEN / RESIZE / INPUT / CLOSE, EV_TERM_DATA's offsets after a reconnect),
 * run configurations, the row saying a program ended, and the words, keys and notifications. */
#include "ui/term/term.h"
#include "proto/link.h"
#include "base/util.h"
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include <ykit/term.h>
#include <stdlib.h>
#include <string.h>

#define TERM_FONT_SIZE ui_term_font   /* Terminal > Font Size (ui/settings.c), 13 by default */

typedef struct ui_term {
    int64_t root;
    int slot;                  /* which of the root's terminals (0..YC_TERMS-1): the panel's tab */
    int gen;                   /* this emulator's number: its shell's events carry it (CMD_TERM_OPEN seq) */
    uint64_t received;         /* the core's offset of the end of its shell's output taken: CMD_TERM_OPEN gives it again when the
                                  link comes back, so the core sends only what is missing (core/term/termhost.c attach) */
    int exit_status;
    char exit_why[512];        /* why it ended without running (EV_TERM_EXIT s1, the core's text: its folder not made, the OS's
                                  words), "" none: shown instead of the status, translated as drawn (yc_tr_core) */
    char server[24];           /* a server's terminal: its id (CMD_TERM_OPEN s2), and why it ended last (YC_SSH_*) */
    int ssh_why;
    int64_t at;                /* plan 25: the root its shell starts in instead (CMD_TERM_OPEN's base): an attached worktree, 0 its own */
    char *command, *cwd, *env;   /* a run configuration's (CMD_TERM_OPEN's s1..s3); NULL: the shell */
    char *run;                 /* its name (s4: RK_TERMS, so other windows' tabs say it too) */
    kit_term *k;
    struct ui_term *next;
} ui_term;

static ui_term *g_terms;
/* closed this frame, off g_terms already: freed when the next frame starts (term_frame_begin), since a canvas built
 * earlier this frame still paints with it at the frame's end. At most YC_TERMS a root a frame; emptied every frame. */
static ui_term *g_dead;

static void input_msg(const ui_term *x, const char *data, size_t len, bool reply) {
    if (!len) return;
    yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
    m->thread = x->root;
    m->i3 = x->slot;
    m->s1 = yb_strndup(data, len);
    m->i1 = (int)len;
    m->seq = reply;   /* 1: the emulator answering the shell, not the person typing (it does not take the shell's size) */
    yc_core_send(m);
}
static void send_input(void *u, const char *data, size_t len) { input_msg(u, data, len, false); }
static void send_reply(void *u, const char *data, size_t len) { input_msg(u, data, len, true); }

/* the grid's size to the core: its shell started (or attached again after a reconnect), resized, or claimed on focus
 * (another client, a remote window or the phone, may have changed it meanwhile) */
static bool on_size(void *u, int what, int cols, int rows) {
    ui_term *x = u;
    if (what == KIT_TERM_OPEN) {
        yc_msg *o = yc_msg_new(CMD_TERM_OPEN);
        o->thread = x->root; o->i3 = x->slot; o->i1 = cols; o->i2 = rows; o->seq = x->gen;
        o->base = (uint64_t)x->at;
        o->ver = x->received;   /* 0 for a new one; after a reconnect, what it has: the core attaches it to the running shell */
        if (x->server[0]) o->s2 = yb_strdup(x->server);
        else if (x->command) { o->s1 = yb_strdup(x->command); o->s2 = x->cwd ? yb_strdup(x->cwd) : NULL; o->s3 = x->env ? yb_strdup(x->env) : NULL; o->s4 = x->run ? yb_strdup(x->run) : NULL; }
        yc_core_send(o);
        return !x->received;   /* attached again: what it shows stays */
    }
    yc_msg *o = yc_msg_new(CMD_TERM_RESIZE);
    o->thread = x->root; o->i3 = x->slot; o->i1 = cols; o->i2 = rows;
    if (what == KIT_TERM_CLAIM) o->seq = 1;
    yc_core_send(o);
    return false;
}

static bool wants_marks(void *u) { (void)u; return ui_pref(PREF_TERM_NOTIFY) != 0; }
static bool away(void *u) { (void)u; return ui_notify_away_test(); }

static void on_notify(void *u, const char *title, const char *body) {
    const ui_term *x = u;
    ui_notify_terminal(x->root, x->slot, title && *title ? title : TR(term_note_title), body);
}

static bool translate_key(void *u, int mods, cui_key key) {
    (void)u;
    static const int TR_KEY[] = { UI_K_TRANSLATE_SEL };
    return ui_key_match(mods, key, TR_KEY, 1) == UI_K_TRANSLATE_SEL;
}

/* translation-select.md SL1: the selection translated in a popover by the pointer, kept inside the terminal */
static void translate(void *u, cui_ctx *ui, const char *text, size_t n, cui_rect at) { (void)u; ui_seltr_open(ui, text, n, at); }

/* a web address in it: a server's own (servers.h) is that server's, no port leads there */
static void open_link(void *u, const char *url) {
    const ui_term *x = u;
    if (x->server[0] && ui_url_own_address(url)) { yb_replace(&M.toast_text, TR(env_localhost)); M.toast_tone = 0; }
    else ui_open_url(url);
}

static ui_term *term_get(int64_t root, int slot, bool create) {
    for (ui_term *x = g_terms; x; x = x->next) if (x->root == root && x->slot == slot) return x;
    if (!create) return NULL;
    ui_term *x = calloc(1, sizeof *x);
    if (!x) abort();
    static int gens;
    x->root = root;
    x->slot = slot;
    x->gen = ++gens;
    kit_term_host h = { .u = x, .write = send_input, .reply = send_reply, .size = on_size, .wants_marks = wants_marks, .away = away, .notify = on_notify,
                        .translate_key = translate_key, .translate = translate, .link = open_link };
    x->k = kit_term_new(&h);
    if (!x->k) { free(x); return NULL; }
    x->next = g_terms;
    g_terms = x;
    return x;
}

static void term_free(ui_term *x) {
    kit_term_free(x->k);
    free(x->command);
    free(x->cwd);
    free(x->env);
    free(x->run);
    free(x);
}

unsigned long ui_term_test_resizes(void) {   /* self test, bench: grid resizes so far, every terminal's */
    unsigned long n = 0;
    for (ui_term *x = g_terms; x; x = x->next) n += kit_term_resizes(x->k);
    return n;
}

void term_feed(int64_t root, int slot, int gen, uint64_t at, const char *data, size_t len) {
    ui_term *x = term_get(root, slot, false);
    if (!x || x->gen != gen) return;
    if (at < x->received) {   /* sent again after the link came back: what it has already is not fed twice */
        uint64_t skip = x->received - at;
        if (skip >= len) return;
        data += skip; len -= (size_t)skip; at += skip;
    }
    kit_term_feed(x->k, data, len);
    x->received = at + len;
}

const char *term_title(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && !x->command && !x->server[0] ? kit_term_title(x->k) : "";   /* a run configuration's tab keeps its configuration's name */
}

bool term_bell(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_bell(x->k);
}

void term_test_effects(int64_t root, int slot, unsigned long *titles, unsigned long *bells, unsigned long *notes) {
    ui_term *x = term_get(root, slot, false);
    if (x) kit_term_counts(x->k, titles, bells, notes);
    else *titles = *bells = *notes = 0;
}

void term_test_size(int64_t root, int slot, int *cols, int *rows, unsigned long *claims) {
    ui_term *x = term_get(root, slot, false);
    if (x) kit_term_size(x->k, cols, rows, claims);
    else { *cols = *rows = 0; *claims = 0; }
}

const char *term_test_tail(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? kit_term_tail(x->k) : "";
}

/* the link to the core came back (link.h): each running emulator opens again with what it holds, the core attaching it
 * to its shell and sending what it lacks; done when each is next shown */
void term_reattach_all(void) {
    for (ui_term *x = g_terms; x; x = x->next) kit_term_reattach(x->k);
}

uint64_t term_fed(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? kit_term_fed(x->k) : 0;
}

/* only its own shell's: a closed tab's old shell may report after a new terminal took its place */
void term_exited(int64_t root, int slot, int gen, int status, const char *why, bool closed, int ssh) {
    ui_term *x = term_get(root, slot, false);
    if (!x || x->gen != gen) return;
    if (closed) { ui_term_closed(root, slot); return; }   /* another window closed it: its tab here goes too (the emulator with it) */
    kit_term_exited(x->k);
    x->exit_status = status;
    x->ssh_why = ssh;
    yb_snprintf(x->exit_why, sizeof x->exit_why, "%s", why ? why : "");
}

const char *term_test_exit_why(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? x->exit_why : "";
}

/* slot -1: every terminal of the root (its folder has no project or thread any more) */
void term_forget(int64_t root, int slot) {
    for (ui_term **pp = &g_terms; *pp;) {
        ui_term *x = *pp;
        if (x->root == root && (slot < 0 || x->slot == slot)) {
            *pp = x->next;
            kit_term_forgotten(x->k);
            x->next = g_dead;
            g_dead = x;
        } else pp = &x->next;
    }
}

/* before the frame is built: last frame's closed terminals, painted for the last time, go */
void term_frame_begin(void) {
    while (g_dead) { ui_term *x = g_dead; g_dead = x->next; term_free(x); }
}

/* a tab closed: its shell ends, its terminal goes */
void term_close(int64_t root, int slot) {
    yc_msg *m = yc_msg_new(CMD_TERM_CLOSE);
    m->thread = root;
    m->i3 = slot;
    yc_core_send(m);
    term_forget(root, slot);
}

int term_image_count(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? kit_term_images_shown(x->k) : 0;
}

bool term_is_running(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_running(x->k);
}

bool term_has_exited(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_has_exited(x->k);
}

/* a run configuration's command for a terminal not started yet (a fresh one: its tab was just made) */
void term_set_command(int64_t root, int slot, const char *name, const char *command, const char *cwd, const char *env) {
    ui_term *x = term_get(root, slot, true);
    if (!x) return;
    free(x->command); free(x->cwd); free(x->env); free(x->run);
    x->run = name && *name ? yb_strdup(name) : NULL;
    x->command = command ? yb_strdup(command) : NULL;
    x->cwd = cwd ? yb_strdup(cwd) : NULL;
    x->env = env ? yb_strdup(env) : NULL;
}

void term_set_server(int64_t root, int slot, const char *id) {
    ui_term *x = term_get(root, slot, true);
    if (x) yb_snprintf(x->server, sizeof x->server, "%s", id);
}

void term_set_at(int64_t root, int slot, int64_t at) {
    ui_term *x = term_get(root, slot, true);
    if (x) x->at = at;
}

/* the program ends; its output stays (the exit arrives as for any end) */
void term_stop(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    if (!x || !kit_term_running(x->k)) return;
    yc_msg *m = yc_msg_new(CMD_TERM_CLOSE);
    m->thread = root;
    m->i3 = slot;
    yc_core_send(m);
}

int term_exit_status(int64_t root, int slot) {   /* -1 while it runs, or with none */
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_has_exited(x->k) ? x->exit_status : -1;
}

bool term_has_focus(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_focused(x->k);
}

void term_focus(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    if (x) kit_term_focus(x->k);
}

/* self test: what the emulator holds and did */
bool term_test_find(int64_t root, int slot, const char *needle, int *col, int *row) {
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_find(x->k, needle, col, row);
}

void term_test_dump(int64_t root, int slot, const char *tag) {
    ui_term *x = term_get(root, slot, false);
    if (x) kit_term_dump(x->k, tag);
}

bool term_test_cell_point(int64_t root, int slot, float col, int row, float *px, float *py) {
    ui_term *x = term_get(root, slot, false);
    return x && kit_term_cell_point(x->k, col, row, px, py);
}

char *term_test_selected(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? kit_term_selected(x->k) : NULL;
}

int term_test_rows(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    int cols = 0, rows = 0;
    unsigned long claims = 0;
    if (x) kit_term_size(x->k, &cols, &rows, &claims);
    return rows;
}

void term_test_drawn(int64_t root, int slot, int *cursor_cells, int *preedit_cols) {
    ui_term *x = term_get(root, slot, false);
    if (x) kit_term_drawn(x->k, cursor_cells, preedit_cols);
    else *cursor_cells = *preedit_cols = 0;
}

void term_test_paste(int64_t root, int slot, const char *text) {   /* self test: a paste without the user's clipboard */
    ui_term *x = term_get(root, slot, false);
    if (x) kit_term_paste(x->k, text);
}

unsigned long term_test_mouse_sent(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? kit_term_mouse_sent(x->k) : 0;
}

unsigned long term_test_wheel_sent(int64_t root, int slot) {
    ui_term *x = term_get(root, slot, false);
    return x ? kit_term_wheel_sent(x->k) : 0;
}

void term_install(cui_ctx *ui) { kit_term_install(ui, kit_editor_input); }   /* the editor first, when it has the keyboard */

/* a new program in it, its output counted from 0 again: with the old one's count kept, what the new one said was taken
 * for output sent again after a reconnect and dropped, up to as many bytes as the old one had printed */
static void start_again(ui_term *x) {
    x->exit_why[0] = 0;
    x->received = 0;
    kit_term_restart(x->k);
}

/* once its program ended: what it said (the core's reason, or its status) and a button to start it again */
static void ended_row(cui_ctx *ui, void *u) {
    ui_term *x = u;
    cui_row(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 6, .gap = 8, .align = CUI_ALIGN_CENTER) {
        char buf[640];
        const char *w = x->server[0] ? ui_srv_why(x->ssh_why) : NULL;
        if (x->server[0] && !x->exit_why[0]) yb_snprintf(buf, sizeof buf, "%s", w ? TRS(term_server_lost, TS("why", w)) : TR(term_server_ended));
        else if (x->exit_why[0]) yc_tr_core(x->exit_why, buf, sizeof buf);
        else if (x->command) TRF(buf, sizeof buf, term_command_exited, TN("status", x->exit_status));
        else TRF(buf, sizeof buf, term_shell_exited, TN("status", x->exit_status));
        kit_text(ui, buf, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
        if (kit_button(ui, x->command ? "Run again" : "Restart", x->server[0] ? TR(term_server_again) : x->command ? TR(term_run_again) : TR(term_restart), KIT_BUTTON_NEUTRAL, true)) {
            start_again(x);
        }
    }
}

void term_test_restart(int64_t root, int slot) { ui_term *x = term_get(root, slot, false); if (x) start_again(x); }
int term_test_ssh_why(int64_t root, int slot) { ui_term *x = term_get(root, slot, false); return x ? x->ssh_why : -1; }

void term_view(cui_ctx *ui, int64_t root, int slot, float height) {
    ui_term *x = term_get(root, slot, true);
    if (!x) return;
    cui_push_id_int(ui, (int)root);
    cui_push_id_int(ui, slot);
    kit_term_look look = {
        .face = ui_term_face, .size = TERM_FONT_SIZE,
        .starting = x->server[0] ? TR(srv_state_connecting) : x->command ? TR(term_starting_command) : TR(term_starting_shell),
        .focus_unfocused_window = getenv("YCODE_SELFTEST_FOCUS") != NULL,   /* hidden test windows have no focus */
        .copy = TR(cmd_copy), .paste = TR(cmd_paste), .translate = TR(cmd_translate_selection), .open_link = TR(term_open_link), .select_all = TR(cmd_select_all),
        .copy_keys = UI_K_COPY, .paste_keys = UI_K_PASTE, .translate_keys = UI_K_TRANSLATE_SEL, .select_all_keys = UI_K_SELECT_ALL,
        .ended = ended_row, .ended_u = x,
    };
    kit_term_view(ui, x->k, height, &look);
    cui_pop_id(ui);
    cui_pop_id(ui);
}
