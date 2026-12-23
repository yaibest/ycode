#include "core/ssh/sftp.h"
#include <stdlib.h>
#include <string.h>

#define A_SIZE 1u
#define A_IDS 2u
#define A_MODE 4u
#define A_TIME 8u
#define A_EXTENDED 0x80000000u

/* ---- requests ---- */

static void put32(yb_buf *b, uint32_t v) { char c[4] = { (char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v }; yb_buf_append(b, c, 4); }
static void put64(yb_buf *b, uint64_t v) { put32(b, (uint32_t)(v >> 32)); put32(b, (uint32_t)v); }
static void put_str(yb_buf *b, const char *p, size_t n) { put32(b, (uint32_t)n); if (n) yb_buf_append(b, p, n); }

static size_t begin(yb_buf *b, int type, uint32_t id) {
    size_t at = b->len;
    char t = (char)type;
    put32(b, 0);
    yb_buf_append(b, &t, 1);
    put32(b, id);
    return at;
}
static void end(yb_buf *b, size_t at) {
    uint32_t n = (uint32_t)(b->len - at - 4);
    b->p[at] = (char)(n >> 24);
    b->p[at + 1] = (char)(n >> 16);
    b->p[at + 2] = (char)(n >> 8);
    b->p[at + 3] = (char)n;
}

void yc_sftp_put_init(yb_buf *b) { end(b, begin(b, YC_SFTP_INIT, 3)); }   /* (the version is where others have their id) */

void yc_sftp_put_path(yb_buf *b, int type, uint32_t id, const char *path) {
    size_t at = begin(b, type, id);
    put_str(b, path, strlen(path));
    end(b, at);
}
void yc_sftp_put_mkdir(yb_buf *b, uint32_t id, const char *path) {
    size_t at = begin(b, YC_SFTP_MKDIR, id);
    put_str(b, path, strlen(path));
    put32(b, 0);
    end(b, at);
}
void yc_sftp_put_open(yb_buf *b, uint32_t id, const char *path, uint32_t flags, int mode) {
    size_t at = begin(b, YC_SFTP_OPEN, id);
    put_str(b, path, strlen(path));
    put32(b, flags);
    put32(b, mode >= 0 ? A_MODE : 0);
    if (mode >= 0) put32(b, (uint32_t)mode & 07777);
    end(b, at);
}
void yc_sftp_put_handle(yb_buf *b, int type, uint32_t id, yc_sftp_str h) {
    size_t at = begin(b, type, id);
    put_str(b, h.p, h.n);
    end(b, at);
}
void yc_sftp_put_read(yb_buf *b, uint32_t id, yc_sftp_str h, uint64_t from, uint32_t n) {
    size_t at = begin(b, YC_SFTP_READ, id);
    put_str(b, h.p, h.n);
    put64(b, from);
    put32(b, n);
    end(b, at);
}
void yc_sftp_put_write(yb_buf *b, uint32_t id, yc_sftp_str h, uint64_t to, const void *data, uint32_t n) {
    size_t at = begin(b, YC_SFTP_WRITE, id);
    put_str(b, h.p, h.n);
    put64(b, to);
    put_str(b, data, n);
    end(b, at);
}
void yc_sftp_put_chmod(yb_buf *b, uint32_t id, yc_sftp_str h, int mode) {
    size_t at = begin(b, YC_SFTP_FSETSTAT, id);
    put_str(b, h.p, h.n);
    put32(b, A_MODE);
    put32(b, (uint32_t)mode & 07777);
    end(b, at);
}

static const char POSIX_RENAME[] = "posix-rename@openssh.com";
void yc_sftp_put_rename(yb_buf *b, uint32_t id, const char *from, const char *to, bool over) {
    size_t at = begin(b, over ? YC_SFTP_EXTENDED : YC_SFTP_RENAME, id);
    if (over) put_str(b, POSIX_RENAME, sizeof POSIX_RENAME - 1);
    put_str(b, from, strlen(from));
    put_str(b, to, strlen(to));
    end(b, at);
}

/* ---- answers ---- */

static uint32_t be32(const char *p) { const unsigned char *u = (const unsigned char *)p; return (uint32_t)u[0] << 24 | (uint32_t)u[1] << 16 | (uint32_t)u[2] << 8 | u[3]; }
static bool get32(yc_sftp_str *s, uint32_t *v) { if (s->n < 4) return false; *v = be32(s->p); s->p += 4; s->n -= 4; return true; }
static bool get_str(yc_sftp_str *s, yc_sftp_str *v) {
    uint32_t n;
    if (!get32(s, &n) || n > s->n) return false;
    *v = (yc_sftp_str){ s->p, n };
    s->p += n;
    s->n -= n;
    return true;
}
static bool get_attrs(yc_sftp_str *s, yc_sftp_attrs *a) {
    uint32_t f, x, y;
    memset(a, 0, sizeof *a);
    if (!get32(s, &f)) return false;
    if (f & A_SIZE) { if (!get32(s, &x) || !get32(s, &y)) return false; a->has_size = true; a->size = (uint64_t)x << 32 | y; }
    if (f & A_IDS) if (!get32(s, &x) || !get32(s, &y)) return false;
    if (f & A_MODE) { if (!get32(s, &a->mode)) return false; a->has_mode = true; }
    if (f & A_TIME) { if (!get32(s, &x) || !get32(s, &a->mtime)) return false; a->has_time = true; }
    if (f & A_EXTENDED) {
        yc_sftp_str k, v;
        if (!get32(s, &x)) return false;
        for (; x; x--) if (!get_str(s, &k) || !get_str(s, &v)) return false;   /* (each takes 8 bytes: ends with the packet) */
    }
    return true;
}

static uint32_t kind(const yc_sftp_attrs *a) { return a->has_mode ? a->mode & 0170000 : 0; }
bool yc_sftp_is_dir(const yc_sftp_attrs *a) { return kind(a) == 0040000; }
bool yc_sftp_is_link(const yc_sftp_attrs *a) { return kind(a) == 0120000; }
bool yc_sftp_is_file(const yc_sftp_attrs *a) { return kind(a) == 0100000 || !kind(a); }

bool yc_sftp_read_msg(const char *p, size_t n, yc_sftp_msg *m) {
    memset(m, 0, sizeof *m);
    if (n < 5) return false;
    m->type = (unsigned char)p[0];
    yc_sftp_str s = { p + 1, n - 1 };
    if (m->type == YC_SFTP_VERSION) { if (!get32(&s, &m->code)) return false; m->text = s; return true; }
    if (!get32(&s, &m->id)) return false;
    switch (m->type) {
    case YC_SFTP_STATUS:
        if (!get32(&s, &m->code)) return false;
        if (!get_str(&s, &m->text)) m->text = (yc_sftp_str){ "", 0 };   /* (older servers give none) */
        return true;
    case YC_SFTP_HANDLE: return get_str(&s, &m->text) && m->text.n && m->text.n <= 256;
    case YC_SFTP_DATA: return get_str(&s, &m->text);
    case YC_SFTP_NAME: if (!get32(&s, &m->code)) return false; m->text = s; return true;
    case YC_SFTP_ATTRS: return get_attrs(&s, &m->attrs);
    }
    return false;
}

bool yc_sftp_next_name(yc_sftp_str *it, yc_sftp_str *name, yc_sftp_attrs *a) {
    yc_sftp_str longname;
    return get_str(it, name) && get_str(it, &longname) && get_attrs(it, a);
}

bool yc_sftp_has_posix_rename(const yc_sftp_msg *v) {
    yc_sftp_str s = v->text, k, x;
    while (get_str(&s, &k) && get_str(&s, &x)) if (k.n == sizeof POSIX_RENAME - 1 && !memcmp(k.p, POSIX_RENAME, k.n) && x.n == 1 && x.p[0] == '1') return true;
    return false;
}

/* ---- the stream ---- */

bool yc_sftp_feed(yc_sftp_in *in, const char *b, size_t n, bool (*got)(void *, const char *, size_t), void *u) {
    /* what is whole in b goes from b itself; only a packet in pieces is kept */
    while (n || in->n) {
        const char *p = in->n ? in->p : b;
        size_t have = in->n ? in->n : n;
        if (have >= 4) {
            uint32_t len = be32(p);
            if (len < 5 || len > YC_SFTP_PACKET) {   /* a login shell that prints something first, most often */
                size_t k = have < sizeof in->junk - 1 ? have : sizeof in->junk - 1;
                if (!in->any) for (size_t i = 0; i < k; i++) in->junk[i] = (unsigned char)p[i] >= 32 && (unsigned char)p[i] < 127 ? p[i] : ' ';
                in->junk[in->any ? 0 : k] = 0;
                return false;
            }
            if (have >= (size_t)len + 4) {
                in->any = true;
                bool more;
                if (in->n) {   /* (never more than the one packet is kept: see below) */
                    char *whole = in->p;
                    in->p = NULL;
                    in->n = 0;
                    more = got(u, whole + 4, len);
                    free(whole);
                } else { b += (size_t)len + 4; n -= (size_t)len + 4; more = got(u, p + 4, len); }
                if (!more) return true;
                continue;
            }
        }
        if (!n) return true;
        /* a piece: up to its length's end first, then up to its own */
        size_t want = in->n < 4 ? 4 : (size_t)be32(in->p) + 4, k = want - in->n;
        if (k > n) k = n;
        if (in->n < 4) in->p = yb_realloc(in->p, 4);
        else if (in->n == 4) in->p = yb_realloc(in->p, want);
        memcpy(in->p + in->n, b, k);
        in->n += k;
        b += k;
        n -= k;
    }
    return true;
}
void yc_sftp_in_free(yc_sftp_in *in) { free(in->p); memset(in, 0, sizeof *in); }
