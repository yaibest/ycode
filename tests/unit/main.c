/* Unit tests of the parts that need no window and no agent. tests/run.sh runs them. */
#include "unit.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

int unit_checks, unit_failures;

/* YCODE_UNIT_ONLY=net,proc: only those suites (their names without test_) */
static bool only(const char *name) {
    const char *w = getenv("YCODE_UNIT_ONLY");
    if (!w || !*w) return true;
    size_t n = strlen(name);
    for (const char *p = w; *p;) {
        const char *e = strchr(p, ',');
        size_t k = e ? (size_t)(e - p) : strlen(p);
        if (k == n && !strncmp(p, name, n)) return true;
        p += k + (e ? 1 : 0);
    }
    return false;
}
#define RUN(t) do { if (only(&#t[5])) t(); } while (0)

int main(void) {
    RUN(test_regex);
    RUN(test_fonts);
    RUN(test_theme);
    RUN(test_icons);
    RUN(test_syntax);
    RUN(test_synlang);
    RUN(test_text);
    RUN(test_docsync);
    RUN(test_fuzzy);
    RUN(test_media);
    RUN(test_mindmap);
    RUN(test_mermaid);
    RUN(test_i18n);
    RUN(test_search);
    RUN(test_indent);
    RUN(test_rx);
    RUN(test_symbols);
    RUN(test_definition);
    RUN(test_scopes);
    RUN(test_bookmarks);
    RUN(test_runconfig);
    RUN(test_search_replace);
    RUN(test_search_paths);
    RUN(test_search_spec);
    RUN(test_proc);
    RUN(test_pty);
    RUN(test_store);
    RUN(test_version);
    RUN(test_app);
    RUN(test_changelog);
    RUN(test_update);
    RUN(test_unxz);
    RUN(test_bridgeline);
    RUN(test_roles);
    RUN(test_skills);
    RUN(test_mcplib);
    RUN(test_bot);
    RUN(test_cron);
    RUN(test_memlines);
    RUN(test_telegram);
    RUN(test_autostart);
    RUN(test_conflict);
    RUN(test_gitpath);
    RUN(test_checkpoint);
    RUN(test_envfile);
    RUN(test_utf8cut);
    RUN(test_tilefx);
    RUN(test_csv);
    RUN(test_proc_speed);
    RUN(test_wire);
    RUN(test_wire_compact);
    RUN(test_wire_zstd);
    RUN(test_linediff);
    RUN(test_tooldetail);
    RUN(test_acp_meta);
    RUN(test_import);
    RUN(test_handoff);
    RUN(test_textjob);
    RUN(test_usage);
    RUN(test_quota);
    RUN(test_ignorepat);
    RUN(test_path_absolute);
    RUN(test_path_expand);
    RUN(test_fs);
    RUN(test_path_user);
    RUN(test_path_under);
    RUN(test_cmdshim);
    RUN(test_wtname);
    RUN(test_lint);
    RUN(test_suggest);
    RUN(test_editing);
    RUN(test_models);
    RUN(test_modelmeta);
    RUN(test_route);
    RUN(test_hold);
    RUN(test_chan);
    RUN(test_platform);
    RUN(test_platform_address);
    RUN(test_claim_code);
    RUN(test_link_web_base);
    RUN(test_brandfill);
    RUN(test_items);
    RUN(test_res);
    RUN(test_res_home);
    RUN(test_llm);
    RUN(test_net);
    RUN(test_sched);
    printf("unit: %d checks, %d failed\n", unit_checks, unit_failures);
    return unit_failures != 0;
}

char *unit_tmpdir(char *buf, size_t cap, const char *prefix) {
#ifdef _WIN32
    const char *t = getenv("TEMP");
    snprintf(buf, cap, "%s\\%s-XXXXXX", t ? t : ".", prefix);
    if (_mktemp_s(buf, strlen(buf) + 1) != 0 || _mkdir(buf) != 0) return NULL;
    for (char *q = buf; *q; q++) if (*q == '\\') *q = '/';
    return buf;
#else
    snprintf(buf, cap, "/tmp/%s-XXXXXX", prefix);
    return mkdtemp(buf);
#endif
}

void unit_rmtree(const char *dir) {
    char cmd[1200];
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "rmdir /s /q \"%s\"", dir);
    for (char *q = cmd; *q; q++) if (*q == '/') *q = '\\';
#else
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
#endif
    if (system(cmd) != 0) fprintf(stderr, "  (could not remove %s)\n", dir);
}

