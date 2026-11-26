/* Run configurations (core/term/runconfig.c) from any project file: byte 0 picks the file (.ycode/run.json,
 * package.json, Makefile, justfile, Cargo.toml, build.zig), the rest is its content. Every line out
 * has its four fields (three tabs, no line break inside), and the template for editing is JSON with a
 * list of configurations. */
#include "core/term/runconfig.h"
#include "base/util.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <yyjson.h>

static char dir[64];

static void lines_ok(const char *s) {
    for (const char *p = s; *p;) {
        const char *e = strchr(p, '\n');
        if (!e) abort();   /* every line ends */
        int tabs = 0;
        for (const char *c = p; c < e; c++) tabs += *c == '\t';
        if (tabs != 3) abort();
        p = e + 1;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static const char *const names[] = { ".ycode/run.json", "package.json", "Makefile", "justfile", "Cargo.toml", "build.zig" };
    if (!dir[0]) {
        snprintf(dir, sizeof dir, "/tmp/ycode-fuzz-run-%d", (int)getpid());
        mkdir(dir, 0700);
        char *y = yc_printf("%s/.ycode", dir);
        mkdir(y, 0700);
        free(y);
    }
    if (!size) return 0;
    const char *name = names[data[0] % 6];
    char *path = yc_printf("%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { free(path); return 0; }
    fwrite(data + 1, 1, size - 1, f);
    fclose(f);
    bool detected;
    char *problems = NULL;
    char *lines = yc_run_configs(dir, &detected, &problems);
    if (!lines) abort();
    lines_ok(lines);
    if (detected == (data[0] % 6 == 0)) abort();   /* the file, and only it, means not recognized */
    free(lines);
    free(problems);
    if (data[0] % 6) {   /* the template: what was recognized, as JSON (with its comment) */
        char *t = yc_run_template(dir);
        yyjson_doc *d = yyjson_read(t, strlen(t), YYJSON_READ_ALLOW_COMMENTS);
        if (!d || !yyjson_is_arr(yyjson_obj_get(yyjson_doc_get_root(d), "configurations"))) abort();
        yyjson_doc_free(d);
        free(t);
    }
    remove(path);
    free(path);
    return 0;
}
