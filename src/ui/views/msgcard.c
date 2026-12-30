/* J60 (docs/design/roles/chain.md): a message one thread sent another, drawn as cards in place of the person's bubble. A
 * report in the thread that started the other, a task or more work in the thread sent it, the person's taking over: who
 * it is from (the role's avatar or the agent's mark, its name), what kind, the model and thinking in effect there, how a
 * report's turn ended, how long it took, its context, then its branch and files, then its body as markdown (folded past
 * KIT_CARD_BODY_SHUT, opened up to KIT_CARD_BODY_OPEN in a scroll of its own). The cards come from the item's input
 * (client/msgcard.c), read once per item and kept (MSG_CACHE); the numbers are the core's, as of when it was sent. */
#include "client/msgcard.h"
#include "ui/views/chat_internal.h"
#include <ykit/kit.h>
#include <ykit/msgcard.h>
#include "ui/ui_internal.h"
#include "ui/model.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <string.h>

#define MSG_CACHE 16           /* items whose cards are kept read; past it the least used is read again when drawn */
#define MSG_OPEN_MAX 64        /* bodies opened (and raw texts shown), by item and card; past it the oldest closes */
#define CARD_CMD 90            /* bytes of a background task's command on its card: one line; what the agent was sent has all of it */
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

/* who worked there: the role's name and avatar, else the agent's name; "" not said */
static void card_worker(const yc_card_view *c, char *name, size_t cap, kit_avatar *av, bool *has_av) {
    char rid[64];
    yb_snprintf(rid, sizeof rid, "role:%s", c->role);
    const ui_role *r = c->role[0] ? ui_role_find(rid) : NULL;
    const ui_agent *a = c->agent[0] ? model_agent(c->agent) : NULL;
    *has_av = false;
    if (r) { yb_snprintf(name, cap, "%s", r->name); ui_role_kit_avatar(r, av); *has_av = true; }
    else if (a && a->name) yb_snprintf(name, cap, "%s", a->name);
    else yb_snprintf(name, cap, "%s", c->agent);
}

/* which conversation it is from: its title now, or then (it is gone); one with none: who worked there; else YCode itself (J50's
 * "continue") */
static void card_from(const yc_card_view *c, const char *worker, char *name, size_t cap) {
    const ui_thread *x = c->thread ? model_thread(c->thread) : NULL;
    const char *title = x && x->title && *x->title ? x->title : c->title;
    yb_snprintf(name, cap, "%s", *title ? title : *worker ? worker : "YCode");
}

/* its branch, files, git facts (J58), a background task's command: a row of them */
static bool card_facts_row(const yc_card_view *c) { return c->branch[0] || c->cmd[0] || c->files > 0 || c->ahead > 0 || c->dirty > 0 || c->git_late; }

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
    if (!strcmp(c->kind, "look")) return TR(chat_card_look);
    if (!strcmp(c->kind, "left")) return TR(chat_card_left);
    if (!strcmp(c->kind, "merged")) return TR(chat_card_merged);
    if (!strcmp(c->kind, "ended")) return TR(chat_card_ended);
    return TR(chat_card_report);
}

static void end_label(const yc_card_view *c, const char **text, int *tone) {
    *text = NULL;
    *tone = KIT_TONE_DIM;
    if (!strcmp(c->end, "done")) { *text = TR(chat_card_end_done); *tone = KIT_TONE_ADDED; }
    else if (!strcmp(c->end, "error")) { *text = TR(chat_card_end_error); *tone = KIT_TONE_ERROR; }
    else if (!strcmp(c->end, "stopped")) *text = TR(chat_card_end_stopped);
    else if (!strcmp(c->end, "waiting")) { *text = TR(chat_card_end_waiting); *tone = KIT_TONE_WARNING; }
    else if (!strcmp(c->end, "late")) { *text = TR(chat_card_end_late); *tone = KIT_TONE_WARNING; }
}

/* a body (YKit's kit_card_body), its links opened */
static bool card_body(cui_ctx *ui, int64_t root, const char *id, const char *text, size_t n, int64_t key) {
    const char *link;
    bool folds = kit_card_body(ui, id, text, n, is_open(key), ui_markdown_opts(ui, root, false), &link);
    ui_markdown_follow(ui, root, link);
    return folds;
}

static void fold_link(cui_ctx *ui, int64_t key) {
    if (kit_link(ui, "fold", is_open(key) ? TR(chat_card_less_text) : TR(chat_card_more_text))) toggle(key);
}

typedef struct { ui_thread *t; const yc_card_view *c; const char *name; bool from_driver; } card_links;

static void card_actions(cui_ctx *ui, void *u) {   /* after the fold link: the thread it is from, or one it drives; the item of the list it is about */
    const card_links *l = u;
    const ui_thread *x = l->c->thread ? model_thread(l->c->thread) : NULL;
    if (l->c->work ? kit_link(ui, "item", TR(chat_card_item)) : !strcmp(l->c->kind, "left") && kit_link(ui, "item", TR(lead_open))) {
        if (l->c->work) ui_lead_open_item(l->t->project, l->c->work);
        else ui_lead_open(l->t->project);
    }
    if (!x || x == l->t) return;
    if (l->from_driver) {   /* the thread driving it: there */
        char o[200];
        TRF(o, sizeof o, chat_card_open_from, TS("name", l->name));
        if (kit_link(ui, "open", o)) ui_own_go(x->id, "thread", l->t->id);   /* (to where it sent it out) */
    } else {   /* its whole conversation beside this one (one it drives; one taken over since is still there to read) */
        if (kit_link(ui, "open", ui_chat_host(l->t)->sub_view == x->id ? TR(chat_own_close) : TR(chat_agent_open))) ui_chat_beside(l->t, x->id);
    }
}

/* a card (YKit's kit_msg_card): its facts in ycode's words, from what the core kept of the message */
static void card(cui_ctx *ui, ui_thread *t, const ui_item *it, const yc_card_view *c, int k) {
    char name[160], worker[96], who[200], meta[160] = "", ctx[96] = "", d[48] = "", spent[96] = "", all[96] = "";
    char branch[200] = "", files[64] = "", ahead[96] = "", dirty[96] = "", cut[160] = "";
    kit_avatar av;
    bool has_av;
    card_worker(c, worker, sizeof worker, &av, &has_av);
    card_from(c, worker, name, sizeof name);
    bool from_driver = !strcmp(c->kind, "task") || !strcmp(c->kind, "more");   /* in the thread sent it: from the one driving */
    if (from_driver) TRF(who, sizeof who, chat_card_from, TS("name", name));
    else yb_snprintf(who, sizeof who, "%s", name);
    if (c->model[0]) yb_snprintf(meta, sizeof meta, "%s%s%s", c->model, c->effort[0] ? " \xc2\xb7 " : "", c->effort);
    else if (c->effort[0]) yb_snprintf(meta, sizeof meta, "%s", c->effort);
    if (c->used > 0 && c->size > 0) {
        char u[24], s[24];
        kit_count_text(u, sizeof u, c->used);
        kit_count_text(s, sizeof s, c->size);
        TRF(ctx, sizeof ctx, chat_card_context, TS("used", u), TS("size", s));
    }
    if (c->secs > 0) kit_duration_text(d, sizeof d, c->secs);
    if (c->turn_tokens > 0) {   /* J54: this turn's tokens (and money), then the thread's in all */
        char n[24];
        kit_count_text(n, sizeof n, c->turn_tokens);
        if (c->turn_usd >= 0) { char u[32]; yb_snprintf(u, sizeof u, "%.2f USD", c->turn_usd); TRF(spent, sizeof spent, chat_card_spent_usd, TS("n", n), TS("cost", u)); }
        else TRF(spent, sizeof spent, chat_card_spent, TS("n", n));
    }
    if (c->spent_tokens > c->turn_tokens) {
        char n[24];
        kit_count_text(n, sizeof n, c->spent_tokens);
        TRF(all, sizeof all, chat_card_in_all, TS("n", n));
    }
    const char *end;
    int tone;
    end_label(c, &end, &tone);
    const kit_card_fact head[] = {
        { kind_label(c), KIT_TONE_DIM, false }, { end, tone, false },
        { worker[0] && strcmp(worker, name) ? worker : NULL, KIT_TONE_MUTED, false }, { meta[0] ? meta : NULL, KIT_TONE_MUTED, false },
        { d[0] ? d : NULL, KIT_TONE_MUTED, false }, { ctx[0] ? ctx : NULL, KIT_TONE_MUTED, false },
        { spent[0] ? spent : NULL, KIT_TONE_MUTED, false }, { all[0] ? all : NULL, KIT_TONE_DIM, false },
    };
    if (c->branch[0]) TRF(branch, sizeof branch, chat_card_branch, TS("name", c->branch));
    char cmd[CARD_CMD + 8];
    const size_t line = strcspn(c->cmd, "\n"), shown = line > CARD_CMD ? yb_utf8_cut(c->cmd, line, CARD_CMD) : line;
    yb_snprintf(cmd, sizeof cmd, "%.*s%s", (int)shown, c->cmd, c->cmd[shown] ? "\xe2\x80\xa6" : "");
    if (c->files > 0) TRF(files, sizeof files, chat_card_files, TN("n", c->files));
    if (c->ahead > 0) TRF(ahead, sizeof ahead, chat_card_ahead, TN("n", c->ahead));   /* J58 */
    if (c->dirty > 0) TRF(dirty, sizeof dirty, chat_card_dirty, TN("n", c->dirty));
    const kit_card_fact facts[] = {
        { cmd[0] ? cmd : NULL, KIT_TONE_DIM, true }, { branch[0] ? branch : NULL, KIT_TONE_DIM, true }, { files[0] ? files : NULL, KIT_TONE_DIM, false },
        { ahead[0] ? ahead : NULL, KIT_TONE_DIM, false }, { dirty[0] ? dirty : NULL, KIT_TONE_WARNING, false },
        { c->git_late ? TR(chat_card_git_late) : NULL, KIT_TONE_DIM, false },
    };
    if (c->cut) {
        char size[24];
        kit_count_text(size, sizeof size, (long long)c->cut);
        TRF(cut, sizeof cut, chat_card_cut, TS("size", size));
    }
    char bid[24];
    yb_snprintf(bid, sizeof bid, "body-%d", k);
    int64_t key = open_key(t, it, k, 0);
    card_links links = { t, c, name, from_driver };
    kit_msg_card m = {
        .who = who, .brand = c->agent[0] ? c->agent : NULL, .avatar = has_av ? &av : NULL,
        .head = head, .nhead = (int)(sizeof head / sizeof head[0]),
        .facts = facts, .nfacts = card_facts_row(c) ? (int)(sizeof facts / sizeof facts[0]) : 0,
        .body = it->text.p + c->body_at, .body_len = c->body_len, .open = is_open(key), .note = cut[0] ? cut : NULL,
        .more = TR(chat_card_more_text), .less = TR(chat_card_less_text), .md = ui_markdown_opts(ui, t->root, false),
        .actions = card_actions, .u = &links,
    };
    cui_push_id_int(ui, k);
    kit_msg_card_result r = kit_msg_card_build(ui, bid, &m);
    ui_markdown_follow(ui, t->root, r.link);
    if (r.toggle) toggle(key);
    cui_pop_id(ui);
}

static char queued_said[240];   /* self test */
const char *ui_msgcard_test_queued(void) { return queued_said; }

int ui_msgcard_queued(cui_ctx *ui, ui_thread *t, const yc_card_view *cards, int n) {
    int act = -1;
    cui_box(ui, .width = CUI_FILL, .radius = 8, .pad_x = 12, .pad_y = 8, .gap = 6, .border = 1, .border_color = kit_c(kit_pal()->border)) {
        for (int k = 0; k < n; k++) {
            const yc_card_view *c = &cards[k];
            char worker[96], name[160], took[48] = "";
            kit_avatar av;
            bool has_av;
            card_worker(c, worker, sizeof worker, &av, &has_av);
            card_from(c, worker, name, sizeof name);
            const char *end;
            int tone;
            end_label(c, &end, &tone);
            if (c->secs > 0) kit_duration_text(took, sizeof took, c->secs);
            cui_push_id_int(ui, k);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
                ui_thread *x = c->thread ? model_thread(c->thread) : NULL;
                if (kit_chip(ui, "who", .label = name, .brand = c->agent[0] ? c->agent : NULL, .avatar = has_av ? &av : NULL, .inert = !x, .tip = x ? TR(chat_agent_open) : NULL) && x)
                    ui_chat_beside(t, x->id);
                kit_text(ui, end ? end : kind_label(c), .small = true, .tone = tone, .nowrap = true);
                if (worker[0] && strcmp(worker, name)) kit_text(ui, worker, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
                if (took[0]) kit_text(ui, took, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
            }
            cui_pop_id(ui);
            yb_snprintf(queued_said, sizeof queued_said, "%s|%s|%s", name, end ? end : kind_label(c), worker);
        }
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .wrap = true) {
            kit_text(ui, TR(chat_queued_report), .small = true, .tone = KIT_TONE_DIM);
            if (kit_link(ui, "q-remove", TR(chat_queue_remove))) act = YC_QUEUE_REMOVE;
            if (kit_link(ui, "q-now", TR(chat_queue_send_now))) act = YC_QUEUE_SEND_NOW;
        }
    }
    return act;
}

static bool a_message(const ui_item *it) { return it->kind == IT_USER || it->kind == IT_STEER; }

bool ui_msgcard_item(cui_ctx *ui, ui_thread *t, const ui_item *it) {
    if (!a_message(it) || !it->text.p) return false;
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
                if (card_body(ui, t->root, "body-old", body, n, open_key(t, it, 0, 0))) cui_row(ui, .width = CUI_FILL) { fold_link(ui, open_key(t, it, 0, 0)); }
            }
        }
        int64_t raw_key = open_key(t, it, 0, 1);   /* what the agent was sent (all the cards' text as it went): once, after them */
        if (cc) cui_row(ui, .width = CUI_FILL, .pad_x = 12) { if (kit_link(ui, "raw", TR(chat_card_raw))) toggle(raw_key); }
        if (cc && is_open(raw_key))   /* the item's text as it is */
            cui_box(ui, .width = CUI_FILL, .pad_x = 12) {
                cui_scroll_info si = cui_scroll_get(ui, "raw");
                float h = si.content_h > 0 && si.content_h < KIT_CARD_BODY_OPEN ? si.content_h : KIT_CARD_BODY_OPEN;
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
    if (!it || !a_message(it) || !it->input || it->input[0] != '[' || !it->text.p) return 0;
    yc_card_view c[YC_CARDS_MAX];
    int n = yc_cards_read(it->input, strlen(it->input), it->text.len, c, YC_CARDS_MAX);
    if (!n) return 0;
    float per_line = (width > 0 ? width - 24 : 600) / 7.4f, h = 28;   /* (the raw text's link, once) */
    if (per_line < 20) per_line = 20;
    for (int k = 0; k < n; k++) {
        float body = c[k].body_len ? kit_card_body_guess(it->text.p + c[k].body_at, c[k].body_len, per_line * 7.4f) : 0;
        h += MSG_CARD_FRAME + (body < KIT_CARD_BODY_SHUT ? body : KIT_CARD_BODY_SHUT) + (card_facts_row(&c[k]) ? 28 : 0);
    }
    return h;
}

const char *ui_msgcard_title(const ui_thread *t, const ui_item *it) {
    const card_cache *cc = it->loaded ? cards_of(t, it) : NULL;
    for (int i = 0; cc && i < cc->n; i++) {
        if (!cc->c[i].work) continue;
        const ui_thread *x = cc->c[i].thread ? model_thread(cc->c[i].thread) : NULL;
        return x && x->title && *x->title ? x->title : cc->c[i].title;
    }
    return "";
}

bool ui_msgcard_is(const ui_item *it) {
    yc_card_view one;
    return it && a_message(it) && it->input && yc_cards_read(it->input, strlen(it->input), it->text.len, &one, 1) > 0;
}

int ui_msgcard_test_drawn(bool legacy) {   /* self test: the cards drawn in the last item that had them; old reports drawn */
    return legacy ? cards_legacy : cards_drawn;
}
