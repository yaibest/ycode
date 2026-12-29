/* What the CLIs' login commands print (agent/login.c), read as text: agy's and Grok's have no JSON. And what a turn's error is about. Pure, over bytes with a
 * length; tests/unit/test_isolate.c, tests/fuzz/fuzz_logintext.c. */
#ifndef YC_LOGINTEXT_H
#define YC_LOGINTEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_LOGIN_URL_MAX 4096    /* a longer address is not taken */
#define YC_LOGIN_WHY_MAX 380
#define YC_LOGIN_LOST_MAX 4096   /* bytes of an error looked at */

/* a login under way: the page to open, a code to compare or enter there, whether the code the page gives is waited for on
 * stdin. Only what is there whole (its line's end seen): called again as more comes. Free the two */
typedef struct { char *url, *user_code; bool wants_code; } yc_login_said;
void yc_login_read(const char *text, size_t n, yc_login_said *out);

/* its status command's answer: 1 signed in, 0 not, -1 it does not say (another error). cli: isolate.h's name; *email
 * (malloc'd) when it names one, else NULL */
int yc_login_state(const char *cli, int64_t status, const char *text, size_t n, char **email);

char *yc_login_why(const char *text, size_t n);   /* why a command failed: its last line, without colours; NULL none */

/* a turn's error says its agent is not signed in (any more): the CLIs' own words, and a 401. Only for telling its owner: words of
 * another kind may be taken for it, a new wording not */
bool yc_login_lost(const char *text, size_t n);

/* ... says that the way to the model was cut, or its server had no room or broke down: nothing the agent did, and over by itself. In the CLIs' and
 * their HTTP libraries' own words; one that is not known is taken for the agent's */
bool yc_net_dropped(const char *text, size_t n);
int yc_net_wait(int tries);   /* seconds until it is tried once more, so many having failed one after another; 0: no more (some five hours of it) */

#endif
