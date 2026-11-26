/* The user's language as the system has it, for the interface's text when the setting is the
 * system's (ui/lang/tr.c): macOS its first preferred language (CFLocale), Windows the user's
 * locale name, elsewhere LC_ALL, LC_MESSAGES, then LANG. A BCP 47 tag or a POSIX locale
 * ("zh-Hans-CN", "zh_CN.UTF-8"); "" when it says nothing. UI thread. */
#ifndef YC_OS_LOCALE_H
#define YC_OS_LOCALE_H
#include <stddef.h>

void yc_os_language(char *out, size_t cap);

#endif
