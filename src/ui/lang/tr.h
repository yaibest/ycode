/* The interface's text in the language chosen (General > Language in the settings, or the
 * system's). Messages are written in Fluent, one folder per language under src/ui/lang/locales,
 * and tools/gen-i18n.py (YKit's generator, with ycode's arguments) turns them into tr_table.c and
 * the ids of tr_ids.h (do not edit those; run it after changing a .ftl file; tests/run.sh checks
 * they match). The runtime is YKit's (third_party/ykit: ykit/i18n.h, the catalog kit_tr_yc): en-US
 * is the source, a message missing from another language shows its English text, and the id itself
 * shows when even English has none.
 *
 *   TR(settings_title)                         a message with no variables: static text
 *   TRF(buf, sizeof buf, files_count, TN("n", 3))   one with variables, into buf (also returned)
 *   TRS(files_count, TN("n", 3))               the same in one of a few rotating buffers, for a
 *                                              label passed straight on to a widget this frame
 *
 * Variables are strings (TS) or numbers (TN); a number picks a plural variant ([one], [other]).
 * $platform is always there: macos, windows or linux. A message from the core comes by its name
 * (yc_tr_find): the core sends ids, never English (R5: the language is the client's).
 *
 * The languages are ycode's: YC_TR_* below, the folders of src/ui/lang/locales. YKit's own words
 * (its parts', CUI's) follow the language set here, in the languages YKit has.
 *
 * Looking up is an array index; a message with only $platform in it is formatted once per
 * language and kept. Nothing allocates per frame. UI thread only. */
#ifndef YC_TR_H
#define YC_TR_H

#include "ui/lang/tr_ids.h"   /* (and ykit/i18n.h) */
#include <stddef.h>

enum { YC_TR_EN_US = 0, YC_TR_ZH_CN, YC_TR_LOCALES };   /* ycode's languages (tr.c's table of tags) */

typedef kit_targ yc_targ;
#define TS(name, v) KIT_TS(name, v)
#define TN(name, v) KIT_TN(name, v)

const char *yc_tr(int id);                                   /* the text of a message with no variables */
const char *yc_tr_fmt(char *out, size_t cap, int id, int nargs, const yc_targ *args);
const char *yc_tr_rot(int id, int nargs, const yc_targ *args);   /* into one of KIT_TR_ROT_BUFS rotating buffers */
int yc_tr_find(const char *name);                            /* "settings-title" -> its id, -1 when none */
/* Text from the core (proto/msg.h YC_T, yc_t): a marked message in the current language, its variables
 * ($a, $b) filled in, into out; any other text as it is. Returns out, or s itself when it has no mark. */
const char *yc_tr_core(const char *s, char *out, size_t cap);
const char *yc_tr_core_rot(const char *s);                    /* the same in a rotating buffer */

#define TR(id) yc_tr(TR_##id)
#define TR__N(...) ((int)(sizeof((yc_targ[]){ __VA_ARGS__ }) / sizeof(yc_targ)))
#define TRF(out, cap, id, ...) yc_tr_fmt((out), (cap), TR_##id, TR__N(__VA_ARGS__), (const yc_targ[]){ __VA_ARGS__ })
#define TRS(id, ...) yc_tr_rot(TR_##id, TR__N(__VA_ARGS__), (const yc_targ[]){ __VA_ARGS__ })

/* the language in use; set it from the setting (ui/settings.c). It is YKit's too (kit_tr_set_locale) */
void yc_tr_set_locale(int locale);
int yc_tr_locale(void);
int yc_tr_match(const char *tag);                            /* "zh-Hans-CN", "en_GB.UTF-8" -> a locale; -1 none */
const char *yc_tr_tag(int locale);                           /* "en-US" */
const char *yc_tr_native_name(int locale);                   /* "English", "简体中文": shown in that language */

#endif
