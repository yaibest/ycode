/* A bot's channels in its settings (docs/bots.md step 3): Telegram's card: its token (set here, never shown back),
 * whether it runs, its owner (the first to write it privately waits here to be confirmed), its members, the people who
 * asked for access (added, or let go), on or off, removed. RK_BOT_CHANNELS (the core's, from memory) decoded when its
 * version changes; every change is CMD_BOT_CHANNEL at once (not with the dialog's Save: a token is not kept in it). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define CHANS_SHOWN 8          /* a bot's channels shown */
#define MEMBERS_SHOWN 64       /* the core keeps 64 */
#define REQUESTS_SHOWN 20      /* the core keeps 20 */

typedef struct { char id[129], name[129]; } person;
typedef struct {
    int64_t id;
    char kind[32], owner[129];
    int state;                 /* YC_CH_*, -1 not running */
    bool enabled, token, owner_low;   /* owner_low: what its owner says there runs a tier lower too (BT3) */
    person members[MEMBERS_SHOWN];
    int nmembers;
    person pending;            /* id "" none */
    person req[REQUESTS_SHOWN];
    int nreq;
    unsigned long events, sent;
} chan_row;

static struct {
    int64_t bot;
    uint64_t ver;
    chan_row c[CHANS_SHOWN];
    int n;
    char token[513];           /* the token being typed (cleared once sent) */
    char member[129];          /* an id being typed */
    int64_t token_for;         /* the channel whose token is being changed; -1 a new Telegram; 0 none */
} BC;

static void str_to(char *out, size_t cap, yyjson_val *v) { const char *s = yyjson_get_str(v); yb_snprintf(out, cap, "%s", s ? s : ""); }

static void decode(int64_t bot, const ui_res *r) {
    if (BC.bot != bot) { memset(&BC, 0, sizeof BC); BC.bot = bot; }
    if (!r->blob || r->ver == BC.ver) return;
    BC.ver = r->ver;
    BC.n = 0;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    size_t i, n, j, m;
    yyjson_val *o, *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        if (BC.n == CHANS_SHOWN) break;
        chan_row *c = &BC.c[BC.n++];
        memset(c, 0, sizeof *c);
        c->id = yyjson_get_sint(yyjson_obj_get(o, "id"));
        str_to(c->kind, sizeof c->kind, yyjson_obj_get(o, "kind"));
        str_to(c->owner, sizeof c->owner, yyjson_obj_get(o, "owner"));
        c->state = (int)yyjson_get_int(yyjson_obj_get(o, "state"));
        c->enabled = yyjson_get_bool(yyjson_obj_get(o, "enabled"));
        c->token = yyjson_get_bool(yyjson_obj_get(o, "token"));
        c->owner_low = yyjson_get_bool(yyjson_obj_get(o, "owner_low"));
        yyjson_arr_foreach(yyjson_obj_get(o, "members"), j, m, x)
            if (c->nmembers < MEMBERS_SHOWN && yyjson_is_str(x)) yb_snprintf(c->members[c->nmembers++].id, sizeof c->members[0].id, "%s", yyjson_get_str(x));
        yyjson_val *p = yyjson_obj_get(o, "pending");
        str_to(c->pending.id, sizeof c->pending.id, yyjson_obj_get(p, "id"));
        str_to(c->pending.name, sizeof c->pending.name, yyjson_obj_get(p, "name"));
        yyjson_arr_foreach(yyjson_obj_get(o, "requests"), j, m, x) {
            if (c->nreq == REQUESTS_SHOWN) break;
            str_to(c->req[c->nreq].id, sizeof c->req[0].id, yyjson_obj_get(x, "id"));
            str_to(c->req[c->nreq].name, sizeof c->req[0].name, yyjson_obj_get(x, "name"));
            c->nreq++;
        }
        c->events = (unsigned long)yyjson_get_uint(yyjson_obj_get(o, "events"));
        c->sent = (unsigned long)yyjson_get_uint(yyjson_obj_get(o, "sent"));
    }
    yyjson_doc_free(d);
}

/* the channel as it is, with the changes asked for: CMD_BOT_CHANNEL (the core wants the whole record) */
typedef struct { const char *owner, *add, *drop, *token, *drop_request; int enabled; bool drop_pending, flip_low; } change;

static void send(const chan_row *c, const change *ch) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *mem = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    if (c) yyjson_mut_obj_add_int(d, o, "id", c->id);
    yyjson_mut_obj_add_str(d, o, "kind", c ? c->kind : "telegram");
    const char *owner = ch->owner ? ch->owner : c ? c->owner : "";
    yyjson_mut_obj_add_strcpy(d, o, "owner", owner);
    for (int i = 0; c && i < c->nmembers; i++) if (!ch->drop || strcmp(ch->drop, c->members[i].id)) yyjson_mut_arr_add_strcpy(d, mem, c->members[i].id);
    if (ch->add && *ch->add) yyjson_mut_arr_add_strcpy(d, mem, ch->add);
    yyjson_mut_obj_add_val(d, o, "members", mem);
    yyjson_mut_obj_add_bool(d, o, "enabled", ch->enabled >= 0 ? ch->enabled != 0 : c ? c->enabled : true);
    if (ch->token && *ch->token) yyjson_mut_obj_add_strcpy(d, o, "token", ch->token);
    if (ch->drop_request) yyjson_mut_obj_add_strcpy(d, o, "drop_request", ch->drop_request);
    if (ch->flip_low) yyjson_mut_obj_add_bool(d, o, "owner_low", !(c && c->owner_low));
    if (ch->drop_pending) yyjson_mut_obj_add_bool(d, o, "drop_pending", true);
    yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL);
    m->ver = (uint64_t)BC.bot;
    m->s1 = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_core_send(m);
}

static const char *state_text(const chan_row *c) {
    if (!c->token) return TR(botch_no_token);
    if (!c->enabled) return TR(botch_off);
    switch (c->state) {
    case YC_CH_CONNECTING: return TR(botch_connecting);
    case YC_CH_CONNECTED: return TR(botch_connected);
    case YC_CH_BAD_CREDENTIALS: return TR(botch_bad_token);
    case YC_CH_ERROR: return TR(botch_error);
    default: return TR(botch_stopped);
    }
}

static int tone_of(const chan_row *c) {
    return c->state == YC_CH_CONNECTED ? KIT_TONE_ADDED : c->state == YC_CH_BAD_CREDENTIALS || c->state == YC_CH_ERROR ? KIT_TONE_WARNING : KIT_TONE_DIM;
}

static void token_field(cui_ctx *ui, const chan_row *c) {
    kit_input(ui, "bc-token", BC.token, sizeof BC.token, .framed = true, .password = true, .placeholder = TR(botch_token_hint));
    kit_text(ui, TR(botch_token_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    kit_actions(ui, false) {
        if (kit_button(ui, "bc-token-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) { BC.token_for = 0; BC.token[0] = 0; }
        if (kit_button(ui, "bc-token-save", TR(botch_save), KIT_BUTTON_PRIMARY, BC.token[0] != 0)) {
            send(c, &(change){ .token = BC.token, .enabled = -1 });
            memset(BC.token, 0, sizeof BC.token);   /* (not kept here once it went) */
            BC.token_for = 0;
        }
    }
}

static void card(cui_ctx *ui, const chan_row *c) {
    cui_push_id_int(ui, (int)c->id);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, !strcmp(c->kind, "telegram") ? "Telegram" : c->kind, .medium = true, .nowrap = true);
        kit_text(ui, state_text(c), .small = true, .tone = tone_of(c), .nowrap = true, .fill = true);
        if (kit_switch(ui, "bc-on", c->enabled)) send(c, &(change){ .enabled = !c->enabled });
    }
    if (BC.token_for == c->id || !c->token) token_field(ui, c);
    else if (kit_link(ui, "bc-token-change", TR(botch_token_change))) { BC.token_for = c->id; BC.token[0] = 0; }
    /* its owner: confirmed, waiting to be confirmed, or the first to write privately will be asked about here */
    if (c->owner[0]) {
        char s[200];
        TRF(s, sizeof s, botch_owner_is, TS("id", c->owner));
        kit_text(ui, s, .small = true, .fill = true);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* BT3: what this gives whoever holds that account */
            if (kit_switch(ui, "bc-owner-full", !c->owner_low)) send(c, &(change){ .flip_low = true, .enabled = -1 });
            kit_text(ui, TR(botch_owner_full), .fill = true);
        }
        kit_text(ui, TR(botch_owner_full_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    } else if (c->pending.id[0]) {
        char s[320];
        TRF(s, sizeof s, botch_owner_wants, TS("name", c->pending.name), TS("id", c->pending.id));
        kit_text(ui, s, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        kit_actions(ui, false) {
            if (kit_button(ui, "bc-not-owner", TR(botch_not_owner), KIT_BUTTON_GHOST, true)) send(c, &(change){ .drop_pending = true, .enabled = -1 });
            if (kit_button(ui, "bc-confirm-owner", TR(botch_confirm_owner), KIT_BUTTON_PRIMARY, true)) send(c, &(change){ .owner = c->pending.id, .enabled = -1 });
        }
    } else kit_text(ui, TR(botch_owner_none), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    /* who asked for access */
    for (int i = 0; i < c->nreq; i++) {
        cui_push_id_int(ui, i);
        char s[320];
        TRF(s, sizeof s, botch_asked, TS("name", c->req[i].name), TS("id", c->req[i].id));
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, s, .small = true, .fill = true);
            if (kit_link(ui, "bc-ignore", TR(botch_ignore))) send(c, &(change){ .drop_request = c->req[i].id, .enabled = -1 });
            if (kit_link(ui, "bc-let-in", TR(botch_let_in))) send(c, &(change){ .add = c->req[i].id, .enabled = -1 });
        }
        cui_pop_id(ui);
    }
    /* its members (ids: the requests above give them), one removed with its ×, one added by its id */
    kit_text(ui, TR(botch_members), .small = true, .tone = KIT_TONE_MUTED);
    if (!c->nmembers) kit_text(ui, TR(botch_members_none), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 6, .wrap = true) {
        for (int i = 0; i < c->nmembers; i++) {
            cui_push_id_int(ui, i);
            char s[160];
            yb_snprintf(s, sizeof s, "%s \xc3\x97", c->members[i].id);
            if (kit_chip(ui, "bc-member", .label = s, .tip = TR(botch_member_remove))) send(c, &(change){ .drop = c->members[i].id, .enabled = -1 });
            cui_pop_id(ui);
        }
    }
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_FILL) { kit_input(ui, "bc-member-id", BC.member, sizeof BC.member, .framed = true, .placeholder = TR(botch_member_hint)); }
        if (kit_button(ui, "bc-member-add", TR(botch_member_add), KIT_BUTTON_NEUTRAL, BC.member[0] != 0)) { send(c, &(change){ .add = BC.member, .enabled = -1 }); BC.member[0] = 0; }
    }
    if (kit_link(ui, "bc-delete", TR(botch_delete))) { yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL); m->ver = (uint64_t)BC.bot; m->i1 = 1; m->s1 = yb_printf("{\"id\":%lld}", (long long)c->id); yc_core_send(m); }
    cui_pop_id(ui);
}

/* botsettings.c's: who can reach it */
void ui_bot_channels_section(cui_ctx *ui, int64_t bot) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_CHANNELS, bot, 0, NULL }, YC_PRIO_VISIBLE);
    decode(bot, r);
    kit_text(ui, TR(botch_title), .small = true, .tone = KIT_TONE_MUTED);
    kit_text(ui, TR(botch_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (!r->blob && !BC.n) { kit_skeleton(ui, "bc-wait", 2, 24, 0, KIT_AT_ONCE(cui_time(ui))); return; }
    bool tg = false;
    for (int i = 0; i < BC.n; i++) { card(ui, &BC.c[i]); tg |= !strcmp(BC.c[i].kind, "telegram"); }
    if (tg) return;
    if (BC.token_for == -1) token_field(ui, NULL);
    else if (kit_button(ui, "bc-add-tg", TR(botch_add_telegram), KIT_BUTTON_NEUTRAL, true)) { BC.token_for = -1; BC.token[0] = 0; }
}

/* self test: what the card shows ("channels pending requests members"), and a token typed and saved for a new one */
void ui_bot_channels_test(int64_t bot, int *chans, int *pending, int *requests, int *members) {
    decode(bot, ui_res_use((yc_rkey){ RK_BOT_CHANNELS, bot, 0, NULL }, YC_PRIO_VISIBLE));   /* (as the card would, not drawn) */
    *chans = BC.n;
    *pending = BC.n && BC.c[0].pending.id[0];
    *requests = BC.n ? BC.c[0].nreq : 0;
    *members = BC.n ? BC.c[0].nmembers : 0;
}
void ui_bot_channels_test_confirm(void) { if (BC.n && BC.c[0].pending.id[0]) send(&BC.c[0], &(change){ .owner = BC.c[0].pending.id, .enabled = -1 }); }
void ui_bot_channels_test_let_in(void) { if (BC.n && BC.c[0].nreq) send(&BC.c[0], &(change){ .add = BC.c[0].req[0].id, .enabled = -1 }); }
