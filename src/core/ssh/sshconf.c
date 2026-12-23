/* The names of the person's ssh configuration, and `ssh -G`'s answer (sshconf.h). */
#include "core/ssh/sshconf.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <glob.h>
#endif

void yc_sshconf_free(yc_sshconf *c) {
    for (int i = 0; i < c->n; i++) free(c->names[i]);
    free(c->names);
    memset(c, 0, sizeof *c);
}

bool yc_sshconf_name_ok(const char *s) {   /* (no quote or shell character either: ssh gives it to a ProxyCommand's shell as %n) */
    size_t n = s ? strlen(s) : 0;
    if (!n || n >= YC_SSH_HOST || *s == '-' || !yb_utf8_valid(s, n)) return false;
    for (; *s; s++) if ((unsigned char)*s <= 32 || *s == 127 || strchr("*?!'\"`$\\;&<>|(){}#", *s)) return false;
    return true;
}

static void add(yc_sshconf *c, const char *name) {
    for (int i = 0; i < c->n; i++) if (!strcmp(c->names[i], name)) return;
    if (c->n >= YC_SSHCONF_NAMES) { c->more++; return; }
    if (!(c->n & (c->n - 1))) c->names = yb_realloc(c->names, (size_t)(c->n ? c->n * 2 : 1) * sizeof *c->names);
    c->names[c->n++] = yb_strdup(name);
}

/* a line's next word at *p before e: "…" kept whole, a # at its start the rest a comment. false: no more, or too long */
static bool word(const char **p, const char *e, char *out, size_t cap) {
    const char *s = *p;
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\f')) s++;
    if (s >= e || *s == '#') { *p = e; return false; }
    size_t n = 0;
    bool q = false, fits = true;
    for (; s < e; s++) {
        if (*s == '"') { q = !q; continue; }
        if (!q && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\f')) break;
        if (!*s || n + 1 >= cap) { fits = false; continue; }
        out[n++] = *s;
    }
    out[fits ? n : 0] = 0;   /* (one too long, or with a NUL in it: empty, no name) */
    *p = s;
    return true;
}

void yc_sshconf_scan(yc_sshconf *c, const char *text, size_t n, void (*include)(void *u, const char *pattern), void *u) {
    const char *end = text + n;
    for (const char *p = text; p < end;) {
        const char *e = memchr(p, '\n', (size_t)(end - p));
        if (!e) e = end;
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\f')) p++;
        const char *k = p;
        while (p < e && *p != ' ' && *p != '\t' && *p != '=' && *p != '\r' && *p != '"') p++;
        size_t nk = (size_t)(p - k);
        while (p < e && (*p == ' ' || *p == '\t')) p++;
        if (p < e && *p == '=') p++;
        char w[YC_SSH_PATH];
        if (nk == 4 && !strncasecmp(k, "host", 4)) {
            while (word(&p, e, w, sizeof w)) if (yc_sshconf_name_ok(w)) add(c, w);
        } else if (nk == 7 && !strncasecmp(k, "include", 7)) {
            while (word(&p, e, w, sizeof w)) if (w[0] && include) include(u, w);
        } else if (nk == 5 && !strncasecmp(k, "match", 5)) {
            while (word(&p, e, w, sizeof w)) if (!strcasecmp(w, "exec") || !strncasecmp(w, "exec=", 5) || !strcasecmp(w, "!exec")) c->match_exec = true;
        }
        p = e < end ? e + 1 : end;
    }
}

/* ---- the files (the pool) ---- */

typedef struct { yc_sshconf *c; int depth; } walk;

static void read_one(yc_sshconf *c, const char *path, int depth);

static void on_include(void *u, const char *pat) {
    walk *w = u;
    if (w->depth + 1 >= YC_SSHCONF_DEPTH) { w->c->cut = true; return; }
    char *p = NULL;   /* (a relative one is in ~/.ssh, as ssh has it) */
    if (*pat == '~') p = yb_path_expand(pat);
    else if (yb_path_absolute(pat)) p = yb_strdup(pat);
    else { const char *h = yb_home_dir(); if (h) p = yb_printf("%s/.ssh/%s", h, pat); }
    if (!p) return;
#ifndef _WIN32
    glob_t g;
    memset(&g, 0, sizeof g);
    if (glob(p, 0, NULL, &g) == 0) for (size_t i = 0; i < g.gl_pathc && !w->c->cut; i++) read_one(w->c, g.gl_pathv[i], w->depth + 1);
    globfree(&g);
#else
    if (!strpbrk(p, "*?[")) read_one(w->c, p, w->depth + 1);   /* (no glob there: a pattern is ssh's to follow; its names are typed by hand) */
    else w->c->cut = true;
#endif
    free(p);
}

static void read_one(yc_sshconf *c, const char *path, int depth) {
    if (c->files >= YC_SSHCONF_FILES || c->bytes >= YC_SSHCONF_BYTES) { c->cut = true; return; }
    size_t n = 0;
    char *t = yb_fs_read(path, YC_SSHCONF_BYTES - c->bytes, &n);
    if (!t) return;
    c->files++;
    c->bytes += n;
    if (!depth) c->found = true;
    walk w = { c, depth };
    yc_sshconf_scan(c, t, n, on_include, &w);
    free(t);
}

void yc_sshconf_walk(yc_sshconf *c, const char *path) { if (path) read_one(c, path, 0); }

char *yc_sshconf_path(void) {
    const char *t = getenv("YCODE_SSH_CONFIG");
    if (t && *t) return yb_strdup(t);
    const char *h = yb_home_dir();
    return h ? yb_printf("%s/.ssh/config", h) : NULL;
}

/* ---- ssh -G ---- */

bool yc_ssh_g_read(const char *text, size_t n, yc_ssh_g *g) {
    memset(g, 0, sizeof *g);
    const char *end = text + n;
    for (const char *p = text; p < end;) {
        const char *e = memchr(p, '\n', (size_t)(end - p)), *next;
        if (!e) e = end;
        next = e < end ? e + 1 : end;
        while (e > p && e[-1] == '\r') e--;
        const char *sp = memchr(p, ' ', (size_t)(e - p));
        size_t nk = sp ? (size_t)(sp - p) : 0, nv = sp ? (size_t)(e - sp - 1) : 0;
        if (nk && nv && nv < YC_SSH_PATH && !memchr(sp, 0, nv + 1)) {
            char v[YC_SSH_PATH];
            memcpy(v, sp + 1, nv);
            v[nv] = 0;
#define IS(name) (nk == sizeof name - 1 && !memcmp(p, name, nk))
            if (IS("user") && nv < sizeof g->user) memcpy(g->user, v, nv + 1);
            else if (IS("hostname") && nv < sizeof g->host) memcpy(g->host, v, nv + 1);
            else if (IS("port")) { int x = 0; for (const char *c = v; *c >= '0' && *c <= '9' && x < 100000; c++) x = x * 10 + (*c - '0'); g->port = x >= 1 && x <= 65535 ? x : 0; }
            else if (IS("identityfile")) { if (!g->keys++) memcpy(g->key, v, nv + 1); }
            else if (IS("proxyjump") && nv < sizeof g->jump && strcmp(v, "none")) memcpy(g->jump, v, nv + 1);
            else if (IS("proxycommand") && strcmp(v, "none")) memcpy(g->proxy, v, nv + 1);
            else if (IS("userknownhostsfile")) {   /* several, by spaces: the first (a path with a space is quoted) */
                char *q = v, *z;
                if (*q == '"' && (z = strchr(q + 1, '"'))) { *z = 0; q++; }
                else if ((z = strchr(q, ' ')) && z[1] != 0) *z = 0;
                yb_snprintf(g->known, sizeof g->known, "%s", q);
            }
#undef IS
        }
        p = next;
    }
    return g->host[0] != 0;
}
