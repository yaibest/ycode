/* Run configurations (core/term/runconfig.c): recognized from a project's files, and read from
 * .ycode/run.json; Winc's rules (https://github.com/DEEIX-AI/Winc, crates/winc-config/src/run). */
#include "unit.h"
#include "core/term/runconfig.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/msg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define rmdir _rmdir
#else
#include <unistd.h>
#endif
#include <sys/stat.h>

static void put(const char *dir, const char *name, const char *text) {
    char *p = yb_printf("%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (f) { fputs(text, f); fclose(f); }
    free(p);
}

static void gone(const char *dir, const char *name) {
    char *p = yb_printf("%s/%s", dir, name);
    remove(p);
    free(p);
}

/* this repository's own file: nothing in it is refused, and the setup of a new worktree is a script that is there */
static void own_file(void) {
    bool detected = true;
    char *problems = NULL, *lines = yc_run_configs(YCODE_SOURCE_DIR, &detected, &problems), *setup = yc_run_setup(YCODE_SOURCE_DIR);
    CHECK(!detected && !problems && strstr(lines, "check\tmake check\t"));
    char *script = yb_printf("%s/%s", YCODE_SOURCE_DIR, setup ? setup : "");
    struct stat st;
    CHECK(setup && stat(script, &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG);
    free(script);
    free(setup);
    free(lines);
    free(problems);
}

void test_runconfig(void) {
    own_file();
    char dir[1024];
    if (!unit_tmpdir(dir, sizeof dir, "ycode-run")) { CHECK(false); return; }
    put(dir, "package.json", "{ \"scripts\": { \"lint\": \"x\", \"weird name\": \"x\", \"dev\": \"x\", \"build\": \"x\", \"-bad\": \"x\" } }");
    put(dir, "pnpm-lock.yaml", "");
    put(dir, "Makefile", "VAR := 1\n.PHONY: all\nall: build\nbuild:\n\tcc x.c\ntest: build\n");
    put(dir, "CMakeLists.txt", "project(x)\nenable_testing()\n");
    bool detected = false;
    char *problems = NULL;
    char *lines = yc_run_configs(dir, &detected, &problems);
    CHECK(detected && !problems);
    /* common scripts first, unsafe names left out; a name two sources share gets its tool */
    CHECK(strstr(lines, "dev\tpnpm run dev\t.\t\n") == lines);
    CHECK(strstr(lines, "build (pnpm)\tpnpm run build\t") && strstr(lines, "build (make)\tmake build\t") && strstr(lines, "build (cmake)\tcmake --build build\t"));
    CHECK(strstr(lines, "lint\tpnpm run lint\t") && !strstr(lines, "weird") && !strstr(lines, "-bad") && !strstr(lines, "VAR"));
    CHECK(strstr(lines, "test (ctest)\tctest --test-dir build\t") && strstr(lines, "all\tmake all\t"));
    free(lines);
    free(problems);

    /* the file wins: args quoted for the shell, cwd and env kept; bad entries reported */
    char *ydir = yb_printf("%s/.ycode", dir);
    yb_fs_mkdirs(ydir, YB_FS_SHARED, NULL);
    put(dir, ".ycode/run.json",
        "{\n  // comments allowed\n  \"configurations\": [\n"
        "    { \"name\": \"serve\", \"command\": \"python3 -m http.server\", \"args\": [\"8000\", \"it's\"], \"cwd\": \"web\", \"env\": { \"A\": \"1\", \"B\": \"two\" } },\n"
        "    { \"name\": \"serve\", \"command\": \"again\" },\n"
        "    { \"command\": \"no name\" },\n  ],\n  \"other\": 1\n}\n");
    lines = yc_run_configs(dir, &detected, &problems);
    CHECK(!detected);
#ifdef _WIN32   /* (cmd's quoting there) */
    CHECK(!strcmp(lines, "serve\tpython3 -m http.server \"8000\" \"it's\"\tweb\tA=1\x1f" "B=two\n"));
#else
    CHECK(!strcmp(lines, "serve\tpython3 -m http.server '8000' 'it'\\''s'\tweb\tA=1\x1f" "B=two\n"));
#endif
    CHECK(problems && strstr(problems, YC_T("core-run-duplicate") "\x1f" "serve") && strstr(problems, YC_T("core-run-incomplete") "\x1f" "3") &&
          strstr(problems, YC_T("core-run-unknown-key") "\x1f" "other"));

    free(lines);
    free(problems);
    put(dir, ".ycode/run.json", "not json");
    lines = yc_run_configs(dir, &detected, &problems);
    CHECK(!lines[0] && problems && strstr(problems, YC_T("core-run-not-json")));
    free(lines);
    free(problems);
    gone(dir, ".ycode/run.json");

    char *t = yc_run_template(dir);   /* what was recognized, every field written out */
    CHECK(strstr(t, "\"name\": \"dev\",\n      \"command\": \"pnpm run dev\",\n      \"args\": [],\n      \"cwd\": \".\",\n      \"env\": {}") != NULL);
    free(t);
    rmdir(ydir);
    free(ydir);
    const char *files[] = { "package.json", "pnpm-lock.yaml", "Makefile", "CMakeLists.txt" };
    for (int i = 0; i < 4; i++) gone(dir, files[i]);
    rmdir(dir);
}
