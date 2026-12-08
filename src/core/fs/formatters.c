/* The formatters ycode knows, by file extension (format.h); format.c runs them. */
#include "core/fs/format.h"
#include "base/util.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* a formatter: its command and how it is told the path (the arguments, %s the absolute path) */
typedef struct { const char *exts, *name, *args[6]; } formatter;

static const formatter formatters[] = {
    { " c h cc cpp cxx hpp hh hxx m mm java proto ", "clang-format", { "--assume-filename=%s" } },
    { " rs ", "rustfmt", { "--emit", "stdout", "--edition", "2021" } },
    { " go ", "gofmt", { 0 } },
    { " py pyi ", "ruff", { "format", "--stdin-filename", "%s", "-" } },
    { " py pyi ", "black", { "-q", "--stdin-filename", "%s", "-" } },
    { " js jsx mjs cjs ts tsx mts cts json jsonc css scss less html vue svelte md markdown yaml yml graphql ", "prettier", { "--stdin-filepath", "%s" } },
    { " sh bash ", "shfmt", { "--filename", "%s" } },
    { " zig ", "zig", { "fmt", "--stdin" } },
    { " lua ", "stylua", { "--stdin-filepath", "%s", "-" } },
    { " swift ", "swift-format", { 0 } },
    { " toml ", "taplo", { "fmt", "-" } },
};

static bool has_ext(const char *list, const char *path) {
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    if (!dot || (slash && dot < slash) || !dot[1]) return false;
    char want[24];
    int n = yc_snprintf(want, sizeof want, " %s ", dot + 1);
    if (n <= 0 || n >= (int)sizeof want) return false;
    for (char *c = want; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c - 'A' + 'a');
    return strstr(list, want) != NULL;
}

const char *yc_format_nth(const char *path, int n) {
    for (size_t i = 0; i < sizeof formatters / sizeof formatters[0]; i++)
        if (has_ext(formatters[i].exts, path) && n-- == 0) return formatters[i].name;
    return NULL;
}

int yc_format_argv(const char *path, const char *exe, char **argv, int cap) {
    int n = 0;
    argv[n++] = (char *)exe;
    for (size_t i = 0; i < sizeof formatters / sizeof formatters[0]; i++) {
        if (!has_ext(formatters[i].exts, path)) continue;
        const char *base = yc_basename(exe);   /* (either separator: Windows' PATH has "C:\\…\\prettier.cmd") */
        if (strncmp(base, formatters[i].name, strlen(formatters[i].name)) != 0) continue;
        for (int k = 0; k < 6 && formatters[i].args[k] && n < cap - 1; k++) {
            const char *a = formatters[i].args[k];
            argv[n++] = strstr(a, "%s") ? yc_printf(a, path) : yc_strdup(a);
        }
        break;
    }
    argv[n] = NULL;
    return n;
}

