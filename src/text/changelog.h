/* The changelog the app carries (changelog/<version>.<lang>.md, compiled in by CMake: views/whatsnew_data.c.in): a file's
 * front matter (version, date, released), its first paragraph (the summary) and its body, and which versions a build
 * shows ("What's new", views/whatsnew.c). Pure: the files are the build's own, but the parse still keeps to their lengths
 * and takes a file without front matter as no entry (test_changelog). */
#ifndef YC_CHANGELOG_H
#define YC_CHANGELOG_H
#include <stdbool.h>
#include <stddef.h>

#define YC_CHANGELOG_SHOW 12   /* versions shown at most, newest first; older ones: the website's changelog */

/* one compiled-in file: its version and language from its name ("0.8.1", "zh"), its bytes (NUL after them) */
typedef struct {
    const char *version, *lang;
    const char *text;
    size_t len;
} yc_changelog_file;

/* a file read: slices into its text (not NUL-ended) */
typedef struct {
    const char *version, *date, *summary, *body;
    size_t nversion, ndate, nsummary, nbody;
    bool released;
} yc_changelog_entry;

/* false: no front matter ("---" lines around "key: value" lines) or no version in it. body: what follows it, blank
 * lines before skipped; summary: body's first paragraph (up to a blank line or a heading), its line ends kept */
bool yc_changelog_parse(const char *text, size_t len, yc_changelog_entry *out);

/* the files a build running `current` shows in `lang` ("zh", "en"): one per version, lang's (else "en"'s), the versions
 * not newer than current's (a preview X.Y.Z-pre shows X.Y.Z's: its release's, written before it), newest first, at
 * most max (<= YC_CHANGELOG_SHOW). Their indexes into files go into out; returns how many */
int yc_changelog_pick(const yc_changelog_file *files, int n, const char *current, const char *lang, int *out, int max);

/* whether to tell of an update at start: `seen` is the version run last ("" none yet). 1: current is newer (tell);
 * 0: the same, or older (a downgrade: only remember it), or seen is "" (a first run: only remember it) */
int yc_changelog_is_update(const char *seen, const char *current);

#endif
