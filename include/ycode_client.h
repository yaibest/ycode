/* YCode's client library for the phone apps (plan 17; docs/design/mobile/mobile.md, docs/mobile.md). Swift imports it
 * as it is; Kotlin through a thin JNI file. Everything about reaching a host, the protocol and what the host's core
 * says is in here; an app only draws the views and sends commands.
 *
 * Threads: the library runs a thread of its own (a libuv loop) and the libnpf link runs another. An app calls these
 * from any thread it likes (its main one); none of them blocks on the network. When views change, wake(user) is called
 * from the library's thread, once per batch of changes (when the list of changes goes from empty to not): the app goes
 * to its main thread and calls ycc_changes, then ycc_view for each key it shows.
 *
 * Views: a key per screen (client/views.h has the list and the documents' shape), each a JSON object with "v": the
 * format. An app says which keys it shows (ycc_use, ycc_drop; counted, so two screens may use one key); the library
 * keeps those current and lets the others go, so memory and work follow what is on the screen.
 *
 * Commands: JSON objects {"op": ...} (client/cmds.h has the list). What goes wrong comes back as a toast in the "app"
 * view; texts are message ids ("ycc-...", "core-...") for the app to translate, or a program's own words.
 *
 * One library per process: ycc_open a second time without ycc_close gives NULL. */
#ifndef YCODE_CLIENT_H
#define YCODE_CLIENT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define YCC_API_VERSION 1

typedef struct ycc ycc;
typedef void (*ycc_wake_fn)(void *user);

typedef struct {
    const char *data_dir;     /* the app's own folder for the catalog and the identities (made when missing) */
    const char *name;         /* how the host lists this device ("iPhone", "Pixel 8"); NULL: "phone" */
    const char *build;        /* the app's version, for the host's device table; NULL none */
    ycc_wake_fn wake;
    void *user;
} ycc_options;

ycc *ycc_open(const ycc_options *o);
void ycc_close(ycc *c);       /* the link stopped and the thread ended, within 2 s */

/* a command; false: too long, or too many waiting (YCC_INBOX_MAX) -- the app tries later */
bool ycc_cmd(ycc *c, const char *json, size_t len);

/* views shown; false: too many at once (YCC_USED_MAX) */
bool ycc_use(ycc *c, const char *key);
void ycc_drop(ycc *c, const char *key);

/* the keys whose documents changed since the last call, at most cap (the rest stay for the next call): each written
 * into out[i] (YCC_KEY_MAX bytes). Returns how many */
#define YCC_KEY_MAX 96
int ycc_changes(ycc *c, char (*out)[YCC_KEY_MAX], int cap);

/* a used key's document: malloc'd, *len bytes, *ver its version (each change one more); NULL when it is not written yet
 * (show a placeholder) or the key is not used. Free it with ycc_free */
char *ycc_view(ycc *c, const char *key, size_t *len, uint64_t *ver);
void ycc_free(void *p);

/* the library's counters as JSON (tests, the app's diagnostics); ycc_free it */
char *ycc_stats(ycc *c);

#ifdef __cplusplus
}
#endif
#endif
