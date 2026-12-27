/* Whose words are they (lead.h, docs/design/lead/worklist.md WL2): an item says which words of the person's ask for it, and
 * the program looks them up in what they wrote. White space, punctuation and symbols are left out of both first, capitals
 * made small, full width forms made plain: an agent copies "加个标签筛选。" without its full stop. And whether they said to wait
 * with it (docs/design/lead/lead.md LD9). Pure. */
#include "core/lead/lead.h"
#include "base/util.h"
#include <string.h>

/* the character at s (n bytes left), its length in *len; -1: no character there, one byte to be left out */
static int32_t one(const unsigned char *s, size_t n, size_t *len) {
    static const unsigned char most[] = { 0x7f, 0x1f, 0x0f, 0x07 };
    static const int32_t least[] = { 0, 0x80, 0x800, 0x10000 };
    int k = s[0] < 0x80 ? 0 : (s[0] & 0xe0) == 0xc0 ? 1 : (s[0] & 0xf0) == 0xe0 ? 2 : (s[0] & 0xf8) == 0xf0 ? 3 : -1;
    *len = 1;
    if (k < 0 || (size_t)k >= n) return -1;
    int32_t c = s[0] & most[k];
    for (int i = 1; i <= k; i++) { if ((s[i] & 0xc0) != 0x80) return -1; c = c << 6 | (s[i] & 0x3f); }
    if (c < least[k] || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) return -1;   /* (written too long, half of a pair) */
    *len = (size_t)k + 1;
    return c;
}

typedef struct { int32_t from, to; } range;
static const range LEFT_OUT[] = {   /* above ASCII: white space, punctuation, symbols, what joins or colours the character before */
    { 0x80, 0xa9 }, { 0xab, 0xb4 }, { 0xb6, 0xb9 }, { 0xbb, 0xbf }, { 0xd7, 0xd7 }, { 0xf7, 0xf7 }, { 0x2000, 0x206f }, { 0x20a0, 0x20cf },
    { 0x2190, 0x2bff }, { 0x2e00, 0x2e7f }, { 0x3000, 0x3004 }, { 0x3008, 0x3020 }, { 0x3030, 0x3030 }, { 0x303d, 0x303f }, { 0x30fb, 0x30fb },
    { 0xfe00, 0xfe1f }, { 0xfe30, 0xfe6f }, { 0xfeff, 0xfeff }, { 0xff5f, 0xff65 }, { 0xffe0, 0xffff }, { 0x1f000, 0x1faff }, { 0xe0000, 0xe0fff },
};

static int32_t plain(int32_t c) {   /* as it is compared, 0 left out */
    if (c >= 0xff01 && c <= 0xff5e) c -= 0xfee0;
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : 0;
    for (size_t i = 0; i < sizeof LEFT_OUT / sizeof LEFT_OUT[0] && LEFT_OUT[i].from <= c; i++) if (c <= LEFT_OUT[i].to) return 0;
    if ((c >= 0xc0 && c <= 0xde) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f)) return c + 32;   /* (these keep their length in UTF-8) */
    return c;
}

char *yc_said_fold(const char *s, size_t n, size_t *len, int *chars) {
    char *out = yb_malloc(n + 1);
    size_t w = 0;
    int k = 0;
    for (size_t at = 0, step; at < n; at += step) {
        int32_t c = one((const unsigned char *)s + at, n - at, &step), p = c < 0 ? 0 : plain(c);
        if (!p) continue;
        if (p < 0x80) out[w++] = (char)p;
        else if (p < 0x800) { out[w++] = (char)(0xc0 | p >> 6); out[w++] = (char)(0x80 | (p & 0x3f)); }
        else if (p < 0x10000) { out[w++] = (char)(0xe0 | p >> 12); out[w++] = (char)(0x80 | (p >> 6 & 0x3f)); out[w++] = (char)(0x80 | (p & 0x3f)); }
        else { out[w++] = (char)(0xf0 | p >> 18); out[w++] = (char)(0x80 | (p >> 12 & 0x3f)); out[w++] = (char)(0x80 | (p >> 6 & 0x3f)); out[w++] = (char)(0x80 | (p & 0x3f)); }
        k++;
    }
    out[w] = 0;
    *len = w;
    if (chars) *chars = k;
    return out;
}

const char *yc_said_find(const char *all, size_t n, const char *folded, size_t nfolded) {
    if (!nfolded) return NULL;
    for (const char *p = all, *end = all + n; (size_t)(end - p) >= nfolded && (p = memchr(p, folded[0], (size_t)(end - p) - nfolded + 1)); p++)
        if (!memcmp(p, folded, nfolded)) return p;
    return NULL;
}

bool yc_said_in(const char *folded, size_t nfolded, const char *message, size_t n) {
    if (!nfolded || nfolded > n) return false;   /* (folding never makes one longer) */
    size_t m;
    char *all = yc_said_fold(message, n, &m, NULL);
    const bool found = yc_said_find(all, m, folded, nfolded) != NULL;
    free(all);
    return found;
}

/* ---- they said to wait with it ---- */

/* What people write to have the work wait, folded: anywhere in a sentence, or where a part of it ends ("先别改" is that, "先别改测试" is about the tests).
 * One that is missed is for the agent to notice (leadtext.c TO_WAIT), one that is meant otherwise costs the person a question */
static const char *const HOLDS[] = {
    "先别动手", "先不动手", "先不要动手", "先不用动手", "别急着动手", "先别开始", "先不开始", "先不要开始", "先别实现", "先不要实现", "先别动代码", "先不要动代码", "先不改代码", "先别改代码",
    "先不要改代码", "先别写代码", "先不写代码", "先不要写代码", "等我确认", "等我点头", "等我看过", "等我看完", "等我同意", "等我回复", "等我发话", "等我通知", "等我说可以", "等我说开始", "等我说了",
    "我确认了再", "我确认后再", "我确认以后再", "我点头了再", "我点头后再", "我点头以后再", "我同意了再", "我同意后再", "我同意以后再", "我说可以了再", "我说可以再", "我看过再", "我看了再", "我看过以后再",
    "先给方案", "先出方案", "先给个方案", "先出个方案", "先写个方案", "先给我方案", "先给我个方案", "只要方案", "只出方案", "先讨论", "先聊聊", "先说说你打算", "先说你打算", "先说说你准备", "先说说打算",
    "先告诉我你打算", "先不着急", "先别着急",
    "dontstart", "donotstart", "dontbegin", "donotbegin", "dontchangeanything", "donotchangeanything", "dontchangeanycode", "donotchangeanycode", "dontmakeanychanges", "donotmakeanychanges",
    "donttouchanything", "donottouchanything", "dontwriteanycode", "donotwriteanycode", "dontwritecodeyet", "dontimplement", "donotimplement", "dontdoityet", "donotdoityet", "nocodeyet", "nochangesyet",
    "holdoff", "waitforme", "waitformy", "untilisay", "tillisay", "untilitellyou", "untiliconfirm", "untiliapprove", "untiliagree", "untilihave", "untilivehad", "untiliveread", "untilivelooked",
    "untilivereviewed", "untilireview", "beforeisay", "planonly", "onlyaplan", "justaplan", "planfirst", "showmeaplan",
    "showmetheplan", "showmeyourplan", "showmefirst", "tellmefirst", "firsttellme", "proposefirst", "askmefirst", "askmebefore", "checkwithmefirst", "checkwithmebefore", "runitbyme",
};
static const char *const HOLDS_AT_END[] = {
    "别动手", "不要动手", "先别动", "先不动", "先不要动", "先别改", "先不改", "先不要改", "先不用改", "先别做", "先不做", "先不要做", "先不用做", "先别写", "先不写", "先不要写", "不要改代码", "别改代码",
    "不用改代码", "不要写代码", "不要动代码", "先放着", "先放一放", "先搁着", "暂时别动", "暂时不动", "暂时不做", "以后再说", "以后再做", "notyet", "dontdoit", "donotdoit", "holdon",
};
/* ... and to have it go on: in a part of a sentence, where one begins or ends, or that and nothing else. Not in a question, nor with one of NOT_SO ("how would you do it") */
static const char *const GOES[] = {
    "开始吧", "可以开始", "开始做", "开始改", "动手吧", "可以动手", "可以了", "就这么做", "就这样做", "就这么改", "就这样改", "就这么办", "就按这个", "按这个来", "按这个做", "照这个", "照做", "按你说的",
    "照你说的", "按你的", "可以改", "可以做", "做吧", "改吧", "写吧", "继续", "goahead", "startnow", "youcanstart", "youcanbegin", "looksgood", "soundsgood", "lgtm",
};
static const char *const GOES_AT_ENDS[] = { "goon", "doit", "proceed", "approved" };
static const char *const YES[] = { "可以", "好", "好的", "好吧", "行", "行吧", "嗯", "嗯嗯", "是", "是的", "对", "没问题", "同意", "确认", "批准", "ok", "okay", "yes", "y", "yep", "sure", "fine", "great", "go" };
static const char *const NOT_SO[] = { "不", "别", "没有", "还没", "怎么", "如何", "如果", "要是", "吗", "how", "if", "not", "dont", "what" };

static bool any_in(const char *f, size_t n, const char *const *words, size_t k) {
    for (size_t i = 0; i < k; i++) if (yc_said_find(f, n, words[i], strlen(words[i]))) return true;
    return false;
}
#define ANY_IN(f, n, words) any_in(f, n, words, sizeof words / sizeof *words)

static bool any_ends(const char *f, size_t n, const char *const *words, size_t k, bool begins) {   /* it ends with one of them; or (begins) begins with it */
    for (size_t i = 0; i < k; i++) {
        const size_t w = strlen(words[i]);
        if (n >= w && (!memcmp(f + n - w, words[i], w) || (begins && !memcmp(f, words[i], w)))) return true;
    }
    return false;
}
#define ANY_ENDS(f, n, words, begins) any_ends(f, n, words, sizeof words / sizeof *words, begins)

static size_t sign(const char *s, size_t n, const char *one, const char *const *wide) {   /* one of these stands here: its length; 0 none */
    if (*s && strchr(one, *s)) return 1;
    for (; n >= 3 && *wide; wide++) if (!memcmp(s, *wide, 3)) return 3;
    return 0;
}

static size_t sentence(const char *s, size_t n) {   /* its end, with the sign that ends it */
    static const char *const stops[] = { "\xe3\x80\x82", "\xef\xbc\x81", "\xef\xbc\x9f", "\xef\xbc\x9b", NULL };   /* 。！？； */
    for (size_t i = 0, k; i < n; i++) {
        if ((k = sign(s + i, n - i, "\n!?;", stops))) return i + k;
        if (s[i] == '.' && (i + 1 == n || s[i + 1] == ' ' || s[i + 1] == '\r' || s[i + 1] == '\n')) return i + 1;
    }
    return n;
}

static size_t part(const char *s, size_t n) {   /* of a sentence, to its comma and the like */
    static const char *const signs[] = { "\xef\xbc\x8c", "\xef\xbc\x9a", "\xe2\x80\xa6", "\xe2\x80\x94", NULL };   /* ，：…— */
    for (size_t i = 0, k; i < n; i++) if ((k = sign(s + i, n - i, ",:", signs))) return i + k;
    return n;
}

static bool holds(const char *s, size_t n) {   /* a sentence */
    size_t len;
    char *f = yc_said_fold(s, n, &len, NULL);
    bool yes = ANY_IN(f, len, HOLDS);
    free(f);
    for (size_t at = 0, k; !yes && at < n; at += k) {
        k = part(s + at, n - at);
        f = yc_said_fold(s + at, k, &len, NULL);
        yes = ANY_ENDS(f, len, HOLDS_AT_END, false);
        free(f);
    }
    return yes;
}

static bool goes(const char *s, size_t n) {   /* a message */
    size_t len;
    char *f = yc_said_fold(s, n, &len, NULL);
    bool yes = false;
    for (size_t k = 0; !yes && k < sizeof YES / sizeof *YES; k++) yes = !strcmp(f, YES[k]);
    free(f);
    for (size_t at = 0, k; !yes && at < n; at += k) {
        k = sentence(s + at, n - at);
        if (s[at + k - 1] == '?' || (k >= 3 && !memcmp(s + at + k - 3, "\xef\xbc\x9f", 3))) continue;
        for (size_t p = at, m; !yes && p < at + k; p += m) {
            m = part(s + p, at + k - p);
            f = yc_said_fold(s + p, m, &len, NULL);
            yes = (ANY_IN(f, len, GOES) || ANY_ENDS(f, len, GOES_AT_ENDS, true)) && !ANY_IN(f, len, NOT_SO);
            free(f);
        }
    }
    return yes;
}

char *yc_said_held(const char *const *said, int n) {
    for (int i = 0; i < n && said[i]; i++) {
        const char *s = said[i];
        const size_t all = strlen(s);
        for (size_t at = 0, len; at < all; at += len) {
            len = sentence(s + at, all - at);
            if (!holds(s + at, len)) continue;
            size_t from = at, k = len;
            for (size_t p; k > YC_SAID_HELD && (p = part(s + from, k)) < k && holds(s + from + p, k - p); k -= p) from += p;   /* (a long one: from where it says so) */
            while (k && strchr(" \t\r\n", s[from])) { from++; k--; }
            while (k && strchr(" \t\r\n", s[from + k - 1])) k--;
            return yc_lead_path(s + from, yb_utf8_cut(s + from, k, YC_SAID_HELD));   /* (a line) */
        }
        if (goes(s, all)) return NULL;
    }
    return NULL;
}
