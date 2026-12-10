/* Version numbers (SemVer 2.0.0: MAJOR.MINOR.PATCH, an optional -prerelease, an optional +build that does not count):
 * ycode's own (YCODE_VERSION_TEXT) and an update manifest's (core/update). Pure; parses outside input, so
 * tests/fuzz/fuzz_update.c runs it. */
#ifndef YC_VERSION_H
#define YC_VERSION_H

#include <stdbool.h>
#include <stddef.h>

#define YC_VERSION_MAX 64   /* bytes: a longer text is not a version (refused) */

typedef struct {
    unsigned long major, minor, patch;   /* each at most 999999999 */
    const char *pre;                     /* the prerelease after "-", into the text parsed (not NUL-ended), NULL none */
    size_t npre;
} yc_version;

/* false: not a version (empty, too long, a part missing or not a number, a number with a leading 0 or too big, a
 * prerelease or build part empty or with a character other than [0-9A-Za-z-.]) */
bool yc_version_parse(const char *s, size_t n, yc_version *out);
/* <0, 0, >0 as a comes before, with, after b (SemVer 11: 1.0.0-beta.2 < 1.0.0-beta.11 < 1.0.0) */
int yc_version_cmp(const yc_version *a, const yc_version *b);
/* both parsed and compared; a text that is not a version comes before every one that is (two such: equal) */
int yc_version_cmp_text(const char *a, const char *b);

#endif
