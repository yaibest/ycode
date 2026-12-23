/* The terminal panel, after Winc's (crates/winc-app/src/view/terminal.rs, app/terminal.rs,
 * app/terminal/split.rs and run.rs, Apache-2.0): a card of its own under the main card (the sidebar
 * keeps its full height), as high as the user dragged it (at least 96, the content keeping 120);
 * maximized, it takes the content's place.
 *
 * Its header, 36 high: a tab per terminal (the shell's name, a close button), "+" for one more and
 * Split to put another beside the one in front (up to 4 in a tab, side by side, 1 px apart); at the
 * right the run configurations (the one chosen, Run or Run again, Stop), Maximize and Hide. The
 * terminals belong to a root (a project's folder or a worktree), not to a thread: the threads on a
 * folder share them, and switching between those threads leaves the panel as it is. The panel shows
 * the terminals of the root of the thread whose tab is in front (a project's browse thread for its
 * files); they end when the folder has no project or thread any more (ui_term_reclaim).
 *
 * Run configurations come from the core (runconfig.c: .ycode/run.json, else what the project's files
 * show). A configuration runs in a tab of its own, at most one each: running it again replaces it;
 * the tab stays when it ends, with its output. Commands from a repository are not trusted: each is
 * confirmed before it first runs and again when it changes (its command, folder or environment); the
 * answers are kept with the session.
 *
 * In C (the thread page) the same panel is a tab of the page's panel (threadpage.c), not a card of
 * its own; ui_term_show says which.
 *
 * A server's terminal (plan 22, docs/servers.md) is a tab with its name: from the menu beside "+", the command palette,
 * the servers' page. It asks nothing here: the core asks its password and fingerprint (views/serverdlg.c).
 *
 * The terminals themselves are term.c's, by slot (core/term/termhost.c runs their programs). */
#include "client/res.h"
#include "ui/ui_internal.h"
#include "proto/link.h"
#include "ui/term/term.h"
#include "ui/servers.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEADER 36.0f              /* Winc's HEADER: TAB_HEIGHT + 10 */
#define TAB_H 26.0f
#define PANE_BAR 24.0f            /* a split pane's own strip: its name, its close button */
#define MAX_PANELS 64
#define MAX_SPLIT 4
#define MAX_RUNS 32
#define TERM_NAME_MAX 128         /* a terminal's name as shown (its program's title is at most 120 bytes) */
#define TERMS_WAIT 1.0            /* a new panel's first terminal waits this long for RK_TERMS (an older core never answers it) */

typedef struct {
    int panes[MAX_SPLIT];         /* the slots side by side */
    int npanes, focus;            /* focus: an index into panes */
    char run[64];                 /* a run configuration's tab: its name; "" shells */
    char server[24];              /* a server's (run: its name), its id; "" not one */
    char at[96];                  /* plan 25: the worktree its first shell started in: its name until a program sets a title; "" the root's folder */
    int64_t at_root;              /* that folder's root (plan 26: or a member of the project group), 0 the panel's own */
} term_tab;

typedef struct { char name[64], command[512], cwd[256], env[512]; } run_config;

typedef struct {
    int64_t root;                 /* whose terminals (EV_PROJECT i1, EV_THREAD i3) */
    term_tab tabs[YC_TERMS];
    int n, active;                /* active: an index into tabs */
    int names[YC_TERMS];          /* the number after the shell's name (0: none), by slot */
    run_config runs[MAX_RUNS];    /* the folder's run configurations */
    int nruns;
    int64_t runs_root;            /* the RK_RUNCONFIGS parsed into runs: its root and version */
    uint64_t runs_ver;
    bool detected;
    char selected[64];            /* the one chosen; "" the first */
    char problems[512];           /* the file's problems told last, not told again */
    /* The root's shells run in the core, shared by every window on it (another computer's, the phone's); which are
     * running is RK_TERMS, and the tabs follow it: one started elsewhere gets a tab here, one closed elsewhere loses
     * its tab (EV_TERM_EXIT i2: ui_term_closed), "+" takes a slot none runs. Before, each window kept its own list:
     * another window's "+" picked a slot this one ran and attached to its shell, and this one never saw the third. */
    bool listed[YC_TERMS];        /* running in the core, as RK_TERMS said last */
    uint64_t terms_ver;           /* the RK_TERMS taken */
    bool terms_seen;              /* one came (an empty list too) */
    bool placeholder;             /* tabs[0] is the one a new panel starts with, not opened yet: it goes if others run */
    double wait_since;            /* cui_time when it first waited for RK_TERMS (TERMS_WAIT), 0 not yet */
} panel_state;

static panel_state panels[MAX_PANELS];
static int npanels;
static bool maximized;
static bool test_close;   /* self test: close the active tab the way its button does, in the header */
static bool test_close_pane;   /* self test: close the last pane the way its bar's × does, after every pane is built */

/* the run configuration waiting for the user's yes */
static struct { bool open; int64_t root; run_config run; char key[17]; } ASK;

static panel_state *panel_of(int64_t root, bool create) {
    for (int i = 0; i < npanels; i++) if (panels[i].root == root) return &panels[i];
    if (!create) return NULL;
    if (npanels == MAX_PANELS) { memmove(&panels[0], &panels[1], sizeof panels[0] * (MAX_PANELS - 1)); npanels--; }
    panel_state *s = &panels[npanels++];
    memset(s, 0, sizeof *s);
    s->root = root;
    s->n = 1;   /* the first terminal: slot 0 */
    s->tabs[0].npanes = 1;
    s->placeholder = true;
    return s;
}

#define TAB_TITLE_W 200.0f        /* a tab's name at most this wide (a program's title can be long): cut, whole on hover */

/* the shell new terminals run: the setting's (terminal.shell), else the default the core found (RK_SHELLS' first line),
 * by its file's name without .exe */
static void shell_name(char *out, size_t cap) {
    const char *set = ui_pref_text(PREF_TEXT_TERM_SHELL), *src = set;
    char def[256] = "";
    if (!set[0]) {
        const ui_res *r = ui_res_use(ui_rkey(RK_SHELLS, 0), YC_PRIO_BACKGROUND);
        if (r && r->blob) { size_t n = strcspn(r->blob, "\n"); if (n < sizeof def) { memcpy(def, r->blob, n); def[n] = 0; } }
        src = def[0] ? def : getenv("SHELL") ? getenv("SHELL") : "";
    }
    const char *b = src;
    for (const char *c = src; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    size_t n = strlen(b);
    if (n > 4 && !strcmp(b + n - 4, ".exe")) n -= 4;
    if (!n) { yb_snprintf(out, cap, "%s", "shell"); return; }
    yb_snprintf(out, cap, "%.*s", (int)yb_utf8_cut(b, n, cap - 1), b);
}

/* a terminal's name: its program's title (OSC 0 / 2) when it set one and titles are on, else the shell's and a number */
static void slot_title(const panel_state *s, int slot, char *out, size_t cap) {
    const char *t = ui_pref(PREF_TERM_TITLES) ? term_title(s->root, slot) : "";
    if (t[0]) { yb_snprintf(out, cap, "%s", t); return; }
    char sh[64];
    shell_name(sh, sizeof sh);
    if (s->names[slot] > 1) yb_snprintf(out, cap, "%s %d", sh, s->names[slot]);
    else yb_snprintf(out, cap, "%s", sh);
}

static void tab_title(const panel_state *s, const term_tab *tab, char *out, size_t cap) {
    if (tab->run[0]) { yb_snprintf(out, cap, "%s", tab->run); return; }
    char one[TERM_NAME_MAX];
    if (tab->at[0] && !tab->focus && !(ui_pref(PREF_TERM_TITLES) && *term_title(s->root, tab->panes[0]))) yb_snprintf(one, sizeof one, "%s", tab->at);
    else slot_title(s, tab->panes[tab->focus], one, sizeof one);
    if (tab->npanes > 1) {   /* "+N" kept whole after a name cut to fit */
        size_t n = strlen(one), room = cap > 8 ? cap - 8 : 0;
        if (n > room) n = yb_utf8_cut(one, n, room);
        yb_snprintf(out, cap, "%.*s +%d", (int)n, one, tab->npanes - 1);
    } else yb_snprintf(out, cap, "%s", one);
}

/* a bell or a notification in one of the tab's terminals nobody looked at yet */
static bool tab_bell(const panel_state *s, const term_tab *tab) {
    for (int k = 0; k < tab->npanes; k++) if (term_bell(s->root, tab->panes[k])) return true;
    return false;
}

static int slots_used(const panel_state *s) {
    int n = 0;
    for (int i = 0; i < s->n; i++) n += s->tabs[i].npanes;
    return n;
}

/* a free slot, named as the next shell; -1 when all are taken */
static int new_slot(panel_state *s) {
    bool used[YC_TERMS] = { false };
    for (int i = 0; i < s->n; i++) for (int k = 0; k < s->tabs[i].npanes; k++) used[s->tabs[i].panes[k]] = true;
    for (int k = 0; k < YC_TERMS; k++) used[k] |= s->listed[k];   /* another window's shell: not attached to by mistake */
    int slot = 0;
    while (slot < YC_TERMS && used[slot]) slot++;
    if (slot == YC_TERMS) return -1;
    int highest = 1;
    for (int i = 0; i < s->n; i++)
        for (int k = 0; k < s->tabs[i].npanes; k++) { int q = s->names[s->tabs[i].panes[k]] ? s->names[s->tabs[i].panes[k]] : 1; if (q > highest) highest = q; }
    s->names[slot] = highest + 1;
    return slot;
}

static int add_terminal(panel_state *s) {
    if (s->n >= YC_TERMS || slots_used(s) >= YC_TERMS) return -1;
    s->placeholder = false;
    int slot = new_slot(s);
    if (slot < 0) return -1;
    term_tab *tab = &s->tabs[s->n];
    memset(tab, 0, sizeof *tab);
    tab->panes[0] = slot;
    tab->npanes = 1;
    s->active = s->n++;
    term_focus(s->root, slot);
    return slot;
}

/* a new shell of a project group's panel: in the member its views are on, named after it (plan 26); the group's own folder
 * chosen there, or another project's panel: as always */
static void follow_member(panel_state *s, term_tab *tab, int slot) {
    const ui_project *g = model_root_project(s->root), *p = g && g->group && g->root == s->root ? ui_group_view_member(g) : NULL;
    tab->at_root = p ? p->root : 0;
    yb_snprintf(tab->at, sizeof tab->at, "%s", p && p->name ? p->name : "");
    term_set_at(s->root, slot, tab->at_root);
}

/* one more shell beside the one in front, in the same tab (not in a run configuration's) */
static void split_terminal(panel_state *s) {
    term_tab *tab = &s->tabs[s->active];
    if (tab->run[0] || tab->npanes >= MAX_SPLIT || slots_used(s) >= YC_TERMS) return;
    int slot = new_slot(s);
    if (slot < 0) return;
    memmove(&tab->panes[tab->focus + 2], &tab->panes[tab->focus + 1], sizeof tab->panes[0] * (size_t)(tab->npanes - tab->focus - 1));
    tab->panes[++tab->focus] = slot;
    tab->npanes++;
    if (tab->at_root) term_set_at(s->root, slot, tab->at_root);   /* (where the one beside it began) */
    term_focus(s->root, slot);
}

static void fresh_first(panel_state *s, int slot) {   /* the last one closed: the panel hides, a fresh one next time */
    ui_term_show(false);
    s->n = 1;
    memset(&s->tabs[0], 0, sizeof s->tabs[0]);
    s->tabs[0].panes[0] = slot;
    s->tabs[0].npanes = 1;
    s->active = 0;
    s->names[slot] = 0;
    s->placeholder = true;
}

/* a terminal's tab or pane goes: end, its shell ends (the person closed it here); else the shell went already (closed in
 * another window, or never opened here and gone from RK_TERMS): only the emulator goes */
static void let_go(panel_state *s, int slot, bool end) {
    if (end) term_close(s->root, slot);
    else term_forget(s->root, slot);
    s->names[slot] = 0;
    s->listed[slot] = false;   /* (ended: a slot used again at once is not taken for one gone from the list) */
}

static void close_tab_as(panel_state *s, int index, bool end) {
    term_tab *tab = &s->tabs[index];
    int first = tab->panes[0];
    for (int k = 0; k < tab->npanes; k++) let_go(s, tab->panes[k], end);
    memmove(&s->tabs[index], &s->tabs[index + 1], sizeof s->tabs[0] * (size_t)(s->n - index - 1));
    s->n--;
    if (s->active > index || s->active >= s->n) s->active = s->active > 0 ? s->active - 1 : 0;
    if (!s->n) fresh_first(s, first);
}
static void close_tab(panel_state *s, int index) { close_tab_as(s, index, true); }

static void close_pane_as(panel_state *s, int index, int pane, bool end) {
    term_tab *tab = &s->tabs[index];
    if (tab->npanes <= 1) { close_tab_as(s, index, end); return; }
    let_go(s, tab->panes[pane], end);
    memmove(&tab->panes[pane], &tab->panes[pane + 1], sizeof tab->panes[0] * (size_t)(tab->npanes - pane - 1));
    tab->npanes--;
    if (tab->focus >= tab->npanes) tab->focus = tab->npanes - 1;
    if (end) term_focus(s->root, tab->panes[tab->focus]);
}
static void close_pane(panel_state *s, int index, int pane) { close_pane_as(s, index, pane, true); }

static bool find_slot(const panel_state *s, int slot, int *index, int *pane) {
    for (int i = 0; i < s->n; i++)
        for (int k = 0; k < s->tabs[i].npanes; k++)
            if (s->tabs[i].panes[k] == slot) { if (index) *index = i; if (pane) *pane = k; return true; }
    return false;
}

/* opened here: its emulator started (running, or ended with its output) */
static bool opened_here(const panel_state *s, int slot) { return term_is_running(s->root, slot) || term_has_exited(s->root, slot); }

/* RK_TERMS: "slot \t number \t run configuration" a line, the root's shells running (core/term/termhost.c). Taken once a
 * version: another window's shell gets a tab here (behind the others, not in front); one never opened here and gone
 * goes; a new panel's first tab, not opened yet, goes when others run (it would have started one more); the numbers
 * after the shells' names are the core's. */
static void sync_terms(panel_state *s, const ui_res *res) {
    if (!res || res->state != RS_READY || (s->terms_seen && res->ver == s->terms_ver)) return;
    s->terms_ver = res->ver;
    s->terms_seen = true;
    bool live[YC_TERMS] = { false };
    int num[YC_TERMS] = { 0 };
    char run[YC_TERMS][64], server[YC_TERMS][24];
    memset(run, 0, sizeof run);
    memset(server, 0, sizeof server);
    for (const char *p = res->blob ? res->blob : ""; *p;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char row[128];
        yb_snprintf(row, sizeof row, "%.*s", (int)(n < sizeof row ? n : sizeof row - 1), p);
        char *t1 = strchr(row, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        int slot = atoi(row);
        if (t1 && t2 && slot >= 0 && slot < YC_TERMS) {
            live[slot] = true;
            num[slot] = atoi(t1 + 1);
            yb_snprintf(run[slot], sizeof run[slot], "%s", t2 + 1);
            const char *sp = strchr(t1 + 1, ' ');   /* (a server's: its id after the number) */
            if (sp && sp < t2) yb_snprintf(server[slot], sizeof server[slot], "%.*s", (int)(t2 - sp - 1), sp + 1);
        }
        p = e ? e + 1 : p + n;
    }
    for (int i = s->n - 1; i >= 0; i--)   /* gone, never opened here */
        for (int k = s->tabs[i].npanes - 1; k >= 0 && i < s->n; k--) {
            int slot = s->tabs[i].panes[k];
            if (s->listed[slot] && !live[slot] && !opened_here(s, slot)) close_pane_as(s, i, k, false);
        }
    bool others = false;
    for (int k = 0; k < YC_TERMS; k++) {
        if (!live[k] || find_slot(s, k, NULL, NULL)) continue;
        if (s->n >= YC_TERMS || slots_used(s) >= YC_TERMS) break;
        term_tab *tab = &s->tabs[s->n++];
        memset(tab, 0, sizeof *tab);
        tab->panes[0] = k;
        tab->npanes = 1;
        yb_snprintf(tab->run, sizeof tab->run, "%s", run[k]);
        if (server[k][0]) { yb_snprintf(tab->server, sizeof tab->server, "%s", server[k]); term_set_server(s->root, k, server[k]); }
        others = true;
    }
    int first = s->tabs[0].panes[0];
    if (s->placeholder && s->n > 1 && s->tabs[0].npanes == 1 && !live[first] && !opened_here(s, first)) {
        memmove(&s->tabs[0], &s->tabs[1], sizeof s->tabs[0] * (size_t)(s->n - 1));
        s->n--;
        s->active = 0;
        term_forget(s->root, first);
    }
    if (others || opened_here(s, s->tabs[0].panes[0])) s->placeholder = false;
    for (int k = 0; k < YC_TERMS; k++) {
        if (live[k] && num[k] > 0) s->names[k] = num[k];
        s->listed[k] = live[k];
    }
}

/* EV_TERM_EXIT i2 (term.c): a terminal closed in another window (or its folder went): its tab here goes too */
void ui_term_closed(int64_t root, int slot) {
    panel_state *s = panel_of(root, false);
    int index, pane;
    if (s && find_slot(s, slot, &index, &pane)) close_pane_as(s, index, pane, false);
    else term_forget(root, slot);
}

/* ---- run configurations ---- */

static const run_config *chosen_run(const panel_state *s) {
    for (int i = 0; i < s->nruns; i++) if (!strcmp(s->runs[i].name, s->selected)) return &s->runs[i];
    return s->nruns ? &s->runs[0] : NULL;
}

static int run_tab(const panel_state *s, const char *name) {
    for (int i = 0; i < s->n; i++) if (!s->tabs[i].server[0] && !strcmp(s->tabs[i].run, name)) return i;
    return -1;
}

/* what the user agrees to: the folder and everything that runs (Winc's approval), as a hash */
static void approval_key(int64_t root, const run_config *r, char out[17]) {
    const char *folder = model_root_path(root);
    if (!folder) folder = "";
    uint64_t h = 1469598103934665603ull;
    const char *parts[4] = { folder, r->command, r->cwd, r->env };
    for (int i = 0; i < 4; i++) {
        for (const char *c = parts[i]; *c; c++) { h ^= (unsigned char)*c; h *= 1099511628211ull; }
        h ^= 0x1f; h *= 1099511628211ull;   /* a separator: text moving between parts is a change */
    }
    yb_snprintf(out, 17, "%016llx", (unsigned long long)h);
}

#define MAX_APPROVED 256
static char approved[MAX_APPROVED][17];
static int napproved;

static bool is_approved(const char *key) {
    for (int i = 0; i < napproved; i++) if (!strcmp(approved[i], key)) return true;
    return false;
}

static void approve(const char *key) {
    if (is_approved(key)) return;
    if (napproved == MAX_APPROVED) { memmove(approved[0], approved[1], sizeof approved[0] * (MAX_APPROVED - 1)); napproved--; }
    yb_snprintf(approved[napproved++], sizeof approved[0], "%s", key);
}

/* for the session: the answers, one a line */
char *ui_term_approvals(void) {
    size_t cap = (size_t)napproved * 17 + 1;
    char *s = malloc(cap);
    if (!s) return NULL;
    s[0] = 0;
    for (int i = 0; i < napproved; i++) { strcat(s, approved[i]); strcat(s, "\n"); }
    return s;
}

void ui_term_approvals_load(const char *text) {
    napproved = 0;
    for (const char *p = text; p && *p && napproved < MAX_APPROVED;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == 16) { memcpy(approved[napproved], p, 16); approved[napproved++][16] = 0; }
        p = e ? e + 1 : p + n;
    }
}

/* run it now: in its own tab, a fresh terminal (its old tab's goes) */
static void start_run(panel_state *s, const run_config *r) {
    int at = run_tab(s, r->name);
    int slot;
    if (at >= 0) {
        slot = s->tabs[at].panes[0];
        term_close(s->root, slot);   /* the old program and its emulator go; the slot is reused */
        s->active = at;
    } else {
        if (s->n >= YC_TERMS || slots_used(s) >= YC_TERMS) { yb_replace(&M.toast_text, TRS(term_too_many, TN("n", YC_TERMS))); M.toast_tone = 0; return; }
        slot = add_terminal(s);
        if (slot < 0) return;
        yb_snprintf(s->tabs[s->active].run, sizeof s->tabs[0].run, "%s", r->name);
    }
    term_set_command(s->root, slot, r->name, r->command, r->cwd, r->env);
    term_focus(s->root, slot);
    ui_term_show(true);
}

static void ask_run(panel_state *s, const run_config *r) {
    char key[17];
    approval_key(s->root, r, key);
    if (is_approved(key)) { start_run(s, r); return; }
    ASK.open = true;
    ASK.root = s->root;
    ASK.run = *r;
    memcpy(ASK.key, key, sizeof key);
}

/* the folder's RK_RUNCONFIGS: "d" or "f", its problems up to \x1e, then a configuration a line
 * (name \t command line \t cwd \t env); parsed once a version */
static void parse_runs(panel_state *s, const ui_res *res) {
    if (s->runs_root == res->key.id && s->runs_ver == res->ver) return;
    s->runs_root = res->key.id;
    s->runs_ver = res->ver;
    s->nruns = 0;
    if (!res->blob) return;
    s->detected = res->blob[0] == 'd';
    const char *nl = strchr(res->blob, '\n'), *rs = nl ? strchr(nl + 1, '\x1e') : NULL;
    if (!nl || !rs) return;
    char *problems = rs > nl + 1 ? yb_strndup(nl + 1, (size_t)(rs - nl - 1)) : NULL;
    for (const char *p = rs + 1; *p && s->nruns < MAX_RUNS;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char row[1500];
        yb_snprintf(row, sizeof row, "%.*s", (int)n, p);
        char *f[4] = { row, NULL, NULL, NULL };
        for (int k = 1; k < 4; k++) { char *tab = f[k - 1] ? strchr(f[k - 1], '\t') : NULL; if (tab) { *tab = 0; f[k] = tab + 1; } }
        if (f[1] && f[1][0] && f[0][0] != '\x01') {   /* (\x01setup: the worktree's, not a configuration) */
            run_config *r = &s->runs[s->nruns++];
            yb_snprintf(r->name, sizeof r->name, "%s", f[0]);
            yb_snprintf(r->command, sizeof r->command, "%s", f[1]);
            yb_snprintf(r->cwd, sizeof r->cwd, "%s", f[2] ? f[2] : ".");
            yb_snprintf(r->env, sizeof r->env, "%s", f[3] ? f[3] : "");
        }
        p = e ? e + 1 : p + n;
    }
    if (problems && strcmp(problems, s->problems)) {   /* told once, until they change */
        yb_snprintf(s->problems, sizeof s->problems, "%s", problems);
        yb_buf shown = { 0 };   /* one a line, each from the core's ids */
        for (const char *p = problems; *p;) {
            const char *e = strchr(p, '\n');
            char *line = yb_strndup(p, e ? (size_t)(e - p) : strlen(p));
            const char *text = yc_tr_core_rot(line);
            if (shown.len) yb_buf_append(&shown, "\n", 1);
            yb_buf_append(&shown, text, strlen(text));
            free(line);
            p = e ? e + 1 : p + strlen(p);
        }
        yb_replace(&M.toast_text, shown.p ? shown.p : "");
        yb_buf_free(&shown);

        M.toast_tone = 2;
    } else if (!problems) s->problems[0] = 0;
    free(problems);
}

void ui_term_run_configs_edited(int64_t root) { ui_tab_open_file(root, ".ycode/run.json", false); }

/* ---- the header ---- */

typedef struct { char title[TERM_NAME_MAX + 8]; bool active, hovered, close_hovered, run, server, bell; } ttab_paint;

static void paint_ttab(cui_ctx *ui, cui_rect r, void *user) {
    const ttab_paint *t = user;
    const kit_palette *p = kit_pal();
    cui_rect pill = { r.x, r.y + (r.h - TAB_H) / 2, r.w, TAB_H };
    if (t->active || t->hovered) cui_draw_rect(ui, pill, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(t->active ? p->selected_inactive : p->hover));
    float tx = pill.x + 10;
    if (t->server) {   /* a server's: two boxes, one on the other */
        float cy = pill.y + pill.h / 2;
        for (int k = 0; k < 2; k++) {
            cui_rect b = { tx, cy - 5 + (float)k * 5.5f, 9, 4.5f };
            cui_draw_rect_border(ui, b, CUI_CORNERS(1.2f), (cui_color){ 0 }, kit_c(p->accent), 1.1f);
        }
        tx += 14;
    } else if (t->run) {   /* a run configuration's tab: a small play mark before its name */
        float cy = pill.y + pill.h / 2;
        kit_stroke s[3] = { { KIT_STROKE_LINE, { tx, cy - 4, tx, cy + 4, 0 } }, { KIT_STROKE_LINE, { tx, cy - 4, tx + 6.5f, cy, 0 } }, { KIT_STROKE_LINE, { tx, cy + 4, tx + 6.5f, cy, 0 } } };
        kit_stroke_draw(ui, s, 3, KIT_STROKE_W, kit_c(p->accent));
        tx += 12;
    }
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ tx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, pill.y, pill.h) }, kit_c(t->active ? p->text : p->text_muted), t->title, -1);
    cui_rect x = { pill.x + pill.w - 22, pill.y + 3, 20, 20 };
    if (t->close_hovered) cui_draw_rect(ui, x, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    if (t->active || t->hovered) kit_icon_close(ui, x.x + 10, x.y + 10, 7, kit_c(t->close_hovered ? p->text : p->text_dim));
    else if (t->bell) cui_draw_rect(ui, (cui_rect){ x.x + 7, x.y + 7, 6, 6 }, CUI_CORNERS(3), kit_c(p->accent));   /* rang while nobody looked */
}

/* the panel's own buttons (Winc's): maximize (two arrows apart), hide (a chevron onto a line), split
 * (a box halved), run (a triangle), stop (a square) */
enum { PB_MAXIMIZE, PB_HIDE, PB_SPLIT, PB_RUN, PB_STOP };
typedef struct { int kind; bool on, hovered, enabled; } pbutton_paint;

static void paint_pbutton(cui_ctx *ui, cui_rect r, void *user) {
    const pbutton_paint *b = user;
    const kit_palette *p = kit_pal();
    bool pressed = b->on && b->kind != PB_MAXIMIZE;   /* maximized shows in the icon, as the C panel's does, not as a pressed button */
    if (b->enabled && (b->hovered || pressed)) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(pressed && !b->hovered ? p->selected_inactive : p->hover));
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    cui_color c = kit_c(!b->enabled ? p->text_dim : b->hovered ? p->text : p->text_muted);
    if (b->kind == PB_MAXIMIZE) {
        kit_icon_maximize(ui, cx, cy, b->on, c);   /* maximized: the heads point in (the C panel's ⤢ too) */
    } else if (b->kind == PB_HIDE) {
        kit_icon_chevron(ui, cx, cy - 1.5f, 7, 1.57079633f, c);
        cui_draw_rect(ui, (cui_rect){ cx - 5, cy + 4.5f, 10, KIT_STROKE_W }, CUI_CORNERS(0.6f), c);
    } else if (b->kind == PB_SPLIT) {
        kit_stroke s[5] = { { KIT_STROKE_LINE, { cx - 6, cy - 5, cx + 6, cy - 5, 0 } }, { KIT_STROKE_LINE, { cx + 6, cy - 5, cx + 6, cy + 5, 0 } },
                           { KIT_STROKE_LINE, { cx + 6, cy + 5, cx - 6, cy + 5, 0 } }, { KIT_STROKE_LINE, { cx - 6, cy + 5, cx - 6, cy - 5, 0 } },
                           { KIT_STROKE_LINE, { cx, cy - 5, cx, cy + 5, 0 } } };
        kit_stroke_draw(ui, s, 5, KIT_STROKE_W, c);
    } else if (b->kind == PB_RUN) {
        cui_color g = b->enabled ? kit_c(p->diff_added.mark) : c;
        kit_stroke s[3] = { { KIT_STROKE_LINE, { cx - 3.5f, cy - 5, cx - 3.5f, cy + 5, 0 } }, { KIT_STROKE_LINE, { cx - 3.5f, cy - 5, cx + 5, cy, 0 } },
                           { KIT_STROKE_LINE, { cx - 3.5f, cy + 5, cx + 5, cy, 0 } } };
        kit_stroke_draw(ui, s, 3, KIT_STROKE_W + 0.25f, g);
    } else {
        cui_draw_rect(ui, (cui_rect){ cx - 4.5f, cy - 4.5f, 9, 9 }, CUI_CORNERS(1.5f), b->enabled ? kit_c(p->error) : c);
    }
}

static bool pbutton(cui_ctx *ui, const char *id, int kind, bool on, bool enabled, const char *tip) {
    pbutton_paint b = { kind, on, kit_hovering(ui, id), enabled };
    cui_canvas_result r = kit_painted(ui, id, CUI_PX(KIT_BUTTON_SMALL), CUI_PX(KIT_BUTTON_SMALL), paint_pbutton, &b, sizeof b);
    if (b.hovered && tip) kit_tooltip(ui, tip, UI_K_NONE);
    return r.clicked && enabled;
}

/* the configuration chosen, as a small menu button (its name, a chevron) */
typedef struct { char label[64]; bool hovered, open, none; } runmenu_paint;

static void paint_runmenu(cui_ctx *ui, cui_rect r, void *user) {
    const runmenu_paint *m = user;
    const kit_palette *p = kit_pal();
    if (m->hovered || m->open) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(m->open ? p->selected_inactive : p->hover));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 8, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(m->none ? p->text_dim : p->text_muted),
                  m->label, -1);
    kit_icon_chevron(ui, r.x + r.w - 11, r.y + r.h / 2, 6, 1.57079633f, kit_c(p->text_dim));
}

static void run_controls(cui_ctx *ui, panel_state *s) {
    const run_config *r = chosen_run(s);
    runmenu_paint mp;
    memset(&mp, 0, sizeof mp);
    yb_snprintf(mp.label, sizeof mp.label, "%s", r ? r->name : TR(term_run));
    mp.none = !r;
    mp.hovered = kit_hovering(ui, "run-menu-btn");
    mp.open = cui_popover_is_open(ui, "run-menu");
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, mp.label, -1).width + 8 + 22;
    if (w > 180) w = 180;
    if (kit_painted(ui, "run-menu-btn", CUI_PX(w), CUI_PX(KIT_BUTTON_SMALL), paint_runmenu, &mp, sizeof mp).clicked) {
        ui_res_refresh(ui_rkey(RK_RUNCONFIGS, s->root));   /* the file may have changed */
        cui_popover_toggle(ui, "run-menu");
    }
    if (mp.hovered) kit_tooltip(ui, s->detected ? TR(term_configs_detected) : TR(term_configs_file), UI_K_NONE);
    if (kit_popover_begin_ex(ui, "run-menu", &(kit_popover_opts){ .placement = CUI_PLACE_TOP_END, .width = 280 })) {
        for (int i = 0; i < s->nruns; i++) {
            cui_push_id_int(ui, i);
            if (kit_menu_item(ui, s->runs[i].name, .checked = &s->runs[i] == r)) {
                yb_snprintf(s->selected, sizeof s->selected, "%s", s->runs[i].name);
                cui_popover_close(ui, "run-menu");
            }
            cui_pop_id(ui);
        }
        if (!s->nruns) kit_text(ui, TR(term_none_recognized), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        kit_menu_separator(ui);
        if (kit_menu_item(ui, TR(term_edit_configs))) {
            ui_cmd(CMD_RUN_CONFIGS, 0, s->root, NULL, NULL, 0, 0);
            cui_popover_close(ui, "run-menu");
        }
        kit_popover_end(ui);
    }
    int at = r ? run_tab(s, r->name) : -1;
    bool running = at >= 0 && term_is_running(s->root, s->tabs[at].panes[0]);
    char tip[96];
    if (running) TRF(tip, sizeof tip, term_run_again_named, TS("name", r ? r->name : ""));
    else TRF(tip, sizeof tip, term_run_named, TS("name", r ? r->name : ""));
    if (pbutton(ui, "run-start", PB_RUN, false, r != NULL, r ? tip : TR(term_no_config))) ask_run(s, r);
    if (running && pbutton(ui, "run-stop", PB_STOP, false, true, TR(term_stop))) term_stop(s->root, s->tabs[at].panes[0]);
}

/* room for one more tab, a first shell nobody opened given up for it; false: none (said) */
static bool make_room(panel_state *s) {
    if (s->n >= YC_TERMS || slots_used(s) >= YC_TERMS) { yb_replace(&M.toast_text, TRS(term_too_many, TN("n", YC_TERMS))); M.toast_tone = 0; return false; }
    if (s->placeholder && s->n == 1 && !opened_here(s, s->tabs[0].panes[0])) { term_forget(s->root, s->tabs[0].panes[0]); s->n = 0; }
    return true;
}

bool ui_term_open_at(int64_t root, int64_t at, const char *name) {
    panel_state *s = root ? panel_of(root, true) : NULL;
    int slot = s && make_room(s) ? add_terminal(s) : -1;
    if (slot < 0) return false;
    yb_snprintf(s->tabs[s->active].at, sizeof s->tabs[0].at, "%s", name);
    s->tabs[s->active].at_root = at;
    term_set_at(root, slot, at);
    term_focus(root, slot);
    ui_term_show(true);
    return true;
}

/* a server's terminal, in a tab of its own (more than one to a server may be open) */
static bool open_server(panel_state *s, const char *id, const char *name) {
    int slot = make_room(s) ? add_terminal(s) : -1;
    if (slot < 0) return false;
    term_tab *tab = &s->tabs[s->active];
    yb_snprintf(tab->run, sizeof tab->run, "%s", name);
    yb_snprintf(tab->server, sizeof tab->server, "%s", id);
    term_set_server(s->root, slot, id);
    term_focus(s->root, slot);
    ui_term_show(true);
    return true;
}
bool ui_term_open_server(int64_t root, const char *id, const char *name) { return root && open_server(panel_of(root, true), id, name); }

#define MENU_SERVERS 8   /* in the menu beside "+": the last used; the others through "Connect to Server..." */
/* the servers beside "+": only when there are any */
static void server_menu(cui_ctx *ui, panel_state *s, bool room) {
    const ui_srv *v;
    int n = ui_srv_list(&v, NULL), top[MENU_SERVERS], nt = 0;
    if (!n) return;
    kit_dropdown(ui, "term-servers", .icon = CUI_ICON_CHEVRON_DOWN, .tip = TR(term_servers), .placement = CUI_PLACE_TOP_START, .width = 240) {
        for (int i = 0; i < n; i++) {   /* the latest first */
            int at = nt;
            while (at > 0 && v[top[at - 1]].last_at < v[i].last_at) at--;
            if (at >= MENU_SERVERS) continue;
            if (nt < MENU_SERVERS) nt++;
            for (int k = nt - 1; k > at; k--) top[k] = top[k - 1];
            top[at] = i;
        }
        for (int k = 0; k < nt; k++) {
            cui_push_id_int(ui, k);
            if (kit_menu_item(ui, v[top[k]].name, .disabled = !room)) open_server(s, v[top[k]].id, v[top[k]].name);
            cui_pop_id(ui);
        }
        kit_menu_separator(ui);
        if (kit_menu_item(ui, TR(cmd_server_connect), .disabled = !room)) ui_server_connect_open();
        if (kit_menu_item(ui, TR(cmd_servers))) { ui_servers_show(NULL); ui_settings_open(SET_PAGE_SERVERS); }
    }
}

static void header(cui_ctx *ui, panel_state *s) {
    cui_vec2 m = cui_mouse_pos(ui);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(HEADER), .align = CUI_ALIGN_CENTER, .pad_x = 6, .gap = 4) {
        int close_index = test_close && s->n ? s->active : -1;
        test_close = false;
        for (int i = 0; i < s->n; i++) {
            ttab_paint tp;
            memset(&tp, 0, sizeof tp);
            char full[TERM_NAME_MAX + 8];
            tab_title(s, &s->tabs[i], full, sizeof full);
            kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, full, TAB_TITLE_W, false, tp.title, sizeof tp.title);
            tp.active = i == s->active;
            tp.server = s->tabs[i].server[0] != 0;
            tp.run = s->tabs[i].run[0] != 0 && !tp.server;
            tp.bell = !tp.active && tab_bell(s, &s->tabs[i]);
            char id[16];
            yb_snprintf(id, sizeof id, "ttab-%d", s->tabs[i].panes[0]);
            tp.hovered = kit_hovering(ui, id);
            cui_rect last = cui_get_rect(ui, cui_make_id(ui, id));
            cui_rect x = { last.x + last.w - 22, last.y + (last.h - TAB_H) / 2 + 3, 20, 20 };
            tp.close_hovered = tp.hovered && m.x >= x.x && m.x < x.x + x.w && m.y >= x.y && m.y < x.y + x.h;
            float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, tp.title, -1).width + 10 + 28 + (tp.run ? 12 : tp.server ? 14 : 0);
            if (w < 96) w = 96;
            cui_canvas_result r = kit_painted(ui, id, CUI_PX(w), CUI_PX(HEADER), paint_ttab, &tp, sizeof tp);
            if (tp.hovered && strcmp(full, tp.title)) kit_tooltip(ui, full, 0);   /* cut: the whole name on hover */
            if (r.clicked) {
                if (tp.close_hovered) close_index = i;
                else { s->active = i; term_focus(s->root, s->tabs[i].panes[s->tabs[i].focus]); }
            }
        }
        bool room = s->n < YC_TERMS && slots_used(s) < YC_TERMS;
        if (room && kit_tool(ui, "term-new", KIT_TOOL_PLUS, false, true, 0, TR(term_new), KIT_BUTTON_SMALL, KIT_BUTTON_SMALL)) {
            int slot = add_terminal(s);
            if (slot >= 0) follow_member(s, &s->tabs[s->active], slot);
        }
        server_menu(ui, s, room);
        const term_tab *front = &s->tabs[s->active];
        if (pbutton(ui, "term-split", PB_SPLIT, false, room && !front->run[0] && front->npanes < MAX_SPLIT, TR(term_split))) split_terminal(s);
        cui_box(ui, .width = CUI_FILL) {}
        run_controls(ui, s);
        cui_gap(ui, 4);
        if (!ui_term_in_panel() && pbutton(ui, "term-max", PB_MAXIMIZE, maximized, true, maximized ? TR(term_restore) : TR(term_maximize)))
            maximized = !maximized;   /* C: the panel's own ⤢ */
        if (pbutton(ui, "term-hide", PB_HIDE, false, true, ui_tip(TR(term_hide), UI_K_TERMINAL))) ui_term_show(false);
        if (close_index >= 0) close_tab(s, close_index);
    }
}

/* ---- the panes ---- */

typedef struct { char title[TERM_NAME_MAX]; bool focused, hovered, close_hovered; } pane_bar_paint;

static void paint_pane_bar(cui_ctx *ui, cui_rect r, void *user) {
    const pane_bar_paint *b = user;
    const kit_palette *p = kit_pal();
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + 10, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                  kit_c(b->focused ? p->text : p->text_dim), b->title, -1);
    cui_rect x = { r.x + r.w - 22, r.y + 2, 20, 20 };
    if (b->close_hovered) cui_draw_rect(ui, x, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    if (b->hovered) kit_icon_close(ui, x.x + 10, x.y + 10, 6, kit_c(b->close_hovered ? p->text : p->text_dim));
}

static void paint_divider(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), kit_c(kit_pal()->border));
}

static void panes(cui_ctx *ui, panel_state *s, float height) {
    term_tab *tab = &s->tabs[s->active];
    if (tab->npanes <= 1) { term_view(ui, s->root, tab->panes[0], height); return; }
    int close = -1;
    cui_vec2 m = cui_mouse_pos(ui);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(height), .gap = 0) {   /* side by side, 1 px apart (Winc's pane_cards) */
        for (int k = 0; k < tab->npanes; k++) {
            cui_push_id_int(ui, tab->panes[k]);
            if (k) cui_canvas(ui, "pane-gap", CUI_PX(1), CUI_FILL, paint_divider, NULL, 0);
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
                pane_bar_paint b;
                memset(&b, 0, sizeof b);
                char full[TERM_NAME_MAX];
                slot_title(s, tab->panes[k], full, sizeof full);
                b.focused = k == tab->focus;
                b.hovered = kit_hovering(ui, "pane-bar");
                cui_rect last = cui_get_rect(ui, cui_make_id(ui, "pane-bar"));
                kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, full, last.w > 60 ? last.w - 40 : TAB_TITLE_W, false, b.title, sizeof b.title);
                b.close_hovered = b.hovered && m.x >= last.x + last.w - 22;
                cui_canvas_result r = kit_painted(ui, "pane-bar", CUI_FILL, CUI_PX(PANE_BAR), paint_pane_bar, &b, sizeof b);
                if (r.clicked) {
                    if (b.close_hovered) close = k;
                    else { tab->focus = k; term_focus(s->root, tab->panes[k]); }
                }
                term_view(ui, s->root, tab->panes[k], height - PANE_BAR);
                if (term_has_focus(s->root, tab->panes[k])) tab->focus = k;   /* clicked into */
            }
            cui_pop_id(ui);
        }
    }
    if (test_close_pane) { close = tab->npanes - 1; test_close_pane = false; }
    if (close >= 0) close_pane(s, s->active, close);
}

/* ---- the panel ---- */

/* the panel's height: the user's, within the window (Winc's MIN_HEIGHT and EDITOR_MIN); maximized
 * or not (chrome.c grows it from this to the whole column) */
bool ui_term_panel_maximized(void) { return maximized; }

float ui_term_panel_height(float available) {   /* available: the content column, less the gap */
    float most = available - 120;
    float h = M.term_height > 0 ? M.term_height : 242;
    if (h > most) h = most;
    if (h < 96) h = 96;
    return h;
}

static void approval_dialog(cui_ctx *ui) {
    if (!ASK.open) return;
    kit_dialog(ui, TR(term_ask_title), &ASK.open, .width = 520, .description = TR(term_ask_desc)) {
        char where[300];
        TRF(where, sizeof where, term_in, TS("dir", strcmp(ASK.run.cwd, ".") ? ASK.run.cwd : TR(term_project_folder)));
        kit_text(ui, ASK.run.command, .small = true, .mono = true, .fill = true);
        kit_text(ui, where, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        if (ASK.run.env[0]) {
            char env[600];
            TRF(env, sizeof env, term_with, TS("env", ASK.run.env));
            for (char *c = env; *c; c++) if (*c == '\x1f') *c = ' ';
            kit_text(ui, env, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) ASK.open = false;
            if (kit_button(ui, "Run", TR(term_run),
 KIT_BUTTON_PRIMARY, true)) {
                approve(ASK.key);
                start_run(panel_of(ASK.root, true), &ASK.run);
                ASK.open = false;
            }
        }
    }
}

void ui_term_panel(cui_ctx *ui, int64_t root, float height) {
    if (!root) return;
    panel_state *s = panel_of(root, true);
    if (root != YC_ROOT_HOME) parse_runs(s, ui_res_use(ui_rkey(RK_RUNCONFIGS, root), YC_PRIO_PREFETCH));   /* (the home folder's: none) */
    const ui_res *terms = ui_res_use(ui_rkey(RK_TERMS, root), YC_PRIO_VISIBLE);
    sync_terms(s, terms);
    /* a new panel's first terminal waits for the list (one running elsewhere is shown instead of starting another) */
    bool wait = s->placeholder && !s->terms_seen && terms->state != RS_ERROR;
    if (wait) {
        if (!s->wait_since) s->wait_since = cui_time(ui);
        wait = cui_time(ui) - s->wait_since < TERMS_WAIT;
        if (wait) cui_request_wakeup(ui, 0.1f);
    }
    if (s->placeholder && s->n && !opened_here(s, s->tabs[0].panes[0])) follow_member(s, &s->tabs[0], s->tabs[0].panes[0]);
    cui_push_id_int(ui, (int)root);
    header(ui, s);
    if (wait) kit_skeleton(ui, "term-wait", 3, 18, 0, s->wait_since);
    else if (s->n > 0) panes(ui, s, height - HEADER);
    cui_pop_id(ui);
    approval_dialog(ui);
}

/* the terminal with the keyboard: the panel's active one, for ⌘J and the self test */
int ui_term_active_slot(int64_t root) {
    panel_state *s = panel_of(root, false);
    return s && s->n ? s->tabs[s->active].panes[s->tabs[s->active].focus] : 0;
}

void ui_term_panel_focus(int64_t root) { term_focus(root, ui_term_active_slot(root)); }

/* self test: one more terminal, the tabs, splitting, the run configurations */
int ui_term_test_add(int64_t root) { panel_state *s = panel_of(root, true); int slot = add_terminal(s); if (slot >= 0) follow_member(s, &s->tabs[s->active], slot); return s->n; }
int ui_term_test_tabs(int64_t root) { panel_state *s = panel_of(root, false); return s ? s->n : 0; }
int ui_term_test_split(int64_t root) { panel_state *s = panel_of(root, true); split_terminal(s); return s->tabs[s->active].npanes; }
int ui_term_test_runs(int64_t root) { panel_state *s = panel_of(root, false); return s ? s->nruns : -1; }
bool ui_term_test_run(int64_t root, const char *name) {   /* as the Run button: true when it asks first */
    panel_state *s = panel_of(root, true);
    for (int i = 0; i < s->nruns; i++)
        if (!strcmp(s->runs[i].name, name)) { yb_snprintf(s->selected, sizeof s->selected, "%s", name); ask_run(s, &s->runs[i]); return ASK.open; }
    return false;
}
void ui_term_test_approve(void) {
    if (!ASK.open) return;
    approve(ASK.key);
    start_run(panel_of(ASK.root, true), &ASK.run);
    ASK.open = false;
}
int ui_term_test_run_tab(int64_t root, const char *name) {   /* the slot of a configuration's tab, -1 none */
    panel_state *s = panel_of(root, false);
    int at = s ? run_tab(s, name) : -1;
    return at >= 0 ? s->tabs[at].panes[0] : -1;
}
void ui_term_test_click_close(void) { test_close = true; }
void ui_term_test_close_pane(void) { test_close_pane = true; }
int ui_term_test_panes(int64_t root) { panel_state *s = panel_of(root, false); return s && s->n ? s->tabs[s->active].npanes : 0; }
void ui_term_test_maximize(bool on) { maximized = on; }
void ui_term_test_close_active(int64_t root) { panel_state *s = panel_of(root, false); if (s && s->n) close_tab(s, s->active); }
bool ui_term_test_has_slot(int64_t root, int slot) { panel_state *s = panel_of(root, false); return s && find_slot(s, slot, NULL, NULL); }
void ui_term_test_activate(int64_t root, int slot) {
    panel_state *s = panel_of(root, false);
    int i;
    if (s && find_slot(s, slot, &i, NULL)) { s->active = i; term_focus(root, slot); }
}
void ui_term_test_close_slot(int64_t root, int slot) {
    panel_state *s = panel_of(root, false);
    int i, k;
    if (s && find_slot(s, slot, &i, &k)) close_pane(s, i, k);
}
/* the folders no project or thread is on any more: their panels and emulators go (the core ends their
 * shells: termhost.c yc_term_reclaim). After EV_THREAD_GONE and EV_PROJECT_GONE. */
void ui_term_reclaim(void) {
    for (int i = 0; i < npanels;) {
        if (model_root_in_use(panels[i].root)) { i++; continue; }
        term_forget(panels[i].root, -1);
        panels[i] = panels[--npanels];
    }
}

/* worktree step 6: the folder's run.json "worktree.setup" (RK_RUNCONFIGS' \x01setup line): true with it in cmd, its wait,
 * and whether the person agreed to it already (approved by the same hash as a configuration: the folder, the command) */
bool ui_term_setup(int64_t root, char *cmd, size_t cap, bool *wait, bool *agreed) {
    const ui_res *res = ui_res_use(ui_rkey(RK_RUNCONFIGS, root), YC_PRIO_PREFETCH);
    const char *at = res->blob ? strstr(res->blob, "\x01setup\t") : NULL;   /* (after "\n" or the problems' \x1e) */
    if (!at) return false;
    at += 7;
    const char *tab = strchr(at, '\t'), *nl = strchr(at, '\n');
    if (!tab || (nl && tab > nl)) return false;
    yb_snprintf(cmd, cap, "%.*s", (int)(tab - at), at);
    *wait = tab[1] != '0';
    run_config r;
    memset(&r, 0, sizeof r);
    yb_snprintf(r.command, sizeof r.command, "%s", cmd);
    yb_snprintf(r.cwd, sizeof r.cwd, "worktree-setup");
    char key[17];
    approval_key(root, &r, key);
    *agreed = is_approved(key);
    return true;
}

void ui_term_setup_agree(int64_t root, const char *cmd) {
    run_config r;
    memset(&r, 0, sizeof r);
    yb_snprintf(r.command, sizeof r.command, "%s", cmd);
    yb_snprintf(r.cwd, sizeof r.cwd, "worktree-setup");
    char key[17];
    approval_key(root, &r, key);
    approve(key);
}
