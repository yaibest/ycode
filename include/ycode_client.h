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
/* Where the secrets go instead of the catalog file (a computer's direct key): the app's Keychain or Keystore, by name
 * ("ycode.env.<id>"). put: value NULL removes it; false when it could not. get: into out (cap bytes, NUL ended), false
 * when there is none. Called on the library's own thread (and from ycc_open). Both NULL: kept in the file as before. */
typedef bool (*ycc_secret_put_fn)(void *user, const char *name, const char *value);
typedef bool (*ycc_secret_get_fn)(void *user, const char *name, char *out, size_t cap);

typedef struct {
    const char *data_dir;     /* the app's own folder for the catalog and the identities (made when missing) */
    const char *name;         /* how the host lists this device ("iPhone", "Pixel 8"); NULL: "phone" */
    const char *build;        /* the app's version, for the host's device table; NULL none */
    ycc_wake_fn wake;
    void *user;
    ycc_secret_put_fn secret_put;   /* NULL with secret_get: secrets in the file */
    ycc_secret_get_fn secret_get;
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
#define YCC_KEY_MAX 600   /* a key's most bytes (a file's path is in some), its NUL in them */
int ycc_changes(ycc *c, char (*out)[YCC_KEY_MAX], int cap);
/* the same one key at a time (for languages that do not take an array of arrays well): false when none is left */
bool ycc_next_change(ycc *c, char *out, size_t cap);

/* a used key's document: malloc'd, *len bytes, *ver its version (each change a larger one, also of a key let go
 * of and used again: a document held past its page is current while the version is the same); NULL when it is not written
 * yet (show a placeholder) or the key is not used. Free it with ycc_free */
char *ycc_view(ycc *c, const char *key, size_t *len, uint64_t *ver);
void ycc_free(void *p);
/* a view's bytes beside its document, copied (ycc_free them): image:<root>:<side>:<path>'s pixels, RGBA8, the document's
 * w * h * 4; NULL none (not there yet, not a picture) */
void *ycc_bytes(ycc *c, const char *key, size_t *len);

/* the library's counters as JSON (tests, the app's diagnostics); ycc_free it */
char *ycc_stats(ycc *c);

/* A picture or a file for a message (CMD_ATTACH_IMAGE): kind 0 a PNG, 1 text too long to paste (kept as a .txt), 2 any
 * file (name its name). thread the composer's, or 0 for a draft and project its project; seq the app's own count, given
 * back in the "app" view's "attached" with the path to put in the message's files. At most 20 MB; false: too large, or
 * too many waiting */
bool ycc_attach(ycc *c, int64_t thread, int64_t project, int seq, int kind, const char *name, const void *data, size_t len);

/* Terminals: a folder's shells on the host (root: a thread's "root" or a project's), idx 0..7, shared with every window
 * on that folder. The bytes are a stream for the app's terminal view to parse; the "term:<root>:<idx>" view says whether
 * it is open, has ended ("closed": a window closed it, so its tab goes; else it ended by itself), and how much is waiting
 * -- use it to be woken, then take the bytes. "terms:<root>" lists the shells running there, the windows' too
 * ({"terms": [{"idx", "num" (the number after the shell's name, 1 the first: none shown), "run" (a run configuration's
 * name, "" a shell), "at" (the root it started in when not this one: a project group's member, 0 this one)}]}): open one of
 * those to see it, a free idx for a new one. Opening one that runs already attaches to it (from what this library holds). false: no room (16 at once) or too many waiting */
bool ycc_term_open(ycc *c, int64_t root, int idx, int cols, int rows);
/* for a terminal view that starts empty (made anew, or turned to another shell): what this library holds of it is let go
 * and the host sends the last of the shell's output again. at: a new shell starts in that root instead: a member of the
 * project group whose folder root is ("projects": "group", "members"), 0 root's own; one that runs already is attached
 * to wherever it started */
bool ycc_term_open_at(ycc *c, int64_t root, int idx, int64_t at, int cols, int rows);
bool ycc_term_input(ycc *c, int64_t root, int idx, const char *bytes, size_t len);   /* keys; replies told by their shape */
/* the terminal view's replies to its program (cursor position, device attributes, colors), for a view that tells them
 * from keys: they do not take the shell's size from the window the person uses (ycc_term_input guesses for one that
 * does not) */
bool ycc_term_reply(ycc *c, int64_t root, int idx, const char *bytes, size_t len);
bool ycc_term_resize(ycc *c, int64_t root, int idx, int cols, int rows);
bool ycc_term_close(ycc *c, int64_t root, int idx);   /* the shell ends */
/* the bytes not taken yet, at most cap; *exited the shell has ended (*status its exit status). Returns how many */
size_t ycc_term_read(ycc *c, int64_t root, int idx, char *out, size_t cap, bool *exited, int *status);

/* The computer's remote desktop and files: {"op":"desk_open","seq":n,"want":"screen"|"files"} asks its core for a one-time
 * grant; the "desk" view says how that went, and when its "ask" is "ready" this gives it, once: {"give": the message as it
 * came, "platform": the platform's config or null, "host": the computer's address or null}, for yremote-kit's
 * RemoteGrant. A secret, good for a minute: not logged, not kept. NULL: not seq's, taken already. ycc_free it */
char *ycc_desk_take(ycc *c, int seq, size_t *len);

/* A piece of code colored by YCode's own lexers (the same colors as the window's and as the "file:" view), for a
 * message's code block: {"language", "kinds": [names], "lines": [{"t": text, "k": [start, end, kind, ...]}], "truncated"}
 * with UTF-16 offsets. lang is the fence's word; NULL or unknown: plain text. Needs no ycc (any thread); ycc_free it */
char *ycc_highlight(const char *lang, const char *code, size_t len, size_t *out_len);

#ifdef __cplusplus
}
#endif
#endif
