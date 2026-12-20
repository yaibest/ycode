/* os/autostart.h for macOS (a LaunchAgent) and Linux (XDG autostart). The file under HOME, written whole (a temporary
 * file renamed over it); the program's path escaped for the file's syntax. */
#ifndef _WIN32
#include "os/autostart.h"
#include "base/app.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *file_path(void) {
    const char *home = yc_home_dir();
    if (!home) return NULL;
#ifdef __APPLE__
    return yc_printf("%s/Library/LaunchAgents/%s.tray.plist", home, YC_APP.bundle);
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    return xdg && *xdg ? yc_printf("%s/autostart/%s-tray.desktop", xdg, YC_APP.id) : yc_printf("%s/.config/autostart/%s-tray.desktop", home, YC_APP.id);
#endif
}

#ifdef __APPLE__
static void xml(yc_buf *b, const char *s) {
    for (; s && *s; s++) {
        if (*s == '&') yc_buf_puts(b, "&amp;");
        else if (*s == '<') yc_buf_puts(b, "&lt;");
        else if (*s == '>') yc_buf_puts(b, "&gt;");
        else yc_buf_append(b, s, 1);
    }
}
#else
static void desktop_quote(yc_buf *b, const char *s) {   /* Exec's quoting: in "", with \ before " ` $ \ */
    yc_buf_puts(b, "\"");
    for (; s && *s; s++) {
        if (*s == '"' || *s == '`' || *s == '$' || *s == '\\') yc_buf_puts(b, "\\\\");
        if (*s == '%') { yc_buf_puts(b, "%%"); continue; }
        if (*s == '\n') continue;
        yc_buf_append(b, s, 1);
    }
    yc_buf_puts(b, "\"");
}
#endif

static char *content(const char *exe) {
    yc_buf b = { 0 };
    const char *dd = yc_app_env("DATA_DIR");
#ifdef __APPLE__
    yc_buf_puts(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                    "<plist version=\"1.0\">\n<dict>\n\t<key>Label</key>\n\t<string>");
    yc_buf_puts(&b, YC_APP.bundle);
    yc_buf_puts(&b, ".tray</string>\n\t<key>ProgramArguments</key>\n\t<array>\n\t\t<string>");
    xml(&b, exe);
    yc_buf_puts(&b, "</string>\n\t\t<string>--core</string>\n\t</array>\n\t<key>RunAtLoad</key>\n\t<true/>\n\t<key>ProcessType</key>\n\t<string>Interactive</string>\n");
    if (dd && *dd) {
        yc_buf_puts(&b, "\t<key>EnvironmentVariables</key>\n\t<dict>\n\t\t<key>");
        yc_buf_puts(&b, YC_APP.env);
        yc_buf_puts(&b, "DATA_DIR</key>\n\t\t<string>");
        xml(&b, dd);
        yc_buf_puts(&b, "</string>\n\t</dict>\n");
    }
    yc_buf_puts(&b, "</dict>\n</plist>\n");
#else
    yc_buf_puts(&b, "[Desktop Entry]\nType=Application\nName=");
    yc_buf_puts(&b, YC_APP.id);
    yc_buf_puts(&b, "\nNoDisplay=true\nX-GNOME-Autostart-enabled=true\nExec=");
    if (dd && *dd) { yc_buf_puts(&b, "env "); yc_buf_puts(&b, YC_APP.env); yc_buf_puts(&b, "DATA_DIR="); desktop_quote(&b, dd); yc_buf_puts(&b, " "); }
    desktop_quote(&b, exe);
    yc_buf_puts(&b, " --core\n");
#endif
    return yc_buf_take(&b);
}

bool yc_autostart_get(char **exe) {
    if (exe) *exe = NULL;
    char *path = file_path();
    size_t n = 0;
    char *all = path ? yc_fs_read(path, 64 << 10, &n) : NULL;
    free(path);
    if (!all) return false;
    if (exe) {   /* the program: the first <string> in the array (macOS), Exec's last quoted word (Linux) */
#ifdef __APPLE__
        const char *a = strstr(all, "<array>"), *s = a ? strstr(a, "<string>") : NULL, *e = s ? strstr(s, "</string>") : NULL;
        if (s && e) {
            yc_buf b = { 0 };
            for (const char *p = s + 8; p < e; p++) {   /* the entities written back */
                if (!strncmp(p, "&amp;", 5)) { yc_buf_puts(&b, "&"); p += 4; }
                else if (!strncmp(p, "&lt;", 4)) { yc_buf_puts(&b, "<"); p += 3; }
                else if (!strncmp(p, "&gt;", 4)) { yc_buf_puts(&b, ">"); p += 3; }
                else yc_buf_append(&b, p, 1);
            }
            *exe = yc_buf_take(&b);
        }
#else
        const char *ex = strstr(all, "\nExec=");
        const char *end = ex ? strchr(ex + 1, '\n') : NULL;
        if (end && end - ex > 8 && !strncmp(end - 7, " --core", 7)) end -= 7;   /* (its argument) */
        const char *q = end ? end - 1 : NULL;
        if (q && *q == '"') {
            const char *open = q - 1;
            while (open > ex && !(*open == '"' && open[-1] != '\\')) open--;
            yc_buf b = { 0 };
            for (const char *p = open + 1; p < q; p++) {
                if (*p == '\\' && p + 1 < q && p[1] == '\\') { p++; if (p + 1 < q) { p++; } }
                if (*p == '%' && p + 1 < q && p[1] == '%') p++;
                yc_buf_append(&b, p, 1);
            }
            *exe = yc_buf_take(&b);
        }
#endif
    }
    free(all);
    return true;
}

bool yc_autostart_set(bool on, const char *exe) {
    char *path = file_path();
    if (!path) return false;
    bool ok;
    if (!on) ok = unlink(path) == 0 || !yc_fs_exists(path);
    else {
        char *dir = yc_strdup(path);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
        char *text = exe ? content(exe) : NULL;
        ok = text && yc_fs_mkdirs(dir, YC_FS_SHARED, NULL) && yc_fs_write_atomic(path, text, strlen(text), YC_FS_FILE_SHARED, NULL);
        free(text);
        free(dir);
    }
    free(path);
    return ok;
}

void yc_autostart_follow(const char *exe) {
    char *have = NULL;
    if (!exe || !yc_autostart_get(&have)) return;
    bool args = false;   /* an entry of before batch 11 (ycode-tray, no argument) is written again too */
    char *path = file_path();
    size_t n = 0;
    char *all = path ? yc_fs_read(path, 64 << 10, &n) : NULL;
    args = all && strstr(all, "--core");
    free(all);
    free(path);
    if (!have || strcmp(have, exe) || !args) yc_autostart_set(true, exe);
    free(have);
}
#endif
