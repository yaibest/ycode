/* The platform's field (docs/remote.md "平台地址"), the same on the settings page (this computer as a host) and in the
 * environment dialog (a device reaching a host on a platform): what is typed is the platform's address
 * ("plat.example.com"), its link ("ycode://platform/...") or its config (JSON). A link or a config is used as it is; an
 * address is looked up first (CMD_REMOTE FETCH: the core fetches /.well-known/ycode-platform.json), and what came back
 * is shown before it is used: the platform's name, its fingerprint (its id: the hash of its root key), and a warning
 * when that address gave this computer another platform before (another root: a new platform, or someone else's).
 * With nothing typed and none set, the official platform the build ships is offered (none in a build without one). */
#include "base/util.h"
#include "proto/link.h"
#include "proto/platform.h"
#include "ui/kit/kit.h"
#include "ui/lang/tr.h"
#include "ui/model.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <string.h>
#include <yyjson.h>

static struct {
    char asked[32];                /* the field that asked (its id); "" none */
    unsigned seq;                  /* M.platfetch_seq when asked */
    unsigned got;                  /* M.platfetch_seq read into the fields below */
    char name[128], id[17], old[17];
    bool changed;
    int official;                  /* 0 not looked at, 1 none, 2 there */
    char official_name[128], official_id[17];
} P;

/* "0123456789abcdef" as "0123-4567-89ab-cdef" */
static void fingerprint(const char *id, char *out, size_t cap) {
    if (strlen(id) != 16) { yc_snprintf(out, cap, "%s", id); return; }
    yc_snprintf(out, cap, "%.4s-%.4s-%.4s-%.4s", id, id + 4, id + 8, id + 12);
}

static void read_answer(void) {
    P.got = M.platfetch_seq;
    P.name[0] = P.id[0] = P.old[0] = 0;
    P.changed = false;
    if (!M.platfetch_info) return;
    yyjson_doc *d = yyjson_read(M.platfetch_info, strlen(M.platfetch_info), 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *s;
    if ((s = yyjson_get_str(yyjson_obj_get(o, "name")))) yc_snprintf(P.name, sizeof P.name, "%s", s);
    if ((s = yyjson_get_str(yyjson_obj_get(o, "id")))) yc_snprintf(P.id, sizeof P.id, "%s", s);
    if ((s = yyjson_get_str(yyjson_obj_get(o, "old")))) yc_snprintf(P.old, sizeof P.old, "%s", s);
    P.changed = yyjson_get_bool(yyjson_obj_get(o, "changed"));
    yyjson_doc_free(d);
}

static void look_official(void) {
    if (P.official) return;
    P.official = 1;
    size_t n = 0;
    const char *c = yc_official_platform(&n);
    yc_platform p;
    const char *why = NULL;
    if (c && yc_platform_parse(c, n, &p, &why)) {   /* (once: a small JSON, pure) */
        P.official = 2;
        yc_snprintf(P.official_name, sizeof P.official_name, "%s", p.name);
        yc_snprintf(P.official_id, sizeof P.official_id, "%s", p.id);
        yc_platform_free(&p);
    }
}

bool ui_platform_official(const char **name) {
    look_official();
    if (name) *name = P.official == 2 ? P.official_name : NULL;
    return P.official == 2;
}

/* a link or a config: used as it is */
static bool is_config(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    return !strncmp(s, "ycode://platform/", 17) || *s == '{';
}

static char test_id[32], test_addr[256];   /* (self test: an address typed into a field, looked up) */
void ui_platform_test_lookup(const char *id, const char *addr) {
    yc_snprintf(test_id, sizeof test_id, "%s", id);
    yc_snprintf(test_addr, sizeof test_addr, "%s", addr);
}

const char *ui_platform_field(cui_ctx *ui, const char *id, char *buf, size_t cap, bool offer_official) {
    const char *use = NULL;
    bool test_go = test_id[0] && !strcmp(test_id, id);
    if (test_go) { yc_snprintf(buf, cap, "%s", test_addr); test_id[0] = 0; }
    bool mine = !strcmp(P.asked, id);
    bool waiting = mine && P.seq == M.platfetch_seq;
    if (mine && !waiting && P.got != M.platfetch_seq) read_answer();
    char iid[48], bid[48];
    yc_snprintf(iid, sizeof iid, "%s-in", id);
    yc_snprintf(bid, sizeof bid, "%s-go", id);
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            int f = 0;
            cui_box(ui, .width = CUI_FILL) { f = kit_input(ui, iid, buf, cap, .framed = true, .placeholder = TR(platform_field_hint)); }
            if ((f & CUI_CHANGED) && mine) P.asked[0] = 0;   /* (changed: the answer shown was for what was there) */
            bool cfg = is_config(buf);
            const char *label = waiting ? TR(platform_field_looking) : cfg ? TR(remote_platform_use) : TR(platform_field_look);
            bool go = kit_button(ui, bid, label, KIT_BUTTON_NEUTRAL, buf[0] != 0 && !waiting);
            if ((go || test_go || (f & CUI_SUBMITTED)) && buf[0] && !waiting) {
                if (cfg) use = buf;
                else {
                    yc_msg *m = yc_msg_new(CMD_REMOTE);
                    m->i1 = YC_REMOTE_FETCH;
                    m->s1 = yc_strdup(buf);
                    yc_home_send(m);
                    yc_snprintf(P.asked, sizeof P.asked, "%s", id);
                    P.seq = M.platfetch_seq;
                }
            }
        }
        mine = !strcmp(P.asked, id);
        if (mine && !waiting && P.got == M.platfetch_seq) {
            if (M.platfetch_error) { char e[300]; kit_text(ui, yc_tr_core(M.platfetch_error, e, sizeof e), .small = true, .tone = KIT_TONE_ERROR); }
            else if (M.platfetch_config) {
                char fp[24], line[300];
                fingerprint(P.id, fp, sizeof fp);
                TRF(line, sizeof line, platform_field_found, TS("name", P.name[0] ? P.name : "\xe2\x80\x94"), TS("fp", fp));
                if (P.changed) {
                    char ofp[24], warn[400];
                    fingerprint(P.old, ofp, sizeof ofp);
                    TRF(warn, sizeof warn, platform_field_changed_desc, TS("fp", fp), TS("old", ofp));
                    kit_alert(ui, TR(platform_field_changed), warn, KIT_TONE_WARNING);
                }
                cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_box(ui, .width = CUI_FILL) { kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED); }
                    char uid[48], cid[48];
                    yc_snprintf(uid, sizeof uid, "%s-use", id);
                    yc_snprintf(cid, sizeof cid, "%s-no", id);
                    if (kit_button(ui, cid, TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) P.asked[0] = 0;
                    if (kit_button(ui, uid, P.changed ? TR(platform_field_use_anyway) : TR(remote_platform_use), P.changed ? KIT_BUTTON_DANGER : KIT_BUTTON_PRIMARY, true)) {
                        use = M.platfetch_config;
                        P.asked[0] = 0;
                    }
                }
            }
        }
        if (offer_official && !buf[0] && !mine && ui_platform_official(NULL)) {
            char fp[24], t[300], lid[48];
            fingerprint(P.official_id, fp, sizeof fp);
            TRF(t, sizeof t, platform_field_official, TS("name", P.official_name), TS("fp", fp));
            yc_snprintf(lid, sizeof lid, "%s-official", id);
            if (kit_link(ui, lid, t)) {
                size_t n = 0;
                use = yc_official_platform(&n);
            }
        }
    }
    return use;
}
