/* Unit tests of the parts that need no window and no agent. tests/run.sh runs them. */
#include "unit.h"

int unit_checks, unit_failures;

int main(void) {
    test_regex();
    test_fonts();
    test_theme();
    test_icons();
    test_syntax();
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
    test_bot();
    test_cron();
    test_autostart();
    test_conflict();
    test_csv();
    test_proc_speed();
    test_wire();
    test_linediff();
    test_import();
    test_handoff();
    test_ignorepat();
    test_wtname();
    test_lint();
    test_models();
    test_route();
    test_brandfill();
    test_items();
    test_res();
    test_sched();
    printf("unit: %d checks, %d failed\n", unit_checks, unit_failures);
    return unit_failures != 0;
}
