/* A bot's channels in its settings (docs/bots.md): a card each, drawn from what the core says of its kind (its name, how
 * to get what it asks for, its settings: a text, a secret, a switch, or a code to scan instead), so a new channel needs nothing here: its settings
 * (a secret is set here, never shown back), whether it runs, its owner (the first to write it privately waits here to be
 * confirmed), its members, the people who asked for access (added, or let go), on or off, removed. RK_BOT_CHANNELS (the
 * core's, from memory) decoded when its version changes; every change is CMD_BOT_CHANNEL at once (not with the page's
 * Save: a secret is not kept in it). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <cui/cui_app.h>   /* cui_app_open_url: the page a code to scan leads to */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define CHANS_SHOWN 8          /* a bot's channels shown */
#define KINDS_SHOWN 16         /* channels there are */
#define FIELDS_SHOWN 8         /* a channel's settings (the core's YC_CH_FIELDS_MAX) */
#define MEMBERS_SHOWN 64       /* the core keeps 64 */
#define REQUESTS_SHOWN 20      /* the core keeps 20 */

typedef struct { char id[129], name[129]; } person;
enum { F_TEXT, F_SECRET, F_SWITCH };
typedef struct { char key[32], label[64], hint[64]; int kind; bool required; } field;   /* label, hint: the core's ids (yc_tr_core) */
typedef struct { char id[32], name[48], note[64], person[64], signup[64], signup_note[64]; bool available; field f[FIELDS_SHOWN]; int nf; } kind_row;   /* signup: "" none; available: not on this system */
enum { S_NONE, S_STARTING, S_SHOW, S_REFUSED, S_EXPIRED, S_FAILED };   /* signing up by a code (the core's "sign") */
typedef struct {
    int64_t id;
    char kind[32], owner[129];
    int state;                 /* YC_CH_*, -1 not running */
    int k;                     /* its kind, in BC.k; -1 not one this window was told of */
    char text[FIELDS_SHOWN][513];   /* its settings, as its kind's fields: a text */
    bool on[FIELDS_SHOWN];          /* a switch: on; a secret: set */
    char why[320];             /* what is wrong with it, the other side's words; "" nothing said */
    bool enabled, complete, owner_low;   /* owner_low: what its owner says there runs a tier lower too (BT3) */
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
    kind_row k[KINDS_SHOWN];
    int nk;
    char val[FIELDS_SHOWN][513];   /* the settings being typed (the secrets cleared once sent) */
    bool on[FIELDS_SHOWN];
    char member[129];          /* an id being typed */
    int64_t form_for;          /* the channel whose settings are open; -1 a new one of form_kind; 0 none */
    int form_kind;
    bool by_hand;              /* the form's settings typed though a code could be scanned */
    struct { int state, k; char url[1024], why[320]; } sign;
    bool sign_let_go;          /* cancelled here: what was open stays */
    bool form_open;            /* false: closing (form_for kept until it is) */
} BC;

static void str_to(char *out, size_t cap, yyjson_val *v) { const char *s = yyjson_get_str(v); yb_snprintf(out, cap, "%s", s ? s : ""); }

static const kind_row *kind_named(const char *id, int *at) {
    for (int i = 0; i < BC.nk; i++) if (!strcmp(BC.k[i].id, id)) { *at = i; return &BC.k[i]; }
    *at = -1;
    return NULL;
}

static void decode_kinds(yyjson_val *kinds) {
    size_t i, n, j, m;
    yyjson_val *o, *x;
    BC.nk = 0;
    if (yyjson_is_arr(kinds)) yyjson_arr_foreach(kinds, i, n, o) {
        if (BC.nk == KINDS_SHOWN) break;
        kind_row *k = &BC.k[BC.nk++];
        memset(k, 0, sizeof *k);
        str_to(k->id, sizeof k->id, yyjson_obj_get(o, "id"));
        str_to(k->name, sizeof k->name, yyjson_obj_get(o, "name"));
        str_to(k->note, sizeof k->note, yyjson_obj_get(o, "note"));
        str_to(k->person, sizeof k->person, yyjson_obj_get(o, "person"));
        str_to(k->signup, sizeof k->signup, yyjson_obj_get(o, "signup"));
        str_to(k->signup_note, sizeof k->signup_note, yyjson_obj_get(o, "signup_note"));
        k->available = !yyjson_is_false(yyjson_obj_get(o, "available"));
        yyjson_val *fs = yyjson_obj_get(o, "fields");
        if (yyjson_is_arr(fs)) yyjson_arr_foreach(fs, j, m, x) {
            if (k->nf == FIELDS_SHOWN) break;
            field *f = &k->f[k->nf++];
            const char *kind = yyjson_get_str(yyjson_obj_get(x, "kind"));
            str_to(f->key, sizeof f->key, yyjson_obj_get(x, "key"));
            str_to(f->label, sizeof f->label, yyjson_obj_get(x, "label"));
            str_to(f->hint, sizeof f->hint, yyjson_obj_get(x, "hint"));
            f->kind = kind && !strcmp(kind, "secret") ? F_SECRET : kind && !strcmp(kind, "switch") ? F_SWITCH : F_TEXT;
            f->required = yyjson_get_bool(yyjson_obj_get(x, "required"));
        }
    }
}

static void decode_sign(yyjson_val *o) {
    static const char *const STATES[] = { "", "starting", "show", "refused", "expired", "failed" };
    const char *kind = yyjson_get_str(yyjson_obj_get(o, "kind")), *st = yyjson_get_str(yyjson_obj_get(o, "state"));
    int before = BC.sign.state;
    memset(&BC.sign, 0, sizeof BC.sign);
    for (int i = 1; st && i < (int)(sizeof STATES / sizeof STATES[0]); i++) if (!strcmp(st, STATES[i])) BC.sign.state = i;
    if (!kind || !kind_named(kind, &BC.sign.k)) BC.sign.state = S_NONE;
    if (before && !BC.sign.state) { if (!BC.sign_let_go) BC.form_open = false; BC.sign_let_go = false; }   /* (done: its channel is there) */
    str_to(BC.sign.url, sizeof BC.sign.url, yyjson_obj_get(o, "url"));
    str_to(BC.sign.why, sizeof BC.sign.why, yyjson_obj_get(o, "why"));
}

static void decode(int64_t bot, const ui_res *r) {
    if (BC.bot != bot) { memset(&BC, 0, sizeof BC); BC.bot = bot; }
    if (!r->blob || r->ver == BC.ver) return;
    BC.ver = r->ver;
    BC.n = 0;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    size_t i, n, j, m;
    yyjson_val *o, *x, *root = yyjson_doc_get_root(d), *chans = yyjson_obj_get(root, "channels");
    decode_kinds(yyjson_obj_get(root, "kinds"));
    decode_sign(yyjson_obj_get(root, "sign"));
    if (yyjson_is_arr(chans)) yyjson_arr_foreach(chans, i, n, o) {
        if (BC.n == CHANS_SHOWN) break;
        chan_row *c = &BC.c[BC.n++];
        memset(c, 0, sizeof *c);
        c->id = yyjson_get_sint(yyjson_obj_get(o, "id"));
        str_to(c->kind, sizeof c->kind, yyjson_obj_get(o, "kind"));
        str_to(c->owner, sizeof c->owner, yyjson_obj_get(o, "owner"));
        c->state = (int)yyjson_get_int(yyjson_obj_get(o, "state"));
        str_to(c->why, sizeof c->why, yyjson_obj_get(o, "why"));
        c->enabled = yyjson_get_bool(yyjson_obj_get(o, "enabled"));
        c->complete = yyjson_get_bool(yyjson_obj_get(o, "complete"));
        const kind_row *k = kind_named(c->kind, &c->k);
        for (int f = 0; k && f < k->nf; f++) {
            yyjson_val *v = yyjson_obj_get(yyjson_obj_get(o, "fields"), k->f[f].key);
            if (k->f[f].kind == F_TEXT) str_to(c->text[f], sizeof c->text[f], v);
            else c->on[f] = yyjson_get_bool(v);
        }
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
    bool there = BC.form_for <= 0;
    for (int j2 = 0; j2 < BC.n; j2++) there |= BC.c[j2].id == BC.form_for;
    if (!there || BC.form_kind >= BC.nk) { BC.form_for = 0; BC.form_open = false; }   /* (its channel removed) */
    yyjson_doc_free(d);
}

/* the channel as it is, with the changes asked for: CMD_BOT_CHANNEL (the core wants the whole record) */
typedef struct { const char *owner, *add, *drop, *drop_request; int enabled; bool drop_pending, flip_low, fields; } change;   /* fields: the open form's */

static void send(const chan_row *c, const change *ch) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *mem = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    if (c) yyjson_mut_obj_add_int(d, o, "id", c->id);
    yyjson_mut_obj_add_str(d, o, "kind", c ? c->kind : BC.k[BC.form_kind].id);
    const char *owner = ch->owner ? ch->owner : c ? c->owner : "";
    yyjson_mut_obj_add_strcpy(d, o, "owner", owner);
    for (int i = 0; c && i < c->nmembers; i++) if (!ch->drop || strcmp(ch->drop, c->members[i].id)) yyjson_mut_arr_add_strcpy(d, mem, c->members[i].id);
    if (ch->add && *ch->add) yyjson_mut_arr_add_strcpy(d, mem, ch->add);
    yyjson_mut_obj_add_val(d, o, "members", mem);
    yyjson_mut_obj_add_bool(d, o, "enabled", ch->enabled >= 0 ? ch->enabled != 0 : c ? c->enabled : true);
    int at = c ? c->k : BC.form_kind;
    if (ch->fields && at >= 0) {
        const kind_row *k = &BC.k[at];
        yyjson_mut_val *f = yyjson_mut_obj(d);
        for (int i = 0; i < k->nf; i++) {
            yyjson_mut_val *key = yyjson_mut_str(d, k->f[i].key);
            if (k->f[i].kind == F_SWITCH) yyjson_mut_obj_add(f, key, yyjson_mut_bool(d, BC.on[i]));
            else if (k->f[i].kind == F_TEXT || BC.val[i][0]) yyjson_mut_obj_add(f, key, yyjson_mut_strcpy(d, BC.val[i]));   /* (a secret left empty: as it was) */
        }
        yyjson_mut_obj_add_val(d, o, "fields", f);
    }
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
    static char s[200];
    const char *name = c->k >= 0 ? yc_tr_core_rot(BC.k[c->k].name) : c->kind;
    if (c->k >= 0 && !BC.k[c->k].available) return TR(botch_not_here);
    if (!c->complete) return TR(botch_not_set_up);
    if (!c->enabled) return TR(botch_off);
    switch (c->state) {
    case YC_CH_CONNECTING: return TR(botch_connecting);
    case YC_CH_CONNECTED: return TR(botch_connected);
    case YC_CH_BAD_CREDENTIALS: TRF(s, sizeof s, botch_refused, TS("name", name)); return s;
    case YC_CH_ERROR: TRF(s, sizeof s, botch_unreachable, TS("name", name)); return s;
    default: return TR(botch_stopped);
    }
}

static int tone_of(const chan_row *c) {
    return c->state == YC_CH_CONNECTED ? KIT_TONE_ADDED : c->state == YC_CH_BAD_CREDENTIALS || c->state == YC_CH_ERROR ? KIT_TONE_WARNING : KIT_TONE_DIM;
}

static void form_open(const chan_row *c, int kind) {   /* c NULL: a new one of kind */
    BC.form_for = c ? c->id : -1;
    BC.form_kind = c ? c->k : kind;
    BC.form_open = true;
    BC.by_hand = false;
    memset(BC.val, 0, sizeof BC.val);
    memset(BC.on, 0, sizeof BC.on);
    const kind_row *k = &BC.k[BC.form_kind];
    for (int i = 0; c && i < k->nf; i++) {
        if (k->f[i].kind == F_TEXT) memcpy(BC.val[i], c->text[i], sizeof BC.val[i]);
        if (k->f[i].kind == F_SWITCH) BC.on[i] = c->on[i];
    }
}

static bool form_can_save(const kind_row *k, const chan_row *c) {
    for (int i = 0; i < k->nf; i++)
        if (k->f[i].required && k->f[i].kind != F_SWITCH && !BC.val[i][0] && !(k->f[i].kind == F_SECRET && c && c->on[i])) return false;
    return true;
}

/* signing up by a code: started (a new channel, or c again), let go */
static void sign_cmd(int op, const chan_row *c) {
    yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL);
    m->ver = (uint64_t)BC.bot;
    m->i1 = op;
    BC.sign_let_go = op == 3;
    if (op == 2) m->s1 = yb_printf("{\"kind\":\"%s\",\"id\":%lld}", BC.k[BC.form_kind].id, c ? (long long)c->id : 0LL);
    yc_core_send(m);
}

static void form_close(void) {   /* (the secrets not kept here once they went) */
    for (int i = 0; BC.form_kind < BC.nk && i < BC.k[BC.form_kind].nf; i++) if (BC.k[BC.form_kind].f[i].kind == F_SECRET) memset(BC.val[i], 0, sizeof BC.val[i]);
    BC.form_open = false;
}

/* the code to scan, or how that went. Its place is kept while its address is on its way */
#define SIGN_SIDE 300.0f
static float sign_side(void) {   /* a whole number of pixels a module, 3 at least; its place while it is not known yet */
    int n = BC.sign.state == S_SHOW ? ui_qr_size(BC.sign.url) : 0;
    float cell = n ? (float)(int)(SIGN_SIDE / (float)n) : 0;
    return n ? (cell < 3 ? 3 : cell) * (float)n : 255;
}

static void sign_block(cui_ctx *ui, const chan_row *c) {
    const kind_row *k = &BC.k[BC.form_kind];
    bool going = BC.sign.state == S_STARTING || BC.sign.state == S_SHOW;
    if (going) {
        kit_text(ui, yc_tr_core_rot(k->signup_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        float side = sign_side();
        if (BC.sign.state == S_SHOW && !ui_qr_size(BC.sign.url)) kit_text(ui, TR(botch_sign_open_only), .small = true, .fill = true);
        else if (BC.sign.state == S_SHOW) ui_qr(ui, "bc-sign-qr", BC.sign.url, side);
        else kit_skeleton_box(ui, "bc-sign-wait", CUI_PX(side), CUI_PX(side), 0, 0, 0);
    } else {
        char s[480];
        if (BC.sign.state == S_FAILED) TRF(s, sizeof s, botch_sign_failed, TS("why", BC.sign.why[0] ? BC.sign.why : "?"));
        kit_text(ui, BC.sign.state == S_FAILED ? s : BC.sign.state == S_REFUSED ? TR(botch_sign_refused) : TR(botch_sign_expired), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    }
    kit_actions(ui, false) {
        if (kit_button(ui, "bc-sign-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) sign_cmd(3, NULL);
        if (going) { if (kit_button(ui, "bc-sign-open", TR(botch_sign_open), KIT_BUTTON_NEUTRAL, BC.sign.state == S_SHOW)) cui_app_open_url(BC.sign.url); }
        else if (kit_button(ui, "bc-sign-again", TR(botch_sign_again), KIT_BUTTON_PRIMARY, true)) sign_cmd(2, c);
    }
}

/* a channel's settings, as its kind describes them; c NULL: a new one's. stays: one not set up yet, nothing to go back to */
#define FIELD_H 46.0f          /* a text's: its label and its box; a switch's row is 24 */
#define FORM_NOTE_H 36.0f      /* two lines at most widths */
static void form(cui_ctx *ui, const chan_row *c, bool stays) {
    const kind_row *k = &BC.k[BC.form_kind];
    bool signing = BC.sign.state != S_NONE && BC.sign.k == BC.form_kind, can_sign = k->signup[0] && !BC.by_hand;
    float h = FORM_NOTE_H + 28 + 8 + (c ? 0 : 28);
    if (signing) h += sign_side();
    for (int i = 0; !signing && !can_sign && i < k->nf; i++) h += (k->f[i].kind == F_SWITCH ? 24 : FIELD_H) + 8;
    float fold = kit_fold_progress(ui, "bc-form", BC.form_open);
    if (!BC.form_open && fold <= 0) { BC.form_for = 0; return; }
    if (!kit_fold_begin(ui, fold, BC.form_open, h)) return;
    cui_column(ui, .width = CUI_FILL, .gap = 8) {
        if (!c) kit_text(ui, yc_tr_core_rot(k->name), .medium = true, .nowrap = true);
        if (signing) sign_block(ui, c);
        else if (can_sign) {   /* (scanning first; the settings by hand for who has them) */
            kit_text(ui, yc_tr_core_rot(k->signup_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            kit_actions(ui, false) {
                if (!stays && kit_button(ui, "bc-form-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) form_close();
                if (kit_button(ui, "bc-by-hand", TR(botch_by_hand), KIT_BUTTON_NEUTRAL, true)) BC.by_hand = true;
                if (kit_button(ui, "bc-sign", yc_tr_core_rot(k->signup), KIT_BUTTON_PRIMARY, BC.form_open)) sign_cmd(2, c);
            }
        } else {
            kit_text(ui, yc_tr_core_rot(k->note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            for (int i = 0; i < k->nf; i++) {
                const field *f = &k->f[i];
                cui_push_id_int(ui, i);
                if (f->kind == F_SWITCH) {
                    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                        if (kit_switch(ui, "bc-switch", BC.on[i])) BC.on[i] = !BC.on[i];
                        kit_text(ui, yc_tr_core_rot(f->label), .fill = true);
                    }
                } else {
                    bool kept = f->kind == F_SECRET && c && c->on[i];
                    cui_column(ui, .width = CUI_FILL, .gap = 4) {
                        kit_text(ui, yc_tr_core_rot(f->label), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
                        kit_input(ui, "bc-value", BC.val[i], sizeof BC.val[i], .framed = true, .password = f->kind == F_SECRET,
                                  .placeholder = kept ? TR(botch_kept) : yc_tr_core_rot(f->hint));
                    }
                }
                cui_pop_id(ui);
            }
            kit_actions(ui, false) {
                if (!stays && kit_button(ui, "bc-form-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) form_close();
                if (kit_button(ui, "bc-form-save", TR(botch_save), KIT_BUTTON_PRIMARY, BC.form_open && form_can_save(k, c))) {
                    send(c, &(change){ .fields = true, .enabled = -1 });
                    form_close();
                }
            }
        }
    }
    kit_fold_end(ui);
}

static void card(cui_ctx *ui, const chan_row *c) {
    cui_push_id_int(ui, (int)c->id);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, c->k >= 0 ? yc_tr_core_rot(BC.k[c->k].name) : c->kind, .medium = true, .nowrap = true);
        kit_text(ui, state_text(c), .small = true, .tone = tone_of(c), .nowrap = true, .fill = true);
        if (kit_switch(ui, "bc-on", c->enabled)) send(c, &(change){ .enabled = !c->enabled });
    }
    if (c->why[0]) kit_text(ui, c->why, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    if (c->k >= 0) {
        if (!c->complete && !BC.form_for) form_open(c, 0);
        if (BC.form_for == c->id) form(ui, c, !c->complete);
        else if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(botch_change))) form_open(c, 0);
    }
    /* its owner: confirmed, waiting to be confirmed, or the first to write privately will be asked about here */
    if (c->owner[0]) {
        char s[200];
        TRF(s, sizeof s, botch_owner_is, TS("id", c->owner));
        kit_text(ui, s, .small = true, .fill = true);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* BT3: what this gives whoever holds that account */
            if (kit_switch(ui, "bc-owner-full", !c->owner_low)) send(c, &(change){ .flip_low = true, .enabled = -1 });
            kit_text(ui, TR(botch_owner_full), .fill = true);
        }
        kit_text(ui, TR(botch_owner_full_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    } else if (c->pending.id[0]) {
        char s[320];
        TRF(s, sizeof s, botch_owner_wants, TS("name", c->pending.name), TS("id", c->pending.id));
        kit_text(ui, s, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        kit_actions(ui, false) {
            if (kit_button(ui, "bc-not-owner", TR(botch_not_owner), KIT_BUTTON_GHOST, true)) send(c, &(change){ .drop_pending = true, .enabled = -1 });
            if (kit_button(ui, "bc-confirm-owner", TR(botch_confirm_owner), KIT_BUTTON_PRIMARY, true)) send(c, &(change){ .owner = c->pending.id, .enabled = -1 });
        }
    } else kit_text(ui, TR(botch_owner_none), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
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
    if (!c->nmembers) kit_text(ui, TR(botch_members_none), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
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
        cui_box(ui, .width = CUI_FILL) { kit_input(ui, "bc-member-id", BC.member, sizeof BC.member, .framed = true, .placeholder = c->k >= 0 ? yc_tr_core_rot(BC.k[c->k].person) : ""); }
        if (kit_button(ui, "bc-member-add", TR(botch_member_add), KIT_BUTTON_NEUTRAL, BC.member[0] != 0)) { send(c, &(change){ .add = BC.member, .enabled = -1 }); BC.member[0] = 0; }
    }
    if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(botch_delete))) cui_popover_open(ui, "bc-ask");
    if (kit_confirm(ui, "bc-ask", .title = TR(botch_delete_title), .description = TR(botch_delete_desc), .action = TR(role_delete))) { yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL); m->ver = (uint64_t)BC.bot; m->i1 = 1; m->s1 = yb_printf("{\"id\":%lld}", (long long)c->id); yc_core_send(m); }
    cui_pop_id(ui);
}

/* botsettings.c's: who can reach it */
void ui_bot_channels_section(cui_ctx *ui, int64_t bot) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_CHANNELS, bot, 0, NULL }, YC_PRIO_VISIBLE);
    decode(bot, r);
    kit_text(ui, TR(botch_title), .small = true, .tone = KIT_TONE_MUTED);
    kit_text(ui, TR(botch_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    if (!BC.n && ui_res_wait(ui, r, "bc-wait", 2, 24, 0)) return;
    if (BC.sign.state != S_NONE && !BC.form_for) {   /* (going on since these settings were last open) */
        const chan_row *c = NULL;
        for (int i = 0; i < BC.n; i++) if (BC.c[i].k == BC.sign.k) c = &BC.c[i];
        form_open(c, BC.sign.k);
    }
    for (int i = 0; i < BC.n; i++) card(ui, &BC.c[i]);
    bool any = false;
    for (int i = 0; i < BC.nk; i++) {   /* one of each kind a bot */
        bool has = false;
        for (int j = 0; j < BC.n; j++) has |= BC.c[j].k == i;
        if (has) { if (BC.form_for == -1 && BC.form_kind == i) { BC.form_for = 0; BC.form_open = false; } continue; }
        if (BC.form_for == -1 && BC.form_kind == i) { cui_push_id_int(ui, -1 - i); form(ui, NULL, false); cui_pop_id(ui); }
        else any = true;
    }
    if (any) cui_row(ui, .width = CUI_FILL, .gap = 6, .wrap = true) {
        for (int i = 0; i < BC.nk; i++) {
            bool has = BC.form_for == -1 && BC.form_kind == i;
            for (int j = 0; j < BC.n; j++) has |= BC.c[j].k == i;
            if (has) continue;
            char s[96];
            TRF(s, sizeof s, botch_add, TS("name", yc_tr_core_rot(BC.k[i].name)));
            cui_push_id_int(ui, i);
            if (kit_button(ui, "bc-add", s, KIT_BUTTON_NEUTRAL, BC.k[i].available)) form_open(NULL, i);
            if (!BC.k[i].available) kit_text(ui, TR(botch_not_here), .small = true, .tone = KIT_TONE_MUTED);
            cui_pop_id(ui);
        }
    }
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
/* its form opened for a new one of a kind, its code asked for (op 2) or let go (3); what is shown ("" nothing), its address's */
void ui_bot_channels_test_sign(const char *kind, int op) {
    int at;
    if (op == 2 && kind_named(kind, &at)) { form_open(NULL, at); }
    sign_cmd(op, NULL);
}
int ui_bot_channels_test_state(void) { return BC.n ? BC.c[0].state : -1; }
const char *ui_bot_channels_test_signing(int *modules) {
    static const char *const WORDS[] = { "", "starting", "show", "refused", "expired", "failed" };
    *modules = BC.sign.state == S_SHOW ? ui_qr_size(BC.sign.url) : 0;
    return WORDS[BC.sign.state];
}
/* its form opened for a new one of a kind, filled in (values as its fields, "1" a switch on), saved as its button would */
bool ui_bot_channels_test_new(const char *kind, const char *const *values, bool save) {
    int at;
    const kind_row *k = kind_named(kind, &at);
    if (!k) return false;
    if (BC.form_for != -1 || BC.form_kind != at) form_open(NULL, at);
    for (int i = 0; i < k->nf; i++) {
        if (k->f[i].kind == F_SWITCH) BC.on[i] = !strcmp(values[i], "1");
        else yb_snprintf(BC.val[i], sizeof BC.val[i], "%s", values[i]);
    }
    if (!save) return true;
    if (!form_can_save(k, NULL)) return false;
    send(NULL, &(change){ .fields = true, .enabled = -1 });
    form_close();
    return true;
}
