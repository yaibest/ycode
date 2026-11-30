/* Switching a thread's agent (research/ycode-竞品差距与借鉴.html 8, Cindy's "portable handoff"): an agent new
 * to it starts a session of its own, so its first message carries the conversation so far; one coming back to the
 * session it left gets only what happened after `after` (research/ycode-多账号与多供应商设计.html 4). Written from
 * the thread's items: the person's messages and the replies whole (each cut at HANDOFF_ITEM), each tool
 * call a line with the start of what it gave. Past HANDOFF_MAX the oldest part goes (the newest matters
 * most). The files are as the other agent left them; the text says so. English: it is for the agent. */
#include "core/core_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HANDOFF_MAX (48u << 10)    /* the transcript, its oldest part cut past this */
#define HANDOFF_ITEM (4u << 10)    /* a message or reply, cut there */
#define HANDOFF_OUT 300            /* a tool's output: its start */

static void put_cut(yc_buf *b, const char *s, size_t n, size_t max) {
    if (n > max) {
        size_t k = max;
        while (k && ((unsigned char)s[k] & 0xC0) == 0x80) k--;
        yc_buf_append(b, s, k);
        yc_buf_puts(b, " […]");
    } else yc_buf_append(b, s, n);
}

char *yc_handoff_text(const yc_item *items, int n, int after, const char *from, const char *message) {
    yc_buf t = { 0 };
    for (int i = 0; i < n; i++) {
        const yc_item *it = &items[i];
        if (after > 0 && it->seq <= after) continue;   /* back to an agent: what it has not seen */
        const char *text = it->text.p ? it->text.p : "";
        if (it->kind == IT_USER || it->kind == IT_STEER) {
            yc_buf_puts(&t, "\n[user]\n");
            put_cut(&t, text, it->text.len, HANDOFF_ITEM);
            yc_buf_puts(&t, "\n");
        } else if (it->kind == IT_TEXT) {
            yc_buf_puts(&t, "\n[assistant]\n");
            put_cut(&t, text, it->text.len, HANDOFF_ITEM);
            yc_buf_puts(&t, "\n");
        } else if (it->kind == IT_TOOL) {
            yc_buf_puts(&t, "- tool: ");
            yc_buf_puts(&t, it->title ? it->title : "tool");
            if (it->status == TS_FAILED) yc_buf_puts(&t, " (failed)");
            const char *out = it->output;
            if (out && *out) {
                size_t on = strcspn(out, "\n");   /* the first line: what it did */
                yc_buf_puts(&t, " -> ");
                put_cut(&t, out, on, HANDOFF_OUT);
            }
            yc_buf_puts(&t, "\n");
        } else if (it->kind == IT_COMPACT) {
            yc_buf_puts(&t, "\n(the earlier context was compacted here)\n");
        }
    }
    if (!t.len) { yc_buf_free(&t); return yc_strdup(message ? message : ""); }   /* G21: nothing happened it has not seen: no preamble */
    const char *body = t.p ? t.p : "";
    size_t len = t.len;
    bool cut = false;
    if (len > HANDOFF_MAX) {   /* the newest kept, from a line's start */
        const char *at = body + len - HANDOFF_MAX;
        const char *nl = strchr(at, '\n');
        body = nl ? nl + 1 : at;
        len = strlen(body);
        cut = true;
    }
    char *s = after > 0
        ? yc_printf("You are back in this conversation. While you were away, another coding agent (%s) went on with it in this same "
                    "folder: the files are as it left them. What happened since your last turn is below%s; then the person's new "
                    "message, which is what to answer now.\n\n<conversation>\n%.*s</conversation>\n\nThe new message:\n\n%s",
                    from ? from : "another agent", cut ? " (its oldest part left out)" : "", (int)len, body, message ? message : "")
        : yc_printf("You are taking over this conversation from another coding agent (%s). It worked in this same folder: the "
                    "files are as it left them. The conversation so far is below%s; then the person's new message, which is "
                    "what to answer now.\n\n<conversation>\n%.*s</conversation>\n\nThe new message:\n\n%s",
                    from ? from : "another agent", cut ? " (its oldest part left out)" : "", (int)len, body, message ? message : "");
    yc_buf_free(&t);
    return s;
}
