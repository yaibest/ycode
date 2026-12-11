/* Unit tests of the parts that need no window and no agent. tests/run.sh runs them. */
#include "unit.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

int unit_checks, unit_failures;

int main(void) {
    test_regex();
    test_fonts();
    test_theme();
    test_icons();
    test_syntax();
    test_synlang();
    test_text();
    test_docsync();
    test_fuzzy();
    test_media();
    test_mindmap();
    test_mermaid();
    test_i18n();
    test_search();
    test_indent();
    test_rx();
    test_symbols();
    test_definition();
    test_scopes();
    test_bookmarks();
    test_runconfig();
    test_search_replace();
    test_search_paths();
    test_search_spec();
    test_proc();
    test_pty();
    test_store();
    test_version();
    test_update();
    test_roles();
    test_skills();
    test_mcplib();
    test_bot();
    test_cron();
    test_memlines();
    test_autostart();
    test_conflict();
    test_gitpath();
    test_checkpoint();
    test_envfile();
    test_utf8cut();
    test_tilefx();
    test_csv();
    test_proc_speed();
    test_wire();
    test_linediff();
    test_tooldetail();
    test_acp_meta();
    test_import();
    test_handoff();
    test_textjob();
    test_usage();
    test_quota();
    test_ignorepat();
    test_path_absolute();
    test_path_under();
    test_cmdshim();
    test_wtname();
    test_lint();
    test_suggest();
    test_editing();
    test_models();
    test_modelmeta();
    test_route();
    test_brandfill();
    test_items();
    test_res();
    test_sched();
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

