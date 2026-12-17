#include "client/viewcache.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[64];            /* the file's name */
    size_t bytes;
    double used;              /* last written or read (for the LRU) */
    double written;           /* last written (the throttle) */
} entry;

static struct {
    char dir[1024];
    bool on;
    entry *e;
    int n, cap;
    size_t bytes;
    ycc_vcache_stats st;
} V;

static const char *const KINDS[] = { "thread:", "page:", "rows:", "item:", "threads:", "agentopts:", "topts:", "marked:", "slash:" };

bool ycc_vcache_wanted(const char *key) {
    if (!key) return false;
    if (!strcmp(key, "inbox") || !strcmp(key, "projects") || !strcmp(key, "agents")) return true;
    for (size_t i = 0; i < sizeof KINDS / sizeof KINDS[0]; i++) if (!strncmp(key, KINDS[i], strlen(KINDS[i]))) return true;
    return false;
}

static uint64_t fnv(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ull; }
    return h;
}

/* an environment id as a file name's part: its letters and digits only */
static void file_name(char *out, size_t cap, const char *env, const char *key) {
    char e[32];
    size_t k = 0;
    for (const char *p = env ? env : ""; *p && k < sizeof e - 1; p++)
        if ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) e[k++] = *p;
    e[k] = 0;
    yc_snprintf(out, cap, "%s-%016llx.json", e[0] ? e : "none", (unsigned long long)fnv(key));
}

static entry *find(const char *name) {
    for (int i = 0; i < V.n; i++) if (!strcmp(V.e[i].name, name)) return &V.e[i];
    return NULL;
}

static void drop_at(int i) {
    char path[1200];
    yc_snprintf(path, sizeof path, "%s/%s", V.dir, V.e[i].name);
    yc_fs_remove(path, NULL);
    V.bytes -= V.e[i].bytes;
    V.e[i] = V.e[--V.n];
}

/* the least recently used out till what is kept fits (plus room for `more`) */
static void fit(size_t more) {
    while (V.n && (V.bytes + more > YCC_VCACHE_BYTES || V.n >= YCC_VCACHE_FILES)) {
        int old = 0;
        for (int i = 1; i < V.n; i++) if (V.e[i].used < V.e[old].used) old = i;
        drop_at(old);
        V.st.evicted++;
    }
}

void ycc_vcache_open(const char *data_dir) {
    ycc_vcache_close();
    yc_snprintf(V.dir, sizeof V.dir, "%s/viewcache", data_dir);
    V.on = yc_fs_mkdirs(V.dir, 0700, NULL);
    if (!V.on) return;
    yc_fs_sweep_temps(V.dir);
    uv_fs_t req;
    int r = uv_fs_scandir(NULL, &req, V.dir, 0, NULL);
    uv_dirent_t ent;
    while (r >= 0 && uv_fs_scandir_next(&req, &ent) != UV_EOF) {
        size_t ln = strlen(ent.name);
        if (ent.type == UV_DIRENT_DIR || ln < 6 || ln >= sizeof V.e[0].name || strcmp(ent.name + ln - 5, ".json")) continue;
        char path[1200];
        yc_snprintf(path, sizeof path, "%s/%s", V.dir, ent.name);
        uv_fs_t st;
        if (uv_fs_stat(NULL, &st, path, NULL) == 0) {
            if (V.n == V.cap) {
                V.cap = V.cap ? V.cap * 2 : 256;
                V.e = realloc(V.e, (size_t)V.cap * sizeof *V.e);
                if (!V.e) abort();
            }
            entry *e = &V.e[V.n++];
            memset(e, 0, sizeof *e);
            memcpy(e->name, ent.name, ln + 1);
            e->bytes = (size_t)st.statbuf.st_size;
            e->used = (double)st.statbuf.st_mtim.tv_sec;   /* (the order they were last written in) */
            V.bytes += e->bytes;
        }
        uv_fs_req_cleanup(&st);
    }
    uv_fs_req_cleanup(&req);
    fit(0);
}

void ycc_vcache_close(void) {
    free(V.e);
    memset(&V, 0, sizeof V);
}

void ycc_vcache_put(const char *env, const char *key, const char *json, size_t n, double now, bool last) {
    if (!V.on || !json || !n || n > YCC_VCACHE_DOC || !ycc_vcache_wanted(key)) return;
    char name[64];
    file_name(name, sizeof name, env, key);
    entry *e = find(name);
    (void)now;
    now = yc_now();   /* (wall seconds, as the files' times read at open) */
    if (e && !last && now - e->written < YCC_VCACHE_EVERY) return;
    size_t kn = strlen(key);
    if (e) { V.bytes -= e->bytes; e->bytes = 0; }
    fit(kn + 1 + n);
    e = find(name);   /* (fit may have moved the entries) */
    if (!e) {
        if (V.n == V.cap) {
            V.cap = V.cap ? V.cap * 2 : 256;
            V.e = realloc(V.e, (size_t)V.cap * sizeof *V.e);
            if (!V.e) abort();
        }
        e = &V.e[V.n++];
        memset(e, 0, sizeof *e);
        yc_snprintf(e->name, sizeof e->name, "%s", name);
    }
    char path[1200];
    yc_snprintf(path, sizeof path, "%s/%s", V.dir, name);
    yc_fs_part parts[3] = { { key, kn }, { "\n", 1 }, { json, n } };
    if (!yc_fs_write_atomic_parts(path, parts, 3, 0600, NULL)) { e->bytes = 0; return; }
    e->bytes = kn + 1 + n;
    e->used = e->written = now;
    V.bytes += e->bytes;
    V.st.writes++;
}

char *ycc_vcache_get(const char *env, const char *key, size_t *n) {
    *n = 0;
    if (!V.on || !ycc_vcache_wanted(key)) return NULL;
    char name[64];
    file_name(name, sizeof name, env, key);
    entry *e = find(name);
    V.st.reads++;
    if (!e) return NULL;
    char path[1200];
    yc_snprintf(path, sizeof path, "%s/%s", V.dir, name);
    size_t len = 0;
    char *text = yc_fs_read(path, YCC_VCACHE_DOC + 1024, &len);
    if (!text) return NULL;
    /* its first line is the key (another key with the same hash: not ours); the document an object after it */
    const char *nl = memchr(text, '\n', len);
    size_t kn = strlen(key);
    if (!nl || (size_t)(nl - text) != kn || memcmp(text, key, kn) || len - kn - 1 < 2 || nl[1] != '{') { free(text); return NULL; }
    static const char mark[] = "{\"cached\":true,";
    size_t body = len - kn - 2;   /* after its "{" */
    char *out = malloc(sizeof mark - 1 + body + 1);
    if (!out) abort();
    memcpy(out, mark, sizeof mark - 1);
    memcpy(out + sizeof mark - 1, nl + 2, body);
    out[sizeof mark - 1 + body] = 0;
    *n = sizeof mark - 1 + body;
    if (body && out[sizeof mark - 1] == '}') { out[sizeof mark - 2] = ' '; }   /* ("{}": no comma before the end) */
    free(text);
    e->used = yc_now();   /* (read: recently used) */
    V.st.hits++;
    return out;
}

void ycc_vcache_forget_env(const char *env) {
    if (!V.on) return;
    char prefix[40];
    file_name(prefix, sizeof prefix, env, "");
    char *dash = strchr(prefix, '-');
    if (dash) dash[1] = 0;
    for (int i = V.n - 1; i >= 0; i--) if (!strncmp(V.e[i].name, prefix, strlen(prefix))) drop_at(i);
}

void ycc_vcache_get_stats(ycc_vcache_stats *s) {
    *s = V.st;
    s->files = (unsigned long)V.n;
    s->bytes = (unsigned long)V.bytes;
}
