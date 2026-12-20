/* RK_BROWSE's answer (proto/browse.h): any bytes, as another machine's core may send. Every name, path and place the
 * parse hands over lies inside the input; what yc_browse_put_* writes reads back as it was. */
#include "proto/browse.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char *lo, *hi;
static void inside(const char *p, size_t n) { if (n && (p < lo || p + n > hi)) abort(); }
static void on_dir(void *u, const char *p, size_t n) { (void)u; inside(p, n); if (memchr(p, '\n', n)) abort(); }
static void on_folder(void *u, const char *p, size_t n, int64_t t, bool h) {
    (void)u; (void)h; inside(p, n);
    if (!n || memchr(p, '\n', n) || t < 0) abort();
}
static void on_file(void *u, const char *p, size_t n, int64_t t, uint64_t bytes, bool h) {
    (void)u; (void)h; (void)bytes; inside(p, n);
    if (!n || memchr(p, '\n', n) || t < 0) abort();
}
static void on_more(void *u, int n) { (void)u; (void)n; }
static void on_place(void *u, int kind, const char *p, size_t pn, const char *nm, size_t nn) {
    (void)u; (void)kind; inside(p, pn); inside(nm, nn);
    if (!pn || memchr(p, '\t', pn) || memchr(p, '\n', pn) || memchr(nm, '\n', nn)) abort();
}

typedef struct { int folders, places, files; char name[64]; char path[64]; char file[64]; uint64_t bytes; } back;
static void back_file(void *u, const char *p, size_t n, int64_t t, uint64_t bytes, bool h) { back *b = u; (void)t; (void)h; b->files++; b->bytes = bytes; if (n < sizeof b->file) { memcpy(b->file, p, n); b->file[n] = 0; } }
static void back_folder(void *u, const char *p, size_t n, int64_t t, bool h) { back *b = u; (void)t; (void)h; b->folders++; if (n < sizeof b->name) { memcpy(b->name, p, n); b->name[n] = 0; } }
static void back_place(void *u, int kind, const char *p, size_t pn, const char *nm, size_t nn) { back *b = u; (void)kind; (void)nm; (void)nn; b->places++; if (pn < sizeof b->path) { memcpy(b->path, p, pn); b->path[pn] = 0; } }

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    lo = (const char *)d; hi = lo + n;
    yc_browse_parse((const char *)d, n, &(yc_browse_sink){ on_dir, on_folder, on_file, on_more, on_place }, NULL);
    /* written and read back: a name from the input (up to a NUL, under 64 bytes) */
    char name[64];
    size_t m = n < sizeof name - 1 ? n : sizeof name - 1;
    memcpy(name, d, m);
    name[m] = 0;
    yb_buf b = { 0 };
    yb_buf_puts(&b, "/x\n");
    yc_browse_put_folder(&b, name, 7, true);
    yc_browse_put_place(&b, YC_PLACE_VOLUME, name, name);
    yc_browse_put_file(&b, name, 9, (uint64_t)n * 1000003u);
    back r = { 0 };
    yc_browse_parse(b.p, b.len, &(yc_browse_sink){ .folder = back_folder, .file = back_file, .place = back_place }, &r);
    bool writable = name[0] && !strchr(name, '\n');
    if (writable && (r.folders != 1 || strcmp(r.name, name))) abort();
    if (writable && (r.files != 1 || strcmp(r.file, name) || r.bytes != (uint64_t)n * 1000003u)) abort();
    if (writable && !strchr(name, '\t') && (r.places != 1 || strcmp(r.path, name))) abort();
    free(b.p);
    return 0;
}
