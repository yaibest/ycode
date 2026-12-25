/* A bot's own skills, the rules (skillrule.h): pure, no I/O. */
#include "core/bot/skillrule.h"
#include "core/agent/skills.h"
#include "base/util.h"
#include "text/linediff.h"
#include <stdlib.h>
#include <string.h>

yc_bsk_do yc_bsk_decide(const yc_bsk_state *s) {
    yc_bsk_do d = { YC_BSKD_NOTHING, YC_BSKW_OK, false, false, false };
    if (!s->there) {   /* taken out: the owner's turn may, another's not */
        d.unwait = s->waits;
        d.unrefuse = s->refused;
        if (s->own) d.act = s->owner ? YC_BSKD_GONE : YC_BSKD_PUT_BACK;
        return d;
    }
    if (s->why == YC_BSKW_UNREAD) return d;
    if (s->own && !s->why && s->sig == s->live_sig) { d.unwait = s->waits; d.unrefuse = s->refused; return d; }
    if (s->waits && !s->why && !s->installed && s->sig == s->wait_sig) return d;   /* as it waits already */
    int why = s->installed ? YC_BSKW_TAKEN : s->why ? s->why : !s->own && !s->waits && s->full ? YC_BSKW_FULL : YC_BSKW_OK;
    if (why) {
        if (s->refused && s->refused_sig == s->sig) return d;   /* said before */
        d.act = YC_BSKD_REFUSE;
        d.why = why;
        d.unwait = s->waits;
        d.other = !s->owner || s->waits || (s->refused && s->refused_other);
        return d;
    }
    d.unrefuse = s->refused;
    /* what another's turn had a hand in (it waits, or was refused then) does not go live with the owner's next turn */
    d.act = s->owner && !s->waits && !(s->refused && s->refused_other) ? YC_BSKD_TAKE : YC_BSKD_WAIT;
    return d;
}

int yc_bsk_meta(const char *folder, const char *md, size_t n, char *desc, size_t cap) {
    yc_skill_meta m;
    if (desc && cap) desc[0] = 0;
    if (!yc_skillmd_parse(md, n, &m) || !m.name[0] || !m.description[0]) return YC_BSKW_NO_META;
    if (desc && cap) yb_snprintf(desc, cap, "%s", m.description);
    return strcmp(m.name, folder) ? YC_BSKW_NAME : YC_BSKW_OK;
}

const char *yc_bsk_why_words(int why) {
    switch (why) {
    case YC_BSKW_NO_MD: return "it has no SKILL.md";
    case YC_BSKW_NO_META: return "SKILL.md must begin with a `---` block that has `name:` and `description:`";
    case YC_BSKW_NAME: return "`name:` in SKILL.md must be the same as its folder's name (at most 64 bytes)";
    case YC_BSKW_MD_BIG: return "SKILL.md is larger than 64 KB";
    case YC_BSKW_FILES: return "it has more than 50 files";
    case YC_BSKW_BYTES: return "its files are larger than 1 MB together";
    case YC_BSKW_LINK: return "it has a link in it: put the file itself there";
    case YC_BSKW_DEEP: return "its folders go more than 8 deep";
    case YC_BSKW_TAKEN: return "your owner installed a skill of that name: give yours another";
    case YC_BSKW_FULL: return "you have 32 skills already: delete one you no longer use, or put this into another";
    default: return "it could not be read";
    }
}

/* the lines from *at on, count of them (the last may have no newline), each after sign */
static size_t lines_out(yb_buf *b, const char *s, size_t n, size_t at, int count, const char *sign) {
    for (int i = 0; i < count && at < n; i++) {
        const char *nl = memchr(s + at, '\n', n - at);
        size_t len = nl ? (size_t)(nl - (s + at)) : n - at;
        yb_buf_puts(b, sign);
        yb_buf_append(b, s + at, len);
        yb_buf_puts(b, "\n");
        at += len + (nl ? 1 : 0);
    }
    return at;
}

char *yc_bsk_diff(const char *old, size_t on, const char *now, size_t nn) {
    int k = yb_line_diff(old, on, now, nn, true, NULL, 0);
    yb_hunk *h = k > 0 ? malloc(sizeof *h * (size_t)k) : NULL;
    if (k < 0 || (k && !h)) return NULL;
    if (k) yb_line_diff(old, on, now, nn, true, h, k);
    yb_buf b = { 0 };
    size_t oa = 0, na = 0;
    int ol = 0, nl = 0;
    for (int i = 0; i < k; i++) {
        na = lines_out(&b, now, nn, na, h[i].new_start - nl, "  ");
        for (; ol < h[i].old_start; ol++) { const char *e = memchr(old + oa, '\n', on - oa); oa = e ? (size_t)(e - old) + 1 : on; }   /* (the same lines, passed over) */
        oa = lines_out(&b, old, on, oa, h[i].old_count, "- ");
        na = lines_out(&b, now, nn, na, h[i].new_count, "+ ");
        ol = h[i].old_start + h[i].old_count;
        nl = h[i].new_start + h[i].new_count;
    }
    while (na < nn) na = lines_out(&b, now, nn, na, 1, "  ");
    free(h);
    char *s = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return s;
}

/* ---- the delta ---- */
typedef struct { const char *f[4]; size_t n[4]; } view_row;

static const char *row_of(const char *p, view_row *r) {   /* the row at p; what follows it */
    size_t len = strcspn(p, "\n");
    const char *e = p + len;
    memset(r, 0, sizeof *r);
    for (int i = 0; i < 4; i++) {
        const char *sep = i < 3 ? memchr(p, '\x1f', (size_t)(e - p)) : NULL;
        r->f[i] = p;
        r->n[i] = (size_t)((sep ? sep : e) - p);
        p = sep ? sep + 1 : e;
    }
    return *e ? e + 1 : e;
}

static bool find(const char *view, const view_row *want, view_row *got) {
    for (const char *p = view; p && *p;) {
        p = row_of(p, got);
        if (got->n[0] == want->n[0] && !memcmp(got->f[0], want->f[0], want->n[0])) return true;
    }
    return false;
}

static void say(yb_buf *b, const view_row *r) {
    char *line = yb_printf("- %.*s: %.*s (read %.*s before you use it)\n", (int)r->n[0], r->f[0], (int)r->n[3], r->f[3], (int)r->n[2], r->f[2]);
    yb_buf_puts(b, line);
    free(line);
}

char *yc_bsk_list(const char *view) {
    yb_buf b = { 0 };
    view_row r;
    for (const char *p = view; p && *p;) { p = row_of(p, &r); say(&b, &r); }
    char *s = b.len ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    return s;
}

char *yc_bsk_delta(const char *seen, const char *now) {
    yb_buf fresh = { 0 }, changed = { 0 }, gone = { 0 };
    view_row r, o;
    for (const char *p = now; p && *p;) {
        p = row_of(p, &r);
        if (!seen || !find(seen, &r, &o)) say(&fresh, &r);
        else if (r.n[1] != o.n[1] || memcmp(r.f[1], o.f[1], r.n[1])) say(&changed, &r);
    }
    for (const char *p = seen; p && *p;) {
        p = row_of(p, &r);
        if (find(now, &r, &o)) continue;
        yb_buf_puts(&gone, gone.len ? ", " : "");
        yb_buf_append(&gone, r.f[0], r.n[0]);
    }
    char *s = NULL;
    if (fresh.len || changed.len || gone.len)
        s = yb_printf("[ycode: %s\n%s%s%s%s%s%s]\n\n", seen ? "your skills changed since this session began." : "your skills.",
                      fresh.len && seen ? "New:\n" : "", fresh.len ? fresh.p : "", changed.len ? "Changed:\n" : "", changed.len ? changed.p : "",
                      gone.len ? "No longer there: " : "", gone.len ? gone.p : "");
    yb_buf_free(&fresh); yb_buf_free(&changed); yb_buf_free(&gone);
    return s;
}
