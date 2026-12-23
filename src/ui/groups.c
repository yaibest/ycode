/* Project groups in the read model (plan 26 step 3, docs/design/group/group.md): EV_GROUP, the command and its answers, and
 * which folder the file, search and Git views are on: with a group in front, the member chosen there. (Views: groupview.c.) */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdlib.h>
#include <string.h>

void ui_group_free(ui_project *p) {
    for (int i = 0; i < p->nmembers; i++) free(p->members[i].name);
    free(p->members);
    p->members = NULL;
    p->nmembers = 0;
}

void ui_group_take(const yc_msg *m) {
    ui_project *p = model_project(m->project);
    if (!p) return;
    ui_group_free(p);
    p->members = calloc(YC_GROUP_MEMBERS, sizeof *p->members);
    if (!p->members) abort();
    const char *s = m->blob, *end = s ? s + m->nblob : NULL;
    while (s && s < end && p->nmembers < YC_GROUP_MEMBERS) {
        const char *nl = memchr(s, '\n', (size_t)(end - s)), *stop = nl ? nl : end, *tab = memchr(s, '\t', (size_t)(stop - s));
        long long id = 0;
        for (const char *c = s; tab && c < tab && *c >= '0' && *c <= '9' && id < INT64_MAX / 10 - 9; c++) id = id * 10 + (*c - '0');
        if (tab && id > 0) p->members[p->nmembers++] = (ui_member){ id, yb_strndup(tab + 1, (size_t)(stop - tab - 1)) };
        s = stop + 1;
    }
}

bool ui_group_has(const ui_project *g, int64_t project) {
    for (int i = 0; g && i < g->nmembers; i++) if (g->members[i].id == project) return true;
    return false;
}

/* ---- the folder the views are on ---- */

ui_project *ui_group_in_front(void) {
    ui_project *g = model_current_project();
    return g && g->group && model_current_root() == g->root ? g : NULL;
}

ui_project *ui_group_view_member(const ui_project *g) {
    if (g->view_member == UI_GROUP_OWN) return NULL;
    ui_project *p = ui_group_has(g, g->view_member) ? model_project(g->view_member) : NULL;
    for (int i = 0; i < g->nmembers && !p; i++) p = model_project(g->members[i].id);   /* (the first on the list, till one is chosen) */
    return p;
}

int64_t model_view_root(void) {
    const ui_project *g = ui_group_in_front(), *p = g ? ui_group_view_member(g) : NULL;
    return p ? p->root : model_current_root();
}

bool ui_group_root(const ui_project *g, int64_t root) {
    for (int i = 0; g && root && i < g->nmembers; i++) { const ui_project *p = model_project(g->members[i].id); if (p && p->root == root) return true; }
    return false;
}

/* ---- the command ---- */

#define WAITS 4   /* answers kept: one dialog is open at a time; past them the oldest forgotten */
static struct { int seq, result; int64_t id; char why[256]; bool came; } W[WAITS];
static int seq, next_wait;

int ui_group_send(int what, int64_t id, const char *name, const int64_t *members, int n, int64_t space) {
    yb_buf b = { 0 };
    yb_buf_append(&b, "[", 1);
    for (int i = 0; i < n; i++) {
        char one[32];
        yb_buf_append(&b, one, (size_t)yb_snprintf(one, sizeof one, i ? ",%lld" : "%lld", (long long)members[i]));
    }
    yb_buf_append(&b, "]", 1);
    yc_msg *m = yc_msg_new(CMD_GROUP);
    m->i1 = what;
    m->seq = ++seq;
    m->project = id;
    m->ver = (uint64_t)space;
    m->s1 = yb_strdup(name);
    m->s2 = yb_buf_take(&b);
    yc_core_send(m);
    int k = next_wait++ % WAITS;
    memset(&W[k], 0, sizeof W[k]);
    W[k].seq = seq;
    return seq;
}

void ui_group_done(const yc_msg *m) {
    for (int i = 0; i < WAITS; i++) {
        if (W[i].seq != m->seq || W[i].came) continue;
        W[i].came = true;
        W[i].result = m->i1;
        W[i].id = m->project;
        yb_snprintf(W[i].why, sizeof W[i].why, "%s", m->s1 ? m->s1 : "");
    }
}

bool ui_group_answer(int asked, int *result, int64_t *id, const char **why) {
    for (int i = 0; i < WAITS; i++)
        if (asked && W[i].seq == asked && W[i].came) { *result = W[i].result; *id = W[i].id; *why = W[i].why; return true; }
    return false;
}
