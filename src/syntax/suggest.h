/* The editor's completion list, its pure part (suggest.c): what is being typed at the caret (a word, a path in an
 * import or a link, a Markdown anchor), a file's habits for paths (a TypeScript file's imports written with ".js", its
 * includes' root), and a heading's anchor. Any thread; no files read: the editor asks the core for folders. */
#ifndef YC_SUGGEST_H
#define YC_SUGGEST_H

#include "syntax/syntax.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { YC_SUG_NONE = 0, YC_SUG_WORD, YC_SUG_PATH, YC_SUG_ANCHOR };
/* a path's kind: what its insertion is like (the editor's suggest.c) */
enum {
    YC_PATH_PLAIN = 0,   /* a string starting ./ or ../ anywhere: the name as it is */
    YC_PATH_INCLUDE,     /* C's #include "...": ./ ../ from the file's folder, bare from the includes' root */
    YC_PATH_MODULE,      /* JavaScript, TypeScript import / require './x': a script's extension left out */
    YC_PATH_PYMOD,       /* Python from .pkg.mod: dots, no extension (dir is given as a path) */
    YC_PATH_LINK         /* Markdown (path), [id]: path: from the file's folder, or the root with a leading / */
};
#define YC_SUG_PATH_MAX 512
#define YC_SUG_PREFIX_MAX 128

typedef struct {
    int kind;                       /* YC_SUG_* */
    int style;                      /* PATH: YC_PATH_* */
    uint32_t start;                 /* the byte of the line the completion replaces from (to the caret): the word's,
                                     * the path's last part's, the anchor's (after #) */
    bool bare;                      /* PATH: not from ./ or ../ (an include found by -I, a link's plain path) */
    bool rooted;                    /* PATH: from the root (a link starting /) */
    bool in_string, in_comment;     /* WORD: in a string or a comment (only words are offered there, no keywords) */
    char dir[YC_SUG_PATH_MAX];      /* PATH: what is typed before the last /, with it ("../src/"; PYMOD's dots as a path:
                                     * "from ..pkg.m" gives "../pkg/"); ANCHOR: the file before #, "" this one */
    char prefix[YC_SUG_PREFIX_MAX]; /* what is typed of the word, the part, or the anchor */
} yc_suggest_ctx;

/* line: the caret's line (n bytes, without its newline), caret its byte in it. false (kind NONE): nothing to offer
 * there (a number, a package's import, an URL, past the limits) */
bool yc_suggest_context(const char *line, size_t n, size_t caret, const yc_language *lang, yc_suggest_ctx *out);

#define YC_SUG_HABIT_LINES 400      /* a file's first lines looked at for its habits */
#define YC_SUG_HABIT_INCLUDES 16
typedef struct {
    int js_ext, js_bare;            /* relative imports written with ".js", and without an extension */
    char includes[YC_SUG_HABIT_INCLUDES][128];   /* the bare quoted includes (no ./), to find the root they are from */
    int nincludes;
} yc_suggest_habits;
void yc_suggest_habits_of(const char *text, size_t n, const yc_language *lang, yc_suggest_habits *h);

/* a Markdown heading's anchor as GitHub makes it: lower case, spaces to -, punctuation dropped (letters past ASCII
 * kept); its length (cut at cap - 1) */
size_t yc_md_slug(const char *heading, char *out, size_t cap);

/* ---- following a link (the editor's Cmd+click and F12, the Markdown preview's links; ui/editor/links.c) ---- */
enum { YC_LINK_NONE = 0, YC_LINK_URL, YC_LINK_PATH };
typedef struct {
    int kind;                       /* YC_LINK_* */
    int style;                      /* PATH: YC_PATH_* (how it is looked for: yc_ref_candidates) */
    bool bare;                      /* PATH: not from ./ or ../ (an include found by -I) */
    uint32_t start, len;            /* its span in the line (a Markdown link: the whole [text](target)) */
    char target[YC_SUG_PATH_MAX];   /* as written: an URL, a path (a link's with its #anchor), Python's ".pkg.mod" */
} yc_link;
/* the link or path at byte col of line: an URL anywhere (http, https); a Markdown link, image or [id]: line; C's
 * #include "x"; a script's import './x'; Python's from .pkg; a string starting ./ or ../. false: none there */
bool yc_link_at(const char *line, size_t n, size_t col, const yc_language *lang, yc_link *out);
/* a link's target split: its path (the query cut, %xx decoded) and its anchor (after #, "" none) */
void yc_link_split(const char *target, char *path, size_t pcap, char *anchor, size_t acap);
/* dir + rel with . and .. taken out (a leading / kept); false past dir's top or the room. "" + "a" is "a" */
bool yc_path_join(char *out, size_t cap, const char *dir, const char *rel);
/* where a reference written in a file of folder dir may be, most likely first, the way the core's check looks for it
 * (core/fs/refs.c uses these): a script's extensions and index files and TypeScript's x.js for x.ts, Python's dots
 * and packages; anything else just the path. How many (cap at most) */
#define YC_REF_CANDIDATES 32
int yc_ref_candidates(int style, const char *dir, const char *target, char (*out)[YC_SUG_PATH_MAX], int cap);

#endif
