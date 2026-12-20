/* RK_BROWSE's answer, written as lines (proto/msg.h; docs/remote.md "远程时添加项目"): what the core on the machine a
 * window is on lists for it, and what the window (ui/views/envview.c) and the phone apps' client read. The core writes
 * it with the yc_browse_put_* below, the readers read it with yc_browse_parse, which trusts nothing (fuzz_browse).
 *
 *   <the folder, absolute, as the core resolved it>
 *   <a folder in it>                    key.n 0 (the first form; the phone apps' client)
 *   <modified, Unix s>\t<a folder>      key.n 1 or 2: each with its modified time (0 not known)
 *   f\t<modified>\t<bytes>\t<a file>    key.n 2: the files too (a file picker's), after the folders
 *   .                                   the hidden ones (a leading dot) after it
 *   m\t<how many more>                  past YC_BROWSE_MAX
 *   p\t<kind>\t<path>\t<its own name>   key.n 1 or 2 and the home asked for (path ""): that machine's places, YC_PLACE_*; the
 *                                       name the system gives a volume (may be empty: the reader names it)
 *
 * A reader takes both forms: a core of an older version answers key.n 1 with the first. A name with a new line in it
 * is not listed (it cannot be written); a place's path with a tab is not either. */
#ifndef YC_PROTO_BROWSE_H
#define YC_PROTO_BROWSE_H
#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_BROWSE_PLACES 32   /* places listed at most; past them left out (a machine with more volumes than that) */
enum {
    YC_PLACE_HOME = 'h', YC_PLACE_DESKTOP = 'd', YC_PLACE_DOCUMENTS = 'o', YC_PLACE_DOWNLOADS = 'w',
    YC_PLACE_ROOT = 'r',      /* the file system's root (not on Windows) */
    YC_PLACE_VOLUME = 'v',    /* a disk, a drive letter, a mounted volume */
    YC_PLACE_NETWORK = 'n',   /* a network drive (Windows: its name not asked, the server may be off) */
    YC_PLACE_REMOVABLE = 'x', /* a removable or optical drive */
};

typedef struct {
    void (*dir)(void *u, const char *path, size_t n);
    void (*folder)(void *u, const char *name, size_t n, int64_t modified, bool hidden);
    void (*file)(void *u, const char *name, size_t n, int64_t modified, uint64_t bytes, bool hidden);
    void (*more)(void *u, int n);
    void (*place)(void *u, int kind, const char *path, size_t pn, const char *name, size_t nn);
} yc_browse_sink;   /* any of them NULL: not wanted. The pointers are into the blob */
void yc_browse_parse(const char *blob, size_t n, const yc_browse_sink *sink, void *u);

void yc_browse_put_folder(yb_buf *b, const char *name, int64_t modified, bool with_time);   /* (a name with '\n': left out) */
void yc_browse_put_file(yb_buf *b, const char *name, int64_t modified, uint64_t bytes);     /* (the same) */
void yc_browse_put_place(yb_buf *b, int kind, const char *path, const char *name);           /* (a path with '\t' or '\n': left out) */

#endif
