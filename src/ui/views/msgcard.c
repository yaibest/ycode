/* J60 (docs/design/roles/chain.md): a message one thread sent another, drawn as cards in place of the person's bubble. A
 * report in the thread that started the other, a task or more work in the thread sent it, the person's taking over: who
 * it is from (the role's avatar or the agent's mark, its name), what kind, the model and thinking in effect there, how a
 * report's turn ended, how long it took, its context, then its branch and files, then its body as markdown (folded past
 * MSG_BODY_SHUT, opened up to MSG_BODY_OPEN in a scroll of its own). The cards come from the item's input
 * (msgcard_data.c), read once per item and kept (MSG_CACHE); the numbers are the core's, as of when it was sent. */
#include "ui/views/msgcard_data.h"
#include <ykit/kit.h>
#include "ui/ui_internal.h"
#include "ui/model.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <string.h>

#define MSG_CACHE 16           /* items whose cards are kept read; past it the least used is read again when drawn */
#define MSG_BODY_SHUT 200.0f   /* a body's height folded (about 10 lines); a longer one has "Show all" */
#define MSG_BODY_OPEN 560.0f   /* opened: at most this, the rest in its own scroll */
#define MSG_OPEN_MAX 64        /* bodies opened (and raw texts shown), by item and card; past it the oldest closes */
#define YC_REPORT_HEAD "[A report from ycode:"   /* the first line of a report made before J60 (mcp.c): left off */

typedef struct {
    int64_t thread;
    int seq;
    size_t text_len, input_len;
    uint32_t hash;
    unsigned used;
    int n;
    yc_card_view c[YC_CARDS_MAX];
} card_cache;

static card_cache cache[MSG_CACHE];
static unsigned cache_clock;
static int cards_drawn, cards_legacy;   /* self test: the last frame's */

static uint32_t fnv(const char *s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)s[i]; h *= 16777619u; }
    return h;
}

/* the item's cards, read once (an item's input does not change; a seq used again after a rewind has another input) */
static const card_cache *cards_of(const ui_thread *t, const ui_item *it) {
    if (!it->input || it->input[0] != '[') return NULL;
    size_t in = strlen(it->input);
    uint32_t h = fnv(it->input, in);
    int free_at = 0;
    for (int i = 0; i < MSG_CACHE; i++) {
        card_cache *c = &cache[i];
        if (c->thread == t->id && c->seq == it->seq && c->input_len == in && c->text_len == it->text.len && c->hash == h) {
            c->used = ++cache_clock;
            return c->n ? c : NULL;
        }
        if (c->used < cache[free_at].used) free_at = i;
    }
    card_cache *c = &cache[free_at];
    c->thread = t->id;
    c->seq = it->seq;
    c->input_len = in;
    c->text_len = it->text.len;
    c->hash = h;
    c->used = ++cache_clock;
    c->n = yc_cards_read(it->input, in, it->text.len, c->c, YC_CARDS_MAX);
    return c->n ? c : NULL;
}

/* bodies opened and raw texts shown, by key (item, card, which) */
static int64_t opened[MSG_OPEN_MAX];
static int nopened;

static int64_t open_key(const ui_thread *t, const ui_item *it, int k, int which) {
    return ((t->id * 1000003LL + it->seq) * 16 + k) * 2 + which;
}

static bool is_open(int64_t key) {
    for (int i = 0; i < nopened; i++) if (opened[i] == key) return true;
    return false;
}

static void toggle(int64_t key) {
    for (int i = 0; i < nopened; i++)
        if (opened[i] == key) { memmove(&opened[i], &opened[i + 1], sizeof opened[0] * (size_t)(nopened - i - 1)); nopened--; return; }
    if (nopened == MSG_OPEN_MAX) { memmove(&opened[0], &opened[1], sizeof opened[0] * (MSG_OPEN_MAX - 1)); nopened--; }
    opened[nopened++] = key;
}

/* who it is from: the role's name and avatar, else the agent's name and mark, else the thread's title */
static void card_who(const yc_card_view *c, char *name, size_t cap, kit_avatar *av, bool *has_av) {
    char rid[64];
    yc_snprintf(rid, sizeof rid, "role:%s", c->role);
    const ui_role *r = c->role[0] ? ui_role_find(rid) : NULL;
    const ui_agent *a = c->agent[0] ? model_agent(c->agent) : NULL;
    *has_av = false;
    if (r) { yc_snprintf(name, cap, "%s", r->name); ui_role_kit_avatar(r, av); *has_av = true; }
    else if (a && a->name) yc_snprintf(name, cap, "%s", a->name);
    else if (c->title[0] || c->agent[0]) yc_snprintf(name, cap, "%s", c->title[0] ? c->title : c->agent);
    else yc_snprintf(name, cap, "YCode");   /* (J50's "continue": from YCode itself) */
}

/* its branch, files, git facts (J58): a row of them */
static bool card_facts_row(const yc_card_view *c) { return c->branch[0] || c->files > 0 || c->ahead > 0 || c->dirty > 0 || c->git_late; }

static const char *kind_label(const yc_card_view *c) {
    if (!strcmp(c->kind, "task")) return TR(chat_card_task);
    if (!strcmp(c->kind, "more")) return TR(chat_card_more);
    if (!strcmp(c->kind, "taken")) return TR(chat_card_taken);
    if (!strcmp(c->kind, "continue")) return TR(chat_card_continue);
    if (!strcmp(c->kind, "interrupted")) return TR(chat_card_interrupted);
    if (!strcmp(c->kind, "said")) return TR(chat_card_said);
    if (!strcmp(c->kind, "back")) return TR(chat_card_back);
    if (!strcmp(c->kind, "progress")) return TR(chat_card_progress);
    if (!strcmp(c->kind, "ask")) return TR(chat_card_ask);
    return TR(chat_card_report);
}

static void end_label(const yc_card_view *c, const char **text, int *tone) {
    *text = NULL;
    *tone = KIT_TONE_DIM;
    if (!strcmp(c->end, "done")) { *text = TR(chat_card_end_done); *tone = KIT_TONE_ADDED; }
    else if (!strcmp(c->end, "error")) { *text = TR(chat_card_end_error); *tone = KIT_TONE_ERROR; }
    else if (!strcmp(c->end, "stopped")) *text = TR(chat_card_end_stopped);
    else if (!strcmp(c->end, "waiting")) { *text = TR(chat_card_end_waiting); *tone = KIT_TONE_WARNING; }
}

/* a body's height before it is measured: its lines at the body size (the folded cap past it) */
static float body_guess(const char *text, size_t n, float width) {
    float per_line = (width > 40 ? width : 600) / 7.4f, lines = 1 + (float)n / per_line;
    for (size_t i = 0; i < n; i++) lines += text[i] == '\n';
    return lines * 22;
}

/* the body, folded or open (its height from the last frame's content, between the folded and the open caps as it opens);
 * true when it can be folded (longer than folded, or open): the caller's row has the link */
static bool card_body(cui_ctx *ui, const char *id, const char *text, size_t n, int64_t key) {
    if (!n) return false;
    char *body = cui_frame_alloc(ui, n + 1);
    if (!body) return false;
    memcpy(body, text, n);
    body[n] = 0;
    bool open = is_open(key);
    char fid[48];
    yc_snprintf(fid, sizeof fid, "%s-fold", id);
    float p = kit_fold_progress(ui, fid, open);
    cui_scroll_info si = cui_scroll_get(ui, id);
    float cap = MSG_BODY_SHUT + (MSG_BODY_OPEN - MSG_BODY_SHUT) * p;
    float content = si.content_h > 0 ? si.content_h : body_guess(text, n, cui_get_rect(ui, cui_make_id(ui, id)).w);   /* (first frame: from the text,
                                     * not the cap: eight short bodies at the cap made the message 1400 px too tall for a frame,
                                     * and a conversation held at its end showed nothing) */
    float h = content < cap ? content : cap;
    cui_scroll(ui, .id = id, .width = CUI_FILL, .height = CUI_PX(h)) {
        cui_selectable(ui, "sel") {
            cui_markdown_result r = cui_markdown(ui, "md", body, .size = KIT_FONT, .color = kit_c(kit_pal()->text), .code_block = ui_markdown_code);
            if (r.link) ui_open_url(r.link);
        }
    }
    return si.content_h > MSG_BODY_SHUT + 1 || open;
}

static void fold_link(cui_ctx *ui, int64_t key) {
    if (kit_link(ui, "fold", is_open(key) ? TR(chat_card_less_text) : TR(chat_card_more_text))) toggle(key);
}

static void card(cui_ctx *ui, ui_thread *t, const ui_item *it, const yc_card_view *c, int k) {
    const kit_palette *pal = kit_pal();
    char name[160], who[200], meta[160] = "", ctx[96] = "";
    kit_avatar av;
    bool has_av;
    card_who(c, name, sizeof name, &av, &has_av);
    bool from_driver = !strcmp(c->kind, "task") || !strcmp(c->kind, "more");   /* in the thread sent it: from the one driving */
    if (from_driver) TRF(who, sizeof who, chat_card_from, TS("name", name));
    else yc_snprintf(who, sizeof who, "%s", name);
    if (c->model[0]) yc_snprintf(meta, sizeof meta, "%s%s%s", c->model, c->effort[0] ? " \xc2\xb7 " : "", c->effort);
    else if (c->effort[0]) yc_snprintf(meta, sizeof meta, "%s", c->effort);
    if (c->used > 0 && c->size > 0) {
        char u[24], s[24];
        kit_count_text(u, sizeof u, c->used);
        kit_count_text(s, sizeof s, c->size);
        TRF(ctx, sizeof ctx, chat_card_context, TS("used", u), TS("size", s));
    }
    const char *end;
    int tone;
    end_label(c, &end, &tone);
    cui_push_id_int(ui, k);
    cui_box(ui, .width = CUI_FILL, .bg = kit_c(pal->group_bg), .radius = 8, .pad = 12, .gap = 8) {
        /* what is said first goes last when the row is narrow: the meta wraps under, nothing is pushed out */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
            kit_chip(ui, "who", .label = who, .brand = c->agent[0] ? c->agent : NULL, .avatar = has_av ? &av : NULL, .inert = true,
                     .tip = c->title[0] ? c->title : NULL);
            kit_text(ui, kind_label(c), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            if (end) kit_text(ui, end, .small = true, .tone = tone, .nowrap = true);
            if (meta[0]) kit_text(ui, meta, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            if (c->secs > 0) { char d[48]; kit_duration_text(d, sizeof d, c->secs); kit_text(ui, d, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true); }
            if (ctx[0]) kit_text(ui, ctx, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            if (c->turn_tokens > 0) {   /* J54: this turn's tokens (and money), then the thread's in all */
                char n[24], s[96];
                kit_count_text(n, sizeof n, c->turn_tokens);
                if (c->turn_usd >= 0) { char u[32]; yc_snprintf(u, sizeof u, "%.2f USD", c->turn_usd); TRF(s, sizeof s, chat_card_spent_usd, TS("n", n), TS("cost", u)); }
                else TRF(s, sizeof s, chat_card_spent, TS("n", n));
                kit_text(ui, s, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            }
            if (c->spent_tokens > c->turn_tokens) {
                char n[24], s[96];
                kit_count_text(n, sizeof n, c->spent_tokens);
                TRF(s, sizeof s, chat_card_in_all, TS("n", n));
                kit_text(ui, s, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            }
        }
        if (card_facts_row(c))
            cui_row(ui, .width = CUI_FILL, .gap = 8, .wrap = true) {
                if (c->branch[0]) { char b[200]; TRF(b, sizeof b, chat_card_branch, TS("name", c->branch)); kit_text(ui, b, .small = true, .tone = KIT_TONE_DIM, .mono = true); }
                if (c->files > 0) { char f[64]; TRF(f, sizeof f, chat_card_files, TN("n", c->files)); kit_text(ui, f, .small = true, .tone = KIT_TONE_DIM); }
                if (c->ahead > 0) { char a[96]; TRF(a, sizeof a, chat_card_ahead, TN("n", c->ahead)); kit_text(ui, a, .small = true, .tone = KIT_TONE_DIM); }   /* J58 */
                if (c->dirty > 0) { char x[96]; TRF(x, sizeof x, chat_card_dirty, TN("n", c->dirty)); kit_text(ui, x, .small = true, .tone = KIT_TONE_WARNING); }
                if (c->git_late) kit_text(ui, TR(chat_card_git_late), .small = true, .tone = KIT_TONE_DIM);
            }
        char bid[24];
        yc_snprintf(bid, sizeof bid, "body-%d", k);
        bool folds = card_body(ui, bid, it->text.p + c->body_at, c->body_len, open_key(t, it, k, 0));
        if (c->cut) {
            char size[24], cut[160];
            kit_count_text(size, sizeof size, (long long)c->cut);
            TRF(cut, sizeof cut, chat_card_cut, TS("size", size));
            kit_text(ui, cut, .small = true, .tone = KIT_TONE_DIM);
        }
        cui_row(ui, .width = CUI_FILL, .gap = 12, .wrap = true) {   /* its actions on one row */
            if (folds) fold_link(ui, open_key(t, it, k, 0));
            const ui_thread *x = c->thread ? model_thread(c->thread) : NULL;
            if (x && from_driver) {   /* the thread driving it: there */
                char o[200];
                TRF(o, sizeof o, chat_card_open_from, TS("name", name));
                if (kit_link(ui, "open", o)) ui_select_thread(x->id);
            } else if (x && x->driven == t->id) {   /* one it drives: its whole conversation beside this one */
                if (kit_link(ui, "open", TR(chat_agent_open))) t->sub_view = t->sub_view == x->id ? 0 : x->id;
            }
        }
    }
    cui_pop_id(ui);
}

bool ui_msgcard_item(cui_ctx *ui, ui_thread *t, const ui_item *it) {
    if (it->kind != IT_USER || !it->text.p) return false;
    const card_cache *cc = cards_of(t, it);
    bool legacy = !cc && it->title && !strcmp(it->title, "report");
    if (!cc && !legacy) return false;
    cui_column(ui, .width = CUI_FILL, .gap = 8) {
        if (cc) {
            for (int k = 0; k < cc->n; k++) card(ui, t, it, &cc->c[k], k);
            cards_drawn = cc->n;
        } else {   /* a report from before J60: its first line (ycode's words to the agent) left off, the rest as markdown */
            const char *body = it->text.p;
            size_t n = it->text.len;
            if (n >= sizeof YC_REPORT_HEAD - 1 && !strncmp(body, YC_REPORT_HEAD, sizeof YC_REPORT_HEAD - 1)) {
                const char *nl = memchr(body, '\n', n);
                size_t skip = nl ? (size_t)(nl - body) + 1 : n;
                body += skip;
                n -= skip;
            }
            cards_legacy++;
            cui_box(ui, .width = CUI_FILL, .bg = kit_c(kit_pal()->group_bg), .radius = 8, .pad = 12, .gap = 8) {
                kit_text(ui, TR(chat_report_from), .small = true, .tone = KIT_TONE_DIM);
                if (card_body(ui, "body-old", body, n, open_key(t, it, 0, 0))) cui_row(ui, .width = CUI_FILL) { fold_link(ui, open_key(t, it, 0, 0)); }
            }
        }
        int64_t raw_key = open_key(t, it, 0, 1);   /* what the agent was sent (all the cards' text as it went): once, after them */
        if (cc) cui_row(ui, .width = CUI_FILL, .pad_x = 12) { if (kit_link(ui, "raw", TR(chat_card_raw))) toggle(raw_key); }
        if (cc && is_open(raw_key))   /* the item's text as it is */
            cui_box(ui, .width = CUI_FILL, .pad_x = 12) {
                cui_scroll_info si = cui_scroll_get(ui, "raw");
                float h = si.content_h > 0 && si.content_h < MSG_BODY_OPEN ? si.content_h : MSG_BODY_OPEN;
                cui_scroll(ui, .id = "raw", .width = CUI_FILL, .height = CUI_PX(h)) {
                    cui_selectable(ui, "raw-sel") { kit_text(ui, it->text.p, .small = true, .mono = true, .fill = true, .tone = KIT_TONE_DIM); }
                }
            }
    }
    return true;
}

/* a height for its cards before they are measured (chat.c's est_height): each card's frame and rows, its body as long as its
 * text up to the folded height; 0 not cards. Read here each time (only until measured once) */
#define MSG_CARD_FRAME 24.0f + 30.0f + 8.0f + 28.0f + 8.0f   /* pads, the header, a gap, the actions row, the gap to the next */
float ui_msgcard_estimate(const ui_item *it, float width) {
    if (!it || it->kind != IT_USER || !it->input || it->input[0] != '[' || !it->text.p) return 0;
    yc_card_view c[YC_CARDS_MAX];
    int n = yc_cards_read(it->input, strlen(it->input), it->text.len, c, YC_CARDS_MAX);
    if (!n) return 0;
    float per_line = (width > 0 ? width - 24 : 600) / 7.4f, h = 28;   /* (the raw text's link, once) */
    if (per_line < 20) per_line = 20;
    for (int k = 0; k < n; k++) {
        float body = c[k].body_len ? body_guess(it->text.p + c[k].body_at, c[k].body_len, per_line * 7.4f) : 0;
        h += MSG_CARD_FRAME + (body < MSG_BODY_SHUT ? body : MSG_BODY_SHUT) + (card_facts_row(&c[k]) ? 28 : 0);
    }
    return h;
}

bool ui_msgcard_is(const ui_item *it) {
    yc_card_view one;
    return it && it->kind == IT_USER && it->input && yc_cards_read(it->input, strlen(it->input), it->text.len, &one, 1) > 0;
}

int ui_msgcard_test_drawn(bool legacy) {   /* self test: the cards drawn in the last item that had them; old reports drawn */
    return legacy ? cards_legacy : cards_drawn;
}
