/* The core on a machine nobody sits at (plan 29 BR6): `ycoded service`, which build runs there, starting one apart from
 * what starts it. service.c; tests/unit/test_service.c. */
#ifndef YC_SERVICE_H
#define YC_SERVICE_H
#include <stdbool.h>
#include <stddef.h>

/* servicetext.c: pure */
int yc_build_cmp(const char *a, const char *b);   /* two build numbers' versions ("0.10.0+9225e37"): <0, 0, >0; the commit has no order */
char *yc_service_unit(const char *exe, const char *data_dir);   /* systemd's user unit (malloc'd); NULL: a path it cannot name (a line's end in it) */
bool yc_service_unit_is(const char *unit, const char *data_dir);   /* it is for that data folder */
/* exe as a build an SSH window installed, <home>/.ycode/bin/<build>/ycoded: its build; false not one */
bool yc_bin_build_of(const char *exe, const char *home, char *build, size_t cap);

void yc_bin_self(char *build, size_t cap);   /* this program's, "" not one of them */

/* <home>/.ycode/current: the build of ~/.ycode/bin that is to run here. This program, when it is one of them and the later one,
 * becomes it. What it is then (malloc'd: the build's number), NULL when this program is not one of them */
char *yc_bin_adopt(void);
char *yc_core_exe(void);   /* the program a core started here runs: the current build's, else this one (malloc'd) */

/* a core started apart from this process and its session: the service when there is one for this data folder, a unit of the
 * user's manager (systemd-run), else a process of its own. after: it waits that many seconds for a core that is ending. Blocks
 * for some seconds at most: not on a running loop. False: not started (*err why, malloc'd) */
bool yc_core_launch(const char *data_dir, int after, char **err);

#define YC_BRIDGE_TAKE_OVER 1   /* CMD_BRIDGE's i3: a service waits for the core's data folder */
#endif
