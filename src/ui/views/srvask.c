/* What an agent asks to do on a server (proto/msg.h YC_SRV_ASK_KEY; docs/design/remote/servers.md SV7), inside the request
 * card (views/chat.c ask_card): which server and whose login, marked when it is production or as root; the agent's reason as
 * its words; the folder; the command whole, in the card's scroll area, never cut. */
#include "ui/ui_internal.h"
#include "proto/sshtext.h"
#include <cui/cui_app.h>
#include <yyjson.h>
#include <string.h>

/* the request on screen, parsed once (a pane beside another may show another thread's: two kept) */
static struct { int64_t thread; int seq; size_t len; yyjson_doc *doc; unsigned used; } kept[2];
static unsigned clock_;

static yyjson_val *request(const ui_thread *t) {
    size_t len = t->ask_detail ? strlen(t->ask_detail) : 0;
    int at = 0;
    for (int i = 0; i < 2; i++) {
        if (kept[i].doc && kept[i].thread == t->id && kept[i].seq == t->ask_seq && kept[i].len == len) { kept[i].used = ++clock_; return yyjson_obj_get(yyjson_doc_get_root(kept[i].doc), YC_SRV_ASK_KEY); }
        if (kept[i].used < kept[at].used) at = i;
    }
    yyjson_doc_free(kept[at].doc);
    kept[at].doc = len ? yyjson_read(t->ask_detail, len, 0) : NULL;
    kept[at].thread = t->id;
    kept[at].seq = t->ask_seq;
    kept[at].len = len;
    kept[at].used = ++clock_;
    return yyjson_obj_get(yyjson_doc_get_root(kept[at].doc), YC_SRV_ASK_KEY);
}

static const char *str(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }

const char *ui_srvask_kind(const ui_thread *t) {
    switch (yyjson_get_int(yyjson_obj_get(request(t), "kind"))) {
    case YC_SRVLOG_UPLOAD: return TR(srvask_kind_upload);
    case YC_SRVLOG_DOWNLOAD: return TR(srvask_kind_download);
    case YC_SRVLOG_LIST: return TR(srvask_kind_list);
    default: return TR(srvask_kind);
    }
}

/* 1.5 MB (1024s, as storageview.c) */
void ui_srvfile_size(char *out, size_t cap, double n) {
    if (n < 1024) yb_snprintf(out, cap, "%.0f B", n);
    else if (n < 1024 * 1024) yb_snprintf(out, cap, "%.1f KB", n / 1024);
    else if (n < 1024.0 * 1024 * 1024) yb_snprintf(out, cap, "%.1f MB", n / (1024 * 1024));
    else yb_snprintf(out, cap, "%.2f GB", n / (1024.0 * 1024 * 1024));
}

void ui_srvask_head(cui_ctx *ui, const ui_thread *t) {
    yyjson_val *o = request(t);
    bool production = yyjson_get_int(yyjson_obj_get(o, "tag")) == YC_SRV_TAG_PRODUCTION;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, str(o, "server"), .nowrap = true);
        if (production) kit_text(ui, TR(srv_tag_production), .small = true, .tone = KIT_TONE_WARNING, .nowrap = true);
        if (yyjson_get_bool(yyjson_obj_get(o, "sudo"))) kit_text(ui, TR(srvask_root), .small = true, .tone = KIT_TONE_WARNING, .nowrap = true);
        kit_text(ui, str(o, "login"), .small = true, .mono = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
    }
}

static void block(cui_ctx *ui, const char *id, const char *text, int tone) {
    const kit_palette *p = kit_pal();
    cui_box(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 7, .radius = 6, .bg = kit_over(p->popup_bg, p->hover)) {
        cui_selectable(ui, id) { kit_text(ui, text, .small = true, .mono = true, .tone = tone, .fill = true, .anywhere = true); }
    }
}

/* a label and a path, whole; `size` at its right */
static void path(cui_ctx *ui, const char *id, const char *label, const char *text, const char *size) {
    cui_row(ui, .width = CUI_FILL, .gap = 10) {
        cui_box(ui, .width = CUI_PX(36)) { kit_text(ui, label, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true); }
        cui_box(ui, .width = CUI_FILL) { cui_selectable(ui, id) { kit_text(ui, text, .small = true, .mono = true, .tone = KIT_TONE_TEXT, .fill = true, .anywhere = true); } }
        if (size) kit_text(ui, size, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
    }
}

void ui_srvask_body(cui_ctx *ui, const ui_thread *t) {
    yyjson_val *o = request(t);
    const char *why = str(o, "why"), *cwd = str(o, "cwd"), *into = str(o, "into");
    if (*why) kit_text(ui, TRS(srvask_why, TS("why", why)), .fill = true, .anywhere = true);
    if (yyjson_get_int(yyjson_obj_get(o, "kind")) == YC_SRVLOG_INPUT) {
        kit_text(ui, yyjson_get_bool(yyjson_obj_get(o, "eof")) ? TR(srvask_input_eof) : TR(srvask_input), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        block(ui, "srvask-into", into, KIT_TONE_DIM);
        kit_text(ui, TR(srvask_input_text), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    } else if (*str(o, "local")) {   /* a file: from where, to where */
        bool up = yyjson_get_int(yyjson_obj_get(o, "kind")) == YC_SRVLOG_UPLOAD;
        if (yyjson_get_bool(yyjson_obj_get(o, "over"))) kit_text(ui, up ? TR(srvask_over) : TR(srvask_over_here), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        char size[24];
        const kit_palette *p = kit_pal();
        ui_srvfile_size(size, sizeof size, yyjson_get_num(yyjson_obj_get(o, "size")));
        /* both in one block, so that where it goes is seen without scrolling the card */
        cui_column(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 7, .gap = 6, .radius = 6, .bg = kit_over(p->popup_bg, p->hover)) {
            path(ui, "srvask-from", TR(srvask_from), str(o, up ? "local" : "remote"), up ? size : NULL);
            path(ui, "srvask-command", TR(srvask_to), str(o, up ? "remote" : "local"), NULL);
        }
        return;
    } else if (*cwd) kit_text(ui, TRS(srvask_cwd, TS("path", cwd)), .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
    block(ui, "srvask-command", str(o, "command"), KIT_TONE_TEXT);
}
