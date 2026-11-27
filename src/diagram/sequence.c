/* Mermaid sequence diagrams: participants and actors (declared, or as messages name them), messages
 * (->, -->, ->>, -->>, -x, --x, -), --), <<->>, a + or - for activations), activate / deactivate,
 * notes (left of, right of, over one or two), blocks (loop, alt / else, opt, par / and, critical /
 * option, break, rect) to any depth, autonumber, title. box ... end around participants is skipped.
 * Columns as wide as their names and the messages between them need; a row per event, down. */
#include "diagram/kinds.h"
#include <stdlib.h>
#include <string.h>

#define SQ_PARTS 64
#define SQ_EVENTS 1024
#define SQ_DEPTH 16

enum { EV_MSG, EV_NOTE, EV_OPEN, EV_ELSE, EV_CLOSE, EV_ACT, EV_DEACT };
typedef struct { int id, idn, text, tn; bool actor; float w, h, cx; } sq_part;
typedef struct { int kind, a, b, text, tn; bool dashed; int end0, end1, act; int side; /* note: 0 left, 1 right, 2 over */ int num; } sq_ev;

typedef struct {
    yc_dtext t;
    sq_part p[SQ_PARTS];
    int np;
    sq_ev ev[SQ_EVENTS];
    int nev;
    int title, titlen;
    bool cut, autonumber;
} sq;

static int part_of(sq *q, const char *s, const char *e, bool make) {
    s = yc_dp_skip(s, e); e = yc_dp_rtrim(s, e);
    if (e - s >= 2 && *s == '"' && e[-1] == '"') { s++; e--; }
    if (s >= e) return -1;
    for (int i = 0; i < q->np; i++) if (q->p[i].idn == e - s && !memcmp(q->t.buf + q->p[i].id, s, (size_t)(e - s))) return i;
    if (!make) return -1;
    if (q->np == SQ_PARTS) { q->cut = true; return -1; }
    int id = yc_dt_raw(&q->t, s, (int)(e - s));
    if (id < 0) { q->cut = true; return -1; }
    sq_part *pp = &q->p[q->np];
    memset(pp, 0, sizeof *pp);
    pp->id = id; pp->idn = (int)(e - s); pp->text = id; pp->tn = pp->idn;
    return q->np++;
}

static sq_ev *event(sq *q, int kind) {
    if (q->nev == SQ_EVENTS) { q->cut = true; return NULL; }
    sq_ev *ev = &q->ev[q->nev++];
    memset(ev, 0, sizeof *ev);
    ev->kind = kind; ev->text = -1; ev->a = ev->b = -1;
    return ev;
}

static const char *colon(const char *s, const char *e) { const char *c = memchr(s, ':', (size_t)(e - s)); return c ? c : e; }

static void text_after(sq *q, sq_ev *ev, const char *c, const char *e) { if (c < e) { int len; ev->text = yc_dt_add(&q->t, c + 1, e, &len); ev->tn = len; } }

/* a message line: from, arrow, to, ":" text */
static bool message(sq *q, const char *s, const char *e) {
    static const struct { const char *arrow; bool dashed; int end0, end1; } A[] = {
        { "<<-->>", true, YC_DE_ARROW, YC_DE_ARROW }, { "<<->>", false, YC_DE_ARROW, YC_DE_ARROW }, { "-->>", true, YC_DE_NONE, YC_DE_ARROW },
        { "->>", false, YC_DE_NONE, YC_DE_ARROW }, { "--x", true, YC_DE_NONE, YC_DE_CROSS }, { "-x", false, YC_DE_NONE, YC_DE_CROSS },
        { "--)", true, YC_DE_NONE, YC_DE_OPEN }, { "-)", false, YC_DE_NONE, YC_DE_OPEN }, { "-->", true, YC_DE_NONE, YC_DE_NONE },
        { "->", false, YC_DE_NONE, YC_DE_NONE } };
    const char *c = colon(s, e);
    for (const char *p = s; p < c; p++) {
        if (*p != '-' && *p != '<') continue;
        for (size_t k = 0; k < sizeof A / sizeof A[0]; k++) {
            if (!yc_dp_starts(p, c, A[k].arrow)) continue;
            const char *t = p + strlen(A[k].arrow);
            int act = 0;
            t = yc_dp_skip(t, c);
            if (t < c && (*t == '+' || *t == '-')) { act = *t == '+' ? 1 : -1; t++; }
            int a = part_of(q, s, p, true), b = part_of(q, t, c, true);
            if (a < 0 || b < 0) return true;
            sq_ev *ev = event(q, EV_MSG);
            if (!ev) return true;
            ev->a = a; ev->b = b; ev->dashed = A[k].dashed; ev->end0 = A[k].end0; ev->end1 = A[k].end1; ev->act = act;
            text_after(q, ev, c, e);
            return true;
        }
        break;
    }
    return false;
}

bool yc_dg_sequence(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    sq *q = calloc(1, sizeof *q);
    if (!q) return false;
    q->title = -1;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    int depth = 0;   /* blocks and boxes open: a box's end is its own */
    int stack[SQ_DEPTH + 64];
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (yc_dp_word(s, e, "create") || yc_dp_word(s, e, "destroy")) { s = yc_dp_skip(s + (yc_dp_word(s, e, "create") ? 6 : 7), e); if (yc_dp_word(s, e, "destroy")) continue; }
        if (yc_dp_word(s, e, "participant") || yc_dp_word(s, e, "actor")) {
            bool actor = *s == 'a';
            const char *p = yc_dp_skip(s + (actor ? 5 : 11), e), *as = yc_dp_find(p, e, " as ");
            int v = part_of(q, p, as ? as : e, true);
            if (v < 0) continue;
            q->p[v].actor = actor;
            if (as) { int len, at = yc_dt_add(&q->t, as + 4, e, &len); if (at >= 0) { q->p[v].text = at; q->p[v].tn = len; } }
            continue;
        }
        if (yc_dp_word(s, e, "autonumber")) { q->autonumber = true; continue; }
        if (yc_dp_word(s, e, "title")) { int len; q->title = yc_dt_add(&q->t, s + 5 + (s + 5 < e && s[5] == ':'), e, &len); q->titlen = len; continue; }
        if (yc_dp_word(s, e, "box")) { if (depth < SQ_DEPTH + 64) stack[depth++] = 1; continue; }
        if (yc_dp_word(s, e, "activate") || yc_dp_word(s, e, "deactivate")) {
            bool on = *s == 'a';
            int v = part_of(q, s + (on ? 8 : 10), e, true);
            sq_ev *ev = v >= 0 ? event(q, on ? EV_ACT : EV_DEACT) : NULL;
            if (ev) ev->a = v;
            continue;
        }
        if (yc_dp_word(s, e, "Note") || yc_dp_word(s, e, "note")) {
            const char *p = yc_dp_skip(s + 4, e), *c = colon(p, e);
            int side = yc_dp_word(p, c, "left") ? 0 : yc_dp_word(p, c, "right") ? 1 : 2;
            int skip = side == 0 ? 4 : side == 1 ? 5 : yc_dp_word(p, c, "over") ? 4 : 0;   /* only the word that is there */
            p = yc_dp_skip(p + skip, c);
            if (yc_dp_word(p, c, "of")) p = yc_dp_skip(p + 2, c);
            if (p > c) p = c;
            const char *comma = memchr(p, ',', (size_t)(c - p));
            int a = part_of(q, p, comma ? comma : c, true), b = comma ? part_of(q, comma + 1, c, true) : a;
            sq_ev *ev = a >= 0 ? event(q, EV_NOTE) : NULL;
            if (!ev) continue;
            ev->a = a; ev->b = b >= 0 ? b : a; ev->side = side;
            text_after(q, ev, c, e);
            continue;
        }
        static const char *const OPEN[] = { "loop", "alt", "opt", "par", "critical", "break", "rect" };
        static const char *const ELSE[] = { "else", "and", "option" };
        bool done = false;
        for (size_t k = 0; k < sizeof OPEN / sizeof OPEN[0] && !done; k++)
            if (yc_dp_word(s, e, OPEN[k])) {
                sq_ev *ev = event(q, EV_OPEN);
                if (ev) {
                    size_t kl = strlen(OPEN[k]);
                    int len, at = yc_dt_raw(&q->t, OPEN[k], (int)kl);
                    ev->a = at; ev->b = (int)kl;   /* the block's word */
                    if (k != 6) { at = yc_dt_add(&q->t, s + kl, e, &len); ev->text = at; ev->tn = len; }
                    ev->side = k == 6;   /* a rect: tinted, no label */
                }
                if (depth < SQ_DEPTH + 64) stack[depth++] = 0;
                done = true;
            }
        for (size_t k = 0; k < sizeof ELSE / sizeof ELSE[0] && !done; k++)
            if (yc_dp_word(s, e, ELSE[k])) {
                sq_ev *ev = event(q, EV_ELSE);
                if (ev) { int len, at = yc_dt_add(&q->t, s + strlen(ELSE[k]), e, &len); ev->text = at; ev->tn = len; }
                done = true;
            }
        if (done) continue;
        if (yc_dp_word(s, e, "end")) {
            if (depth > 0 && stack[--depth] == 1) continue;   /* a box's */
            event(q, EV_CLOSE);
            continue;
        }
        message(q, s, e);
    }
    if (!q->np) { free(q); return false; }
    /* participants' boxes */
    for (int i = 0; i < q->np; i++) {
        sq_part *pp = &q->p[i];
        float tw, th;
        measure(user, q->t.buf + pp->text, pp->tn, YC_DT_BOLD, 160, &tw, &th);
        pp->w = tw + 28 < 90 ? 90 : tw + 28;
        pp->h = th + 18 + (pp->actor ? 36 : 0);
    }
    float head_h = 0;
    for (int i = 0; i < q->np; i++) if (q->p[i].h > head_h) head_h = q->p[i].h;
    /* columns: apart enough for the names, then for each message's label and note between them */
    static float need[SQ_PARTS];
    for (int i = 0; i < q->np; i++) need[i] = 0;
    int num = 0;
    for (int k = 0; k < q->nev; k++) {
        sq_ev *ev = &q->ev[k];
        if (ev->kind == EV_MSG && q->autonumber) ev->num = ++num;
        if ((ev->kind != EV_MSG && ev->kind != EV_NOTE) || ev->a < 0) continue;
        float tw = 0, th = 0;
        if (ev->text >= 0) measure(user, q->t.buf + ev->text, ev->tn, ev->kind == EV_NOTE ? YC_DT_SMALL : YC_DT_NORMAL, 220, &tw, &th);
        if (ev->kind == EV_MSG && q->autonumber) tw += 26;
        int a = ev->a < ev->b ? ev->a : ev->b, b = ev->a < ev->b ? ev->b : ev->a;
        if (ev->kind == EV_MSG && a == b && a + 1 < q->np) { if (need[a + 1] < tw + 50) need[a + 1] = tw + 50; }   /* to its own: to the right */
        else if (ev->kind == EV_NOTE && ev->side == 1 && a + 1 < q->np) { if (need[a + 1] < tw + 40) need[a + 1] = tw + 40; }
        else if (ev->kind == EV_NOTE && ev->side == 0 && a > 0) { if (need[a] < tw + 40) need[a] = tw + 40; }
        else if (b > a) { float per = (tw + 40) / (float)(b - a); for (int i = a + 1; i <= b; i++) if (need[i] < per) need[i] = per; }
    }
    float x = 0;
    for (int i = 0; i < q->np; i++) {
        float gap = i ? q->p[i - 1].w / 2 + q->p[i].w / 2 + 40 : q->p[0].w / 2;
        if (i && need[i] > gap) gap = need[i];
        x += gap;
        q->p[i].cx = x;
    }
    /* the events down */
    yc_ds_init(sc);
    float top = 0;
    if (q->title >= 0) {
        float tw, th;
        measure(user, q->t.buf + q->title, q->titlen, YC_DT_TITLE, 0, &tw, &th);
        yc_ds_text(sc, q->p[0].cx - q->p[0].w / 2, 0, x + q->p[q->np - 1].w / 2, th, q->t.buf + q->title, q->titlen, YC_DT_TITLE, YC_DA_CENTER, YC_DC_TEXT);
        top = th + 14;
    }
    float y = top + head_h + 16, left = q->p[0].cx - q->p[0].w / 2 - 12, right = q->p[q->np - 1].cx + q->p[q->np - 1].w / 2 + 12;
    float act_y[SQ_PARTS][SQ_DEPTH];
    int act_n[SQ_PARTS];
    memset(act_n, 0, sizeof act_n);
    struct { float y; int open; } blk[SQ_DEPTH];
    int nb = 0;
    /* lines, labels and blocks are put after the rows are known: kept here (indices into sc) */
    static struct { int kind, a; float y0, y1, x; } acts[SQ_EVENTS];
    int nacts = 0;
    static struct { float x0, x1, y0, y1; int word, wn, text, tn; bool rect; int depth; float seps[16]; int sept[16], sepn[16], nsep; } blocks[SQ_EVENTS];
    int nblocks = 0;
    static struct { float x0, x1, y, w, h; int ev; } msgs[SQ_EVENTS];
    int nmsgs = 0;
    for (int k = 0; k < q->nev; k++) {
        sq_ev *ev = &q->ev[k];
        if (ev->kind == EV_ACT) {   /* (a message's + starts at its arrow, below) */
            int v = ev->a;
            if (v >= 0 && act_n[v] < SQ_DEPTH) act_y[v][act_n[v]++] = y;
            continue;
        }
        if (ev->kind == EV_DEACT) {
            int v = ev->a;
            if (v >= 0 && act_n[v] > 0 && nacts < SQ_EVENTS) { acts[nacts].a = v; acts[nacts].y0 = act_y[v][--act_n[v]]; acts[nacts].y1 = y; acts[nacts].kind = act_n[v]; nacts++; }
            continue;
        }
        if (ev->kind == EV_MSG) {
            float tw = 0, th = 0;
            if (ev->text >= 0) measure(user, q->t.buf + ev->text, ev->tn, YC_DT_NORMAL, 220, &tw, &th);
            y += (th > 0 ? th : 4) + 8;
            if (nmsgs < SQ_EVENTS) { msgs[nmsgs].ev = k; msgs[nmsgs].y = y; msgs[nmsgs].w = tw; msgs[nmsgs].h = th; nmsgs++; }
            y += ev->a == ev->b ? 34 : 14;
            if (ev->act > 0 && ev->b >= 0 && act_n[ev->b] < SQ_DEPTH) act_y[ev->b][act_n[ev->b]++] = y - (ev->a == ev->b ? 34 : 14);
            if (ev->act < 0) {
                int v = ev->a;
                if (v >= 0 && act_n[v] > 0 && nacts < SQ_EVENTS) { acts[nacts].a = v; acts[nacts].y0 = act_y[v][--act_n[v]]; acts[nacts].y1 = y - 14; acts[nacts].kind = act_n[v]; nacts++; }
            }
            continue;
        }
        if (ev->kind == EV_NOTE) {
            float tw = 0, th = 0;
            if (ev->text >= 0) measure(user, q->t.buf + ev->text, ev->tn, YC_DT_SMALL, 220, &tw, &th);
            float w = tw + 20, h = th + 14, nx;
            const sq_part *pa = &q->p[ev->a], *pb = &q->p[ev->b];
            if (ev->side == 0) nx = pa->cx - 12 - w;
            else if (ev->side == 1) nx = pa->cx + 12;
            else { float c0 = pa->cx < pb->cx ? pa->cx : pb->cx, c1 = pa->cx < pb->cx ? pb->cx : pa->cx; if (c1 - c0 + 40 > w) w = c1 - c0 + 40; nx = (c0 + c1) / 2 - w / 2; }
            y += 8;
            yc_ds_box(sc, YC_DS_NOTE, nx, y, w, h, YC_DC_NOTE, YC_DC_NOTE, ev->text >= 0 ? q->t.buf + ev->text : NULL, ev->tn, YC_DT_SMALL, 220);
            y += h + 8;
            continue;
        }
        if (ev->kind == EV_OPEN) {
            y += 10;
            if (nb < SQ_DEPTH && nblocks < SQ_EVENTS) {
                blk[nb].y = y; blk[nb].open = nblocks;
                blocks[nblocks].word = ev->a; blocks[nblocks].wn = ev->b; blocks[nblocks].text = ev->text; blocks[nblocks].tn = ev->tn;
                blocks[nblocks].rect = ev->side == 1; blocks[nblocks].depth = nb; blocks[nblocks].y0 = y; blocks[nblocks].nsep = 0;
                blocks[nblocks].x0 = left + (float)nb * 8; blocks[nblocks].x1 = right - (float)nb * 8;
                nblocks++; nb++;
            }
            y += ev->side == 1 ? 6 : 26;
            continue;
        }
        if (ev->kind == EV_ELSE) {
            y += 10;
            if (nb > 0) { int b = blk[nb - 1].open, m = blocks[b].nsep; if (m < 16) { blocks[b].seps[m] = y; blocks[b].sept[m] = ev->text; blocks[b].sepn[m] = ev->tn; blocks[b].nsep++; } }
            y += 24;
            continue;
        }
        if (ev->kind == EV_CLOSE) {
            y += 8;
            if (nb > 0) { nb--; blocks[blk[nb].open].y1 = y; }
            y += 6;
            continue;
        }
    }
    while (nb > 0) { nb--; blocks[blk[nb].open].y1 = y; }   /* an unclosed block: to the end */
    for (int v = 0; v < q->np; v++) while (act_n[v] > 0 && nacts < SQ_EVENTS) { acts[nacts].a = v; acts[nacts].y0 = act_y[v][--act_n[v]]; acts[nacts].y1 = y; acts[nacts].kind = act_n[v]; nacts++; }
    float bottom = y + 16;
    /* blocks first (under everything), then lifelines, activations, messages, the participants */
    int notes_end = sc->n;   /* the notes were put while going down: moved after the blocks below */
    static yc_ditem notes[SQ_EVENTS];
    int nnotes = notes_end < SQ_EVENTS ? notes_end : SQ_EVENTS;
    memcpy(notes, sc->item, sizeof(yc_ditem) * (size_t)nnotes);
    sc->n = 0;
    if (q->title >= 0 && nnotes) { sc->item[sc->n++] = notes[0]; }   /* the title stays first */
    for (int b = 0; b < nblocks; b++) {
        float x0 = blocks[b].x0, x1 = blocks[b].x1, y0 = blocks[b].y0, y1 = blocks[b].y1;
        if (blocks[b].rect) { yc_ds_box(sc, YC_DS_RECT, x0, y0, x1 - x0, y1 - y0, YC_DC_CLUSTER, YC_DC_NONE, NULL, 0, YC_DT_SMALL, 0); continue; }
        yc_ds_box(sc, YC_DS_RECT, x0, y0, x1 - x0, y1 - y0, YC_DC_NONE, YC_DC_GRID, NULL, 0, YC_DT_SMALL, 0);
        float ww, wh;
        measure(user, q->t.buf + blocks[b].word, blocks[b].wn, YC_DT_BOLD, 0, &ww, &wh);
        yc_ds_box(sc, YC_DS_RECT, x0, y0, ww + 16, 20, YC_DC_GRID, YC_DC_GRID, q->t.buf + blocks[b].word, blocks[b].wn, YC_DT_BOLD, 0);
        if (blocks[b].text >= 0) yc_ds_text(sc, x0 + ww + 24, y0 + 1, x1 - x0 - ww - 32, 18, q->t.buf + blocks[b].text, blocks[b].tn, YC_DT_SMALL, YC_DA_LEFT, YC_DC_TEXT_MUTED);
        for (int m = 0; m < blocks[b].nsep; m++) {
            float sy = blocks[b].seps[m], P[4] = { x0, sy, x1, sy };
            yc_ds_line(sc, P, 2, YC_DC_GRID, true, false, YC_DE_NONE, YC_DE_NONE, false);
            if (blocks[b].sept[m] >= 0) yc_ds_text(sc, x0 + 8, sy + 3, x1 - x0 - 16, 18, q->t.buf + blocks[b].sept[m], blocks[b].sepn[m], YC_DT_SMALL, YC_DA_LEFT, YC_DC_TEXT_MUTED);
        }
    }
    float life0 = top + head_h;
    for (int i = 0; i < q->np; i++) { float P[4] = { q->p[i].cx, life0, q->p[i].cx, bottom }; yc_ds_line(sc, P, 2, YC_DC_GRID, true, false, YC_DE_NONE, YC_DE_NONE, false); }
    for (int a = 0; a < nacts; a++) {
        float cx = q->p[acts[a].a].cx + (float)acts[a].kind * 4;
        float ah = acts[a].y1 - acts[a].y0 > 6 ? acts[a].y1 - acts[a].y0 : 6;
        yc_ds_box(sc, YC_DS_RECT, cx - 5, acts[a].y0, 10, ah, YC_DC_BG, YC_DC_NONE, NULL, 0, YC_DT_SMALL, 0);   /* opaque: the lifeline not through it */
        yc_ds_box(sc, YC_DS_RECT, cx - 5, acts[a].y0, 10, ah, YC_DC_NODE, YC_DC_ACCENT, NULL, 0, YC_DT_SMALL, 0);
    }
    for (int k = q->title >= 0 ? 1 : 0; k < nnotes && sc->n < YC_DS_ITEMS; k++) sc->item[sc->n++] = notes[k];
    for (int m = 0; m < nmsgs; m++) {
        const sq_ev *ev = &q->ev[msgs[m].ev];
        float ax = q->p[ev->a].cx, bx = q->p[ev->b].cx, my = msgs[m].y;
        if (ev->a == ev->b) {   /* to its own: out and back on its right */
            float P[8] = { ax, my, ax + 40, my, ax + 40, my + 22, ax + 6, my + 22 };
            yc_ds_line(sc, P, 4, YC_DC_TEXT, ev->dashed, false, ev->end0, ev->end1, false);
            if (ev->text >= 0) yc_ds_text(sc, ax + 8, my - msgs[m].h - 4, msgs[m].w + 4, msgs[m].h, q->t.buf + ev->text, ev->tn, YC_DT_NORMAL, YC_DA_LEFT, YC_DC_TEXT);
        } else {
            float dir = bx > ax ? 1 : -1, P[4] = { ax + dir * 5, my, bx - dir * 5, my };
            yc_ds_line(sc, P, 2, YC_DC_TEXT, ev->dashed, false, ev->end0, ev->end1, false);
            float cx = (ax + bx) / 2;
            if (ev->text >= 0) yc_ds_text(sc, cx - msgs[m].w / 2 - 2, my - msgs[m].h - 4, msgs[m].w + 4, msgs[m].h, q->t.buf + ev->text, ev->tn, YC_DT_NORMAL, YC_DA_CENTER, YC_DC_TEXT);
        }
        if (ev->num) {   /* autonumber: a small numbered disc at the start */
            char nb2[12];
            int nl = 0, v = ev->num;
            char rev[12];
            while (v > 0 && nl < 10) { rev[nl++] = (char)('0' + v % 10); v /= 10; }
            for (int i = 0; i < nl; i++) nb2[i] = rev[nl - 1 - i];
            yc_ds_box(sc, YC_DS_CIRCLE, ax - 9, my - 9, 18, 18, YC_DC_ACCENT, YC_DC_ACCENT, nb2, nl, YC_DT_SMALL, 0);
            if (sc->n) sc->item[sc->n - 1].tcolor = YC_DC_ON_ACCENT;
        }
    }
    for (int pass = 0; pass < 2; pass++)   /* the participants, at the top and again at the bottom */
        for (int i = 0; i < q->np; i++) {
            const sq_part *pp = &q->p[i];
            float py = pass ? bottom : top + head_h - pp->h;
            yc_ds_box(sc, pp->actor ? YC_DS_ACTOR : YC_DS_RECT, pp->cx - pp->w / 2, py, pp->w, pp->h, pp->actor ? YC_DC_NONE : YC_DC_NODE,
                      YC_DC_ACCENT, q->t.buf + pp->text, pp->tn, YC_DT_BOLD, 160);
        }
    if (q->cut || q->t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    free(q);
    return true;
}
