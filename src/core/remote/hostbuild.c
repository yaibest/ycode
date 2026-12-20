/* The host builds a window sends through ssh (docs/remote.md "主机的构建"), fetched when asked instead of carried in the
 * app: the window's SSH link found no ycoded for the host's machine here (ui/link_ssh.c), the window asks this computer's
 * core (CMD_ENV HOSTBUILD, s1 "linux-x64"), and the core gets this version's from its release:
 *   1. SHA256SUMS and SHA256SUMS.minisig, the first checked against the update key (core/update/manifest.c): a release's
 *      own list, signed in CI, or nothing goes;
 *   2. ycoded-<machine>.xz (xz -9e with the x86 or ARM64 filter: tools/pack-hostbuild.sh) into
 *      <data>/hostbuilds/<machine>/ycoded.xz.part, its bytes told as they come;
 *   3. (IO lane) its SHA-256 the list's, unpacked here once (media/unxz.c: a whole, good .xz; its unpacked size and
 *      SHA-256), renamed to ycoded.xz beside info.json: the version and build it is for, the machine, the filter (the
 *      oldest xz that unpacks it), both sizes and digests, where it came from. The link sends it as it is to a host whose
 *      xz unpacks it (that SHA-256 is the one the host checks), else unpacks it and sends the result (info's raw digest).
 * Only this version's builds are kept: a machine's folder whose info.json names another version (or none) is removed
 * when any machine's is looked at, so they never pile up across updates. One download a machine at once, whoever asks
 * (each asker told: EV_HOSTBUILD to its windows, at most every HB_TELL_MS with the bytes); given up when no window wants
 * it any more (i2 1) or past its deadlines (core/net's). A build that is not a release (a version with "-dev", or 0.0.0)
 * has none to fetch: told so at once. Everything here is on the loop; the files on the IO lane. */
#include "core/core_internal.h"
#include "core/net/net.h"
#include "core/lanes.h"
#include "core/update/manifest.h"
#include "proto/route.h"
#include "base/sha256.h"
#include "media/unxz.h"
#include "os/fs.h"
#include <yyjson.h>
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h>
#endif

#ifndef YCODE_VERSION_TEXT
#define YCODE_VERSION_TEXT "0.0.0-dev"
#endif

#define HB_BASE "https://github.com/yaibest/ycode/releases/download/v"   /* + version + "/": the release's assets */
#define HB_JOBS 4                     /* machines downloading at once; one more is refused (core-hostbuild-busy) */
#define HB_FILE_MAX (64u << 20)       /* a host build's .xz bytes (they are ~3 MB); past it, refused */
#define HB_RAW_MAX (128u << 20)       /* ... unpacked (~8 MB); past it, refused */
#define HB_INFO_MAX 4096              /* info.json's bytes */
#define HB_SUMS_MAX (64u << 10)       /* SHA256SUMS's bytes */
#define HB_SMALL_MS 30000             /* the list's and its signature's deadline, each */
#define HB_FILE_MS 600000             /* the build's whole download */
#define HB_IDLE_MS 60000              /* no byte for this long: given up */
#define HB_TELL_MS 150                /* progress told to the windows at most this often (a job) */

typedef struct {
    bool on;
    char machine[32];
    uint32_t clients;                 /* the windows that asked (a bit each) */
    int state;                        /* YC_HOSTBUILD_* */
    uint64_t req;                     /* core/net's request under way, 0 none */
    uint64_t gen;                     /* this job's: an IO task's answer for a job since ended is dropped */
    size_t bytes, total;
    uint64_t told_ms;
    char *sums;                       /* SHA256SUMS, until its signature came */
    size_t nsums;
    char sha[65];
    char *dir, *final, *part, *base, *name;
    char *info;                       /* READY's info.json (its text) */
} hb_job;

static struct { hb_job j[HB_JOBS]; uint64_t gen; unsigned long downloads, failures, cached; } H;

static uint64_t now_ms(void) { return uv_now(&CORE.loop); }

static void hb_tell(hb_job *j, const char *why, const char *detail) {
    if (!j->clients) return;
    yc_msg *m = yc_msg_new(EV_HOSTBUILD);
    m->s1 = yc_strdup(j->machine);
    m->i1 = j->state;
    m->i2 = (int)j->bytes;
    m->i3 = (int)j->total;
    if (j->state == YC_HOSTBUILD_READY) { m->s2 = yc_strdup(j->final); m->s3 = yc_strdup(j->info); }
    else {
        if (why) m->s2 = yc_strdup(why);
        if (detail) m->s3 = yc_strdup(detail);
    }
    m->to = j->clients;
    yc_emit(m);
    j->told_ms = now_ms();
}

static void job_free(hb_job *j) {
    if (j->req) yc_net_cancel(j->req);
    free(j->sums); free(j->dir); free(j->final); free(j->part); free(j->base); free(j->name); free(j->info);
    memset(j, 0, sizeof *j);
}

static void fail(hb_job *j, const char *why, const char *detail) {
    H.failures++;
    if (detail) fprintf(stderr, "ycode core: host build %s: %s\n", j->machine, detail);
    j->state = YC_HOSTBUILD_FAILED;
    j->req = 0;
    hb_tell(j, why, detail);
    job_free(j);
}

static hb_job *find(const char *machine) {
    for (int i = 0; i < HB_JOBS; i++) if (H.j[i].on && !strcmp(H.j[i].machine, machine)) return &H.j[i];
    return NULL;
}
static hb_job *by_gen(uint64_t gen) {
    for (int i = 0; i < HB_JOBS; i++) if (H.j[i].on && H.j[i].gen == gen) return &H.j[i];
    return NULL;
}

/* ---- 3. the file checked and unpacked once, kept with its info.json (IO lane) ---- */

/* the filter tools/pack-hostbuild.sh packs a machine's build with, and the oldest xz that unpacks it (xz 5.4 brought ARM64) */
static const char *filter_of(const char *machine) { return strstr(machine, "arm64") ? "arm64" : "x86"; }
static const char *xz_min_of(const char *machine) { return strstr(machine, "arm64") ? "5.4" : "5.0"; }

typedef struct { uint64_t gen; char *part, *final, *infopath, *machine, *url, *build, sha[65]; char *info; char why[160]; } check_job;

static void check_work(void *u) {
    check_job *c = u;
    size_t n = 0;
    char *xz = yc_fs_read(c->part, HB_FILE_MAX, &n);
    if (!xz) { yc_snprintf(c->why, sizeof c->why, "%s: cannot be read", c->part); goto bad; }
    unsigned char h[32];
    char hex[65], rhex[65];
    yc_sha256_of(xz, n, h);
    yc_hex(h, 32, hex);
    if (strcmp(hex, c->sha)) { yc_snprintf(c->why, sizeof c->why, "not the file SHA256SUMS names"); free(xz); goto bad; }
    char *raw = NULL;
    size_t nraw = 0;
    const char *why = NULL;
    bool unpacked = yc_unxz(xz, n, HB_RAW_MAX, &raw, &nraw, &why);
    free(xz);
    if (!unpacked) { yc_snprintf(c->why, sizeof c->why, "the .xz does not unpack: %s", why); goto bad; }
    yc_sha256_of(raw, nraw, h);
    yc_hex(h, 32, rhex);
    free(raw);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "schema", 1);
    yyjson_mut_obj_add_str(d, o, "version", YCODE_VERSION_TEXT);
    yyjson_mut_obj_add_str(d, o, "build", c->build);
    yyjson_mut_obj_add_str(d, o, "machine", c->machine);
    yyjson_mut_obj_add_str(d, o, "file", "ycoded.xz");
    yyjson_mut_obj_add_str(d, o, "codec", "xz");
    yyjson_mut_obj_add_str(d, o, "filter", filter_of(c->machine));
    yyjson_mut_obj_add_str(d, o, "xz_min", xz_min_of(c->machine));
    yyjson_mut_obj_add_uint(d, o, "size", n);
    yyjson_mut_obj_add_str(d, o, "sha256", hex);
    yyjson_mut_obj_add_uint(d, o, "raw_size", nraw);
    yyjson_mut_obj_add_str(d, o, "raw_sha256", rhex);
    yyjson_mut_obj_add_str(d, o, "from", c->url);
    yyjson_mut_obj_add_int(d, o, "at", (int64_t)yc_now());
    c->info = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, NULL);
    yyjson_mut_doc_free(d);
    if (!c->info) abort();
    /* the file first, then what says it is whole: an info.json is only ever beside its file */
    if (!yc_fs_rename(c->part, c->final, NULL) || !yc_fs_write_atomic(c->infopath, c->info, strlen(c->info), 0600, NULL)) {
        yc_snprintf(c->why, sizeof c->why, "%s: cannot be kept", c->final);
        yc_fs_remove(c->final, NULL);
        free(c->info);
        c->info = NULL;
        goto bad;
    }
    return;
bad:
    yc_fs_remove(c->part, NULL);
}

static void check_after(void *u, bool ran) {
    check_job *c = u;
    hb_job *j = by_gen(c->gen);
    if (j) {
        if (ran && c->info) { H.downloads++; j->state = YC_HOSTBUILD_READY; j->info = c->info; c->info = NULL; hb_tell(j, NULL, NULL); job_free(j); }
        else fail(j, YC_T("core-hostbuild-bad"), c->why[0] ? c->why : "the check did not run");
    } else if (!ran) yc_fs_remove(c->part, NULL);
    free(c->part); free(c->final); free(c->infopath); free(c->machine); free(c->url); free(c->build); free(c->info);
    free(c);
}

/* ---- 2. the build itself ---- */

static size_t content_length(const char *head, size_t n) {
    for (size_t at = 0; at < n;) {
        const char *line = head + at, *e = memchr(line, '\n', n - at);
        size_t len = e ? (size_t)(e - line) : n - at;
        at += len + 1;
        if (len > 15 && !strncasecmp(line, "content-length:", 15)) return (size_t)strtoull(line + 15, NULL, 10);
    }
    return 0;
}

static void file_head(void *u, uint64_t id, int status, const char *head, size_t n) {
    (void)id;
    hb_job *j = by_gen((uint64_t)(uintptr_t)u);
    if (!j || status < 200 || status >= 300) return;
    size_t len = content_length(head, n);
    if (len && len <= HB_FILE_MAX) j->total = len;
    hb_tell(j, NULL, NULL);
}

static void file_progress(void *u, uint64_t id, size_t bytes) {
    (void)id;
    hb_job *j = by_gen((uint64_t)(uintptr_t)u);
    if (!j) return;
    j->bytes = bytes;
    if (now_ms() - j->told_ms >= HB_TELL_MS) hb_tell(j, NULL, NULL);
}

static void file_done(void *u, uint64_t id, const yc_net_result *r) {
    (void)id;
    hb_job *j = by_gen((uint64_t)(uintptr_t)u);
    if (!j) return;
    j->req = 0;
    if (r->err != YC_NET_OK || r->status < 200 || r->status >= 300) {
        char d[200];
        if (r->err != YC_NET_OK) yc_snprintf(d, sizeof d, "%s%s: %s", j->base, j->name, yc_net_err_name(r->err));
        else yc_snprintf(d, sizeof d, "%s%s: HTTP %d", j->base, j->name, r->status);
        fail(j, r->status == 404 ? YC_T("core-hostbuild-none") : r->err == YC_NET_TOO_LARGE ? YC_T("core-hostbuild-bad") : YC_T("core-hostbuild-unreachable"), d);
        return;
    }
    j->bytes = r->bytes;
    if (!j->total) j->total = r->bytes;
    hb_tell(j, NULL, NULL);
    check_job *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->gen = j->gen;
    c->part = yc_strdup(j->part);
    c->final = yc_strdup(j->final);
    c->infopath = yc_printf("%s/info.json", j->dir);
    c->machine = yc_strdup(j->machine);
    c->url = yc_printf("%s%s", j->base, j->name);
    c->build = yc_strdup(yc_build_number());
    memcpy(c->sha, j->sha, sizeof c->sha);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .seconds = 30 }, check_work, check_after, c);
}

static const char *pubkey(void) {
    const char *k = getenv("YCODE_UPDATE_PUBKEY");   /* (tests: their own key, as the update's) */
    return k && *k ? k : YC_UPD_PUBKEY;
}

/* ---- 1. the release's list and its signature ---- */

static void sig_done(void *u, uint64_t id, const yc_net_result *r) {
    (void)id;
    hb_job *j = by_gen((uint64_t)(uintptr_t)u);
    if (!j) return;
    j->req = 0;
    if (r->err != YC_NET_OK || r->status != 200 || !r->body) {
        char d[200];
        yc_snprintf(d, sizeof d, "%sSHA256SUMS.minisig: %s %d", j->base, yc_net_err_name(r->err), r->status);
        fail(j, r->status == 404 ? YC_T("core-hostbuild-none") : YC_T("core-hostbuild-unreachable"), d);
        return;
    }
    unsigned char keyid[8], pk[32];
    const char *why = NULL, *key = pubkey();
    if (!yc_upd_pubkey(key, strlen(key), keyid, pk)) { fail(j, YC_T("core-update-no-key"), "no usable update key in this build"); return; }
    if (!yc_upd_verify(keyid, pk, j->sums, j->nsums, r->body, r->nbody, &why)) { fail(j, YC_T("core-hostbuild-bad"), why); return; }
    if (!yc_upd_sums_find(j->sums, j->nsums, j->name, j->sha)) { fail(j, YC_T("core-hostbuild-none"), "SHA256SUMS names no such file"); return; }
    free(j->sums);
    j->sums = NULL;
    j->state = YC_HOSTBUILD_DOWNLOADING;
    hb_tell(j, NULL, NULL);
    char *url = yc_printf("%s%s", j->base, j->name);
    yc_net_cb cb = { .on_head = file_head, .on_done = file_done, .on_progress = file_progress };
    j->req = yc_net_start(&(yc_net_req){ .url = url, .to_file = j->part, .max_body = HB_FILE_MAX, .total_ms = HB_FILE_MS,
                                         .idle_ms = HB_IDLE_MS }, &cb, (void *)(uintptr_t)j->gen);
    free(url);
}

static void sums_done(void *u, uint64_t id, const yc_net_result *r) {
    (void)id;
    hb_job *j = by_gen((uint64_t)(uintptr_t)u);
    if (!j) return;
    j->req = 0;
    if (r->err != YC_NET_OK || r->status != 200 || !r->body) {
        char d[200];
        yc_snprintf(d, sizeof d, "%sSHA256SUMS: %s %d", j->base, yc_net_err_name(r->err), r->status);
        fail(j, r->status == 404 ? YC_T("core-hostbuild-none") : YC_T("core-hostbuild-unreachable"), d);
        return;
    }
    j->sums = malloc(r->nbody + 1);
    if (!j->sums) abort();
    memcpy(j->sums, r->body, r->nbody);
    j->sums[r->nbody] = 0;
    j->nsums = r->nbody;
    char *url = yc_printf("%sSHA256SUMS.minisig", j->base);
    yc_net_cb cb = { .on_done = sig_done };
    j->req = yc_net_start(&(yc_net_req){ .url = url, .collect = true, .max_body = YC_UPD_SIG_MAX, .total_ms = HB_SMALL_MS,
                                         .idle_ms = HB_SMALL_MS }, &cb, (void *)(uintptr_t)j->gen);
    free(url);
}

/* ---- 0. kept already? (IO lane: only this version's kept, every machine's folder looked at) ---- */

typedef struct { uint64_t gen; char *root, *dir, *final, *infopath; char busy[HB_JOBS][32]; char *info; bool made; } look_job;

/* a folder's info.json, when it is for this version and its file is there whole (its size); else NULL */
static char *info_if_current(const char *dir) {
    char *ip = yc_printf("%s/info.json", dir);
    size_t n = 0;
    char *text = yc_fs_read(ip, HB_INFO_MAX, &n);
    free(ip);
    if (!text) return NULL;
    yyjson_doc *d = yyjson_read(text, n, 0);
    yyjson_val *o = d ? yyjson_doc_get_root(d) : NULL;
    const char *v = yyjson_get_str(yyjson_obj_get(o, "version")), *f = yyjson_get_str(yyjson_obj_get(o, "file"));
    yyjson_val *sz = yyjson_obj_get(o, "size");
    bool ok = v && !strcmp(v, YCODE_VERSION_TEXT) && f && !strcmp(f, "ycoded.xz") && yyjson_is_uint(sz);
    if (ok) {
        char *fp = yc_printf("%s/%s", dir, f);
        uv_fs_t st;
        ok = uv_fs_stat(NULL, &st, fp, NULL) == 0 && (st.statbuf.st_mode & S_IFMT) == S_IFREG && st.statbuf.st_size == yyjson_get_uint(sz);
        uv_fs_req_cleanup(&st);
        free(fp);
    }
    yyjson_doc_free(d);
    if (!ok) { free(text); return NULL; }
    return text;
}

static void look_work(void *u) {
    look_job *l = u;
    /* every machine's folder that is not this version's goes (one a download runs for, not yet whole, stays) */
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, l->root, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            bool busy = false;
            for (int i = 0; i < HB_JOBS; i++) if (l->busy[i][0] && !strcmp(l->busy[i], e.name)) busy = true;
            if (busy) continue;
            char *p = yc_printf("%s/%s", l->root, e.name);
            char *info = e.type == UV_DIRENT_DIR ? info_if_current(p) : NULL;
            if (info) free(info);
            else if (e.type == UV_DIRENT_DIR) yc_fs_rmtree(p, 2, NULL);
            else yc_fs_remove(p, NULL);
            free(p);
        }
    }
    uv_fs_req_cleanup(&req);
    l->info = info_if_current(l->dir);
    if (l->info) return;
    yc_fs_rmtree(l->dir, 2, NULL);   /* (whatever was there: another version, a part) */
    l->made = yc_fs_mkdirs(l->dir, YC_FS_PRIVATE, NULL);
}

static void look_after(void *u, bool ran) {
    look_job *l = u;
    hb_job *j = by_gen(l->gen);
    if (j) {
        if (ran && l->info) { H.cached++; j->state = YC_HOSTBUILD_READY; j->info = l->info; l->info = NULL; hb_tell(j, NULL, NULL); job_free(j); }
        else if (!ran || !l->made) fail(j, YC_T("core-hostbuild-disk"), j->dir);
        else {
            char *url = yc_printf("%sSHA256SUMS", j->base);
            yc_net_cb cb = { .on_done = sums_done };
            j->req = yc_net_start(&(yc_net_req){ .url = url, .collect = true, .max_body = HB_SUMS_MAX, .total_ms = HB_SMALL_MS,
                                                 .idle_ms = HB_SMALL_MS }, &cb, (void *)(uintptr_t)j->gen);
            free(url);
        }
    }
    free(l->root); free(l->dir); free(l->final); free(l->infopath); free(l->info);
    free(l);
}

static bool machine_ok(const char *m) {
    static const char *const KNOWN[] = { "linux-x64", "linux-arm64", "macos-arm64", "macos-x64" };
    for (size_t i = 0; i < sizeof KNOWN / sizeof *KNOWN; i++) if (!strcmp(m, KNOWN[i])) return true;
    return false;
}

/* CMD_ENV HOSTBUILD: s1 the machine; give_up: this window wants it no more (the download ends when none does) */
void yc_hostbuild_cmd(const char *machine, bool give_up) {
    uint32_t me = yc_client_bit(yc_requester_now());
    if (!machine) return;
    hb_job *j = find(machine);
    if (give_up) {
        if (j && (j->clients &= ~me) == 0) job_free(j);
        return;
    }
    if (j) { j->clients |= me; hb_tell(j, NULL, NULL); return; }   /* (under way: this window told where it is) */
    hb_job tmp = { 0 };
    yc_snprintf(tmp.machine, sizeof tmp.machine, "%s", machine);
    tmp.clients = me;
    tmp.state = YC_HOSTBUILD_FAILED;
    const char *v = YCODE_VERSION_TEXT;
    if (!machine_ok(machine)) { hb_tell(&tmp, YC_T("core-hostbuild-none"), machine); return; }
    if (strstr(v, "-dev") || !strncmp(v, "0.0.0", 5)) { hb_tell(&tmp, YC_T("core-hostbuild-no-release"), v); return; }
    if (!CORE.data_dir) { hb_tell(&tmp, YC_T("core-hostbuild-disk"), "no data folder"); return; }
    for (int i = 0; i < HB_JOBS && !j; i++) if (!H.j[i].on) j = &H.j[i];
    if (!j) { hb_tell(&tmp, YC_T("core-hostbuild-busy"), NULL); return; }
    *j = tmp;
    j->on = true;
    j->gen = ++H.gen;
    j->state = YC_HOSTBUILD_CHECKING;
    const char *own = getenv("YCODE_HOSTBUILD_URL");   /* (tests: a folder served by tests/mock_net.py) */
    j->base = own && *own ? yc_strdup(own) : yc_printf("%s%s/", HB_BASE, v);
    j->name = yc_printf("ycoded-%s.xz", machine);
    j->dir = yc_printf("%s/hostbuilds/%s", CORE.data_dir, machine);
    j->final = yc_printf("%s/ycoded.xz", j->dir);
    j->part = yc_printf("%s.part", j->final);
    hb_tell(j, NULL, NULL);
    look_job *l = calloc(1, sizeof *l);
    if (!l) abort();
    l->gen = j->gen;
    l->root = yc_printf("%s/hostbuilds", CORE.data_dir);
    l->dir = yc_strdup(j->dir);
    l->final = yc_strdup(j->final);
    for (int i = 0; i < HB_JOBS; i++) if (H.j[i].on && &H.j[i] != j) yc_snprintf(l->busy[i], sizeof l->busy[i], "%s", H.j[i].machine);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .seconds = 30 }, look_work, look_after, l);
}

void yc_hostbuild_stats(unsigned long *downloads, unsigned long *cached, unsigned long *failures, int *running) {
    int n = 0;
    for (int i = 0; i < HB_JOBS; i++) n += H.j[i].on;
    if (downloads) *downloads = H.downloads;
    if (cached) *cached = H.cached;
    if (failures) *failures = H.failures;
    if (running) *running = n;
}
