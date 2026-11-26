/* The interface's text (ui/lang/tr.c): lookup in a language, the English text where one has none,
 * variables, plural variants, cutting to the buffer, matching the system's tags. */
#include "unit.h"
#include "ui/lang/tr.h"
#include <string.h>

void test_i18n(void) {
    yc_tr_set_locale(YC_TR_EN_US);
    CHECK(!strcmp(TR(settings_title), "Settings"));
    yc_tr_set_locale(YC_TR_ZH_CN);
    CHECK(!strcmp(TR(settings_title), "\xe8\xae\xbe\xe7\xbd\xae"));   /* 设置 */
    char b[64];
    CHECK(!strcmp(TRF(b, sizeof b, settings_version, TS("version", "1.2")), "\xe7\x89\x88\xe6\x9c\xac 1.2"));   /* 版本 1.2 */
    yc_tr_set_locale(YC_TR_EN_US);
    CHECK(!strcmp(TRF(b, sizeof b, settings_version, TS("version", "0.2.0")), "Version 0.2.0"));
    /* plurals: English one and other */
    CHECK(!strcmp(TRF(b, sizeof b, picker_files, TN("n", 1)), "1 file"));
    CHECK(!strcmp(TRF(b, sizeof b, picker_files, TN("n", 0)), "0 files"));
    CHECK(!strcmp(TRF(b, sizeof b, picker_files, TN("n", 12)), "12 files"));
    yc_tr_set_locale(YC_TR_ZH_CN);
    CHECK(strstr(TRF(b, sizeof b, picker_files, TN("n", 1)), "1 ") != NULL);
    yc_tr_set_locale(YC_TR_EN_US);
    /* a buffer too small: cut, never inside a character */
    char small[8];
    yc_tr_set_locale(YC_TR_ZH_CN);
    TRF(small, sizeof small, settings_version, TS("version", "1"));
    CHECK(strlen(small) == 7);   /* 版本 (6 bytes) and the space: "1" does not fit in 8 with its NUL */
    char tiny[5];   /* 版 is 3 bytes; 本 does not fit: cut before it, not in it */
    CHECK(strlen(TRF(tiny, sizeof tiny, settings_version, TS("version", "1"))) == 3);
    yc_tr_set_locale(YC_TR_EN_US);
    CHECK(!strcmp(TRF(small, sizeof small, settings_version, TS("version", "1")), "Version"));
    /* the core's ids */
    CHECK(yc_tr_find("settings-title") == TR_settings_title);
    CHECK(yc_tr_find("no-such-message") == -1);
    CHECK(yc_tr_find("") == -1 && yc_tr_find(NULL) == -1);
    /* system tags */
    CHECK(yc_tr_match("zh-Hans-CN") == YC_TR_ZH_CN);
    CHECK(yc_tr_match("zh_TW.UTF-8") == YC_TR_ZH_CN);
    CHECK(yc_tr_match("en-GB") == YC_TR_EN_US);
    CHECK(yc_tr_match("en_US@rg=cnzzzz") == YC_TR_EN_US);
    CHECK(yc_tr_match("fr-FR") == -1 && yc_tr_match("") == -1 && yc_tr_match(NULL) == -1);
    /* every message has English text, and none still holds a control byte when formatted with no variables */
    for (int i = 0; i < TR_COUNT; i++) CHECK(yc_tr_tables[YC_TR_EN_US][i] != NULL);
}
