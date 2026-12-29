/* The service's copy of the platform's "yremote" config, <service folder>/platform.json (the folder: only the system and
 * administrators write it). What arrives comes from a person's process (the core, over YC_DESK_PLATFORM_PIPE; the
 * installer, from the person's folder): outside input, parsed and bounded here before it is written (proto/platform.h,
 * fuzz_platform). base, proto and os only: tests/unit/test_platform.c runs it anywhere.
 *
 * A new config is on trial until the service came up with it: the one before is kept as platform.prev (empty: there was
 * none). The service that cannot start with the new one puts that back and keeps the new one as platform.refused, which
 * is not taken a second time: a bad config never leaves the computer without its remote desktop. */
#ifndef YC_DESK_PLATCFG_H
#define YC_DESK_PLATCFG_H
#include <stdbool.h>
#include <stddef.h>

/* the answer to an offer (YC_DESK_PF_*). used: the config the running service has (NULL none). TAKEN: written, the
 * service has to start again */
int yc_desk_platform_take(const char *dir, const char *used, size_t nused, const char *text, size_t n);
/* the installer's: written when it is one (else what is there stays); no trial going on, nothing refused any more */
bool yc_desk_platform_install(const char *dir, const char *text, size_t n);
void yc_desk_platform_kept(const char *dir);   /* the service is up with what is there: the trial over */
bool yc_desk_platform_back(const char *dir);   /* it did not start: true when there was a trial, the one before put back */

#endif
