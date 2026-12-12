/* Small shared helpers: owned strings, a growable byte buffer, paths. */
#ifndef YC_UTIL_H
#define YC_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* an argument of a core message (yc_t) that is itself a message id: "\x0e" + the id, translated by the UI too
 * (yc_tr_core), as os/fs.h's reasons ("could not make the folder X: <no permission>") */
#define YC_T_REF "\x0e"

char *yc_strdup(const char *s);                 /* NULL stays NULL */
char *yc_strndup(const char *s, size_t n);
char *yc_printf(const char *fmt, ...);

/* UTF-8 safe cutting. Every cut of text by a byte count goes through these, so a character is never split (a split one
 * is drawn as U+FFFD; 2026-12-07 a thread title cut at 60 bytes). Bare snprintf is not used in src/ (check-deps.sh) */
#if defined(__GNUC__) || defined(__clang__)
#define YC_PRINTF_FMT(f, a) __attribute__((format(printf, f, a)))
#else
#define YC_PRINTF_FMT(f, a)
#endif
size_t yc_utf8_cut(const char *s, size_t len, size_t max);   /* at most max of s's len bytes, ending at a character */
size_t yc_utf8_ceil(const char *s, size_t len, size_t at);   /* at, or past it to where the next character starts */
/* a program's words (a terminal title, a notification) as one line in out (cap bytes, NUL ended): at most max of in's len
 * bytes, cut at a character; control characters (C0, DEL) as spaces. The length written. */
size_t yc_clean_line(char *out, size_t cap, const char *in, size_t len, size_t max);
size_t yc_utf8_trim(const char *s, size_t len);   /* len without an unfinished character at the end */
/* snprintf, and an unfinished character at the end of what was written (the buffer full, or a "%.*s" cut short) taken
 * off. Returns snprintf's count, or the shorter length when one was taken off and the output fitted (so `w += ` holds) */
int yc_snprintf(char *buf, size_t cap, const char *fmt, ...) YC_PRINTF_FMT(3, 4);
/* qsort that leaves fewer than two elements alone: qsort's array may not be NULL even for none (glibc declares it
 * nonnull; UBSan stops there on Linux, 2026-12-10), and an empty list is often a NULL one here */
void yc_qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
void yc_replace(char **dst, const char *src);   /* frees the old string */

typedef struct { char *p; size_t len, cap; } yc_buf;
void yc_buf_append(yc_buf *b, const char *s, size_t n);
void yc_buf_puts(yc_buf *b, const char *s);
void yc_buf_free(yc_buf *b);
char *yc_buf_take(yc_buf *b);                   /* NUL terminated, buffer emptied */

const char *yc_basename(const char *path);
/* A link's target in a file of `dir` (a folder's relative path, "" its top) as a path relative to the folder:
 * %xx decoded, ?query and #fragment dropped, "." and ".." resolved, a leading / from the folder's top.
 * false: a URL (a scheme, "//host"), empty, or out of the folder. src is n bytes, need not end in NUL */
bool yc_path_resolve(const char *dir, const char *src, size_t n, char *out, size_t cap);
bool yc_path_absolute(const char *p);   /* "/…", or Windows' "C:/…", "C:\…", "\\server\…" */
/* Paths inside ycode use "/" on every platform: Windows takes it as well as "\\", and the code that splits paths looks for
 * "/". A path from outside (the folder dialog, an environment variable, an agent's tool call) goes through yc_path_fwd
 * where it comes in. On other systems "\\" is a character of a name and nothing changes. */
void yc_path_fwd(char *p);
char *yc_path_fwd_dup(const char *p);   /* malloc'd; NULL stays NULL */
/* path inside root (either separator; letters' case not counted on Windows, as its file system): what follows root's
 * separator, in buf with "/" separators; NULL when it is not inside, is root itself, or longer than cap */
const char *yc_path_under(const char *root, const char *path, char *buf, size_t cap);
bool yc_path_same(const char *a, const char *b);   /* one folder or file: as yc_path_under counts them, trailing separators left out */
char *yc_file_url(const char *path);   /* "file:///a/b", Windows' "C:\\a" as "file:///C:/a" (malloc'd) */
/* raw with each ${NAME} as get(NAME) has it; NULL and *missing (the name, malloc'd) when one is not there (or empty) */
char *yc_expand_vars(const char *raw, const char *(*get)(const char *name, void *u), void *u, char **missing);   /* removed when it is an empty folder */
#define YC_WORKTREES_SUBDIR ".worktrees"   /* the default: <project>/.worktrees/t<thread> (2026-12-03) */
char *yc_worktrees_dir(void);            /* the one root set for all projects (setting, YCODE_WORKTREES_DIR; malloc'd), NULL: the default */
char *yc_worktree_parent(const char *repo);   /* the folder that holds repo's new worktrees (malloc'd) */
bool yc_worktree_ours(const char *path);      /* where ycode puts worktrees: under the set root, or <x>/.worktrees/<name> */
void yc_worktrees_dir_set(const char *dir);   /* the setting's (an absolute path, ~ allowed); NULL or "": the default. Any thread */
struct tm;
void yc_localtime(int64_t t, struct tm *out);   /* localtime_r (POSIX) or localtime_s (Windows) */
char *yc_data_dir(void);                        /* ~/.ycode on every platform (YCODE_DATA_DIR over it) */
/* the person's home folder, worked out once (any thread): HOME when set and not empty (the tests' fake home; Git for
 * Windows' too), else libuv's (the passwd entry; Windows: USERPROFILE, the profile folder). NULL when none. Not the
 * captured login shell's (yc_env_get): that one is written by its thread until it is ready */
const char *yc_home_dir(void);
/* "~", "~/x", "~\\x" from yc_home_dir; any other path as it is ("~name", another person's, too: not absolute after).
 * malloc'd; NULL stays NULL, and so does a "~" path when there is no home folder */
char *yc_path_expand(const char *p);
/* a path a person gave (a setting, a dialog's field, agents.json): spaces and surrounding quotes dropped, "~" expanded,
 * "/" for "\\" (yc_path_fwd), and absolute, else NULL and why (YC_PATH_*). malloc'd */
enum { YC_PATH_OK, YC_PATH_EMPTY, YC_PATH_RELATIVE, YC_PATH_NO_HOME };
char *yc_path_from_user(const char *raw, int *why);
/* a name ycode makes or lets a person type for a file or folder (one part, n bytes), good on every system: none of
 * < > : " / \ | ? * or control characters, not ending in a space or a dot, not Windows' CON PRN AUX NUL COM1-9 LPT1-9
 * (with any extension), not "." or "..", 1-255 bytes. Checked on every platform: a repository goes to Windows too */
bool yc_path_name_ok(const char *name, size_t n);
double yc_now(void);                            /* seconds, wall clock */
char *yc_base64(const unsigned char *data, size_t len);
const char *yc_image_mime(const char *path);    /* "image/png" ... or NULL when not an image */

#ifdef _MSC_VER   /* POSIX's names MSVC spells otherwise */
#define strncasecmp _strnicmp
#define strcasecmp _stricmp
#endif

#endif
