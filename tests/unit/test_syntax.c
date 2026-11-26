/* The translated lexer gives Winc's very tokens and line states.
 *
 * tests/unit/data/syntax/expected.txt was written by Winc's own winc-syntax
 * (a small Rust program that calls highlight_line; see the README there) for
 * the files in corpus.txt: files of this repository in every language found,
 * the inputs of Winc's lexer tests (winc-tests/), and short samples for the
 * languages the repository has none of (samples/). For each line: the state
 * it starts in, then every token as start,end,kind in code points. */
#include "syntax/syntax.h"
#include "unit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_all(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    *len = fread(b, 1, (size_t)n, f);
    b[*len] = 0;
    fclose(f);
    return b;
}

static void differential(void) {
    char path[2048];
    size_t elen, clen;
    snprintf(path, sizeof path, "%s/tests/unit/data/syntax/expected.txt", YCODE_SOURCE_DIR);
    char *expected = read_all(path, &elen);
    snprintf(path, sizeof path, "%s/tests/unit/data/syntax/corpus.txt", YCODE_SOURCE_DIR);
    char *corpus = read_all(path, &clen);
    CHECK(expected && corpus);
    if (!expected || !corpus) return;

    static uint32_t chars[YC_SYN_MAX_LINE_CHARS + 8];
    static yc_token toks[4096];
    int files = 0, bad_files = 0, lines = 0, bad_lines = 0;
    char *cp = corpus, *ep = expected;
    char *text = NULL, *tp = NULL;
    const yc_language *lang = NULL;
    yc_line_state st = { 0, 0, 0 };
    bool file_bad = false;
    char name[512] = "";
    while (*ep) {
        char *eol = strchr(ep, '\n');
        if (!eol) break;
        *eol = 0;
        if (ep[0] == 'F') {
            char *nl = strchr(cp, '\n');
            if (nl) *nl = 0;
            snprintf(path, sizeof path, "%s/%s", YCODE_SOURCE_DIR, cp);
            cp = nl ? nl + 1 : cp + strlen(cp);
            free(text);
            size_t tl;
            text = read_all(path, &tl);
            tp = text;
            char id[64];
            sscanf(ep, "F %511s %63s", name, id);
            char first[512];
            size_t fl = 0;
            while (text && text[fl] && text[fl] != '\n' && fl + 1 < sizeof first) { first[fl] = text[fl]; fl++; }
            first[fl] = 0;
            const char *base = strrchr(path, '/');
            lang = yc_syn_detect_first_line(base ? base + 1 : path, first);
            if (strcmp(lang->id, id)) printf("  syntax: %s detected as %s, Winc says %s\n", name, lang->id, id);
            CHECK(!strcmp(lang->id, id));
            memset(&st, 0, sizeof st);
            files++;
            file_bad = false;
        } else if (ep[0] == 'L' && tp) {
            unsigned t, a, b, n;
            int used;
            sscanf(ep, "L %u %u %u %u%n", &t, &a, &b, &n, &used);
            char *line = tp, *nl = strchr(tp, '\n');
            size_t len = nl ? (size_t)(nl - tp) : strlen(tp);
            tp = nl ? nl + 1 : tp + len;
            if (len && line[len - 1] == '\r') len--;
            size_t nc = yc_syn_decode(line, len, chars, NULL, YC_SYN_MAX_LINE_CHARS + 4);
            bool ok = st.tag == t && st.a == a && st.b == b;
            size_t count = 0;
            yc_line_state next = yc_syn_line(lang, chars, nc, st, toks, 4096, &count);
            yc_line_state scanned = yc_syn_scan(lang, chars, nc, st);
            ok &= yc_syn_state_eq(next, scanned);
            ok &= count == n;
            char *q = ep + used;
            for (size_t k = 0; ok && k < n; k++) {
                unsigned s, e, kind;
                if (sscanf(q, " %u,%u,%u%n", &s, &e, &kind, &used) != 3) { ok = false; break; }
                q += used;
                ok = toks[k].start == s && toks[k].end == e && toks[k].kind == kind;
            }
            lines++;
            if (!ok) {
                bad_lines++;
                if (!file_bad) {
                    printf("  syntax: %s (%s) line %d differs: start %u/%u/%u want, %u/%u/%u got; tokens %zu got, %u want: %.70s\n", name,
                           lang->id, lines, t, a, b, st.tag, st.a, st.b, count, n, ep);
                    printf("          got:");
                    for (size_t k = 0; k < count && k < 12; k++) printf(" %u,%u,%u", toks[k].start, toks[k].end, toks[k].kind);
                    printf("\n");
                }
                if (!file_bad) bad_files++;
                file_bad = true;
            }
            st = next;
        }
        ep = eol + 1;
    }
    free(text);
    free(expected);
    free(corpus);
    printf("  syntax: %d files, %d lines; %d files and %d lines differ from Winc\n", files, lines, bad_files, bad_lines);
    CHECK(files > 100);
    CHECK(bad_lines == 0);
}

static void languages(void) {
    CHECK(yc_syn_language_count() == 67);
    CHECK(!strcmp(yc_syn_detect("main.rs")->id, "rust"));
    CHECK(!strcmp(yc_syn_detect("Dockerfile.dev")->id, "dockerfile"));
    CHECK(!strcmp(yc_syn_detect("app.log.2026-11-16")->id, "log"));
    CHECK(yc_syn_detect("nothing.zzz") == yc_syn_plain());
    CHECK(!strcmp(yc_syn_detect_first_line("run", "#!/usr/bin/env -S python3 -u")->id, "python"));
    uint32_t info[8];
    size_t n = yc_syn_decode("golang", 6, info, NULL, 8);
    CHECK(yc_syn_fence_language(info, n) >= 0 && !strcmp(yc_syn_language_at(yc_syn_fence_language(info, n))->id, "go"));
}

void test_syntax(void) {
    languages();
    differential();
}
