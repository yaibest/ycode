/* In place of the self tests, the benches, the scenes and the recorder in a build people get (T5: cmake
 * -DYCODE_SELFTEST=OFF, what the package scripts ask for): nothing of them runs, whatever the environment says. The
 * views' own hooks (ui_*_test_*) are called by nothing then, and the linker leaves them out. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"

bool selftest_enabled(void) { return false; }
void selftest_frame(cui_ctx *ui, cui_app *app) { (void)ui; (void)app; }
void selftest_after(cui_ctx *ui, cui_app *app) { (void)ui; (void)app; }
void selftest_raised(const char *args) { (void)args; }
void selftest_kept_back(const char *what) { (void)what; }

void ui_bench_frame_done(double seconds) { (void)seconds; }
bool ui_bench_restore(cui_ctx *ui, double started) { (void)ui; (void)started; return true; }

float ui_record_dt(void) { return 0; }
void ui_record_frame_begin(cui_ctx *ui) { (void)ui; }
void ui_record_frame(cui_ctx *ui, cui_app *app) { (void)ui; (void)app; }
void ui_record_end(void) {}
