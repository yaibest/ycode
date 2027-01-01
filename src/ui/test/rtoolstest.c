/* The self test of a remote environment's files and ports (YCODE_SELFTEST_RTOOLS=<ssh target or direct:...>; docs/remote.md
 * "文件和端口"; tests/rtools-ui-check.sh sets the far side up): the row, a folder let go over the remote project's tree, a
 * big one with the connection broken meanwhile, one of theirs brought here, the page's two tabs, a localhost link asked
 * about and opened, one nobody answers, the ports after another environment and back. YCODE_RTOOLS_ONLY=no: a device
 * that may only look, or an old host: what is said. YCODE_RTOOLS_ONLY=shots: the page with many files, in the theme
 * YCODE_RTOOLS_DARK says. YCODE_RTOOLS_ONLY=away: the far side is really another computer (its files are not looked at
 * from here; what was put there is compared once it was brought back), no terminal. Each step waits for what it needs. */
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "ui/desk/rtools.h"
#include "ui/env.h"
#include "ui/model.h"
#include "ui/settings.h"
#include "ui/term/term.h"
#include "ui/test/selftest.h"
#include "client/res.h"
#include "client/term.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif

static int ph;
static double at;
static char env_id[24];
static ui_rtools_look L;

static void go(int to) { ph = to; at = yb_now(); }
static double past(void) { return yb_now() - at; }
static bool up(void) { return M.env[0] && yc_link_state() == YC_LINK_UP && M.core.remote && M.nprojects > 0; }
static int fail(const char *what) {
    fprintf(stderr, "selftest: rtools failed at %d: %s (tasks %d going %d done %d failed %d asks %d moved %llu, rules %d listening %d, no \"%s\", said \"%s\", first wrong \"%s\")\n", ph, what,
            L.tasks, L.going, L.done, L.failed, L.asks, L.moved, L.rules, L.listening, ui_rtools_no(), L.said, L.why);
    selftest_shot("rtools-fail");
    return -1;
}

static bool get(const char *url, char *out, size_t cap) {   /* what a browser of this computer would get */
    char cmd[600];
    yb_snprintf(cmd, sizeof cmd, "curl -s --noproxy \"*\" -m 6 \"%s\"", url);
    FILE *f = popen(cmd, "r");
    size_t n = f ? fread(out, 1, cap - 1, f) : 0;
    out[n] = 0;
    return f && pclose(f) == 0;
}

static bool same(const char *a, const char *b) {   /* (two files, by their bytes) */
    size_t n = 0, m = 0;
    char *x = yb_fs_read(a, 256u << 20, &n), *y = yb_fs_read(b, 256u << 20, &m);
    bool r = x && y && n == m && !memcmp(x, y, n);
    free(x);
    free(y);
    return r;
}
static bool same_in(const char *a, const char *b, const char *name) {
    char *x = yb_printf("%s/%s", a, name), *y = yb_printf("%s/%s", b, name);
    bool r = same(x, y);
    free(x);
    free(y);
    return r;
}

static const char *ev(const char *n) { const char *v = getenv(n); return v ? v : ""; }

/* 1 done, -1 failed, 0 going (each frame; busy: a screenshot is waited for) */
int ui_rtools_selftest(cui_ctx *ui, bool busy) {
    static float x, y;
    static char url[256], text[400], before[256];
    static int web, nobody;
    const char *drop = ev("YCODE_RTOOLS_DROP"), *big = ev("YCODE_RTOOLS_BIG"), *only = ev("YCODE_RTOOLS_ONLY");
    if (busy) return 0;
    ui_rtools_test_look(&L);
    const char *there = up() && M.projects[0].path ? M.projects[0].path : "";
    static unsigned long long moved;   /* a file under way is waited for as long as its bytes go on: on a busy computer they are slow */
    static double moved_at;
    if (L.moved != moved) { moved = L.moved; moved_at = yb_now(); }
    if (ph && (past() > 600 || (past() > 60 && yb_now() - moved_at > 60))) return fail("too long");
    switch (ph) {
    case 0:
        if (!M.nprojects) return 0;
        sscanf(ev("YCODE_RTOOLS_PORTS"), "%d,%d", &web, &nobody);
        if (*ev("YCODE_RTOOLS_DARK")) ui_pref_set(PREF_THEME, atoi(ev("YCODE_RTOOLS_DARK")));
        if (ui_rtools_has()) return fail("a row for this computer");
        if (!strncmp(ev("YCODE_SELFTEST_RTOOLS"), "ycode://pair/", 13)) {   /* on a platform: its config first, then the link */
            size_t n = 0;
            char *config = yb_fs_read(ev("YCODE_SELFTEST_PLATFORM"), 1 << 16, &n);
            if (config) ui_env_add_platform(config);
            free(config);
            go(200);
            return 0;
        }
        ui_env_add("Far computer", getenv("YCODE_SELFTEST_RTOOLS"), true);
        go(1);
        return 0;
    case 200: {
        int r = ui_env_pair_link(ev("YCODE_SELFTEST_RTOOLS"), "Far computer");
        if (r == 1) { go(1); return 0; }
        return r < 0 ? fail("the pairing link") : 0;
    }
    case 1:
        if (!up() || past() < 1.0) return 0;
        yb_snprintf(env_id, sizeof env_id, "%s", M.env);
        if (!ui_rtools_has()) return fail("no row");
        if (!strcmp(only, "no")) { go(50); return 0; }
        if (!strcmp(only, "lowered")) {   /* the grade taken away meanwhile, there; then a new connection */
            if (!yb_fs_write_file(ev("YCODE_RTOOLS_CUT"), "x", 1, 0644, NULL)) return fail("no way to ask for it");
            go(40);
            return 0;
        }
        if (*ui_rtools_no()) return fail("not to be used");
        if (!strcmp(only, "shots")) { go(60); return 0; }
        M.sidebar_view = VIEW_FILES; M.sidebar_shown = true;
        go(2);
        return 0;
    case 2:   /* let go over a folder of the remote project's tree */
        if (!ui_files_test_row_point("docs", &x, &y)) return 0;
        cui_input_file_hover(ui, true, x, y);
        go(3);
        return 0;
    case 3: if (past() < 0.3) return 0; selftest_shot("rtools-drop"); go(4); return 0;
    case 4: cui_input_file_drop(ui, &drop, 1, x, y); go(5); return 0;
    case 5: {
        if (!strstr(L.said, "Copied") && !strstr(L.said, "files copied")) return L.failed ? fail("the drop") : 0;
        char *a = yb_printf("%s/docs/%s", there, yb_basename(drop));
        bool ok = !strcmp(only, "away") || (same_in(drop, a, "a b.txt") && same_in(drop, a, "in/x1.txt"));
        free(a);
        fprintf(stderr, "selftest: rtools drop=%d said=%s seconds=%.1f\n", ok, L.said, past());
        if (!ok) return fail("the dropped folder is not there");
        go(6);
        return 0;
    }
    case 6: if (past() < 0.4) return 0; selftest_shot("rtools-dropped"); go(7); return 0;
    case 7:   /* a big file, the connection broken off in the middle */
        if (!*big) { go(12); return 0; }
        if (!ui_rtools_put(&big, 1, there)) return fail("the big one not begun");
        go(8);
        return 0;
    case 8: {
        char *part = yb_printf("%s", ev("YCODE_RTOOLS_CUT"));   /* a file: whoever is outside breaks the connection when it is there */
        if (past() > 0.25 && L.going && *part) { yb_fs_write_file(part, "x", 1, 0644, NULL); go(9); }
        else if (!*part || L.done > 1) go(10);
        free(part);
        return 0;
    }
    case 9: if (up()) return past() > 50 ? fail("never broken off") : 0;
        fprintf(stderr, "selftest: rtools broken=1 going=%d seconds=%.1f\n", L.going, past());
        if (!L.going) return fail("it was over before");
        go(10);
        return 0;
    case 10: {
        if (L.failed) return fail("the big one");
        if (!up() || L.going) return 0;
        char *a = yb_printf("%s/%s", there, yb_basename(big));
        bool ok = same(big, a);
        free(a);
        fprintf(stderr, "selftest: rtools big=%d seconds=%.1f\n", ok, past());
        if (!ok) return fail("the big one is not the same");
        go(11);
        return 0;
    }
    case 11: go(12); return 0;
    case 12: {   /* one of theirs, by its row's menu's way */
        char *a = yb_printf("%s/docs", there);
        const char *p = a;
        bool b = ui_rtools_get(&p, 1);
        free(a);
        if (!b) return fail("not brought");
        go(13);
        return 0;
    }
    case 13: {
        if (!strstr(L.said, "downloads") || strstr(L.said, "Copying")) return L.failed ? fail("bringing it") : 0;
        char *a = !strcmp(only, "away") ? yb_strndup(drop, (size_t)(yb_basename(drop) - drop)) : yb_printf("%s/docs", there), *b = yb_printf("%s/docs", ev("YCODE_RTOOLS_DOWN")), *f = yb_printf("%s/in/x2.txt", yb_basename(drop));
        bool ok = same_in(a, b, f);
        fprintf(stderr, "selftest: rtools get=%d said=%s\n", ok, L.said);
        free(a); free(b); free(f);
        if (!ok) return fail("not in the downloads");
        go(14);
        return 0;
    }
    case 14:   /* its menu */
        if (!ui_files_test_row_point("docs", &x, &y)) return 0;
        cui_input_mouse_move(ui, x, y);
        go(15);
        return 0;
    case 15: cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true); go(16); return 0;
    case 16: cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false); go(17); return 0;
    case 17: if (past() < 0.3) return 0; selftest_shot("rtools-menu"); go(18); return 0;
    case 18: cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_mouse_move(ui, 2, 2); ui_rtools_open(RTOOLS_FILES); go(19); return 0;
    case 19: if (past() < 1.5) return 0; if (!ui_rtools_shown() || !ui_desk_shown()) return fail("the page"); selftest_shot("rtools-files"); go(20); return 0;
    case 20: ui_rtools_leave(); go(*ev("YCODE_RTOOLS_ONLY") ? 21 : 80); return 0;
    /* the address in a terminal there: marked with the key held, clicked; from its menu */
    case 80: M.term_open = true; go(81); return 0;
    case 81: {
        int64_t root = M.projects[0].root;
        int slot = ui_term_active_slot(root);
        if (past() < 1.5 || term_fed(root, slot) == 0) return 0;
        char cmd[200];
        yb_snprintf(cmd, sizeof cmd, "printf '\\n   Local: http://localhost:%d/page.txt?%%0200d\\n' 7; printf '\\033]8;;http://127.0.0.1:%d/page.txt\\033\\\\the %%s\\033]8;;\\033\\\\\\n' docs\r", web, web);
        yc_msg *m = yc_msg_new(CMD_TERM_INPUT);
        m->thread = root; m->i3 = slot; m->s1 = yb_strdup(cmd); m->i1 = (int)strlen(cmd);
        yc_core_send(m);
        go(82);
        return 0;
    }
    case 82: {   /* (the wrapped address' second row: the zeros) */
        int col, row;
        int64_t root = M.projects[0].root;
        if (past() < 1.0 || !term_test_find(root, ui_term_active_slot(root), "00000000000000000007", &col, &row) || !term_test_cell_point(root, ui_term_active_slot(root), (float)col + 3.5f, row, &x, &y)) return 0;
        cui_input_mouse_move(ui, x, y);
        cui_input_key(ui, CUI_KEY_NONE, true, CUI_MOD_PRIMARY);
        go(83);
        return 0;
    }
    case 83: if (past() < 0.4) return 0; selftest_shot("rtools-term-link"); go(84); return 0;
    case 84: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); go(85); return 0;
    case 85: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); cui_input_key(ui, CUI_KEY_NONE, true, 0); go(86); return 0;
    case 86:
        if (!L.ask_open) return past() > 3 ? fail("the terminal's link not taken") : 0;
        ui_rtools_test_answer(false);
        go(87);
        return 0;
    case 87: {   /* one its program linked (OSC 8), by the menu */
        int col, row;
        int64_t root = M.projects[0].root;
        if (past() < 0.5 || !term_test_find(root, ui_term_active_slot(root), "the docs", &col, &row) || !term_test_cell_point(root, ui_term_active_slot(root), (float)col + 3.5f, row, &x, &y)) return 0;
        cui_input_mouse_move(ui, x, y);
        go(88);
        return 0;
    }
    case 88: if (past() < 0.1) return 0; cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true); go(89); return 0;
    case 89: cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false); go(90); return 0;
    case 90: if (past() < 0.4) return 0; selftest_shot("rtools-term-menu"); go(91); return 0;
    case 91: cui_input_key(ui, CUI_KEY_DOWN, true, 0); cui_input_key(ui, CUI_KEY_DOWN, false, 0); go(93); return 0;   /* its first row */
    case 93: if (past() < 0.1) return 0; cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); go(92); return 0;
    case 92:
        if (!L.ask_open) return past() > 3 ? fail("the terminal's menu") : 0;
        fprintf(stderr, "selftest: rtools terminal=1\n");
        ui_rtools_test_answer(false);
        M.term_open = false;
        go(21);
        return 0;
    /* a localhost link: asked about, mapped, opened here */
    case 21:
        if (past() < 0.5) return 0;
        yb_snprintf(url, sizeof url, "http://localhost:%d/page.txt", web);
        ui_open_url(url);
        go(22);
        return 0;
    case 22: if (!L.ask_open) return fail("not asked"); if (past() < 0.5) return 0; selftest_shot("rtools-link"); go(23); return 0;
    case 23: ui_rtools_test_answer(true); go(24); return 0;
    case 24:
        if (!L.last_url[0]) return past() > 10 ? fail("not opened") : 0;
        yb_snprintf(url, sizeof url, "%s", L.last_url);
        if (!get(url, text, sizeof text) || strcmp(text, "a page there\n")) return fail("no page through it");
        fprintf(stderr, "selftest: rtools link=1 url=%s rules=%d listening=%d\n", url, L.rules, L.listening);
        ui_open_url(ev("YCODE_RTOOLS_LINK2"));   /* the same port once more: no question */
        ui_rtools_test_look(&L);
        if (L.ask_open) return fail("asked again");
        go(25);
        return 0;
    case 25:   /* one that nobody listens on there */
        if (past() < 1.0) return 0;
        yb_snprintf(before, sizeof before, "%s", L.last_url);
        yb_snprintf(url, sizeof url, "http://127.0.0.1:%d", nobody);
        ui_open_url(url);
        ui_rtools_test_answer(true);
        go(26);
        return 0;
    case 26: if (!strcmp(L.last_url, before)) return 0; get(L.last_url, text, sizeof text); go(27); return 0;
    case 27:
        if (!strstr(L.said, "Nothing listens")) return past() > 8 ? fail("nobody there: not said") : 0;
        fprintf(stderr, "selftest: rtools nobody=1 said=%s\n", L.said);
        selftest_shot("rtools-nobody");
        go(28);
        return 0;
    case 28: ui_rtools_open(RTOOLS_PORTS); go(29); return 0;
    case 29: if (past() < 1.2) return 0; selftest_shot("rtools-ports"); go(30); return 0;
    case 30:   /* this computer, and back: its ports kept, listened on again only then */
        yb_snprintf(url, sizeof url, "http://localhost:%d/page.txt", web);
        ui_env_switch(NULL);
        go(31);
        return 0;
    case 31:
        if (M.env[0] || past() < 1.5) return 0;
        if (ui_rtools_has() || ui_rtools_shown()) return fail("still there on this computer");
        { ui_rtools_look l; ui_rtools_test_look(&l); if (l.rules || l.listening) return fail("ports of another"); }
        if (ui_rtools_link(url)) return fail("a link of this computer's taken");
        ui_env_switch(env_id);
        go(32);
        return 0;
    case 32: if (!up() || L.listening < 2) return 0; ui_open_url(url); go(33); return 0;
    case 33:
        if (L.ask_open) return fail("asked after coming back");
        if (past() < 0.5) return 0;
        if (!get(L.last_url, text, sizeof text) || strcmp(text, "a page there\n")) return past() > 8 ? fail("no page after coming back") : 0;
        fprintf(stderr, "selftest: rtools back=1 rules=%d listening=%d\n", L.rules, L.listening);
        return 1;

    case 40: if (!up() || !*ui_rtools_no()) return 0; go(50); return 0;

    case 50:   /* not to be used: said by the row, the page, the link and the drop */
        if (!*ui_rtools_no()) return fail("nothing said");
        yb_snprintf(url, sizeof url, "http://localhost:%d/", web ? web : 3000);
        ui_open_url(url);
        ui_rtools_test_look(&L);
        if (L.ask_open || !strstr(L.said, ui_rtools_no())) return fail("the link");
        fprintf(stderr, "selftest: rtools no said=%s\n", L.said);
        if (ui_rtools_put(&drop, 1, there)) return fail("a drop taken");
        ui_rtools_open(RTOOLS_FILES);
        go(51);
        return 0;
    case 51: if (past() < 0.8) return 0; selftest_shot(*ev("YCODE_RTOOLS_SHOT") ? ev("YCODE_RTOOLS_SHOT") : "rtools-no"); go(52); return 0;
    case 52: ui_rtools_test_look(&L); if (L.tasks || L.rules) return fail("something begun"); return 1;

    case 60: ui_rtools_open(RTOOLS_FILES); go(61); return 0;
    case 61:
        if (past() < 1.0) return 0;
        ui_rtools_put(&drop, 1, there);
        yb_snprintf(url, sizeof url, "http://localhost:%d/page.txt", web);
        ui_open_url(url);
        go(62);
        return 0;
    case 62: if (past() < 0.6) return 0; selftest_shot("rtools-shot-link"); go(63); return 0;
    case 63: ui_rtools_test_answer(true); go(64); return 0;
    case 64: if (past() < 1.5 || L.going) return 0; selftest_shot("rtools-shot-files"); go(65); return 0;
    case 65: drop = ev("YCODE_RTOOLS_DROP2"); ui_rtools_put(&drop, 1, there); go(66); return 0;   /* the same names, other files */
    case 66: if (!L.asks || past() < 0.6) return 0; selftest_shot("rtools-shot-asks"); go(67); return 0;
    case 67:
        for (int i = 0; i < 6; i++) { char u[64]; yb_snprintf(u, sizeof u, "http://localhost:%d/", 41001 + i); if (ui_rtools_link(u)) ui_rtools_test_answer(true); }
        ui_rtools_open(RTOOLS_PORTS);
        go(68);
        return 0;
    case 68: if (past() < 1.5) return 0; selftest_shot("rtools-shot-ports"); go(69); return 0;
    case 69: M.sidebar_shown = false; go(70); return 0;
    case 70: if (past() < 0.8) return 0; selftest_shot("rtools-shot-ports-wide"); go(71); return 0;
    case 71: return 1;
    }
    return 0;
}
