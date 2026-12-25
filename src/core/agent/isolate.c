/* Accounts of one CLI kept apart (isolate.h). */
#include "core/agent/isolate.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <stdlib.h>
#include <string.h>

#define GLOBAL_IMPORT "@~/.claude/CLAUDE.md\n"   /* Claude Code's own way to read another file: followed at each start */

static bool there(const char *dir, const char *name) {
    char *p = yb_printf("%s/%s", dir, name);
    bool is = yb_fs_kind_of(p, false) != YB_FS_NONE;   /* (a link that leads nowhere is there too: the person's) */
    free(p);
    return is;
}

/* one folder under two names (a link, another spelling): a file there would import itself */
static bool same_folder(const char *a, const char *b) {
    uv_fs_t ra, rb;
    bool ga = uv_fs_realpath(NULL, &ra, a, NULL) == 0 && ra.ptr, gb = uv_fs_realpath(NULL, &rb, b, NULL) == 0 && rb.ptr;
    bool same = !strcmp(a, b) || (ga && gb && !strcmp(ra.ptr, rb.ptr));
    uv_fs_req_cleanup(&ra);
    uv_fs_req_cleanup(&rb);
    return same;
}

bool yc_claude_instructions_missing(const char *home, const char *global) {
    if (!home || !global || there(home, "CLAUDE.md")) return false;
    return (there(global, "CLAUDE.md") || there(global, "rules")) && !same_folder(home, global);
}

bool yc_claude_instructions_link(const char *home, const char *global, int *err) {
    int e = 0;
    bool ok = true;
    if (same_folder(home, global)) return true;
    if (!there(home, "CLAUDE.md")) {   /* (written though there is no global one yet: read once there is) */
        char *p = yb_printf("%s/CLAUDE.md", home);
        ok = yb_fs_write_atomic(p, GLOBAL_IMPORT, strlen(GLOBAL_IMPORT), YB_FS_FILE_PRIVATE, &e);
        free(p);
    }
    if (ok && there(global, "rules") && !there(home, "rules")) {
        char *from = yb_printf("%s/rules", global), *at = yb_printf("%s/rules", home);
        ok = yb_fs_link_dir(from, at, &e);
        free(from);
        free(at);
    }
    if (!ok && err) *err = e;
    return ok;
}
