/* A project's run configurations (runconfig.h): .ycode/run.json, else commands recognized from the
 * project's own files. Only files at the folder's top are read and nothing is run here; every
 * configuration is still confirmed by the user before it first runs (the UI's job), since a
 * repository's files are not to be trusted.
 *
 * The file's shape, the detection and its limits follow Winc's (https://github.com/DEEIX-AI/Winc,
 * crates/winc-config/src/run.rs and run/detect.rs, Apache-2.0); ycode recognizes a subset of
 * Winc's project kinds: Node, Rust, Go, Python, Zig, CMake, make and just. */
#include "core/term/runconfig.h"
#include "base/util.h"
#include "proto/msg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <yyjson.h>

#define MAX_SCRIPTS 6     /* Winc's: a source lists at most this many */
#define MAX_COMMANDS 12   /* in all */

static const char *const common_scripts[] = { "dev", "start", "serve", "run", "build", "test", "lint" };

typedef struct { char name[64], command[256]; } found;
typedef struct { found items[MAX_COMMANDS * 2]; int n; } found_list;

static char *read_top(const char *root, const char *name) {
    char *p = yc_printf("%s/%s", root, name);
    FILE *f = fopen(p, "rb");
    free(p);
    if (!f) return NULL;
    yc_buf b = { 0 };
    char chunk[8192];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0 && b.len < (1u << 20)) yc_buf_append(&b, chunk, n);
    fclose(f);
    yc_buf_append(&b, "", 1);
    return yc_buf_take(&b);
}

static bool exists(const char *root, const char *name) {
    char *p = yc_printf("%s/%s", root, name);
    FILE *f = fopen(p, "rb");
    free(p);
    if (f) fclose(f);
    return f != NULL;
}

static bool is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR;
}

/* a name that can go into a command line unquoted (Winc's safe_name) */
static bool safe_name(const char *s, size_t n) {
    if (!n || s[0] == '-' || n >= 64) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("_-:.+/@", c))) return false;
    }
    return true;
}

static void add(found_list *l, const char *name, const char *command) {
    if (l->n == (int)(sizeof l->items / sizeof l->items[0])) return;
    for (int i = 0; i < l->n; i++) if (!strcmp(l->items[i].name, name) && !strcmp(l->items[i].command, command)) return;
    yc_snprintf(l->items[l->n].name, sizeof l->items[0].name, "%s", name);
    yc_snprintf(l->items[l->n].command, sizeof l->items[0].command, "%s", command);
    l->n++;
}

/* names (each n bytes) in Winc's order: the common ones first, then the rest, at most MAX_SCRIPTS */
static void pick(found_list *l, const char **names, const size_t *lens, int count, const char *fmt) {
    int taken = 0;
    char name[64], cmd[256];
    for (int c = 0; c < (int)(sizeof common_scripts / sizeof common_scripts[0]) && taken < MAX_SCRIPTS; c++)
        for (int i = 0; i < count; i++)
            if (lens[i] == strlen(common_scripts[c]) && !strncmp(names[i], common_scripts[c], lens[i])) {
                yc_snprintf(cmd, sizeof cmd, fmt, common_scripts[c]);
                add(l, common_scripts[c], cmd);
                taken++;
                break;
            }
    for (int i = 0; i < count && taken < MAX_SCRIPTS; i++) {
        if (!safe_name(names[i], lens[i])) continue;
        bool common = false;
        for (int c = 0; c < (int)(sizeof common_scripts / sizeof common_scripts[0]); c++)
            if (lens[i] == strlen(common_scripts[c]) && !strncmp(names[i], common_scripts[c], lens[i])) common = true;
        bool dup = false;
        for (int k = 0; k < i; k++) if (lens[k] == lens[i] && !strncmp(names[k], names[i], lens[i])) dup = true;
        if (common || dup) continue;
        yc_snprintf(name, sizeof name, "%.*s", (int)lens[i], names[i]);
        yc_snprintf(cmd, sizeof cmd, fmt, name);
        add(l, name, cmd);
        taken++;
    }
}

static void node(const char *root, found_list *l) {
    char *text = read_top(root, "package.json");
    if (!text) return;
    const char *runner = exists(root, "pnpm-lock.yaml") ? "pnpm" : exists(root, "yarn.lock") ? "yarn" : exists(root, "bun.lock") || exists(root, "bun.lockb") ? "bun" : "npm";
    yyjson_doc *d = yyjson_read(text, strlen(text), YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    yyjson_val *scripts = d ? yyjson_obj_get(yyjson_doc_get_root(d), "scripts") : NULL;
    if (yyjson_is_obj(scripts)) {
        const char *names[64];
        size_t lens[64];
        int n = 0;
        yyjson_val *k, *v;
        yyjson_obj_iter it = yyjson_obj_iter_with(scripts);
        while ((k = yyjson_obj_iter_next(&it)) && n < 64) {
            v = yyjson_obj_iter_get_val(k);
            (void)v;
            names[n] = yyjson_get_str(k);
            lens[n] = yyjson_get_len(k);
            if (safe_name(names[n], lens[n])) n++;
        }
        char fmt[32];
        yc_snprintf(fmt, sizeof fmt, "%s run %%s", runner);
        pick(l, names, lens, n, fmt);
    }
    yyjson_doc_free(d);
    free(text);
}

static bool line_is(const char *text, const char *want) {
    for (const char *p = text; p && *p;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        while (n && (p[0] == ' ' || p[0] == '\t')) { p++; n--; }
        while (n && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r')) n--;
        if (n == strlen(want) && !strncmp(p, want, n)) return true;
        p = e ? e + 1 : NULL;
    }
    return false;
}

static void rust(const char *root, found_list *l) {
    char *text = read_top(root, "Cargo.toml");
    if (!text) return;
    if (line_is(text, "[package]") && (exists(root, "src/main.rs") || strstr(text, "[[bin]]"))) add(l, "run", "cargo run");
    add(l, "check", "cargo check");
    add(l, "test", "cargo test");
    free(text);
}

static void go(const char *root, found_list *l) {
    if (!exists(root, "go.mod")) return;
    char *main = read_top(root, "main.go");
    if (main && line_is(main, "package main")) add(l, "run", "go run .");
    free(main);
    add(l, "build", "go build ./...");
    add(l, "test", "go test ./...");
}

static void python(const char *root, found_list *l) {
    static const char *const markers[] = { "pyproject.toml", "requirements.txt", "setup.py", "manage.py", "main.py", "app.py" };
    bool any = false;
    for (size_t i = 0; i < sizeof markers / sizeof markers[0]; i++) any = any || exists(root, markers[i]);
    if (!any) return;
#ifdef _WIN32
    const char *interp = "python";
#else
    const char *interp = "python3";
#endif
    const char *runner = exists(root, "uv.lock") ? "uv run python" : exists(root, "poetry.lock") ? "poetry run python" : interp;
    char cmd[256];
    if (exists(root, "manage.py")) { yc_snprintf(cmd, sizeof cmd, "%s manage.py runserver", runner); add(l, "runserver", cmd); }
    if (exists(root, "main.py")) { yc_snprintf(cmd, sizeof cmd, "%s main.py", runner); add(l, "run", cmd); }
    else if (exists(root, "app.py")) { yc_snprintf(cmd, sizeof cmd, "%s app.py", runner); add(l, "run", cmd); }
    bool pytest = exists(root, "pytest.ini") || exists(root, "conftest.py");
    for (int i = 0; i < 2 && !pytest; i++) {
        char *t = read_top(root, i ? "requirements.txt" : "pyproject.toml");
        pytest = t && strstr(t, "pytest");
        free(t);
    }
    char *tests = yc_printf("%s/tests", root);
    bool has_tests = is_dir(tests);
    free(tests);
    if (pytest) { yc_snprintf(cmd, sizeof cmd, "%s -m pytest", runner); add(l, "test", cmd); }
    else if (has_tests) { yc_snprintf(cmd, sizeof cmd, "%s -m unittest", runner); add(l, "test", cmd); }
}

static void zig(const char *root, found_list *l) {
    char *b = read_top(root, "build.zig");
    if (!b) return;
    if (strstr(b, "\"run\"")) add(l, "run", "zig build run");
    add(l, "build", "zig build");
    if (strstr(b, "\"test\"")) add(l, "test", "zig build test");
    free(b);
}

static void cmake(const char *root, found_list *l) {
    char *t = read_top(root, "CMakeLists.txt");
    if (!t) return;
    add(l, "configure", "cmake -S . -B build");
    add(l, "build", "cmake --build build");
    if (strstr(t, "enable_testing") || strstr(t, "add_test")) add(l, "test", "ctest --test-dir build");
    free(t);
}

/* make and just: the names before a ':' that is not ':=' (Winc's recipe_names) */
static void recipes(const char *root, found_list *l, const char *file, const char *file2, const char *tool) {
    char *t = read_top(root, file);
    if (!t && file2) t = read_top(root, file2);
    if (!t) return;
    const char *names[128];
    size_t lens[128];
    int n = 0;
    for (const char *p = t; *p && n < 128;) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        const char *colon = memchr(p, ':', len);
        if (colon && colon[1] != '=' && p[0] != '.' && safe_name(p, (size_t)(colon - p))) {
            bool dup = false;
            for (int k = 0; k < n; k++) if (lens[k] == (size_t)(colon - p) && !strncmp(names[k], p, lens[k])) dup = true;
            if (!dup) { names[n] = p; lens[n++] = (size_t)(colon - p); }
        }
        p = e ? e + 1 : p + len;
    }
    char fmt[32];
    yc_snprintf(fmt, sizeof fmt, "%s %%s", tool);
    pick(l, names, lens, n, fmt);
    free(t);
}

/* ---- the output: one configuration a line ---- */

static void clean_field(yc_buf *b, const char *s) {   /* no tabs or line breaks inside a field */
    for (; s && *s; s++) yc_buf_append(b, (*s == '\t' || *s == '\n' || *s == '\r' || *s == '\x1f') ? " " : s, 1);
}

/* an argument added to the command line, quoted for the shell that runs it */
static void quoted(yc_buf *b, const char *a) {
#ifdef _WIN32
    yc_buf_append(b, "\"", 1);
    for (; *a; a++) yc_buf_append(b, *a == '"' ? "\\\"" : a, *a == '"' ? 2 : 1);
    yc_buf_append(b, "\"", 1);
#else
    yc_buf_append(b, "'", 1);
    for (; *a; a++) yc_buf_append(b, *a == '\'' ? "'\\''" : a, *a == '\'' ? 4 : 1);
    yc_buf_append(b, "'", 1);
#endif
}

static void line(yc_buf *out, const char *name, const char *command, yyjson_val *args, const char *cwd, yyjson_val *env) {
    clean_field(out, name);
    yc_buf_append(out, "\t", 1);
    yc_buf cmd = { 0 };
    yc_buf_append(&cmd, command, strlen(command));
    yyjson_val *a;
    yyjson_arr_iter ai = yyjson_arr_iter_with(args);
    while (args && (a = yyjson_arr_iter_next(&ai))) {
        yc_buf_append(&cmd, " ", 1);
        quoted(&cmd, yyjson_get_str(a));
    }
    yc_buf_append(&cmd, "", 1);
    clean_field(out, cmd.p);
    yc_buf_free(&cmd);
    yc_buf_append(out, "\t", 1);
    clean_field(out, cwd && *cwd ? cwd : ".");
    yc_buf_append(out, "\t", 1);
    yyjson_val *k;
    yyjson_obj_iter ei = yyjson_obj_iter_with(env);
    bool first = true;
    while (env && (k = yyjson_obj_iter_next(&ei))) {
        if (!first) yc_buf_append(out, "\x1f", 1);
        first = false;
        clean_field(out, yyjson_get_str(k));
        yc_buf_append(out, "=", 1);
        clean_field(out, yyjson_get_str(yyjson_obj_iter_get_val(k)));
    }
    yc_buf_append(out, "\n", 1);
}

static void problem(yc_buf *p, const char *text) {
    if (p->len) yc_buf_append(p, "\n", 1);
    yc_buf_append(p, text, strlen(text));
}

/* the file's configurations; their problems (one a line) in *problems */
static void parse(const char *text, yc_buf *out, yc_buf *problems) {
    yyjson_doc *d = yyjson_read(text, strlen(text), YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS);
    yyjson_val *root = d ? yyjson_doc_get_root(d) : NULL;
    if (!yyjson_is_obj(root)) { problem(problems, YC_T("core-run-not-json")); yyjson_doc_free(d); return; }
    yyjson_val *k;
    yyjson_obj_iter it = yyjson_obj_iter_with(root);
    char msg[160];
    while ((k = yyjson_obj_iter_next(&it))) {
        yyjson_val *v = yyjson_obj_iter_get_val(k);
        if (!strcmp(yyjson_get_str(k), "worktree")) {   /* worktree step 6: {"setup": a command, "wait": true} for a new worktree */
            const char *setup = yyjson_get_str(yyjson_obj_get(v, "setup"));
            yyjson_val *wait = yyjson_obj_get(v, "wait");
            if (!yyjson_is_obj(v) || (yyjson_obj_get(v, "setup") && !setup) || (wait && !yyjson_is_bool(wait))) { problem(problems, YC_T("core-run-bad-worktree")); continue; }
            if (setup && *setup && strlen(setup) < 1000 && !strpbrk(setup, "\n\r\t")) {   /* a line of its own, its name \x01setup, cwd its wait */
                yc_buf_puts(out, "\x01setup\t");
                yc_buf_puts(out, setup);
                yc_buf_puts(out, wait && !yyjson_get_bool(wait) ? "\t0\t\n" : "\t1\t\n");
            }
            continue;
        }
        if (strcmp(yyjson_get_str(k), "configurations")) { yc_snprintf(msg, sizeof msg, YC_T("core-run-unknown-key") "\x1f%s", yyjson_get_str(k)); problem(problems, msg); continue; }
        if (!yyjson_is_arr(v)) { problem(problems, YC_T("core-run-not-list")); continue; }
        size_t i, max;
        yyjson_val *item;
        char names[64][64];
        int nnames = 0;
        yyjson_arr_foreach(v, i, max, item) {
            const char *name = yyjson_get_str(yyjson_obj_get(item, "name")), *command = yyjson_get_str(yyjson_obj_get(item, "command"));
            yyjson_val *args = yyjson_obj_get(item, "args"), *env = yyjson_obj_get(item, "env"), *cwd = yyjson_obj_get(item, "cwd");
            bool ok = yyjson_is_obj(item) && name && *name && command && *command && (!args || yyjson_is_arr(args)) && (!env || yyjson_is_obj(env)) &&
                      (!cwd || yyjson_is_str(cwd));
            size_t ai, amax;
            yyjson_val *a;
            if (ok && args) yyjson_arr_foreach(args, ai, amax, a) if (!yyjson_is_str(a)) ok = false;
            yyjson_val *ek;
            yyjson_obj_iter ei = yyjson_obj_iter_with(env);
            while (ok && env && (ek = yyjson_obj_iter_next(&ei))) {
                const char *en = yyjson_get_str(ek);
                if (!*en || strchr(en, '=') || !yyjson_is_str(yyjson_obj_iter_get_val(ek))) ok = false;
            }
            if (!ok) { yc_snprintf(msg, sizeof msg, YC_T("core-run-incomplete") "\x1f%zu", i + 1);
 problem(problems, msg); continue; }
            bool dup = false;
            for (int n = 0; n < nnames; n++) if (!strcmp(names[n], name)) dup = true;
            if (dup) { yc_snprintf(msg, sizeof msg, YC_T("core-run-duplicate") "\x1f%.60s", name);
 problem(problems, msg); continue; }
            if (nnames < 64) yc_snprintf(names[nnames++], sizeof names[0], "%s", name);
            line(out, name, command, args, yyjson_get_str(cwd), env);
        }
    }
    yyjson_doc_free(d);
}

char *yc_run_configs(const char *root, bool *detected, char **problems) {
    yc_buf out = { 0 }, probs = { 0 };
    *detected = false;
    char *text = read_top(root, ".ycode/run.json");
    if (text) parse(text, &out, &probs);
    else {
        *detected = true;
        found_list l = { .n = 0 };
        node(root, &l);
        rust(root, &l);
        go(root, &l);
        python(root, &l);
        zig(root, &l);
        cmake(root, &l);
        recipes(root, &l, "Makefile", "makefile", "make");
        recipes(root, &l, "justfile", NULL, "just");
        if (l.n > MAX_COMMANDS) l.n = MAX_COMMANDS;
        for (int i = 0; i < l.n; i++) {   /* a name two sources share gets its tool (Winc's labels) */
            int same = 0;
            for (int k = 0; k < l.n; k++) same += !strcmp(l.items[k].name, l.items[i].name);
            char name[96];
            if (same > 1) {
                char tool[32];
                yc_snprintf(tool, sizeof tool, "%s", l.items[i].command);
                char *sp = strchr(tool, ' ');
                if (sp) *sp = 0;
                yc_snprintf(name, sizeof name, "%s (%s)", l.items[i].name, tool);
            } else yc_snprintf(name, sizeof name, "%s", l.items[i].name);
            line(&out, name, l.items[i].command, NULL, NULL, NULL);
        }
    }
    free(text);
    yc_buf_append(&probs, "", 1);
    *problems = probs.len > 1 ? yc_buf_take(&probs) : (yc_buf_free(&probs), NULL);
    yc_buf_append(&out, "", 1);
    return yc_buf_take(&out);
}

/* the file a project gets when the user asks to edit its configurations: what was recognized, or
 * an example; every field written out (Winc's template) */
char *yc_run_template(const char *root) {
    bool detected;
    char *probs = NULL;
    char *lines = yc_run_configs(root, &detected, &probs);
    free(probs);
    yc_buf b = { 0 };
    const char *head = "{\n  // Commands for the terminal panel's Run button. Each runs in its own terminal tab, after you confirm it.\n  \"configurations\": [\n";
    yc_buf_append(&b, head, strlen(head));
    int n = 0;
    for (const char *p = detected ? lines : ""; *p;) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        const char *t1 = memchr(p, '\t', len), *t2 = t1 ? memchr(t1 + 1, '\t', len - (size_t)(t1 + 1 - p)) : NULL;
        if (t1 && t2) {
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *sn = yyjson_mut_strncpy(d, p, (size_t)(t1 - p)), *sc = yyjson_mut_strncpy(d, t1 + 1, (size_t)(t2 - t1 - 1));
            char *jn = yyjson_mut_val_write(sn, 0, NULL), *jc = yyjson_mut_val_write(sc, 0, NULL);
            char *item = yc_printf("%s    {\n      \"name\": %s,\n      \"command\": %s,\n      \"args\": [],\n      \"cwd\": \".\",\n      \"env\": {}\n    }",
                                   n++ ? ",\n" : "", jn ? jn : "\"\"", jc ? jc : "\"\"");
            yc_buf_append(&b, item, strlen(item));
            free(item);
            free(jn);
            free(jc);
            yyjson_mut_doc_free(d);
        }
        p = e ? e + 1 : p + len;
    }
    if (!n) {
        const char *ex = "    {\n      \"name\": \"example\",\n      \"command\": \"echo \\\"Hello from ycode\\\"\",\n      \"args\": [],\n      \"cwd\": \".\",\n      \"env\": {}\n    }";
        yc_buf_append(&b, ex, strlen(ex));
    }
    const char *tail = "\n  ]\n}\n";
    yc_buf_append(&b, tail, strlen(tail));
    yc_buf_append(&b, "", 1);
    free(lines);
    return yc_buf_take(&b);
}
