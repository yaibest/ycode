/* Agent CLIs' own session files (core/agent/import.c), any bytes: byte 0 picks Claude Code's format or
 * Codex's and whether it is the list's quick look; the rest is the file. What comes out holds together:
 * the kept items within their limits, each with its text, a quick look with none. */
#include "core/agent/import.h"
#include "proto/msg.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    int agent = data[0] & 1 ? YC_IMPORT_CODEX : YC_IMPORT_CLAUDE;
    bool head = (data[0] & 2) != 0;
    yc_import im = { 0 };
    bool ok = yc_import_parse(&im, agent, (const char *)data + 1, size - 1, head);
    if (ok && (!im.session || !im.cwd)) abort();
    if (head && im.n) abort();
    if (im.n > YC_IMPORT_ITEMS || im.turns < 0 || im.turns > im.n) abort();
    for (int i = 0; i < im.n; i++) {
        const yc_import_item *it = &im.items[i];
        if (!it->text) abort();
        if (strlen(it->text) > YC_IMPORT_TEXT + 2 * YC_IMPORT_TEXT) abort();   /* a reply joined from parts: cut near the limit */
        if (it->kind == IT_TOOL && (!it->title || (it->output && strlen(it->output) > YC_IMPORT_OUT))) abort();
    }
    yc_import_free(&im);
    return 0;
}
