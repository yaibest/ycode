/* A bot's own tools' arguments (toolargs.h). */
#include "core/bot/toolargs.h"
#include "core/core_internal.h"
#include "base/util.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

int64_t yc_arg_id(yyjson_val *args, const char *key) {
    yyjson_val *v = yyjson_obj_get(args, key);
    if (yyjson_is_int(v)) { int64_t n = yyjson_get_sint(v); return n > 0 ? n : 0; }
    if (!yyjson_is_str(v)) return 0;
    const char *s = yyjson_get_str(v);
    int64_t n = 0;
    if (*s == '#') s++;
    if (!*s || strlen(s) > 18) return 0;
    for (; *s; s++) { if (*s < '0' || *s > '9') return 0; n = n * 10 + (*s - '0'); }
    return n;
}

char *yc_hook_command_in(const char *dir, size_t ndir, int64_t id) {   /* (no proxy: a set one would be asked for this computer's own address) */
    return yb_printf("curl -sS --noproxy '*' -d 'what happened' \"$(cat '%.*s/hooks/%lld')\"", (int)ndir, dir, (long long)id);
}

static bool digits(const char **p, int n, int *out) {   /* exactly n */
    int v = 0;
    for (int i = 0; i < n; i++) { if ((*p)[i] < '0' || (*p)[i] > '9') return false; v = v * 10 + ((*p)[i] - '0'); }
    *p += n;
    *out = v;
    return true;
}

static bool clock_of(const char **p, int *h, int *m, int *s) {   /* HH:MM[:SS] (one digit of the hour will do) */
    *s = 0;
    if (!isdigit((unsigned char)(*p)[0])) return false;
    if (!digits(p, isdigit((unsigned char)(*p)[1]) ? 2 : 1, h) || **p != ':') return false;
    ++*p;
    if (!digits(p, 2, m)) return false;
    if (**p == ':') { ++*p; if (!digits(p, 2, s)) return false; if (**p == '.') { ++*p; while (isdigit((unsigned char)**p)) ++*p; } }
    return *h < 24 && *m < 60 && *s < 61;
}

static int64_t utc_of(int y, int mo, int d) {   /* days from 1970-01-01, the Gregorian calendar */
    y -= mo <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400), doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t yc_when_parse(const char *s, int64_t now, const yb_cron_clock *clock) {
    if (!s) return 0;
    while (*s == ' ') s++;
    if (*s == '+') {
        int64_t n = 0;
        const char *p = s + 1;
        if (!isdigit((unsigned char)*p)) return 0;
        for (; isdigit((unsigned char)*p); p++) { n = n * 10 + (*p - '0'); if (n > 1000000) return 0; }
        while (*p == ' ') p++;
        int64_t unit = *p == 'm' ? 60 : *p == 'h' ? 3600 : *p == 'd' ? 86400 : 0;
        if (!unit) return 0;
        while (isalpha((unsigned char)*p)) p++;   /* ("min", "hours", "days") */
        return *p || !n || n * unit > (int64_t)3660 * 86400 ? 0 : now + n * unit;
    }
    struct tm tm;
    int y, mo, d, h = 0, m = 0, sec = 0;
    const char *p = s;
    if (clock_of(&p, &h, &m, &sec) && !*p) {   /* the next such time */
        clock->to_local(now, &tm);
        tm.tm_hour = h; tm.tm_min = m; tm.tm_sec = sec; tm.tm_isdst = -1;
        struct tm next = tm;
        int64_t t = clock->from_local(&tm);
        if (t > now) return t;
        next.tm_mday++;
        return clock->from_local(&next);
    }
    p = s;
    if (!digits(&p, 4, &y) || *p++ != '-' || !digits(&p, 2, &mo) || *p++ != '-' || !digits(&p, 2, &d)) return 0;
    static const int DAYS[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (y < 1970 || y > 9998 || mo < 1 || mo > 12 || d < 1 || d > DAYS[mo - 1] + (mo == 2 && (y % 4 == 0 && (y % 100 || y % 400 == 0)))) return 0;
    if (*p != 'T' && *p != 't' && *p != ' ') return 0;   /* (a day alone: at what time?) */
    while (*p == ' ' || *p == 'T' || *p == 't') p++;
    if (!clock_of(&p, &h, &m, &sec)) return 0;
    while (*p == ' ') p++;
    if (*p) {   /* its own offset */
        int oh = 0, om = 0, sign = *p == '-' ? -1 : 1;
        if (*p == 'Z' || *p == 'z') p++;
        else {
            if (*p != '+' && *p != '-') return 0;
            p++;
            if (!digits(&p, 2, &oh)) return 0;
            if (*p == ':') p++;
            if (*p && !digits(&p, 2, &om)) return 0;
            if (oh > 14 || om > 59) return 0;
        }
        return *p ? 0 : utc_of(y, mo, d) * 86400 + h * 3600 + m * 60 + sec - sign * (oh * 3600 + om * 60);
    }
    memset(&tm, 0, sizeof tm);
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = m; tm.tm_sec = sec; tm.tm_isdst = -1;
    return clock->from_local(&tm);
}

static int flag_of(yyjson_val *v) {   /* 1, 0; -1 not one */
    if (yyjson_is_bool(v)) return yyjson_get_bool(v);
    const char *s = yyjson_get_str(v);
    return s && !strcmp(s, "true") ? 1 : s && !strcmp(s, "false") ? 0 : -1;
}

static bool blank(const char *s) { while (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r') s++; return !*s; }

#define WHEN_HOW "local time: \"2026-12-24 18:00\", \"18:00\" (the next one), or from now \"+30m\", \"+2h\", \"+3d\""

char *yc_auto_args(yyjson_val *args, bool update, int64_t now, const yb_cron_clock *clock, char **err) {
    static const char *const TEXTS[] = { "name", "prompt", "schedule", "at", "check", "check_when", "until", "runs_in", "permission", "watch", "match" };
    enum { T_NAME, T_PROMPT, T_SCHEDULE, T_AT, T_CHECK, T_WHEN, T_UNTIL, T_RUNS, T_PERM, T_WATCH, T_MATCH, T_N };
    const char *t[T_N] = { 0 };
    bool given[T_N] = { 0 };
    *err = NULL;
#define NO(...) do { *err = yb_printf(__VA_ARGS__); return NULL; } while (0)
    if (args && !yyjson_is_null(args) && !yyjson_is_obj(args)) NO("The arguments are to be a JSON object.");
    yyjson_val *k, *v;
    size_t i, n;
    int once = -2, enabled = -2, hook = -2;
    if (yyjson_is_obj(args)) yyjson_obj_foreach(args, i, n, k, v) {   /* (none given at all: no object to walk) */
        const char *key = yyjson_get_str(k);
        if (yyjson_is_null(v) || (update && !strcmp(key, "id"))) continue;
        if (!strcmp(key, "once")) { if ((once = flag_of(v)) < 0) NO("once is true or false."); continue; }
        if (!strcmp(key, "enabled")) { if ((enabled = flag_of(v)) < 0) NO("enabled is true or false."); continue; }
        if (!strcmp(key, "hook")) { if ((hook = flag_of(v)) < 0) NO("hook is true or false."); continue; }
        size_t w = 0;
        while (w < T_N && strcmp(key, TEXTS[w])) w++;
        if (w == T_N) NO("There is no argument \"%.*s\". Those there are: %sname, prompt, schedule, at, check, check_when, once, until, runs_in, permission, watch, match, hook%s.",
                         (int)yb_utf8_cut(key, strlen(key), 60), key, update ? "id, " : "", update ? ", enabled" : "");
        if (!yyjson_is_str(v)) NO("%s is to be text, in quotes.", key);
        if (strlen(yyjson_get_str(v)) != yyjson_get_len(v)) NO("%s has a NUL character in it.", key);
        t[w] = yyjson_get_str(v);
        given[w] = true;
    }
    for (int w = 0; w < T_N; w++) if (w != T_CHECK && w != T_PERM && w != T_UNTIL && w != T_MATCH && given[w] && blank(t[w])) { if (w == T_NAME || w == T_PROMPT || update) NO("%s is empty. Leave it out%s.", TEXTS[w], update ? " to keep what it is" : ""); given[w] = false; }
    if (!update && !given[T_NAME]) NO("A name is needed: a few words your owner knows it by, on one line, e.g. \"Watch MR 120\".");
    if (given[T_NAME] && (strlen(t[T_NAME]) > 80 || strchr(t[T_NAME], '\n'))) NO("name is to be on one line, 80 bytes at most (about 26 Chinese characters).");
    if (!update && !given[T_PROMPT]) NO("A prompt is needed: what you will be told to do each time, complete on its own (you may not remember this conversation then).");
    if (given[T_PROMPT] && strlen(t[T_PROMPT]) > (16u << 10)) NO("prompt is longer than 16 KB: put the long part in a file of your folder and name it.");
    if (given[T_SCHEDULE] && given[T_AT]) NO("Give schedule (it repeats) or at (once), not both.");
    if (hook == 1 && (given[T_SCHEDULE] || given[T_AT] || given[T_WATCH] || given[T_MATCH] || given[T_WHEN] || (given[T_CHECK] && !blank(t[T_CHECK]))))
        NO("hook is woken by requests to its address, nothing else: leave out schedule, at, watch, match and check.");
    if (given[T_WATCH]) {   /* (plan 29 BR3) */
        if (given[T_SCHEDULE] || given[T_AT]) NO("watch is always running: it has no schedule or at. For something looked at now and then, use check with a schedule.");
        if ((given[T_CHECK] && !blank(t[T_CHECK])) || given[T_WHEN]) NO("Give watch (a command kept running, each line it prints wakes you) or check (looked at by a schedule), not both.");
        if (strlen(t[T_WATCH]) > 1024) NO("watch is longer than 1 KB: put it in a script in your folder and run that, e.g. \"sh watches/deploy.sh\".");
        given[T_CHECK] = false;
    }
    if (given[T_MATCH] && (strlen(t[T_MATCH]) > 200 || strchr(t[T_MATCH], '\n'))) NO("match is words a line is to have in it, 200 bytes at most, on one line; for a pattern put grep --line-buffered in the command.");
    if (given[T_MATCH] && !update && !given[T_WATCH]) NO("match goes with watch, the command whose lines it chooses from.");
    if (!update && !given[T_SCHEDULE] && !given[T_AT] && !given[T_WATCH] && hook != 1)
        NO("When? Give schedule, 5 fields of cron in local time (\"0 9 * * 1-5\": 9:00 on weekdays; \"* * * * *\" with a check: looked at each minute), or at, one time (" WHEN_HOW "), watch, a command kept running whose lines wake you, or hook, an address of this computer.");
    yb_cron c;
    if (given[T_SCHEDULE] && !yb_cron_parse(t[T_SCHEDULE], strlen(t[T_SCHEDULE]), &c))
        NO("schedule \"%.*s\" is not 5 fields of cron (minute hour day-of-month month day-of-week), e.g. \"0 9 * * 1-5\" for 9:00 on weekdays. For one time use at.",
           (int)yb_utf8_cut(t[T_SCHEDULE], strlen(t[T_SCHEDULE]), 80), t[T_SCHEDULE]);
    int64_t times[2] = { 0, 0 };
    for (int j = 0; j < 2; j++) {
        int w = j ? T_UNTIL : T_AT;
        if (!given[w] || blank(t[w])) continue;
        times[j] = yc_when_parse(t[w], now, clock);
        if (times[j] <= 0) NO("%s \"%.*s\" is not a time I can read. Write it in " WHEN_HOW ".", TEXTS[w], (int)yb_utf8_cut(t[w], strlen(t[w]), 60), t[w]);
        if (times[j] < now) {
            char is[40];
            struct tm tm;
            clock->to_local(now, &tm);
            strftime(is, sizeof is, "%Y-%m-%d %H:%M", &tm);
            NO("%s \"%.*s\" has passed: it is %s now.", TEXTS[w], (int)yb_utf8_cut(t[w], strlen(t[w]), 60), t[w], is);
        }
    }
    if (times[0] && once == 0) NO("at is one time: leave once out, or use schedule for one that repeats.");
    if (given[T_CHECK] && strlen(t[T_CHECK]) > 1024) NO("check is longer than 1 KB: put it in a script in your folder and run that, e.g. \"sh checks/mr.sh\".");
    bool has_check = given[T_CHECK] && !blank(t[T_CHECK]);
    int when = -1;
    if (given[T_WHEN]) {
        if (!strcmp(t[T_WHEN], "changed")) when = YC_CHECK_CHANGED;
        else if (!strcmp(t[T_WHEN], "success")) when = YC_CHECK_SUCCESS;
        else NO("check_when is \"success\" (you are woken when the check exits 0) or \"changed\" (when it says something else than last time).");
        if (!has_check && !update) NO("check_when goes with check, the shell command to look with.");
    }
    if (given[T_RUNS] && strcmp(t[T_RUNS], "main") && strcmp(t[T_RUNS], "new")) NO("runs_in is \"main\" (your main conversation) or \"new\" (a conversation of its own each time).");
    if (given[T_PERM] && !blank(t[T_PERM]) && strcmp(t[T_PERM], "low") && strcmp(t[T_PERM], "same")) NO("permission is \"low\" (less than you may do: for what others can write to) or \"same\".");
    if (times[1] && times[0]) NO("until goes with schedule: at is one time already.");
#undef NO
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (given[T_NAME]) yyjson_mut_obj_add_str(d, o, "name", t[T_NAME]);
    if (given[T_PROMPT]) yyjson_mut_obj_add_str(d, o, "prompt", t[T_PROMPT]);
    if (given[T_SCHEDULE]) yyjson_mut_obj_add_str(d, o, "schedule", t[T_SCHEDULE]);
    if (times[0]) yyjson_mut_obj_add_sint(d, o, "at", times[0]);
    if (given[T_UNTIL]) yyjson_mut_obj_add_sint(d, o, "until", times[1]);   /* ("": none any more) */
    if (once >= 0) yyjson_mut_obj_add_bool(d, o, "once", once == 1);
    if (given[T_CHECK]) yyjson_mut_obj_add_str(d, o, "precheck", has_check ? t[T_CHECK] : "");
    if (hook >= 0) yyjson_mut_obj_add_bool(d, o, "hook", hook == 1);
    if (given[T_WATCH]) yyjson_mut_obj_add_str(d, o, "watch", t[T_WATCH]);
    if (given[T_MATCH]) yyjson_mut_obj_add_str(d, o, "match", blank(t[T_MATCH]) ? "" : t[T_MATCH]);
    if (when >= 0) yyjson_mut_obj_add_sint(d, o, "check_when", when);
    if (given[T_RUNS]) yyjson_mut_obj_add_sint(d, o, "runs_in", !strcmp(t[T_RUNS], "main"));
    if (given[T_PERM]) yyjson_mut_obj_add_str(d, o, "permission", !strcmp(t[T_PERM], "low") ? "low" : "");
    if (enabled >= 0) yyjson_mut_obj_add_bool(d, o, "enabled", enabled == 1);
    size_t fields = yyjson_mut_obj_size(o);
    char *out = yyjson_mut_write(d, 0, NULL);
    if (!out || !fields) *err = yb_strdup(out ? "Nothing to change was given: name the fields to change." : "Its text is not UTF-8.");
    yyjson_mut_doc_free(d);
    if (*err) { free(out); out = NULL; }
    return out;
}

static size_t chars(const char *s) { size_t n = 0; for (; *s; s++) n += ((unsigned char)*s & 0xC0) != 0x80; return n; }

char *yc_ask_args(yyjson_val *args, char **err) {
    *err = NULL;
    yyjson_val *q = yyjson_obj_get(args, "question"), *de = yyjson_obj_get(args, "detail"), *op = yyjson_obj_get(args, "options"), *x;
    size_t i, n;
#define NO(...) do { *err = yb_printf(__VA_ARGS__); return NULL; } while (0)
    if (!yyjson_is_str(q) || blank(yyjson_get_str(q))) NO("question is needed: one sentence your owner can answer without reading this conversation.");
    if (chars(yyjson_get_str(q)) > YC_ASK_QUESTION_MAX) NO("question is longer than %d characters: ask in one sentence, and put the rest in detail.", YC_ASK_QUESTION_MAX);
    if (de && !yyjson_is_null(de) && !yyjson_is_str(de)) NO("detail is to be text.");
    if (yyjson_get_len(de) > YC_ASK_DETAIL_MAX && yyjson_is_str(de)) NO("detail is longer than %d bytes: keep what they need to decide.", YC_ASK_DETAIL_MAX);
    if (op && !yyjson_is_null(op)) {
        if (!yyjson_is_arr(op)) NO("options is a list of 2 to %d short answers, e.g. [\"Merge it\", \"Wait\"]; leave it out for an open question.", YC_ASK_OPTIONS_MAX);
        size_t many = yyjson_arr_size(op);
        if (many && (many < 2 || many > YC_ASK_OPTIONS_MAX)) NO("options has 2 to %d answers (they can always write another), or is left out.", YC_ASK_OPTIONS_MAX);
        yyjson_arr_foreach(op, i, n, x)
            if (!yyjson_is_str(x) || blank(yyjson_get_str(x)) || chars(yyjson_get_str(x)) > YC_ASK_OPTION_MAX || strchr(yyjson_get_str(x), '\n'))
                NO("Each of options is a few words on one line, %d characters at most.", YC_ASK_OPTION_MAX);
    }
#undef NO
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "question", yyjson_get_str(q));   /* (up to a NUL, if it has one) */
    if (yyjson_is_str(de) && !blank(yyjson_get_str(de))) yyjson_mut_obj_add_str(d, o, "detail", yyjson_get_str(de));
    if (yyjson_arr_size(op)) {
        yyjson_mut_val *a = yyjson_mut_obj_add_arr(d, o, "options");
        yyjson_arr_foreach(op, i, n, x) yyjson_mut_arr_add_str(d, a, yyjson_get_str(x));
    }
    char *out = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!out) *err = yb_strdup("Its text is not UTF-8.");
    return out;
}

char *yc_purpose_arg(yyjson_val *args, char **err) {
    *err = NULL;
    yyjson_val *v = yyjson_obj_get(args, "purpose");
    const char *s = yyjson_get_str(v);
    if (!s || blank(s)) *err = yb_strdup("purpose is needed: a few sentences saying what you are for and how you work, written to yourself.");
    else if (strlen(s) != yyjson_get_len(v)) *err = yb_strdup("purpose has a NUL character in it.");
    else if (chars(s) > YC_PURPOSE_MAX) *err = yb_printf("purpose is longer than %d characters: keep what always holds; facts go to your memory, how-tos to skills/.", YC_PURPOSE_MAX);
    if (*err) return NULL;
    while (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r') s++;
    size_t n = strlen(s);
    while (n && strchr(" \n\t\r", s[n - 1])) n--;
    return yb_strndup(s, n);
}
