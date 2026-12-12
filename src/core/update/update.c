/* In-app updates (research/ycode-发布与更新设计.html 5, docs/releasing.md): the core asks for the channel's signed
 * manifest a minute after it starts and once a day after (settings "update.check", "update.channel"), downloads the
 * package when the person says so (or on its own with "update.autoDownload", off by default, within the manifest's
 * rollout), checks its size and SHA-256, and puts it in place when the core ends:
 *   macOS    the app zipped: unpacked beside, `ycode --apply-update` (a copy of this executable, os/selfupdate.h) swaps
 *            the app once the core is gone and opens it again when asked to
 *   Windows  the installer, run silently (/S); it closes ycode, replaces it, and starts it again when asked to
 *   other    told only: Linux packages, Homebrew, Scoop and a build that is not a packaged app are updated their own way
 * What the person sees is RK_UPDATE (JSON, below); they act with CMD_UPDATE. Nothing is sent but the GETs, with a
 * User-Agent of the version and platform. Everything here is on the loop; the network and the files on the NET lane. */
#include "core/core_internal.h"
#include "core/net/net.h"
#include "core/sched.h"
#include "core/update/manifest.h"
#include "core/res.h"
#include "os/proc.h"
#include "base/sha256.h"
#include "os/daemon.h"
#include "os/selfupdate.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#ifndef YCODE_VERSION_TEXT
#define YCODE_VERSION_TEXT "0.0.0-dev"
#endif

/* where the manifests are: the website's, then GitHub's newest release (stable only: releases/latest skips previews) */
#define UPD_SITE "https://code.yai.best/update/"
#define UPD_GITHUB "https://github.com/yaibest/ycode/releases/latest/download/update.json"
#define UPD_PUBKEY YC_UPD_PUBKEY

#define UPD_FIRST_MS (60 * 1000)               /* the first check, after the start's own work */
#define UPD_EVERY_MS (24 * 3600 * 1000)        /* then once a day */
#define UPD_RETRY_MS (3600 * 1000)             /* after a check that got no answer */
#define UPD_CHECK_SECONDS 40                   /* the check's job: its two GETs (15 s each, two places) */
#define UPD_GET_SECONDS 15
#define UPD_DOWNLOAD_SECONDS 660               /* the download's job: its request's 600 s, then the checks */

#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
#define UPD_PLATFORM "macos-arm64"
#elif defined(__APPLE__)
#define UPD_PLATFORM "macos-x64"
#elif defined(_WIN32)
#define UPD_PLATFORM "windows-x64"
#elif defined(__aarch64__)
#define UPD_PLATFORM "linux-arm64"
#else
#define UPD_PLATFORM "linux-x64"
#endif

#define UPD_FILE_MAX (64u << 20)   /* a download's bytes; past it, refused */

enum { UPD_IDLE, UPD_CHECKING, UPD_LATEST, UPD_AVAILABLE, UPD_DOWNLOADING, UPD_READY, UPD_FAILED };
static const char *const STATE_NAMES[] = { "idle", "checking", "latest", "available", "downloading", "ready", "failed" };

static struct {
    bool started;
    int state;
    uv_timer_t timer;
    bool checking, downloading;     /* a job of each kind runs */
    bool asked;                     /* the person asked for this check (CMD_UPDATE): told even when nothing is new */
    int64_t checked_at;             /* yc_now of the last answer, 0 none */
    yc_upd_manifest m;              /* the newest one found, when state >= AVAILABLE */
    char *error;                    /* the last failure (English, a log line), shown as a detail */
    char *error_id;                 /* its message for the person (YC_T), NULL none */
    char *package;                  /* the checked download: the installer, or the unpacked app; NULL none */
    char *installer_dir;            /* <data>/update */
    bool relaunch;                  /* CMD_UPDATE_APPLY: start it again after */
    unsigned long checks, downloads, failures;
} U;

static void invalidate(void) { yc_res_invalidate((yc_rkey){ RK_UPDATE, 0, 0, NULL }); }

static void set_error(const char *id, const char *detail) {
    yc_replace(&U.error_id, id);
    yc_replace(&U.error, detail);
    if (detail) fprintf(stderr, "ycode update: %s\n", detail);
}

/* ---- how this copy is updated ---- */

static const char *channel(void) {
    char c[16];
    bool preview_build = strchr(YCODE_VERSION_TEXT, '-') != NULL;   /* a preview keeps getting previews unless told otherwise */
    if (yc_setting_str("update.channel", c, sizeof c)) return !strcmp(c, "preview") ? "preview" : "stable";
    return preview_build ? "preview" : "stable";
}

#ifdef _WIN32
static const char *yc_strcasestr(const char *h, const char *n) {   /* (Windows' paths: any case) */
    size_t nl = strlen(n);
    for (; *h; h++) {
        size_t i = 0;
        while (i < nl && h[i] && (h[i] | 32) == (n[i] | 32)) i++;
        if (i == nl) return h;
    }
    return NULL;
}
#endif

/* "": this copy replaces itself; else the way it is updated instead, shown to the person: a command or a word */
static const char *managed_by(char *exe) {
    if (getenv("YCODE_UPDATE_SELF")) return "";   /* (tests: any build updates itself) */
    if (!exe) return "unknown";
#if defined(__APPLE__)
    if (strstr(exe, "/Caskroom/")) return "brew upgrade --cask ycode";
    if (!strstr(exe, ".app/Contents/MacOS/")) return "source";   /* a build, not the packaged app */
    return "";
#elif defined(_WIN32)
    for (char *p = exe; *p; p++) if (*p == '\\') *p = '/';
    if (yc_strcasestr(exe, "/scoop/apps/")) return "scoop update ycode";
    if (!yc_strcasestr(exe, "/Programs/ycode/")) return "zip";   /* unpacked from the zip, or a build: no installer to run */
    return "";
#else
    return "package";   /* deb, rpm, tar.gz: the system's package manager, or a new download */
#endif
}

static const char *how(void) {
    static char how_buf[64];
    char *exe = yc_self_exe();
    yc_snprintf(how_buf, sizeof how_buf, "%s", managed_by(exe));
    free(exe);
    return how_buf;
}

static bool in_rollout(int rollout) {
    if (rollout >= 100) return true;
    const char *id = yc_install_id();
    unsigned long v = id ? strtoul(id, NULL, 16) : 0;   /* the data folder's own random id: never sent */
    return (int)(v % 100) < rollout;
}

static char *user_agent(void) { return yc_printf("ycode/%s (%s)", YCODE_VERSION_TEXT, UPD_PLATFORM); }

/* ---- RK_UPDATE ----
 * {state (idle, checking, latest, available, downloading, ready, failed), current, channel, how ("" this copy updates
 *  itself, else a command or "package", "zip", "source", "unknown": the person updates it that way), checked_at,
 *  error_id, error, version, date, summary {en, zh}, notes {en, zh}, size, critical, auto (downloaded on its own)} */
char *yc_res_update_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, o, "state", STATE_NAMES[U.state]);
    yyjson_mut_obj_add_str(d, o, "current", YCODE_VERSION_TEXT);
    yyjson_mut_obj_add_strcpy(d, o, "channel", channel());
    yyjson_mut_obj_add_strcpy(d, o, "how", how());
    yyjson_mut_obj_add_int(d, o, "checked_at", U.checked_at);
    if (U.error_id) yyjson_mut_obj_add_strcpy(d, o, "error_id", U.error_id);
    if (U.error) yyjson_mut_obj_add_strcpy(d, o, "error", U.error);
    if (U.state >= UPD_AVAILABLE && U.m.version[0]) {
        yyjson_mut_obj_add_strcpy(d, o, "version", U.m.version);
        yyjson_mut_obj_add_strcpy(d, o, "date", U.m.date);
        yyjson_mut_val *s = yyjson_mut_obj(d), *nt = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, s, "en", U.m.summary_en);
        yyjson_mut_obj_add_strcpy(d, s, "zh", U.m.summary_zh);
        yyjson_mut_obj_add_strcpy(d, nt, "en", U.m.notes_en);
        yyjson_mut_obj_add_strcpy(d, nt, "zh", U.m.notes_zh);
        yyjson_mut_obj_add_val(d, o, "summary", s);
        yyjson_mut_obj_add_val(d, o, "notes", nt);
        yyjson_mut_obj_add_int(d, o, "size", U.m.file.size);
        yyjson_mut_obj_add_bool(d, o, "critical", U.m.critical);
        if (U.m.file.url[0] && !strcmp(U.m.file.kind, "notify")) yyjson_mut_obj_add_strcpy(d, o, "page", U.m.file.url);
    }
    yyjson_mut_doc_set_root(d, o);
    char *json = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return json;
}

void yc_update_stats(unsigned long *checks, unsigned long *downloads, unsigned long *failures) {
    *checks = U.checks;
    *downloads = U.downloads;
    *failures = U.failures;
}

/* ---- the check ---- */

typedef struct {
    char *url, *ua, *pubkey, *chan;
    char *json, *sig;            /* what came, as read */
    size_t njson, nsig;
    yc_upd_manifest m;
    bool ok, newer;
    char *why;                   /* English, for the log */
    const char *why_id;
} check_job;

/* on the pool (core/net's bridge): url's body, at most max bytes, a 2xx; NULL and *why (English, for the log) when none.
 * https only: core/net never follows a redirect to http (the tests: YCODE_HTTP=curl and YCODE_HTTP_CACERT, a local
 * server's own certificate; the signature still decides) */
static char *get(const char *url, const char *ua, size_t max, size_t *n, char **why) {
    yc_replace(why, NULL);
    if (strncmp(url, "https://", 8)) { *why = yc_printf("%s: not https", url); return NULL; }
    yc_http_header h[] = { { "User-Agent", ua, false } };
    yc_net_reply r;
    yc_net_fetch(&(yc_net_req){ .url = url, .headers = h, .nheaders = 1, .total_ms = UPD_GET_SECONDS * 1000, .idle_ms = UPD_GET_SECONDS * 1000,
                                .max_body = max }, &r);
    char *out = NULL;
    if (r.err != YC_NET_OK) *why = yc_printf("%s: %s %s", url, yc_net_err_name(r.err), r.why && r.why[0] != '\x01' ? r.why : "");
    else if (r.status < 200 || r.status >= 300) *why = yc_printf("%s: HTTP %d", url, r.status);
    else { out = r.body; *n = r.nbody; r.body = NULL; }
    yc_net_reply_free(&r);
    return out;
}

static void check_work(void *u) {
    check_job *j = u;
    unsigned char keyid[8], pk[32];
    if (!yc_upd_pubkey(j->pubkey, strlen(j->pubkey), keyid, pk)) {
        j->why = yc_strdup("no usable update key in this build");
        j->why_id = YC_T("core-update-no-key");
        return;
    }
    const char *urls[2];
    char *site = yc_printf("%s%s.json", UPD_SITE, j->chan);
    const char *own = getenv("YCODE_UPDATE_URL");   /* (tests, and a draft release's manifest before it is published) */
    int nurls = 0;
    if (own && *own) urls[nurls++] = own;
    else {
        urls[nurls++] = site;
        if (!strcmp(j->chan, "stable")) urls[nurls++] = UPD_GITHUB;
    }
    for (int i = 0; i < nurls && !j->ok; i++) {
        free(j->json); free(j->sig);
        j->json = j->sig = NULL;
        j->json = get(urls[i], j->ua, YC_UPD_MANIFEST_MAX, &j->njson, &j->why);
        if (!j->json) { j->why_id = YC_T("core-update-unreachable"); continue; }
        char *sig_url = yc_printf("%s.minisig", urls[i]);
        j->sig = get(sig_url, j->ua, YC_UPD_SIG_MAX, &j->nsig, &j->why);
        free(sig_url);
        if (!j->sig) { j->why_id = YC_T("core-update-unreachable"); continue; }
        const char *why = NULL;
        if (!yc_upd_verify(keyid, pk, j->json, j->njson, j->sig, j->nsig, &why)) {   /* not ours: never read further */
            yc_replace(&j->why, NULL);
            j->why = yc_printf("%s: %s", urls[i], why);
            j->why_id = YC_T("core-update-bad-signature");
            continue;
        }
        if (!yc_upd_parse(j->json, j->njson, UPD_PLATFORM, &j->m, &why)) {
            yc_replace(&j->why, NULL);
            j->why = yc_printf("%s: %s", urls[i], why);
            j->why_id = YC_T("core-update-bad-manifest");
            continue;
        }
        /* a preview's manifest only on the preview channel; a stable one on either */
        if (!strcmp(j->m.channel, "preview") && strcmp(j->chan, "preview")) { j->why = yc_strdup("a preview's manifest on the stable channel"); j->why_id = YC_T("core-update-bad-manifest"); continue; }
        j->ok = true;
        j->newer = yc_version_cmp_text(j->m.version, YCODE_VERSION_TEXT) > 0;
    }
    free(site);
}

static void download_start(bool on_its_own);
static void on_timer(uv_timer_t *t);

static void check_after(void *u, bool ran) {
    check_job *j = u;
    U.checking = false;
    U.checks++;
    bool asked = U.asked;
    U.asked = false;
    if (ran && j->ok) {
        U.checked_at = (int64_t)yc_now();
        set_error(NULL, NULL);
        if (!j->newer) {
            if (U.state < UPD_AVAILABLE || U.state == UPD_FAILED) U.state = UPD_LATEST;
        } else if (U.state >= UPD_AVAILABLE && U.state != UPD_FAILED && !strcmp(U.m.version, j->m.version)) {
            /* the same one again: what is under way goes on */
        } else {
            bool skipped = false;
            char skip[YC_VERSION_MAX + 1];
            if (!asked && yc_setting_str("update.skip", skip, sizeof skip) && !strcmp(skip, j->m.version)) skipped = true;
            if (j->m.min_from[0] && yc_version_cmp_text(YCODE_VERSION_TEXT, j->m.min_from) < 0 && j->m.has_file)
                strcpy(j->m.file.kind, "notify");   /* too far apart to go in one step: the download page */
            if (!skipped) {
                U.m = j->m;
                free(U.package);
                U.package = NULL;
                U.state = UPD_AVAILABLE;
                const char *h = how();
                bool self = !*h && U.m.has_file && strcmp(U.m.file.kind, "notify");
                if (self && yc_setting_bool("update.autoDownload", false) && in_rollout(U.m.rollout)) download_start(true);
            } else if (U.state < UPD_AVAILABLE) U.state = UPD_LATEST;
        }
    } else {
        U.failures++;
        set_error(j->why_id ? j->why_id : YC_T("core-update-unreachable"), j->why ? j->why : "the check did not run");
        if (U.state == UPD_CHECKING) U.state = asked ? UPD_FAILED : (U.checked_at ? UPD_LATEST : UPD_IDLE);
        if (!asked && U.started) uv_timer_start(&U.timer, on_timer, UPD_RETRY_MS, 0);
    }
    if (U.state == UPD_CHECKING) U.state = UPD_IDLE;
    free(j->url); free(j->ua); free(j->pubkey); free(j->chan); free(j->json); free(j->sig); free(j->why);
    free(j);
    invalidate();
}

static void check_start(bool asked) {
    if (U.checking || U.downloading) { if (asked) U.asked = true; return; }
    if (!asked && !yc_setting_bool("update.check", true)) return;
    if (getenv("YCODE_UPDATE") && !strcmp(getenv("YCODE_UPDATE"), "off")) return;   /* switched off by whoever runs it */
    check_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->ua = user_agent();
    const char *key = getenv("YCODE_UPDATE_PUBKEY");   /* (tests: their own key) */
    j->pubkey = yc_strdup(key && *key ? key : UPD_PUBKEY);
    j->chan = yc_strdup(channel());
    U.checking = true;
    U.asked = asked;
    if (U.state < UPD_AVAILABLE || U.state == UPD_FAILED) U.state = UPD_CHECKING;
    invalidate();
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .key = "update-check", .seconds = UPD_CHECK_SECONDS }, check_work, check_after, j);
}

/* ---- the download ---- */

typedef struct {
    char *url, *ua, *dir, *sha, *kind, *version;
    int64_t size;
    char *result;          /* the installer, or the unpacked app */
    char *why;
    const char *why_id;
} dl_job;

static bool file_sha256(const char *path, int64_t want_size, const char *want_hex) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    yc_sha256 s;
    yc_sha256_init(&s);
    unsigned char buf[64 * 1024];
    size_t got;
    int64_t total = 0;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) {
        yc_sha256_add(&s, buf, got);
        total += (int64_t)got;
        if (total > want_size) break;
    }
    fclose(f);
    unsigned char h[32];
    char hex[65];
    yc_sha256_done(&s, h);
    yc_hex(h, 32, hex);
    return total == want_size && !strcmp(hex, want_hex);
}

static void dl_work(void *u) {
    dl_job *j = u;
    char *vdir = yc_printf("%s/%s", j->dir, j->version);
    yc_selfupdate_rmtree(j->dir);   /* one download kept: an older one's files go */
    if (!yc_fs_mkdirs(vdir, YC_FS_SHARED, NULL)) { j->why = yc_printf("%s: cannot be made", vdir); j->why_id = YC_T("core-update-disk"); free(vdir); return; }
    bool zip = !strcmp(j->kind, "app-zip");
    char *final = yc_printf("%s/%s", vdir, zip ? "ycode.zip" : "ycode-setup.exe"), *part = yc_printf("%s.part", final);
    yc_http_header h[] = { { "User-Agent", j->ua, false } };
    yc_net_reply r = { 0 };
    for (int attempt = 0; attempt < 3; attempt++) {   /* a passing network fault tried again, as curl's --retry did */
        yc_net_reply_free(&r);
        yc_net_fetch(&(yc_net_req){ .url = j->url, .headers = h, .nheaders = 1, .to_file = part, .max_body = UPD_FILE_MAX,
                                    .total_ms = (UPD_DOWNLOAD_SECONDS - 60) * 1000, .idle_ms = 60000 }, &r);
        if (r.err == YC_NET_OK || !yc_net_err_transient(r.err)) break;
    }
    bool fetched = strncmp(j->url, "https://", 8) == 0 && r.err == YC_NET_OK && r.status >= 200 && r.status < 300;
    if (!fetched) {
        j->why = r.err != YC_NET_OK ? yc_printf("%s: %s", j->url, yc_net_err_name(r.err)) : yc_printf("%s: HTTP %d", j->url, r.status);
        j->why_id = YC_T("core-update-unreachable");
        yc_net_reply_free(&r);
        goto out;
    }
    yc_net_reply_free(&r);
    if (!file_sha256(part, j->size, j->sha)) { j->why = yc_printf("%s: not the file the manifest names", j->url); j->why_id = YC_T("core-update-bad-download"); goto out; }
    if (!yc_fs_rename(part, final, NULL)) { j->why = yc_printf("%s: cannot be kept", final); j->why_id = YC_T("core-update-disk"); goto out; }
    if (zip) {
        char *why = NULL;
        char *app = yc_selfupdate_unpack(final, vdir, &why);   /* os/selfupdate: unpacked and its signature checked */
        if (!app) { j->why = why ? why : yc_strdup("the app could not be unpacked"); j->why_id = YC_T("core-update-bad-download"); goto out; }
        free(why);
        yc_fs_remove(final, NULL);
        j->result = app;
    } else {
        j->result = final;
        final = NULL;
    }
out:
    if (!j->result) yc_fs_remove(part, NULL);
    free(final); free(part); free(vdir);
}

static void dl_after(void *u, bool ran) {
    dl_job *j = u;
    U.downloading = false;
    if (ran && j->result && U.state == UPD_DOWNLOADING && !strcmp(j->version, U.m.version)) {
        U.downloads++;
        free(U.package);
        U.package = j->result;
        j->result = NULL;
        U.state = UPD_READY;
        set_error(NULL, NULL);
    } else if (U.state == UPD_DOWNLOADING) {
        U.failures++;
        U.state = UPD_AVAILABLE;   /* the person can try again */
        set_error(j->why_id ? j->why_id : YC_T("core-update-unreachable"), j->why ? j->why : "the download did not run");
    }
    free(j->url); free(j->ua); free(j->dir); free(j->sha); free(j->kind); free(j->version); free(j->result); free(j->why);
    free(j);
    invalidate();
}

static void download_start(bool on_its_own) {
    (void)on_its_own;
    if (U.downloading || U.state != UPD_AVAILABLE || !U.m.has_file || !strcmp(U.m.file.kind, "notify") || *how()) return;
    dl_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->url = yc_strdup(U.m.file.url);
    j->ua = user_agent();
    j->dir = yc_strdup(U.installer_dir);
    j->sha = yc_strdup(U.m.file.sha256);
    j->kind = yc_strdup(U.m.file.kind);
    j->version = yc_strdup(U.m.version);
    j->size = U.m.file.size;
    U.downloading = true;
    U.state = UPD_DOWNLOADING;
    set_error(NULL, NULL);
    invalidate();
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .key = "update-download", .seconds = UPD_DOWNLOAD_SECONDS }, dl_work, dl_after, j);
}

/* ---- the timer, the commands, the end ---- */

static void on_timer(uv_timer_t *t) {
    (void)t;
    check_start(false);
    uv_timer_start(&U.timer, on_timer, UPD_EVERY_MS, 0);
}

void yc_update_start(void) {
    if (U.started || !CORE.data_dir) return;
    U.started = true;
    U.installer_dir = yc_printf("%s/update", CORE.data_dir);
    uv_timer_init(&CORE.loop, &U.timer);
    uv_unref((uv_handle_t *)&U.timer);   /* it does not keep the core running */
    const char *first = getenv("YCODE_UPDATE_FIRST_MS");   /* (tests: sooner) */
    uv_timer_start(&U.timer, on_timer, first && *first ? (uint64_t)atoll(first) : UPD_FIRST_MS, 0);
}

/* CMD_UPDATE: i1 YC_UPDATE_* */
void yc_update_cmd(int op) {
    if (!U.started) yc_update_start();
    switch (op) {
    case YC_UPDATE_CHECK: check_start(true); break;
    case YC_UPDATE_DOWNLOAD: download_start(false); break;
    case YC_UPDATE_APPLY: if (U.state == UPD_READY) U.relaunch = true; break;   /* the client quits next (CMD_QUIT) */
    case YC_UPDATE_CANCEL:
        if (U.downloading) { yc_sched_cancel_key("update-download"); }
        break;
    }
    invalidate();
}

/* the core's last act (core.c, after its loop ended): a checked package put in place, unless the program on disk is no
 * longer the one that downloaded it (someone installed another meanwhile) */
void yc_update_at_exit(void) {
    if (U.state != UPD_READY || !U.package || getenv("YCODE_UPDATE_NO_APPLY")) return;
    char *now = yc_build_id_now();
    bool replaced = now && strcmp(now, yc_build_id());
    free(now);
    if (replaced) { fprintf(stderr, "ycode update: the program changed meanwhile: %s not put in place\n", U.m.version); return; }
    char *why = NULL;
    if (!yc_selfupdate_launch(CORE.data_dir, U.package, U.relaunch, &why)) fprintf(stderr, "ycode update: %s\n", why ? why : "not started");
    else fprintf(stderr, "ycode update: %s goes in place%s\n", U.m.version, U.relaunch ? ", then starts again" : "");
    free(why);
}
