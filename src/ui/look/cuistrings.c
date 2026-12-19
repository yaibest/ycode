/* CUI's own words in the interface language (its calendars' month and weekday names, the Markdown view's "Details",
 * a diff's folded rows, the folder browser's), and the months' short names: ycode's language files over CUI's
 * cui_strings. Out of the kit (third_party/cui-kit) since 2026-12-19: the kit takes no language of its own. */
#include "ui/ui_internal.h"
#include <string.h>

static const int MONTH_SHORT[12] = { TR_cal_month_short_1, TR_cal_month_short_2, TR_cal_month_short_3, TR_cal_month_short_4, TR_cal_month_short_5,
                                     TR_cal_month_short_6, TR_cal_month_short_7, TR_cal_month_short_8, TR_cal_month_short_9, TR_cal_month_short_10,
                                     TR_cal_month_short_11, TR_cal_month_short_12 };

const char *kit_month_short(int m) { return yc_tr(MONTH_SHORT[((m % 12) + 12) % 12]); }

void kit_cui_strings(cui_ctx *ui) {
    static cui_strings t;
    static int built = -1;
    if (built != yc_tr_locale()) {   /* (TR's text is static a language: the pointers stay good) */
        static const int M[12] = { TR_cal_month_1, TR_cal_month_2, TR_cal_month_3, TR_cal_month_4, TR_cal_month_5, TR_cal_month_6,
                                   TR_cal_month_7, TR_cal_month_8, TR_cal_month_9, TR_cal_month_10, TR_cal_month_11, TR_cal_month_12 };
        static const int W[7] = { TR_cal_weekday_1, TR_cal_weekday_2, TR_cal_weekday_3, TR_cal_weekday_4, TR_cal_weekday_5, TR_cal_weekday_6, TR_cal_weekday_7 };
        memset(&t, 0, sizeof t);
        for (int i = 0; i < 12; i++) { t.month[i] = yc_tr(M[i]); t.month_short[i] = yc_tr(MONTH_SHORT[i]); }
        for (int i = 0; i < 7; i++) t.weekday_min[i] = yc_tr(W[i]);   /* (the others: CUI's English; no CUI part ycode uses shows them) */
        t.today = TR(cal_today);
        t.month_year = TR(cal_month_year);
        t.prev_month = TR(cal_prev_month);
        t.next_month = TR(cal_next_month);
        t.details = TR(md_details);   /* (the Markdown preview's <details> with no <summary>) */
        t.unchanged_line = TR(git_unchanged_line);   /* (a diff's folded rows) */
        t.unchanged_lines = TR(git_unchanged_lines);
        t.files_back = TR(files_back);   /* (the folder browser: a remote environment's "Add a project folder") */
        t.files_forward = TR(files_forward);
        t.files_up = TR(files_up);
        t.files_reload = TR(files_reload);
        t.files_filter = TR(files_filter);
        t.files_name = TR(files_name);
        t.files_modified = TR(files_modified);
        t.files_size = TR(files_size);
        t.files_unreadable = TR(files_unreadable);
        t.files_no_match = TR(files_no_match);
        t.files_empty = TR(files_empty);
        built = yc_tr_locale();
    }
    cui_set_strings(ui, &t);
}

