/* See evhead.h. */
#include "proto/evhead.h"
#include <string.h>

#define HEAD_MAX 1200   /* bytes looked at for its end: past it an ordinary message (a name is at most 96, a question 500) */
#define DOT " \xc2\xb7 "

static const char *find(const char *p, const char *end, const char *s) {
    size_t n = strlen(s);
    for (; p + n <= end; p++) if (!memcmp(p, s, n)) return p;
    return NULL;
}

static bool begins(const char *p, const char *end, const char *s) { size_t n = strlen(s); return (size_t)(end - p) >= n && !memcmp(p, s, n); }

int yc_evhead_read(const char *text, size_t n, yc_evhead *o) {
    memset(o, 0, sizeof *o);
    if (!text) return 0;
    const char *end = text + n, *top = n > HEAD_MAX ? text + HEAD_MAX : end;
    if (begins(text, end, "[ycode event: ")) {
        const char *p = text + 14, *stop = find(p, top, "]\n");
        if (!stop) return 0;
        const char *d1 = find(p, stop, DOT);
        if (!d1) return 0;
        const char *body = stop + 2;
        while (body < end && *body == '\n') body++;
        if (begins(p, end, "schedule" DOT) || begins(p, end, "watch" DOT) || begins(p, end, "hook" DOT)) {   /* its name may hold a dot of its own: the time is the last that looks like one */
            const char *name = d1 + 4, *at = NULL;
            for (const char *q = find(name, stop, DOT); q; q = find(q + 1, stop, DOT))
                if (stop - (q + 4) >= 16 && q[4] >= '0' && q[4] <= '9' && q[4 + 4] == '-' && q[4 + 10] == 'T' && q[4 + 13] == ':') at = q;
            if (!at) return 0;
            const char *w = find(at + 4, stop, DOT);   /* (" · caught up, 5 min late") */
            o->kind = YC_HEAD_SCHEDULE;
            o->what = name; o->nwhat = (size_t)(at - name);
            o->when = at + 4; o->nwhen = (size_t)((w ? w : stop) - o->when);
        } else {
            const char *d2 = find(d1 + 4, stop, DOT), *d3 = d2 ? find(d2 + 4, stop, DOT "from ") : NULL;
            if (!d3) return 0;
            const char *who = d3 + 9, *paren = NULL;
            for (const char *q = who; q < stop; q++) if (q[0] == ' ' && q + 1 < stop && q[1] == '(') paren = q;
            o->kind = YC_HEAD_CHANNEL;
            o->what = p; o->nwhat = (size_t)(d1 - p);
            o->when = d2 + 4; o->nwhen = (size_t)(d3 - o->when);
            o->who = who; o->nwho = (size_t)((paren ? paren : stop) - who);
        }
        o->body = (size_t)(body - text);
        return o->kind;
    }
    if (begins(text, end, "[ycode: ")) {
        const char *p = text + 8;
        if (begins(p, end, "your owner answers what you asked them (question ")) {
            const char *q1 = find(p, top, ": \""), *q2 = NULL;
            for (const char *q = q1 ? q1 + 3 : top; q < top; q++) if (begins(q, top, "\")]\n")) { q2 = q; break; }
            if (q1 && q2) {
                const char *body = q2 + 4;
                while (body < end && *body == '\n') body++;
                o->kind = YC_HEAD_ANSWER;
                o->what = q1 + 3; o->nwhat = (size_t)(q2 - o->what);
                o->body = (size_t)(body - text);
                return o->kind;
            }
        }
        if (n && end[-1] == ']') {   /* all of it ycode's */
            o->kind = begins(text, end, YC_HEAD_FIRST_TEXT) ? YC_HEAD_FIRST : YC_HEAD_NOTE;
            o->what = p; o->nwhat = n - 9 < n ? (size_t)(end - 1 - p) : 0;
            o->body = n;
            return o->kind;
        }
    }
    return 0;
}
