/* Commands that only read (readonly.h). How a word is judged: an option must be in its command's list (a long one as a
 * whole: tools take "--ki" for "--kill"); a word that is not an option is an argument, also when it is really an option's
 * value: a value that looks like an option is judged as one. A letter's value written into its word ("-n50") is let by only
 * for the letters listed as taking one. */
#include "core/ssh/readonly.h"
#include <string.h>

typedef struct {
    const char *name;
    const char *subs;      /* what must come first after it, each between spaces; NULL: none needed */
    const char *shorts;    /* its one-letter options, ":" after one that takes a value; NULL: any option is harmless */
    const char *longs;     /* its long ones, each between spaces, "=" at the end of one that takes a value */
    const char *pre;       /* options that may come before a sub-command (none of them takes the next word) */
    bool noargs;           /* no arguments but options */
} cmd_rule;

static const cmd_rule RULES[] = {
    /* no option of these writes, runs a program or changes anything */
    { "ls" }, { "cat" }, { "head" }, { "tail" }, { "wc" }, { "stat" }, { "du" }, { "df" }, { "free" }, { "uptime" }, { "uname" }, { "ps" },
    { "id" }, { "whoami" }, { "groups" }, { "users" }, { "who" }, { "w" }, { "last" }, { "arch" }, { "nproc" }, { "pwd" }, { "echo" },
    { "printenv" }, { "basename" }, { "dirname" }, { "realpath" }, { "readlink" }, { "md5sum" }, { "sha1sum" }, { "sha256sum" }, { "cksum" },
    { "lsblk" }, { "lscpu" }, { "vmstat" }, { "iostat" }, { "mpstat" }, { "grep" }, { "egrep" }, { "fgrep" }, { "cut" }, { "tac" }, { "nl" },
    { "od" }, { "hexdump" }, { "cmp" }, { "test" }, { "which" }, { "type" }, { "getent" }, { "true" },
    /* these have some that do: only the listed ones */
    { "zcat", .shorts = "" },
    { "file", .shorts = "bLhikNrsz" },
    { "diff", .shorts = "uNrqbwiBy", .longs = " --brief --recursive --unified " },
    { "tree", .shorts = "L:adfhpsugDF" },
    { "ss", .shorts = "tulnpaxeimos460wdHrZ", .longs = " --tcp --udp --listening --numeric --processes --all --summary " },
    { "netstat", .shorts = "tulnpaersvioWx46" },
    { "lsof", .shorts = "i:nPtlUp:u:" },
    { "top", .shorts = "bn:cHp:o:w:u:i" },
    { "dmesg", .shorts = "THtxekuwrl:f:", .longs = " --ctime --human --level= --facility= --follow --kernel --decode --color=never --nopager " },
    { "journalctl", .shorts = "u:n:b:p:o:S:U:g:t:F:faexrqkN",
      .longs = " --no-pager --since= --until= --unit= --user-unit= --lines= --follow --priority= --output= --grep= --boot --boot= --dmesg --reverse --utc"
               " --since --until --unit --lines --priority --output --grep --identifier --list-boots --disk-usage --all --quiet --no-hostname --system --user --identifier= --catalog --pager-end " },
    { "systemctl", .subs = " status is-active is-enabled is-failed is-system-running show cat list-units list-unit-files list-timers list-sockets list-jobs list-dependencies get-default ",
      .shorts = "alqt:p:n:o:", .longs = " --no-pager --all --full --plain --quiet --failed --no-legend --type= --state= --property= --lines= --output= --user --system --value --reverse ",
      .pre = " --no-pager --all --full --plain --quiet --failed --no-legend --user --system -a -l -q " },
    { "timedatectl", .subs = " status show ", .shorts = "", .longs = " --no-pager ", .pre = " --no-pager " },
    { "hostnamectl", .subs = " status ", .shorts = "", .longs = " --no-pager ", .pre = " --no-pager ", .noargs = true },
    { "docker", .subs = " ps logs inspect images stats version info top port diff history ", .shorts = "aqltsf:n:",
      .longs = " --all --quiet --no-trunc --format --format= --filter --filter= --size --last= --tail --tail= --since --since= --until --until= --timestamps --follow --details --no-stream --digests --type= --latest " },
    { "git", .subs = " status log diff show rev-parse ", .shorts = "sbpn:",
      .longs = " --short --branch --porcelain --oneline --stat --graph --all --since= --until= --author= --grep= --name-only --name-status --format= --pretty= --decorate --cached --staged"
               " --abbrev-ref --show-toplevel --is-inside-work-tree --no-color ",
      .pre = " --no-pager " },
    { "kubectl", .subs = " get describe logs top version ", .shorts = "n:o:l:Awfc:p",
      .longs = " --all-namespaces --namespace= --output= --selector= --watch --follow --tail --tail= --since --since= --previous --container= --show-labels --all-containers " },
    { "dpkg", .shorts = "lLsS", .longs = " --list --listfiles --status --search " },
    { "apt", .subs = " list show ", .shorts = "", .longs = " --installed --upgradable " },
    { "apt-cache", .subs = " policy show search showpkg depends rdepends ", .shorts = "" },
    { "hostname", .shorts = "fsiIdA", .longs = " --fqdn --short --ip-address --all-ip-addresses --domain ", .noargs = true },
};

static bool listed(const char *list, const char *w, size_t n) {   /* " a b= " has w (or w is one of its "b=…") */
    if (!list || !n || memchr(w, ' ', n)) return false;
    const char *eq = memchr(w, '=', n);
    size_t k = eq ? (size_t)(eq - w) + 1 : n;
    for (const char *p = list; *p;) {
        while (*p == ' ') p++;
        const char *e = strchr(p, ' ');
        if (!e) return false;
        size_t m = (size_t)(e - p);
        if ((m == n && !memcmp(p, w, n)) || (eq && m == k && !memcmp(p, w, k))) return true;
        p = e;
    }
    return false;
}

static bool digits(const char *w, size_t n) {
    for (size_t i = 0; i < n; i++) if (w[i] < '0' || w[i] > '9') return false;
    return n > 0;
}

static bool option_ok(const cmd_rule *r, const char *w, size_t n) {   /* w begins with "-" and has more */
    if (!r->shorts) return true;
    if (w[1] == '-') return listed(r->longs, w, n);
    if (digits(w + 1, n - 1)) return true;   /* "-50" */
    for (size_t i = 1; i < n; i++) {
        const char *at = w[i] == ':' ? NULL : strchr(r->shorts, w[i]);
        if (!at) return false;
        if (at[1] == ':') return true;   /* the rest of the word is its value */
    }
    return true;
}

typedef struct { const char *s; size_t n; } word;

static bool is(const word *w, const char *s) { return strlen(s) == w->n && !memcmp(w->s, s, w->n); }

/* a path through a "dev" folder: opening a device can do things (a watchdog's restarts the machine) */
static bool device(const char *s, size_t n) {
    for (size_t i = 0; i + 3 < n; i++)
        if (!memcmp(s + i, "dev", 3) && s[i + 3] == '/' && (!i || s[i - 1] == '/' || s[i - 1] == '=' )) return !(n - i == 8 && !memcmp(s + i, "dev/null", 8));
    return false;
}

/* the ones whose words mean something by their place */
static int special(const word *w, int n) {   /* 1 yes, 0 no, -1 not one of these */
    if (is(w, "date")) {   /* a date as its argument sets the clock */
        for (int i = 1; i < n; i++)
            if (w[i].s[0] != '+' && !is(&w[i], "-u") && !is(&w[i], "-R") && !is(&w[i], "--utc") && !is(&w[i], "-Iseconds") && !is(&w[i], "--iso-8601=seconds")) return 0;
        return 1;
    }
    if (is(w, "service")) {   /* its name is a script's: no way to another folder */
        if (n != 3 || !is(&w[2], "status") || w[1].s[0] == '-' || w[1].s[0] == '.') return 0;
        for (size_t i = 0; i < w[1].n; i++) { char c = w[1].s[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("@._-", c))) return 0; }
        return 1;
    }
    if (is(w, "crontab")) return n == 2 && is(&w[1], "-l");
    if (is(w, "rpm")) {   /* a query first of all ("-i" alone installs) */
        if (n < 2 || w[1].n < 2 || w[1].s[0] != '-' || w[1].s[1] != 'q') return 0;
        for (int i = 1; i < n; i++) if (w[i].s[0] == '-') for (size_t k = 1; k < w[i].n; k++) if (!strchr("qalicdfR", w[i].s[k])) return 0;
        return 1;
    }
    if (is(w, "ip")) {
        int i = 1;
        static const char PRE[] = " -4 -6 -br -s -c -d -o -h -j -p -brief -stats -details -oneline -json -human ";
        while (i < n && w[i].s[0] == '-') if (!listed(PRE, w[i].s, w[i].n)) return 0; else i++;
        if (i == n || !listed(" a addr address r route l link n neigh rule ", w[i].s, w[i].n)) return 0;
        if (++i == n) return 1;
        if (!listed(" show list ls get ", w[i].s, w[i].n)) return 0;
        for (i++; i < n; i++) if (w[i].s[0] == '-') return 0;
        return 1;
    }
    return -1;
}

bool yc_ssh_readonly(const char *cmd, size_t n, const char *cwd) {
    char text[YC_READONLY_MAX];
    word w[YC_READONLY_WORDS];
    int nw = 0;
    if (!cmd || !n || n > sizeof text) return false;
    if (cwd) {
        size_t k = strlen(cwd);
        if (device(cwd, k) || (k == 3 && !memcmp(cwd, "dev", 3)) || (k >= 4 && !memcmp(cwd + k - 4, "/dev", 4))) return false;
    }
    /* its words, quotes taken off */
    size_t out = 0;
    bool in = false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)cmd[i];
        if (c == ' ' || c == '\t') { in = false; continue; }
        if (c < 32 || c > 126) return false;   /* (a shell's locale may take some byte past ASCII for a space) */
        if (!in) {
            if (nw == YC_READONLY_WORDS) return false;
            w[nw++] = (word){ text + out, 0 };
            in = true;
        }
        if (c == '\'' || c == '"') {
            if (nw == 1) return false;   /* the command's own name in quotes: asked */
            size_t e = i + 1;
            for (; e < n && (unsigned char)cmd[e] != c; e++) {
                unsigned char q = (unsigned char)cmd[e];
                if (q < 32 || q == 127 || (c == '"' && strchr("$`\\!", q))) return false;
                text[out++] = (char)q;
                w[nw - 1].n++;
            }
            if (e == n) return false;   /* no end */
            i = e;
            continue;
        }
        if (strchr(";&|<>$`(){}*?[]~#!\\^", c)) return false;
        text[out++] = (char)c;
        w[nw - 1].n++;
    }
    if (!nw || !w[0].n) return false;
    for (int i = 1; i < nw; i++) {
        if (!w[i].n) { w[i].s = " "; w[i].n = 1; }   /* ('': an argument of nothing) */
        if (device(w[i].s, w[i].n)) return false;
    }
    int s = special(w, nw);
    if (s >= 0) return s == 1;
    const cmd_rule *r = NULL;
    for (size_t i = 0; i < sizeof RULES / sizeof *RULES && !r; i++) if (is(w, RULES[i].name)) r = &RULES[i];
    if (!r) return false;
    int i = 1;
    if (r->subs) {
        if (r->shorts && !strcmp(r->name, "git") && i + 1 < nw && is(&w[i], "-C") && w[i + 1].s[0] != '-') i += 2;
        while (i < nw && w[i].s[0] == '-') if (!listed(r->pre, w[i].s, w[i].n)) return false; else i++;
        if (i == nw) return r->pre && strcmp(r->name, "git");   /* (no sub-command: these list or show then) */
        if (!listed(r->subs, w[i].s, w[i].n)) return false;
        i++;
    }
    for (bool args = false; i < nw; i++) {
        if (!args && is(&w[i], "--")) { args = true; if (r->noargs) return false; continue; }
        if (!args && w[i].s[0] == '-' && w[i].n > 1) { if (!option_ok(r, w[i].s, w[i].n)) return false; }
        else if (r->noargs) return false;
    }
    return true;
}
