/* npm's .cmd shims (base/cmdshim.c, L4): today's cmd-shim (%dp0%, node.exe beside it or the PATH's), the older one
 * (%~dp0\..), one that names a program, and the ones not run: an operator, another variable, nothing passed on. */
#include "unit.h"
#include "base/cmdshim.h"
#include <string.h>
#ifdef _WIN32
#include "os/env.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>

static void put(const char *path, const char *text) { FILE *f = fopen(path, "wb"); if (f) { fputs(text, f); fclose(f); } }
#endif

static int parse(const char *s, char *t, bool *own) { return yb_cmdshim_parse(s, strlen(s), t, 256, own); }

void test_cmdshim(void) {
    char t[256];
    bool own = false;
    const char *modern = "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\nCALL :find_dp0\r\n\r\n"
                         "IF EXIST \"%dp0%\\node.exe\" (\r\n  SET \"_prog=%dp0%\\node.exe\"\r\n) ELSE (\r\n  SET \"_prog=node\"\r\n)\r\n\r\n"
                         "endLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & \"%_prog%\"  \"%dp0%\\node_modules\\@openai\\codex\\bin\\codex.js\" %*\r\n";
    CHECK(parse(modern, t, &own) == YB_SHIM_NODE && !strcmp(t, "node_modules\\@openai\\codex\\bin\\codex.js") && own);
    const char *old = "@IF EXIST \"%~dp0\\node.exe\" (\r\n  \"%~dp0\\node.exe\"  \"%~dp0\\..\\lib\\cli.js\" %*\r\n) ELSE (\r\n  node  \"%~dp0\\..\\lib\\cli.js\" %*\r\n)\r\n";
    CHECK(parse(old, t, &own) == YB_SHIM_NODE && !strcmp(t, "..\\lib\\cli.js") && own);
    CHECK(parse("@echo off\r\n\"%dp0%\\bin\\claude.exe\" %*\r\n", t, &own) == YB_SHIM_EXE && !strcmp(t, "bin\\claude.exe") && !own);
    CHECK(parse("node \"%dp0%/x.mjs\" %*\n", t, &own) == YB_SHIM_NODE && !strcmp(t, "x.mjs"));
    CHECK(parse("\"%dp0%\\x.js & calc\" %*\r\n", t, &own) == YB_SHIM_NONE && !t[0]);      /* an operator */
    CHECK(parse("\"%dp0%\\%OTHER%\\x.js\" %*\r\n", t, &own) == YB_SHIM_NONE);              /* another variable */
    CHECK(parse("\"%dp0%\\x.bat\" %*\r\n", t, &own) == YB_SHIM_NONE);                       /* not node's, not a program */
    CHECK(parse("\"%dp0%\\x.js\"\r\n", t, &own) == YB_SHIM_NONE);                           /* its arguments not passed on */
    CHECK(parse("\"C:\\elsewhere\\x.js\" %*\r\n", t, &own) == YB_SHIM_NONE);                /* not under the shim's folder */
    CHECK(yb_cmdshim_parse(modern, strlen(modern), t, 8, &own) == YB_SHIM_NONE);            /* does not fit */
    CHECK(yb_cmdshim_parse("\"%dp0%\\x.js\" %", 14, t, sizeof t, &own) == YB_SHIM_NONE);   /* cut */
#ifdef _WIN32
    /* os/env.c: a shim found by its path, and on PATH even when npm's extensionless `#!/bin/sh` sibling sits beside it */
    char dir[512];
    if (unit_tmpdir(dir, sizeof dir, "ycode-shim")) {
        char *bin = yb_printf("%s/bin", dir), *shim = yb_printf("%s/tool.cmd", dir), *shim2 = yb_printf("%s/native.cmd", dir);
        char *posix_shim = yb_printf("%s/tool", dir);
        yb_fs_mkdirs(bin, YB_FS_SHARED, NULL);
        char *node = yb_printf("%s/node.exe", dir), *js = yb_printf("%s/bin/tool.js", dir), *exe = yb_printf("%s/bin/native.exe", dir);
        put(node, "MZ"); put(js, "console.log(1)\n"); put(exe, "MZ");
        put(posix_shim, "#!/bin/sh\nexec node \"$0\"\n");
        put(shim, "@IF EXIST \"%~dp0\\node.exe\" (\r\n  \"%~dp0\\node.exe\"  \"%~dp0\\bin\\tool.js\" %*\r\n)\r\n");
        put(shim2, "@\"%dp0%\\bin\\native.exe\" %*\r\n");
        char **a = yb_env_command(shim), **b = yb_env_command(shim2);
        CHECK(a && a[0] && a[1] && !a[2] && strstr(a[0], "node.exe") && strstr(a[1], "tool.js") && yb_fs_exists(a[1]));
        CHECK(b && b[0] && !b[1] && strstr(b[0], "native.exe"));
        yb_env_free_list(a);
        yb_env_free_list(b);
        /* PATH lookup: npm installs both `tool` (POSIX sh script) and `tool.cmd` into %APPDATA%\npm;
         * yb_env_which must skip the extensionless file so yb_env_command falls through to `tool.cmd`. */
        const char *old_path = getenv("PATH");
        char *saved = old_path ? yb_strdup(old_path) : NULL;
        char *new_path = yb_printf("%s;%s", dir, saved ? saved : "");
        _putenv_s("PATH", new_path);
        yb_env_init();
        char *w_bare = yb_env_which("tool");
        char *w_exe = yb_env_which("node.exe");
        char **c = yb_env_command("tool");
        CHECK(w_bare == NULL);
        CHECK(w_exe && strstr(w_exe, "node.exe"));
        CHECK(c && c[0] && c[1] && !c[2] && strstr(c[0], "node.exe") && strstr(c[1], "tool.js"));
        free(w_bare); free(w_exe);
        yb_env_free_list(c);
        _putenv_s("PATH", saved ? saved : "");
        yb_env_init();
        free(saved); free(new_path);
        free(bin); free(shim); free(shim2); free(posix_shim); free(node); free(js); free(exe);
        unit_rmtree(dir);
    }
#endif
}
