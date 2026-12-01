/* npm's .cmd shims (base/cmdshim.c, L4): today's cmd-shim (%dp0%, node.exe beside it or the PATH's), the older one
 * (%~dp0\..), one that names a program, and the ones not run: an operator, another variable, nothing passed on. */
#include "unit.h"
#include "base/cmdshim.h"
#include <string.h>
#ifdef _WIN32
#include "os/env.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>

static void put(const char *path, const char *text) { FILE *f = fopen(path, "wb"); if (f) { fputs(text, f); fclose(f); } }
#endif

static int parse(const char *s, char *t, bool *own) { return yc_cmdshim_parse(s, strlen(s), t, 256, own); }

void test_cmdshim(void) {
    char t[256];
    bool own = false;
    const char *modern = "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\nCALL :find_dp0\r\n\r\n"
                         "IF EXIST \"%dp0%\\node.exe\" (\r\n  SET \"_prog=%dp0%\\node.exe\"\r\n) ELSE (\r\n  SET \"_prog=node\"\r\n)\r\n\r\n"
                         "endLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & \"%_prog%\"  \"%dp0%\\node_modules\\@openai\\codex\\bin\\codex.js\" %*\r\n";
    CHECK(parse(modern, t, &own) == YC_SHIM_NODE && !strcmp(t, "node_modules\\@openai\\codex\\bin\\codex.js") && own);
    const char *old = "@IF EXIST \"%~dp0\\node.exe\" (\r\n  \"%~dp0\\node.exe\"  \"%~dp0\\..\\lib\\cli.js\" %*\r\n) ELSE (\r\n  node  \"%~dp0\\..\\lib\\cli.js\" %*\r\n)\r\n";
    CHECK(parse(old, t, &own) == YC_SHIM_NODE && !strcmp(t, "..\\lib\\cli.js") && own);
    CHECK(parse("@echo off\r\n\"%dp0%\\bin\\claude.exe\" %*\r\n", t, &own) == YC_SHIM_EXE && !strcmp(t, "bin\\claude.exe") && !own);
    CHECK(parse("node \"%dp0%/x.mjs\" %*\n", t, &own) == YC_SHIM_NODE && !strcmp(t, "x.mjs"));
    CHECK(parse("\"%dp0%\\x.js & calc\" %*\r\n", t, &own) == YC_SHIM_NONE && !t[0]);      /* an operator */
    CHECK(parse("\"%dp0%\\%OTHER%\\x.js\" %*\r\n", t, &own) == YC_SHIM_NONE);              /* another variable */
    CHECK(parse("\"%dp0%\\x.bat\" %*\r\n", t, &own) == YC_SHIM_NONE);                       /* not node's, not a program */
    CHECK(parse("\"%dp0%\\x.js\"\r\n", t, &own) == YC_SHIM_NONE);                           /* its arguments not passed on */
    CHECK(parse("\"C:\\elsewhere\\x.js\" %*\r\n", t, &own) == YC_SHIM_NONE);                /* not under the shim's folder */
    CHECK(yc_cmdshim_parse(modern, strlen(modern), t, 8, &own) == YC_SHIM_NONE);            /* does not fit */
    CHECK(yc_cmdshim_parse("\"%dp0%\\x.js\" %", 14, t, sizeof t, &own) == YC_SHIM_NONE);   /* cut */
#ifdef _WIN32
    /* os/env.c: a shim found by its path, run without cmd.exe: its own node.exe and the script; a program as itself */
    char dir[512];
    if (unit_tmpdir(dir, sizeof dir, "ycode-shim")) {
        char *bin = yc_printf("%s/bin", dir), *shim = yc_printf("%s/tool.cmd", dir), *shim2 = yc_printf("%s/native.cmd", dir);
        yc_mkdirs(bin);
        char *node = yc_printf("%s/node.exe", dir), *js = yc_printf("%s/bin/tool.js", dir), *exe = yc_printf("%s/bin/native.exe", dir);
        put(node, "MZ"); put(js, "console.log(1)\n"); put(exe, "MZ");
        put(shim, "@IF EXIST \"%~dp0\\node.exe\" (\r\n  \"%~dp0\\node.exe\"  \"%~dp0\\bin\\tool.js\" %*\r\n)\r\n");
        put(shim2, "@\"%dp0%\\bin\\native.exe\" %*\r\n");
        char **a = yc_env_command(shim), **b = yc_env_command(shim2);
        CHECK(a && a[0] && a[1] && !a[2] && strstr(a[0], "node.exe") && strstr(a[1], "tool.js") && yc_file_exists(a[1]));
        CHECK(b && b[0] && !b[1] && strstr(b[0], "native.exe"));
        yc_env_free_list(a);
        yc_env_free_list(b);
        free(bin); free(shim); free(shim2); free(node); free(js); free(exe);
        unit_rmtree(dir);
    }
#endif
}
